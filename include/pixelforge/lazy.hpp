#pragma once

// Lazy filter chains with expression templates.
//
//     Image out = (lazy::from(image) | lazy::Brightness{30} | lazy::Negative{}
//                  | lazy::Brightness{-10}).evaluate();
//
// builds no image and touches no pixel. Each `|` returns a new object whose
// *type* records the filters so far: Chain<uint8_t, Brightness, Negative, ...>.
// The pixels are read, filtered and written once, when the chain is assigned
// to an image (`assign_to`, `evaluate`). The step-by-step way (apply one
// filter, then the next) runs over all 24.9 MB of a 4K image once per filter.
//
// This works because these filters are *pointwise*: the new value of a
// channel depends only on its old value. A blur or a flip needs neighbours or
// other positions, and could not be fused like this without more machinery.

#include "pixelforge/detail/channel_traits.hpp"
#include "pixelforge/image.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace pixelforge::lazy {

// A filter in a chain is a small function object from one channel value to
// another. operator() is a template so that one object works on 8-bit and
// float images; the arithmetic is the one of filters.cpp.
struct Negative {
    template <typename T>
    T operator()(T value) const
    {
        return static_cast<T>(detail::ChannelTraits<T>::max - value);
    }
};

struct Brightness {
    // As in brightness(): steps beyond +-255 change nothing more.
    explicit Brightness(int amount) : amount_(std::clamp(amount, -255, 255)) {}

    template <typename T>
    T operator()(T value) const
    {
        if constexpr (std::is_same_v<T, std::uint8_t>) {
            // Stage v12: in 8-bit arithmetic, like brighten_bytes in
            // filters.cpp. Up to v11 this was std::clamp<int>(value + amount),
            // which made the compiler widen every byte to 32 bits, clamp four
            // values per instruction and narrow them again: 35 instructions
            // per 16 bytes for the whole chain of three. The in-place passes
            // had the same int arithmetic, about 41 instructions per 16 bytes
            // in three loops. The instructions, not the memory, set the time,
            // so saving two of the three trips through memory changed little;
            // that is why the two tied in v9 (docs/measurements.md). Now the
            // chain is five vector instructions per 16 bytes and waits for
            // memory, and then the one pass wins.
            //
            // Both steps are done every time, one of them by zero: a
            // saturating add of `up` (the sum wraps past 255 exactly when it is
            // too large) and a subtraction of `down` that stops at 0. That
            // needs no branch on the sign, which matters in a fused loop where
            // two Brightness filters would otherwise give four loop versions.
            const auto up = static_cast<std::uint8_t>(std::max(amount_, 0));
            const auto down = static_cast<std::uint8_t>(std::max(-amount_, 0));
            const auto sum = static_cast<std::uint8_t>(value + up);
            const std::uint8_t raised = sum < value ? std::uint8_t{255} : sum;
            return static_cast<std::uint8_t>(std::max(raised, down) - down);
        } else {
            using Traits = detail::ChannelTraits<T>;
            return std::clamp(value + Traits::from_setting(amount_), T{0}, Traits::max);
        }
    }

private:
    int amount_;
};

// The image to read, plus the list of filters as a tuple. Chain holds a
// pointer into the source image, not a copy: the source has to outlive it.
template <typename T, typename... Ops>
class Chain {
public:
    Chain(const BasicImage<T>& source, std::tuple<Ops...> ops)
        : source_(&source), ops_(std::move(ops))
    {
    }

    // The new value of channel i: the old one through every filter in order.
    T operator[](std::size_t i) const
    {
        return run(ops_, source_->data()[i]);
    }

    // Add a filter to the end. Nothing is computed.
    template <typename Op>
    Chain<T, Ops..., Op> operator|(Op op) const
    {
        return {*source_, std::tuple_cat(ops_, std::tuple<Op>(std::move(op)))};
    }

    // One pass over the pixels. `out` must have the size of the source; it may
    // be the source itself, because each value is read before it is written.
    void assign_to(BasicImage<T>& out) const
    {
        if (out.width() != source_->width() || out.height() != source_->height()) {
            throw std::invalid_argument("the result image must have the size of the source");
        }
        // The source pointer and the filters go into local variables first.
        // The first version called operator[] here and read source_ and ops_
        // through `this` on every turn. Since a store through a uint8_t* may
        // change any object, Clang had to read them again after each store
        // and gave up on vectorizing the loop ("cannot identify array
        // bounds"); the lazy chain then ran about four times slower than the
        // three passes it was meant to beat. Locals cannot be changed by the
        // store, so the loop sees only the arithmetic.
        const T* const src = source_->data();
        const std::tuple<Ops...> ops = ops_;
        T* const dst = out.data();
        const std::size_t size = out.size();
        // In place, the same loop with one pointer (stage v12). With two
        // pointers the compiler does not know whether they overlap, so it
        // checks before the vector loop: if dst is less than one step of the
        // vector loop after src (16 bytes in the v11 code), the stores of one
        // step could change bytes a later load has to read, and the vector
        // loop would see other values than the byte loop. Then it takes the
        // byte loop. When dst == src the
        // distance is 0, so an in-place chain ran one byte at a time; the
        // check cannot tell "the same place" (safe here, each value is read
        // before it is written) from "a few bytes apart" (not safe). Two
        // images never overlap otherwise: each owns its own vector.
        if (dst == src) {
            for (std::size_t i = 0; i < size; ++i) {
                dst[i] = run(ops, dst[i]);
            }
            return;
        }
        for (std::size_t i = 0; i < size; ++i) {
            dst[i] = run(ops, src[i]);
        }
    }

    BasicImage<T> evaluate() const
    {
        BasicImage<T> result(source_->width(), source_->height());
        assign_to(result);
        return result;
    }

private:
    // The value through every filter in order. The fold expression unrolls at
    // compile time, so the loop that calls this has the whole chain in view.
    static T run(const std::tuple<Ops...>& ops, T value)
    {
        std::apply([&](const Ops&... op) { ((value = op(value)), ...); }, ops);
        return value;
    }

    const BasicImage<T>* source_;
    std::tuple<Ops...> ops_;
};

// The start of a chain: an image and no filters yet.
template <typename T>
Chain<T> from(const BasicImage<T>& image)
{
    return {image, {}};
}

} // namespace pixelforge::lazy
