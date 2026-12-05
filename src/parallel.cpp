#include "pixelforge/parallel.hpp"

#include "pixelforge/detail/channel_traits.hpp"
#include "pixelforge/filters.hpp"

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace pixelforge {

using detail::ChannelTraits;

namespace {

// Each filter is written once against `split`, which is called as
// split(count, work) and runs work(begin, end) on pieces of [0, count): either
// with new threads (parallel_chunks) or on a ThreadPool. So the two versions
// differ only in how the threads are found, which is what v12 measures.
template <typename T, typename Split>
void brightness_split(BasicImage<T>& image, int amount, Split split)
{
    T* const p = image.data();
    split(image.size(), [=](std::size_t begin, std::size_t end) {
        if constexpr (ChannelTraits<T>::is_8_bit) {
            brighten_bytes(p + begin, end - begin, amount);
        } else {
            brighten_floats(p + begin, end - begin, amount);
        }
    });
}

template <typename T, typename Split>
void grayscale_split(BasicImage<T>& image, Split split)
{
    T* const p = image.data();
    const std::size_t pixels = image.size() / BasicImage<T>::channels;
    // The pieces are counted in pixels, so no piece cuts a pixel in two.
    split(pixels, [=](std::size_t begin, std::size_t end) {
        // A local copy of the captured pointer, read once. The ThreadPool hands
        // the address of this lambda to a std::function, so the lambda object
        // "escapes", and a store through a std::uint8_t pointer may change any
        // object, this lambda's captured p included. Without the copy the
        // compiler read p from the lambda again after every store and did not
        // vectorize the loop: on one thread the pool version took 8 to 19 ms
        // against 1.5 to 1.8 ms (v12). The lazy chain had the same problem in v9.
        // (A store through a float pointer, by the aliasing rules, cannot change
        // a pointer, so for float images the copy should make no difference.)
        T* const base = p;
        for (std::size_t n = begin; n < end; ++n) {
            T* const pixel = base + n * BasicImage<T>::channels;
            const T gray = ChannelTraits<T>::average(pixel);
            pixel[0] = gray;
            pixel[1] = gray;
            pixel[2] = gray;
        }
    });
}

template <typename T, typename Split>
void box_blur_split(BasicImage<T>& image, int radius, Split split)
{
    if (radius < 0) {
        throw std::invalid_argument("blur radius must not be negative");
    }
    if (radius == 0 || image.empty()) {
        return;
    }
    // Every thread reads this unchanged copy and writes its own rows of image.
    const BasicImage<T> source = image;
    BasicImage<T>* const out = &image;
    split(static_cast<std::size_t>(image.height()),
          [&source, out, radius](std::size_t begin, std::size_t end) {
              box_blur_clipped_rows(source, *out, radius, static_cast<int>(begin),
                                    static_cast<int>(end));
          });
}

auto new_threads(unsigned threads)
{
    return [threads](std::size_t count, auto work) { parallel_chunks(count, threads, work); };
}

auto on_pool(ThreadPool& pool)
{
    return [&pool](std::size_t count, auto work) { pool.run_chunks(count, work); };
}

} // namespace

template <typename T>
void brightness_parallel(BasicImage<T>& image, int amount, unsigned threads)
{
    brightness_split(image, amount, new_threads(threads));
}

template <typename T>
void grayscale_parallel(BasicImage<T>& image, unsigned threads)
{
    grayscale_split(image, new_threads(threads));
}

template <typename T>
void box_blur_parallel(BasicImage<T>& image, int radius, unsigned threads)
{
    box_blur_split(image, radius, new_threads(threads));
}

template <typename T>
void brightness_parallel(BasicImage<T>& image, int amount, ThreadPool& pool)
{
    brightness_split(image, amount, on_pool(pool));
}

template <typename T>
void grayscale_parallel(BasicImage<T>& image, ThreadPool& pool)
{
    grayscale_split(image, on_pool(pool));
}

template <typename T>
void box_blur_parallel(BasicImage<T>& image, int radius, ThreadPool& pool)
{
    box_blur_split(image, radius, on_pool(pool));
}

template void brightness_parallel(Image&, int, unsigned);
template void brightness_parallel(FloatImage&, int, unsigned);
template void grayscale_parallel(Image&, unsigned);
template void grayscale_parallel(FloatImage&, unsigned);
template void box_blur_parallel(Image&, int, unsigned);
template void box_blur_parallel(FloatImage&, int, unsigned);
template void brightness_parallel(Image&, int, ThreadPool&);
template void brightness_parallel(FloatImage&, int, ThreadPool&);
template void grayscale_parallel(Image&, ThreadPool&);
template void grayscale_parallel(FloatImage&, ThreadPool&);
template void box_blur_parallel(Image&, int, ThreadPool&);
template void box_blur_parallel(FloatImage&, int, ThreadPool&);

} // namespace pixelforge
