# What the compiler says about vectorization

Measured and read on 2026-11-22 with Apple Clang 21 (arm64, NEON), flags of
the Release build (`-O3 -DNDEBUG`). Only Clang was asked: GCC's
`-fopt-info-vec` was not run for this note, so nothing here is claimed about
GCC. (*v12: GCC's report is compared at the end.*)

Reproduce:

    clang++ -std=c++20 -O3 -DNDEBUG -Iinclude -c src/filters.cpp -o /dev/null \
        -Rpass=loop-vectorize -Rpass-missed=loop-vectorize \
        -Rpass-analysis=loop-vectorize

`-Rpass` prints the loops that were vectorized, `-Rpass-missed` the ones that
were not, `-Rpass-analysis` the reason, when the compiler gives one.

## Interleaved grayscale: "uncountable loop"

    for (std::size_t i = 0; i < size; i += 3) { ... }
    -> loop not vectorized: Cannot vectorize uncountable loop
    -> could not determine number of loop iterations

The loop steps by three. If `size` were close to the largest `size_t`,
`i += 3` could wrap around past zero and the loop would never end, so the
compiler cannot prove how many iterations there are and gives up. This is
about the loop *shape*, not about the memory layout.

To check that, I compiled two small functions on their own (not part of the
library): the same arithmetic with `i += 3`, and with a pixel counter `n` and
`p + 3 * n`. The first is reported as uncountable, the second is vectorized
(width 16). So the explanation is confirmed for this loop. Whether the
counting version is also faster was not measured, and it still has to
de-interleave three channels, so it will not reach the planar version.
`brighten_channel` (stride 3 as well) is rejected for the same reason.

## Planar grayscale and the other planar loops

Vectorized, width 16 (sixteen 8-bit values per NEON register): grayscale,
brightness, `brighten_channel` and both conversion loops. The three planes are plain
arrays, one value per plane per pixel, so the compiler does not have to
shuffle (the conversions interleave and de-interleave with NEON's
structured loads and stores). This agrees with the 2.4x seen in the layout benchmark (#38), and it
is a likely, not an isolated, cause of it. The planar `brighten_channel`
(one contiguous plane) is vectorized as well.

## Flips

- `flip_horizontal`: the loop over `left` / `right` is reported as not
  vectorized, without a reason. The data moves backwards in `right` and the
  body is a 3-byte swap; the earlier assembly check (#39) showed no vector
  instruction in it, and 12 byte operations per pixel swap.
- `flip_horizontal_blocked`: the block loop is rejected with "instruction
  cannot be vectorized". My reading, not confirmed: it contains calls
  (`copy_n` into stack buffers) and a reversed inner loop. The tail loop is
  rejected like the plain flip. The blocked version is only ~1.4x faster.
- `flip_vertical` swaps whole rows with `swap_ranges`; libc++'s loop in
  `swap_ranges.h` is vectorized (width 16), which fits the vertical flip being
  about as fast as a plain copy.

So the flips differ because of the work per byte, not only the memory access
pattern: reversing the pixel order inside a row has no direct vector form
that the loop vectorizer finds. A hand-written NEON reversal was not tried.

## The clipped blur

`box_blur_clipped` has the vectorizer report remarks on the loops at the
`x` loop and on the inner `sx` loop (width 8, with "cost model indicates that
vectorization is not beneficial" for some instances). I did not map every
remark to the `uint8_t` or `float` instance, so I do not claim which of the
two benefits. What can be said: the inner loop sums only a few values per
row (a window of 3 to 11 pixels for radius 1 to 5), so the vector set-up
cost is large against the work, and the speed-up of 1.3 to 1.8x measured in
#40 is likely to come from removing the per-neighbour border test rather than
from vectorization.

## Summary

| Loop | Vectorized | Reason given |
|------|-----------|--------------|
| interleaved grayscale, `brighten_channel` | no | uncountable loop (`i += 3`) |
| planar grayscale, brightness, `brighten_channel`, conversions | yes, width 16 | |
| `flip_horizontal` | no | none printed |
| `flip_horizontal_blocked` block loop | no | instruction cannot be vectorized |
| `flip_vertical` (`swap_ranges`) | yes, width 16 | |
| `box_blur_clipped` | partly | cost model, see above |

## Update (v12): the interleaved loops count pixels

`grayscale` and the interleaved `brighten_channel` now count pixels
(`for (n = 0; n < pixels; ++n)` over `p + 3 * n`) instead of stepping by 3
through the bytes. Clang reports both as vectorized, width 16; the grayscale
loop loads and stores with `ld3.16b` / `st3.16b`, which split 16 pixels into
their three channels and put them back together.

The assembly showed a second problem that the report does not mention. The
rounded average `(sum + 1) / 3` is turned into a multiplication by the
compiler, but in the 16-wide loop Clang 21 took the 16 sums out of the vector
one by one (`umov.h`), multiplied each with a scalar `umull` and put them back:
16 scalar multiplies per 16 pixels. The 8-wide loop that handles the end of
the image did the same in vector instructions. Planar grayscale had exactly the
same pattern. Written as `(sum * 21846) >> 16`, which gives the same result
for every possible sum (0 to 765, checked by a test), both loops stay in
vector instructions (`umlal.4s`, no `umov`). Both grayscales now use this one
function (`ChannelTraits<std::uint8_t>::average`).

In a separate test file (2026-11-27, busy machine, medians of 60 runs) the
three forms took 7.8 ms (bytes, `i += 3`), 4.7 to 4.9 ms (pixels, `/ 3`) and
1.9 to 2.1 ms (pixels, multiplication), so both changes count, the second
more.

In the library, with `benchmarks/layout.cpp` (3840 × 2160, 8-bit), measured on
2026-11-28 (18:46 to 18:48) **on a busy machine**: `godot` used about one core
at 96% to 98% in two of the three runs, and Xcode was open. The old library is
commit 8120ab2, built with the same compiler; the runs alternate old and new.
Middle of three medians of five repetitions:

| Operation | Before | After |
|---|---|---|
| Interleaved grayscale | 6.52 ms | 1.82 ms (3.6×) |
| Planar grayscale | 3.08 ms | 1.50 ms (2.1×) |
| Interleaved `brighten_channel` (red) | 4.76 ms | 2.77 ms (1.7×) |
| Planar `brighten_channel` (red), unchanged code | 1.00 ms | 1.00 ms |

The planar `brighten_channel` did not change and did not move, which suggests
the two sides were measured under similar load.

This changes the layout comparison of v8 (#38): planar grayscale was 2.4 times
faster than interleaved, and now it is 1.2 times faster. Most of that gap came
from the loop shape and the division, not from the layout. For one channel,
planar is still 2.8 times faster; a guess, not checked: the interleaved loop
still loads and stores all three channels to change one, and its arithmetic
still widens to 32 bits (the 8-bit form of `brighten_bytes` is not used
there).

Summary row, replacing the one above:

| Loop | Vectorized | Reason given |
|------|-----------|--------------|
| interleaved grayscale, `brighten_channel` (pixel counter) | yes, width 16 | |

## Update (v12): GCC's report next to Clang's

Read on 2026-12-04, for the code of that day (`src/filters.cpp`, `src/planar.cpp`).
Both compilers got the Release flags, `-std=c++20 -O3 -DNDEBUG`, and no
`-march`.

- **GCC 14.2.0** (Ubuntu 24.04 on GitHub's `ubuntu-24.04-arm` runner, aarch64
  with NEON like the Mac). There is no GCC on my machine, so a throwaway branch
  ran it in CI and was deleted afterwards. Three runs of the compiler, because
  with `-fopt-info-vec-optimized=a.txt -fopt-info-vec-missed=b.txt` in one
  command only the first file was written:

      g++-14 ... -fopt-info-vec-optimized=optimized.txt
      g++-14 ... -fopt-info-vec-missed=missed.txt
      g++-14 ... -fdump-tree-vect-details=details.txt

  The remarks give a line, not a function. The detailed dump starts a section
  for every function (`;; Function pixelforge::threshold<unsigned char>`), so
  it tells which template instance a remark belongs to.
- **Apple Clang 21** on the Mac, with the `-R` flags above plus
  `-fsave-optimization-record`, which writes every remark to a YAML file with
  the function it belongs to. That also answers what v8 left open for the
  blur: which remark is the 8-bit and which the `float` instance.

| Loop | Clang 21 | GCC 14 |
|---|---|---|
| grayscale, 8-bit and `float` | yes | yes |
| threshold, 8-bit and `float` | **no**: "uncountable loop" | **yes** |
| horizontal flip, pixel loop (`mirror_pixels`) | no, no reason | no: "inner-loop count not invariant", "unsupported outerloop form" |
| blocked horizontal flip, block loop | no: "instruction cannot be vectorized" | no: "function calls or data references that cannot be analyzed" |
| vertical flip, swapping two rows | **yes**, 16 bytes | **no**: "number of iterations cannot be computed" |
| rotation, inner loop | no: "uncountable loop" | 8-bit **yes**, `float` no (cost model) |
| v4 blur (border test inside) | no: cost model (8-bit), "cannot reorder floating-point operations" (`float`) | no: "unsupported control flow in loop" |
| clipped blur, sum along a window row | 8-bit yes (8 values), `float` no (cost model) | 8-bit yes (16 bytes), `float` no (cost model, "in-order unchained SLP reductions not supported") |
| running blur, adding and subtracting a row | yes, both types | yes, both types |
| running blur, the slide along a row | no | no: "unsupported control flow in loop" |

What the comparison shows:

- **Threshold still steps by three bytes, and only Clang minds.** v12 changed
  grayscale and `brighten_channel` to count pixels, but `threshold` still has
  `for (i = 0; i < size; i += 3)`. Clang gives up on it as in v8; GCC
  vectorizes it with `ld3` / `st3`, the same instructions Clang uses for the
  pixel-counting grayscale. So "uncountable" is a limit of Clang's analysis,
  not of the loop: GCC works out the number of iterations of an `i += 3` loop.
  Threshold was not changed in this step.
- **On GCC the vertical flip swaps one byte at a time.** It calls
  `std::ranges::swap_ranges`, which takes two ranges and stops at the end of
  *either* one: a loop with two exits. libc++ writes it that way
  (`while (first1 != last1 && first2 != last2)`, `swap_ranges.h` line 192),
  and Clang still works out the number of iterations and vectorizes it (16
  bytes). GCC reports "number of iterations cannot be computed" for the
  libstdc++ loop, and its assembly is an `ldrb` / `ldrb` / `strb` / `strb`
  loop. That libstdc++'s loop has the same two exits is my reading of the
  remark; I did not read its source. GCC did vectorize the classic
  `std::swap_ranges(first1, last1, first2)`, which has one exit, in the same
  file (the horizontal flips swap the three values of a pixel with it). The
  Linux build is never timed here, so how much slower the vertical flip is
  with GCC was not measured. *Update (v12): the vertical flip no longer calls
  `swap_ranges`. Inlined into the command line's `FlipVertical` class, Clang
  too swapped one byte at a time
  ([measurements.md](measurements.md#measurement-v11)), so the rows are now
  swapped in 64-byte pieces with `std::memcpy`.*
- **GCC vectorizes the 8-bit rotation and Clang does not.** It is "versioned
  for aliasing" (a run-time check that source and result do not overlap) and
  collects the bytes of a column one by one into vector lanes (20 `ld1`
  lane loads). Whether that is faster than the scalar loop is open; GCC's own
  cost model rejected the same loop for `float`.
- **Neither compiler vectorizes the horizontal flip's pixel loop**, and GCC
  says why in a way Clang does not: it sees the three-value `swap_ranges` as
  an inner loop and the loop over pixels as an outer loop whose inner trip
  count it cannot handle. The NEON version of v12 is written with intrinsics,
  so it does not depend on either vectorizer.
- **The blocked flip fails in both for the reason guessed in v8.** GCC's
  "function calls or data references that cannot be analyzed" points at the
  `copy_n` into the two stack buffers, which matches "instruction cannot be
  vectorized" from Clang.
- **The `float` blur sums stay scalar in both.** Adding floats in a different
  order can change the result, and at `-O3` without `-ffast-math` neither
  compiler may reorder them. Clang says so outright for the v4 blur; GCC says
  "in-order ... reductions not supported" on ARM.
- **Clang's "vectorized" on the clipped blur's `x` loop is a copy that never
  runs.** Its YAML puts both instances there (8-bit 16 wide, `float` 4 × 4). The
  assembly of the 8-bit one computes the window size of 8 pixels in vector
  registers, divides with eight scalar `udiv` and stores 0 for two channels.
  My reading: it is a version of the loop for a window with no rows, where the
  sum stays 0. In an image every window has at least one row, so the work is done by the
  other copy, whose inner loop is the 8-wide one in the table. GCC makes no such
  copy. So the v8 remark "on the `x` loop" did not mean the blur was vectorized
  along `x`.

The x86-64 run (GitHub's `ubuntu-latest`, GCC 14.3.0) gave the same list,
with three differences: the rotation is not vectorized, and the `float`
clipped blur's window loop and the `float` start of the running blur are. Its
assembly uses 32-byte AVX registers (`ymm`) although no `-march` was given; I
did not look into why the compiler there targets AVX.
