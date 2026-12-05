# The layout, memory and thread experiments on `float` images

Stages v8, v10 and v11 ran their experiments on 8-bit images only. Here the
same three are repeated with `float` channels (v12): interleaved against planar
storage, the image sizes from 48 KB to 50 MB, and 1 to 6 threads. To make that
possible, `PlanarImage` became the template `BasicPlanarImage<T>` (with
`FloatPlanarImage`), and the parallel filters became templates over the
channel type, like the other filters. The new `float` versions give exactly
the values of the filters they stand for (not only close ones: each value goes
through the same operations in the same order), which the tests check.

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_filter='^(grayscale|brightness|brighten_red)_(interleaved|planar)|^convert_to_(planar|interleaved)|^bound_(copy|brightness|blur_r2)(_float)?/|^pool_(brightness|grayscale|blur_radius2)(_float)?/' --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

Measured on 2026-12-05 (09:40 to 09:57), Apple A18 Pro, Apple Clang 21,
Release; each number is the middle of three medians of five repetitions in
random order, the 8-bit and `float` rows in the same runs. **The machine was
busy**: `wait_idle` waited its full 15 minutes without seeing quiet, and during
the runs VS Code's `cpptools` used 50 to 140% of a core, `godot` up to one core
and VS Code's window up to 80% of one. The same cell often differed by 1.5 to 2
times between the three runs (a copy of 50 MB ran at 35 GiB/s, against 53 in the
quieter v11 runs), so only large gaps below mean something, and the absolute
times are higher than on a quiet machine.

## Interleaved against planar (v8)

3840 × 2160 pixels: 24.9 MB as 8-bit, 99.5 MB as `float`. Milliseconds.

| Operation | 8-bit interleaved | 8-bit planar | `float` interleaved | `float` planar |
|---|---|---|---|---|
| Grayscale | 2.54 | 1.77 | 5.97 | 6.89 |
| Brightness, all channels | 1.15 | 1.32 | 5.67 | 6.15 |
| Brighten only the red channel | 3.89 | 1.26 | 6.72 | 3.14 |
| Convert to the other layout | 1.82 | 3.30 | 11.7 | 11.3 |

- **For `float`, the planar layout helps only when one channel is touched**:
  2.1 times there, against 3.1 times for 8-bit. For grayscale the two layouts
  take the same time within the noise (8-bit: planar 1.4 times faster). Both
  `float` grayscale loops are vectorized, four pixels per step (`ld3.4s` and
  `st3.4s` for interleaved, three plain vector loads and stores for planar),
  and both move the whole 99.5 MB in and out at about the speed of a copy (2 ×
  99.5 MB in 5.97 ms is 31 GiB/s, the copy of 50 MB below ran at 35). When the
  memory is the limit, the order in which the same bytes are visited does not
  change much.
- **Brightening one interleaved `float` channel takes as long as brightening all
  of them** (6.72 against 5.67 ms): it still walks all of the memory. Its loop
  loads four pixels with `ld3.4s` but stores the four red values one at a time.
  The planar version reads and writes one plane, a third of the bytes.
- **Brightness over all channels is now the same code in both layouts.** Until
  this stage the 8-bit planar brightness had a loop of its own that clamped in
  `int`, while the interleaved one has used 8-bit arithmetic since earlier in
  v12, so the two were no longer comparable; now both call the same function
  (`brighten_bytes`, and `brighten_floats` for `float`), and take the same time
  within the noise (1.15 and 1.32 ms).
- **Converting a `float` image to the other layout costs about 11.5 ms each
  way**, two grayscale passes. It pays off only if several one-channel filters
  follow.

## Memory or compute (v11)

The sizes are the same bytes for both types: the 8-bit images are 1024 pixels
wide and 16 to 16384 rows, the `float` ones 1024 wide and a quarter of the rows.
Brightness and copy in GiB/s (read plus written); the blur in billions of
neighbour pixels read per second.

| Size | 48 KB | 393 KB | 3 MB | 12.6 MB | 50 MB |
|---|---|---|---|---|---|
| `memcpy` | 81.9 | 68.7 | 63.8 | 45.6 | 34.9 |
| 8-bit brightness | 94.0 | 64.8 | 65.5 | 68.1 | 33.3 |
| `float` brightness | 44.6 | 42.6 | 43.2 | 42.3 | 30.2 |
| 8-bit blur, radius 2 (G/s) | 1.26 | 1.18 | 0.94 | 1.08 | 1.06 |
| `float` blur, radius 2 (G/s) | 1.58 | 1.54 | 1.09 | 1.29 | 1.30 |

- **`float` brightness is limited by its instructions while the image is in a
  cache, and by the memory when it is not.** It runs at the same 42 to 45 GiB/s
  from 48 KB to 12.6 MB, below the copy and below 8-bit brightness, and at 50 MB
  it falls to near the copy (30 against 35 GiB/s). The assembly shows why it
  cannot keep up in the cache: for every 16 bytes (four values) the loop does
  five vector instructions: an add, two compares, a select and a mask.
  `std::clamp` is defined by `<` comparisons, and for some inputs (NaN, -0.0)
  that gives other results than the `fmin` and `fmax` instructions, so the
  compiler keeps the comparisons (my reading; I did not check which input
  decides it). The 8-bit loop does one `uqadd` per 16 bytes and keeps up with
  the copy at every size. A float clamp that the compiler can turn into
  `fmin`/`fmax` was not tried.
- **The blur is compute-bound for both types**, at about the same speed at
  every size. Per neighbour `float` is a little faster than 8-bit (1.1 to 1.6
  against 0.9 to 1.3 billion a second), as in v4 and v8. v11 measured 1.6 to
  1.9 billion for 8-bit; the busy machine is the likely reason for the lower
  numbers here.

## Threads (v10)

3840 × 2160, on the thread pool, wall-clock milliseconds.

| Threads | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|---|
| 8-bit brightness | 1.40 | 0.731 | 0.995 | 0.922 | 0.916 | 0.738 |
| `float` brightness | 6.97 | 5.34 | 5.24 | 4.62 | 4.32 | 4.11 |
| 8-bit grayscale | 2.70 | 1.46 | 1.11 | 1.63 | 1.41 | 1.52 |
| `float` grayscale | 4.87 | 5.27 | 5.43 | 4.22 | 4.47 | 5.39 |
| 8-bit blur, radius 2 | 241 | 131 | 115 | 84.1 | 66.6 | 70.1 |
| `float` blur, radius 2 | 185 | 133 | 112 | 57.2 | 57.9 | 66.9 |

- **The `float` pixelwise filters gain little from threads.** Brightness gets
  1.7 times faster with six threads, grayscale stays between 4.2 and 5.4 ms at
  every count. One thread already moves the 2 × 99.5 MB at 27 to 38 GiB/s, close
  to what a copy reaches; the best `float` brightness, 4.11 ms on six threads,
  is 45 GiB/s. More cores cannot read the memory faster than the memory can
  deliver. (The chip's top memory speed was not measured, so "close to the
  limit" rests on the copy alone.)
- **The blur gains as much as for 8-bit**: 3.2 times on four or five threads
  (8-bit: 3.6 times on five). It does much work per byte, so the type of the
  channels does not change how it scales.
- The 8-bit pixelwise filters gain 1.9 to 2.4 times at their best; their
  numbers jump between thread counts by more than the gaps between them, so I
  read nothing into the order of the counts.

## What was not done

- Planar against interleaved for the flips and the blur, and the histogram
  (which counts 8-bit gray levels and has no `float` version).
- A quiet machine. The ratios above are large enough to survive the noise; the
  single cells are not.
