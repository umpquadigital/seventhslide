// The replicated state's joins (sync/replicated_state.hpp) and what one change
// file adds to it (sync/file_changes.hpp).

#include "sync_history_helpers.hpp"
#include "whole_state.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide;
using nlohmann::json;
using sync::FileChanges;
using sync::FileCounts;
using sync::FileId;
using sync::RecordId;
using sync::ReplicatedState;
using sync::WrittenBy;
using test::Dice;
using test::uid;

namespace {

const RecordId k_song{"songs", uid('a')};
const RecordId k_item{"freeform_items", uid('b')};
const RecordId k_folder{"freeform_folders", uid('c')};
const RecordId k_bible{"bibles", uid('d')};
const RecordId k_entry{"image_folder_items", uid('e') + "/one.jpg"};

/// ``machine``'s ``sequence``-th file, holding nothing yet.
FileChanges file(const std::string& machine, std::int64_t sequence, std::int64_t counter, FileCounts seen = {})
{
    FileChanges out;
    out.file = {machine, sequence};
    out.counter = counter;
    out.seen = std::move(seen);
    return out;
}

/// The state holding ``files``, folded in as they are listed.
ReplicatedState state_of(const std::vector<FileChanges>& files)
{
    ReplicatedState out;
    for (const auto& f : files) {
        join(out, changes_of(f));
    }
    return out;
}

ReplicatedState joined(ReplicatedState a, const ReplicatedState& b)
{
    join(a, b);
    return a;
}

constexpr std::array<const char*, 3> k_machines = {"ada", "ben", "cam"};

/// Files with some of everything a file may hold, made by three computers,
/// each having seen some of the others' before it. Not what a user could do:
/// the joins hold for any.
std::vector<FileChanges> random_files(Dice& dice)
{
    const std::array<RecordId, 5> records = {k_song, k_item, k_folder, k_bible, k_entry};
    const std::array<std::string, 3> words = {"hope", "joy", "peace"};
    std::vector<FileChanges> out;
    std::array<std::int64_t, 3> made{};
    std::array<FileCounts, 3> seen;
    const auto count = 6 + dice.below(10);
    while (out.size() < count) {
        const auto m = dice.below(3);
        for (std::size_t other = 0; other < 3; ++other) {
            auto& had = seen[m][k_machines[other]];
            had += static_cast<std::int64_t>(dice.below(static_cast<std::size_t>(made[other] - had) + 1));
        }
        auto of_others = seen[m];
        std::erase_if(of_others, [&](const auto& s) { return s.first == k_machines[m] || s.second == 0; });
        // Two computers' files often have one counter.
        auto f = file(k_machines[m], ++made[m], static_cast<std::int64_t>(out.size() / 2 + 1), std::move(of_others));
        seen[m][k_machines[m]] = made[m];
        for (std::size_t i = 0; i <= dice.below(3); ++i) {
            const auto& id = dice.of(records);
            auto& change = f.records[id];
            change.created = dice.one_in(3);
            change.touched = dice.one_in(3);
            if (id == k_item || id == k_folder) {
                const auto* field = id == k_item ? "folder_id" : "parent_id";
                change.fields[field] = {dice.one_in(2) ? json(k_folder.key) : json(), dice.one_in(4)};
            }
            if (id == k_bible) {
                change.fields["verses"] = {json{{"rows", dice.below(2)}}};
            }
            if (id != k_entry && dice.one_in(2)) {
                change.fields["name"] = {std::to_string(dice.below(100))};
            }
            if (id == k_song || id == k_item) {
                auto& list = change.words[id == k_song ? "topics" : "tags"];
                list.added.insert(dice.of(words));
                list.removed[dice.of(words)] = {{dice.of(k_machines), static_cast<std::int64_t>(dice.below(4))}};
                if (dice.one_in(2)) {
                    list.order = {dice.of(words)};
                }
            }
        }
        if (dice.one_in(3)) {
            const auto parts = static_cast<int>(1 + dice.below(2));
            f.deleted = {f.file, f.seen, 1, parts, {{dice.of(records), {{{"folder_id", k_folder}}, {k_song}}}}};
        }
        if (dice.one_in(3)) {
            f.media.push_back({"images/one.jpg", static_cast<std::int64_t>(dice.below(3)), "root", std::nullopt});
        }
        out.push_back(std::move(f));
    }
    return out;
}

/// What some of ``files`` add up to.
ReplicatedState random_state(Dice& dice, const std::vector<FileChanges>& files)
{
    ReplicatedState out;
    for (const auto& f : files) {
        if (dice.one_in(2)) {
            join(out, changes_of(f));
        }
    }
    return out;
}

}  // namespace

TEST_CASE("States join in any order, any grouping, any number of times", "[sync][state]")
{
    for (unsigned seed = 0; seed < 300; ++seed) {
        CAPTURE(seed);
        Dice dice(seed);
        const auto files = random_files(dice);
        const auto a = random_state(dice, files);
        const auto b = random_state(dice, files);
        const auto c = random_state(dice, files);
        REQUIRE(joined(a, b) == joined(b, a));
        REQUIRE(joined(joined(a, b), c) == joined(a, joined(b, c)));
        REQUIRE(joined(a, a) == a);
        REQUIRE(joined(joined(a, b), b) == joined(a, b));
        REQUIRE(joined(a, ReplicatedState{}) == a);
        REQUIRE(joined(ReplicatedState{}, a) == a);
        auto taken_from = a;
        join(taken_from, ReplicatedState(b));
        REQUIRE(taken_from == joined(a, b));
    }
}

TEST_CASE("The files folded in make the state, whatever their order", "[sync][state]")
{
    for (unsigned seed = 0; seed < 300; ++seed) {
        CAPTURE(seed);
        Dice dice(seed);
        auto files = random_files(dice);
        const auto state = state_of(files);
        for (std::size_t i = files.size(); i > 1; --i) {
            std::swap(files[i - 1], files[dice.below(i)]);
        }
        REQUIRE(state_of(files) == state);
        // One folded in already adds nothing.
        REQUIRE(joined(state, changes_of(files.front())) == state);
    }
}

TEST_CASE("A field holds its latest write, by counter, then computer", "[sync][state]")
{
    auto early = file("cam", 1, 4);
    early.records[k_song].fields["title"] = {"early"};
    auto late = file("ada", 1, 5);
    late.records[k_song].fields["title"] = {"late"};
    auto level = file("ben", 1, 5);
    level.records[k_song].fields["title"] = {"level"};

    const auto title = [](const std::vector<FileChanges>& files) {
        return state_of(files).values.at(k_song).fields.at("title");
    };
    CHECK(title({early, late}).value == "late");
    CHECK(title({late, early}).value == "late");
    CHECK(title({level, late}).value == "level");
    CHECK(title({late, level}).by == WrittenBy{5, {"ben", 1}});
}

TEST_CASE("Of a record's creates and touches, those that answer for the rest are kept", "[sync][state]")
{
    std::vector<FileChanges> files;
    for (std::int64_t n = 1; n <= 3; ++n) {
        files.push_back(file("ada", n, n));
        files.back().records[k_song].created = n != 3;
        files.back().records[k_song].touched = true;
    }
    const auto state = state_of(files);
    const auto& song = state.records.at(k_song);
    CHECK(song.first_creates == FileCounts{{"ada", 1}});
    CHECK(song.last_creates == FileCounts{{"ada", 2}});
    CHECK(song.touches == FileCounts{{"ada", 3}});
    CHECK(song.exists());
}

TEST_CASE("Each computer's last write of an owner is kept, seen by another or not", "[sync][state]")
{
    auto created = file("ada", 1, 1);
    created.records[k_item] = {true, false, {{"folder_id", {k_folder.key}}}, {}};
    auto moved = file("ben", 1, 2, {{"ada", 1}});
    moved.records[k_item].fields["folder_id"] = {nullptr};
    auto again = file("ada", 2, 3);
    again.records[k_item].fields["folder_id"] = {uid('f')};

    const auto state = state_of({created, moved, again});
    const auto& writes = state.records.at(k_item).owners.at("folder_id");
    REQUIRE(writes.size() == 2);
    CHECK(writes.at("ada") == sync::FieldWrite{uid('f'), {3, {"ada", 2}}});
    CHECK(writes.at("ben") == sync::FieldWrite{nullptr, {2, {"ben", 1}}});
    // An owner is read with the rules, not among the values.
    CHECK_FALSE(state.values.at(k_item).fields.contains("folder_id"));
}

TEST_CASE("A word stays while some add of it no remove had seen", "[sync][state]")
{
    auto added = file("ada", 1, 1);
    added.records[k_song].words["topics"].added = {"hope"};
    auto removed = file("ben", 1, 2, {{"ada", 1}});
    removed.records[k_song].words["topics"].removed = {{"hope", {{"ada", 1}}}};
    auto again = file("ada", 2, 2);
    again.records[k_song].words["topics"] = {{"hope"}, {}, std::vector<std::string>{"joy", "hope"}};

    const auto hope = [](const std::vector<FileChanges>& files) {
        return state_of(files).values.at(k_song).words.at("topics").words.at("hope");
    };
    CHECK(hope({added}).present());
    CHECK_FALSE(hope({added, removed}).present());
    CHECK_FALSE(hope({removed}).present());
    CHECK(hope({added, removed, again}).present());

    const auto state = state_of({again, added, removed});
    CHECK(state.values.at(k_song).words.at("topics").order
          == sync::WordOrder{{"joy", "hope"}, {2, {"ada", 2}}});
}

TEST_CASE("A delete in several files is whole once each is here", "[sync][state]")
{
    const FileId first{"ada", 4};
    auto one = file("ada", 4, 9, {{"ben", 2}});
    one.deleted = {first, one.seen, 1, 2, {{k_folder, {}}}};
    auto two = file("ada", 5, 10, {{"ben", 2}});
    two.deleted = {first, two.seen, 2, 2, {{k_item, {{{"folder_id", k_folder}}, {}}}}};

    const auto part = state_of({two});
    CHECK_FALSE(part.deletes.at(first).complete());
    CHECK(part.records.at(k_item).deleted_by == std::map<FileId, int>{{first, 2}});
    CHECK_FALSE(part.records.at(k_item).exists());

    const auto whole = state_of({two, one});
    REQUIRE(whole.deletes.size() == 1);
    const auto& deleted = whole.deletes.at(first);
    CHECK(deleted.complete());
    // Whichever part it was read from, it had seen what its first file had.
    CHECK(deleted.seen == FileCounts{{"ada", 4}, {"ben", 2}});
    CHECK(deleted.parts_here.at(2).file == FileId{"ada", 5});
    CHECK(deleted.parts_here.at(2).records.at(k_item).owners.at("folder_id") == k_folder);
    CHECK(whole.records.at(k_folder).deleted_by == std::map<FileId, int>{{first, 1}});
    CHECK(whole.records.at(k_item).deleted_by == std::map<FileId, int>{{first, 2}});
    test::check_whole(whole);
}

TEST_CASE("Of two parts of a delete that name one record the first counts, whichever comes first", "[sync][state]")
{
    const FileId first{"ada", 4};
    auto one = file("ada", 4, 9);
    one.deleted = {first, {}, 1, 2, {{k_item, {}}}};
    auto two = file("ada", 5, 10);
    two.deleted = {first, {}, 2, 2, {{k_item, {{{"folder_id", k_folder}}, {}}}}};
    const auto state = state_of({two, one});
    CHECK(state == state_of({one, two}));
    CHECK(state.records.at(k_item).deleted_by == std::map<FileId, int>{{first, 1}});
}

TEST_CASE("A delete here stands as it is, whatever another state says of it", "[sync][state]")
{
    const FileId first{"ada", 1};
    // Ada's first file as it is here, and as a forged state has it.
    auto here = file("ada", 1, 1, {{"ben", 2}});
    here.deleted = {first, here.seen, 1, 1, {{k_song, {}}}};
    auto forged = file("ada", 1, 1, {{"ben", 9}});
    forged.deleted = {first, forged.seen, 1, 2, {{k_item, {}}}};
    auto more = file("ada", 2, 2, {{"ben", 9}});
    more.deleted = {first, more.seen, 2, 2, {{k_folder, {}}}};

    const auto state = joined(state_of({here}), state_of({forged, more}));
    test::check_whole(state);
    CHECK(state.deletes == changes_of(here).deletes);
    CHECK(state.contexts.at(first) == FileCounts{{"ada", 1}, {"ben", 2}});
    // What only the parts not taken name is not here.
    CHECK(state.records.size() == 1);
    CHECK(state.values.size() == 1);
    CHECK(view_of(state).records.size() == 1);

    // Of as many parts as here, with another record in one.
    auto alike = here;
    alike.deleted->records = {{k_item, {}}};
    CHECK(joined(state_of({here}), state_of({alike})) == state_of({here}));
    CHECK(joined(state_of({alike}), state_of({here})) == state_of({alike}));

    // The other way about, what was there first stands too.
    const auto other_way = joined(state_of({forged}), state_of({here}));
    test::check_whole(other_way);
    CHECK(other_way == state_of({forged}));
}

TEST_CASE("A delete in very many files, and very many deletes of one record, are looked up at once", "[sync][state]")
{
    // Were each looked for among all the others, the test would run out of time.
    constexpr int k_parts = 100'000;
    constexpr int k_deletes = 50'000;
    const RecordId entry{"service_items", uid('f')};
    const RecordId service{"services", uid('e')};
    ReplicatedState state;
    auto made = file("ada", 1, 1);
    made.records[service].created = true;
    made.records[entry] = {true, false, {{"service_id", {service.key}}}, {}};
    join(state, changes_of(made));
    const FileId first{"ben", 1};
    for (int part = 1; part <= k_parts; ++part) {
        auto f = file("ben", part, part, {{"ada", 1}});
        const RecordId picture{"image_files", std::to_string(part) + ".png"};
        f.deleted = {first, f.seen, part, k_parts, {{picture, {}}}};
        join(state, changes_of(f));
    }
    for (int i = 1; i <= k_deletes; ++i) {
        auto f = file("cam", i, i, {{"ada", 1}});
        f.deleted = {f.file, f.seen, 1, 1, {{service, {}}, {entry, {{{"service_id", service}}, {}}}}};
        join(state, changes_of(f));
    }
    const auto view = view_of(state);
    CHECK(state.deletes.at(first).complete());
    CHECK(state.records.at(entry).deleted_by.size() == k_deletes);
    CHECK_FALSE(view.shows(service));
    CHECK_FALSE(view.shows(entry));
    CHECK(view.rescued.empty());

    // Work that none of them knew of brings both back from each.
    auto used = file("dan", 1, 1, {{"ada", 1}});
    used.records[entry].touched = true;
    join(state, changes_of(used));
    const auto after = view_of(state);
    CHECK(after.shows(entry));
    CHECK(after.shows(service));
    CHECK(after.rescued.size() == k_deletes);
}

TEST_CASE("A media file's first declaration stands", "[sync][state]")
{
    auto first = file("ben", 1, 3);
    first.media.push_back({"images/one.jpg", 10, "root", std::nullopt});
    auto later = file("ada", 1, 4);
    later.media.push_back({"images/one.jpg", 10, "root", std::nullopt});
    const auto state = state_of({later, first});
    CHECK(state.media.at("images/one.jpg").version == db::SyncVersion{3, "ben"});
}

TEST_CASE("Two Bibles with the same verses hold them once", "[sync][state]")
{
    const json verses = {{"columns", {"book", "text"}},
                         {"rows", json::array({json::array({"Genesis", "In the beginning"})})}};
    auto mine = file("ada", 1, 1);
    mine.records[k_bible] = {true, false, {{"name", {"KJV"}}, {"verses", {verses}}}, {}};
    auto theirs = file("ben", 1, 1);
    theirs.records[{"bibles", uid('9')}] = {true, false, {{"verses", {verses}}}, {}};

    const auto state = state_of({mine, theirs});
    const auto fingerprint = crypto::sha256_hex(verses.dump());
    CHECK(state.contents == std::map<std::string, std::string>{{fingerprint, verses.dump()}});
    CHECK(state.values.at(k_bible).fields.at("verses").value == fingerprint);
    CHECK(state.values.at(k_bible).fields.at("name").value == "KJV");
}

TEST_CASE("A record whose values were not read takes no value, but a touch or a delete", "[sync][state]")
{
    auto created = file("ada", 1, 1);
    created.records[k_song] = {true, false, {{"title", {"Hope"}}}, {}};
    auto state = state_of({created});
    state.values.clear();
    auto older = file("ben", 1, 1);
    older.records[k_song].fields["title"] = {"Hop"};
    const auto before = state;
    CHECK_THROWS_AS(join(state, changes_of(older)), std::logic_error);
    CHECK(state == before);

    auto used = file("ben", 1, 1);
    used.records[k_song].touched = true;
    used.deleted = {used.file, {}, 1, 1, {{k_song, {}}}};
    join(state, changes_of(used));
    CHECK(state.records.at(k_song).touches.contains("ben"));
    CHECK(state.records.at(k_song).deleted_by.size() == 1);
    CHECK_FALSE(state.values.contains(k_song));
}

TEST_CASE("Work on a record touches it", "[sync][changes]")
{
    const auto touched = [](const sync::RecordChanges& change) {
        auto f = file("ada", 7, 9);
        f.records[k_folder] = change;
        return changes_of(f).records.at(k_folder).touches == FileCounts{{"ada", 7}};
    };
    CHECK(touched({true, false, {}, {}}));
    CHECK(touched({false, true, {}, {}}));
    CHECK(touched({false, false, {{"name", {"Easter"}}}, {}}));
    CHECK(touched({false, false, {{"parent_id", {nullptr}}}, {}}));

    auto words = file("ada", 7, 9);
    words.records[k_song].words["topics"].order = {"hope"};
    CHECK(changes_of(words).records.at(k_song).touches == FileCounts{{"ada", 7}});

    // A circle's cut, written down, is no work on the folder it is cut at.
    CHECK_FALSE(touched({false, false, {{"parent_id", {nullptr, true}}}, {}}));
    CHECK(touched({false, false, {{"name", {"Easter"}}, {"parent_id", {nullptr, true}}}, {}}));
}

TEST_CASE("A delete touches nothing it takes", "[sync][changes]")
{
    auto f = file("ada", 7, 9);
    f.deleted = {f.file, f.seen, 1, 1, {{k_folder, {}}}};
    const auto state = changes_of(f);
    CHECK(state.records.at(k_folder).touches.empty());
    CHECK(state.records.at(k_folder).deleted_by == std::map<FileId, int>{{f.file, 1}});
}

TEST_CASE("What a file's writer had is kept where a rule asks what it saw", "[sync][changes]")
{
    const FileCounts seen{{"ben", 3}};
    const std::map<FileId, FileCounts> kept{{{"ada", 7}, {{"ada", 7}, {"ben", 3}}}};
    const auto contexts = [&](const RecordId& id, const sync::RecordChanges& change) {
        auto f = file("ada", 7, 9, seen);
        f.records[id] = change;
        return changes_of(f).contexts;
    };
    CHECK(contexts(k_song, {true, false, {}, {}}) == kept);
    CHECK(contexts(k_item, {false, false, {{"folder_id", {nullptr}}}, {}}) == kept);
    // A song's title is kept beside another's; its capo is not, nor is a name
    // of a folder.
    CHECK(contexts(k_song, {false, false, {{"title", {"Hope"}}}, {}}) == kept);
    CHECK(contexts(k_song, {false, false, {{"capo", {2}}}, {}}).empty());
    CHECK(contexts(k_folder, {false, false, {{"name", {"Easter"}}}, {}}).empty());
    CHECK(contexts(k_song, {false, true, {}, {}}).empty());

    auto deletes = file("ada", 7, 9, seen);
    deletes.deleted = {deletes.file, seen, 1, 1, {{k_song, {}}}};
    CHECK(changes_of(deletes).contexts == kept);

    // The most a computer's files were made with is kept for all of them,
    // whichever file that was: a library put back from a copy has seen less.
    auto f = file("ada", 8, 10, {{"ben", 2}, {"cam", 1}});
    const auto state = joined(changes_of(f), changes_of(deletes));
    CHECK(state.absorbed == FileCounts{{"ada", 8}});
    CHECK(state.greatest_counter == 10);
    CHECK(state.built_on == std::map<std::string, FileCounts>{{"ada", {{"ben", 3}, {"cam", 1}}}});
}

TEST_CASE("An entry's owner is the record its key names", "[sync][changes]")
{
    auto f = file("ada", 1, 1);
    f.records[k_entry] = {true, false, {{"position", {0}}}, {}};
    const RecordId route{"signage_routes", uid('1') + "/lobby/left"};
    f.records[route] = {true, false, {{"output_id", {uid('2')}}}, {}};
    const auto state = changes_of(f);
    CHECK(state.records.at(k_entry).owners.at("folder_id").at("ada").value == uid('e'));
    const auto& owners = state.records.at(route).owners;
    CHECK(owners.at("program_id").at("ada").value == uid('1'));
    CHECK(owners.at("output_id").at("ada").value == uid('2'));

    // Who creates it writes it; a later change to the entry does not.
    auto later = file("ben", 1, 2);
    later.records[k_entry].fields["position"] = {1};
    CHECK(changes_of(later).records.at(k_entry).owners.empty());
}
