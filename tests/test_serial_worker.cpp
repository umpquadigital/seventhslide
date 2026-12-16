// util::SerialWorker: jobs run one at a time, in the order posted, on its
// thread, and ``finish`` waits for those queued and the one running.

#include <catch2/catch_test_macros.hpp>

#include "test_wait.hpp"

#include <seventhslide/util/serial_worker.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

using seventhslide::util::SerialWorker;
using namespace std::chrono_literals;

TEST_CASE("A serial worker runs its jobs in order off the caller's thread, and can be waited for",
          "[util]")
{
    // Never destroyed, as the program's are.
    static auto* const worker = new SerialWorker;
    const std::chrono::milliseconds limit(seventhslide::test::scaled(10000));
    CHECK(worker->finish(0ms));

    std::mutex mu;
    std::condition_variable let_go;
    bool released = false;
    std::vector<int> order;
    std::atomic<bool> on_caller{false};
    const auto caller = std::this_thread::get_id();
    // The first job is held until let go, or for 10 s at most.
    worker->post([&] {
        std::unique_lock lock(mu);
        let_go.wait_for(lock, 10s, [&] { return released; });
        order.push_back(1);
    });
    for (int i = 2; i <= 4; ++i) {
        worker->post([&, i] {
            if (std::this_thread::get_id() == caller) {
                on_caller = true;
            }
            const std::lock_guard lock(mu);
            order.push_back(i);
        });
    }
    CHECK_FALSE(worker->finish(0ms));
    {
        const std::lock_guard lock(mu);
        released = true;
    }
    let_go.notify_all();
    REQUIRE(worker->finish(limit));
    CHECK(order == std::vector<int>{1, 2, 3, 4});
    CHECK_FALSE(on_caller);
}
