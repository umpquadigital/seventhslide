// This computer's signing key file (library/computer_key.hpp).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/library/computer_key.hpp>

#include "store_file_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <filesystem>
#include <string>

using Catch::Matchers::ContainsSubstring;
using seventhslide::test::file_bytes;
using seventhslide::test::UnreadableFile;
using seventhslide::test::write_file_bytes;

TEST_CASE("A computer's key is made once and kept for its user alone", "[library][sync]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    const auto data = dir.path / "data";
    const auto file = seventhslide::library::computer_key_file(data);
    CHECK_FALSE(std::filesystem::exists(file));

    const auto key = seventhslide::library::load_computer_key(data);
    REQUIRE(std::filesystem::exists(file));
    CHECK(seventhslide::library::load_computer_key(data) == key);
#ifndef _WIN32
    const auto perms = std::filesystem::status(file).permissions();
    CHECK((perms & std::filesystem::perms::group_all) == std::filesystem::perms::none);
    CHECK((perms & std::filesystem::perms::others_all) == std::filesystem::perms::none);
#endif

    const auto check_refused = [&](const char* why) {
        CHECK_THROWS_WITH(seventhslide::library::load_computer_key(data),
                          ContainsSubstring(why) && ContainsSubstring(file.string()));
    };
    SECTION("a file that is not a key is not replaced")
    {
        for (const std::string bytes : {"not a key", ""}) {
            write_file_bytes(file, bytes);
            check_refused("is damaged: it holds no key");
            CHECK(file_bytes(file) == bytes);
        }
    }
    SECTION("a folder in its place is not replaced")
    {
        std::filesystem::remove(file);
        std::filesystem::create_directories(file);
        check_refused("cannot be read");
        CHECK(std::filesystem::is_directory(file));
    }
    SECTION("a key that cannot be read is not replaced")
    {
        const auto bytes = file_bytes(file);
        UnreadableFile locked(file);
        if (!locked.unreadable()) {
            SKIP("Every file can be read here (Windows, or root)");
        }
        check_refused("cannot be read");
        locked.restore();
        CHECK(file_bytes(file) == bytes);
        CHECK(seventhslide::library::load_computer_key(data) == key);
    }
}
