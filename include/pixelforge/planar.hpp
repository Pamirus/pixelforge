#pragma once

// An image stored in planes: all the red values, then all the green values,
// then all the blue ones (RRR…GGG…BBB…), where Image keeps each pixel's three
// values together (RGBRGB…). The two layouts hold the same information. Which
// one is faster depends on how an operation reads it, and stage v8 measures
// that. Like BasicImage, the class is a template over the channel type, with
// the aliases PlanarImage (8-bit) and FloatPlanarImage; v8 had the 8-bit
// class only, and v12 added float to repeat the measurements with it.
//
//   interleaved:  R0 G0 B0 R1 G1 B1 R2 G2 B2 …    pixel-wise work reads one
//                                                  stretch of memory
//   planar:       R0 R1 R2 … G0 G1 G2 … B0 B1 B2 … work on one channel reads
//                                                  only that channel's plane

#include "pixelforge/image.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace pixelforge {

template <typename T>
class BasicPlanarImage {
public:
    using channel_type = T;
    static constexpr int channels = BasicImage<T>::channels;

    // An empty image: no pixels, width and height 0.
    BasicPlanarImage() = default;

    // A black width × height image. Throws std::invalid_argument if width or
    // height is not positive, and std::length_error if the image is too large,
    // like Image does.
    BasicPlanarImage(int width, int height)
        : data_(detail::channel_count(width, height)), width_(width), height_(height)
    {
    }

    int width() const noexcept { return data_.empty() ? 0 : width_; }
    int height() const noexcept { return data_.empty() ? 0 : height_; }
    bool empty() const noexcept { return data_.empty(); }

    // Number of values in all three planes together.
    std::size_t size() const noexcept { return data_.size(); }

    // The width × height values of one channel: 0 is red, 1 green, 2 blue.
    // Not checked, like operator[].
    std::span<T> plane(int channel) noexcept
    {
        return {data_.data() + plane_size() * static_cast<std::size_t>(channel), plane_size()};
    }
    std::span<const T> plane(int channel) const noexcept
    {
        return {data_.data() + plane_size() * static_cast<std::size_t>(channel), plane_size()};
    }

    // All three planes in one block, red first.
    T* data() noexcept { return data_.data(); }
    const T* data() const noexcept { return data_.data(); }

private:
    std::size_t plane_size() const noexcept { return data_.size() / channels; }

    std::vector<T> data_;
    int width_ = 0;
    int height_ = 0;
};

using PlanarImage = BasicPlanarImage<std::uint8_t>;
using FloatPlanarImage = BasicPlanarImage<float>;

// The same pixels in the other layout. Both copy every value.
template <typename T>
[[nodiscard]] BasicPlanarImage<T> to_planar(const BasicImage<T>& image);
template <typename T>
[[nodiscard]] BasicImage<T> to_interleaved(const BasicPlanarImage<T>& image);

// The filters of filters.hpp that a planar layout changes, with the same
// arithmetic, so the two layouts give the same pixels.
template <typename T>
void grayscale(BasicPlanarImage<T>& image);
template <typename T>
void brightness(BasicPlanarImage<T>& image, int amount);

// Adds amount (on the 0 to 255 scale, as for brightness) to one channel only,
// clamped to the channel's range: 0 is red, 1 green, 2 blue. Throws
// std::invalid_argument for another channel number. There is a version for
// each layout. A planar image reads and writes only that channel's plane; an
// interleaved one has to step through all of its memory to reach every third
// value.
template <typename T>
void brighten_channel(BasicPlanarImage<T>& image, int channel, int amount);
template <typename T>
void brighten_channel(BasicImage<T>& image, int channel, int amount);

} // namespace pixelforge
