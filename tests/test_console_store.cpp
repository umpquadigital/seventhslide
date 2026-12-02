#include "file_time_string.hpp"
#include "store_file_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/library/console_store.hpp>

#include <nlohmann/json.hpp>

#include <QTemporaryDir>

#include <chrono>
#include <filesystem>
#include <fstream>

using seventhslide::library::ConsoleStore;
using seventhslide::library::StackIds;
using seventhslide::test::file_bytes;
using seventhslide::test::UnreadableFile;
using seventhslide::test::write_file_bytes;

TEST_CASE("ConsoleStore keeps each library's Preview stacks apart", "[library][console]")
{
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const ConsoleStore store(tmp.path().toStdString());
    REQUIRE(store.preview_stacks("default").empty());  // no file yet
    REQUIRE_FALSE(std::filesystem::exists(store.file()));

    REQUIRE(store.set_stack_preview("default", "main", true));
    REQUIRE(store.set_stack_preview("default", "lower", true));
    REQUIRE(store.set_stack_preview("kids", "main", true));
    CHECK(store.preview_stacks("default") == StackIds{"lower", "main"});
    CHECK(store.preview_stacks("kids") == StackIds{"main"});

    // Off again; set twice is the same as once.
    REQUIRE(store.set_stack_preview("default", "lower", false));
    REQUIRE(store.set_stack_preview("default", "main", true));
    CHECK(store.preview_stacks("default") == StackIds{"main"});

    REQUIRE(store.remove_library("kids"));
    CHECK(store.preview_stacks("kids").empty());
    CHECK(store.preview_stacks("default") == StackIds{"main"});
    REQUIRE(store.remove_library("never-existed"));
}

TEST_CASE("ConsoleStore forgets the stacks a library no longer has", "[library][console]")
{
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const ConsoleStore store(tmp.path().toStdString());
    REQUIRE(store.set_stack_preview("default", "main", true));
    REQUIRE(store.set_stack_preview("default", "gone", true));
    REQUIRE(store.set_stack_preview("kids", "gone", true));

    REQUIRE(store.keep_only_stacks("default", {"main", "lower"}));
    CHECK(store.preview_stacks("default") == StackIds{"main"});
    // Another library's stack of the same id is its own.
    CHECK(store.preview_stacks("kids") == StackIds{"gone"});

    // Nothing to forget writes nothing.
    const auto written = std::filesystem::last_write_time(store.file());
    std::filesystem::last_write_time(store.file(), written - std::chrono::hours(1));
    REQUIRE(store.keep_only_stacks("default", {"main"}));
    CHECK(std::filesystem::last_write_time(store.file()) == written - std::chrono::hours(1));

    // The last one gone, the library leaves the file.
    REQUIRE(store.keep_only_stacks("default", {}));
    std::ifstream in(store.file());
    const auto doc = nlohmann::json::parse(in);
    CHECK(doc.at("libraries").size() == 1);
    CHECK(doc.at("libraries").contains("kids"));
}

TEST_CASE("ConsoleStore reads only what is a stack id", "[library][console]")
{
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const ConsoleStore store(tmp.path().toStdString());
    {
        std::ofstream out(store.file());
        out << R"({"version": 1, "libraries": {"default": {"preview_stacks": ["main", 7, ""]},)"
            << R"( "kids": {"preview_stacks": "main"}, "odd": 3}})";
    }
    CHECK(store.preview_stacks("default") == StackIds{"main"});
    CHECK(store.preview_stacks("kids").empty());
    CHECK(store.preview_stacks("odd").empty());
}

TEST_CASE("A damaged console file is never written over", "[library][console]")
{
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const ConsoleStore store(tmp.path().toStdString());
    const std::string damaged = R"({"version": 1, "libraries": {"default": {"preview_stacks": ["ma)";
    write_file_bytes(store.file(), damaged);

    // Read, it is none; every change is refused, nothing written.
    CHECK(store.preview_stacks("default").empty());
    CHECK_FALSE(store.set_stack_preview("default", "main", true));
    // Nothing to do, as it reads; but what it holds is not known.
    CHECK_FALSE(store.set_stack_preview("default", "main", false));
    CHECK_FALSE(store.keep_only_stacks("default", {}));
    CHECK_FALSE(store.remove_library("default"));
    CHECK(file_bytes(store.file()) == damaged);

    // Put right, it is written again.
    write_file_bytes(store.file(), R"({"version": 1})");
    REQUIRE(store.set_stack_preview("default", "main", true));
    CHECK(store.preview_stacks("default") == StackIds{"main"});
}

TEST_CASE("A console file that cannot be read is never written over", "[library][console]")
{
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const ConsoleStore store(tmp.path().toStdString());
    REQUIRE(store.set_stack_preview("default", "main", true));
    const auto kept = file_bytes(store.file());

    UnreadableFile locked(store.file());
    if (!locked.unreadable()) {
        SKIP("Every file can be read here (Windows, or root)");
    }
    CHECK(store.preview_stacks("default").empty());
    CHECK_FALSE(store.set_stack_preview("kids", "main", true));
    CHECK_FALSE(store.remove_library("default"));
    locked.restore();
    CHECK(file_bytes(store.file()) == kept);
    CHECK(store.preview_stacks("default") == StackIds{"main"});
}
