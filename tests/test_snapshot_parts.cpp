// A snapshot's parts: where one ends, and in the store, kept by their hash; which
// snapshot is newer, and one removed.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "file_time_string.hpp"
#include "test_temp_dir.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

using seventhslide::crypto::sha256_hex;
using seventhslide::sync::FolderStore;

TEST_CASE("A part is kept by the hash of its bytes, once", "[sync][parts]")
{
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "sync");
    const std::string bytes = R"({"format":4,"records":[],"held":[],"media":[]})";
    const auto name = sha256_hex(bytes);

    CHECK(store.parts().empty());
    CHECK_FALSE(store.keep_part(name));
    CHECK_THROWS_AS(store.read_part(name), std::runtime_error);

    store.write_part(name, bytes);
    CHECK(store.keep_part(name));
    CHECK(store.read_part(name) == bytes);
    CHECK(std::filesystem::exists(dir.path / "sync" / "snapshot_parts" / (name + ".json")));
    const auto parts = store.parts();
    REQUIRE(parts.size() == 1);
    CHECK(parts[0].sha256 == name);
    CHECK(parts[0].size == static_cast<std::int64_t>(bytes.size()));

    SECTION("bytes that are not what the name says are refused")
    {
        const std::string other = bytes + " ";
        CHECK_THROWS_AS(store.write_part(sha256_hex(other), bytes), std::invalid_argument);
        CHECK_THROWS_AS(store.write_part(name, other), std::invalid_argument);
        CHECK(store.parts().size() == 1);
        CHECK(store.read_part(name) == bytes);
    }
    SECTION("a name that is not a hash is refused")
    {
        for (const auto& bad : {std::string("../changes"), std::string(64, 'A'), std::string(63, 'a'),
                                      std::string(65, 'a'), std::string(62, 'a') + "/x"}) {
            CHECK_THROWS_AS(store.write_part(bad, bytes), std::invalid_argument);
            CHECK_THROWS_AS(store.read_part(bad), std::invalid_argument);
            CHECK_THROWS_AS(store.keep_part(bad), std::invalid_argument);
            CHECK_THROWS_AS(store.remove_part(bad, {}), std::invalid_argument);
            CHECK_THROWS_AS(store.set_aside_part(bad), std::invalid_argument);
        }
        // Nor is a file in the folder that is not a part listed.
        std::filesystem::copy_file(dir.path / "sync" / "snapshot_parts" / (name + ".json"),
                                   dir.path / "sync" / "snapshot_parts" / "notes.json");
        CHECK(store.parts().size() == 1);
    }
    SECTION("one written again is only touched, and a part kept likewise")
    {
        const auto file = dir.path / "sync" / "snapshot_parts" / (name + ".json");
        const auto long_ago = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 30);
        std::filesystem::last_write_time(file, long_ago);
        CHECK(store.parts().at(0).touched < long_ago + std::chrono::hours(1));

        store.write_part(name, bytes);
        CHECK(store.read_part(name) == bytes);
        CHECK(store.parts().at(0).touched > long_ago + std::chrono::hours(24));

        std::filesystem::last_write_time(file, long_ago);
        CHECK(store.keep_part(name));
        CHECK(store.parts().at(0).touched > long_ago + std::chrono::hours(24));
    }
    SECTION("one set aside is gone, and kept among the damaged")
    {
        store.set_aside_part(name);
        CHECK(store.parts().empty());
        CHECK_FALSE(store.keep_part(name));
        CHECK(std::filesystem::exists(dir.path / "sync" / "damaged" / ("part-" + name)));
        // And fetched again.
        store.write_part(name, bytes);
        CHECK(store.read_part(name) == bytes);
    }
    SECTION("one removed is gone")
    {
        const auto file = dir.path / "sync" / "snapshot_parts" / (name + ".json");
        const auto now = std::filesystem::file_time_type::clock::now();
        std::filesystem::last_write_time(file, now - std::chrono::hours(24 * 30));
        CHECK(store.remove_part(name, now - std::chrono::hours(24 * 7)));
        CHECK(store.parts().empty());
        CHECK_FALSE(store.keep_part(name));
        CHECK(store.remove_part(name, now));
    }
    SECTION("one touched since it was found old stays")
    {
        // Found untouched for a month; then a snapshot arriving wanted it,
        // before it was let go of.
        const auto file = dir.path / "sync" / "snapshot_parts" / (name + ".json");
        const auto now = std::filesystem::file_time_type::clock::now();
        std::filesystem::last_write_time(file, now - std::chrono::hours(24 * 30));
        const auto week_ago = now - std::chrono::hours(24 * 7);
        REQUIRE(store.parts().at(0).touched < week_ago);
        REQUIRE(store.keep_part(name));
        CHECK_FALSE(store.remove_part(name, week_ago));
        CHECK(store.read_part(name) == bytes);
        CHECK(store.parts().size() == 1);
        // Nothing left beside it.
        CHECK(std::distance(std::filesystem::directory_iterator(file.parent_path()),
                            std::filesystem::directory_iterator())
              == 1);
    }
    SECTION("one a crash stopped going is put back")
    {
        const auto file = dir.path / "sync" / "snapshot_parts" / (name + ".json");
        auto away = file;
        away += ".going";
        std::filesystem::rename(file, away);
        CHECK(store.parts().empty());
        store.remove_old_temps();
        CHECK(store.read_part(name) == bytes);
        CHECK_FALSE(std::filesystem::exists(away));
    }
    SECTION("one damaged here is set aside and written again")
    {
        const auto file = dir.path / "sync" / "snapshot_parts" / (name + ".json");
        SECTION("cut short") { std::ofstream(file, std::ios::binary | std::ios::trunc) << bytes.substr(0, 10); }
        SECTION("of its size")
        {
            auto other = bytes;
            other[3] = 'x';
            std::ofstream(file, std::ios::binary | std::ios::trunc) << other;
        }
        REQUIRE(store.read_part(name) != bytes);
        store.write_part(name, bytes);
        CHECK(store.read_part(name) == bytes);
        CHECK(std::filesystem::exists(dir.path / "sync" / "damaged" / ("part-" + name)));
    }
}

TEST_CASE("An entry just under the target ends its part nearly always, whatever the target", "[sync][parts]")
{
    // A target of 2^12 + 1 and an entry of 2^12 bytes once took that share as
    // 2^64, which is 0.
    for (int n = 0; n < 40; ++n) {
        CHECK(seventhslide::sync::part_ends_after("entry " + std::to_string(n), 4096, 4097));
    }
}

TEST_CASE("A snapshot is newer by the change files it holds, then by the machine id that wrote it", "[sync][parts]")
{
    using seventhslide::sync::older;
    CHECK(older({"zz", 3}, {"aa", 4}));
    CHECK_FALSE(older({"aa", 4}, {"zz", 3}));
    CHECK(older({"aa", 4}, {"zz", 4}));
    CHECK_FALSE(older({"zz", 4}, {"aa", 4}));
    CHECK_FALSE(older({"zz", 4}, {"zz", 4}));
}

TEST_CASE("A snapshot removed says whether it went", "[sync][parts]")
{
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "sync");
    const seventhslide::sync::SnapshotName name{"church", 3};
    store.write_snapshot(name, "{}");
    CHECK(store.remove_snapshot(name));
    CHECK(store.snapshots().empty());
    CHECK(store.remove_snapshot(name));  // gone either way
    // One that will not go says so: a folder in its place.
    const auto in_place = dir.path / "sync" / "snapshot_index" / "church" / "0000000004.json";
    std::filesystem::create_directories(in_place / "inside");
    CHECK_FALSE(store.remove_snapshot({"church", 4}));
}
