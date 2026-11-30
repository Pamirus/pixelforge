// Why the false-sharing layout of the histogram was fast on the flat image
// (stage v12). v10 measured it on two images only: noise (all 256 gray levels)
// and flat (one level). Here the number of levels in the image goes from 1 to
// 256, picked at random for every pixel, plus one more image where each
// thread's piece has a gray level of its own.
//
//     build/benchmarks/pixelforge_benchmarks --benchmark_filter='^sharing_'
//
// Args: threads, levels. levels = 0 is the image with one level per thread:
// in both layouts every thread then adds to one counter, and the counters of
// different threads are in different cache lines, so nothing is shared at
// all. With levels = 1 every thread also adds to one counter, but in the
// false-sharing layout the six counters sit in the same line.

#include <benchmark/benchmark.h>

#include "pixelforge/histogram.hpp"
#include "pixelforge/image.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>

namespace {

using pixelforge::Histogram;
using pixelforge::Image;

constexpr int width = 3840;
constexpr int height = 2160;

// The test images, built once each: 25 MB of pseudo-random numbers take
// longer to make than a histogram takes to count.
const Image& test_image(int levels, unsigned threads)
{
    static std::map<std::pair<int, unsigned>, Image> made;
    const auto key = std::make_pair(levels, levels == 0 ? threads : 0u);
    auto found = made.find(key);
    if (found != made.end()) {
        return found->second;
    }
    Image image(width, height);
    const std::size_t pixels = image.size() / Image::channels;
    std::uint32_t state = 12345;
    for (std::size_t n = 0; n < pixels; ++n) {
        int level = 0;
        if (levels == 0) {
            // The split of parallel_chunks: equal pieces, the last one takes
            // the rest. Levels 20, 60, 100, ... are 40 levels apart, so their
            // counters are hundreds of bytes apart in both layouts.
            const std::size_t piece = pixels / threads;
            const std::size_t t = n / piece < threads ? n / piece : threads - 1;
            level = 20 + 40 * static_cast<int>(t);
        } else {
            // One of `levels` gray levels, spread evenly over 0 to 255
            // (levels is a power of two). With one level that is 100, the
            // level of v10's flat image.
            state = state * 1664525u + 1013904223u;
            const int choice = static_cast<int>((state >> 16) % static_cast<unsigned>(levels));
            level = (100 + choice * (256 / levels)) % 256;
        }
        // The same value in all three channels: the gray level is that value.
        for (int c = 0; c < Image::channels; ++c) {
            image.data()[n * Image::channels + static_cast<std::size_t>(c)] =
                static_cast<std::uint8_t>(level);
        }
    }
    return made.emplace(key, std::move(image)).first->second;
}

template <Histogram (*Count)(const Image&, unsigned)>
void run(benchmark::State& state)
{
    const auto threads = static_cast<unsigned>(state.range(0));
    const Image& image = test_image(static_cast<int>(state.range(1)), threads);
    for (auto _ : state) {
        Histogram result = Count(image, threads);
        benchmark::DoNotOptimize(result);
    }
}

void all_levels(benchmark::Benchmark* b)
{
    for (const int levels : {0, 1, 2, 4, 16, 64, 256}) {
        for (const int threads : {1, 2, 6}) {
            b->Args({threads, levels});
        }
    }
    b->UseRealTime()->Unit(benchmark::kMillisecond);
}

// The atomic version only where it says something: one shared counter, all
// 256, and a counter of its own for each thread.
void some_levels(benchmark::Benchmark* b)
{
    for (const int levels : {0, 1, 256}) {
        for (const int threads : {1, 2, 6}) {
            b->Args({threads, levels});
        }
    }
    b->UseRealTime()->Unit(benchmark::kMillisecond);
}

} // namespace

BENCHMARK(run<pixelforge::histogram_per_thread>)->Name("sharing_per_thread")->Apply(all_levels);
BENCHMARK(run<pixelforge::histogram_false_sharing>)
    ->Name("sharing_false_sharing")->Apply(all_levels);
BENCHMARK(run<pixelforge::histogram_atomic>)->Name("sharing_atomic")->Apply(some_levels);
