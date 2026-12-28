// Change files that are read, as odd as another computer's can be made: what
// they say meets at random, names what is not there, claims to have seen what
// was never written. Every computer must show the same of them, whatever order
// they come in, and go on working and sending.
#include "change_samples.hpp"
#include "random_edits.hpp"
#include "record_writes.hpp"
#include "sent_files.hpp"
#include "state_library.hpp"
#include "sync_test_helpers.hpp"
#include "whole_state.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_columns.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/sync/capture.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/library_state.hpp>
#include <seventhslide/sync/projection.hpp>
#include <seventhslide/sync/replicated_state.hpp>
#include <seventhslide/sync/rows.hpp>
#include <seventhslide/sync/state_storage.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using nlohmann::json;
namespace db = seventhslide::db;
using seventhslide::sync::FileChanges;
using seventhslide::sync::RecordId;
using seventhslide::test::capture_as_read;
using seventhslide::test::ChangeSamples;

namespace {

// Not outside, where the system has a function of that name.
namespace sync = seventhslide::sync;

/// What one computer sent, each go's files together.
using Sent = std::vector<std::vector<FileChanges>>;

/// What ``machine`` sends in a few goes.
Sent sent_by(const std::string& machine, ChangeSamples& samples)
{
    Sent out;
    std::int64_t next = 1;
    for (int goes = 0; goes < 4; ++goes) {
        out.push_back(capture_as_read(samples.capture({machine, next})));
        next = out.back().back().file.sequence + 1;
    }
    return out;
}

/// Edits some of the fields of ``id``.
void edit(db::Database& db, const RecordId& id, ChangeSamples& dice)
{
    json fields = json::object();
    for (const auto& [name, column] : db::sync_columns().fields.at(id.table)) {
        if (db::is_word_list(id.table, name)) {
            fields[name] = dice.one_in(2) ? "[]" : R"(["Edited","Joy"])";
        } else if (column.kind == db::ColumnKind::Text && !db::is_json_column(id.table, name)
                   && db::column_reference(id.table, name) == nullptr && dice.one_in(2)) {
            fields[name] = "Edited " + std::to_string(dice.below(10));
        }
    }
    if (!fields.empty()) {
        CHECK(seventhslide::test::write_record(db, id.table, id.key, fields).written);
    }
}

/// Things a library's user does to what is shown.
void work(db::Database& db, ChangeSamples& dice)
{
    for (const auto table : db::record_tables_in_order()) {
        for (const auto& key : db::record_keys(db, table)) {
            const RecordId id{std::string(table), key};
            if (!db::read_record(db, id.table, id.key)) {
                continue;  // gone with one it was in
            }
            if (dice.one_in(6)) {
                CHECK(seventhslide::test::delete_record(db, id.table, id.key));
            } else if (dice.one_in(2)) {
                edit(db, id, dice);
            }
        }
    }
}

struct Library : seventhslide::test::StateLibrary {
    Library() { joins(); }

    /// Takes all of ``sent``, each computer's in their order and otherwise in
    /// one of its own, some together.
    void take_mixed(const std::vector<Sent>& sent, ChangeSamples& dice)
    {
        std::vector<std::size_t> taken(sent.size());
        std::vector<FileChanges> batch;
        std::size_t left = 0;
        for (const auto& from : sent) {
            left += from.size();
        }
        while (left > 0) {
            const auto who = dice.below(sent.size());
            if (taken[who] == sent[who].size()) {
                continue;
            }
            const auto& files = sent[who][taken[who]++];
            batch.insert(batch.end(), files.begin(), files.end());
            if (--left == 0 || dice.one_in(2)) {
                take_in(std::exchange(batch, {}));
            }
        }
    }

    void take_in(const std::vector<FileChanges>& files)
    {
        fold(files);
        db::SyncBookkeeping(db).clear_marks();
        check_shown();
        // Nobody did anything here.
        CHECK_FALSE(captured("zoe", every_record(db, view)));
    }

    /// What its user did, as the others read it.
    std::vector<FileChanges> send(const std::string& machine)
    {
        const auto done = captured(machine, records_to_compare(db, view));
        return done ? capture_as_read(split(*done, 1 << 20)) : std::vector<FileChanges>{};
    }
};

/// Checks that ``a`` and ``b`` hold the same, and show the same.
void check_same(Library& a, Library& b)
{
    CHECK(a.view == b.view);
    CHECK(a.storage.load() == b.storage.load());
    for (const auto table : db::record_tables_in_order()) {
        for (const auto& key : db::record_keys(a.db, table)) {
            const RecordId id{std::string(table), key};
            const auto here = a.row(id);
            const auto there = b.row(id);
            INFO(id.table << " " << id.key);
            REQUIRE(there);
            for (const auto& [field, value] : here->items()) {
                INFO(field << ": " << value << " and " << there->at(field));
                CHECK(sync::same_value(id, field, value, there->at(field)));
            }
        }
    }
}

}  // namespace

TEST_CASE("Files however odd show the same on every computer, and work goes on over them", "[sync][file][hostile]")
{
    seventhslide::test::ensure_qt_application();
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 25);
    std::size_t shown = 0;
    std::size_t from_first = 0;
    std::size_t from_second = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ChangeSamples samples(static_cast<std::uint64_t>(seed));
        samples.uids = 3;
        samples.machines = {"ada", "ben", "zoe"};
        const std::vector<Sent> sent{sent_by("ada", samples), sent_by("ben", samples)};
        Library here;
        Library there;
        here.take_mixed(sent, samples);
        there.take_mixed(sent, samples);
        check_same(here, there);
        shown += static_cast<std::size_t>(
            std::ranges::count_if(here.view.records, [](const auto& record) { return record.second.shown; }));

        // Two people work on what they were sent, each without the other's.
        work(here.db, samples);
        work(there.db, samples);
        const auto from_here = here.send("zoe");
        const auto from_there = there.send("yan");
        from_first += from_here.size();
        from_second += from_there.size();
        here.take_in(from_here);
        there.take_in(from_there);
        here.take_in(from_there);
        there.take_in(from_here);
        check_same(here, there);
    }
    CHECK(shown > 0);
    CHECK(from_first > 0);
    CHECK(from_second > 0);
}

TEST_CASE("States that contradict each other join to one that holds together", "[sync][state][hostile]")
{
    seventhslide::test::ensure_qt_application();
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 60);
    const auto joined = [](sync::ReplicatedState into, const sync::ReplicatedState& other) {
        join(into, other);
        return into;
    };
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ChangeSamples samples(static_cast<std::uint64_t>(seed));
        samples.uids = 3;
        samples.machines = {"ada", "ben", "zoe"};
        // The same files' numbers, and each time something else in them.
        const auto made = [&] {
            sync::ReplicatedState out;
            for (const auto* machine : {"ada", "ben"}) {
                for (const auto& go : sent_by(machine, samples)) {
                    for (const auto& file : go) {
                        join(out, changes_of(file));
                    }
                }
            }
            return out;
        };
        const auto a = made();
        const auto b = made();
        const auto c = made();
        for (const auto& state : {joined(a, b), joined(b, a), joined(joined(a, b), c)}) {
            seventhslide::test::check_whole(state);
            CHECK(joined(state, a) == state);
            CHECK(joined(state, b) == state);
        }
    }
}

TEST_CASE("Work goes on over files that contradict each other", "[sync][file][hostile]")
{
    // As a forged snapshot joined to files of its own computers' may.
    seventhslide::test::ensure_qt_application();
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 10);
    std::size_t sent = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ChangeSamples samples(static_cast<std::uint64_t>(seed));
        samples.uids = 3;
        samples.machines = {"ada", "ben", "zoe"};
        const std::vector<Sent> one{sent_by("ada", samples), sent_by("ben", samples)};
        const std::vector<Sent> other{sent_by("ada", samples), sent_by("ben", samples)};
        for (const auto& [before, then] : {std::pair(one, other), std::pair(other, one)}) {
            Library here;
            here.take_mixed(before, samples);
            here.take_mixed(then, samples);
            work(here.db, samples);
            const auto done = here.send("zoe");
            sent += done.size();
            here.take_in(done);
        }
    }
    CHECK(sent > 0);
}

TEST_CASE("Work that odd files beat is sent and shown by the others as here", "[sync][file][hostile]")
{
    seventhslide::test::ensure_qt_application();
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 25);
    std::size_t copies = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        ChangeSamples samples(static_cast<std::uint64_t>(seed));
        samples.uids = 3;
        samples.often = {"songs", "freeform_items"};
        std::vector<FileChanges> all;
        std::int64_t counted = 0;
        auto zoe = seventhslide::test::state_library();
        zoe.exec("DELETE FROM library_meta");
        zoe.exec("DELETE FROM sync_outbox");
        sync::LibraryState state(
            zoe,
            {[](const std::set<std::string>&) { return std::map<std::string, db::MediaDigest>(); },
             [](const FileChanges& file) { return seventhslide::test::as_written(file); },
             [&](const std::vector<sync::WrittenFile>& files) {
                 for (const auto& sent : files) {
                     auto file = seventhslide::test::read_back(sent);
                     copies += static_cast<std::size_t>(std::ranges::count_if(
                         file.records, [](const auto& record) { return record.second.created; }));
                     all.push_back(std::move(file));
                 }
             }},
            1 << 20);
        for (const auto* from : {"ada", "ben"}) {
            // Zoe only edits and deletes what there is: what she creates is a
            // copy of what was beaten.
            state.begin({.machines = {"zoe"}, .name = "Zoe's laptop"}, {});
            state.take({}, 0);
            work(zoe, samples);
            // Only what had not seen her work beats it, and counts past it.
            samples.machines = {"ada", "ben"};
            if (samples.one_in(2)) {
                samples.machines.emplace_back("zoe");
            }
            for (auto& go : sent_by(from, samples)) {
                for (auto& file : go) {
                    file.counter += counted;
                }
                counted = go.back().counter + 1000;
                sync::Arrived came;
                if (samples.one_in(2)) {
                    came.files = go;
                } else {
                    // As a snapshot that holds them says it.
                    auto& said = came.snapshots.emplace_back();
                    for (const auto& file : go) {
                        join(said, changes_of(file));
                    }
                }
                came.stamps = {{go.back().file, seventhslide::test::stamp_of(go.back().file)}};
                state.take(std::move(came), go.back().counter);
                all.insert(all.end(), go.begin(), go.end());
            }
        }
        state.begin({.machines = {"zoe"}, .name = "Zoe's laptop"}, {});
        state.take({}, 0);

        Library other;
        other.take_in(all);
        CHECK(other.view == state.view());
        sync::StateStorage storage(zoe);
        auto kept = storage.load();
        CHECK(other.storage.load() == kept);
        seventhslide::test::check_rows(zoe, storage, kept, other.view);
    }
    CHECK(copies > 0);
}
