#pragma once

// A thread of the code under test kept busy, so what waits for it waits.

#include <QThreadPool>

#include <future>

namespace seventhslide::test {

/// The one thread of ``pool`` kept busy until ``release`` (or the end of the
/// test): what the pool is given meanwhile waits. Declared after whatever
/// waits for the pool as it goes, so that the thread is let go first.
class HeldThread {
public:
    explicit HeldThread(QThreadPool& pool)
    {
        pool.start([go = go_.get_future().share()] { go.wait(); });
    }
    HeldThread(const HeldThread&) = delete;
    HeldThread& operator=(const HeldThread&) = delete;
    ~HeldThread() { release(); }
    void release()
    {
        if (!released_) {
            released_ = true;
            go_.set_value();
        }
    }

private:
    std::promise<void> go_;
    bool released_ = false;
};

}  // namespace seventhslide::test
