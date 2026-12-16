#include "seventhslide/util/serial_worker.hpp"

#include <utility>

namespace seventhslide::util {

void SerialWorker::post(std::function<void()> job)
{
    {
        const std::lock_guard lock(mu_);
        jobs_.push_back(std::move(job));
        if (!thread_.joinable()) {
            thread_ = std::thread([this] { run(); });
        }
    }
    wake_.notify_one();
}

bool SerialWorker::finish(std::chrono::milliseconds limit)
{
    std::unique_lock lock(mu_);
    return idle_.wait_for(lock, limit, [this] { return jobs_.empty() && !busy_; });
}

void SerialWorker::run()
{
    std::unique_lock lock(mu_);
    for (;;) {
        wake_.wait(lock, [this] { return !jobs_.empty(); });
        auto job = std::move(jobs_.front());
        jobs_.pop_front();
        busy_ = true;
        lock.unlock();
        job();
        // What it holds goes now, not under the lock.
        job = nullptr;
        lock.lock();
        busy_ = false;
        if (jobs_.empty()) {
            idle_.notify_all();
        }
    }
}

}  // namespace seventhslide::util
