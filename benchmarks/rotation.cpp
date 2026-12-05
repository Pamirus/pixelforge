// Is the rotation slow because of the order in which it reads the image
// (stage v12)? v3 said so without testing it: rotate_90 builds each row of the
// result from a column of the image, so consecutive reads are a whole row of
// the image (11,520 bytes for 3840 8-bit pixels) apart.
//
//     build/benchmarks/pixelforge_benchmarks --benchmark_filter='^rotation_'
//
// Args: width, height, and for the tiled version the tile size in pixels.
//
//   rotation_by_columns  the v3 code: reads a column at a time
//   rotation_by_rows     reads a row at a time, writes a column at a time
//   rotation_tiled       blocks of tile × tile pixels; a tile of 4096 is one
//                        block for the whole image, which is the v3 order
//                        with the same per-pixel code as the other tiles
//   rotation_new_image   only allocating the result, which every rotation does
//   rotation_copy        allocating a new image and copying the pixels in
//                        order: the same bytes read and written, in the best
//                        order
//
// The 64 × 64 image (12 KB) fits in the fastest cache, where the order of the
// accesses should not matter; there the versions differ only by their
// instructions. Items are pixels, so the speeds of both sizes can be compared.

#include <benchmark/benchmark.h>

#include "pixelforge/filters.hpp"
#include "pixelforge/image.hpp"

#include <cstdint>

namespace {

using pixelforge::BasicImage;

template <typename T>
void report_pixels(benchmark::State& state, const BasicImage<T>& image)
{
    state.SetItemsProcessed(state.iterations() *
                            static_cast<std::int64_t>(image.size() / BasicImage<T>::channels));
}

template <typename T>
BasicImage<T> test_image(const benchmark::State& state)
{
    return BasicImage<T>(static_cast<int>(state.range(0)), static_cast<int>(state.range(1)));
}

template <typename T>
void rotation_by_columns(benchmark::State& state)
{
    const BasicImage<T> image = test_image<T>(state);
    for (auto _ : state) {
        BasicImage<T> rotated = pixelforge::rotate_90_by_columns(image);
        benchmark::DoNotOptimize(rotated.data());
    }
    report_pixels(state, image);
}

template <typename T>
void rotation_by_rows(benchmark::State& state)
{
    const BasicImage<T> image = test_image<T>(state);
    for (auto _ : state) {
        BasicImage<T> rotated = pixelforge::rotate_90_by_rows(image);
        benchmark::DoNotOptimize(rotated.data());
    }
    report_pixels(state, image);
}

template <typename T>
void rotation_tiled(benchmark::State& state)
{
    const BasicImage<T> image = test_image<T>(state);
    const auto tile = static_cast<int>(state.range(2));
    for (auto _ : state) {
        BasicImage<T> rotated = pixelforge::rotate_90_tiled(image, tile);
        benchmark::DoNotOptimize(rotated.data());
    }
    report_pixels(state, image);
}

template <typename T>
void rotation_new_image(benchmark::State& state)
{
    const BasicImage<T> image = test_image<T>(state);
    for (auto _ : state) {
        BasicImage<T> rotated(image.height(), image.width());
        benchmark::DoNotOptimize(rotated.data());
    }
    report_pixels(state, image);
}

template <typename T>
void rotation_copy(benchmark::State& state)
{
    const BasicImage<T> image = test_image<T>(state);
    for (auto _ : state) {
        BasicImage<T> copy = image;
        benchmark::DoNotOptimize(copy.data());
    }
    report_pixels(state, image);
}

void both_sizes(benchmark::Benchmark* b)
{
    b->Args({3840, 2160})->Args({64, 64})->Unit(benchmark::kMicrosecond);
}

void tiles(benchmark::Benchmark* b)
{
    for (const int tile : {4, 8, 16, 32, 64, 128, 256, 4096}) {
        b->Args({3840, 2160, tile});
    }
    for (const int tile : {16, 4096}) {
        b->Args({64, 64, tile});
    }
    b->Unit(benchmark::kMicrosecond);
}

void float_tiles(benchmark::Benchmark* b)
{
    for (const int tile : {8, 16, 32, 64, 4096}) {
        b->Args({3840, 2160, tile});
    }
    b->Unit(benchmark::kMicrosecond);
}

} // namespace

BENCHMARK(rotation_by_columns<std::uint8_t>)->Name("rotation_by_columns")->Apply(both_sizes);
BENCHMARK(rotation_by_rows<std::uint8_t>)->Name("rotation_by_rows")->Apply(both_sizes);
BENCHMARK(rotation_tiled<std::uint8_t>)->Name("rotation_tiled")->Apply(tiles);
BENCHMARK(rotation_new_image<std::uint8_t>)->Name("rotation_new_image")->Apply(both_sizes);
BENCHMARK(rotation_copy<std::uint8_t>)->Name("rotation_copy")->Apply(both_sizes);
BENCHMARK(rotation_by_columns<float>)
    ->Name("rotation_by_columns_float")
    ->Args({3840, 2160})
    ->Unit(benchmark::kMicrosecond);
BENCHMARK(rotation_tiled<float>)->Name("rotation_tiled_float")->Apply(float_tiles);
BENCHMARK(rotation_copy<float>)
    ->Name("rotation_copy_float")
    ->Args({3840, 2160})
    ->Unit(benchmark::kMicrosecond);
