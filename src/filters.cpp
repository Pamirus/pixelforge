#include "pixelforge/filters.hpp"

#include "pixelforge/detail/channel_traits.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace pixelforge {

using detail::ChannelTraits;

// The loop counts pixels, not bytes. An earlier version stepped through the
// bytes with `i += 3`; Clang refused to vectorize it as an "uncountable loop"
// (docs/vectorization.md): if size were near the largest size_t, i += 3 could
// wrap past zero and never reach it, so the number of iterations is unknown.
// Counting pixels with ++n has no such case, the compiler knows the loop runs
// exactly `pixels` times, and it can load 16 pixels at once and split them
// into their three channels (ld3/st3 on ARM).
template <typename T>
void grayscale(BasicImage<T>& image)
{
    T* p = image.data();
    const std::size_t pixels = image.size() / BasicImage<T>::channels;
    for (std::size_t n = 0; n < pixels; ++n) {
        T* const pixel = p + n * BasicImage<T>::channels;
        const T gray = ChannelTraits<T>::average(pixel);
        pixel[0] = gray;
        pixel[1] = gray;
        pixel[2] = gray;
    }
}

// Written in 8-bit arithmetic on purpose. The first version computed
// std::clamp<int>(p[i] + step, 0, 255): correct, but the compiler then widens
// every byte to a 32-bit number, clamps four of them per vector instruction
// and narrows them back. Stage v11 measured that: the filter ran at the same
// speed whether the image was in the cache or not, so the instructions, not
// the memory, were the limit (docs/memory-vs-compute.md).
//
// Here the sum stays a byte. For a positive step, `value + step` wraps around
// past 255 exactly when the true sum is too large, and then the result is
// smaller than value; Clang turns that into one saturating add (uqadd on ARM)
// per 16 bytes. For a negative step the result is max(value, step) - step,
// which became a vector max and a subtraction: two instructions per 16 bytes
// (checked in the assembly of Apple Clang 21; a standalone test function got
// a single uqsub, the library's loop did not).
void brighten_bytes(std::uint8_t* p, std::size_t count, int amount)
{
    amount = std::clamp(amount, -255, 255);
    if (amount >= 0) {
        const auto step = static_cast<std::uint8_t>(amount);
        for (std::size_t i = 0; i < count; ++i) {
            const auto sum = static_cast<std::uint8_t>(p[i] + step);
            p[i] = sum < p[i] ? std::uint8_t{255} : sum;
        }
    } else {
        // max(value, step) - step is value - step, or 0 where value < step.
        // Written as "subtract, then 0 if it wrapped", like the positive
        // case, Clang made it an add, a compare and a mask: three
        // instructions per 16 bytes instead of two.
        const auto step = static_cast<std::uint8_t>(-amount);
        for (std::size_t i = 0; i < count; ++i) {
            p[i] = static_cast<std::uint8_t>(std::max(p[i], step) - step);
        }
    }
}

void brighten_floats(float* p, std::size_t count, int amount)
{
    using Traits = ChannelTraits<float>;
    // Larger steps change nothing more.
    const float step = Traits::from_setting(std::clamp(amount, -255, 255));
    for (std::size_t i = 0; i < count; ++i) {
        p[i] = std::clamp(p[i] + step, 0.0f, Traits::max);
    }
}

template <typename T>
void brightness(BasicImage<T>& image, int amount)
{
    if constexpr (ChannelTraits<T>::is_8_bit) {
        brighten_bytes(image.data(), image.size(), amount);
    } else {
        brighten_floats(image.data(), image.size(), amount);
    }
}

void brightness_lookup(Image& image, int amount)
{
    const std::array<std::uint8_t, 256> table = brightness_table(amount);
    std::uint8_t* p = image.data();
    const std::size_t size = image.size();
    for (std::size_t i = 0; i < size; ++i) {
        p[i] = table[p[i]];
    }
}

template <typename T>
void negative(BasicImage<T>& image)
{
    T* p = image.data();
    const std::size_t size = image.size();
    for (std::size_t i = 0; i < size; ++i) {
        p[i] = static_cast<T>(ChannelTraits<T>::max - p[i]);
    }
}

template <typename T>
void threshold(BasicImage<T>& image, int level)
{
    using Traits = ChannelTraits<T>;
    const typename Traits::Work limit = Traits::from_setting(level);
    const T white = static_cast<T>(Traits::max);

    T* p = image.data();
    const std::size_t size = image.size();
    for (std::size_t i = 0; i < size; i += BasicImage<T>::channels) {
        const T value = Traits::average(p + i) >= limit ? white : T{0};
        p[i] = value;
        p[i + 1] = value;
        p[i + 2] = value;
    }
}

namespace {

// Swaps pixel left with pixel right, then the next pair inwards, until the two
// meet. right is the last pixel, not one past it.
template <typename T>
void mirror_pixels(T* row, int left, int right)
{
    constexpr int channels = BasicImageView<T>::channels;
    for (; left < right; ++left, --right) {
        std::swap_ranges(row + left * channels, row + (left + 1) * channels,
                         row + right * channels);
    }
}

#if defined(__ARM_NEON)

// The 16 bytes of v in the opposite order. NEON has no single instruction for
// that: rev64 reverses the bytes inside each 8-byte half, and ext then swaps
// the two halves.
uint8x16_t reversed(uint8x16_t v)
{
    const uint8x16_t halves_reversed = vrev64q_u8(v);
    return vextq_u8(halves_reversed, halves_reversed, 8);
}

uint8x16x3_t reversed(uint8x16x3_t channels)
{
    return {{reversed(channels.val[0]), reversed(channels.val[1]), reversed(channels.val[2])}};
}

// One 8-bit row with NEON, 16 pixels from each end at a time. vld3q_u8 loads
// 48 bytes and sorts them by channel, sixteen R values in one register, the G
// values in the next, the B values in the third; vst3q_u8 does the opposite.
// Reversing each of the three registers therefore reverses the order of the
// pixels and keeps the channels inside each pixel in order, which reversing
// the 48 bytes directly would not (RGB would become BGR).
//
// v8 found that the plain loop moves one byte per instruction, about 12
// instructions per pair of pixels; here 32 pixels take two loads, six
// reversals of two instructions each and two stores.
void mirror_row_neon(std::uint8_t* row, int width)
{
    constexpr int block = 16; // pixels: one NEON register per channel
    constexpr int channels = Image::channels;
    int left = 0;
    int right = width; // one past the last pixel not yet moved
    // The two blocks do not overlap while 32 pixels or more are left.
    for (; right - left >= 2 * block; left += block, right -= block) {
        std::uint8_t* const left_block = row + left * channels;
        std::uint8_t* const right_block = row + (right - block) * channels;
        const uint8x16x3_t from_left = vld3q_u8(left_block);
        const uint8x16x3_t from_right = vld3q_u8(right_block);
        vst3q_u8(left_block, reversed(from_right));
        vst3q_u8(right_block, reversed(from_left));
    }
    // Fewer than 32 pixels in the middle, pixel by pixel.
    mirror_pixels(row, left, right - 1);
}

#endif

} // namespace

// On ARM, 8-bit rows use the NEON version above. float rows, and every row on
// other processors (the Linux CI runs on x86), use the plain loop. Both give
// the same image; a test compares them with a mirror built by hand.
template <typename T>
void flip_horizontal(BasicImageView<T> view)
{
    for (int y = 0; y < view.height(); ++y) {
        T* const row = view.row(y).data();
#if defined(__ARM_NEON)
        if constexpr (std::is_same_v<T, std::uint8_t>) {
            mirror_row_neon(row, view.width());
            continue;
        }
#endif
        mirror_pixels(row, 0, view.width() - 1);
    }
}

template <typename T>
void flip_horizontal_blocked(BasicImageView<T> view)
{
    constexpr int channels = BasicImageView<T>::channels;
    constexpr int block = 16; // pixels
    for (int y = 0; y < view.height(); ++y) {
        const std::span<T> row = view.row(y);
        int left = 0;
        int right = view.width() - 1;

        // While the two blocks do not overlap: copy both out, write each back
        // to the other end with its pixels in reverse order.
        for (; right - left + 1 >= 2 * block; left += block, right -= block) {
            T* const left_block = row.data() + left * channels;
            T* const right_block = row.data() + (right - block + 1) * channels;
            T from_left[block * channels];
            T from_right[block * channels];
            std::copy_n(left_block, block * channels, from_left);
            std::copy_n(right_block, block * channels, from_right);
            for (int i = 0; i < block; ++i) {
                std::copy_n(from_right + (block - 1 - i) * channels, channels,
                            left_block + i * channels);
                std::copy_n(from_left + (block - 1 - i) * channels, channels,
                            right_block + i * channels);
            }
        }
        // What is left in the middle, fewer than two blocks, pixel by pixel.
        for (; left < right; ++left, --right) {
            std::swap_ranges(row.data() + left * channels,
                             row.data() + (left + 1) * channels, row.data() + right * channels);
        }
    }
}

namespace {

// Swaps two ranges of `count` bytes that do not overlap, 64 bytes at a time
// through a local array. A std::memcpy of a fixed size becomes vector loads
// and stores, and memcpy's ranges are not allowed to overlap, so the compiler
// does not have to check whether they do.
void swap_bytes(std::byte* a, std::byte* b, std::size_t count)
{
    constexpr std::size_t piece = 64;
    std::size_t i = 0;
    for (; i + piece <= count; i += piece) {
        std::byte held[piece];
        std::memcpy(held, a + i, piece);
        std::memcpy(a + i, b + i, piece);
        std::memcpy(b + i, held, piece);
    }
    for (; i < count; ++i) {
        std::swap(a[i], b[i]);
    }
}

} // namespace

// Until v12 the rows were swapped with std::ranges::swap_ranges. The function
// on its own was vectorized: it checked for every pair of rows whether they
// overlap, and they never do. But where the compiler inlined it into a caller
// that built the view from a whole image, such as FlipVertical::apply, which
// the command line uses, it made one check for all the rows together; that
// check failed on a 4K image, and every byte was swapped on its own: 10 to 20
// ms instead of about 1 ms. Found in v12 by the tag history, which times the
// command line's filter classes rather than the functions (docs/history). GCC
// did not vectorize swap_ranges at all (docs/vectorization.md). Swapping in
// fixed pieces leaves the compiler nothing to check, in both places.
template <typename T>
void flip_vertical(BasicImageView<T> view)
{
    for (int top = 0, bottom = view.height() - 1; top < bottom; ++top, --bottom) {
        const std::span<std::byte> upper = std::as_writable_bytes(view.row(top));
        swap_bytes(upper.data(), std::as_writable_bytes(view.row(bottom)).data(), upper.size());
    }
}

// Column x of the image, read from the bottom up, becomes row x of the result.
// The v3 code, unchanged.
template <typename T>
BasicImage<T> rotate_90_by_columns(const BasicImage<T>& image)
{
    if (image.empty()) {
        return BasicImage<T>();
    }
    constexpr int channels = BasicImage<T>::channels;
    BasicImage<T> rotated(image.height(), image.width());
    for (int x = 0; x < image.width(); ++x) {
        const std::span<T> out = rotated.row(x);
        const std::size_t column = static_cast<std::size_t>(x) * channels;
        for (int y = 0; y < image.height(); ++y) {
            const auto pixel = image.row(image.height() - 1 - y).subspan(column, channels);
            std::ranges::copy(pixel, out.begin() + y * channels);
        }
    }
    return rotated;
}

// The pixel at (x, y) of the image goes to (height - 1 - y, x) of the result.
// The two versions below differ from each other only in the order in which
// they visit the pixels. Both copy a pixel and step two offsets held in local
// variables, so their inner loops have the same few instructions.
//
// The v3 loop above has more: it calls image.row() for every pixel, and after
// every pixel it reads the image's data pointer and size back from memory.
// The pixel is copied as raw bytes (for float too: the assembly copies the
// three values with integer loads and stores, as a memmove does), and a byte
// store may change any object, the image's own members included, so the
// compiler cannot keep them in registers: the aliasing problem v9 and v10 also
// had. Local variables whose addresses are never taken cannot be changed by
// such a store. Even with the image in the fastest cache, the v3 loop takes
// 2.3 times as long per pixel (docs/measurements.md, v3).

// Row y of the image, from left to right, becomes column height - 1 - y of the
// result, from top to bottom: the reads are in order and the writes are a
// whole row of the result apart.
template <typename T>
BasicImage<T> rotate_90_by_rows(const BasicImage<T>& image)
{
    if (image.empty()) {
        return BasicImage<T>();
    }
    constexpr std::size_t channels = BasicImage<T>::channels;
    const auto width = static_cast<std::size_t>(image.width());
    const auto height = static_cast<std::size_t>(image.height());
    BasicImage<T> rotated(image.height(), image.width());
    const T* const source = image.data();
    T* const target = rotated.data();
    for (std::size_t y = 0; y < height; ++y) {
        std::size_t from = y * width * channels;
        std::size_t to = (height - 1 - y) * channels;
        for (std::size_t x = 0; x < width; ++x) {
            std::copy_n(source + from, channels, target + to);
            from += channels;
            to += height * channels;
        }
    }
    return rotated;
}

// The image is cut into blocks of tile × tile pixels, and each block is turned
// before the next one is started. Inside a block the order is that of
// rotate_90_by_columns: each row of the result is written from left to right
// from a column of the block, read from the bottom up. A block of the image
// touches only `tile` rows of it, so when the block is small enough, the
// memory those rows are in stays in the cache from one column to the next.
// With one block for the whole image (tile at least the width and the
// height), the order is the same as rotate_90_by_columns.
template <typename T>
BasicImage<T> rotate_90_tiled(const BasicImage<T>& image, int tile)
{
    if (tile < 1) {
        throw std::invalid_argument("rotation tile must be at least 1 pixel");
    }
    if (image.empty()) {
        return BasicImage<T>();
    }
    constexpr std::size_t channels = BasicImage<T>::channels;
    const auto width = static_cast<std::size_t>(image.width());
    const auto height = static_cast<std::size_t>(image.height());
    const auto step = static_cast<std::size_t>(tile);
    BasicImage<T> rotated(image.height(), image.width());
    const T* const source = image.data();
    T* const target = rotated.data();
    for (std::size_t x0 = 0; x0 < width; x0 += std::min(step, width - x0)) {
        const std::size_t x1 = x0 + std::min(step, width - x0);
        // The image's rows from the bottom up, so that each row of the result
        // is written from left to right. y1 is one past the block's last row.
        for (std::size_t y1 = height; y1 > 0; y1 -= std::min(step, y1)) {
            const std::size_t rows = std::min(step, y1);
            for (std::size_t x = x0; x < x1; ++x) {
                // Offsets, not pointers: after the block's top row `from`
                // goes below 0, which is defined for an unsigned number
                // (it wraps) but would be undefined for a pointer.
                std::size_t from = ((y1 - 1) * width + x) * channels;
                std::size_t to = (x * height + (height - y1)) * channels;
                for (std::size_t n = 0; n < rows; ++n) {
                    std::copy_n(source + from, channels, target + to);
                    from -= width * channels;
                    to += channels;
                }
            }
        }
    }
    return rotated;
}

// Blocks of 16 × 16 pixels. Measured in v12 on a 3840 × 2160 image: 5.2 ms
// for 8-bit pixels against 13.6 ms for the v3 loop and 9.8 ms for the new
// loop in the v3 order; blocks of 8 to 128 pixels were within 15% of each
// other, and for float 32 and 64 were a little faster than 16 (v3 in
// docs/measurements.md).
template <typename T>
BasicImage<T> rotate_90(const BasicImage<T>& image)
{
    return rotate_90_tiled(image, 16);
}

// The simplest version: every neighbour is visited, and checked against the
// border, for every pixel. Stage v8 moves the border checks out of the inner
// loop and measures the difference.
template <typename T>
void box_blur(BasicImage<T>& image, int radius)
{
    if (radius < 0) {
        throw std::invalid_argument("blur radius must not be negative");
    }
    if (radius == 0 || image.empty()) {
        return;
    }
    using Traits = ChannelTraits<T>;
    constexpr int channels = BasicImage<T>::channels;
    const int width = image.width();
    const int height = image.height();
    // A larger radius covers the whole image and gives the same result, and
    // capping it keeps x + dx below far from int overflow.
    radius = std::min(radius, std::max(width, height));

    // Each output pixel needs the original values of its neighbours, some of
    // which are already overwritten, so the filter reads from a copy.
    const BasicImage<T> source = image;

    for (int y = 0; y < height; ++y) {
        const std::span<T> out = image.row(y);
        for (int x = 0; x < width; ++x) {
            typename Traits::Sum sum[channels] = {};
            int count = 0;
            for (int dy = -radius; dy <= radius; ++dy) {
                for (int dx = -radius; dx <= radius; ++dx) {
                    const int sx = x + dx;
                    const int sy = y + dy;
                    if (sx < 0 || sx >= width || sy < 0 || sy >= height) {
                        continue;
                    }
                    const T* pixel = source.row(sy).data() + sx * channels;
                    for (int c = 0; c < channels; ++c) {
                        sum[c] += pixel[c];
                    }
                    ++count;
                }
            }
            for (int c = 0; c < channels; ++c) {
                out[static_cast<std::size_t>(x) * channels + c] = Traits::mean(sum[c], count);
            }
        }
    }
}

// The neighbour of a pixel at (x, y), where a position outside the image is
// replaced by the nearest position inside it.
template <typename T>
const T* nearest_pixel(const BasicImage<T>& image, int x, int y)
{
    x = std::clamp(x, 0, image.width() - 1);
    y = std::clamp(y, 0, image.height() - 1);
    return image.row(y).data() + x * BasicImage<T>::channels;
}

template <typename T>
void sharpen(BasicImage<T>& image)
{
    if (image.empty()) {
        return;
    }
    using Traits = ChannelTraits<T>;
    using Work = typename Traits::Work;
    constexpr int channels = BasicImage<T>::channels;

    // Neighbours must have their original values, so the filter reads a copy.
    const BasicImage<T> source = image;
    for (int y = 0; y < image.height(); ++y) {
        const std::span<T> out = image.row(y);
        for (int x = 0; x < image.width(); ++x) {
            const T* centre = nearest_pixel(source, x, y);
            const T* left = nearest_pixel(source, x - 1, y);
            const T* right = nearest_pixel(source, x + 1, y);
            const T* above = nearest_pixel(source, x, y - 1);
            const T* below = nearest_pixel(source, x, y + 1);
            for (int c = 0; c < channels; ++c) {
                const Work value = Work{5} * centre[c] - left[c] - right[c] - above[c] - below[c];
                out[static_cast<std::size_t>(x) * channels + c] =
                    static_cast<T>(std::clamp<Work>(value, 0, Traits::max));
            }
        }
    }
}

template <typename T>
void sobel(BasicImage<T>& image)
{
    if (image.empty()) {
        return;
    }
    using Traits = ChannelTraits<T>;
    constexpr int channels = BasicImage<T>::channels;
    const int width = image.width();
    const int height = image.height();

    // The gray level of every pixel, in the units of the channel type.
    std::vector<float> gray(static_cast<std::size_t>(width) * height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            gray[static_cast<std::size_t>(y) * width + x] =
                static_cast<float>(Traits::average(image.row(y).data() + x * channels));
        }
    }
    const auto g = [&](int x, int y) {
        x = std::clamp(x, 0, width - 1);
        y = std::clamp(y, 0, height - 1);
        return gray[static_cast<std::size_t>(y) * width + x];
    };

    const auto limit = static_cast<float>(Traits::max);
    for (int y = 0; y < height; ++y) {
        const std::span<T> out = image.row(y);
        for (int x = 0; x < width; ++x) {
            const float gx = (g(x + 1, y - 1) + 2 * g(x + 1, y) + g(x + 1, y + 1)) -
                             (g(x - 1, y - 1) + 2 * g(x - 1, y) + g(x - 1, y + 1));
            const float gy = (g(x - 1, y + 1) + 2 * g(x, y + 1) + g(x + 1, y + 1)) -
                             (g(x - 1, y - 1) + 2 * g(x, y - 1) + g(x + 1, y - 1));
            const float magnitude = std::min(std::sqrt(gx * gx + gy * gy), limit);
            // 8-bit values are rounded to the nearest whole number.
            const T value = static_cast<T>(Traits::is_8_bit ? magnitude + 0.5f : magnitude);
            for (int c = 0; c < channels; ++c) {
                out[static_cast<std::size_t>(x) * channels + c] = value;
            }
        }
    }
}

template <typename T>
void box_blur_clipped_rows(const BasicImage<T>& source, BasicImage<T>& image, int radius,
                           int y_begin, int y_end)
{
    using Traits = ChannelTraits<T>;
    constexpr int channels = BasicImage<T>::channels;
    const int width = image.width();
    const int height = image.height();
    radius = std::min(radius, std::max(width, height));

    for (int y = y_begin; y < y_end; ++y) {
        const std::span<T> out = image.row(y);
        // The rows of the window that lie inside the image. They are the same
        // for every pixel of this row.
        const int top = std::max(y - radius, 0);
        const int bottom = std::min(y + radius, height - 1);
        for (int x = 0; x < width; ++x) {
            // The columns of the window inside the image, worked out once.
            const int left = std::max(x - radius, 0);
            const int right = std::min(x + radius, width - 1);
            const int count = (right - left + 1) * (bottom - top + 1);

            typename Traits::Sum sum[channels] = {};
            for (int sy = top; sy <= bottom; ++sy) {
                const T* pixel = source.row(sy).data() + left * channels;
                for (int sx = left; sx <= right; ++sx, pixel += channels) {
                    for (int c = 0; c < channels; ++c) {
                        sum[c] += pixel[c];
                    }
                }
            }
            for (int c = 0; c < channels; ++c) {
                out[static_cast<std::size_t>(x) * channels + c] = Traits::mean(sum[c], count);
            }
        }
    }
}

template <typename T>
void box_blur_clipped(BasicImage<T>& image, int radius)
{
    if (radius < 0) {
        throw std::invalid_argument("blur radius must not be negative");
    }
    if (radius == 0 || image.empty()) {
        return;
    }
    const BasicImage<T> source = image;
    box_blur_clipped_rows(source, image, radius, 0, image.height());
}

// Two running sums instead of adding up the whole window for every pixel.
//
// column[x] holds, for every channel, the sum of column x over the rows
// top..bottom of the current window. Moving the window down one row adds the
// row that enters at the bottom and subtracts the row that leaves at the top:
// two operations per value, whatever the radius. For one output row, a second
// running sum slides along `column` the same way, adding the column that
// enters on the right and subtracting the one that leaves on the left. The sum
// of the columns left..right is the sum of the whole window, so each pixel
// costs about four additions per channel instead of (2r + 1)^2.
//
// 8-bit values are added as whole numbers, which is exact in any order, so the
// result equals box_blur_clipped bit for bit. float sums are kept in double:
// adding and subtracting thousands of times in float would let rounding
// errors build up along the row, and the result still differs from the other
// blurs in the last bits, because the order of the additions is different.
template <typename T>
void box_blur_running(BasicImage<T>& image, int radius)
{
    if (radius < 0) {
        throw std::invalid_argument("blur radius must not be negative");
    }
    if (radius == 0 || image.empty()) {
        return;
    }
    using Traits = ChannelTraits<T>;
    using Running = std::conditional_t<Traits::is_8_bit, std::uint64_t, double>;
    constexpr int channels = BasicImage<T>::channels;
    const int width = image.width();
    const int height = image.height();
    radius = std::min(radius, std::max(width, height));

    const BasicImage<T> source = image;
    const auto values = static_cast<std::size_t>(width) * channels;
    std::vector<Running> column(values, Running{0});

    auto add_row = [&](int y) {
        const T* const row = source.row(y).data();
        for (std::size_t i = 0; i < values; ++i) {
            column[i] += row[i];
        }
    };
    auto subtract_row = [&](int y) {
        const T* const row = source.row(y).data();
        for (std::size_t i = 0; i < values; ++i) {
            column[i] -= row[i];
        }
    };

    // The window of row 0 covers the rows 0 to radius (or fewer).
    for (int y = 0; y <= std::min(radius, height - 1); ++y) {
        add_row(y);
    }
    for (int y = 0; y < height; ++y) {
        const int rows = std::min(y + radius, height - 1) - std::max(y - radius, 0) + 1;
        T* const out = image.row(y).data();

        // The window of pixel 0 covers the columns 0 to radius (or fewer).
        Running sum[channels] = {};
        for (int x = 0; x <= std::min(radius, width - 1); ++x) {
            for (int c = 0; c < channels; ++c) {
                sum[c] += column[static_cast<std::size_t>(x) * channels + c];
            }
        }
        for (int x = 0; x < width; ++x) {
            const int columns = std::min(x + radius, width - 1) - std::max(x - radius, 0) + 1;
            const int count = rows * columns;
            for (int c = 0; c < channels; ++c) {
                out[static_cast<std::size_t>(x) * channels + c] =
                    Traits::mean(static_cast<typename Traits::Sum>(sum[c]), count);
            }
            // Slide to pixel x + 1: column x + radius + 1 enters, x - radius leaves.
            if (x + radius + 1 < width) {
                for (int c = 0; c < channels; ++c) {
                    sum[c] += column[static_cast<std::size_t>(x + radius + 1) * channels + c];
                }
            }
            if (x - radius >= 0) {
                for (int c = 0; c < channels; ++c) {
                    sum[c] -= column[static_cast<std::size_t>(x - radius) * channels + c];
                }
            }
        }
        // Slide to row y + 1: row y + radius + 1 enters, row y - radius leaves.
        if (y + radius + 1 < height) {
            add_row(y + radius + 1);
        }
        if (y - radius >= 0) {
            subtract_row(y - radius);
        }
    }
}

// Explicit instantiations: the compiler generates each filter for both
// channel types here, so the declarations in filters.hpp are all other files
// need.
template void grayscale(Image&);
template void grayscale(FloatImage&);
template void brightness(Image&, int);
template void brightness(FloatImage&, int);
template void negative(Image&);
template void negative(FloatImage&);
template void threshold(Image&, int);
template void threshold(FloatImage&, int);
template void flip_horizontal(ImageView);
template void flip_horizontal(FloatImageView);
template void flip_horizontal_blocked(ImageView);
template void flip_horizontal_blocked(FloatImageView);
template void flip_vertical(ImageView);
template void flip_vertical(FloatImageView);
template Image rotate_90(const Image&);
template FloatImage rotate_90(const FloatImage&);
template Image rotate_90_by_columns(const Image&);
template FloatImage rotate_90_by_columns(const FloatImage&);
template Image rotate_90_by_rows(const Image&);
template FloatImage rotate_90_by_rows(const FloatImage&);
template Image rotate_90_tiled(const Image&, int);
template FloatImage rotate_90_tiled(const FloatImage&, int);
template void box_blur(Image&, int);
template void box_blur(FloatImage&, int);
template void box_blur_clipped(Image&, int);
template void box_blur_clipped_rows(const Image&, Image&, int, int, int);
template void box_blur_clipped_rows(const FloatImage&, FloatImage&, int, int, int);
template void box_blur_clipped(FloatImage&, int);
template void box_blur_running(Image&, int);
template void box_blur_running(FloatImage&, int);
template void sharpen(Image&);
template void sharpen(FloatImage&);
template void sobel(Image&);
template void sobel(FloatImage&);

void Grayscale::apply(Image& image) const
{
    grayscale(image);
}

std::string Grayscale::description() const
{
    return "grayscale";
}

void Brightness::apply(Image& image) const
{
    brightness(image, amount_);
}

std::string Brightness::description() const
{
    return std::format("brightness {}", amount_);
}

void Negative::apply(Image& image) const
{
    negative(image);
}

std::string Negative::description() const
{
    return "negative";
}

void Threshold::apply(Image& image) const
{
    threshold(image, level_);
}

std::string Threshold::description() const
{
    return std::format("threshold {}", level_);
}

void FlipHorizontal::apply(Image& image) const
{
    flip_horizontal(image);
}

std::string FlipHorizontal::description() const
{
    return "flip horizontal";
}

void FlipVertical::apply(Image& image) const
{
    flip_vertical(image);
}

std::string FlipVertical::description() const
{
    return "flip vertical";
}

// The rotated image is a temporary, so assigning it moves its pixels in.
void Rotate90::apply(Image& image) const
{
    image = rotate_90(image);
}

std::string Rotate90::description() const
{
    return "rotate 90";
}

void BoxBlur::apply(Image& image) const
{
    box_blur_running(image, radius_);
}

std::string BoxBlur::description() const
{
    return std::format("blur {}", radius_);
}

void Sharpen::apply(Image& image) const
{
    sharpen(image);
}

std::string Sharpen::description() const
{
    return "sharpen";
}

void Sobel::apply(Image& image) const
{
    sobel(image);
}

std::string Sobel::description() const
{
    return "sobel";
}

} // namespace pixelforge
