#include "pixelforge/thread_pool.hpp"

namespace pixelforge {

ThreadPool::ThreadPool(unsigned threads)
{
    const unsigned workers = threads > 1 ? threads - 1 : 0;
    workers_.reserve(workers);
    for (unsigned index = 0; index < workers; ++index) {
        workers_.emplace_back([this, index] { worker_loop(index); });
    }
}

ThreadPool::~ThreadPool()
{
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_workers_.notify_all();
    for (std::thread& worker : workers_) {
        worker.join();
    }
}

void ThreadPool::run(unsigned pieces, const std::function<void(unsigned)>& job)
{
    {
        const std::lock_guard lock(mutex_);
        job_ = &job;
        active_ = pieces - 1;
        unfinished_ = active_;
        ++generation_;
    }
    // Notifying after unlocking: a woken worker can take the mutex at once
    // instead of waking up only to wait for it.
    wake_workers_.notify_all();

    job(pieces - 1); // the caller's own piece

    std::unique_lock lock(mutex_);
    wake_caller_.wait(lock, [this] { return unfinished_ == 0; });
    job_ = nullptr;
}

void ThreadPool::worker_loop(unsigned index)
{
    std::uint64_t seen = 0; // the last generation this worker has looked at
    std::unique_lock lock(mutex_);
    while (true) {
        // The predicate guards against spurious wake-ups: wait() may return
        // without a notify, and then the worker simply waits again.
        wake_workers_.wait(lock, [&] { return stopping_ || generation_ != seen; });
        if (stopping_) {
            return;
        }
        seen = generation_;
        // A call with fewer pieces than the pool has threads leaves the
        // workers with higher numbers out; they only note the generation.
        if (index >= active_) {
            continue;
        }
        const std::function<void(unsigned)>& job = *job_;
        lock.unlock(); // the work itself runs without the lock
        job(index);
        lock.lock();
        if (--unfinished_ == 0) {
            wake_caller_.notify_one();
        }
    }
}

} // namespace pixelforge
