#pragma once

// A fixed set of threads that are started once and then reused (stage v12).
//
// parallel_chunks (parallel.hpp) starts new std::threads on every call and
// joins them at the end. In v10, brightness and grayscale got 2 to 3 times
// slower with more threads, and the guess was that starting threads is the
// cost: creating a thread asks the operating system for a stack and a new
// schedulable thread, a few tens of microseconds, against a filter pass that
// takes about a millisecond. This pool pays that once, in the constructor.
//
// The guess was wrong: starting threads costs 20 to 75 µs per call, and the
// slowdown came from worker code that was not vectorized (v10 in
// docs/measurements.md).
// The pool stays, because for small images those microseconds do count.
//
// How a call works. The pool has `threads - 1` workers; the calling thread is
// the last one and does a piece itself, as in parallel_chunks. A call stores
// the job, adds one to a generation counter and wakes the workers through a
// condition variable. Each worker that sees a new
// generation does its piece, and the last one to finish wakes the caller,
// which has waited on a second condition variable. Between calls the workers
// sleep in the condition variable's wait and use no processor time.
//
// One call at a time: the run functions must not be called from two threads
// at once, or from inside a job. The work must not throw: an exception on a worker
// thread ends the program (std::terminate), as it did with std::thread.

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace pixelforge {

class ThreadPool {
public:
    // threads is the number of pieces a call is split into at most; 0 is
    // treated as 1 (no worker, the caller does everything).
    explicit ThreadPool(unsigned threads);

    // Wakes the workers with a stop request and joins them.
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    unsigned size() const noexcept { return static_cast<unsigned>(workers_.size()) + 1; }

    // The same contract as parallel_chunks_indexed(count, size(), work): calls
    // work(t, begin, end) on pieces that cover [0, count) and returns when all
    // of them are done.
    template <typename Work>
    void run_chunks_indexed(std::size_t count, Work work)
    {
        const unsigned pieces = count < size() ? static_cast<unsigned>(count) : size();
        if (pieces <= 1) {
            work(0u, std::size_t{0}, count);
            return;
        }
        const std::size_t piece = count / pieces;
        // The job is only referenced, not copied: work lives on this stack
        // frame, and run() does not return before every worker is done with it.
        run(pieces, [&work, piece, pieces, count](unsigned t) {
            const std::size_t end = t + 1 == pieces ? count : (t + 1) * piece;
            work(t, t * piece, end);
        });
    }

    // The same without the number of the piece: work(begin, end).
    template <typename Work>
    void run_chunks(std::size_t count, Work work)
    {
        run_chunks_indexed(count, [&work](unsigned, std::size_t begin, std::size_t end) {
            work(begin, end);
        });
    }

private:
    // Runs job(0) to job(pieces - 2) on the workers and job(pieces - 1) here.
    void run(unsigned pieces, const std::function<void(unsigned)>& job);
    void worker_loop(unsigned index);

    std::vector<std::thread> workers_;

    // Everything below is shared with the workers and guarded by mutex_.
    std::mutex mutex_;
    std::condition_variable wake_workers_;
    std::condition_variable wake_caller_;
    const std::function<void(unsigned)>* job_ = nullptr;
    std::uint64_t generation_ = 0; // one more for every call
    unsigned active_ = 0;          // workers that take part in this call
    unsigned unfinished_ = 0;      // of those, how many have not finished
    bool stopping_ = false;
};

} // namespace pixelforge
