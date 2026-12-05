// Interleaved (Image: RGBRGB...) against planar (PlanarImage: RRR...GGG...BBB...)
// storage on a 3840 x 2160 image (24.9 MB as 8-bit, 99.5 MB as float), with
// Google Benchmark. The rows ending in _float are the same work on float
// images (v12).
//
//     build/benchmarks/pixelforge_benchmarks --benchmark_filter='interleaved|planar'
//
// The pixels' values do not change the work these functions do, so a black
// image is as good as a photo here.

#include <benchmark/benchmark.h>

#include "pixelforge/filters.hpp"
#include "pixelforge/image.hpp"
#include "pixelforge/planar.hpp"

#include <cstddef>
#include <cstdint>

namespace {

using pixelforge::BasicImage;
using pixelforge::BasicPlanarImage;

constexpr int width = 3840;
constexpr int height = 2160;
constexpr int red = 0;

// size is in channel values; a float value is four bytes.
template <typename T>
void report_bytes(benchmark::State& state, std::size_t size)
{
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(size * sizeof(T)));
}

template <typename T>
void grayscale_interleaved(benchmark::State& state)
{
    BasicImage<T> image(width, height);
    for (auto _ : state) {
        pixelforge::grayscale(image);
        benchmark::ClobberMemory();
    }
    report_bytes<T>(state, image.size());
}

template <typename T>
void grayscale_planar(benchmark::State& state)
{
    BasicPlanarImage<T> image(width, height);
    for (auto _ : state) {
        pixelforge::grayscale(image);
        benchmark::ClobberMemory();
    }
    report_bytes<T>(state, image.size());
}

// The same amount added to every value, so the layout should not matter.
template <typename T>
void brightness_interleaved(benchmark::State& state)
{
    BasicImage<T> image(width, height);
    for (auto _ : state) {
        pixelforge::brightness(image, 20);
        benchmark::ClobberMemory();
    }
    report_bytes<T>(state, image.size());
}

template <typename T>
void brightness_planar(benchmark::State& state)
{
    BasicPlanarImage<T> image(width, height);
    for (auto _ : state) {
        pixelforge::brightness(image, 20);
        benchmark::ClobberMemory();
    }
    report_bytes<T>(state, image.size());
}

// One channel only. The bytes counted are the ones the operation changes: a
// third of the image.
template <typename T>
void brighten_red_interleaved(benchmark::State& state)
{
    BasicImage<T> image(width, height);
    for (auto _ : state) {
        pixelforge::brighten_channel(image, red, 20);
        benchmark::ClobberMemory();
    }
    report_bytes<T>(state, image.size() / 3);
}

template <typename T>
void brighten_red_planar(benchmark::State& state)
{
    BasicPlanarImage<T> image(width, height);
    for (auto _ : state) {
        pixelforge::brighten_channel(image, red, 20);
        benchmark::ClobberMemory();
    }
    report_bytes<T>(state, image.size() / 3);
}

// What it costs to change layout: both copy every value into a new image.
template <typename T>
void convert_to_planar(benchmark::State& state)
{
    const BasicImage<T> image(width, height);
    for (auto _ : state) {
        BasicPlanarImage<T> planar = pixelforge::to_planar(image);
        benchmark::DoNotOptimize(planar.data());
    }
    report_bytes<T>(state, image.size());
}

template <typename T>
void convert_to_interleaved(benchmark::State& state)
{
    const BasicPlanarImage<T> image(width, height);
    for (auto _ : state) {
        BasicImage<T> interleaved = pixelforge::to_interleaved(image);
        benchmark::DoNotOptimize(interleaved.data());
    }
    report_bytes<T>(state, image.size());
}

} // namespace

// The 8-bit rows keep their v8 names; the float rows add _float.
#define LAYOUT_BENCHMARK(name)                                                                     \
    BENCHMARK(name<std::uint8_t>)->Name(#name)->Unit(benchmark::kMillisecond);                     \
    BENCHMARK(name<float>)->Name(#name "_float")->Unit(benchmark::kMillisecond)

LAYOUT_BENCHMARK(grayscale_interleaved);
LAYOUT_BENCHMARK(grayscale_planar);
LAYOUT_BENCHMARK(brightness_interleaved);
LAYOUT_BENCHMARK(brightness_planar);
LAYOUT_BENCHMARK(brighten_red_interleaved);
LAYOUT_BENCHMARK(brighten_red_planar);
LAYOUT_BENCHMARK(convert_to_planar);
LAYOUT_BENCHMARK(convert_to_interleaved);
