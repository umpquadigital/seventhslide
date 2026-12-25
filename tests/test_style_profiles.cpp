#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/style_profile_repository.hpp>
#include <seventhslide/db/style_profiles.hpp>
#include <seventhslide/model/app_settings.hpp>

#include "db_test_helpers.hpp"
#include "fixture_files.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using seventhslide::db::ConfigRepository;
using seventhslide::db::Database;
using seventhslide::db::SongRepository;
using seventhslide::db::StyleProfileRepository;
using seventhslide::model::OutputConfig;
using seventhslide::model::Song;
using seventhslide::db::StyleProfileService;
using seventhslide::db::apply_output_defaults;
using seventhslide::db::blank_profile_data;
using seventhslide::db::k_active_profile_setting;
using seventhslide::db::normalize_profile_data;
using seventhslide::db::snapshot_live;
using seventhslide::db::theme_map_deltas;
using seventhslide::db::verse_order_deltas;
using seventhslide::test::fixtures_dir;
using seventhslide::test::load_json;
using seventhslide::test::memory_library;

namespace {

OutputConfig make_oc(std::string id, std::string name, nlohmann::json defaults)
{
    return {.id = std::move(id), .name = std::move(name), .category_defaults = std::move(defaults)};
}

/// Blob minus the keys added after the Python oracle, for golden comparison.
nlohmann::json oracle_subset(nlohmann::json blob)
{
    blob.erase(std::string{seventhslide::db::k_profile_key_song_verse_orders});
    blob.erase(std::string{seventhslide::db::k_profile_key_theme_priority});
    return blob;
}

} // namespace

TEST_CASE("Style profile pure blob helpers match the golden fixture", "[theme]")
{
    const auto doc = load_json(fixtures_dir("theme") / "style_profiles.expected.json");
    REQUIRE(doc.at("schema") == "seventhslide.style_profiles.v1");

    const auto& before = doc.at("apply").at("before");
    std::vector<OutputConfig> outputs;
    for (auto it = before.at("outputs").begin(); it != before.at("outputs").end(); ++it) {
        outputs.push_back(make_oc(it.key(), it.key(), *it));
    }

    std::vector<Song> songs;
    for (auto it = before.at("songs").begin(); it != before.at("songs").end(); ++it) {
        songs.push_back({.id = std::stoll(it.key()), .theme_map = *it});
    }
    const auto live = snapshot_live(outputs, songs, {});
    // Oracle goldens predate the verse-order / theme-priority keys; compare the
    // parity subset, then assert the post-oracle keys separately.
    REQUIRE(oracle_subset(live) == doc.at("snapshot_live"));
    REQUIRE(oracle_subset(blank_profile_data(live))
            == doc.at("blank_from_live"));

    const auto& profile = doc.at("apply").at("profile");
    apply_output_defaults(outputs, profile.at("outputs"));

    nlohmann::json after_outputs = nlohmann::json::object();
    for (const auto& oc : outputs) {
        after_outputs[oc.name] = oc.category_defaults;
    }
    REQUIRE(after_outputs == doc.at("apply").at("after").at("outputs"));

    const auto song_deltas = theme_map_deltas(songs, profile.at("songs"));

    nlohmann::json song_delta_json = nlohmann::json::array();
    for (const auto& [id, tm] : song_deltas) {
        song_delta_json.push_back({{"id", id}, {"theme_map", tm}});
    }
    REQUIRE(song_delta_json == doc.at("apply").at("song_deltas"));

    // Second apply on already-matching state -> no deltas.
    std::vector<Song> songs_after;
    for (auto it = doc.at("apply").at("after").at("songs").begin();
         it != doc.at("apply").at("after").at("songs").end();
         ++it) {
        songs_after.push_back({.id = std::stoll(it.key()), .theme_map = *it});
    }
    REQUIRE(theme_map_deltas(songs_after, profile.at("songs")).empty());
}

TEST_CASE("StyleProfileService seed activate switch capture", "[theme][db]")
{
    Database db = memory_library();
    StyleProfileRepository profiles(db);
    SongRepository songs(db);
    ConfigRepository config(db);

    std::vector<OutputConfig> outputs = {
        make_oc("out-main", "Main", {{"song", {{"theme", "t_live"}, {"bg", "b_live"}}}}),
    };

    Song s1{.title = "One", .lyrics = "v1\nHi",
            .theme_map = {{"out-main", {{"song", {{"theme", "song_live"}}}}}}};
    const auto sid = songs.insert(s1);

    StyleProfileService svc(profiles, songs, config, outputs);
    REQUIRE_FALSE(svc.active_profile_id().has_value());

    svc.ensure_seeded();
    CHECK(config.load_outputs().empty());
    const auto default_id = svc.active_profile_id();
    REQUIRE(default_id);
    auto def = profiles.get(*default_id);
    REQUIRE(def);
    REQUIRE(def->name == "Default");
    REQUIRE(def->data["songs"][std::to_string(sid)]["out-main"]["song"]["theme"] == "song_live");
    REQUIRE_FALSE(def->data.contains("ann_items"));

    // Blank profile: same output defaults, no library overrides.
    const auto blank_id = svc.create_blank("Clean");
    REQUIRE(svc.activate(blank_id));
    REQUIRE(svc.active_profile_id() == blank_id);
    REQUIRE(outputs[0].category_defaults["song"]["theme"] == "t_live");
    REQUIRE(songs.get(sid)->theme_map.empty());

    // Edit live while Clean is active, then switch back to Default -> captures Clean.
    outputs[0].category_defaults = {{"song", {{"theme", "t_clean_edit"}, {"bg", "b_x"}}}};
    songs.set_theme_maps({{sid, {{"out-main", {{"song", {{"theme", "during_clean"}}}}}}}});

    REQUIRE(svc.activate(*default_id));
    REQUIRE(outputs[0].category_defaults["song"]["theme"] == "t_live");
    REQUIRE(songs.get(sid)->theme_map["out-main"]["song"]["theme"] == "song_live");

    auto clean = profiles.get(blank_id);
    REQUIRE(clean);
    REQUIRE(clean->data["outputs"]["out-main"]["song"]["theme"] == "t_clean_edit");
    REQUIRE(clean->data["songs"][std::to_string(sid)]["out-main"]["song"]["theme"] == "during_clean");

    // Duplicate captures active first.
    outputs[0].category_defaults = {{"song", {{"theme", "t_dup_src"}}}};
    const auto dup_id = svc.duplicate(*default_id, "Copy");
    REQUIRE(dup_id);
    auto dup = profiles.get(*dup_id);
    REQUIRE(dup);
    REQUIRE(dup->data["outputs"]["out-main"]["song"]["theme"] == "t_dup_src");

    // Cannot delete last remaining after removing others carefully.
    REQUIRE(svc.remove(blank_id));
    REQUIRE(svc.remove(*dup_id));
    REQUIRE_FALSE(svc.remove(*default_id));  // last profile
    REQUIRE(profiles.list_summaries().size() == 1);
    // The list names the profiles; what each holds is read by itself.
    CHECK(profiles.list_summaries().front().data == nlohmann::json::object());
}

TEST_CASE("A profile switch that fails leaves the live outputs as they were", "[theme][db]")
{
    Database db = memory_library();
    StyleProfileRepository profiles(db);
    SongRepository songs(db);
    ConfigRepository config(db);
    std::vector<OutputConfig> outputs = {
        make_oc("out-main", "Main", {{"song", {{"theme", "t_live"}, {"bg", "b_live"}}}}),
    };
    StyleProfileService svc(profiles, songs, config, outputs);
    svc.ensure_seeded();
    const auto default_id = svc.active_profile_id();
    REQUIRE(default_id);
    const auto other = svc.create_blank("Other");
    auto data = profiles.get(other)->data;
    data["outputs"]["out-main"]["song"]["theme"] = "t_other";
    profiles.save_data(other, data);

    // Saving the outputs, the last step of the switch, fails.
    db.exec("CREATE TRIGGER no_outputs BEFORE INSERT ON outputs "
            "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    REQUIRE_THROWS(svc.activate(other));
    CHECK(outputs[0].category_defaults["song"]["theme"] == "t_live");
    CHECK(svc.active_profile_id() == default_id);

    db.exec("DROP TRIGGER no_outputs");
    REQUIRE(svc.activate(other));
    CHECK(outputs[0].category_defaults["song"]["theme"] == "t_other");
}

TEST_CASE("StyleProfileService ensure_seeded repairs stale id without apply", "[theme][db]")
{
    Database db = memory_library();
    StyleProfileRepository profiles(db);
    SongRepository songs(db);
    ConfigRepository config(db);

    std::vector<OutputConfig> outputs = {
        make_oc("out-main", "Main", {{"song", {{"theme", "keep_me"}}}}),
    };

    const auto pid = profiles.create(
        "Existing",
        nlohmann::json{
            {"outputs", {{"out-main", {{"song", {{"theme", "from_profile"}}}}}}},
            {"songs", nlohmann::json::object()},
            {"ann_items", nlohmann::json::object()},
        });

    config.set_setting(k_active_profile_setting, 99999);  // stale
    StyleProfileService svc(profiles, songs, config, outputs);
    svc.ensure_seeded();

    REQUIRE(svc.active_profile_id() == pid);
    // Repair must NOT apply the profile blob onto live outputs.
    REQUIRE(outputs[0].category_defaults["song"]["theme"] == "keep_me");
    CHECK(config.load_outputs().empty());
}

TEST_CASE("Style profiles with the same number list in the order every computer has alike",
          "[theme][db]")
{
    // Two computers that each added a profile apart give both the same
    // number, and each has its own first by local id. The uid settles it.
    Database db = memory_library();
    StyleProfileRepository profiles(db);
    SongRepository songs(db);
    ConfigRepository config(db);
    const auto first = profiles.create("Here first", nlohmann::json::object());
    const auto second = profiles.create("Arrived later", nlohmann::json::object());
    db.exec("UPDATE style_profiles SET sort_order = 0");
    db.exec("UPDATE style_profiles SET uid = 'ffff' WHERE id = " + std::to_string(first));
    db.exec("UPDATE style_profiles SET uid = '0000' WHERE id = " + std::to_string(second));

    const auto listed = profiles.list_summaries();
    REQUIRE(listed.size() == 2);
    CHECK(listed[0].id == second);
    CHECK(listed[1].id == first);

    // A stale active profile is repaired to the same one everywhere.
    std::vector<OutputConfig> outputs;
    config.set_setting(k_active_profile_setting, 99999);
    StyleProfileService svc(profiles, songs, config, outputs);
    svc.ensure_seeded();
    CHECK(svc.active_profile_id() == second);
}

TEST_CASE("normalize_profile_data fills missing keys", "[theme]")
{
    const auto n = normalize_profile_data(nlohmann::json::object());
    REQUIRE(n.contains("outputs"));
    REQUIRE(n.contains("songs"));
    REQUIRE_FALSE(n.contains("ann_items"));
    REQUIRE(n.at("song_verse_orders").is_object());
    REQUIRE(n.at("theme_priority").is_array());
    REQUIRE(normalize_profile_data(nullptr)["songs"].is_object());
}

TEST_CASE("Profiles carry song verse order and theme priority", "[theme][db]")
{
    using seventhslide::model::k_setting_theme_priority;

    Database db = memory_library();
    StyleProfileRepository profiles(db);
    SongRepository songs(db);
    ConfigRepository config(db);

    std::vector<OutputConfig> outputs = {make_oc("out-main", "Main", nlohmann::json::object())};

    Song song{.title = "Amazing Grace", .lyrics = "v1\nline", .verse_order = "V1 C1 V2"};
    const auto sid = songs.insert(song);
    config.set_setting(k_setting_theme_priority,
                       nlohmann::json::array({"global", "service", "content"}));

    StyleProfileService svc(profiles, songs, config, outputs);
    svc.ensure_seeded();
    const auto sunday = svc.active_profile_id();
    REQUIRE(sunday);

    // A blank profile owns both keys from birth: no verse overrides, live
    // priority. A song it has no order for keeps its own.
    const auto spanish = svc.create_blank("Spanish");
    CHECK(profiles.get(spanish)->data["song_verse_orders"].empty());
    REQUIRE(svc.activate(spanish));
    REQUIRE(songs.get(sid)->verse_order == "V1 C1 V2");
    REQUIRE(config.get_setting(k_setting_theme_priority)->at(0) == "global");

    // Edit live under Spanish, then switch back - each profile keeps its own.
    songs.set_verse_orders({{sid, "V1 V1 C1"}});
    config.set_setting(k_setting_theme_priority,
                       nlohmann::json::array({"content", "service", "global"}));

    REQUIRE(svc.activate(*sunday));
    REQUIRE(songs.get(sid)->verse_order == "V1 C1 V2");
    REQUIRE(config.get_setting(k_setting_theme_priority)->at(0) == "global");

    REQUIRE(svc.activate(spanish));
    REQUIRE(songs.get(sid)->verse_order == "V1 V1 C1");
    REQUIRE(config.get_setting(k_setting_theme_priority)->at(0) == "content");
}

TEST_CASE("A profile's verse order is used only while it fits the song", "[theme][db]")
{
    Database db = memory_library();
    StyleProfileRepository profiles(db);
    SongRepository songs(db);
    ConfigRepository config(db);
    std::vector<OutputConfig> outputs = {make_oc("out-main", "Main", nlohmann::json::object())};
    Song song{.title = "Hymn", .lyrics = "---[Verse:1]---\nOne\n\n---[Verse:2]---\nTwo\n",
              .verse_order = "v1 v2"};
    const auto sid = songs.insert(song);

    StyleProfileService svc(profiles, songs, config, outputs);
    svc.ensure_seeded();
    const auto first = svc.active_profile_id();
    REQUIRE(first);
    REQUIRE(svc.activate(svc.create_blank("Other")));

    song.lyrics = "---[Verse:1]---\nOne\n";
    song.verse_order = "v1 v1";
    songs.update(song);
    REQUIRE(svc.activate(*first));
    CHECK(songs.get(sid)->verse_order == "v1 v1");
}

TEST_CASE("Profile deltas read a missing or mistyped snapshot entry as none", "[theme]")
{
    using Orders = std::vector<std::pair<std::int64_t, std::string>>;
    std::vector<Song> ordered;
    for (const auto& [id, order] :
         Orders{{1, "V1 C1"}, {2, ""}, {3, "V1"}, {4, "C1"}, {5, "V1"}, {6, "C1"}, {7, "V1"}}) {
        ordered.push_back({.id = id, .verse_order = order});
    }
    // One with no id is passed over.
    ordered.push_back({.verse_order = "V1"});
    // 1 matches and 2 is missing. 3 is not a string, 4 is null, 5 is empty
    // and 6 is only a theme change: none is an order, so each song keeps its
    // own. 7 changes.
    const nlohmann::json snap = {{"1", "V1 C1"}, {"3", 7},     {"4", nullptr},
                                 {"5", ""},      {"6", "TH1"}, {"7", "C1 V1"}, {"0", "C1 V1"}};
    CHECK(verse_order_deltas(ordered, snap) == Orders{{7, "C1 V1"}});
    // A snapshot that is not an object holds nothing.
    CHECK(verse_order_deltas(ordered, nlohmann::json::array()).empty());

    using Maps = std::vector<std::pair<std::int64_t, nlohmann::json>>;
    std::vector<Song> themed;
    for (const auto& [id, map] :
         Maps{{1, {{"a", 1}}}, {2, nullptr}, {3, nlohmann::json::object()}, {4, {{"b", 2}}}}) {
        themed.push_back({.id = id, .theme_map = map});
    }
    themed.push_back({.theme_map = {{"c", 3}}});
    // 1 matches; a live null is an empty map, so 2 (missing) and 3 (a
    // string, read as empty) match too; 4's null snapshot is empty.
    const nlohmann::json map_snap = {{"1", {{"a", 1}}}, {"3", "x"}, {"4", nullptr}};
    CHECK(theme_map_deltas(themed, map_snap) == Maps{{4, nlohmann::json::object()}});
    CHECK(theme_map_deltas(themed, nlohmann::json("x"))
          == Maps{{1, nlohmann::json::object()}, {4, nlohmann::json::object()}});
}
