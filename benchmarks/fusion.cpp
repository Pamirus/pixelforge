// Why the lazy chain of v9 did not beat three in-place passes (stage v12).
//
// The chain is brightness +90, negative, brightness -40, as in abstraction.cpp,
// on images 3840 pixels wide and 8 to 8640 rows high (92 KB to 99.5 MB). The
// small ones fit in a cache, the largest in none, so a loop that waits for
// memory gains from fusing more on the large images, and a loop that waits for
// its instructions gains the same at every size.
//
//     build/benchmarks/pixelforge_benchmarks --benchmark_filter='^fusion_'
//
// The *_v9 rows keep the arithmetic of v9: brightness clamped in int, which
// was the library's brightness until stage v12. The other rows use the 8-bit
// arithmetic the library and lazy.hpp have now.

#include <benchmark/benchmark.h>

#include "pixelforge/filters.hpp"
#include "pixelforge/image.hpp"
#include "pixelforge/lazy.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace {

using pixelforge::Image;

constexpr int width = 3840;

// v9's brightness as a lazy filter: the byte is widened to int and clamped.
struct BrightnessV9 {
    explicit BrightnessV9(int amount) : amount(std::clamp(amount, -255, 255)) {}

    std::uint8_t operator()(std::uint8_t value) const
    {
        return static_cast<std::uint8_t>(std::clamp(value + amount, 0, 255));
    }

    int amount;
};

// v9's brightness as a pass over the image. The step is a local, so the
// loop vectorizes as the library's did.
void brightness_v9(Image& image, int amount)
{
    const int step = std::clamp(amount, -255, 255);
    std::uint8_t* const p = image.data();
    const std::size_t size = image.size();
    for (std::size_t i = 0; i < size; ++i) {
        p[i] = static_cast<std::uint8_t>(std::clamp(p[i] + step, 0, 255));
    }
}

// The two amounts of the chain, hidden from the compiler. With the constants
// 90 and -40 in view, Clang knew the sign of each step and turned even the
// int clamp of the v9 rows into saturating byte instructions, so those rows
// no longer showed v9's code. The library's brightness gets its amount at run
// time, from another file, and has to work for any sign.
struct Amounts {
    int up = 90;
    int down = -40;

    Amounts()
    {
        benchmark::DoNotOptimize(up);
        benchmark::DoNotOptimize(down);
    }
};

void set_bytes(benchmark::State& state, const Image& image)
{
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(image.size()));
}

void fusion_passes_v9(benchmark::State& state)
{
    const Amounts a;
    Image image(width, static_cast<int>(state.range(0)));
    for (auto _ : state) {
        brightness_v9(image, a.up);
        pixelforge::negative(image);
        brightness_v9(image, a.down);
        benchmark::ClobberMemory();
    }
    set_bytes(state, image);
}

void fusion_lazy_v9(benchmark::State& state)
{
    const Amounts a;
    const Image source(width, static_cast<int>(state.range(0)));
    Image result(width, source.height());
    for (auto _ : state) {
        (pixelforge::lazy::from(source) | BrightnessV9{a.up} | pixelforge::lazy::Negative{} |
         BrightnessV9{a.down})
            .assign_to(result);
        benchmark::ClobberMemory();
    }
    set_bytes(state, source);
}

void fusion_passes(benchmark::State& state)
{
    const Amounts a;
    Image image(width, static_cast<int>(state.range(0)));
    for (auto _ : state) {
        pixelforge::brightness(image, a.up);
        pixelforge::negative(image);
        pixelforge::brightness(image, a.down);
        benchmark::ClobberMemory();
    }
    set_bytes(state, image);
}

void fusion_lazy(benchmark::State& state)
{
    const Amounts a;
    const Image source(width, static_cast<int>(state.range(0)));
    Image result(width, source.height());
    for (auto _ : state) {
        (pixelforge::lazy::from(source) | pixelforge::lazy::Brightness{a.up} |
         pixelforge::lazy::Negative{} | pixelforge::lazy::Brightness{a.down})
            .assign_to(result);
        benchmark::ClobberMemory();
    }
    set_bytes(state, source);
}

void fusion_lazy_in_place(benchmark::State& state)
{
    const Amounts a;
    Image image(width, static_cast<int>(state.range(0)));
    for (auto _ : state) {
        (pixelforge::lazy::from(image) | pixelforge::lazy::Brightness{a.up} |
         pixelforge::lazy::Negative{} | pixelforge::lazy::Brightness{a.down})
            .assign_to(image);
        benchmark::ClobberMemory();
    }
    set_bytes(state, image);
}

// What the memory allows: one read and one write of every byte.
void fusion_copy(benchmark::State& state)
{
    const Image source(width, static_cast<int>(state.range(0)));
    Image result(width, source.height());
    for (auto _ : state) {
        std::copy(source.data(), source.data() + source.size(), result.data());
        benchmark::ClobberMemory();
    }
    set_bytes(state, source);
}

void rows(benchmark::Benchmark* b)
{
    for (const int r : {8, 128, 512, 2160, 8640}) {
        b->Arg(r);
    }
    b->Unit(benchmark::kMicrosecond);
}

} // namespace

BENCHMARK(fusion_passes_v9)->Apply(rows);
BENCHMARK(fusion_lazy_v9)->Apply(rows);
BENCHMARK(fusion_passes)->Apply(rows);
BENCHMARK(fusion_lazy)->Apply(rows);
BENCHMARK(fusion_lazy_in_place)->Apply(rows);
BENCHMARK(fusion_copy)->Apply(rows);
