// Work done off the window's thread (off_gui.hpp): its result told back on
// the window's thread, its exception too, nothing once the one it was for is
// gone or a later request has passed it; and the mark that work never runs
// on the window's thread.

#include <catch2/catch_test_macros.hpp>

#include "off_gui.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <QObject>
#include <QSemaphore>
#include <QThread>
#include <QThreadPool>

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using seventhslide::app::OffGui;
using seventhslide::app::OffGuiLatest;
using seventhslide::app::run_off_gui;

TEST_CASE("Work off the window's thread tells its result back on it", "[app][threads]")
{
    seventhslide::test::ensure_qt_application();
    QObject context;
    QThreadPool pool;
    const QThread* gui = QThread::currentThread();
    const QThread* worked_on = nullptr;
    const QThread* told_on = nullptr;
    std::optional<int> value;
    run_off_gui(
        &context, pool,
        [&worked_on] {
            worked_on = QThread::currentThread();
            return 42;
        },
        [&](OffGui<int> told) {
            told_on = QThread::currentThread();
            value = told.value;
            CHECK_FALSE(told.error);
        });
    REQUIRE(seventhslide::test::wait_until([&] { return value.has_value(); }, 5000));
    CHECK(*value == 42);
    CHECK(worked_on != gui);
    CHECK(told_on == gui);
}

TEST_CASE("Work off the window's thread that throws tells what it threw", "[app][threads]")
{
    seventhslide::test::ensure_qt_application();
    QObject context;
    QThreadPool pool;
    bool told = false;
    QString text;
    run_off_gui(
        &context, pool, []() -> int { throw std::runtime_error("no such file"); },
        [&](OffGui<int> result) {
            told = true;
            CHECK_FALSE(result.value);
            REQUIRE(result.error);
            text = result.error_text("test");
        });
    REQUIRE(seventhslide::test::wait_until([&] { return told; }, 5000));
    CHECK_FALSE(text.isEmpty());
}

TEST_CASE("Work off the window's thread is not told back once its context is gone",
          "[app][threads]")
{
    seventhslide::test::ensure_qt_application();
    QThreadPool pool;
    QSemaphore go;
    auto told = std::make_shared<bool>(false);
    {
        QObject context;
        run_off_gui(
            &context, pool,
            [&go] {
                go.acquire();
                return 1;
            },
            [told](OffGui<int>) { *told = true; });
    }
    go.release();
    pool.waitForDone();
    QTest::qWait(50);
    CHECK_FALSE(*told);
}

TEST_CASE("Only the latest request of a kind is told what it came to", "[app][threads]")
{
    seventhslide::test::ensure_qt_application();
    QObject context;
    QThreadPool pool;
    pool.setMaxThreadCount(1);
    OffGuiLatest latest;
    std::vector<int> told;
    for (int i = 1; i <= 3; ++i) {
        run_off_gui(&context, pool, latest, [i] { return i; },
                    [&told](OffGui<int> result) { told.push_back(*result.value); });
    }
    pool.waitForDone();
    REQUIRE(seventhslide::test::wait_until([&] { return !told.empty(); }, 5000));
    QTest::qWait(50);
    CHECK(told == std::vector<int>{3});

    // Dropped: the one in flight is not told either.
    told.clear();
    run_off_gui(&context, pool, latest, [] { return 4; },
                [&told](OffGui<int> result) { told.push_back(*result.value); });
    latest.drop();
    pool.waitForDone();
    QTest::qWait(50);
    CHECK(told.empty());
}

namespace {
std::vector<std::string> g_ran_on_window;
}  // namespace

TEST_CASE("Work marked never to run on the window's thread is caught there, and only there",
          "[app][threads]")
{
    seventhslide::test::ensure_qt_application();
    g_ran_on_window.clear();
    seventhslide::app::set_off_gui_violation_handler(
        [](const char* what) { g_ran_on_window.emplace_back(what); });
    const auto marked = [] { SEVENTHSLIDE_EXPECT_OFF_GUI("marked work"); };
    std::thread worker(marked);
    worker.join();
    CHECK(g_ran_on_window.empty());
    marked();
    CHECK(g_ran_on_window == std::vector<std::string>{"marked work"});
    // As the tests have it: a fail.
    seventhslide::test::fail_work_marked_off_gui();
}
