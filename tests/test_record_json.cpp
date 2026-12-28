// A record's changes and a deleted record's ties as JSON, and what is refused
// of another computer's.
#include "change_samples.hpp"
#include "db_test_helpers.hpp"
#include "random_edits.hpp"
#include "sync_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/json/parse.hpp>
#include <seventhslide/sync/projection.hpp>
#include <seventhslide/sync/record_json.hpp>
#include <seventhslide/sync/state_rules.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using nlohmann::json;
namespace db = seventhslide::db;
using seventhslide::sync::FileCounts;
using seventhslide::sync::FileId;
using seventhslide::sync::RecordChanges;
using seventhslide::sync::RecordId;
using seventhslide::sync::Ties;

namespace {

// Not outside, where the system has a function of that name.
namespace sync = seventhslide::sync;

const std::string k_uid = "0123456789abcdef0123456789abcdef";
const std::string k_other = "fedcba9876543210fedcba9876543210";
const FileId k_file{"office", 5};
const FileCounts k_seen{{"laptop", 3}};

/// What another computer reads of ``entry``: its text, parsed.
json sent(const json& entry)
{
    return seventhslide::json::parse_limited(entry.dump(), seventhslide::json::k_max_depth).value();
}

void takes(const json& entry)
{
    INFO(entry);
    CHECK_NOTHROW(sync::record_from_json(entry, k_file, k_seen));
}

/// Refused, and saying ``why``.
void refuses(const json& entry, std::string_view why)
{
    INFO(entry);
    INFO("should be refused as: " << why);
    try {
        (void)sync::record_from_json(entry, k_file, k_seen);
        FAIL_CHECK("it was taken");
    } catch (const std::invalid_argument& ex) {
        INFO(ex.what());
        CHECK(std::string_view(ex.what()).find(why) != std::string_view::npos);
    }
}

void refuses_deleted(const json& entry, std::string_view why)
{
    INFO(entry);
    INFO("should be refused as: " << why);
    try {
        (void)sync::deleted_from_json(entry);
        FAIL_CHECK("it was taken");
    } catch (const std::invalid_argument& ex) {
        INFO(ex.what());
        CHECK(std::string_view(ex.what()).find(why) != std::string_view::npos);
    }
}

json record(std::string_view table, const std::string& key)
{
    return {{"table", table}, {"key", key}};
}

/// A change of one field.
json writes(std::string_view table, const std::string& key, const std::string& field, json value)
{
    auto out = record(table, key);
    out["fields"][field] = std::move(value);
    return out;
}

/// A change of a song's topics.
json topics(json words)
{
    auto out = record("songs", k_uid);
    out["words"]["topics"] = std::move(words);
    return out;
}

/// A Bible's verses.
json verses(json rows)
{
    return writes("bibles", k_uid, "verses",
                  {{"columns", {"book", "chapter", "verse_num", "text"}}, {"rows", std::move(rows)}});
}

}  // namespace

TEST_CASE("A record's changes are written as they are read", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    RecordChanges song;
    song.created = true;
    song.fields["title"].value = "Joy to the World";
    song.words["topics"] = {
        .added = {"Hope"}, .removed = {{"Joy", {{"laptop", 3}}}}, .order = std::vector<std::string>{"Hope"}};
    const auto written = sync::record_to_json({"songs", k_uid}, song);
    CHECK(written
          == json::parse(R"({"table":"songs","key":"0123456789abcdef0123456789abcdef","created":true,
                             "fields":{"title":"Joy to the World"},
                             "words":{"topics":{"add":["Hope"],"remove":{"Joy":{"laptop":3}},"order":["Hope"]}}})"));
    CHECK(sync::record_from_json(sent(written), k_file, k_seen) == std::pair(RecordId{"songs", k_uid}, song));

    RecordChanges folder;
    folder.touched = true;
    folder.fields["parent_id"] = {nullptr, true};
    const auto cut = sync::record_to_json({"web_folders", k_uid}, folder);
    CHECK(cut
          == json::parse(R"({"table":"web_folders","key":"0123456789abcdef0123456789abcdef","touched":true,
                             "cut":["parent_id"]})"));
    CHECK(sync::record_from_json(sent(cut), k_file, k_seen) == std::pair(RecordId{"web_folders", k_uid}, folder));

    // A list left empty is said to be.
    RecordChanges last_out;
    last_out.words["topics"] = {
        .added = {}, .removed = {{"Joy", {{"office", 4}}}}, .order = std::vector<std::string>{}};
    const auto emptied = sync::record_to_json({"songs", k_uid}, last_out);
    CHECK(emptied["words"]["topics"]["order"] == json::array());
    CHECK(sync::record_from_json(sent(emptied), k_file, k_seen).second == last_out);

    const Ties ties{.owners = {{"service_id", {"services", k_other}}}, .names = {{"image_files", "a.png"}}};
    const auto deleted = sync::deleted_to_json({"service_items", k_uid}, ties);
    CHECK(deleted
          == json::parse(R"({"table":"service_items","key":"0123456789abcdef0123456789abcdef",
                             "owners":{"service_id":"fedcba9876543210fedcba9876543210"},
                             "names":[["image_files","a.png"]]})"));
    CHECK(sync::deleted_from_json(sent(deleted)) == std::pair(RecordId{"service_items", k_uid}, ties));
}

namespace {

std::string text_of(const RecordId& id, const RecordChanges& change, sync::PartTexts& parts)
{
    std::string out;
    sync::append_record(out, id, change, parts);
    return out;
}

}  // namespace

TEST_CASE("Changes at random come back as they were, of every table", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 40);
    std::set<std::pair<std::string, std::string_view>> named_by;
    for (int seed = first; seed < first + seeds; ++seed) {
        seventhslide::test::ChangeSamples samples(static_cast<std::uint64_t>(seed));
        for (const auto table : db::record_tables_in_order()) {
            const auto id = samples.record(table);
            const auto seen = samples.counts();
            const FileId file{"office", static_cast<std::int64_t>(1 + samples.below(50))};
            const auto change = samples.changes(id, file, seen);
            const auto written = sync::record_to_json(id, change);
            INFO("seed " << seed << ": " << written);
            CHECK_NOTHROW(sync::check_record(id, change, file, seen));
            CHECK(sync::record_from_json(sent(written), file, seen) == std::pair(id, change));
            CHECK(sync::entry_size(id, change) == written.dump().size());
            sync::PartTexts parts;
            CHECK(text_of(id, change, parts) == written.dump());
            for (const auto& [field, write] : change.fields) {
                const auto part = parts.find({id, field});
                CHECK((part != parts.end()) == (db::is_part_of(field, id.table) && !write.cut));
                CHECK((part == parts.end() || part->second == write.value.dump()));
            }
            for (const auto& [field, write] : change.fields) {
                for (const auto& [place, name] : sync::names_in_json(id, field, write.value)) {
                    named_by.emplace(id.table, place);
                }
            }

            const auto ties = samples.ties(id);
            const auto deleted = sync::deleted_to_json(id, ties);
            INFO("deleted: " << deleted);
            CHECK_NOTHROW(sync::check_deleted(id, ties));
            CHECK(sync::deleted_from_json(sent(deleted)) == std::pair(id, ties));
            CHECK(sync::entry_size(id, ties) == deleted.dump().size());
        }
    }
    std::string every(128, ' ');
    std::ranges::generate(every, [c = '\0']() mutable { return c++; });
    const sync::RecordId song{"songs", std::string(32, 'a')};
    const sync::RecordChanges odd{.created = true,
                                  .fields = {{"title", {every + "\xC3\xA9\xE2\x9C\xA0\xF0\x9F\x8E\xB5"}},
                                             {"lyrics", {json{{every, {-1, 0, 1.5, 18446744073709551615U, true, nullptr}},
                                                              {"empty", {json::array(), json::object(), ""}}}}},
                                             {"key", {.cut = true}}}};
    CHECK(sync::entry_size(song, odd) == sync::record_to_json(song, odd).dump().size());
    sync::PartTexts parts;
    CHECK(text_of(song, odd, parts) == sync::record_to_json(song, odd).dump());
    for (const auto& change :
         {sync::RecordChanges{}, sync::RecordChanges{.touched = true, .fields = {{"key", {.cut = true}}}}}) {
        CHECK(sync::entry_size(song, change) == sync::record_to_json(song, change).dump().size());
        CHECK(text_of(song, change, parts) == sync::record_to_json(song, change).dump());
    }
    CHECK(parts.empty());
    for (const auto& ref : db::k_sync_references) {
        INFO(ref.table << " " << ref.field);
        CHECK((ref.in == db::RefIn::Column || named_by.contains({std::string(ref.table), ref.field})));
    }
}

TEST_CASE("Every kind of record of a library is taken", "[sync][record]")
{
    auto library = seventhslide::test::memory_library();
    seventhslide::test::fill_library(library);
    for (const auto table : db::record_tables_in_order()) {
        for (const auto& key : db::record_keys(library, table)) {
            RecordChanges made;
            made.created = true;
            const auto document = db::read_record(library, table, key).value();
            for (const auto& [field, value] : document.items()) {
                if (!db::is_word_list(table, field)) {
                    made.fields[field].value = value;
                    continue;
                }
                const auto words = sync::words_in(value);
                made.words[field] = {.added = {words.begin(), words.end()}, .removed = {}, .order = words};
            }
            const RecordId id{std::string(table), key};
            const auto written = sync::record_to_json(id, made);
            INFO(written);
            CHECK(sync::record_from_json(sent(written), k_file, k_seen) == std::pair(id, made));
        }
    }
}

TEST_CASE("Only what syncs as a record is one", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    const auto used = [](std::string_view table, const std::string& key) {
        auto out = record(table, key);
        out["touched"] = true;
        return out;
    };
    takes(used("songs", k_uid));
    takes(used("image_folder_items", k_uid + "/a.png"));
    constexpr std::string_view none = "No record that syncs";
    refuses(used("verses", k_uid), none);
    refuses(used("sync_outbox", k_uid), none);
    refuses(used("no_table", k_uid), none);
    refuses(used("songs", "57"), none);
    refuses(used("songs", ""), none);
    refuses(used("songs", std::string(32, 'A')), none);
    for (const std::string file : {"", "../a.png", "C:a.png"}) {
        refuses(used("image_files", file), none);
        refuses(used("image_folder_items", k_uid + "/" + file), none);
    }
    refuses(used("image_folder_items", "a.png"), none);
    refuses(used("image_folder_items", "x/a.png"), none);
    takes(used("app_settings", std::string(db::k_longest_sync_key, 'a')));
    refuses(used("app_settings", std::string(db::k_longest_sync_key + 1, 'a')), none);
    refuses(used("app_settings", "songs\nsort"), none);

    // Two keys that are one in the rows.
    for (const std::string odd : {"\xEF\xBB\xBF" "a.png", "a\xEF\xBF\xBE.png", "a\xEF\xBF\xBF.png"}) {
        refuses(used("image_files", odd), none);
        refuses(used("image_folder_items", k_uid + "/" + odd), none);
    }
    takes(used("image_files", "a\xEF\xBB\xBF.png"));
    takes(used("signage_destinations", "lobby/left"));
    refuses(used("signage_destinations", "\xEF\xBB\xBF" "lobby/left"), none);
    refuses(used("signage_destinations", "lobby\xEF\xBF\xBE/left"), none);
}

TEST_CASE("An entry holds what this format has, and says something", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    refuses("songs", "Not an object");
    refuses({{"key", k_uid}, {"touched", true}}, "An entry of no record");
    refuses({{"table", "songs"}, {"key", 57}, {"touched", true}}, "Not a text");
    refuses(record("songs", k_uid), "is said nothing of");

    const auto with = [](const std::string& member, json value) {
        auto out = record("songs", k_uid);
        out[member] = std::move(value);
        return out;
    };
    refuses(with("base", json::object()), "A member this format does not have");
    refuses(with("created", false), "created is not true");
    refuses(with("touched", 1), "touched is not true");
    refuses(with("fields", json::object()), "fields holds nothing it may");
    refuses(with("fields", json::array({"title"})), "fields holds nothing it may");
    refuses(with("words", json::object()), "words holds nothing it may");
    refuses(with("cut", json::array()), "cut holds nothing it may");

    // Changing a record, or making it, is using it.
    auto song = writes("songs", k_uid, "title", "Joy");
    takes(song);
    song["touched"] = true;
    refuses(song, "is changed and said to be used too");
    auto made = with("created", true);
    takes(made);
    made["touched"] = true;
    refuses(made, "is changed and said to be used too");
}

TEST_CASE("A field holds a value of its column's kind", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    refuses(writes("songs", k_uid, "no_field", "x"), "is no field that does");
    refuses(writes("songs", k_uid, "id", 5), "is no field that does");
    refuses(writes("songs", k_uid, "uid", k_uid), "is no field that does");
    refuses(writes("image_folder_items", k_uid + "/a.png", "folder_id", k_uid), "is no field that does");
    refuses(writes("songs", k_uid, "topics", "[]"), "is no field that does");

    constexpr std::string_view other_kind = "is none of its column's";
    takes(writes("songs", k_uid, "verse_order", nullptr));
    refuses(writes("songs", k_uid, "title", nullptr), other_kind);
    refuses(writes("songs", k_uid, "title", 5), other_kind);
    refuses(writes("songs", k_uid, "title", json::array({"x"})), other_kind);
    refuses(writes("songs", k_uid, "title", true), other_kind);
    refuses(writes("songs", k_uid, "capo", "2"), other_kind);
    refuses(writes("songs", k_uid, "capo", 2.0), other_kind);
    takes(writes("songs", k_uid, "capo", std::numeric_limits<std::int64_t>::max()));
    refuses(writes("songs", k_uid, "capo", std::uint64_t{1} << 63), other_kind);
    takes(writes("web_pages", k_uid, "zoom", 1.0));
    refuses(writes("web_pages", k_uid, "zoom", 1), other_kind);
    refuses(writes("web_pages", k_uid, "zoom", std::numeric_limits<double>::infinity()), other_kind);

    takes(writes("songs", k_uid, "lyrics", std::string(db::k_largest_record, 'x')));
    refuses(writes("songs", k_uid, "lyrics", std::string(db::k_largest_record + 1, 'x')), "a text no row can");
}

TEST_CASE("A text the database would turn into another is refused", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    const std::string mark = "\xEF\xBB\xBF";
    const std::string turned = "\xEF\xBF\xBE";
    constexpr std::string_view none = "a text no row can";
    refuses(writes("songs", k_uid, "title", turned + "x"), none);
    refuses(writes("songs", k_uid, "title", mark + turned + "x"), none);
    refuses(writes("songs", k_uid, "title", mark + mark + turned + "x"), none);
    takes(writes("songs", k_uid, "title", mark + "x"));
    takes(writes("songs", k_uid, "title", "x" + turned));
    refuses(verses(json::array({json{"John", 3, 16, turned + "x"}})), "is none of its column's");

    // JSON that would name record 5 of each computer's own.
    refuses(writes("app_settings", "active_profile_id", "value", mark + mark + "5"), none);
    refuses(writes("style_profiles", k_uid, "data", mark + mark + R"({"songs":{"57":{}}})"), none);
    refuses(writes("style_profiles", k_uid, "data", mark + "{}"), none);
}

TEST_CASE("A record names others by their keys", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    // In a column of its own.
    takes(writes("timers", k_uid, "service_id", k_other));
    takes(writes("timers", k_uid, "service_id", nullptr));
    refuses(writes("timers", k_uid, "service_id", 5), "names no record");
    refuses(writes("timers", k_uid, "service_id", "5"), "names no record");
    refuses(writes("service_items", k_uid, "service_id", nullptr), "is none of its column's");

    // As a setting's value.
    takes(writes("app_settings", "active_profile_id", "value", "null"));
    takes(writes("app_settings", "active_profile_id", "value", json(k_other).dump()));
    takes(writes("app_settings", "active_profile_id", "value", "no JSON"));
    takes(writes("app_settings", "songs_sort", "value", "5"));
    for (const auto* odd : {"5", "\"x\"", "[]", "{}", "true"}) {
        refuses(writes("app_settings", "active_profile_id", "value", odd), "names what is no record");
    }

    // As an object's members.
    const auto profile = [](const json& data) { return writes("style_profiles", k_uid, "data", data.dump()); };
    takes(profile({{"songs", {{k_other, {{"main", "t1"}}}}}}));
    takes(profile({{"songs", 5}}));
    refuses(profile({{"songs", {{"57", {{"main", "t1"}}}}}}), "names what is no record");
    refuses(profile({{"song_verse_orders", {{k_other, "V1"}, {"x", "V1"}}}}), "names what is no record");

    // In a list's entries.
    const auto item = [](const json& actions) {
        return writes("service_items", k_uid, "data", json{{"actions", actions}}.dump());
    };
    takes(item(json::array({{{"play", k_other}}, {{"kind", "next"}}, 5})));
    for (const auto& odd : {json(5), json("x"), json(nullptr), json::object()}) {
        refuses(item(json::array({{{"play", k_other}}, {{"play", odd}}})), "names what is no record");
    }
}

TEST_CASE("Only a folder's parent is cut, and nothing else said of it", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    const auto cut = [](std::string_view table, json fields) {
        auto out = record(table, k_uid);
        out["cut"] = std::move(fields);
        return out;
    };
    takes(cut("web_folders", {"parent_id"}));
    constexpr std::string_view none = "is no parent of a folder that was there";
    refuses(cut("web_folders", {"name"}), none);
    refuses(cut("web_pages", {"folder_id"}), none);
    refuses(cut("bibles", {"verses"}), none);
    refuses(cut("web_folders", {"parent_id", "parent_id"}), "cut already");
    refuses(cut("web_folders", {5}), "Not a text");

    auto written = cut("web_folders", {"parent_id"});
    written["fields"]["parent_id"] = k_other;
    refuses(written, "cut where it is written");
    auto made = cut("web_folders", {"parent_id"});
    made["created"] = true;
    refuses(made, none);
}

TEST_CASE("Words are added and taken out by who had them", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    takes(topics({{"order", json::array()}}));
    takes(topics({{"add", {"Hope"}}, {"order", {"Joy", "Hope"}}}));
    takes(topics({{"remove", {{"Joy", {{"laptop", 3}, {"office", 4}}}}}}));

    auto title = record("songs", k_uid);
    title["words"]["title"] = {{"order", {"Joy"}}};
    refuses(title, "is no list of them");
    refuses(topics(json::object()), "says nothing of its words");
    refuses(topics({{"order", {"Joy"}}, {"note", 1}}), "A member this format does not have");
    refuses(topics({{"order", "Joy"}}), "Not an order of words");
    refuses(topics({{"order", {5}}}), "Not a text");
    refuses(topics({{"add", json::array()}, {"order", {"Joy"}}}), "add holds nothing it may");
    refuses(topics({{"add", {"Joy", "Joy"}}, {"order", {"Joy"}}}), "A word added twice");
    refuses(topics({{"add", {"Joy"}}}), "adds a word it does not list");
    refuses(topics({{"add", {"Joy"}}, {"order", {"Hope"}}}), "adds a word it does not list");
    refuses(topics({{"remove", {{"Joy", {{"laptop", 3}}}}}, {"order", {"Joy"}}}), "takes out a word it lists");

    // Adds its writer had not seen, or none.
    constexpr std::string_view unseen = "its writer had not seen";
    refuses(topics({{"remove", {{"Joy", {{"laptop", 4}}}}}}), unseen);
    refuses(topics({{"remove", {{"Joy", {{"tablet", 1}}}}}}), unseen);
    refuses(topics({{"remove", {{"Joy", {{"office", 5}}}}}}), unseen);
    refuses(topics({{"remove", {{"Joy", json::object()}}}}), unseen);
    refuses(topics({{"remove", {{"Joy", {{"laptop", 0}}}}}}), "Not a computer's count");
    refuses(topics({{"remove", {{"Joy", 3}}}}), "Not counts of files");

    // A word that comes back from the rows as another.
    constexpr std::string_view odd = "is not kept as it is";
    refuses(topics({{"order", {"a\xEF\xBF\xBE"}}}), odd);
    refuses(topics({{"remove", {{"a\xEF\xBF\xBF", {{"laptop", 3}}}}}}), odd);
    refuses(topics({{"order", {std::string(db::k_largest_record + 1, 'x')}}}), odd);
    takes(topics({{"order", {"\xEF\xBB\xBFJoy"}}}));
}

TEST_CASE("A Bible's verses are rows of its table, each once", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    const json john{"John", 3, 16, "For God so loved"};
    takes(verses(json::array()));
    takes(verses(json::array({john, {"John", 3, 17, "For God sent not"}})));

    refuses(writes("bibles", k_uid, "verses", nullptr), "holds no rows of it");
    refuses(writes("bibles", k_uid, "verses", {{"columns", {"book"}}, {"rows", json::array()}}),
            "holds no rows of it");
    auto more = verses(json::array());
    more["fields"]["verses"]["note"] = 1;
    refuses(more, "holds no rows of it");
    auto turned = verses(json::array());
    turned["fields"]["verses"]["columns"] = {"chapter", "book", "verse_num", "text"};
    refuses(turned, "holds no rows of it");

    refuses(verses(json::array({json{"John", 3, 16}})), "does not match its columns");
    refuses(verses(json::array({5})), "does not match its columns");
    constexpr std::string_view other_kind = "is none of its column's";
    refuses(verses(json::array({json{"John", "3", 16, "x"}})), other_kind);
    refuses(verses(json::array({json{"John", 3, 16, nullptr}})), other_kind);
    refuses(verses(json::array({json{"\xEF\xBB\xBFJohn", 3, 16, "x"}})), other_kind);
    takes(verses(json::array({json{"John", 3, 16, "\xEF\xBB\xBFx"}})));
    refuses(verses(json::array({json{"John", 3, 16, std::string(db::k_largest_record + 1, 'x')}})), other_kind);
    refuses(verses(json::array({john, {"John", 3, 17, "x"}, {"John", 3, 16, "Other words"}})),
            "two rows that may not be alike");
    refuses(verses(json::parse(R"([["John",3,0,"x"],["John",3,-0,"y"]])")), "two rows that may not be alike");
    // Alike to JSON, of two kinds.
    refuses(verses(json::parse(R"([["John",3,1,"x"],["John",3,1.0,"y"]])")), other_kind);
}

TEST_CASE("A deleted record is tied to what it was in and what it named", "[sync][record]")
{
    seventhslide::test::ensure_qt_application();
    const auto deleted = [](std::string_view table, const std::string& key, const std::string& member, json value) {
        auto out = record(table, key);
        out[member] = std::move(value);
        return out;
    };
    CHECK_NOTHROW(sync::deleted_from_json(record("songs", k_uid)));
    refuses_deleted(record("songs", "57"), "No record that syncs");
    refuses_deleted(deleted("songs", k_uid, "touched", true), "A member this format does not have");

    constexpr std::string_view no_owner = "names no owner it can have";
    CHECK_NOTHROW(sync::deleted_from_json(deleted("timers", k_uid, "owners", {{"service_id", k_other}})));
    refuses_deleted(deleted("timers", k_uid, "owners", {{"service_id", "5"}}), no_owner);
    refuses_deleted(deleted("timers", k_uid, "owners", {{"name", k_other}}), no_owner);
    refuses_deleted(deleted("timers", k_uid, "owners", {{"service_id", nullptr}}), "Not a text");
    refuses_deleted(deleted("timers", k_uid, "owners", json::object()), "owners holds nothing it may");

    const auto entry = k_uid + "/a.png";
    CHECK_NOTHROW(sync::deleted_from_json(deleted("image_folder_items", entry, "owners", {{"folder_id", k_uid}})));
    refuses_deleted(deleted("image_folder_items", entry, "owners", {{"folder_id", k_other}}),
                    "names another owner than its key");

    const auto names = [&](json list) { return deleted("service_items", k_uid, "names", std::move(list)); };
    const auto song = json::array({"songs", k_other});
    CHECK_NOTHROW(sync::deleted_from_json(names(json::array({song}))));
    refuses_deleted(names(json::array({song, song})), "or one twice");
    refuses_deleted(names(json::array({"songs"})), "names what is no record");
    refuses_deleted(names(json::array({json::array({"songs", "57"})})), "No record that syncs");
    refuses_deleted(names(json::array()), "names holds nothing it may");
}

TEST_CASE("Counts of files are of computers, from 1", "[sync][record]")
{
    using seventhslide::sync::k_max_counter;
    CHECK(sync::counts_from_json(json::object()).empty());
    const FileCounts counts{{"laptop", 1}, {"office", k_max_counter - 1}};
    CHECK(sync::counts_from_json(counts) == counts);
    for (const auto& odd : {json(5), json{{"Not An Id", 1}}, json{{"office", 0}}, json{{"office", -1}},
                            json{{"office", 1.0}}, json{{"office", "1"}}, json{{"office", k_max_counter}},
                            json{{"office", std::numeric_limits<std::uint64_t>::max()}}}) {
        INFO(odd);
        CHECK_THROWS_AS(sync::counts_from_json(odd), std::invalid_argument);
    }

    json many;
    for (std::size_t i = 0; i < sync::k_most_computers; ++i) {
        many["m" + std::to_string(i)] = 1;
    }
    CHECK(sync::counts_from_json(many).size() == sync::k_most_computers);
    refuses(topics({{"remove", {{"Joy", many}}}}), "its writer had not seen");
    many["one-more"] = 1;
    CHECK_THROWS_AS(sync::counts_from_json(many), std::invalid_argument);
    refuses(topics({{"remove", {{"Joy", many}}}}), "more computers than a library has");
}

TEST_CASE("A record its own computer could not send is told before it is", "[sync][record]")
{
    // What no JSON of this format says, but a row or a mistake may.
    seventhslide::test::ensure_qt_application();
    RecordChanges odd;
    odd.fields["capo"].value = 1.5;
    CHECK_THROWS_AS(sync::check_record({"songs", k_uid}, odd, k_file, k_seen), std::invalid_argument);
    RecordChanges cut;
    cut.fields["parent_id"] = {k_other, true};
    CHECK_THROWS_AS(sync::check_record({"web_folders", k_uid}, cut, k_file, k_seen), std::invalid_argument);
    RecordChanges made;
    made.created = true;
    CHECK_THROWS_AS(sync::check_record({"image_files", "a/b.png"}, made, k_file, k_seen),
                    std::invalid_argument);
    RecordChanges none_added;
    none_added.words["topics"] = {
        .added = {}, .removed = {{"Joy", {{"laptop", 0}}}}, .order = std::vector<std::string>{}};
    CHECK_THROWS_AS(sync::check_record({"songs", k_uid}, none_added, k_file, k_seen), std::invalid_argument);
    CHECK_THROWS_AS(sync::check_deleted({"timers", "57"}, {}), std::invalid_argument);
    CHECK_THROWS_AS(sync::check_deleted({"timers", k_uid}, {.owners = {{"service_id", {"songs", k_other}}}, .names = {}}),
                    std::invalid_argument);
    CHECK_THROWS_AS(sync::check_deleted({"timers", k_uid}, {.owners = {}, .names = {{"songs", "57"}}}),
                    std::invalid_argument);
}
