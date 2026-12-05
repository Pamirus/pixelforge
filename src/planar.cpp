#include "pixelforge/planar.hpp"

#include "pixelforge/detail/channel_traits.hpp"
#include "pixelforge/filters.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace pixelforge {

using detail::ChannelTraits;

namespace {

void check_channel(int channel)
{
    if (channel < 0 || channel >= Image::channels) {
        throw std::invalid_argument("channel must be 0 (red), 1 (green) or 2 (blue)");
    }
}

// value + step, kept in the channel's range. step is already on the channel's
// scale: an int for 8-bit channels, a fraction of 1 for float ones.
template <typename T>
T brightened(T value, typename ChannelTraits<T>::Work step)
{
    using Work = typename ChannelTraits<T>::Work;
    return static_cast<T>(std::clamp(value + step, Work{0}, ChannelTraits<T>::max));
}

template <typename T>
typename ChannelTraits<T>::Work channel_step(int amount)
{
    return ChannelTraits<T>::from_setting(std::clamp(amount, -255, 255));
}

} // namespace

template <typename T>
BasicPlanarImage<T> to_planar(const BasicImage<T>& image)
{
    if (image.empty()) {
        return BasicPlanarImage<T>();
    }
    BasicPlanarImage<T> planar(image.width(), image.height());
    const T* in = image.data();
    T* red = planar.plane(0).data();
    T* green = planar.plane(1).data();
    T* blue = planar.plane(2).data();
    const std::size_t pixels = planar.plane(0).size();
    for (std::size_t i = 0; i < pixels; ++i) {
        red[i] = in[3 * i];
        green[i] = in[3 * i + 1];
        blue[i] = in[3 * i + 2];
    }
    return planar;
}

template <typename T>
BasicImage<T> to_interleaved(const BasicPlanarImage<T>& image)
{
    if (image.empty()) {
        return BasicImage<T>();
    }
    BasicImage<T> result(image.width(), image.height());
    T* out = result.data();
    const T* red = image.plane(0).data();
    const T* green = image.plane(1).data();
    const T* blue = image.plane(2).data();
    const std::size_t pixels = image.plane(0).size();
    for (std::size_t i = 0; i < pixels; ++i) {
        out[3 * i] = red[i];
        out[3 * i + 1] = green[i];
        out[3 * i + 2] = blue[i];
    }
    return result;
}

// The three planes are read side by side, one value from each per pixel.
template <typename T>
void grayscale(BasicPlanarImage<T>& image)
{
    if (image.empty()) {
        return;
    }
    T* red = image.plane(0).data();
    T* green = image.plane(1).data();
    T* blue = image.plane(2).data();
    const std::size_t pixels = image.plane(0).size();
    for (std::size_t i = 0; i < pixels; ++i) {
        const T gray = ChannelTraits<T>::average(red[i], green[i], blue[i]);
        red[i] = gray;
        green[i] = gray;
        blue[i] = gray;
    }
}

// Every value gets the same treatment, so the planes can be handled as one
// block, by the same function as the interleaved filter. Until v12 the 8-bit
// version here had a loop of its own that clamped in int, the kind of loop v11
// measured at less than a third of the speed of the 8-bit arithmetic that is
// now in brighten_bytes (in v8 the interleaved filter clamped in int as well).
template <typename T>
void brightness(BasicPlanarImage<T>& image, int amount)
{
    if constexpr (ChannelTraits<T>::is_8_bit) {
        brighten_bytes(image.data(), image.size(), amount);
    } else {
        brighten_floats(image.data(), image.size(), amount);
    }
}

template <typename T>
void brighten_channel(BasicPlanarImage<T>& image, int channel, int amount)
{
    check_channel(channel);
    const auto step = channel_step<T>(amount);
    for (T& value : image.plane(channel)) {
        value = brightened(value, step);
    }
}

template <typename T>
void brighten_channel(BasicImage<T>& image, int channel, int amount)
{
    check_channel(channel);
    const auto step = channel_step<T>(amount);
    // Counts pixels rather than stepping by 3 through the values, for the same
    // reason as grayscale(): a loop with `i += 3` is "uncountable" to Clang and
    // is not vectorized.
    T* const p = image.data() + channel;
    const std::size_t pixels = image.size() / BasicImage<T>::channels;
    for (std::size_t n = 0; n < pixels; ++n) {
        p[n * BasicImage<T>::channels] = brightened(p[n * BasicImage<T>::channels], step);
    }
}

template PlanarImage to_planar(const Image&);
template FloatPlanarImage to_planar(const FloatImage&);
template Image to_interleaved(const PlanarImage&);
template FloatImage to_interleaved(const FloatPlanarImage&);
template void grayscale(PlanarImage&);
template void grayscale(FloatPlanarImage&);
template void brightness(PlanarImage&, int);
template void brightness(FloatPlanarImage&, int);
template void brighten_channel(PlanarImage&, int, int);
template void brighten_channel(FloatPlanarImage&, int, int);
template void brighten_channel(Image&, int, int);
template void brighten_channel(FloatImage&, int, int);

} // namespace pixelforge
