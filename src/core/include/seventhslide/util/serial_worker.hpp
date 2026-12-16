#pragma once

// A thread of its own that runs jobs one at a time, in the order they are
// posted: work that cannot be cut short, and that its callers must not wait
// for. It is never destroyed, and its thread, started by the first job, never
// ends: nothing joins it as the program's static objects go (a wait there,
// inside a library, can hang a Windows program). ``finish`` waits for its
// jobs instead, at most a given time; the application's end calls it
// (render::wait_at_application_end).
// Seam: plain C++20. Any thread.

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace seventhslide::util {

class SerialWorker {
public:
    /// Made with ``new``, and never destroyed.
    SerialWorker() = default;
    ~SerialWorker() = delete;
    SerialWorker(const SerialWorker&) = delete;
    SerialWorker& operator=(const SerialWorker&) = delete;

    /// Run ``job`` once those posted before it are done. What it holds goes
    /// on the worker's thread, once it has run.
    void post(std::function<void()> job);

    /// Wait until no job is queued or running, at most ``limit``. True once
    /// none is.
    [[nodiscard]] bool finish(std::chrono::milliseconds limit);

private:
    [[noreturn]] void run();

    std::mutex mu_;
    std::condition_variable wake_;
    /// Notified when the last job queued is done.
    std::condition_variable idle_;
    std::deque<std::function<void()>> jobs_;
    /// A job is running (``finish`` waits for it).
    bool busy_ = false;
    std::thread thread_;
};

}  // namespace seventhslide::util
