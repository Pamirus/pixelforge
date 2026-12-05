// The filters split across 1 to 6 threads, on a 3840 x 2160 image (24.9 MB).
// The Mac used here has six cores: two fast ones and four slower, power-saving
// ones, so the speed-up does not grow in equal steps.
//
//     build/benchmarks/pixelforge_benchmarks --benchmark_filter='parallel_|pool_|empty_'
//
// The pool_ rows run the same filters on a ThreadPool that is started once,
// outside the timed loop (v12); the empty_ rows split no work at all and so
// time only starting threads, or waking a pool's threads, and waiting for them.
// The pool_*_float rows are the pool rows on a float image (99.5 MB, v12).

#include <benchmark/benchmark.h>

#include "pixelforge/filters.hpp"
#include "pixelforge/image.hpp"
#include "pixelforge/parallel.hpp"
#include "pixelforge/thread_pool.hpp"

#include <cstddef>
#include <cstdint>

namespace {

using pixelforge::BasicImage;
using pixelforge::Image;

constexpr int width = 3840;
constexpr int height = 2160;

// The pixels' values do not change the work, so a black image will do. The
// argument is the number of threads.
void parallel_brightness(benchmark::State& state)
{
    Image image(width, height);
    const auto threads = static_cast<unsigned>(state.range(0));
    for (auto _ : state) {
        pixelforge::brightness_parallel(image, 20, threads);
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(image.size()));
}

void parallel_grayscale(benchmark::State& state)
{
    Image image(width, height);
    const auto threads = static_cast<unsigned>(state.range(0));
    for (auto _ : state) {
        pixelforge::grayscale_parallel(image, threads);
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(image.size()));
}

void parallel_blur_radius2(benchmark::State& state)
{
    Image image(width, height);
    const auto threads = static_cast<unsigned>(state.range(0));
    for (auto _ : state) {
        pixelforge::box_blur_parallel(image, 2, threads);
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(image.size()));
}

template <typename T>
void pool_brightness(benchmark::State& state)
{
    BasicImage<T> image(width, height);
    pixelforge::ThreadPool pool(static_cast<unsigned>(state.range(0)));
    for (auto _ : state) {
        pixelforge::brightness_parallel(image, 20, pool);
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(state.iterations() *
                            static_cast<std::int64_t>(image.size() * sizeof(T)));
}

template <typename T>
void pool_grayscale(benchmark::State& state)
{
    BasicImage<T> image(width, height);
    pixelforge::ThreadPool pool(static_cast<unsigned>(state.range(0)));
    for (auto _ : state) {
        pixelforge::grayscale_parallel(image, pool);
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(state.iterations() *
                            static_cast<std::int64_t>(image.size() * sizeof(T)));
}

template <typename T>
void pool_blur_radius2(benchmark::State& state)
{
    BasicImage<T> image(width, height);
    pixelforge::ThreadPool pool(static_cast<unsigned>(state.range(0)));
    for (auto _ : state) {
        pixelforge::box_blur_parallel(image, 2, pool);
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(state.iterations() *
                            static_cast<std::int64_t>(image.size() * sizeof(T)));
}

// One piece per thread and nothing to do in it.
void empty_new_threads(benchmark::State& state)
{
    const auto threads = static_cast<unsigned>(state.range(0));
    for (auto _ : state) {
        pixelforge::parallel_chunks(threads, threads, [](std::size_t begin, std::size_t end) {
            benchmark::DoNotOptimize(begin + end);
        });
    }
}

void empty_pool(benchmark::State& state)
{
    pixelforge::ThreadPool pool(static_cast<unsigned>(state.range(0)));
    for (auto _ : state) {
        pool.run_chunks(pool.size(), [](std::size_t begin, std::size_t end) {
            benchmark::DoNotOptimize(begin + end);
        });
    }
}

} // namespace

// UseRealTime: the time that matters is the wall clock, not the CPU time that
// adds up over all threads.
BENCHMARK(parallel_brightness)->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMillisecond);
BENCHMARK(parallel_grayscale)->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMillisecond);
BENCHMARK(parallel_blur_radius2)->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMillisecond);
BENCHMARK(pool_brightness<std::uint8_t>)
    ->Name("pool_brightness")->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMillisecond);
BENCHMARK(pool_grayscale<std::uint8_t>)
    ->Name("pool_grayscale")->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMillisecond);
BENCHMARK(pool_blur_radius2<std::uint8_t>)
    ->Name("pool_blur_radius2")->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMillisecond);
BENCHMARK(pool_brightness<float>)
    ->Name("pool_brightness_float")->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMillisecond);
BENCHMARK(pool_grayscale<float>)
    ->Name("pool_grayscale_float")->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMillisecond);
BENCHMARK(pool_blur_radius2<float>)
    ->Name("pool_blur_radius2_float")
    ->DenseRange(1, 6)
    ->UseRealTime()
    ->Unit(benchmark::kMillisecond);
BENCHMARK(empty_new_threads)->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMicrosecond);
BENCHMARK(empty_pool)->DenseRange(1, 6)->UseRealTime()->Unit(benchmark::kMicrosecond);
