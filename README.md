# pixelforge

[![CI](https://github.com/Pamirus/pixelforge/actions/workflows/ci.yml/badge.svg)](https://github.com/Pamirus/pixelforge/actions/workflows/ci.yml)

A small command-line photo filter program, and a lab for measuring what modern C++ techniques really cost.

pixelforge loads a photo, applies filters such as grayscale, brightness, blur or threshold, and saves the result. The program is rewritten in stages. It starts as plain C with `malloc` and `free`, then moves through RAII, move semantics, views, templates, concepts, data layout, parallelism and lazy evaluation. Each stage gets a git tag (`v0`, `v1`, …) and a benchmark, so any two stages can be compared.

**Status:** all stages are done, v0 to v12:

- v0: the C baseline
- v1: an `Image` class built on RAII
- v2: copying versus moving
- v3: views, flips and rotation
- v4: templates for 8-bit and `float` pixels, box blur
- v5: work moved to compile time
- v6: concepts, compared with `std::enable_if`
- v7: four ways to choose a filter, plus sharpen and Sobel
- v8: memory layout and the vectorization report
- v9: loops against STL algorithms and ranges, lazy filter chains
- v10: threads, a data race, a filter factory and a decorator
- v11: a script that measures every tag, memory- against compute-bound, a note on GPUs
- v12: the questions v11 left open; the first stage that made the program itself faster, by 2.4 to 9.9 times

The final write-up is in [docs/summary.md](docs/summary.md), the plan in [docs/ROADMAP.md](docs/ROADMAP.md).

## Usage

Filters run in the order given:

```sh
build/src/pixelforge images/cat-4k.jpg out.jpg --grayscale --brightness 20
```

| Option | Effect |
|---|---|
| `--grayscale` | Replaces R, G and B with their average |
| `--brightness N` | Adds N (−255 to 255) to every channel |
| `--negative` | Replaces every channel value v with 255 − v |
| `--threshold N` | Makes pixels with a gray level of at least N (0 to 255) white, the rest black |
| `--flip-horizontal` | Mirrors the image left to right |
| `--flip-vertical` | Mirrors the image top to bottom |
| `--rotate` | Turns the image 90° clockwise; repeat it for 180° or 270° |
| `--blur N` | Box blur: replaces each pixel with the average of the pixels up to N (1 to 10) away, a (2N+1) × (2N+1) square |
| `--sharpen` | Makes edges crisper: five times each pixel minus its four neighbours |
| `--sobel` | Edge detection: bright where the gray level changes fast, black in flat areas |
| `--time` | Prints how long loading, each filter and saving take |

The output format follows the extension: `.png`, `.jpg` or `.bmp`. The C baseline, `build/baseline_c/pixelforge_c`, takes the same arguments but has only grayscale and brightness.

| Original | `--grayscale` | `--brightness 60` |
|---|---|---|
| ![Original photo](docs/images/cat.jpg) | ![Grayscale](docs/images/cat-grayscale.jpg) | ![Brightness +60](docs/images/cat-brightness-60.jpg) |

| `--negative` | `--threshold 110` | `--blur 3` |
|---|---|---|
| ![Negative](docs/images/cat-negative.jpg) | ![Threshold at 110](docs/images/cat-threshold-110.jpg) | ![Box blur, radius 3](docs/images/cat-blur-3.jpg) |

Photo: "Young tabby cat keeping watch" by W.carter, CC0 ([details](images/README.md)).

## Building

Needs CMake 3.25 or newer and a C++20 compiler.

```sh
cmake -B build        # Release unless CMAKE_BUILD_TYPE says otherwise
cmake --build build
ctest --test-dir build --output-on-failure
```

The first configure downloads GoogleTest and Google Benchmark. Pass `-DPIXELFORGE_BUILD_TESTS=OFF` or `-DPIXELFORGE_BUILD_BENCHMARKS=OFF` to skip them.

## Results

Machine: Apple A18 Pro (6 cores, 8 GB), Apple Clang 21, Release build (`-O3`). On this laptop timings vary from run to run and even more from day to day: on 2026-11-13 the v0 benchmark gave 6.2 ms and 3.1 ms. So only rows measured in the same session are compared, and a whole table is measured again whenever a row is added.

### Filters

Time for one filter pass over the 3840 × 2160 photo (24.9 MB in memory), every tag built and timed in one session:

```sh
tools/bench_tags.py --tags v0 v1 v4 v12 --out /tmp/history
```

| Tag | Version | Grayscale | Brightness |
|---|---|---|---|
| v0 | C, `malloc`/`free` | 4.29 ms | 2.34 ms |
| v1 | C++ `Image` class: RAII, `std::vector`, exceptions | 4.29 ms | 1.82 ms |
| v4 | The same filters as templates for 8-bit and `float` pixels | 4.52 ms | 1.82 ms |
| v12 | A grayscale loop that counts pixels; brightness in 8-bit arithmetic | 1.10 ms | 0.41 ms |

The middle of three rounds of 30 passes, taken from the tag history of 2026-12-30 (all tags and the state of the machine are in the [v11 section](#measurement-v11)). The tags without a row did not make these two filters faster or slower. The first version of this table, measured on 2026-11-20 while another program kept one core busy, had 6.3, 6.1 and 6.2 ms for grayscale and 3.0, 2.5 and 2.5 ms for brightness in v0, v1 and v4: slower, but in the same order.

- **Grayscale** is the same in C and C++. Keeping the pixels in a class with a `std::vector` costs nothing measurable.
- **The v4 templates** cost nothing either. For 8-bit pixels the compiler turns them into exactly the same machine code as the v1 functions, instruction for instruction, so the v4 row differs from the v1 row only by noise.
- **Brightness** was 16 to 22% faster in C++ in every round of the first measurement, and 22% in this one. Both versions process 16 bytes at a time, but their inner loops differ. In C++, `std::clamp(v, 0, 255)` becomes four max and four min instructions for each 16 bytes, on vectors of four 32-bit numbers (the bytes are widened first; this sentence first said one max and one min, which the assembly does not show, see [docs/memory-vs-compute.md](docs/memory-vs-compute.md)). In C, the two `if`s in `clamp_to_byte` become a mask and extra shuffle steps: 23 instructions per 16 bytes instead of 19. That is the likely cause, and it comes from the code the compiler chose, not from the language. Stage v9 compares assembly in detail.
- **Grayscale takes more than twice as long as brightness**, although both touch the same 24.9 MB. The compiler did not vectorize the grayscale loop: it handles one 3-byte pixel per turn, while the brightness loop works on 16 bytes at a time. Stage v8 looks into why, and v12 fixes it.

### Copying versus moving (v2)

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_repetitions=5
```

| Operation on a 3840 × 2160 image (24.9 MB) | Time |
|---|---|
| Copy into a new image | 0.9 ms |
| Copy into an existing image of the same size | 1.0 ms |
| Copy into a new image, first time in a fresh process | 5.5 ms |
| Move to another image and back (two moves) | 1.5 ns |

Measured on 2026-11-18. The first-copy row is the median of five separate processes, which ranged from 3.8 to 9.2 ms; each other row is the middle of three runs of five repetitions. Between repetitions the times varied by 10 to 20%, so 0.9 and 1.0 ms count as the same.

- **A move costs about a nanosecond, whatever the image size.** It hands over a pointer and two sizes; the 24.9 MB stay where they are. A copy reads and writes all of them, which takes about a million times longer.
- **A repeated copy into a new image costs no more than one into an existing image**, although it allocates 24.9 MB each time. macOS's allocator keeps the large block the previous copy freed and hands it out again with its memory pages already in place. With that cache turned off (`MallocLargeCache=0`), the same copy took 2.75 ms.
- **The first copy in a process is the slow one.** Its memory is new, and the system sets up each 16 KB page the first time it is written: about 1,500 pages for one image.
- **Which returns copy and which move** is checked in [tests/return_value_test.cpp](tests/return_value_test.cpp). Returning a temporary or a single named image costs nothing; `return std::move(image)` costs a move; `return first ? a : b` costs a copy.

### Views, flips and rotation (v3)

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_filter='crop|flip|rotate' --benchmark_repetitions=5
```

| Operation on a 3840 × 2160 image (24.9 MB) | Time |
|---|---|
| Crop the middle quarter as an `ImageView` | 2.8 ns |
| Copy that crop (1920 × 1080, 6.2 MB) into a new image | 0.33 ms |
| Flip top to bottom (`--flip-vertical`) | 0.72 ms |
| Flip left to right (`--flip-horizontal`) | 10.5 ms |
| Rotate 90° into a new image (`--rotate`) | 16.1 ms |

Measured on 2026-11-19; each row is the middle of three runs of five repetitions. Between the runs the same row varied by as much as 60% (the vertical flip took 0.67 to 1.05 ms), so the numbers are rough, but the gaps between the rows are much larger.

- **A crop costs a few nanoseconds, whatever its size.** It works out one pointer and checks four numbers. Copying the same region takes about 100,000 times longer, so a crop is copied only when it has to outlive the image or be saved on its own.
- **The two flips move the same 24.9 MB, but the vertical one is about 15 times faster.** It swaps whole rows, and the compiler turns that into 32-byte vector loads and stores. The horizontal flip swaps one 3-byte pixel at a time, with single-byte loads and stores. That is the likely cause; stage v8 measures it. *Update (v12): true only for the function called on its own. The command line's `--flip-vertical` swapped one byte at a time at every tag until v12 and was about as slow as the horizontal flip; see the v11 section.*
- **The rotation is the slowest, although it also reads and writes each byte once.** It builds each row of the result from a column of the image, so consecutive reads are a whole row (11,520 bytes) apart instead of next to each other. It also allocates the new image each time. Stage v8 is about this kind of memory access order. *Update (v12): tested; the order costs about half of the time, see below.*

**Update (v12): the rotation's access order.** [benchmarks/rotation.cpp](benchmarks/rotation.cpp) times the same rotation with the pixels visited in different orders. The new versions share one inner loop, with the same 7 or 8 instructions per pixel, so only the order differs. The 64 × 64 image (12 KB) fits in the fastest cache, where the order should not matter. Measured on 2026-12-05 (10:35 to 10:40) on a **quiet machine**: `wait_idle` saw quiet, other work on the machine paused its `godot` runs, and only macOS services used a core now and then; wall-clock time matched CPU time. The middle of three medians of five repetitions in random order, 8-bit pixels:

| Version | 3840 × 2160 | per pixel | 64 × 64 | per pixel |
|---|---|---|---|---|
| Copy into a new image (reference) | 0.676 ms | 0.08 ns | 0.196 µs | 0.05 ns |
| Only allocating the result | 0.273 ms | | 0.189 µs | |
| v3 loop: a row of the result from a column of the image | 13.6 ms | 1.64 ns | 3.79 µs | 0.93 ns |
| New loop, the same order | 9.79 ms | 1.18 ns | 1.67 µs | 0.41 ns |
| New loop, a row of the image into a column of the result | 8.26 ms | 1.00 ns | 1.67 µs | 0.41 ns |
| New loop, in blocks of 16 × 16 pixels | 5.22 ms | 0.63 ns | 1.79 µs | 0.44 ns |

Blocks of 4, 8, 32, 64, 128 and 256 pixels took 6.02, 5.01, 5.62, 5.77, 5.71 and 6.83 ms. On `float` pixels (99.5 MB) the v3 loop took 22.8 ms, the new loop in its order 17.8 ms, blocks of 8 to 64 pixels 12.2 to 13.4 ms, and a copy 3.94 ms.

- **The v3 explanation holds, for about half of the time.** In the cache every order of the new loop costs the same, 0.41 to 0.44 ns per pixel. On the 4K image the column order costs 1.18 ns, 2.9 times as much, and blocks bring it down to 0.63 ns with the same instructions: 1.9 times faster than the column order. A block reads only 16 rows of the image, whose lines can stay in the fastest cache from one column to the next; a whole column touches 2160 rows, about 270 KB of 128-byte lines, more than that cache holds, so they are likely gone when the next column needs them (my reading; I have no hardware counters to show it).
- **The other part was the v3 code.** Even in the cache it takes 2.3 times as long per pixel as the new loop (0.93 against 0.41 ns). Its assembly reads the image's data pointer and size back from memory after every pixel, because the copy of a pixel is a byte copy, which may change any object: the aliasing problem of v9 and v10 once more. On the 4K image that is 13.6 against 9.79 ms.
- **Writing a column costs less than reading one** (8.26 against 9.79 ms). My guess, not tested: a core does not wait for its stores, which go through the store buffer, while a load that misses the cache stops the loop.
- **Allocating the result is not the problem** (0.27 ms of 13.6).
- **`rotate_90`, and so `--rotate`, now works in 16 × 16 blocks: 2.6 times faster for 8-bit (13.6 to 5.22 ms) and 1.7 times for `float` (22.8 to 13.4 ms).** It is still 7.7 times slower than a copy (9 times in the cache), so what is left is instructions: 7 or 8 per pixel to move 3 bytes, where a copy moves 16 or more per instruction. A rotation that transposes blocks inside vector registers (NEON) was not tried.

### Pixel types and blur (v4)

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_filter='grayscale|brightness|convert|blur' --benchmark_repetitions=5
```

| Operation on a 3840 × 2160 image | 8-bit pixels (24.9 MB) | `float` pixels (99.5 MB) |
|---|---|---|
| Grayscale | 6.1 ms | 5.7 ms |
| Brightness +20 | 2.7 ms | 3.8 ms |
| Convert into a new image of the other type | 5.2 ms | 5.6 ms |
| Box blur, radius 1 (3 × 3 window) | 74 ms | 67 ms |
| Box blur, radius 2 (5 × 5 window) | 210 ms | 170 ms |
| Box blur, radius 5 (11 × 11 window) | 840 ms | 850 ms |

Measured on 2026-11-20, right after the filter table above; each cell is the middle of three runs of five repetitions. Between the runs the same cell varied by as much as 65% (converting to 8-bit took 5.4 to 9.0 ms), so only large gaps mean something.

- **Grayscale takes no longer on `float` pixels, although they are four times the bytes.** The compiler vectorized neither version: both loops handle one pixel per turn, with three loads, the average and three stores. So the time follows the number of pixels, not the number of bytes. *Update (v12): since the grayscale loop counts pixels, both versions are vectorized, and `float` takes 2.4 times as long as 8-bit (5.97 against 2.54 ms on a busy machine, [docs/float-images.md](docs/float-images.md)).*
- **Brightness is vectorized for both types and takes 40% longer on `float` pixels.** For four times the bytes, that is 26 GB/s instead of 9 GB/s.
- **Converting to `float` and back costs about 11 ms, nearly twice a grayscale pass.** That is worth paying for a chain of filters, converted once at each end, because no filter in the chain rounds its result; for one quick filter it is not.
- **The blur takes more than ten times as long as grayscale even at radius 1, and its time grows with the window, not the radius.** From radius 1 to 5 the window grows from 9 to 121 pixels and the time by 11 to 13 times. Every pixel reads its whole window, at just under 1 ns per neighbour. Stage v8 moves the border checks out of the inner loop.
- **The blur takes about as long on `float` pixels as on 8-bit ones**, so memory traffic is not what limits it; the work for each neighbour is.

### Compile time (v5)

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_filter='blur|brightness' --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

| Operation on a 3840 × 2160 image | v4: chosen at run time | v5: fixed at compile time |
|---|---|---|
| Box blur 3 × 3, 8-bit pixels | 105 ms | 69 ms |
| Box blur 5 × 5, 8-bit pixels | 250 ms | 145 ms |
| Box blur 11 × 11, 8-bit pixels | 1,210 ms | 930 ms |
| Box blur 3 × 3, `float` pixels | 119 ms | 50 ms |
| Box blur 5 × 5, `float` pixels | 310 ms | 121 ms |
| Box blur 11 × 11, `float` pixels | 1,270 ms | 670 ms |
| Brightness +20, 8-bit pixels: computed, or looked up in a table | 4.7 ms | 11.9 ms |

The v4 column is `box_blur(image, radius)` and the computed brightness; the v5 column is `Blur<Size>` and `brightness_lookup`, whose table comes from the `constexpr` function `brightness_table`. Measured on 2026-11-21, shortly after midnight, while other programs kept about two of the six cores busy; each cell is the middle of three runs of five repetitions. So the times are higher than in the v4 table, and between runs the same cell varied by more than 80%. To keep the comparison fair, the repetitions of all rows ran in random order, and in every run each v5 blur was faster and the table slower than its v4 counterpart.

- **Fixing the blur size at compile time made the blur 1.3 to 2.6 times faster**, least for the largest window. For `Blur<3>` the compiler unrolls the whole 3 × 3 window: on 8-bit pixels its code has 33 single-byte loads, against 3 inside the loops of `box_blur`. Larger windows are unrolled only in part (18 loads for 11 × 11), and gain less. The price is that every size is separate code and must be known when the program is compiled, so `--blur N` keeps the run-time version.
- **The lookup table made brightness about 2.5 times slower.** The computed version is vectorized: it loads 16 bytes at a time, widens them to 32 bits and clamps them with four max and four min on four-lane vectors (the first version of this sentence said one max and one min). A table lookup cannot be vectorized this way, so that loop loads each byte, loads its table entry and stores it, one byte at a time. Building the table takes 256 steps and does not matter. A table would pay off for a costlier formula per value, such as a gamma curve.

The differences between 8-bit and `float` channels, such as rounding and the largest value, live in one traits class, [channel_traits.hpp](include/pixelforge/detail/channel_traits.hpp). Up to v4 it had one specialization per type; v5 makes it a single template whose functions choose their 8-bit or `float` code with `if constexpr`. The compiler throws the other branch away, and the filters compile to the same object file as before, byte for byte.

For two types that differ in a few short functions, the `if constexpr` version reads better: each operation shows both versions next to each other, so the differences are easy to see. The specializations still have two advantages. Each type's rules are in one block, and the type aliases stay plain (`using Work = int;` instead of `std::conditional_t<is_8_bit, int, float>`). A third channel type, such as 16-bit, would also be a new specialization that leaves the others alone, while with `if constexpr` it would add a branch to every function.

### Concepts (v6)

The filter chain `apply(image, filters...)` accepts only types that have a `const` member `apply(image)`. It is written twice: `apply_enable_if` with `std::enable_if` and a `std::void_t` trait, and `apply` with the concept `FilterFor<F, T>`. Tests check at compile time that both accept and reject exactly the same types.

What differs is what the compiler says about a wrong call. Apple Clang 21 names the failing filter and the reason for the concept version (`no member named 'apply' in 'NotAFilter'`), and only the filter for the `enable_if` one. g++ 15.2 reports the concept as one unit over all the filters, without the filter or the reason, but still better than the `enable_if` version, which ends inside `<type_traits>` with `no type named 'type' in 'struct std::enable_if<false, void>'`. So the difference between the two compilers was larger than the difference between the two techniques. The messages and a script to reproduce them are in [docs/error-messages](docs/error-messages/README.md).

### Polymorphism (v7)

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_filter='chain|call' --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

Three filters (brightness, grayscale, negative) are written once as small function objects in [poly.hpp](include/pixelforge/poly.hpp), and four ways of choosing which one runs wrap the same loops: a `virtual` function, CRTP, a `std::variant` and a `std::function`. The benchmark applies all three in a row to a tiny image, where the cost of finding the filter would show, and to the 4K image.

| Chain of three filters | 16 × 9 pixels (432 bytes) | 3840 × 2160 |
|---|---|---|
| Called by name, nothing chosen | 114 ns | 6.4 ms |
| CRTP | 113 ns | 6.5 ms |
| `virtual` | 123 ns | 7.0 ms |
| `std::variant` | 123 ns | 7.1 ms |
| `std::function` | 123 ns | 7.1 ms |

Measured on 2026-11-21, 16:55 to 16:58; each cell is the middle of three runs of five repetitions, with the repetitions of all rows in random order. The machine did not get quiet: for 15 minutes before the runs, background services (`mobileassetd`, `coreduetd`) used 25 to 40% of a core, and right after the runs the busiest process used 0.6%. Between the runs, the same cell varied by up to 8% (the direct call took 112 to 121 ns), which is as much as most of the gaps.

- **The four ways cost about the same.** On the tiny image the whole difference between the fastest and the slowest is 10 ns for three calls, and that is in the range of the run-to-run spread. Even the real cost of an indirect call is a few nanoseconds, against loops that take 24.9 MB of work or more on a photo.
- **The 4K gaps of about 10% are not the cost of the calls.** Three calls cost nanoseconds and the gap is half a millisecond. When the compiler can see the loops (the first two rows), it may optimize them differently from loops it reaches through a pointer. That is a guess; the assembly of the loops was not compared.
- **What the four ways allow differs more than what they cost.** `virtual` and `std::function` build a list at run time and accept new filters without changing the code that applies them; `std::variant` also builds a list at run time but needs the whole set of filters named in one place; CRTP needs the chain written out in the code and has no common base class, but its filters also fit the v5 chain (`apply(image, filters...)`). The command line needs a run-time list, so the filters in `filters.hpp` stay `virtual`.
- **`final` does devirtualize, and it helps little.** One call through a pointer that the compiler cannot see through took 9.5 to 10.0 ns when the class could have subclasses, and 9.35 to 9.50 ns when the class is `final`. In the assembly (Apple Clang 21), the first has one indirect call (`blr`) and the second none: the compiler calls the function directly and inlines it. The gain is about half a nanosecond, because a well-predicted indirect call is cheap on this processor. This answers the question left open in v5: the `apply` of the filter classes is devirtualized only where the compiler knows the object has a `final` class.

`--sharpen` and `--sobel` are new as well: a 3 × 3 sharpening kernel and the Sobel edge detector, which draws only the places where the gray level changes fast.

### Memory layout (v8)

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_filter='planar|interleaved|flip|clipped' --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

All numbers are for the 3840 × 2160, 8-bit image, the middle of three runs of five repetitions with the repetitions in random order. The machine was **not quiet** in the layout and flip runs: VS Code's `cpptools` used about 96% of one core during both (and `godot` 99% at the end of the flip run), so those two tables are noisier than the blur table, which was measured on 2026-11-22 after about five minutes of waiting for quiet.

**Interleaved against planar** (`PlanarImage` keeps three planes `RRR…GGG…BBB…` in one block; measured 2026-11-21, 21:42 to 21:44):

| Operation | Interleaved `Image` | Planar `PlanarImage` |
|---|---|---|
| Grayscale | 7.00 ms | 2.92 ms (2.4×) |
| Brightness, all channels | 2.77 ms | 2.75 ms |
| Brighten only the red channel | 4.43 ms | 1.01 ms (4.4×) |
| Convert to the other layout | 1.42 ms | 1.38 ms |

**Flips** (2026-11-21, 22:48 to 22:49):

| Operation | Time |
|---|---|
| Copy into an existing image (reference) | 0.96 ms |
| Vertical flip | 0.90 ms |
| Horizontal flip, pixel by pixel | 7.78 ms |
| Horizontal flip, 16-pixel blocks | 5.52 ms |

**Box blur with the window clipped once per pixel** (`box_blur_clipped`, 2026-11-22, 11:04 to 11:07; the same pixels as `box_blur`, checked by tests):

| Radius | 8-bit `box_blur` | 8-bit clipped | `float` `box_blur` | `float` clipped |
|---|---|---|---|---|
| 1 (3 × 3) | 63.7 ms | 43.7 ms | 55.1 ms | 35.6 ms |
| 2 (5 × 5) | 174 ms | 95.4 ms | 119 ms | 80.8 ms |
| 5 (11 × 11) | 767 ms | 418 ms | 624 ms | 469 ms |

- **Planar wins when only some channels are touched, or when the loop needs all three.** Brightness over all values is the same loop over contiguous bytes in both layouts, so it takes the same time. Brightening one channel is 4.4 times faster in planar form, although the interleaved loop walks 3 times as many bytes: so the memory traffic is not all of it. The likely cause, not isolated, is that the compiler vectorizes the planar loops and not the interleaved ones. Converting costs about 1.4 ms each way, less than one interleaved grayscale, so it pays off when several channel-wise filters follow. *Update (v12): for grayscale this was mostly not the layout. With a loop that counts pixels and a division by 3 written as a multiplication, interleaved grayscale went from 6.52 to 1.82 ms and planar from 3.08 to 1.50 ms (2026-11-28, busy machine), so planar is now 1.2 times faster, not 2.4. For one channel planar is still 2.8 times faster ([docs/vectorization.md](docs/vectorization.md#update-v12-the-interleaved-loops-count-pixels)).* *Update (v12): on `float` images planar helps only for one channel (2.1 times); grayscale takes the same time in both layouts, because both loops move the whole image at about the speed of a copy ([docs/float-images.md](docs/float-images.md)).*
- **The grayscale loop is not vectorized because of its shape, not its layout.** The report ([docs/vectorization.md](docs/vectorization.md)) says "uncountable loop": the counter steps by 3 and could wrap. A separate test function that counts pixels instead of bytes vectorizes. I did not put that change in the library, and I did not measure how much faster it is. *Update (v12): done; see the note above.* *Update (v12): GCC's report, read next to Clang's in [docs/vectorization.md](docs/vectorization.md), vectorizes a loop that steps by 3 (`threshold` still does), so "uncountable" is a limit of Clang, not of the loop. It also shows that with GCC the vertical flip (`std::ranges::swap_ranges`) swaps one byte at a time.*
- **The earlier guess about the flips was half right.** The horizontal flip is 8.6 times slower than the vertical one in this run (the v3 table said about 15 times; the machine and the load were different, so "roughly 8 to 15 times" is what I can say). It is not the memory access pattern: both flips walk memory in order, and copying the same 24.9 MB takes about 1 ms. In the assembly the horizontal flip has no vector instruction and 12 single-byte operations per swapped pixel, so it is bound by instructions. Processing 16-pixel blocks helps only 1.4 times, because the compiler still moves bytes one at a time. A flip written with NEON reverse instructions was not tried, so "scalar code is the cause" rests on the assembly and the copy reference, not on a fast version. *Update (v12): now tried. On ARM the 8-bit flip loads 16 pixels from each end with `vld3q_u8` (which sorts them into one register per channel), reverses each register and stores them at the other end. Measured on 2026-11-29 (11:18 to 11:20) against the previous commit, the runs alternating: 6.18 ms before and 0.653 ms after (9.5 times), against 0.464 ms for the vertical flip and 0.679 ms for a copy into an existing image in the same runs. So the scalar code was the cause. Two of the three runs were quiet (`godot` under 20% of a core); in the third `godot` used about four cores and every row took about twice as long, so the numbers given, the middle of three medians, come from the quiet runs. Other processors, and `float` images, still use the plain loop.*
- **Moving the border test out of the blur gives 1.3 to 1.8 times.** Even then a 4K blur at radius 5 takes 0.4 to 0.5 s, about 0.4 ns per neighbour for 8-bit. The inner loop sums a window of only a few pixels per row, so vectorizing it has little to work with; the gain likely comes from removing the test, not from vectorization (the report was not mapped line by line to the two pixel types). A blur that adds up a running sum instead of re-reading the window was not tried. *Update (v12): now tried, see below.*
- **I have not looked at the rotation's access order yet.** The v3 text says it reads a column at a time; that was not measured in this stage. *Update (v12): measured; see the v3 section.*

**Update (v12): box blur with running sums** (`box_blur_running`). One row buffer holds, for every column, the sum over the rows of the window; moving down a row adds the entering row and subtracts the leaving one, and a second running sum slides along that buffer for each output row. A pixel then costs about four additions per channel at any radius, instead of (2r + 1)² of them. 8-bit sums are whole numbers, which are exact in any order, so the 8-bit result is the same as `box_blur_clipped`'s bit for bit: the tests check radii 0 to 10 and 100 on small images of many shapes, and I also compared both on `images/cat-4k.jpg` for radii 1 to 10, all identical. `float` sums are kept in `double` and agree with the other blurs to within 1e-6, not exactly, because the order of the additions differs. `--blur` and `BoxBlur` now use this version.

Measured on 2026-11-29 (19:17 to 19:23), 3840 × 2160, the middle of three medians of five repetitions, **on a busy machine**: `godot` used one core at 99% and a second at 20 to 84% through all three runs, so the absolute numbers are high (a single short run earlier the same day, under a different load, gave about 19 ms for every 8-bit radius).

| Radius | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 |
|---|---|---|---|---|---|---|---|---|---|---|
| 8-bit `box_blur_clipped` (ms) | 59.8 | 132 | 245 | 389 | 586 | 817 | 1090 | 1063 | 1338 | 1737 |
| 8-bit `box_blur_running` (ms) | 30.4 | 32.2 | 32.5 | 33.0 | 32.4 | 27.9 | 32.5 | 31.9 | 31.4 | 33.0 |
| `float` `box_blur_clipped` (ms) | 50.0 | 120 | | | 663 | | | | | 3107 |
| `float` `box_blur_running` (ms) | 35.7 | 31.0 | | | 35.6 | | | | | 33.8 |

The running version takes the same time at every radius, within the noise, so it is 2 times faster at radius 1 and about 50 times faster at radius 10 (90 times for `float`). At 30 ms it is still far from the 0.7 ms of a copy of the image. My guess for where the time goes, not profiled: the rounded mean is one 64-bit division per channel per pixel, and the sliding sum along a row is a chain of additions that each wait for the previous one.

### Zero-cost abstraction (v9)

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_filter='negative_|chain_(step|lazy)' --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

All numbers: 3840 × 2160, 8-bit, middle of three runs of five repetitions with the repetitions in random order.

**The negative three ways** ([negative_variants.hpp](include/pixelforge/negative_variants.hpp); measured 2026-11-22, 22:47 to 22:48):

| Version | Time |
|---|---|
| Raw loop | 0.70 ms |
| `std::transform` with a lambda | 0.61 ms |
| `std::ranges::copy` of a `views::transform` | 0.71 ms |

**A chain of three filters** (brightness, negative, brightness; [lazy.hpp](include/pixelforge/lazy.hpp); measured 2026-11-23, 04:05 to 04:06):

| Version | Time |
|---|---|
| Three passes in place | 5.84 ms |
| Three passes, a new image per step | 9.67 ms |
| Lazy chain, one pass from the source to a result image | 5.81 ms |

Both runs were on a machine that did not get quiet: the first with `godot`, `cpptools` and simulator services using 70 to 95% of a core each, the second with `cpptools` at 99% of one core for the whole time. Within the first table the single runs ranged from 0.57 to 1.06 ms, which is as much as the gaps.

- **The three ways of writing the negative are the same machine code in the part that matters.** [docs/abstraction-assembly.md](docs/abstraction-assembly.md) compares them: each is a loop of two 16-byte loads, four `mvn`, two stores per 64 bytes, then an 8-byte loop and a byte loop for the end; no calls, the lambda and the view are inlined. That is why the times agree. It was checked for Apple Clang 21 at `-O3`, for one filter that reads and writes the same place; GCC was not run, nor a Debug build, where the lambda and the iterators are real calls.
- **An expression template computes the whole chain in one pass, but that did not beat three in-place passes here.** The lazy chain took 5.81 ms and the three in-place passes 5.84 ms. It was 1.7 times faster than making a new image per step. I expected the single pass to win; why it does not I did not find out. Guesses, not tested: the 24.9 MB may stay partly in the cache between the in-place passes, and the lazy chain moves two buffers (source and result) where the in-place chain moves one. Float images, longer chains and an image larger than the cache were not tried. *Update (v12): tested, see below.*
- **My first lazy chain was four times slower, and the reason is a lesson about `uint8_t`.** It took 18.5 ms against 4.5 ms for the three passes. The report of the compiler said "cannot identify array bounds" and the loop was not vectorized: the loop read the source pointer and the filter objects through `this`, and a store through a `uint8_t*` may change any object, so the compiler had to read them again after every store. Copying them into local variables before the loop made it vectorize, and the time came down to the 5.8 ms above. The cause is supported by the report and by the fix, but I did not look at the slow assembly line by line.
- **Only pointwise filters can be fused this way.** Brightness and negative change a value from its own old value. A blur reads neighbours and a flip writes elsewhere, so they would need more than this chain.

**Update (v12): why the lazy chain did not win.** [benchmarks/fusion.cpp](benchmarks/fusion.cpp) runs the same chain (brightness +90, negative, brightness -40) on images 3840 pixels wide and 8 to 8640 rows high, from 92 KB, which fits in a cache, to 99.5 MB, larger than every cache macOS reports. The "v9 arithmetic" rows clamp brightness in `int`, as the library did until v12; the "8-bit" rows use the saturating byte arithmetic that `brightness` got in v12 and `lazy::Brightness` now has too. Measured on 2026-11-29 (21:12 to 21:23), the middle of three medians of five repetitions in random order, **on a busy machine**: `godot` used about three cores at 75 to 99% the whole time and `wait_idle` never saw quiet. The v9 rows are slower than in v9 itself (8.8 against 5.8 ms), so only compare rows of this table with each other.

| Rows (size) | 8 (92 KB) | 128 (1.5 MB) | 512 (5.9 MB) | 2160 (24.9 MB) | 8640 (99.5 MB) |
|---|---|---|---|---|---|
| v9 arithmetic, three passes in place | 34.5 µs | 568 µs | 2.27 ms | 11.2 ms | 41.4 ms |
| v9 arithmetic, lazy chain into another image | 30.2 µs | 489 µs | 2.03 ms | 8.84 ms | 40.0 ms |
| 8-bit, three passes in place | 8.2 µs | 173 µs | 0.72 ms | 3.36 ms | 20.2 ms |
| 8-bit, lazy chain into another image | 5.2 µs | 90 µs | 0.39 ms | 2.45 ms | 8.96 ms |
| 8-bit, lazy chain in place | 4.3 µs | 79 µs | 0.33 ms | 1.46 ms | 7.90 ms |
| `std::copy` into another image | 2.5 µs | 60 µs | 0.23 ms | 1.59 ms | 7.58 ms |
| v11 code: lazy chain into another image | 29.1 µs | 538 µs | 2.15 ms | 9.28 ms | 37.6 ms |
| v11 code: lazy chain in place | 140 µs | 2.25 ms | 9.79 ms | 40.3 ms | 158 ms |

The last two rows are from a second program built from the commit before this one, run in turn with the first (three runs each, alternating), so they saw the same load.

- **In v9 both versions were limited by their instructions, so saving memory traffic did not show.** With the `int` clamp every byte is widened to 32 bits, clamped four at a time and narrowed again; the fused loop does that twice plus the negative in 35 instructions per 16 bytes, and the three passes need 19, 19 and about 3, so about 41 (Apple Clang 21 assembly). One pass saves the second and third load and store, and little else. The size test agrees: with v9's arithmetic one byte costs 0.33 to 0.45 ns at every size, and the one pass is only 1.04 to 1.27 times faster than the three at every size, while a copy gets 2.8 times slower per byte from 92 KB to 99.5 MB. Neither guess from v9 was the reason: the cache cannot help a loop that does not wait for memory, and the second buffer costs nothing to a loop that is busy computing.
- **With 8-bit arithmetic the one pass wins, by 2.2 to 2.6 times on the largest image.** The fused loop is now five vector instructions per 16 bytes (`uqadd`, `uqsub`, `mvn`, `uqadd`, `uqsub`), so it waits for memory, and then one pass moves a third of the bytes of three. At 99.5 MB the lazy chain takes about as long as a copy (7.9 to 9.0 against 7.6 ms), and the three passes about as long as three copies. In the caches the gain is smaller, 1.6 to 2.2 times: memory is fast there, and the instructions count again. At 24.9 MB it is 1.4 times into another image and 2.3 times in place.
- **One buffer against two matters at one size only:** in place against into another image is 1.46 against 2.45 ms at 24.9 MB (1.7 times), and 1.1 to 1.2 times at the other sizes. That fits a cache effect, more of one 24.9 MB image than of two staying in the caches between calls, but I did not test it.
- **The in-place lazy chain was 4.2 to 4.8 times slower than the same chain into another image, and I had never measured it.** `assign_to` was written to allow the result to be the source. With two pointers the compiler does not know whether they overlap, so before the vector loop it checks whether the result starts less than 16 bytes after the source; if it does, a 16-byte store could change bytes the next load still needs, and it takes the byte loop. When the result *is* the source the distance is 0, so in place always ran one byte at a time: 40.3 against 9.28 ms on the 4K image. `assign_to` now has a second loop with one pointer for that case, which vectorizes. With both changes the chain in place went from 40.3 to 1.46 ms.
- **The first benchmark measured the wrong code.** With the amounts 90 and -40 written as constants in the same file, Clang knew the sign of each step and compiled even the `int` clamp of the v9 rows to `uqadd` and `uqsub`. The library's `brightness` gets its amount at run time and has to work for both signs, so the benchmark now hides the amounts from the compiler (`benchmark::DoNotOptimize`), and the v9 rows have the widening instructions again (checked in the assembly).
- Not tried: `float` images and longer chains; no hardware counters were read.

### Parallelism and patterns (v10)

```sh
build/benchmarks/pixelforge_benchmarks --benchmark_filter='parallel_|histogram_' --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

**Threads, not OpenMP.** The plan said OpenMP. Apple Clang has no `-fopenmp`, and `libomp` is not installed on the development machine, so the work is split by hand with `std::thread` ([parallel.hpp](include/pixelforge/parallel.hpp)): one equal piece per thread, the calling thread takes the last one. The idea is the same as `#pragma omp parallel for`, and it builds on both CI compilers. The Mac has six cores: two fast and four power-saving ones, so more threads do not add equal steps.

All numbers: 3840 × 2160, 8-bit, wall-clock time, the middle of three runs of five repetitions with the repetitions in random order. **The machine was not quiet in either run** (2026-11-23, 07:45 and 09:04): `cpptools` used 83 to 135% of a core, `godot` up to 83%, and `wait_idle` never saw quiet in 15 minutes. Single runs of the same cell differed by up to 30% (brightness on two threads: 9.1 to 12.0 ms), so the gaps below of less than that are not worth reading into. *Update (v12): measured again on a quieter machine, see the end of this section.*

**Filters on 1 to 6 threads** (milliseconds; the results equal the serial filters' for every thread count, checked in the tests):

| Threads | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|---|
| Brightness | 4.0 | 10.8 | 8.6 | 8.4 | 8.6 | 7.7 |
| Grayscale | 4.5 | 8.1 | 7.5 | 6.1 | 6.0 | 5.0 |
| Blur, radius 2 | 210 | 116 | 95 | 84 | 76 | 77 |

**Histogram of the gray levels** (milliseconds; "noise" is a pseudo-random image, "flat" has one gray level everywhere; the serial version takes 8.4 and 8.0):

| Version | Image | 1 thread | 2 | 4 | 6 |
|---|---|---|---|---|---|
| Racy (plain `++` on shared counters) | noise | 7.7 | 22.4 | 30.8 | 30.3 |
| Racy | flat | 8.6 | 11.2 | 6.4 | 6.9 |
| Atomic counters | noise | 11.4 | 55.5 | 136 | 83.4 |
| Atomic counters | flat | 23.3 | 50.1 | 92.6 | 128 |
| Private counters per thread | noise | 8.3 | 6.2 | 3.4 | 3.3 |
| Private counters per thread | flat | 8.9 | 7.1 | 4.8 | 4.8 |
| Private counters, laid out for false sharing | noise | 9.3 | 22.0 | 22.8 | 18.7 |
| Private counters, laid out for false sharing | flat | 9.5 | 10.6 | 6.6 | 5.8 |

- **Only the blur gets faster with threads, and only 2.5 to 2.8 times with five or six.** The blur does a lot of work per byte, so the threads do not wait for memory. Brightness and grayscale are the opposite: one thread already finishes a pass in 4 to 5 ms, and with more threads they got *slower*. My guess is the cost of starting new threads on every call; I did not test it, and a thread pool that is started once might change it. *Update (v12): the guess was wrong; see below.* (I first guessed six cores sharing the memory as well, but stage v11 found that the library's brightness uses only about a third of the memory speed, see [docs/memory-vs-compute.md](docs/memory-vs-compute.md).)
- **The racy histogram loses counts.** It is undefined behaviour and was written only to be measured. On a flat 1000 × 1000 image with four threads it counted 233,009, 493,361 and 405,121 of 1,000,000 pixels in three runs. In the 4K benchmark it lost 1.2 to 2.8 million of 8.3 million counts on the noise image and 4 to 6 million on the flat one; the lost number changes from run to run. ThreadSanitizer reports the race in this version and in none of the others. The tests do not call it, because a test that needs a race to go wrong would be flaky.
- **Atomic counters are correct and the slowest.** Every `++` is one atomic instruction on a counter that other cores also want, and from two threads on the version is slower than the serial one, up to 16 times (136 ms against 8.4 ms) on the noise image.
- **Private counters, merged at the end, are the fastest and the only version that scales:** 3.3 ms on six threads, 2.6 times faster than the serial 8.4 ms, not 6 times. They are correct, and ThreadSanitizer finds nothing.
- **False sharing costs a lot on the noise image: 18.7 to 22.8 ms against 3.3 to 6.2 ms for the same counters laid out one array per thread.** In that layout the counters of one gray level for all threads sit next to each other, so one 64-byte cache line holds counters of several threads and a write by one core invalidates the line in the others.
- **I cannot explain one result.** On the *flat* image the same bad layout is fast (5.8 ms on six threads), and so is the racy version (6.4 ms). I expected the opposite: all threads add to the same few counters, and these should fight the most. I did not find the reason and will not make one up. The machine was busy, and I measured each of these cells in three runs only. *Update (v12): explained, see below.*

**Update (v12): why brightness and grayscale got slower with threads.** I added a [thread pool](include/pixelforge/thread_pool.hpp) that starts its threads once and wakes them through a condition variable for every call, and overloads of the three filters that run on it. Measured on 2026-11-29 (16:17 to 16:28) on a **busy machine** (`godot` used one to three cores; `wait_idle` never saw quiet), with the v10 tag rebuilt and run in turn with today's code; milliseconds, the middle of three medians:

| Threads | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|---|
| v10 brightness, new threads | 2.88 | 7.00 | 6.68 | 6.21 | 5.05 | 4.53 |
| v10 grayscale, new threads | 3.02 | 5.03 | 4.91 | 4.84 | 3.81 | 3.88 |
| Brightness, new threads | 0.653 | 0.431 | 0.481 | 0.423 | 0.447 | 0.384 |
| Brightness, pool | 0.632 | 0.483 | 0.422 | 0.484 | 0.512 | 0.413 |
| Grayscale, new threads | 1.72 | 1.32 | 0.922 | 0.797 | 0.843 | 0.844 |
| Grayscale, pool | 1.70 | 1.19 | 0.914 | 0.704 | 0.705 | 0.769 |
| Blur radius 2, new threads | 134 | 83.4 | 65.7 | 54.7 | 53.0 | 47.0 |
| Blur radius 2, pool | 133 | 83.9 | 67.5 | 55.2 | 54.6 | 51.8 |
| An empty call, new threads (µs) | 0 | 21.8 | 37.5 | 51.1 | 63.4 | 74.0 |
| An empty call, pool (µs) | 0 | 9.19 | 11.1 | 14.8 | 17.9 | 19.9 |

- **Starting threads is not the cost.** It takes 22 to 74 µs per call, and waking the pool 9 to 20 µs, while the v10 slowdown is about 4 ms. The pool and new threads give the same filter times within the noise.
- **The cause was that the code on the worker threads was not vectorized.** `std::thread` copies the lambda into memory of its own, and the worker reads the captured pointer from there. A store through a `std::uint8_t*` may change any object, the lambda's captured pointer included, so the compiler read the pointer and the brightness step again after every byte and did the loop one byte at a time (the v10 worker's assembly has no vector instruction; the piece the calling thread did itself was vectorized). On two threads, half of the image went through the scalar code. This is the same aliasing problem the lazy chain had in v9.
- **It is gone in today's code, for two reasons.** Brightness now calls `brighten_bytes(p + begin, ...)`, which receives the pointer as an argument. Grayscale had the problem until this stage: before a one-line fix (a local copy of the captured pointer) it took 1.5 to 1.8 ms on one thread and 3.5 to 4.6 ms on two, and on the pool 8 to 19 ms even on one thread, because the pool passes the lambda's address to a `std::function`. With the copy, its worker code has `ld3` and vector arithmetic, and it scales to 0.7 to 0.85 ms on four to six threads.
- **The pool stays in the library, but it does not change these numbers.** It would matter for small images, where 20 to 75 µs per call is a large share. The histogram loops do not have the problem: their worker loops read nothing through the lambda object inside the loop (checked in the assembly later in v12).
- **On `float` images (also v12) brightness and grayscale gain at most 1.7 times from threads**, because one thread already moves the 99.5 MB at close to the speed of a copy; the blur gains 3.2 times, as for 8-bit ([docs/float-images.md](docs/float-images.md)).

**Update (v12): why the false-sharing layout was fast on the flat image.** [benchmarks/sharing.cpp](benchmarks/sharing.cpp) counts 4K images with 1, 2, 4, 16, 64 or 256 gray levels, picked at random for every pixel, and one more image where each thread's piece has a gray level of its own, 40 levels from the next, so that no two threads ever touch the same cache line. Measured on 2026-11-30 (18:47 to 18:57), milliseconds, the middle of three medians of five repetitions in random order, **on a busy machine**: `godot` used one to two cores and `cpptools` about half of one; `wait_idle` never saw quiet. The one-thread times are more than twice those of v10 (19 against 8.3 ms); the A18 Pro has two performance cores and `godot` held much of them, so the single thread probably ran on an efficiency core, which is a guess. Compare within a row of threads, not with v10.

| Version | Threads | Own level per thread | 1 level | 2 | 4 | 16 | 64 | 256 |
|---|---|---|---|---|---|---|---|---|
| Private counters | 1 | 20.1 | 23.1 | 34.1 | 24.0 | 21.8 | 18.6 | 18.9 |
| Private counters | 2 | 12.4 | 15.9 | 21.6 | 13.1 | 13.2 | 12.3 | 10.7 |
| Private counters | 6 | 6.82 | 6.94 | 9.83 | 7.54 | 5.36 | 5.59 | 5.41 |
| Laid out for false sharing | 1 | 19.5 | 22.6 | 38.2 | 30.3 | 20.4 | 15.5 | 19.7 |
| Laid out for false sharing | 2 | 15.3 | 19.2 | 25.9 | 21.7 | 22.5 | 21.6 | 25.9 |
| Laid out for false sharing | 6 | 7.17 | 9.00 | 14.1 | 16.2 | 24.9 | 22.9 | 18.4 |
| Atomic counters | 1 | 43.3 | 40.6 | | | | | 24.8 |
| Atomic counters | 2 | 26.5 | 42.3 | | | | | 34.0 |
| Atomic counters | 6 | 11.0 | 113 | | | | | 91.0 |

- **On six threads the bad layout costs 1.3 times with one level and 4.1 to 4.6 times with 16 or 64** (on two threads 1.2 times up to four levels, 1.7 to 2.4 times from 16 on). With one level all six threads write into the same one or two cache lines the whole time, which is the most sharing there can be, and yet it costs least. So the number of threads on a line is not what makes false sharing expensive here. What changes with the number of levels is whether a thread adds to the *same* counter again and again or jumps between counters.
- **The likely reason is that a core reads back its own pending store.** A store first goes into the core's store buffer and is written to the cache when the core owns the line. A load from the same address takes its value straight from that buffer (store-to-load forwarding) and does not need the line. On the flat image every load of a thread is from the address it has just written, so the thread keeps counting while the line moves between the cores in the background. With 16 or more levels the load is usually from a counter written long ago; it has to come from the cache, and another core has taken the line in the meantime to write its own counter of that level. The data fit this, and the next point is a test of it, but I did not observe the store buffer itself (no hardware counters).
- **Atomic adds cannot do that, and for them one shared counter is the worst case, as I first expected for all layouts.** An atomic add (`ldadd`) is done on the line itself, so every add has to get the line. On six threads, adding to one shared counter takes 113 ms against 11.0 ms when each thread has a counter of its own. The plain stores of the false-sharing layout on one line took 9.00 against 7.17 ms. The same sharing costs ten times with atomics and 1.3 times with plain stores, which is what the forwarding explanation predicts.
- **The racy version on the flat image fits the same picture.** It was fast in v10 (6.4 ms on six threads) and lost half or more of the counts (4 to 6 of 8.3 million): that is what happens if every core keeps adding to the value in its own store buffer and writes it over the counts of the others.
- **A side result I cannot explain: two random levels are the slowest for one thread** (private counters: 34 ms against 19 to 24 ms for the other images). The false-sharing layout on one thread is the same code, and its row differs from the first by up to 25% at four levels, which shows how noisy these runs were. Then the next pixel adds to the counter of the last one half of the time, at random. My guess is the core's prediction of whether a load depends on an earlier store, which can be learned for "always" (one level) and "almost never" (256 levels) but not for a coin toss. I did not test it.

**Update (v12): the thread and histogram tables on a quieter machine.** Measured on 2026-12-30 (06:17 to 06:42), the v10 tag's own benchmark and today's in turn, milliseconds, the middle of three medians of five repetitions in random order. This time `godot` and `cpptools` were not running and `wait_idle` saw quiet before the start, but macOS then used the idle machine for work of its own: photo analysis and Spotlight took up to two cores during the first v10 run and parts of today's three runs. The second and third v10 runs were almost undisturbed; half of their cells differ by less than 1%, the worst by 8%. Today's three runs differ by about 9%, the worst cell by 23%.

| Threads | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|---|
| v10 brightness, new threads | 2.10 | 4.81 | 4.33 | 4.37 | 3.83 | 3.60 |
| v10 grayscale, new threads | 2.36 | 3.11 | 3.06 | 2.90 | 2.70 | 2.53 |
| v10 blur radius 2, new threads | 105 | 66.3 | 54.9 | 47.4 | 43.3 | 39.0 |
| Brightness, new threads | 0.471 | 0.361 | 0.305 | 0.284 | 0.293 | 0.281 |
| Brightness, pool | 0.492 | 0.351 | 0.270 | 0.257 | 0.256 | 0.244 |
| Grayscale, new threads | 1.27 | 0.966 | 0.774 | 0.618 | 0.557 | 0.537 |
| Grayscale, pool | 1.34 | 0.862 | 0.804 | 0.607 | 0.547 | 0.458 |
| Blur radius 2, new threads | 108 | 71.9 | 59.2 | 49.2 | 44.6 | 40.6 |
| Blur radius 2, pool | 106 | 67.2 | 57.4 | 50.0 | 43.8 | 40.2 |
| An empty call, new threads (µs) | 0 | 11.8 | 21.3 | 35.9 | 44.4 | 49.6 |
| An empty call, pool (µs) | 0 | 3.12 | 8.46 | 11.5 | 11.9 | 16.0 |

The histogram, from the v10 program (its code has not changed since); the serial version takes 5.38 ms on the noise image and 4.93 on the flat one:

| Version | Image | 1 thread | 2 | 4 | 6 |
|---|---|---|---|---|---|
| Racy (plain `++` on shared counters) | noise | 5.30 | 16.0 | 30.1 | 30.4 |
| Racy | flat | 4.77 | 9.24 | 5.35 | 3.95 |
| Atomic counters | noise | 7.10 | 77.8 | 154 | 126 |
| Atomic counters | flat | 15.6 | 46.7 | 127 | 163 |
| Private counters per thread | noise | 5.38 | 4.01 | 2.67 | 1.84 |
| Private counters per thread | flat | 4.91 | 3.44 | 2.73 | 2.29 |
| Private counters, laid out for false sharing | noise | 5.81 | 18.2 | 20.9 | 16.8 |
| Private counters, laid out for false sharing | flat | 5.12 | 8.79 | 5.25 | 3.89 |

- **What held.** v10's blur gains 2.7 times on six threads, as before. v10's brightness and grayscale are still slower on two to six threads than on one, so that was never the busy machine. Private counters are still the only histogram that is correct and gets faster, now 2.9 times on the noise image (2.6 before) and 2.2 on the flat one.
- **Atomic counters look worse: up to 33 times slower than the serial version, not 16.** The serial version takes 5 ms instead of 8, but the atomic one did not get faster on a free machine: 126 to 163 ms on four and six threads, against 83 to 136 before. False sharing on the noise image costs 4.5 to 9.1 times the private counters, against 3.5 to 6.7, for the same reason. My guess is that on the busy machine the threads often did not run at the same moment and so fought less; I did not test it. The racy version fits: it now loses 2.4 to 3.9 million counts on the noise image and 4.2 to 6.8 million on the flat one, more than before.
- **Today's grayscale gains more from threads than the busy machine showed:** 2.4 times on six new threads and 2.9 on the pool, against 2.0 and 2.2. It keeps gaining up to six threads, where the earlier table stopped at four. Brightness gains 1.7 and 2.0 times.
- **One cell needs a second look.** On the flat image with *two* threads the false-sharing layout costs 2.6 times the private counters and is slower than one thread; the v10 table said 1.5 times and the gray-level table above 1.2. On six threads it is 1.7 times, against 9.1 on the noise image, so the comparison that the store-buffer explanation was made for still holds there. I did not repeat the gray-level table.

**Two patterns, with no timing.** [factory.hpp](include/pixelforge/factory.hpp) is a table with one row per filter (name, whether it takes a number, the range, how to build it) in place of the ten `else if` branches of `main.cpp`; `make_filter("blur", 3)` builds from a name, and the messages and exit codes of the command line did not change. [timed_filter.hpp](include/pixelforge/timed_filter.hpp) is a decorator: a `Filter` that holds another `Filter`, applies it inside a `ScopedTimer` and reports its description, so the loop that runs the filters does not ask whether `--time` is on.

### Measurement (v11)

[tools/bench_tags.py](tools/bench_tags.py) builds every tag in its own directory and times grayscale and brightness at each, three rounds one after the other; the result is in [docs/history/](docs/history/history.csv), with the chart [history.svg](docs/history/history.svg). Measured on 2026-11-23 on a busy machine (`godot` and `cpptools` used most of a core before every round): from v0 to v10 nothing real changed for these two filters. The lowest rounds go from 9.7 to 8.9 ms for grayscale and from 4.3 to 3.6 ms for brightness. The middle values of v7 to v10 are higher (12 to 13 ms for grayscale) but come with spreads from 9 to 13 ms, which I take for noise from the busy machine and did not confirm on a quiet one (*update (v12): confirmed, see below*). The C++ rewrite costs nothing against C: 9.8 against 10.0 ms for grayscale. Only these two filters are in the history, because only these two were timed by the program of every tag. *Update (v12): the history now has six filters, and the files in docs/history/ hold that later measurement; the numbers in this paragraph are from the first one. See below.*

**Update (v12): more filters in the history.** `pixelforge_bench` exists at every tag but times only grayscale and brightness, and changing it would change the old tags. So [tools/history_bench.cpp](tools/history_bench.cpp) times the flips, the rotation and the blur: `bench_tags.py` copies today's file into the sources of each tag from v3 on (the blur from v4, where it appeared) and links it against that tag's library. It calls the command line's filter classes, whose interface has not changed since v3, so each tag is timed doing what its `--flip-vertical`, `--rotate` or `--blur 2` did. `main` is the code that became v12. First measured on 2026-12-05 on a busy machine, and again on 2026-12-30 (06:12 to 06:15) on a much quieter one: `wait_idle` saw quiet before the start, but services of macOS (indexing, photo analysis) used up to one core for part of the time, mostly in the last of the three rounds. The table and the charts are from the second measurement: the middle of three rounds of 30 runs on `images/cat-4k.jpg`, in milliseconds; charts in [history.svg](docs/history/history.svg), [history-geometry.svg](docs/history/history-geometry.svg) and [history-blur.svg](docs/history/history-blur.svg):

| Filter | Earlier tags, lowest to highest middle value | v11 | main | v11 / main | The same on 2026-12-05 |
|---|---|---|---|---|---|
| Grayscale (from v0) | 4.29 to 4.62 | 4.54 | 1.10 | 4.1 | 3.8 |
| Brightness (from v0) | 1.81 to 2.34 | 1.84 | 0.410 | 4.5 | 4.7 |
| Horizontal flip (from v3) | 3.82 to 4.01 | 4.15 | 0.485 | 8.6 | 9.2 |
| Vertical flip (from v3) | 4.11 to 4.39 | 4.52 | 0.455 | 9.9 | 10.5 |
| Rotation (from v3) | 10.9 to 11.6 | 11.5 | 4.75 | 2.4 | 2.2 |
| Box blur, radius 2 (from v4) | 127 to 172 | 169 | 21.6 | 7.8 | 3.6 |

- **What moved.** Almost every time is about half of the busy one. The ratios of five filters stayed within 10%; the blur's did not. Today's blur took 85 ms on the busy machine, with rounds from 58 to 122, and takes 21.6 now, so it is 7.8 times faster than v11's, not 3.6. Xcode was updated between the two measurements, but that is not the reason: the new compiler gives the same machine code for v0 to v11 and for today's benchmarks (compared with `objdump`).
- **From v3 to v11 the command line did not get faster at any of these filters.** The rise of v7 to v10 in the first history was noise: grayscale is between 4.29 and 4.62 ms at all twelve tags. The faster code of those stages, such as the clipped blur of v8, was written and benchmarked next to the old code, but the command line kept calling the old one. Stage v12 is the first that changed what the program runs.
- **Two differences between the early tags are real.** The C brightness of v0 takes 2.34 ms against 1.82 in C++, as v1 found. And v5's blur takes 127 ms, while every other tag from v4 to v11 takes 163 to 172; the busy machine showed the same gap (256 against 310 to 328). v5 and v6 have the same instructions in `box_blur`, one by one; the function only starts 4 bytes later in v6. So the likely reason is where its inner loop falls in memory, not anything v5 did. I did not test that by moving the function. If it is right, a quarter of a run time can come from the position of the code alone, which is a warning for every comparison here.
- **The command line's vertical flip was never as fast as the v3 table said.** v3 timed the function `flip_vertical` called on its own: 0.72 ms. The command line calls it through `FlipVertical::apply`. There the compiler inlined it, and instead of checking every pair of rows for overlap, as it does in the function on its own, it made one check for all rows at once (my reading of the assembly); on a 4K image that check fails, and the loop swapped one byte at a time. That gives 4.1 to 4.5 ms at every tag from v3 to v11 (6.7 to 12.3 on the busy machine), as slow as the horizontal flip, so the "15 times faster" of v3 never reached the command line. I found it only because this history times the classes, not the functions. Fixed in this commit: the rows are now swapped in 64-byte pieces through a small buffer with `std::memcpy`, which may assume its two ranges do not overlap, so there is nothing to check. Measured separately on the same busy machine, the class went from 10 to 23 ms to 1.5 ms, and the function on its own stayed at 1.2 to 1.7 ms. It probably also helps GCC, which did not vectorize the old loop at all ([docs/vectorization.md](docs/vectorization.md)); not checked.
- The v12 gains for the flips, the rotation and the blur come from the NEON flip, the blocked rotation and the running-sum blur, each described in its section above; the blur gains least at radius 2, where the window is small.

[docs/memory-vs-compute.md](docs/memory-vs-compute.md) tests whether a filter is limited by the memory or by the instructions, by running it on images from 48 KB to 50 MB. The blur is limited by the arithmetic, at 1.6 to 1.9 billion neighbour pixels a second at every size. The roadmap guessed that brightness is limited by the memory, and that was wrong for the library's brightness: it runs at the same 18 GiB/s in the cache and out of it, a third of what a copy reaches, because its clamp works on four 32-bit numbers per instruction. Written with 8-bit arithmetic it is 3.6 times faster and is then limited by the memory. *Update (v12): on `float` images brightness is limited by its instructions while the image is in a cache and by the memory when it is not, and the blur stays compute-bound ([docs/float-images.md](docs/float-images.md)).* [docs/gpu-notes.md](docs/gpu-notes.md) is a note, with no GPU code, on which filters would map to a GPU.

### Follow-ups (v12)

v11 ended with a list of open points, and v12 worked through it. The details are in the sections above, each marked *Update (v12)*. Six changes went into the program; the times are from the tag history, in milliseconds:

| Filter | What changed | v11 | v12 | Faster |
|---|---|---|---|---|
| Grayscale | The loop counts pixels, so Clang can vectorize it; the average is a multiplication and a shift | 4.54 | 1.10 | 4.1 times |
| Brightness | Saturating arithmetic on bytes, not on `int` | 1.84 | 0.41 | 4.5 times |
| Horizontal flip | NEON instructions that reverse 16 pixels at a time (on ARM) | 4.15 | 0.49 | 8.6 times |
| Vertical flip | Rows are swapped through a 64-byte buffer, which needs no overlap check | 4.52 | 0.46 | 9.9 times |
| Rotation | 16 × 16 blocks, and no pointer read again after every pixel | 11.5 | 4.75 | 2.4 times |
| Box blur, radius 2 | Running sums; the time no longer depends on the radius | 169 | 21.6 | 7.8 times |

- **Four slow loops had the same kind of cause: the compiler could not rule out that a store to the pixels changes something the loop still has to read.** v10's worker threads, the lazy chain in place, v3's rotation and the command line's vertical flip were all slowed down by it. The source code of each looked fine; the assembly or a measurement showed it.
- **Three explanations from earlier stages were wrong or half right.** Starting threads was not what made v10's filters slower with threads; most of v8's gain from the planar layout for grayscale was the loop, not the layout; and the order of the reads explains about half of the slow rotation.
- **Measuring again on a quieter machine changed ratios as well as times:** the blur's gain is 7.8 times, not 3.6, and atomic counters cost up to 33 times, not 16.

What is still open is listed in [docs/summary.md](docs/summary.md).

## Third-party code

| Library | Used for | License |
|---|---|---|
| [stb_image, stb_image_write](https://github.com/nothings/stb) | Reading and writing PNG and JPEG, vendored in `third_party/stb` | MIT or public domain |
| [GoogleTest](https://github.com/google/googletest) 1.18.0 | Unit tests, downloaded at configure time | BSD 3-Clause |
| [Google Benchmark](https://github.com/google/benchmark) 1.10.0 | Microbenchmarks, downloaded at configure time | Apache 2.0 |

## License

MIT. See [LICENSE](LICENSE).
