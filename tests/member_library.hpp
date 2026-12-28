#pragma once

// A computer on a library's member list, with its library: the list, the files
// and the snapshots in its store are what others gave it and its gate let in,
// and it syncs in the order a sync goes (``sync/sync_start.hpp``,
// ``sync/library_state.hpp``). It lets files go as housekeeping does.

#include "member_test_helpers.hpp"
#include "state_library.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/gate.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/library_state.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/snapshot_state.hpp>
#include <seventhslide/sync/state_storage.hpp>
#include <seventhslide/sync/sync_start.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// A change file as every computer that takes it has it.
struct SharedFile {
    std::string text;
    sync::ReadChangeFile read;
};

/// Likewise a snapshot.
struct SharedSnapshot {
    std::string index;
    sync::SnapshotLabel label;
    /// By name.
    std::map<std::string, std::string> parts;
};

/// The app stops there.
struct AppStops : std::exception {
    [[nodiscard]] const char* what() const noexcept override { return "The app stops"; }
};

class MemberLibrary {
public:
    /// What a sync came to.
    enum class Did {
        Synced,
        /// Its library was built anew.
        Rebuilt,
        /// It is to be, and files it needs are nowhere; or it is to move, and
        /// has the old id still.
        Waits,
        /// It is off the list.
        Stopped,
    };

    /// The computer called ``name``, whose library is ``library``.
    MemberLibrary(const std::string& name, std::string library)
        : db(state_library())
        , library_(std::move(library))
        , me_(named(name))
        , store_(dir_.path / "sync")
    {
        db.exec("DELETE FROM library_meta");
        db.exec("DELETE FROM sync_outbox");
        start();
    }

    /// The app starts, or starts again: it knows what is in its library and its
    /// store.
    void start()
    {
        learn(vouches_.emplace(store_));
        state.emplace(db,
                      sync::SendWith{[](const std::string&) { return std::nullopt; },
                                     [this](const sync::FileChanges& changes) { return write_file(changes); },
                                     [this](const std::vector<sync::WrittenFile>& sent) { store(sent); }},
                      file_bytes);
    }

    /// Puts the library online; the admin key.
    crypto::SigningKey found()
    {
        auto founded = sync::MemberLog(store_, me_, library_).found("mustard seed faith", crypto::k_box_params_quick);
        joined_ = false;
        return founded.admin;
    }
    /// Joins by an invite of ``other``'s, and meets it.
    void join(MemberLibrary& other, const crypto::SigningKey& admin, sync::Role role = sync::Role::Editor)
    {
        join_list(other, admin, role);
        meet(other);
    }
    /// Likewise, and has none of its files yet.
    void join_list(MemberLibrary& other, const crypto::SigningKey& admin, sync::Role role)
    {
        detail::remember_admin(admin);
        const auto code = other.log().invite(role, "2099-01-01T00:00:00Z", other.held(), admin);
        sync::MemberLog(store_, me_, library_).join(made_for(me_.machine, sync::read_invite(code)));
        other.take_entries(*this);
        take_entries(other);
    }

    [[nodiscard]] sync::Members list() { return sync::read_members(store_, library_); }
    [[nodiscard]] std::vector<std::string> ids() { return ids_of(list(), me_.machine, me_.key.public_key()); }
    /// The machine id it has now.
    [[nodiscard]] std::string id() { return ids().back(); }
    /// The member log of the computer as it is now.
    [[nodiscard]] sync::MemberLog log() { return {store_, {id(), me_.computer, me_.key}, library_}; }
    [[nodiscard]] bool on_list()
    {
        const auto now = list();
        const auto* self = now.find(id());
        return self != nullptr && !self->removed;
    }
    /// By what is in its store now.
    [[nodiscard]] sync::Gate gate()
    {
        vouches_->refresh();
        return sync::Gate(list(), &*vouches_);
    }
    [[nodiscard]] const sync::FileCounts& held() { return state->state().absorbed; }

    /// Gives ``other`` what it lacks and gets what it has, as far as each one's
    /// gate lets it in.
    void meet(MemberLibrary& other)
    {
        other.take_entries(*this);
        take_entries(other);
        for (bool more = true; more;) {
            const bool there = other.take_files(*this);
            more = take_files(other) || there;
        }
    }
    /// All its member list entries.
    void take_entries(MemberLibrary& from) { copy_member_entries(from.store_, store_); }

    /// The files and snapshots ``from`` has that its gate lets in; of
    /// ``machine``'s files alone when it is named. Of those it let go of, only
    /// what its library lacks, or is to be built anew from. Whether there were
    /// any.
    bool take_files(MemberLibrary& from, const std::optional<std::string>& machine = std::nullopt)
    {
        bool took = false;
        const auto now = gate();
        const auto together = held_together(joinable(now));
        const auto wanted = [&](const sync::FileId& file) {
            return file.sequence > store_.dropped_through(file.machine)
                   || (file.sequence > sync::count_of(together, file.machine)
                       && (waits_ || file.sequence > sync::count_of(held(), file.machine)));
        };
        for (const auto& [file, shared] : from.files_) {
            if (file.machine == machine.value_or(file.machine) && !files_.contains(file) && wanted(file)
                && now.may_count(file.machine, file.sequence)) {
                keep(shared);
                took = true;
            }
        }
        for (const auto& [name, snapshot] : from.snapshots_) {
            // Files that do not count here are no less in it: it vouches for them.
            const bool has_more = std::ranges::any_of(snapshot->label.files, [&](const auto& writer) {
                return writer.second.count > sync::count_of(together, writer.first);
            });
            if (snapshots_.contains(name) || !has_more) {
                continue;
            }
            try {
                static_cast<void>(now.snapshot_label({name.first, name.second}, snapshot->index));
            } catch (const std::runtime_error&) {
                continue;  // its writer may not write one
            }
            keep(snapshot);
            took = true;
        }
        return took;
    }

    Did sync()
    {
        const auto now = gate();
        const auto mine = ids();
        const auto* self = now.members().find(mine.back());
        const auto owed = owed_by(mine.back(), held(), now);
        waits_ = false;
        ++owed_so_far[owed];
        if (owed == sync::Owed::Stop) {
            return Did::Stopped;
        }
        if (joined_ && held().empty()) {
            // Before a move, which would leave behind what it wrote before.
            auto first = found(held_together(joinable(now)), {}, now, false);
            if (!first) {
                return Did::Synced;
            }
            state->join_library(library_, std::move(first->arrived));
            return sync();
        }
        if (edited_ && !edits(self->role)) {
            state->discard_unsent();
        }
        sync::ThisComputer who{.machines = mine, .name = me_.computer, .edits = true, .joined = joined_};
        if (owed == sync::Owed::Move) {
            who.edits = false;
            // One that had learned that it only views sends no more of what
            // it wrote before.
            state->begin(who, own(edited_ ? sync::k_all_files : now.counted(mine.back())));
            if (std::exchange(stops_before_move, false)) {
                throw AppStops();
            }
            const auto from = mine.back();
            const sync::Identity next{sync::moved_id(from, me_.key.public_key()), me_.computer, me_.key};
            sync::MemberLog(store_, next, library_).move(from, sync::count_of(held(), from));
            if (std::exchange(stops_after_move, false)) {
                throw AppStops();
            }
            return id() == from ? Did::Waits : sync();
        }
        edited_ = edits(self->role);
        if (owed == sync::Owed::Rebuild) {
            auto needed = held_together(joinable(now));
            for (const auto& [machine, count] : counting(held(), now)) {
                needed[machine] = std::max(needed[machine], count);
            }
            auto from = found(needed, {}, now, true);
            if (!from) {
                waits_ = true;
                return Did::Waits;
            }
            state->start_from(std::move(from->arrived));
            return Did::Rebuilt;
        }
        who.edits = edited_;
        state->begin(who, own(now.counted(mine.back())));
        auto more = found(held_together(joinable(now)), held(), now, false).value_or(Found());
        state->take(std::move(more.arrived), more.counter, owed == sync::Owed::Vouch);
        if (edited_ && owes_snapshot(gate())) {
            write_snapshot();
        }
        return Did::Synced;
    }

    /// The snapshot of its library as it is, written now unless it is there.
    std::shared_ptr<const SharedSnapshot> write_snapshot()
    {
        const sync::SnapshotName name{id(), sync::files_counted(held())};
        if (const auto there = snapshots_.find({name.machine, name.files}); there != snapshots_.end()) {
            return there->second;
        }
        auto written = std::make_shared<SharedSnapshot>();
        written->index = state->write_snapshot(
            {library_, me_.computer, "2026-12-25T10:00:00Z"}, me_.key,
            [&](const sync::SnapshotPartRef& part, std::string_view bytes) {
                written->parts.emplace(part.sha256, std::string(bytes));
            });
        written->label = gate().snapshot_label(name, written->index);
        keep(written);
        return written;
    }
    /// The change file ``file`` in its store.
    [[nodiscard]] std::shared_ptr<const SharedFile> file(const sync::FileId& file) { return files_.at(file); }
    /// Stores what its gate let in.
    void keep(const std::shared_ptr<const SharedFile>& file)
    {
        const auto& label = file->read.label;
        files_.emplace(label.file, file);
        // One it let go of and took back is no file of its store's.
        if (label.file.sequence > store_.dropped_through(label.file.machine)) {
            store_.write(sync::Numbered::Changes, label.file.machine, label.file.sequence, file->text);
            vouches_->add(label);
        }
    }
    void keep(const std::shared_ptr<const SharedSnapshot>& snapshot)
    {
        const auto name = snapshot->label.name();
        store_.write_snapshot(name, snapshot->index);
        vouches_->add(snapshot->label);
        snapshots_.emplace(std::pair(name.machine, name.files), snapshot);
    }

    /// Lets the change files go that the snapshots it may join hold together, and
    /// it and ``others`` have folded in; then the snapshots that newer ones hold
    /// all of, and those it may not join that hold no other file that counts.
    void let_files_go(const std::vector<MemberLibrary*>& others)
    {
        const auto now = gate();
        const auto together = held_together(joinable(now));
        for (const auto& [machine, count] : together) {
            auto through = std::min(count, sync::count_of(held(), machine));
            for (auto* other : others) {
                through = std::min(through, sync::count_of(other->held(), machine));
            }
            through = end_of_one_go(machine, through);
            if (through > store_.dropped_through(machine)) {
                store_.drop_changes_through(machine, through);
            }
        }
        std::erase_if(files_, [&](const auto& entry) {
            const auto& [machine, sequence] = entry.first;
            return sequence <= std::min(store_.dropped_through(machine), sync::count_of(together, machine));
        });
        auto kept = joinable(now);
        std::ranges::sort(kept, [](const auto& a, const auto& b) { return older(a.name(), b.name()); });
        while (!kept.empty()) {
            // The oldest left, by those that are newer.
            const auto oldest = kept.front();
            kept.erase(kept.begin());
            if (covered(kept, oldest, now)) {
                let_go(oldest.name());
            }
        }
        const auto may_join = joinable(now);
        std::vector<sync::SnapshotName> others_gone;
        for (const auto& [name, snapshot] : snapshots_) {
            if (!now.may_join(snapshot->label) && covered(may_join, snapshot->label, now)) {
                others_gone.push_back(snapshot->label.name());
            }
        }
        std::ranges::for_each(others_gone, [this](const auto& name) { let_go(name); });
    }

    /// Checks that as many files count as would if the app were started again.
    void check_counts()
    {
        const auto now = gate();
        sync::Vouches started(store_);
        learn(started);
        started.refresh();
        const auto& on = now.members();
        for (const auto& machine : entry_machines(store_)) {
            CAPTURE(me_.computer, machine);
            CHECK(vouches_->up_to(machine, on) == started.up_to(machine, on));
        }
    }

    /// Everything in its store, by name: what it wrote or let in.
    [[nodiscard]] std::set<std::string> stored()
    {
        std::set<std::string> out;
        for (const auto& [file, shared] : files_) {
            out.insert("file " + file.machine + " " + std::to_string(file.sequence));
        }
        for (const auto& [name, snapshot] : snapshots_) {
            out.insert("snapshot " + name.first + " " + std::to_string(name.second));
        }
        for (const auto& machine : entry_machines(store_)) {
            for (const auto n : entry_numbers(store_, machine)) {
                out.insert("entry " + machine + " " + std::to_string(n));
            }
        }
        return out;
    }
    /// The changes made to its database so far.
    [[nodiscard]] int changes_made() { return db.query_int("SELECT total_changes()"); }

    /// Its state, whole, its rows checked to show it.
    [[nodiscard]] sync::ReplicatedState whole()
    {
        sync::StateStorage storage(db);
        auto kept = storage.load();
        std::set<sync::RecordId> records;
        for (const auto& [id, record] : kept.records) {
            records.insert(id);
        }
        storage.load_values(kept, records);
        check_rows(db, storage, kept, view_of(kept));
        return kept;
    }

    db::Database db;
    std::optional<sync::LibraryState> state;
    /// How often it owed each at a sync.
    std::map<sync::Owed, int> owed_so_far;
    /// About how much a file of its holds, from the next ``start`` on.
    std::size_t file_bytes = 1U << 20U;
    /// The app stops at the next sync that has a file to send, once it is
    /// stored, or that moves: before its move is written, or once it is.
    bool stops_after_stored = false;
    bool stops_before_move = false;
    bool stops_after_move = false;

private:
    struct Found {
        sync::Arrived arrived;
        /// The greatest of what is there.
        std::int64_t counter = 0;
    };

    /// What is here of ``needed``, and what goes on from it, for a library that
    /// holds ``held``: nothing when nothing is, or unless ``whole`` some is
    /// missing.
    std::optional<Found> found(const sync::FileCounts& needed, const sync::FileCounts& held, const sync::Gate& now,
                               bool whole)
    {
        std::map<std::string, std::set<std::int64_t>> numbers;
        std::map<sync::FileId, sync::FileLabel> labels;
        for (const auto& [file, shared] : files_) {
            if (now.may_count(file.machine, file.sequence)) {
                numbers[file.machine].insert(file.sequence);
                labels.emplace(file, shared->read.label);
            }
        }
        for (;;) {
            const auto from = sources_of(needed, held, joinable(now), numbers);
            if (whole && !from.missing.empty()) {
                return std::nullopt;
            }
            auto then = held;
            for (const auto& name : from.snapshots) {
                for (const auto& [machine, writer] : snapshots_.at({name.machine, name.files})->label.files) {
                    then[machine] = std::max(then[machine], writer.count);
                }
            }
            const auto ready = ready_of(then, labels);
            const auto refused = first_refused(ready);
            if (refused.empty()) {
                return read_all(from.snapshots, ready);
            }
            for (const auto& file : refused) {
                numbers[file.machine].erase(file.sequence);
                labels.erase(file);
            }
        }
    }

    /// Of ``ready``, what the first computer sent in one go that sent it wrong.
    std::vector<sync::FileId> first_refused(const std::vector<sync::FileId>& ready)
    {
        for (auto begin = ready.begin(); begin != ready.end();) {
            const auto last = files_.at(*begin)->read.label.last;
            const auto end = std::next(begin, last - begin->sequence + 1);
            std::vector<sync::FileChanges> together;
            std::transform(begin, end, std::back_inserter(together),
                           [this](const auto& file) { return files_.at(file)->read.changes.value(); });
            try {
                check_capture(together);
            } catch (const sync::RefusedFile&) {
                return {begin, end};
            }
            begin = end;
        }
        return {};
    }

    std::optional<Found> read_all(const std::vector<sync::SnapshotName>& snapshots,
                                  const std::vector<sync::FileId>& files)
    {
        if (snapshots.empty() && files.empty()) {
            return std::nullopt;
        }
        Found out;
        for (const auto& name : snapshots) {
            const auto& snapshot = *snapshots_.at({name.machine, name.files});
            out.arrived.snapshots.push_back(read_snapshot_state(
                snapshot.label, [&](const sync::SnapshotPartRef& part) { return snapshot.parts.at(part.sha256); }));
            out.counter = std::max(out.counter, snapshot.label.counter);
            for (const auto& [machine, writer] : snapshot.label.files) {
                out.arrived.stamps.emplace(sync::FileId{machine, writer.count}, writer.stamp);
            }
        }
        for (const auto& file : files) {
            const auto& read = files_.at(file)->read;
            out.arrived.files.push_back(read.changes.value());
            out.arrived.stamps.emplace(file, read.stamp);
            out.counter = std::max(out.counter, read.label.counter);
        }
        return out;
    }

    /// The snapshots here it may join.
    std::vector<sync::SnapshotLabel> joinable(const sync::Gate& now)
    {
        std::vector<sync::SnapshotLabel> out;
        for (const auto& [name, snapshot] : snapshots_) {
            if (now.may_join(snapshot->label)) {
                out.push_back(snapshot->label);
            }
        }
        return out;
    }

    /// How many files of each computer ``snapshots`` hold together.
    static sync::FileCounts held_together(const std::vector<sync::SnapshotLabel>& snapshots)
    {
        sync::FileCounts out;
        for (const auto& snapshot : snapshots) {
            for (const auto& [machine, writer] : snapshot.files) {
                out[machine] = std::max(out[machine], writer.count);
            }
        }
        return out;
    }

    /// Whether ``by`` hold together every file of ``snapshot`` that counts.
    static bool covered(const std::vector<sync::SnapshotLabel>& by, const sync::SnapshotLabel& snapshot,
                        const sync::Gate& now)
    {
        const auto together = held_together(by);
        return std::ranges::all_of(snapshot.files, [&](const auto& writer) {
            const auto count = now.may_count(writer.first, writer.second.count) ? writer.second.count
                                                                                : now.counted(writer.first);
            return sync::count_of(together, writer.first) >= count;
        });
    }

    /// The last of ``machine``'s files up to ``through`` that ends what was sent
    /// in one go, as far as its files here tell.
    std::int64_t end_of_one_go(const std::string& machine, std::int64_t through)
    {
        for (; through > 0; --through) {
            const auto file = files_.find({machine, through});
            if (file == files_.end() || file->second->read.label.last == through) {
                break;
            }
        }
        return through;
    }

    /// Whether it is to write a snapshot, as an editor whose library holds a file
    /// that is here neither by itself nor in one that may be joined.
    bool owes_snapshot(const sync::Gate& now)
    {
        const auto together = held_together(joinable(now));
        const auto is_here = [&](const auto& file) {
            for (auto n = sync::count_of(together, file.first) + 1; n <= file.second; ++n) {
                if (!files_.contains({file.first, n})) {
                    return false;
                }
            }
            return true;
        };
        return !std::ranges::all_of(held(), is_here);
    }

    /// Its own files that are stored, count up to ``counted``, and are not in
    /// its library.
    sync::OwnFiles own(std::int64_t counted)
    {
        sync::OwnFiles out;
        const auto machine = id();
        for (auto next = sync::count_of(held(), machine) + 1; next <= counted; ++next) {
            const auto file = files_.find({machine, next});
            if (file == files_.end()) {
                break;
            }
            out.files.push_back(file->second->read.changes.value());
            out.stamp = file->second->read.stamp;
        }
        for (const auto& [file, shared] : files_) {
            if (file.machine == machine) {
                out.sent = std::max(out.sent, file.sequence);
            }
        }
        for (const auto& [name, snapshot] : snapshots_) {
            if (const auto in_it = snapshot->label.files.find(machine); in_it != snapshot->label.files.end()) {
                out.sent = std::max(out.sent, in_it->second.count);
            }
        }
        return out;
    }

    void let_go(const sync::SnapshotName& name)
    {
        REQUIRE(store_.remove_snapshot(name));
        snapshots_.erase({name.machine, name.files});
    }

    /// Tells ``vouches`` of all that is in the store.
    void learn(sync::Vouches& vouches)
    {
        for (const auto& [file, shared] : files_) {
            vouches.add(shared->read.label);
        }
        for (const auto& [name, snapshot] : snapshots_) {
            vouches.add(snapshot->label);
        }
    }

    sync::WrittenFile write_file(const sync::FileChanges& changes)
    {
        auto text = write_change_file({library_, me_.computer, "2026-12-25T10:00:00Z"}, changes, me_.key);
        auto stamp = read_signed(sync::change_file_name(library_, changes.file), text).stamp;
        return {changes.file, std::move(text), std::move(stamp)};
    }
    void store(const std::vector<sync::WrittenFile>& sent)
    {
        for (const auto& file : sent) {
            auto read = read_change_file(library_, file.file, me_.key.public_key(), file.text);
            keep(std::make_shared<const SharedFile>(file.text, std::move(read)));
        }
        if (std::exchange(stops_after_stored, false)) {
            throw AppStops();
        }
    }

    TempDir dir_;
    std::string library_;
    /// As it joined the library, or founded it.
    sync::Identity me_;
    sync::FolderStore store_;
    /// What is in it, as read, and what it let go of and took back.
    std::map<sync::FileId, std::shared_ptr<const SharedFile>> files_;
    std::map<std::pair<std::string, std::int64_t>, std::shared_ptr<const SharedSnapshot>> snapshots_;
    std::optional<sync::Vouches> vouches_;
    bool joined_ = true;
    /// Whether it was an editor at its last sync.
    bool edited_ = false;
    /// Whether its library was to be built anew then, and files were nowhere.
    bool waits_ = false;
};

}  // namespace seventhslide::test
