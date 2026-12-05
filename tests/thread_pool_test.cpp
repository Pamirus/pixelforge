// The thread pool must split the work like parallel_chunks, on every call,
// however many calls the same pool gets, and the filters run on a pool must
// give the serial filters' pixels.

#include <gtest/gtest.h>

#include "pixelforge/filters.hpp"
#include "pixelforge/image.hpp"
#include "pixelforge/parallel.hpp"
#include "pixelforge/thread_pool.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

using namespace pixelforge;

namespace {

Image make_pattern(int width, int height)
{
    Image image(width, height);
    for (std::size_t i = 0; i < image.size(); ++i) {
        image.data()[i] = static_cast<std::uint8_t>((i * 53 + 7) % 256);
    }
    return image;
}

const unsigned pool_sizes[] = {0, 1, 2, 3, 6, 64};

} // namespace

TEST(ThreadPool, SizeCountsTheCallingThread)
{
    EXPECT_EQ(ThreadPool(0).size(), 1u);
    EXPECT_EQ(ThreadPool(1).size(), 1u);
    EXPECT_EQ(ThreadPool(4).size(), 4u);
}

// The same pool is used for every count, so a call with fewer pieces than
// workers is followed by calls with more, and the reuse itself is tested.
TEST(ThreadPool, EveryIndexIsVisitedExactlyOnceOnEveryCall)
{
    for (const unsigned threads : pool_sizes) {
        ThreadPool pool(threads);
        for (int round = 0; round < 3; ++round) {
            for (const std::size_t count : {0u, 1u, 2u, 7u, 100u, 1001u}) {
                std::vector<std::atomic<int>> visits(count);
                pool.run_chunks(count, [&visits](std::size_t begin, std::size_t end) {
                    for (std::size_t i = begin; i < end; ++i) {
                        ++visits[i];
                    }
                });
                for (std::size_t i = 0; i < count; ++i) {
                    ASSERT_EQ(visits[i].load(), 1)
                        << "count " << count << ", threads " << threads << ", round " << round;
                }
            }
        }
    }
}

// Piece t is the t-th slice of the range, and each number is used once.
TEST(ThreadPool, PieceNumbersAreBelowTheSizeAndUsedOnce)
{
    ThreadPool pool(5);
    const std::size_t count = 23;
    std::vector<std::atomic<int>> calls(pool.size());
    std::vector<std::size_t> begins(pool.size());
    pool.run_chunks_indexed(count, [&](unsigned t, std::size_t begin, std::size_t) {
        ASSERT_LT(t, pool.size());
        ++calls[t];
        begins[t] = begin; // each t writes only its own element
    });
    for (unsigned t = 0; t < pool.size(); ++t) {
        EXPECT_EQ(calls[t].load(), 1) << "piece " << t;
        EXPECT_EQ(begins[t], t * (count / pool.size())) << "piece " << t;
    }
}

// Many small calls in a row: a worker that missed a wake-up, or a caller that
// returned before a worker had finished, would show up as a wrong sum here
// (and ThreadSanitizer would report the race).
TEST(ThreadPool, ManyCallsInARowAllFinish)
{
    ThreadPool pool(4);
    std::vector<int> values(64, 0);
    for (int call = 0; call < 2000; ++call) {
        pool.run_chunks(values.size(), [&values](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                ++values[i];
            }
        });
    }
    for (const int value : values) {
        ASSERT_EQ(value, 2000);
    }
}

TEST(ThreadPool, APoolThatIsNeverUsedStopsCleanly)
{
    for (const unsigned threads : pool_sizes) {
        ThreadPool pool(threads);
    }
}

TEST(ThreadPool, FiltersOnAPoolMatchTheSerialFilters)
{
    ThreadPool pool(3);
    for (const auto [w, h] : {std::pair{1, 1}, std::pair{17, 13}, std::pair{3, 40}}) {
        Image expected = make_pattern(w, h);
        Image actual = expected;
        brightness(expected, -70);
        brightness_parallel(actual, -70, pool);
        EXPECT_EQ(std::vector(actual.data(), actual.data() + actual.size()),
                  std::vector(expected.data(), expected.data() + expected.size()));

        expected = make_pattern(w, h);
        actual = expected;
        grayscale(expected);
        grayscale_parallel(actual, pool);
        EXPECT_EQ(std::vector(actual.data(), actual.data() + actual.size()),
                  std::vector(expected.data(), expected.data() + expected.size()));

        expected = make_pattern(w, h);
        actual = expected;
        box_blur_clipped(expected, 2);
        box_blur_parallel(actual, 2, pool);
        EXPECT_EQ(std::vector(actual.data(), actual.data() + actual.size()),
                  std::vector(expected.data(), expected.data() + expected.size()));
    }
}

TEST(ThreadPool, FloatFiltersOnAPoolMatchTheSerialFilters)
{
    ThreadPool pool(3);
    const auto values = [](const FloatImage& image) {
        return std::vector(image.data(), image.data() + image.size());
    };
    for (const auto [w, h] : {std::pair{1, 1}, std::pair{17, 13}, std::pair{3, 40}}) {
        const FloatImage original = to_float(make_pattern(w, h));
        FloatImage expected = original;
        FloatImage actual = original;
        brightness(expected, -70);
        brightness_parallel(actual, -70, pool);
        EXPECT_EQ(values(actual), values(expected));

        expected = original;
        actual = original;
        grayscale(expected);
        grayscale_parallel(actual, pool);
        EXPECT_EQ(values(actual), values(expected));

        expected = original;
        actual = original;
        box_blur_clipped(expected, 2);
        box_blur_parallel(actual, 2, pool);
        EXPECT_EQ(values(actual), values(expected));
    }
}
