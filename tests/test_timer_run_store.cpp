// How the timers run, kept on this computer (timer_run_store.hpp).
#include "store_file_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/library/timer_run_store.hpp>

#include <QTemporaryDir>

#include <filesystem>
#include <string>

using seventhslide::library::TimerRun;
using seventhslide::library::TimerRuns;
using seventhslide::library::TimerRunStore;
using seventhslide::test::file_bytes;
using seventhslide::test::write_file_bytes;

namespace {

const TimerRuns k_runs{
    {"sermon", {.running = true, .at_ms = 1'766'224'800'000, .elapsed_ms = 90'000}},
    {"welcome", {.running = false, .counts_up = true, .at_ms = 1'766'224'800'000, .elapsed_ms = 5'000}}};

} // namespace

TEST_CASE("TimerRunStore keeps each library's runs apart", "[library][timers]")
{
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const TimerRunStore store(tmp.path().toStdString());
    CHECK(store.load("default").empty());
    // Nothing to keep makes no file.
    REQUIRE(store.save("default", {}));
    CHECK_FALSE(std::filesystem::exists(store.file()));

    REQUIRE(store.save("default", k_runs));
    REQUIRE(store.save("kids", {{"game", {.running = true, .at_ms = 5}}}));
    CHECK(store.load("default") == k_runs);
    CHECK(TimerRunStore(tmp.path().toStdString()).load("default") == k_runs);

    REQUIRE(store.remove_library("default"));
    CHECK(store.load("default").empty());
    CHECK(store.load("kids").size() == 1);
}

TEST_CASE("TimerRunStore leaves out a run that makes no sense", "[library][timers]")
{
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const TimerRunStore store(tmp.path().toStdString());
    write_file_bytes(store.file(), R"({"version": 1, "libraries": {"default": {
        "good": {"running": true, "at_ms": 5, "elapsed_ms": 6},
        "counts up": {"counts_up": true, "at_ms": 5, "elapsed_ms": 6},
        "text": "running",
        "missing": {"running": true, "at_ms": 5},
        "before time": {"running": true, "at_ms": -5, "elapsed_ms": 6},
        "huge": {"running": true, "at_ms": 9223372036854775807, "elapsed_ms": 6},
        "past int64": {"running": true, "at_ms": 18446744073709551615, "elapsed_ms": 6},
        "fraction": {"running": true, "at_ms": 5.5, "elapsed_ms": 6}}}})");
    CHECK(store.load("default")
          == TimerRuns{{"counts up", {.counts_up = true, .at_ms = 5, .elapsed_ms = 6}},
                       {"good", {.running = true, .at_ms = 5, .elapsed_ms = 6}}});
}

TEST_CASE("TimerRunStore never writes over a damaged file", "[library][timers]")
{
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const TimerRunStore store(tmp.path().toStdString());
    write_file_bytes(store.file(), "{ not json");
    CHECK(store.load("default").empty());
    CHECK_FALSE(store.save("default", k_runs));
    CHECK(file_bytes(store.file()) == "{ not json");
}
