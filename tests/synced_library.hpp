#pragma once

// A computer's library as it syncs (``sync/library_state.hpp``), for the tests
// of what a sync leaves in it and sends: what other computers sent comes as
// they wrote it, and a sync may be stopped at each of its steps.

#include "record_writes.hpp"
#include "sent_files.hpp"
#include "snapshots.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/library_state.hpp>
#include <seventhslide/sync/rows.hpp>
#include <seventhslide/sync/state_storage.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// What stops a sync that has a file to send.
enum class Stop {
    BeforeStored,
    /// The app, once the file is stored: its memory goes too.
    AfterStored,
    /// SQLite refuses the commit.
    Commit,
};

/// All of ``computer``'s files.
inline std::vector<sync::FileChanges> files_of(const Computer& computer)
{
    // What reads a file asks a library made in memory for its columns.
    ensure_qt_application();
    std::vector<sync::FileChanges> out;
    for (const auto& sent : computer.sent()) {
        std::ranges::move(capture_as_read(sent), std::back_inserter(out));
    }
    return out;
}

/// ``files`` and ``snapshots`` as they come to a computer.
inline sync::Arrived arrived(std::vector<sync::FileChanges> files, const std::vector<StateSnapshot>& snapshots = {})
{
    sync::Arrived out;
    for (const auto& file : files) {
        out.stamps.emplace(file.file, stamp_of(file.file));
    }
    out.files = std::move(files);
    for (const auto& snapshot : snapshots) {
        out.snapshots.push_back(state_in(snapshot));
        for (const auto& [machine, writer] : snapshot.label.files) {
            out.stamps.emplace(sync::FileId{machine, writer.count}, writer.stamp);
        }
    }
    return out;
}

/// Zoe's library, with what she and the others sent.
class Library {
public:
    explicit Library(db::Database library = state_library(), std::size_t file_bytes = 1 << 20)
        : db(std::move(library))
        , file_bytes_(file_bytes)
    {
        db.exec("DELETE FROM library_meta");
        db.exec("DELETE FROM sync_outbox");
        start();
    }

    /// Writes ``fields`` of the row ``id``, a new one or not.
    void write(const sync::RecordId& id, const nlohmann::json& fields)
    {
        REQUIRE(write_record(db, id.table, id.key, fields).written);
    }
    void remove(const sync::RecordId& id) { REQUIRE(delete_record(db, id.table, id.key)); }
    std::optional<nlohmann::json> row(const sync::RecordId& id) { return db::read_record(db, id.table, id.key); }

    /// The app starts, or starts again.
    void start()
    {
        state.emplace(db,
                      sync::SendWith{[this](const std::set<std::string>& paths) { return read_media(paths); },
                                     [this](const sync::FileChanges& file) { return write_file(file); },
                                     [this](const std::vector<sync::WrittenFile>& files) { store(files); },
                                     [this](auto took) { before_the_last_try(took); }},
                      file_bytes_);
    }

    /// Her files that are stored and not in the state.
    sync::OwnFiles own()
    {
        sync::OwnFiles out;
        const auto& held = state->state().absorbed;
        std::ranges::copy_if(stored, std::back_inserter(out.files),
                             [&held](const sync::FileChanges& file) { return !saw(held, file.file); });
        for (const auto& file : stored) {
            if (file.file.machine == who.machines.back()) {
                out.stamp = stamp_of(file.file);
                out.sent = file.file.sequence;
            }
        }
        return out;
    }

    /// A sync that folds in ``snapshots``, and those of ``files`` it has not.
    void sync(std::vector<sync::FileChanges> files = {}, const std::vector<StateSnapshot>& snapshots = {})
    {
        if (who.joined && state->state().absorbed.empty()) {
            if (!files.empty() || !snapshots.empty()) {
                state->join_library(library_uid, arrived(std::move(files), snapshots));
            }
            return;
        }
        state->begin(who, own());
        state->take({}, 0);
        std::erase_if(files, [this](const sync::FileChanges& file) { return saw(state->state().absorbed, file.file); });
        if (!files.empty() || !snapshots.empty()) {
            state->take(arrived(std::move(files), snapshots), 0);
        }
    }

    /// A sync that ``why`` stops as it sends her work, ``files`` in the same
    /// commit.
    void sync_stopped(Stop why, const std::vector<sync::FileChanges>& files = {})
    {
        state->begin(who, own());
        stop = why;
        CHECK_THROWS(state->take(arrived(files), 0));
        stop.reset();
        CHECK_THROWS_AS(state->take({}, 0), std::logic_error);
        if (why == Stop::AfterStored) {
            start();
        }
    }

    /// The snapshot she writes.
    StateSnapshot snapshot()
    {
        StateSnapshot out;
        const auto index = state->write_snapshot(
            {library_uid, who.name, "2026-12-25T10:00:00Z"}, snapshot_key(),
            [&out](const sync::SnapshotPartRef& part, std::string_view bytes) {
                out.parts.emplace(part.sha256, std::string(bytes));
            });
        out.label = sync::read_snapshot_index(library_uid,
                                        {who.machines.back(), sync::files_counted(state->state().absorbed)},
                                        snapshot_key().public_key(), index);
        return out;
    }

    /// ``check_holds``, of what ``others`` sent.
    void check(std::initializer_list<const Computer*> others = {})
    {
        std::vector<sync::FileChanges> files;
        for (const auto* other : others) {
            std::ranges::move(files_of(*other), std::back_inserter(files));
        }
        check_holds(files);
    }

    /// Checks that the library holds ``others``, files, and what she sent, no
    /// more, and that its rows show that; and that a sync with nothing done
    /// sends nothing.
    void check_holds(const std::vector<sync::FileChanges>& others)
    {
        const auto sent = stored.size();
        sync();
        CHECK(stored.size() == sent);
        for (auto first = stored.begin(); first != stored.end();) {
            const auto last = std::ranges::find(first, stored.end(), sync::FileId{first->file.machine, first->last},
                                                &sync::FileChanges::file);
            REQUIRE(last != stored.end());
            CHECK_NOTHROW(sync::check_capture({first, std::next(last)}));
            first = std::next(last);
        }

        sync::ReplicatedState all;
        const auto fold = [&all](const std::vector<sync::FileChanges>& files) {
            for (const auto& file : files) {
                join(all, changes_of(file));
                drop_values_past_rescue(all);
            }
        };
        fold(others);
        fold(stored);
        sync::StateStorage storage(db);
        auto kept = storage.load();
        std::set<sync::RecordId> records;
        for (const auto& [id, record] : kept.records) {
            records.insert(id);
        }
        storage.load_values(kept, records);
        CHECK(kept.absorbed == all.absorbed);
        CHECK(kept.records == all.records);
        CHECK(kept.values == all.values);
        CHECK(kept.deletes == all.deletes);
        for (const auto& [machine, count] : all.absorbed) {
            const sync::FileId last{machine, count};
            CHECK(storage.stamps().at(last) == stamp_of(last));
        }
        const auto view = view_of(kept);
        CHECK(state->view() == view);
        check_rows(db, storage, kept, view);
        CHECK(sync::read_placed(db).empty());
        CHECK(db::marked_records(db).empty());
    }

    /// What her files write in ``field`` of ``id``, in order.
    nlohmann::json written(const sync::RecordId& id, const std::string& field) const
    {
        auto out = nlohmann::json::array();
        for (const auto& file : stored) {
            const auto change = file.records.find(id);
            if (change != file.records.end() && change->second.fields.contains(field)) {
                out.push_back(change->second.fields.at(field).value);
            }
        }
        return out;
    }

    db::Database db;
    /// The uid of the library she sends to.
    std::string library_uid = std::string(32, 'e');
    std::vector<sync::FileChanges> stored;
    std::optional<Stop> stop;
    /// Files stored before a stop, when that is not all of them.
    std::optional<std::size_t> stored_first;
    /// The media files on her disk, and those read of them.
    std::map<std::string, db::MediaDigest> disk;
    std::vector<std::string> media_read;
    /// Called as a file is written, and as a media file is read.
    std::function<void()> when_a_file_is_written = [] {};
    std::function<void()> when_media_is_read = [] {};
    std::function<void(std::chrono::steady_clock::duration)> before_the_last_try = [](auto) {};
    sync::ThisComputer who{.machines = {"zoe"}, .name = "Zoe's laptop"};
    std::optional<sync::LibraryState> state;

private:
    std::map<std::string, db::MediaDigest> read_media(const std::set<std::string>& paths)
    {
        std::map<std::string, db::MediaDigest> out;
        for (const auto& path : paths) {
            when_media_is_read();
            media_read.push_back(path);
            if (const auto file = disk.find(path); file != disk.end()) {
                out.insert(*file);
            }
        }
        return out;
    }
    sync::WrittenFile write_file(const sync::FileChanges& file)
    {
        when_a_file_is_written();
        return as_written(file, library_uid);
    }
    void store(const std::vector<sync::WrittenFile>& files)
    {
        if (stop == Stop::BeforeStored) {
            throw std::runtime_error("The folder is gone");
        }
        const auto count = stop && stored_first ? *stored_first : files.size();
        for (std::size_t i = 0; i < count; ++i) {
            stored.push_back(read_back(files[i], library_uid));
        }
        if (stop == Stop::AfterStored) {
            throw std::runtime_error("The app stops");
        }
        if (stop == Stop::Commit) {
            // A commit looks at the foreign keys last.
            db.exec("PRAGMA defer_foreign_keys = ON");
            db.exec("INSERT INTO service_items (service_id, order_num) VALUES (4711, 1)");
        }
    }

    std::size_t file_bytes_;
};

}  // namespace seventhslide::test
