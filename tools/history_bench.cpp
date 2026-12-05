// pixelforge_history_bench: times the filters that pixelforge_bench leaves
// out (the flips, the rotation and the blur) at one tag, for the history in
// docs/history/ (stage v12).
//
//     pixelforge_history_bench images/cat-4k.jpg [RUNS]
//
// pixelforge_bench, the program that the history used up to v11, exists at
// every tag but times only grayscale and brightness, because those were the
// only filters when it was written. Adding more filters to it now would change
// the old tags. So this file is not part of any tag: tools/bench_tags.py
// copies it, as it is today, into the source tree of each tag it builds and
// links it against that tag's library. The calls below have to compile
// against the headers of every tag from v3 on, so they use only what has not
// changed since: the filter classes of the command line (FlipHorizontal,
// FlipVertical and Rotate90 since v3, BoxBlur since v4), each with
// `apply(Image&) const`. That also makes the history time what the command
// line did at each tag: `--blur 2` was box_blur until v11 and is
// box_blur_running since v12, while the faster box_blur_clipped of v8 was
// never used by the command line, so it does not appear here.
//
// PIXELFORGE_HISTORY_STAGE is the number of the tag (99 for code that is not
// tagged yet); filters that did not exist at a stage are left out. The output
// lines have the format of pixelforge_bench, so the script reads both alike.

#include "pixelforge/filters.hpp"
#include "pixelforge/image.hpp"
#include "pixelforge/io.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <exception>
#include <format>
#include <iostream>
#include <system_error>
#include <vector>

#ifndef PIXELFORGE_HISTORY_STAGE
#define PIXELFORGE_HISTORY_STAGE 99
#endif

namespace {

using pixelforge::Image;
using Clock = std::chrono::steady_clock;

// As in pixelforge_bench: the original pixels are put back before every run,
// outside the timed part. `work = source` also restores the size, which the
// rotation swaps; the vector keeps its memory, so this does not allocate.
template <typename Filter>
void time_filter(const char* name, const Filter& filter, const Image& source, Image& work,
                 std::vector<double>& times)
{
    for (double& time : times) {
        work = source;
        const auto start = Clock::now();
        filter.apply(work);
        time = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    std::sort(times.begin(), times.end());
    const std::size_t n = times.size();
    const double median = n % 2 != 0 ? times[n / 2] : (times[n / 2 - 1] + times[n / 2]) / 2.0;
    const double gb_per_s = static_cast<double>(source.size()) / (median * 1e6);
    std::cout << std::format("{:<16} median {:8.3f} ms   fastest {:8.3f} ms   {:6.1f} GB/s\n",
                             name, median, times.front(), gb_per_s);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2 || argc > 3) {
        std::cerr << "usage: pixelforge_history_bench IMAGE [RUNS]\n";
        return 2;
    }
    int runs = 30;
    if (argc == 3) {
        const char* end = argv[2] + std::strlen(argv[2]);
        const auto [stop, error] = std::from_chars(argv[2], end, runs);
        if (error != std::errc{} || stop != end || runs < 1 || runs > 100000) {
            std::cerr << "pixelforge_history_bench: RUNS must be from 1 to 100000\n";
            return 2;
        }
    }

    try {
        const Image source = pixelforge::load(argv[1]);
        Image work = source;
        std::vector<double> times(static_cast<std::size_t>(runs));

        std::cout << std::format("{}: {} x {}, stage {}, {} runs per filter\n", argv[1],
                                 source.width(), source.height(), PIXELFORGE_HISTORY_STAGE,
                                 runs);
#if PIXELFORGE_HISTORY_STAGE >= 3
        time_filter("flip_horizontal", pixelforge::FlipHorizontal{}, source, work, times);
        time_filter("flip_vertical", pixelforge::FlipVertical{}, source, work, times);
        time_filter("rotate_90", pixelforge::Rotate90{}, source, work, times);
#endif
#if PIXELFORGE_HISTORY_STAGE >= 4
        time_filter("blur_radius_2", pixelforge::BoxBlur{2}, source, work, times);
#endif
    } catch (const std::exception& error) {
        std::cerr << "pixelforge_history_bench: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
