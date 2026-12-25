#include <catch2/catch_test_macros.hpp>

#include "store_file_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/library/store_file.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>

namespace fs = std::filesystem;

using seventhslide::library::JsonStoreFile;
using seventhslide::library::StoreFile;
using State = seventhslide::library::StoreFileRead::State;
using seventhslide::test::file_bytes;
using seventhslide::test::TempDir;
using seventhslide::test::UnreadableFile;
using seventhslide::test::write_file_bytes;

TEST_CASE("A store file not there reads as nothing kept, and its first write makes it",
          "[library][store_file]")
{
    TempDir tmp;
    const JsonStoreFile file(tmp.path / "more" / "store.json");

    const auto got = file.read();
    CHECK(got.state == State::Missing);
    CHECK(got.usable());
    CHECK(got.doc == nlohmann::json::object());
    CHECK_FALSE(file.refusing());
    CHECK_FALSE(file.take_problem_to_tell().has_value());

    // Its folder is made too.
    REQUIRE(file.write({{"version", 1}}));
    const auto again = file.read();
    CHECK(again.state == State::Read);
    CHECK(again.doc == nlohmann::json{{"version", 1}});
#if !defined(_WIN32)
    const auto perms = fs::status(file.path()).permissions();
    CHECK((perms & fs::perms::group_all) == fs::perms::none);
    CHECK((perms & fs::perms::others_all) == fs::perms::none);
#endif
}

TEST_CASE("A store file is written only once it has been read", "[library][store_file]")
{
    TempDir tmp;
    const auto path = tmp.path / "store.json";
    write_file_bytes(path, "{");
    const JsonStoreFile file(path);
    CHECK_FALSE(file.write({{"version", 1}}));
    CHECK(file_bytes(path) == "{");
}

TEST_CASE("A store file found missing is not written over once another program has made it", "[library][store_file]")
{
    TempDir tmp;
    const auto path = tmp.path / "store.json";
    const JsonStoreFile file(path);
    REQUIRE(file.read().state == State::Missing);
    write_file_bytes(path, R"({"version": 7})");
    CHECK_FALSE(file.write({{"version", 1}}));
    CHECK(file_bytes(path) == R"({"version": 7})");
    // Read, it is written again; and so is one this made.
    REQUIRE(file.read().state == State::Read);
    CHECK(file.write({{"version", 2}}));
    const JsonStoreFile made(tmp.path / "made.json");
    REQUIRE(made.read().state == State::Missing);
    CHECK(made.write({{"version", 1}}));
    CHECK(made.write({{"version", 2}}));
    CHECK(made.read().doc.at("version") == 2);
}

TEST_CASE("A damaged store file is never written over, and its bytes are given back",
          "[library][store_file]")
{
    TempDir tmp;
    const auto path = tmp.path / "store.json";
    const JsonStoreFile file(path);

    for (const std::string damaged : {"{", "[1, 2]", "\"text\"", "", "{\"big\": 1e999}"}) {
        CAPTURE(damaged);
        write_file_bytes(path, damaged);
        const auto got = file.read();
        CHECK(got.state == State::Damaged);
        CHECK_FALSE(got.usable());
        CHECK(got.bytes == damaged);
        CHECK(got.doc == nlohmann::json::object());
        CHECK_FALSE(got.error.empty());
        CHECK(file.refusing());
        CHECK_FALSE(file.write({{"version", 1}}));
        CHECK(file_bytes(path) == damaged);
    }

    // Put right, it is read and written again.
    write_file_bytes(path, R"({"version": 1})");
    CHECK(file.read().state == State::Read);
    CHECK_FALSE(file.refusing());
    REQUIRE(file.write({{"version", 2}}));
    CHECK(file.read().doc.at("version") == 2);
}

TEST_CASE("A store file whose own reader finds it damaged is never written over",
          "[library][store_file]")
{
    TempDir tmp;
    const auto path = tmp.path / "computer.key";
    write_file_bytes(path, "not a key");
    const StoreFile file(path);

    const auto got = file.read();
    REQUIRE(got.state == State::Read);
    CHECK(got.bytes == "not a key");
    file.found_damaged("not a key");
    CHECK(file.refusing());
    CHECK_FALSE(file.write("a key"));
    CHECK(file_bytes(path) == "not a key");
    const auto problem = file.take_problem_to_tell();
    REQUIRE(problem.has_value());
    CHECK(problem->state == State::Damaged);
    // Its bytes are given to whoever reads it, and not kept.
    CHECK(problem->bytes.empty());
}

TEST_CASE("A JSON store file whose owner finds it damaged is never written over",
          "[library][store_file]")
{
    TempDir tmp;
    const auto path = tmp.path / "store.json";
    write_file_bytes(path, R"({"version": 9})");
    const JsonStoreFile file(path);

    REQUIRE(file.read().state == State::Read);
    file.found_damaged("version 9");
    CHECK(file.refusing());
    CHECK_FALSE(file.write({{"version", 1}}));
    const auto problem = file.take_problem_to_tell();
    REQUIRE(problem.has_value());
    CHECK(problem->error == "version 9");
    // Read and found damaged again: told already.
    REQUIRE(file.read().state == State::Read);
    file.found_damaged("version 9");
    CHECK_FALSE(file.take_problem_to_tell().has_value());
    CHECK(file_bytes(path) == R"({"version": 9})");
}

TEST_CASE("A store file that cannot be read is never written over", "[library][store_file]")
{
    TempDir tmp;

    SECTION("a folder in its place")
    {
        const auto path = tmp.path / "store.json";
        fs::create_directories(path);
        const JsonStoreFile file(path);
        CHECK(file.read().state == State::Unreadable);
        CHECK_FALSE(file.write({{"version", 1}}));
        CHECK(fs::is_directory(path));
    }
    SECTION("no permission to read it")
    {
        const auto path = tmp.path / "store.json";
        write_file_bytes(path, R"({"version": 1})");
        const JsonStoreFile file(path);
        UnreadableFile locked(path);
        if (!locked.unreadable()) {
            SKIP("Every file can be read here (Windows, or root)");
        }
        const auto got = file.read();
        CHECK(got.state == State::Unreadable);
        CHECK_FALSE(got.error.empty());
        CHECK_FALSE(file.write({{"version", 2}}));
        locked.restore();
        CHECK(file_bytes(path) == R"({"version": 1})");
    }
}

TEST_CASE("A store file's problem is told once, and again only after it was put right",
          "[library][store_file]")
{
    TempDir tmp;
    const auto path = tmp.path / "store.json";
    write_file_bytes(path, "{");
    const JsonStoreFile file(path);

    // Not read yet: it is read to tell.
    const auto first = file.take_problem_to_tell();
    REQUIRE(first.has_value());
    CHECK(first->state == State::Damaged);
    CHECK_FALSE(first->error.empty());
    CHECK_FALSE(file.take_problem_to_tell().has_value());
    // Read again, still damaged: not told again.
    CHECK(file.read().state == State::Damaged);
    CHECK_FALSE(file.take_problem_to_tell().has_value());

    // Put right and read, then damaged again: a new problem.
    write_file_bytes(path, R"({"version": 1})");
    CHECK(file.read().state == State::Read);
    CHECK_FALSE(file.take_problem_to_tell().has_value());
    write_file_bytes(path, "[");
    CHECK(file.read().state == State::Damaged);
    const auto second = file.take_problem_to_tell();
    REQUIRE(second.has_value());
    CHECK(second->state == State::Damaged);
    CHECK_FALSE(second->error.empty());
    CHECK(second->error != first->error);
}
