#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "store_file_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/library/machine_store.hpp>
#include <seventhslide/model/machine_settings.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using seventhslide::library::MachineStore;
using seventhslide::model::MachineSettings;
using seventhslide::test::file_bytes;
using seventhslide::test::UnreadableFile;
using seventhslide::test::write_file_bytes;
using nlohmann::json;

TEST_CASE("MachineStore gives a computer one id and keeps it", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    const auto data_dir = tmp.path / "data";  // made by the first write

    MachineStore first(data_dir);
    first.load();
    const std::string id = first.machine_id();
    REQUIRE(id.size() == 32);
    CHECK(id.find_first_not_of("0123456789abcdef") == std::string::npos);
    // Written at once, before anything else is saved.
    REQUIRE(std::filesystem::exists(first.file()));
    CHECK_FALSE(first.settings().has_value());

    MachineStore again(data_dir);
    again.load();
    CHECK(again.machine_id() == id);

    // Another computer (another data dir) is another id.
    MachineStore other(tmp.path / "other");
    other.load();
    CHECK(other.machine_id() != id);
}

TEST_CASE("MachineStore keeps the settings it is given", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    MachineStore store(tmp.path);
    store.load();
    const std::string id = store.machine_id();

    MachineSettings s;
    s.remote_enabled = true;
    s.remote_pin = "2468";
    s.remote_port = 9000;
    REQUIRE(store.save_settings(s.to_json()));
    REQUIRE(store.settings().has_value());

    MachineStore reread(tmp.path);
    reread.load();
    CHECK(reread.machine_id() == id);
    REQUIRE(reread.settings().has_value());
    CHECK(MachineSettings::from_json(*reread.settings()) == s);
}

TEST_CASE("MachineStore keeps the machine id this computer was given in each library", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    MachineStore store(tmp.path);
    store.load();
    const std::string library(32, 'a');
    CHECK_FALSE(store.machine_id_in(library).has_value());

    const auto given = seventhslide::library::new_machine_id();
    CHECK(given.size() == 32);
    CHECK(given.find_first_not_of("0123456789abcdef") == std::string::npos);
    CHECK(given != store.machine_id());
    REQUIRE(store.set_machine_id_in(library, given));
    CHECK(store.machine_id_in(library) == given);
    CHECK_FALSE(store.machine_id_in(std::string(32, 'b')).has_value());
    REQUIRE(store.save_settings(MachineSettings{}.to_json()));

    // Kept beside the settings; joined again, another.
    MachineStore reread(tmp.path);
    reread.load();
    CHECK(reread.machine_id_in(library) == given);
    CHECK(reread.settings().has_value());
    const auto again = seventhslide::library::new_machine_id();
    REQUIRE(store.set_machine_id_in(library, again));
    reread.load();
    CHECK(reread.machine_id_in(library) == again);
}

TEST_CASE("MachineStore forgets a library's machine id", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    MachineStore store(tmp.path);
    store.load();
    const std::string library(32, 'a');
    const std::string other(32, 'b');
    const auto id = seventhslide::library::new_machine_id();
    REQUIRE(store.set_machine_id_in(library, id));
    REQUIRE(store.set_machine_id_in(other, id));

    REQUIRE(store.forget_machine_id_in(library));
    MachineStore reread(tmp.path);
    reread.load();
    for (const auto* each : {&store, &reread}) {
        CHECK_FALSE(each->machine_id_in(library).has_value());
        CHECK(each->machine_id_in(other) == id);
    }

    // Nothing there to forget: nothing is written.
    std::filesystem::remove(store.file());
    CHECK(store.forget_machine_id_in(library));
    CHECK_FALSE(std::filesystem::exists(store.file()));
}

TEST_CASE("MachineStore remembers each id this computer joined a library under", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    MachineStore store(tmp.path);
    store.load();
    const std::string library(32, 'a');
    const std::string id(32, 'b');
    CHECK_FALSE(store.joined_as(id));
    REQUIRE(store.join_as(library, id));
    CHECK(store.machine_id_in(library) == id);
    CHECK(store.joined_as(id));

    // Whatever becomes of its id there.
    REQUIRE(store.set_machine_id_in(library, std::string(32, 'c')));
    REQUIRE(store.forget_machine_id_in(library));
    REQUIRE(store.save_settings(MachineSettings{}.to_json()));
    MachineStore reread(tmp.path);
    reread.load();
    CHECK(reread.joined_as(id));
    CHECK_FALSE(reread.joined_as(std::string(32, 'c')));

    // Unless the join is taken back, which touches no other.
    const std::string other(32, 'd');
    REQUIRE(reread.join_as(library, other));
    REQUIRE(reread.take_back_join(library));
    REQUIRE(reread.take_back_join(library));
    store.load();
    CHECK_FALSE(store.machine_id_in(library).has_value());
    CHECK_FALSE(store.joined_as(other));
    CHECK(store.joined_as(id));
}

TEST_CASE("MachineStore reads the file of an earlier version that notes a move under way", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    MachineStore store(tmp.path);
    const std::string library(32, 'a');
    const std::string given(32, 'b');
    write_file_bytes(store.file(), json{{"version", 1},
                                        {"machine_id", std::string(32, 'c')},
                                        {"libraries", {{library, given}}},
                                        {"moving", {{library, std::string(32, 'd')}}}}
                                       .dump());
    store.load();
    CHECK(store.load_error().empty());
    CHECK(store.machine_id_in(library) == given);
}

TEST_CASE("MachineStore never takes a damaged file for a new computer", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    const std::string id(32, 'c');
    const std::string library(32, 'a');
    const json settings = MachineSettings{.remote_enabled = true, .remote_pin = "2468"}.to_json();
    struct Case {
        std::string bytes;
        /// What the operator is told of it.
        std::string says;
        /// Its settings are read all the same.
        bool settings = false;
    };
    const auto with = [&](const json& more) {
        json doc{{"version", 1}, {"machine_id", id}, {"settings", settings}};
        doc.update(more);
        return doc.dump();
    };
    const std::vector<Case> cases{
        {"{ not json", "is damaged."},
        {"", "is damaged."},
        {"[]", "is damaged."},
        {json{{"version", 1}}.dump(), "its machine id"},
        {with({{"machine_id", "church-pc"}}), "its machine id", true},
        {with({{"libraries", {{library, std::string(32, 'b')}, {"not a library", std::string(32, 'd')}}}}),
         "\"not a library\" in its libraries", true},
        {with({{"libraries", {{library, 7}}}}), library + "\" in its libraries", true},
        {with({{"libraries", "none"}}), "its libraries", true},
        {with({{"joined", id}}), "are not a list", true},
        {with({{"joined", {id, "church-pc"}}}), "joined libraries under", true},
        {with({{"settings", "off"}}), "its settings"},
        {json{{"machine_id", id}, {"settings", settings}}.dump(), "its version is not one", true},
        {with({{"version", 0}}), "its version is not one", true},
        {with({{"version", 2}}), "newer SeventhSlide", true},
    };
    for (const auto& c : cases) {
        CAPTURE(c.bytes);
        MachineStore store(tmp.path);
        write_file_bytes(store.file(), c.bytes);
        store.load();
        CHECK(store.machine_id().empty());
        CHECK_FALSE(store.machine_id_in(library).has_value());
        CHECK_FALSE(store.joined_as(id));
        CHECK_THAT(store.load_error(), ContainsSubstring(store.file().string()) && ContainsSubstring(c.says));
        CHECK(store.store_file().refusing());
        REQUIRE(store.settings().has_value() == c.settings);
        if (c.settings) {
            CHECK(*store.settings() == settings);
        }
        // Nothing is written over it.
        CHECK_FALSE(store.save_settings(MachineSettings{}.to_json()));
        CHECK_FALSE(store.set_machine_id_in(library, seventhslide::library::new_machine_id()));
        CHECK(file_bytes(store.file()) == c.bytes);
    }

    // Put right, it is read again.
    MachineStore store(tmp.path);
    write_file_bytes(store.file(), with({{"libraries", {{library, std::string(32, 'b')}}}}));
    store.load();
    CHECK(store.load_error().empty());
    CHECK(store.machine_id() == id);
    CHECK(store.machine_id_in(library) == std::string(32, 'b'));
    CHECK(store.save_settings(MachineSettings{}.to_json()));
}

TEST_CASE("MachineStore never takes a file it cannot read for a new computer", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    MachineStore store(tmp.path);
    const auto check_refused = [&] {
        store.load();
        CHECK(store.machine_id().empty());
        CHECK_THAT(store.load_error(), ContainsSubstring("cannot be read") && ContainsSubstring("permission"));
        CHECK_FALSE(store.save_settings(MachineSettings{}.to_json()));
    };

    SECTION("a folder in its place")
    {
        std::filesystem::create_directories(store.file());
        check_refused();
        CHECK(std::filesystem::is_directory(store.file()));
    }
    SECTION("no permission to read it")
    {
        store.load();
        const auto bytes = file_bytes(store.file());
        UnreadableFile locked(store.file());
        if (!locked.unreadable()) {
            SKIP("Every file can be read here (Windows, or root)");
        }
        check_refused();
        locked.restore();
        CHECK(file_bytes(store.file()) == bytes);
    }
}

TEST_CASE("MachineStore leaves its settings alone when it cannot write", "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    // The data dir is a file, so nothing can be written under it.
    const auto blocked = tmp.path / "blocked";
    std::ofstream(blocked) << "x";
    MachineStore store(blocked);
    store.load();
    CHECK(store.machine_id().size() == 32);  // for this run, at least
    CHECK(store.load_error().empty());
    CHECK_FALSE(store.save_settings(MachineSettings{}.to_json()));
    CHECK_FALSE(store.settings().has_value());
    const std::string library(32, 'a');
    CHECK_FALSE(store.set_machine_id_in(library, seventhslide::library::new_machine_id()));
    CHECK_FALSE(store.machine_id_in(library).has_value());
}

TEST_CASE("A machine file held by another running copy gives its settings, no id, and is never written",
          "[library][machine]")
{
    const seventhslide::test::TempDir tmp;
    const std::string library(32, 'a');
    MachineSettings settings;
    settings.remote_pin = "2468";
    {
        MachineStore store(tmp.path);
        store.load();
        REQUIRE(store.save_settings(settings.to_json()));
        REQUIRE(store.set_machine_id_in(library, seventhslide::library::new_machine_id()));
    }
    MachineStore store(tmp.path);
    const auto bytes = file_bytes(store.file());
    store.load();
    store.hold("Another copy is running.");
    CHECK(store.load_error() == "Another copy is running.");
    CHECK(store.machine_id().empty());
    CHECK_FALSE(store.machine_id_in(library).has_value());
    REQUIRE(store.settings().has_value());
    CHECK(MachineSettings::from_json(*store.settings()) == settings);

    CHECK_FALSE(store.save_settings(MachineSettings{}.to_json()));
    CHECK_FALSE(store.set_machine_id_in(library, seventhslide::library::new_machine_id()));
    CHECK(file_bytes(store.file()) == bytes);
}
