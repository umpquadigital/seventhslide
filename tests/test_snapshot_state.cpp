// A replicated state as a snapshot's parts: written, read back as it was by
// another computer, and refused when no change files could have made it.
#include "change_samples.hpp"
#include "random_edits.hpp"
#include "record_writes.hpp"
#include "sent_files.hpp"
#include "snapshots.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"
#include "sync_test_helpers.hpp"
#include "whole_state.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/sync/capture.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/projection.hpp>
#include <seventhslide/sync/replicated_state.hpp>
#include <seventhslide/sync/rows.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/snapshot_state.hpp>
#include <seventhslide/sync/state_storage.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using nlohmann::json;
namespace db = seventhslide::db;
namespace test = seventhslide::test;
using seventhslide::sync::DamagedFile;
using seventhslide::sync::FileChanges;
using seventhslide::sync::RecordId;
using seventhslide::sync::RefusedFile;
using seventhslide::sync::ReplicatedState;
using test::ChangeSamples;
using test::uid;

namespace {

// Not outside, where the system has a function of that name.
namespace sync = seventhslide::sync;

const RecordId k_song{"songs", uid('a')};
const RecordId k_folder{"freeform_folders", uid('b')};
const RecordId k_document{"freeform_items", uid('c')};
const RecordId k_bible{"bibles", uid('d')};
const RecordId k_entry{"image_folder_items", uid('e') + "/" + uid('f') + ".png"};
const std::string k_media = "images/" + uid('f') + ".png";

json verses()
{
    return {{"columns", {"book", "chapter", "verse_num", "text"}},
            {"rows", json::array({json::array({"John", 3, 16, "For God so loved"})})}};
}

/// What two computers sent, with something of every kind in it.
ReplicatedState sample()
{
    FileChanges one;
    one.file = {"ada", 1};
    one.last = 1;
    one.counter = 1;
    one.records[k_song].created = true;
    one.records[k_song].fields["title"].value = "Joy";
    one.records[k_song].words["topics"] = {{"Hope"}, {}, std::vector<std::string>{"Hope"}};
    one.records[k_folder].created = true;
    one.records[k_folder].fields["name"].value = "Easter";
    one.records[k_document].created = true;
    one.records[k_document].fields["folder_id"].value = k_folder.key;
    one.records[k_bible].created = true;
    one.records[k_bible].fields["verses"].value = verses();
    one.records[k_entry].created = true;
    one.media = {{k_media, 1234, uid('a') + uid('b'), std::nullopt}};

    FileChanges two;
    two.file = {"ben", 1};
    two.last = 2;
    two.counter = 2;
    two.seen = {{"ada", 1}};
    two.records[k_song].fields["lyrics"].value = "Joy to the world";
    two.records[k_song].words["topics"].removed = {{"Hope", {{"ada", 1}}}};
    two.deleted = {two.file, two.seen, 1, 2, {{k_document, {{{"folder_id", k_folder}}, {}}}}};
    auto three = two;
    three.file.sequence = 2;
    three.counter = 3;
    three.records.clear();
    three.deleted->part = 2;
    three.deleted->records = {{k_folder, {}}};

    ReplicatedState out;
    for (const auto& file : {one, two, three}) {
        join(out, changes_of(file));
    }
    return out;
}

using Lines = std::vector<json>;

Lines lines_in(const test::StateSnapshot& snapshot)
{
    Lines out;
    const auto text = lines_of(snapshot);
    for (std::string_view left = text; !left.empty();) {
        const auto end = left.find('\n');
        out.push_back(json::parse(left.substr(0, end)));
        left.remove_prefix(end + 1);
    }
    return out;
}

Lines sample_lines()
{
    return lines_in(test::snapshot_of(sample()));
}

std::string text_of(const Lines& lines)
{
    std::string out;
    for (const auto& line : lines) {
        out += line.dump() + "\n";
    }
    return out;
}

/// The first line of ``kind``, or, of a record, that of ``id``.
json& line_of(Lines& lines, const char* kind, const RecordId& id = {})
{
    const auto it = std::ranges::find_if(lines, [&](const json& line) {
        return line.contains(kind)
               && (id.table.empty() || (line[kind]["table"] == id.table && line[kind]["key"] == id.key));
    });
    REQUIRE(it != lines.end());
    return (*it)[kind];
}

/// ``text``, whoever read it as the lines of ``sample``, is refused, and saying
/// ``why``.
void refuses(const std::string& text, std::string_view why)
{
    INFO(text.substr(0, 3000));
    INFO("should be refused as: " << why);
    try {
        (void)state_in(with_lines(test::snapshot_of(sample()), text));
        FAIL_CHECK("it was taken");
    } catch (const RefusedFile& ex) {
        INFO(ex.what());
        CHECK(std::string_view(ex.what()).find(why) != std::string_view::npos);
    }
}

using Change = std::function<void(Lines& lines)>;

/// ``fields`` as Ada's first file wrote them.
json written(const json& fields)
{
    return json::array({json::array({"ada", 1, 1, fields})});
}

/// What several computers sent at random, as files are read, folded in.
ReplicatedState at_random(ChangeSamples& samples)
{
    ReplicatedState out;
    for (const auto* machine : {"ada", "ben", "cam"}) {
        std::int64_t next = 1;
        for (int goes = 0; goes < 3; ++goes) {
            const auto sent = test::capture_as_read(samples.capture({machine, next}));
            for (const auto& file : sent) {
                join(out, changes_of(file));
            }
            next = sent.back().file.sequence + 1;
        }
    }
    return out;
}

/// ``state`` is taken from its snapshot as it is, in parts of any size.
void check_kept(const ReplicatedState& state)
{
    const auto expected = test::as_in_snapshot(state);
    for (const std::int64_t part_bytes : {std::int64_t{2}, std::int64_t{4000}, sync::k_snapshot_part_bytes}) {
        CAPTURE(part_bytes);
        const auto read = state_in(test::snapshot_of(state, part_bytes));
        CHECK(read.records == expected.records);
        CHECK(read.values == expected.values);
        CHECK(read.deletes == expected.deletes);
        CHECK(read.contexts == expected.contexts);
        CHECK(read.built_on == expected.built_on);
        CHECK(read == expected);
    }
}

}  // namespace

TEST_CASE("A state has one text, that every computer reads", "[sync][snapshot]")
{
    test::ensure_qt_application();
    // What every computer reads: another text here is another format.
    const std::string body =
        R"({"context":{"machine":"ada","sequence":1}})" "\n"
        R"({"context":{"machine":"ben","seen":{"ada":1},"sequence":1}})" "\n"
        R"({"context":{"machine":"ben","seen":{"ada":1},"sequence":2}})" "\n"
        R"({"record":{"created":{"ada":[1,1]},"fields":[["ada",1,1,{"verses":"@"}]],)"
        R"("key":"dddddddddddddddddddddddddddddddd","table":"bibles","touched":{"ada":1}}})" "\n"
        R"({"record":{"created":{"ada":[1,1]},"fields":[["ada",1,1,{"name":"Easter"}]],)"
        R"("key":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","table":"freeform_folders","touched":{"ada":1}}})" "\n"
        R"({"record":{"created":{"ada":[1,1]},"key":"cccccccccccccccccccccccccccccccc",)"
        R"("owners":{"folder_id":[["ada",1,1,"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"]]},)"
        R"("table":"freeform_items","touched":{"ada":1}}})" "\n"
        R"({"record":{"created":{"ada":[1,1]},)"
        R"("key":"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee/ffffffffffffffffffffffffffffffff.png",)"
        R"("owners":{"folder_id":[["ada",1,1,"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"]]},)"
        R"("table":"image_folder_items","touched":{"ada":1}}})" "\n"
        R"({"record":{"created":{"ada":[1,1]},)"
        R"("fields":[["ada",1,1,{"title":"Joy"}],["ben",1,2,{"lyrics":"Joy to the world"}]],)"
        R"("key":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","table":"songs","touched":{"ada":1,"ben":1},)"
        R"("words":{"topics":{"added":{"Hope":{"ada":1}},"order":["ada",1,1,["Hope"]],)"
        R"("removed":{"Hope":{"ada":1}}}}}})" "\n"
        R"({"delete":{"machine":"ben","parts":2,"seen":{"ada":1},"sequence":1}})" "\n"
        R"({"delete_part":{"machine":"ben","part":1,)"
        R"("records":[{"key":"cccccccccccccccccccccccccccccccc",)"
        R"("owners":{"folder_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"},"table":"freeform_items"}],"sequence":1}})" "\n"
        R"({"delete_part":{"machine":"ben","part":2,)"
        R"("records":[{"key":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","table":"freeform_folders"}],"sequence":1}})" "\n"
        R"({"content":{"columns":["book","chapter","verse_num","text"],)"
        R"("rows":[["John",3,16,"For God so loved"]]}})" "\n"
        R"({"media":{"counter":1,"machine":"ada","path":"images/ffffffffffffffffffffffffffffffff.png",)"
        R"("root":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaabbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","size":1234}})" "\n";
    auto text = body;
    text.replace(text.find('@'), 1, seventhslide::crypto::sha256_hex(verses().dump()));
    const auto snapshot = test::snapshot_of(sample());
    CHECK(lines_of(snapshot) == text);
    CHECK(state_in(snapshot) == sample());
}

TEST_CASE("A state is read from its snapshot as it was", "[sync][snapshot]")
{
    test::ensure_qt_application();
    const int first = test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = test::env_number("SEVENTHSLIDE_SEEDS", 60);
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ChangeSamples samples(static_cast<std::uint64_t>(seed));
        samples.uids = 1 + samples.below(6);
        samples.machines = {"ada", "ben", "cam", "dee"};
        const auto state = at_random(samples);
        check_kept(state);
    }
}

TEST_CASE("Computers that hold the same write the same snapshot, whatever order it came in", "[sync][snapshot]")
{
    test::ensure_qt_application();
    const int first = test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = test::env_number("SEVENTHSLIDE_SEEDS", 20);
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        const auto sent = test::random_history(static_cast<unsigned>(seed), 40, [](const test::Computer&) {});
        test::Dice dice(static_cast<unsigned>(seed));
        const auto folded = [&] {
            ReplicatedState out;
            test::in_mixed_order(sent, dice, [&](const std::vector<FileChanges>& files) {
                for (const auto& file : files) {
                    join(out, changes_of(file));
                }
            });
            return out;
        };
        const auto here = test::snapshot_of(folded(), 2000);
        CHECK(here.label.parts.size() > 1);
        CHECK(test::snapshot_of(folded(), 2000).label.parts == here.label.parts);
        check_kept(folded());
    }
}

TEST_CASE("An edit leaves most parts of the next snapshot as they are", "[sync][snapshot]")
{
    test::ensure_qt_application();
    ReplicatedState state;
    FileChanges file;
    file.file = {"ada", 1};
    file.last = 1;
    file.counter = 1;
    for (int i = 0; i < 2000; ++i) {
        auto& song = file.records[{"songs", seventhslide::crypto::sha256_hex(std::to_string(i)).substr(0, 32)}];
        song.created = true;
        song.fields["title"].value = "Song " + std::to_string(i);
    }
    const auto edited = file.records.begin()->first;
    join(state, changes_of(file));
    const auto before = test::snapshot_of(state, 5000);
    FileChanges edit;
    edit.file = {"ada", 2};
    edit.last = 2;
    edit.counter = 2;
    edit.records[edited].fields["title"].value = "Another";
    join(state, changes_of(edit));
    const auto after = test::snapshot_of(state, 5000);
    const auto kept = std::ranges::count_if(
        after.parts, [&before](const auto& part) { return before.parts.contains(part.first); });
    CHECK(after.parts.size() > 20);
    CHECK(static_cast<std::size_t>(kept) + 4 >= after.parts.size());
}

TEST_CASE("A record longer than a line goes on in the next", "[sync][snapshot]")
{
    test::ensure_qt_application();
    // Each of several files wrote as much of it as fits in one.
    const std::string long_text(3'000'000, 'x');
    ReplicatedState state;
    const std::vector<std::string> fields{"title", "lyrics", "copyright", "ccli_song_number"};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        FileChanges file;
        file.file = {"ada", static_cast<std::int64_t>(i) + 1};
        file.last = file.file.sequence;
        file.counter = file.file.sequence;
        file.records[k_song].created = i == 0;
        file.records[k_song].fields[fields[i]].value = long_text;
        join(state, changes_of(file));
    }
    const auto snapshot = test::snapshot_of(state);
    const auto text = lines_of(snapshot);
    CHECK(static_cast<std::size_t>(std::ranges::count(text, '\n')) == state.contexts.size() + fields.size());
    CHECK(state_in(snapshot) == state);
}

TEST_CASE("The order of long words goes on a line that has room for it", "[sync][snapshot]")
{
    test::ensure_qt_application();
    ReplicatedState state;
    FileChanges file;
    file.file = {"ada", 1};
    file.last = 1;
    file.counter = 1;
    file.records[k_song].created = true;
    file.records[k_song].fields["lyrics"].value = std::string(3'900'000, 'x');
    join(state, changes_of(file));
    file.file.sequence = 2;
    file.last = 2;
    file.counter = 2;
    file.records[k_song] = {};
    file.records[k_song].words["topics"].order =
        std::vector<std::string>{std::string(6'500'000, 'a'), std::string(6'500'000, 'b')};
    join(state, changes_of(file));
    const auto snapshot = test::snapshot_of(state);
    for (const auto& part : snapshot.label.parts) {
        CHECK(part.size <= sync::k_largest_store_file);
    }
    CHECK(state_in(snapshot) == state);
}

TEST_CASE("A word taken out with the adds of any number of computers is written for others to take",
          "[sync][snapshot]")
{
    test::ensure_qt_application();
    ReplicatedState state;
    for (std::int64_t sequence = 1; sequence <= 3; ++sequence) {
        FileChanges file;
        file.file = {"ada", sequence};
        file.last = sequence;
        file.counter = sequence;
        for (std::size_t i = 0; i < sync::k_most_computers; ++i) {
            file.seen["m" + std::to_string(sequence) + "-" + std::to_string(i)] = 1;
        }
        file.records[k_song].words["topics"].removed = {{"Joy", file.seen}};
        join(state, changes_of(test::as_read({file}).front()));
    }
    check_kept(state);
}

TEST_CASE("Records named to end a part each make no more parts than an index names", "[sync][snapshot]")
{
    test::ensure_qt_application();
    constexpr std::int64_t part_bytes = 4000;
    ReplicatedState state;
    const sync::WrittenBy by{1, {"ada", 1}};
    for (int i = 0; state.records.size() < 60; ++i) {
        const RecordId id{"songs", seventhslide::crypto::sha256_hex(std::to_string(i)).substr(0, 32)};
        if (sync::part_ends_after(id.table + '\x1f' + id.key + '\x1f' + "0", 180, part_bytes)) {
            state.records[id].touches = {{"ada", 1}};
            state.values[id].fields["title"] = {std::string(100, 'x'), by};
        }
    }
    state.absorbed = {{"ada", 1}};
    state.built_on = {{"ada", {}}};
    state.contexts = {{by.file, {{"ada", 1}}}};
    state.greatest_counter = 1;
    const auto snapshot = test::snapshot_of(state, part_bytes);
    REQUIRE(snapshot.label.parts.size() > 2);
    for (std::size_t i = 0; i + 1 < snapshot.label.parts.size(); ++i) {
        CHECK(snapshot.label.parts[i].size >= part_bytes / 4);
        // Each ends at the first that is let end it.
        CHECK(snapshot.label.parts[i].size < part_bytes / 2);
    }
    CHECK(state_in(snapshot) == state);
}

TEST_CASE("A word marked by more files than a line holds goes on in the next", "[sync][snapshot]")
{
    test::ensure_qt_application();
    // As JSON it nearly fills a file.
    const std::string word(static_cast<std::size_t>(sync::k_largest_store_file - 1500) / 6, '\x01');
    ReplicatedState state;
    auto& marks = state.values[k_song].words["topics"].words[word];
    auto& record = state.records[k_song];
    for (int i = 0; i < 40; ++i) {
        const std::string machine = "m" + std::to_string(i);
        state.absorbed[machine] = 1;
        state.built_on[machine] = {};
        record.touches[machine] = 1;
        marks.removed["n" + std::to_string(i)] = sync::k_max_counter - 1;
    }
    state.greatest_counter = 1;
    const auto snapshot = test::snapshot_of(state);
    CHECK(snapshot.parts.size() > 2);
    CHECK(snapshot.parts.size() < 8);
    for (const auto& part : snapshot.label.parts) {
        CHECK(part.size <= sync::k_largest_store_file);
    }
    CHECK(state_in(snapshot) == state);
}

TEST_CASE("A part that is not the one its index names is damaged", "[sync][snapshot]")
{
    test::ensure_qt_application();
    const auto whole = test::snapshot_of(sample(), 700);
    REQUIRE(whole.parts.size() > 1);
    for (const auto& [name, text] : whole.parts) {
        for (std::size_t at = 0; at < text.size(); at += 7) {
            auto snapshot = whole;
            auto& changed = snapshot.parts.at(name);
            changed[at] = static_cast<char>(changed[at] ^ 1);
            CHECK_THROWS_AS(state_in(snapshot), DamagedFile);
        }
        auto cut = whole;
        cut.parts.at(name).pop_back();
        CHECK_THROWS_AS(state_in(cut), DamagedFile);
    }
}

TEST_CASE("A content that is here is known by its text, and not parsed again", "[sync][snapshot]")
{
    test::ensure_qt_application();
    // No JSON, which shows whether it was parsed.
    const std::string text = "no JSON";
    const auto fingerprint = seventhslide::crypto::sha256_hex(text);
    auto state = sample();
    state.contents = {{fingerprint, text}};
    state.values.at(k_bible).fields.at("verses").value = fingerprint;
    const auto snapshot = test::snapshot_of(state);
    CHECK_THROWS_AS(state_in(snapshot), RefusedFile);

    std::vector<std::string> asked;
    const sync::HeldContent held = [&](const RecordId& id, const std::string& part, const std::string& named) {
        asked.push_back(id.key + " " + part + " " + named);
        return true;
    };
    const auto read = state_in(snapshot, held);
    CHECK(asked == std::vector{k_bible.key + " verses " + fingerprint});
    CHECK(read.contents.empty());
    CHECK(read.values == state.values);
    CHECK(read.records == state.records);

    // Another text in its place, though what names it says the same.
    auto lines = lines_of(snapshot);
    lines.replace(lines.find(text), text.size(), "NO JSON");
    CHECK_THROWS_AS(state_in(with_lines(snapshot, lines), held), RefusedFile);
    CHECK(asked.size() == 1);
}

TEST_CASE("Only a content that the same record names here is taken as checked", "[db][sync][snapshot]")
{
    test::ensure_qt_application();
    auto db = test::state_library();
    sync::StateStorage storage(db);
    const auto good = sample().contents.begin()->first;
    const auto rows = json{{"rows", "none"}}.dump();
    const auto bad = seventhslide::crypto::sha256_hex(rows);
    // Nothing names it, so it is kept as it came.
    auto kept = sample();
    kept.contents.emplace(bad, rows);
    kept = state_in(test::snapshot_of(kept));
    storage.replace(kept);
    REQUIRE(storage.content(bad) == rows);
    const sync::HeldContent held = [&](const RecordId& id, const std::string& part, const std::string& named) {
        return storage.names_content(id, part, named);
    };

    CHECK(held(k_bible, "verses", good));
    CHECK_FALSE(held(k_bible, "verses", bad));
    CHECK_FALSE(held(k_bible, "name", good));
    CHECK_FALSE(held(k_song, "verses", good));
    CHECK_FALSE(held({"bibles", uid('9')}, "verses", good));

    CHECK(state_in(test::snapshot_of(sample()), held).contents.empty());

    auto names_bad = sample();
    names_bad.contents = {{bad, rows}};
    names_bad.values.at(k_bible).fields.at("verses").value = bad;
    CHECK_THROWS_AS(state_in(test::snapshot_of(names_bad), held), RefusedFile);

    // For a Bible that is not here it is read, and brought.
    auto another = sample();
    const RecordId other{"bibles", uid('9')};
    another.records[other] = another.records.at(k_bible);
    another.values[other] = another.values.at(k_bible);
    another.records.erase(k_bible);
    another.values.erase(k_bible);
    CHECK(state_in(test::snapshot_of(another), held).contents == sample().contents);

    db.exec("DELETE FROM state_contents WHERE fingerprint = '" + good + "'");
    CHECK_FALSE(held(k_bible, "verses", good));
}

TEST_CASE("A snapshot of another schema is not read past its label", "[sync][snapshot]")
{
    test::ensure_qt_application();
    auto snapshot = test::snapshot_of(sample());
    snapshot.label.schema += 1;
    CHECK_THROWS_AS(read_snapshot_state(snapshot.label, [](const auto&) { return std::string(); }), std::logic_error);
}

TEST_CASE("A snapshot is written in one order alone", "[sync][snapshot]")
{
    test::ensure_qt_application();
    const auto state = sample();
    sync::SnapshotWriter writer([](const auto&, std::string_view) {});
    writer.add_record(k_folder, state.records.at(k_folder), state.values.at(k_folder));
    CHECK_THROWS_AS(writer.add_record(k_folder, state.records.at(k_folder), state.values.at(k_folder)),
                    std::logic_error);
    CHECK_THROWS_AS(writer.add_record(k_bible, state.records.at(k_bible), state.values.at(k_bible)), std::logic_error);
    CHECK_THROWS_AS(writer.add_context({"ada", 1}, {}), std::logic_error);
}

TEST_CASE("A snapshot says nothing that no change files make", "[sync][snapshot][hostile]")
{
    test::ensure_qt_application();
    constexpr std::string_view unknown = "A member this format does not have";
    constexpr std::string_view no_number = "is no number it may be";
    constexpr std::string_view not_held = "It holds no file";
    constexpr std::string_view no_context = "It does not say what file";
    constexpr std::string_view order = "out of its order, or said twice";
    constexpr std::string_view untouched = "a file that did not touch it";
    const auto song = [](Lines& lines) -> json& { return line_of(lines, "record", k_song); };
    const auto of = [](const RecordId& id) {
        return [id](Lines& lines) -> json& { return line_of(lines, "record", id); };
    };
    const auto document = of(k_document);
    const auto bible = of(k_bible);
    const auto entry = of(k_entry);
    const auto topics = [song](Lines& lines) -> json& { return song(lines)["words"]["topics"]; };
    const auto keep_records_of = [](Lines& lines, const std::string& table) {
        std::erase_if(lines, [&table](const json& line) {
            return line.contains("record") && line["record"]["table"] != table;
        });
    };
    // As if Ben had not worked on the song.
    const auto nothing_of_ben = [song](Lines& lines) {
        song(lines)["touched"].erase("ben");
        song(lines)["fields"].erase(1);
    };
    // A further line of the song.
    const auto topics_again = [](const char* what, const json& said) {
        json record{{"table", k_song.table}, {"key", k_song.key}};
        record["words"]["topics"][what] = said;
        return json{{"record", std::move(record)}};
    };
    const std::vector<std::pair<Change, std::string_view>> cases{
        // Lines.
        {[](Lines& l) { l[0] = 5; }, "Not a line that says one thing"},
        {[](Lines& l) { l[0]["media"] = l.back()["media"]; }, "Not a line that says one thing"},
        {[](Lines& l) { l[0] = {{"note", json::object()}}; }, "A line this format does not have"},
        {[](Lines& l) { l[0]["context"] = 5; }, "A line that says nothing"},
        {[](Lines& l) { std::swap(l[0], l[1]); }, order},
        {[](Lines& l) { l.insert(l.begin(), l[0]); }, order},
        {[](Lines& l) { l.push_back(l[0]); }, order},
        {[](Lines& l) { l.push_back(l.back()); }, order},
        {[](Lines& l) { std::swap(l[3], l[4]); }, order},
        {[](Lines& l) { l.insert(l.end() - 1, l[l.size() - 2]); }, order},

        // Contexts.
        {[](Lines& l) { l[1]["context"]["note"] = 1; }, unknown},
        {[](Lines& l) { l[1]["context"]["seen"]["ben"] = 1; }, "had seen its own files"},
        {[](Lines& l) { l[1]["context"]["seen"] = json::object(); }, "seen holds nothing"},
        {[](Lines& l) { l[1]["context"]["seen"]["ada"] = 0; }, "Not a computer's count"},
        {[](Lines& l) { l[2]["context"]["sequence"] = 3; }, not_held},
        {[](Lines& l) { l[2]["context"]["machine"] = "cam"; }, not_held},
        {[](Lines& l) { l[0]["context"]["sequence"] = 0; }, no_number},

        // Records.
        {[&](Lines& l) { song(l)["note"] = 1; }, unknown},
        {[&](Lines& l) { song(l)["key"] = "a"; }, "No record that syncs"},
        {[&](Lines& l) { song(l)["table"] = "verses"; }, "No record that syncs"},
        {[&](Lines& l) { song(l).erase("key"); }, "An entry of no record"},
        {[&](Lines& l) { song(l) = {{"table", "songs"}, {"key", k_song.key}}; }, "is said nothing of"},
        {[&](Lines& l) { song(l)["created"]["ada"] = {1, 2}; }, not_held},
        {[&](Lines& l) { song(l)["created"]["ada"] = {2, 1}; }, no_number},
        {[&](Lines& l) { song(l)["created"]["ada"] = 1; }, "no first and last file"},
        {[&](Lines& l) { song(l)["created"] = json::object(); }, "created holds nothing"},
        {[&](Lines& l) { song(l)["touched"]["ada"] = 2; }, not_held},
        {[&](Lines& l) {
             song(l)["touched"].erase("ada");
             song(l)["fields"].erase(0);
             song(l).erase("words");
         },
         untouched},
        {[&](Lines& l) {
             // Nothing else asks for what Ada's file had seen.
             keep_records_of(l, "bibles");
             l.erase(l.begin());
         },
         no_context},
        {[&](Lines& l) { l.insert(l.end() - 5, l[7]); }, "is said twice who created it"},
        {[&](Lines& l) {
             l.insert(l.begin() + 8, l[7]);
             l[8]["record"].erase("created");
         },
         "is said twice who touched it"},

        // Owners.
        {[&](Lines& l) { document(l)["owners"]["folder_id"][0][3] = "none"; }, "names no record"},
        {[&](Lines& l) { document(l)["owners"]["name"] = document(l)["owners"]["folder_id"]; }, "names no owner in"},
        {[&](Lines& l) { document(l)["owners"]["folder_id"] = json::array(); }, "is said to have owners, and none"},
        {[&](Lines& l) {
             auto& writes = document(l)["owners"]["folder_id"];
             writes.push_back(writes[0]);
         },
         "is said twice whom one computer gave it to"},
        {[&](Lines& l) { document(l)["owners"]["folder_id"][0][2] = 4; }, no_number},
        {[&](Lines& l) { document(l)["owners"]["folder_id"][0][2] = 0; }, no_number},
        {[&](Lines& l) { document(l)["owners"]["folder_id"][0].push_back(1); }, "Not what a file wrote"},
        {[&](Lines& l) { document(l)["fields"] = written({{"folder_id", nullptr}}); },
         "has an owner among its fields"},
        {[&](Lines& l) { entry(l)["owners"]["folder_id"][0][3] = uid('a'); }, "another owner than its key names"},
        {[&](Lines& l) {
             keep_records_of(l, "freeform_items");
             document(l).erase("created");
             l.erase(l.begin());
         },
         no_context},

        // Fields.
        {[&](Lines& l) { song(l)["fields"][0][3]["title"] = 5; }, "none of its column's"},
        {[&](Lines& l) { song(l)["fields"][0][3]["note"] = "x"; }, "is no field that does"},
        {[&](Lines& l) { song(l)["fields"][0][3]["topics"] = "[]"; }, "is no field that does"},
        {[&](Lines& l) { song(l)["fields"][0][3] = json::object(); }, "is written nothing"},
        {[&](Lines& l) { song(l)["fields"][1][3]["title"] = "Two"; }, "is said twice what is in"},
        {[&](Lines& l) { song(l)["fields"][0][1] = 2; }, not_held},
        {[&](Lines& l) { song(l)["touched"].erase("ben"); }, untouched},
        {[&](Lines& l) { song(l)["fields"][1][2] = 4; }, no_number},
        {[&](Lines& l) {
             // Nothing else asks for what Ben's first file had seen.
             l.erase(l.begin() + 1);
             std::erase_if(l, [](const json& line) { return line.contains("delete") || line.contains("delete_part"); });
         },
         no_context},

        // Contents.
        {[&](Lines& l) { bible(l)["fields"][0][3]["verses"] = verses(); }, "names no content"},
        {[&](Lines& l) { bible(l)["fields"][0][3]["verses"] = "abc"; }, "names no content"},
        {[](Lines& l) { std::erase_if(l, [](const json& line) { return line.contains("content"); }); },
         "names a content that is not there"},
        {[&](Lines& l) {
             line_of(l, "content") = {{"rows", "none"}};
             bible(l)["fields"][0][3]["verses"] = seventhslide::crypto::sha256_hex(line_of(l, "content").dump());
         },
         "holds no rows of it"},

        // Words.
        {[&](Lines& l) { song(l)["words"]["title"] = topics(l); }, "is no list of them"},
        {[&](Lines& l) { topics(l)["note"] = 1; }, unknown},
        {[&](Lines& l) { topics(l) = json::object(); }, "is said nothing of its words"},
        {[&](Lines& l) { topics(l)["added"]["Hope"]["ada"] = 2; }, not_held},
        {[&](Lines& l) { topics(l)["added"]["Hope"]["cam"] = 1; }, not_held},
        {[&](Lines& l) {
             nothing_of_ben(l);
             topics(l)["added"]["Hope"]["ben"] = 1;
         },
         untouched},
        {[&](Lines& l) {
             nothing_of_ben(l);
             topics(l)["order"][0] = "ben";
         },
         untouched},
        {[&](Lines& l) {
             // A word taken out, by no one.
             for (const auto* said : {"created", "touched", "fields"}) {
                 song(l).erase(said);
             }
             topics(l).erase("added");
             topics(l).erase("order");
         },
         "is written, and no file touched it"},
        {[&](Lines& l) { topics(l)["added"]["Hope"] = json::object(); }, "a word that no file marked"},
        {[&](Lines& l) { topics(l)["added"]["\xEF\xBF\xBF"] = {{"ada", 1}}; }, "a word that is not kept"},
        {[&](Lines& l) { topics(l)["order"][3] = {"\xEF\xBF\xBF"}; }, "a word that is not kept"},
        {[&](Lines& l) { topics(l)["order"][3] = 5; }, "has no order of its words"},
        {[&](Lines& l) { topics(l)["order"][1] = 2; }, not_held},
        {[&](Lines& l) { l.insert(l.begin() + 8, topics_again("added", topics(l)["added"])); },
         "is said twice who marked a word"},
        {[&](Lines& l) { l.insert(l.begin() + 8, topics_again("order", topics(l)["order"])); },
         "is said twice how its words are ordered"},

        // Deletes.
        {[](Lines& l) { line_of(l, "delete")["note"] = 1; }, unknown},
        {[](Lines& l) { line_of(l, "delete")["parts"] = 1; }, no_number},
        {[](Lines& l) { line_of(l, "delete")["parts"] = 0; }, no_number},
        {[](Lines& l) { line_of(l, "delete")["seen"]["ben"] = 1; }, "had seen its own files"},
        {[](Lines& l) { std::erase_if(l, [](const json& line) { return line.contains("delete_part"); }); },
         "A delete with no part of it"},
        {[](Lines& l) { std::erase_if(l, [](const json& line) { return line.contains("delete"); }); },
         "A part of a delete that is not after it"},
        {[](Lines& l) { line_of(l, "delete_part")["note"] = 1; }, unknown},
        {[](Lines& l) { line_of(l, "delete_part")["part"] = 2; }, no_number},
        {[](Lines& l) { line_of(l, "delete_part")["records"] = json::array(); }, "records holds nothing"},
        {[](Lines& l) { line_of(l, "delete_part").erase("records"); }, "A part of a delete that names nothing"},
        {[](Lines& l) {
             auto& records = line_of(l, "delete_part")["records"];
             records.push_back(records[0]);
         },
         "A record deleted twice"},
        {[](Lines& l) { line_of(l, "delete_part")["records"][0]["owners"]["folder_id"] = "x"; }, "names no owner"},
        {[](Lines& l) {
             line_of(l, "delete_part")["records"][0] = {{"table", "library_meta"}, {"key", db::k_library_uid_key}};
         },
         "It deletes the library's uid"},
        {[](Lines& l) { l.erase(l.begin() + 2); }, no_context},
        {[](Lines& l) {
             // One file more than its writer has.
             line_of(l, "delete")["parts"] = 3;
             const auto last = std::ranges::find_if(l.rbegin(), l.rend(), [](const json& line) {
                 return line.contains("delete_part");
             });
             const auto more = l.insert(last.base(), *last);
             (*more)["delete_part"]["part"] = 3;
         },
         not_held},

        // Media.
        {[](Lines& l) { line_of(l, "media")["note"] = 1; }, unknown},
        {[](Lines& l) { line_of(l, "media")["path"] = "images/../a.png"; }, "No media file of a library"},
        {[](Lines& l) { line_of(l, "media")["root"] = "a"; }, "No root of a media file"},
        {[](Lines& l) { line_of(l, "media")["size"] = -1; }, no_number},
        {[](Lines& l) { line_of(l, "media")["counter"] = 4; }, no_number},
        {[](Lines& l) { line_of(l, "media")["machine"] = "cam"; }, not_held},
    };
    for (const auto& [change, why] : cases) {
        auto lines = sample_lines();
        change(lines);
        refuses(text_of(lines), why);
    }
}

TEST_CASE("A snapshot gives a library no uid but its own", "[sync][snapshot][hostile]")
{
    test::ensure_qt_application();
    const auto with = [](json said) {
        auto lines = sample_lines();
        said["table"] = "library_meta";
        said["key"] = db::k_library_uid_key;
        // After all other records but the songs.
        lines.insert(lines.begin() + 7, json{{"record", std::move(said)}});
        return text_of(lines);
    };
    const json made{{"created", {{"ada", {1, 1}}}}, {"touched", {{"ada", 1}}}};
    refuses(with(made), "gives the library another uid");
    auto another = made;
    another["fields"] = written({{"value", uid('a')}});
    refuses(with(another), "gives the library another uid");
    another.erase("created");
    refuses(with(another), "gives the library another uid");
    auto own = made;
    own["fields"] = written({{"value", std::string(32, 'e')}});
    CHECK_NOTHROW(state_in(with_lines(test::snapshot_of(sample()), with(own))));
}

TEST_CASE("A part's text is lines, each read as one thing", "[sync][snapshot][hostile]")
{
    test::ensure_qt_application();
    const auto whole = text_of(sample_lines());
    refuses(whole.substr(0, whole.size() - 1), "ends within a line");
    refuses(whole + "\n", "not JSON");
    refuses(whole + "{}{}\n", "not JSON");
    refuses(whole + std::string(300, '[') + std::string(300, ']') + "\n", "not JSON");
    refuses(whole + std::string("{}\0\n", 4), "after its end");
    refuses(R"({"context":{"machine":"ada","sequence":1,"sequence":1}})" "\n", "one thing twice");

    auto snapshot = test::snapshot_of(sample());
    snapshot.label.parts[0].size += 1;
    CHECK_THROWS_AS(state_in(snapshot), RefusedFile);
}

TEST_CASE("What is taken is as files could have made it", "[sync][snapshot]")
{
    // Odd, but what files that are read make, or two such states joined.
    test::ensure_qt_application();
    const auto takes = [](const Change& change) {
        auto lines = sample_lines();
        change(lines);
        INFO(text_of(lines));
        const auto state = state_in(with_lines(test::snapshot_of(sample()), text_of(lines)));
        test::check_whole(state);
        CHECK(state_in(test::snapshot_of(state)) == state);
    };
    // Its writer claimed to have seen more than there is, or than there are.
    takes([](Lines& l) { l[1]["context"]["seen"] = {{"ada", sync::k_max_counter - 1}, {"zoe", 3}}; });
    takes([](Lines& l) { line_of(l, "record", k_song)["words"]["topics"]["removed"]["Hope"]["zoe"] = 7; });
    // A create without all its fields.
    takes([](Lines& l) { line_of(l, "record", k_song).erase("fields"); });
    // One record in two parts of a delete.
    takes([](Lines& l) {
        const auto first = line_of(l, "delete_part")["records"][0];
        for (auto& line : l) {
            if (line.contains("delete_part") && line["delete_part"]["part"] == 2) {
                line["delete_part"]["records"].push_back(first);
            }
        }
    });
    // A delete whose writer stopped before all of it was stored.
    takes([](Lines& l) { line_of(l, "delete")["parts"] = 3; });
    // Verses written over since.
    takes([](Lines& l) { line_of(l, "record", k_bible).erase("fields"); });
    // A list whose words are ordered as none, and one word listed twice.
    takes([](Lines& l) { line_of(l, "record", k_song)["words"]["topics"]["order"][3] = json::array(); });
    takes([](Lines& l) { line_of(l, "record", k_song)["words"]["topics"]["order"][3] = {"a", "a"}; });
}

TEST_CASE("States that contradict each other, joined, are written and taken as any", "[sync][snapshot][hostile]")
{
    test::ensure_qt_application();
    const int first = test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = test::env_number("SEVENTHSLIDE_SEEDS", 40);
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ChangeSamples samples(static_cast<std::uint64_t>(seed));
        samples.uids = 3;
        samples.machines = {"ada", "ben", "cam", "dee"};
        // The same files' numbers, and each time something else in them.
        auto state = state_in(test::snapshot_of(at_random(samples)));
        for (int i = 0; i < 2; ++i) {
            join(state, state_in(test::snapshot_of(at_random(samples))));
            test::check_whole(state);
            CHECK(state_in(test::snapshot_of(state, 4000)) == state);
        }
    }
}

namespace {

/// Makes one change somewhere in ``j``, at random: what stands there becomes
/// something else that stands somewhere in a snapshot, or goes.
void spoil(json& j, ChangeSamples& dice)
{
    if (j.is_structured() && !j.empty() && !dice.one_in(6)) {
        auto it = j.begin();
        std::advance(it, static_cast<std::ptrdiff_t>(dice.below(j.size())));
        if (dice.one_in(8)) {
            if (j.is_array() && dice.one_in(2)) {
                j.push_back(json(*it));
            } else {
                j.erase(it);
            }
        } else if (j.is_object() && dice.one_in(8)) {
            const std::vector<std::string> names{"ada", "ben", "zoe", "name", "title", "folder_id", "tags", "data"};
            auto value = *it;
            j[dice.one_of(names)] = std::move(value);
        } else {
            spoil(*it, dice);
        }
        return;
    }
    if (j.is_number_integer() && j < 1'000'000 && j > -1'000'000 && !dice.one_in(6)) {
        j = j.get<std::int64_t>() + static_cast<std::int64_t>(dice.below(5)) - 2;
        return;
    }
    const std::vector<json> others{nullptr,
                                   0,
                                   1,
                                   2,
                                   sync::k_max_counter - 1,
                                   1.5,
                                   "",
                                   "ada",
                                   "ben",
                                   "zoe",
                                   "Hope",
                                   "null",
                                   dice.uid(),
                                   dice.uid() + "/" + dice.uid() + ".png",
                                   json::array(),
                                   json::object(),
                                   json{{"ada", 1}},
                                   json::array({"ada", 1, 1, nullptr})};
    j = dice.one_of(others);
}

/// ``state`` as a forged snapshot has it, when one that has it otherwise is
/// taken.
std::optional<ReplicatedState> forged(const ReplicatedState& state, ChangeSamples& dice)
{
    const auto snapshot = test::snapshot_of(state);
    auto lines = lines_in(snapshot);
    const auto at = dice.below(lines.size());
    if (dice.one_in(10)) {
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(at));
    } else {
        spoil(lines[at], dice);
    }
    try {
        return state_in(with_lines(snapshot, text_of(lines)));
    } catch (const RefusedFile&) {
        return std::nullopt;
    }
}

}  // namespace

TEST_CASE("Whatever snapshot is taken, the library shows it, and work goes on", "[sync][snapshot][hostile]")
{
    test::ensure_qt_application();
    const int first = test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = test::env_number("SEVENTHSLIDE_SEEDS", 15);
    int taken = 0;
    int refused = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ChangeSamples samples(static_cast<std::uint64_t>(seed));
        samples.uids = 3;
        samples.machines = {"ada", "ben", "cam", "zoe"};
        const auto there = at_random(samples);
        test::StateLibrary library;
        library.joins();
        library.fold_state(at_random(samples));
        for (int i = 0; i < 12; ++i) {
            const auto state = forged(there, samples);
            ++(state ? taken : refused);
            if (!state) {
                continue;
            }
            test::check_whole(*state);
            CHECK(state_in(test::snapshot_of(*state)) == *state);
            library.fold_state(*state);
            db::SyncBookkeeping(library.db).clear_marks();
            library.check_shown();
            // Nobody did anything here.
            CHECK_FALSE(library.captured("zoe", every_record(library.db, library.view)));
        }
        // What is kept, read again, goes on as well.
        library.state = library.storage.load();
        CHECK(view_of(library.state) == library.view);
        for (const auto table : db::record_tables_in_order()) {
            for (const auto& key : db::record_keys(library.db, table)) {
                if (samples.one_in(4) && db::read_record(library.db, table, key)) {
                    CHECK(test::delete_record(library.db, table, key));
                }
            }
        }
        if (const auto done = library.captured("zoe", records_to_compare(library.db, library.view))) {
            library.fold(test::capture_as_read(split(*done, 1 << 20)));
            db::SyncBookkeeping(library.db).clear_marks();
            library.check_shown();
        }
    }
    CHECK(taken > 0);
    CHECK(refused > 0);
}

TEST_CASE("A snapshot with any byte changed by its writer is refused, or read as one thing",
          "[sync][snapshot][hostile]")
{
    test::ensure_qt_application();
    const auto snapshot = test::snapshot_of(sample());
    const auto text = lines_of(snapshot);
    const auto expected = sample();
    std::size_t refused = 0;
    for (std::size_t at = 0; at < text.size(); ++at) {
        for (const char to : {'"', '\n', '0', static_cast<char>(text[at] ^ 1)}) {
            auto changed = text;
            changed[at] = to;
            if (changed == text) {
                continue;
            }
            try {
                const auto state = state_in(with_lines(snapshot, changed));
                test::check_whole(state);
                CHECK_FALSE(state == expected);
            } catch (const RefusedFile&) {
                ++refused;
            }
        }
    }
    CHECK(refused > text.size());
}
