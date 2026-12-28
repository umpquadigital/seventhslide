#pragma once

// A computer on a library's member list, with its library, its store and its
// media folder. It syncs as every computer does (``sync::SyncPass``). Here is only
// what its connections would do: ``meet`` gives and takes what each one's gate
// lets in, and keeps what the other says it has, lacks and let go of.

#include "fault_store.hpp"
#include "member_test_helpers.hpp"
#include "state_library.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/sync/changed.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/gate.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/letting_go.hpp>
#include <seventhslide/sync/library_state.hpp>
#include <seventhslide/sync/media_pieces.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/now_utc.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/state_storage.hpp>
#include <seventhslide/sync/store_labels.hpp>
#include <seventhslide/sync/sync_pass.hpp>
#include <seventhslide/sync/sync_start.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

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
        /// Nothing of the library is here yet.
        Arriving,
        /// ``outcome`` says what.
        Failed,
    };

    /// The computer called ``name``, whose library is ``library``.
    MemberLibrary(const std::string& name, std::string library)
        : db(state_library()), library_(std::move(library)), me_(named(name))
    {
        db.exec("DELETE FROM library_meta");
        db.exec("DELETE FROM sync_outbox");
        with.now_and_then = std::chrono::milliseconds(0);
        start();
    }

    /// The app starts, or starts again.
    void start()
    {
        stops_ = false;
        start_over(std::make_shared<sync::FolderStore>(store_->root()));
    }
    /// The app starts again, and stops at the ``nth`` write from then on to its
    /// store under ``under``: before that is made, or when it has ``landed``.
    void start_and_stop(int nth, bool landed, const std::string& under = {})
    {
        start_with(std::make_shared<FaultPlan>());
        stops_ = true;
        FaultRule stop{.under = under, .skip = nth - 1, .times = 1};
        stop.fault = landed ? Fault::LandedThenFails : Fault::WriteFails;
        stop.before = [plan = faults_.get()](StoreOp, const std::string&) {
            FaultRule after;
            after.fault = Fault::Unreadable;
            plan->add(after);
        };
        faults_->add(stop);
    }
    /// The app starts again, and its syncs meet what ``faults`` says at its store.
    void start_with(std::shared_ptr<FaultPlan> faults)
    {
        stops_ = false;
        faults_ = std::move(faults);
        start_over(std::make_shared<FaultStore>(store_, faults_));
    }

    /// Its user calls the computer ``name``, while the app runs.
    void rename(const std::string& name)
    {
        me_.computer = name;
        pass_->set_computer_name(name);
    }

    /// Copies its library and its store to the folder ``to``.
    void back_up(const std::filesystem::path& to)
    {
        std::filesystem::create_directories(to);
        db.exec("VACUUM INTO '" + (to / "library.db").string() + "'");
        std::filesystem::copy(store_->root(), to / "sync", std::filesystem::copy_options::recursive);
    }
    /// Its library is put back from there; its store too, if ``whole``.
    void put_back(const std::filesystem::path& from, bool whole)
    {
        pass_.reset();
        db = db::Database::open_file(from / "library.db");
        if (whole) {
            std::filesystem::remove_all(store_->root());
            std::filesystem::copy(from / "sync", store_->root(), std::filesystem::copy_options::recursive);
        }
        start();
    }

    /// Puts the library online; the admin key.
    crypto::SigningKey found()
    {
        return sync::MemberLog(*store_, me_, library_).found("mustard seed faith", crypto::k_box_params_quick).admin;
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
        sync::MemberLog(*store_, me_, library_).join(made_for(me_.machine, sync::read_invite(code)));
        other.take_entries(*this);
        take_entries(other);
    }

    [[nodiscard]] sync::Members list() { return sync::read_members(*store_, library_); }
    [[nodiscard]] std::vector<std::string> ids() { return ids_of(list(), me_.machine, me_.key.public_key()); }
    /// The machine id it has now.
    [[nodiscard]] std::string id() { return ids().back(); }
    /// The member log of the computer as it is now.
    [[nodiscard]] sync::MemberLog log() { return {*store_, {id(), me_.computer, me_.key}, library_}; }
    [[nodiscard]] bool on_list()
    {
        const auto now = list();
        const auto* self = now.find(id());
        return self != nullptr && !self->removed;
    }
    /// By what is in its store now.
    [[nodiscard]] sync::Gate gate()
    {
        const auto now = list();
        labels_.look(now);
        return sync::Gate(now, &labels_.vouches());
    }
    [[nodiscard]] const sync::FileCounts& held() const { return outcome.held; }
    [[nodiscard]] sync::FolderStore& store() { return *store_; }
    [[nodiscard]] std::filesystem::path media() const { return dir_.path / "media"; }

    /// Gives ``other`` what it lacks and gets what it has, as far as each one's
    /// gate lets it in, and each hears what the other says.
    void meet(MemberLibrary& other)
    {
        if (this == &other) {
            return;
        }
        other.take_entries(*this);
        take_entries(other);
        for (bool more = true; more;) {
            const bool there = other.take_files(*this);
            more = take_files(other) || there;
        }
        const auto what_i_say = says(other);
        hear(other.id(), other.says(*this));
        other.hear(id(), what_i_say);
    }
    /// All its member list entries.
    void take_entries(MemberLibrary& from) { copy_member_entries(*from.store_, *store_); }

    /// The files and snapshots ``from`` has that its gate lets in and it has not let
    /// go of; of ``machine``'s files alone when it is named. Whether there were any.
    bool take_files(MemberLibrary& from, const std::optional<std::string>& machine = std::nullopt)
    {
        bool took = false;
        static_cast<void>(from.gate());
        const auto now = gate();
        for (const auto& [file, there] : from.labels_.files()) {
            if (file.machine == machine.value_or(file.machine) && !labels_.files().contains(file)
                && file.sequence > store_->dropped_through(file.machine)
                && now.may_count(file.machine, file.sequence)) {
                take_file(from, file);
                took = true;
            }
        }
        const auto together = held_together(labels_.joinable(now));
        for (const auto& [name, there] : from.labels_.snapshots()) {
            // Files that do not count here are no less in it: it vouches for them.
            if (labels_.snapshots().contains(name) || !sync::of_use(counts_in(there.label), together)) {
                continue;
            }
            try {
                static_cast<void>(now.snapshot_label(name, from.store_->read_snapshot(name)));
            } catch (const std::runtime_error&) {
                continue;  // its writer may not write one
            }
            take_snapshot(from, name);
            took = true;
        }
        return took;
    }
    /// A file ``from`` has, whatever its gate says.
    void take_file(MemberLibrary& from, const sync::FileId& file)
    {
        store_->write(sync::Numbered::Changes, file.machine, file.sequence,
                      from.store_->read(sync::Numbered::Changes, file.machine, file.sequence));
    }
    /// Likewise a snapshot.
    void take_snapshot(MemberLibrary& from, const sync::SnapshotName& name)
    {
        const auto index = from.store_->read_snapshot(name);
        const auto label = read_snapshot_index(library_, name, *from.list().key_of(name.machine), index);
        for (const auto& part : label.parts) {
            if (!store_->keep_part(part.sha256)) {
                store_->write_part(part.sha256, from.store_->read_part(part.sha256));
            }
        }
        store_->write_snapshot(name, index);
    }

    Did sync()
    {
        const auto now = gate();
        ++owed_so_far[owed_by(id(), held(), now)];
        return sync(heard());
    }
    /// Likewise, having heard ``what``.
    Did sync(const sync::Heard& what)
    {
        settled_ = false;
        outcome = run(what);
        if (stops_ && faults_->fired() > 0) {
            throw AppStops();
        }
        using End = sync::Outcome::End;
        switch (outcome.end) {
        case End::Synced:
            return outcome.rebuilt ? Did::Rebuilt : Did::Synced;
        case End::Arriving:
            return Did::Arriving;
        case End::Removed:
            return Did::Stopped;
        case End::WaitsForMove:
        case End::WaitsForFiles:
            return Did::Waits;
        default:
            UNSCOPED_INFO(me_.computer << ": " << outcome.problem);
            return Did::Failed;
        }
    }
    /// A sync of one whose member list may not be read.
    [[nodiscard]] sync::Outcome sync_unmet() { return run({}); }
    /// What it heard from those it met.
    [[nodiscard]] sync::Heard heard() const
    {
        sync::Heard out{.settled = settled_, .members = members_};
        for (const auto& [machine, said] : said_) {
            sync::raise(out.waits, said.waits);
            sync::raise(out.let_go, said.let_go);
            out.has.emplace(machine, said.has);
        }
        return out;
    }

    /// Writes the snapshot of its library as it is; its name.
    sync::SnapshotName write_snapshot()
    {
        sync::LibraryState state(db, {}, with.file_bytes);
        return write_snapshot(state);
    }
    /// Likewise by ``state``, the library's.
    sync::SnapshotName write_snapshot(sync::LibraryState& state)
    {
        state.begin({.machines = ids(), .name = me_.computer, .edits = false, .joined = true}, {});
        const auto index = state.write_snapshot(
            {library_, me_.computer, "2026-12-25T10:00:00Z"}, me_.key,
            [&](const sync::SnapshotPartRef& part, std::string_view bytes) { store_->write_part(part.sha256, bytes); });
        const sync::SnapshotName name{id(), sync::files_counted(state.state().absorbed)};
        store_->write_snapshot(name, index);
        return name;
    }

    /// What the change file ``file`` in its store says.
    [[nodiscard]] sync::ReadChangeFile read(const sync::FileId& file)
    {
        return read_change_file(library_, file, *list().key_of(file.machine),
                                store_->read(sync::Numbered::Changes, file.machine, file.sequence));
    }

    /// Lets go of what it needs no more, as though ``others`` had just said what they
    /// have, and nobody else had for long.
    void let_files_go(const std::vector<MemberLibrary*>& others)
    {
        const auto now = gate();
        std::map<std::string, sync::Progress> heard;
        for (const auto& [machine, member] : now.members().members) {
            heard[machine].at = "2020-01-01T00:00:00Z";
        }
        for (auto* other : others) {
            heard[other->id()] = {other->held(), sync::now_utc()};
        }
        sync::let_files_go(*store_, labels_, now, id(), held(), heard, sync::now_utc());
    }

    /// Checks that as many files count as would if the app were started again.
    void check_counts()
    {
        const auto now = gate();
        sync::StoreLabels started(*store_, [](const sync::FileId&) {});
        started.look(now.members());
        const auto& on = now.members();
        for (const auto& machine : entry_machines(*store_)) {
            CAPTURE(me_.computer, machine);
            CHECK(labels_.vouches().up_to(machine, on) == started.vouches().up_to(machine, on));
        }
    }

    /// Everything in its store, by name: what it wrote or let in.
    [[nodiscard]] std::set<std::string> stored()
    {
        std::set<std::string> out;
        for (const auto& machine : store_->machines(sync::Numbered::Changes)) {
            for (const auto n : store_->sequences(sync::Numbered::Changes, machine)) {
                out.insert("file " + machine + " " + std::to_string(n));
            }
        }
        for (const auto& name : store_->snapshots()) {
            out.insert("snapshot " + name.machine + " " + std::to_string(name.files));
        }
        for (const auto& name : store_->entries()) {
            out.insert("entry " + name.machine + " " + std::to_string(name.sequence));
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
    /// What its last sync came to.
    sync::Outcome outcome;
    /// The records its last sync said it wrote, by transaction.
    std::vector<sync::Changed> told;
    /// Whether that is checked to be just what each changed, which takes a while.
    bool checks_told = false;
    /// How often it owed each at a sync.
    std::map<sync::Owed, int> owed_so_far;
    /// What it syncs with from the next ``start`` on, but for its media folder: all
    /// that is done now and then is done each time.
    sync::SyncWith with{.media = {}, .pieces = sync::PieceHashes({})};

private:
    /// What a computer says to another it meets.
    struct Says {
        sync::FileCounts holds;
        sync::FileCounts waits;
        sync::FileCounts let_go;
        sync::FileCounts has;
    };

    /// To ``other``: what it waits for, and what others said to it that they do, but
    /// what the snapshots here hold; what it has only in one, or let go of; and all it has.
    [[nodiscard]] Says says(MemberLibrary& other)
    {
        const auto now = gate();
        Says out{.holds = held(), .waits = outcome.waits};
        for (const auto& [machine, said] : said_) {
            if (machine != other.id()) {
                sync::raise(out.waits, said.waits);
            }
        }
        std::erase_if(out.waits, [together = held_together(labels_.joinable(now))](const auto& wait) {
            return sync::count_of(together, wait.first) >= wait.second;
        });
        for (const auto& machine : store_->machines(sync::Numbered::Changes)) {
            out.let_go[machine] = store_->dropped_through(machine);
        }
        for (const auto& [name, snapshot] : labels_.snapshots()) {
            for (const auto& [machine, count] : counts_in(snapshot.label)) {
                if (!labels_.files().contains({machine, count})) {
                    sync::raise(out.let_go, {{machine, count}});
                }
            }
        }
        out.has = out.let_go;
        sync::raise(out.has, held());
        for (const auto& [file, there] : labels_.files()) {
            sync::raise(out.has, {{file.machine, file.sequence}});
        }
        return out;
    }
    void hear(const std::string& machine, Says said)
    {
        settled_ = true;
        members_[machine] = {said.holds, sync::now_utc()};
        said_.insert_or_assign(machine, std::move(said));
    }

    /// Every record, as its rows are; less the library's uid, which no one shows.
    [[nodiscard]] std::map<sync::RecordId, nlohmann::json> records()
    {
        std::map<sync::RecordId, nlohmann::json> out;
        for (const auto table : db::record_tables_in_order()) {
            for (const auto& key : db::record_keys(db, table)) {
                if (!db::is_the_librarys_uid(table, key)) {
                    out.emplace(sync::RecordId{std::string(table), key}, db::read_record(db, table, key).value());
                }
            }
        }
        return out;
    }
    sync::Outcome run(const sync::Heard& what)
    {
        told.clear();
        if (checks_told) {
            records_ = records();
        }
        auto out = pass_->run(what);
        if (checks_told) {
            CHECK(records_ == records());
        }
        return out;
    }
    void hear_of(const sync::Changed& changed)
    {
        told.push_back(changed);
        // It is committed: this throws in a transaction.
        db.exec("BEGIN");
        db.exec("ROLLBACK");
        if (!checks_told) {
            return;
        }
        std::set<sync::RecordId> said;
        for (const auto& table : changed.tables()) {
            for (const auto& key : changed.keys(table)) {
                said.insert({table, key});
            }
        }
        const auto before = std::exchange(records_, records());
        std::set<sync::RecordId> differ;
        const auto compare = [&](const auto& here, const auto& there) {
            for (const auto& [id, row] : here) {
                if (const auto it = there.find(id); it == there.end() || it->second != row) {
                    differ.insert(id);
                }
            }
        };
        compare(before, records_);
        compare(records_, before);
        std::set<sync::RecordId> untold;
        std::ranges::set_difference(differ, said, std::inserter(untold, untold.end()));
        CHECK(untold == std::set<sync::RecordId>{});
        std::set<sync::RecordId> as_before;
        std::ranges::set_difference(said, differ, std::inserter(as_before, as_before.end()));
        // A style profile that names a song which is not here is written as it was.
        std::erase_if(as_before, [](const sync::RecordId& id) { return id.table == "style_profiles"; });
        CHECK(as_before == std::set<sync::RecordId>{});
    }

    void start_over(std::shared_ptr<sync::SyncStore> store)
    {
        pass_.reset();
        pass_store_ = std::move(store);
        with.media = media();
        with.changed = [this](const sync::Changed& changed) { hear_of(changed); };
        said_.clear();
        members_.clear();
        settled_ = false;
        pass_ = std::make_unique<sync::SyncPass>(db, *pass_store_, library_, me_, with);
    }

    TempDir dir_;
    std::string library_;
    /// As it joined the library, or founded it.
    sync::Identity me_;
    std::shared_ptr<sync::FolderStore> store_ = std::make_shared<sync::FolderStore>(dir_.path / "sync");
    /// What is in it, as its connections know it.
    sync::StoreLabels labels_{*store_, [](const sync::FileId&) {}};
    /// The store its syncs go by, and what fails there.
    std::shared_ptr<sync::SyncStore> pass_store_;
    std::shared_ptr<FaultPlan> faults_;
    /// Whether the app stops at the first of them.
    bool stops_ = false;
    std::unique_ptr<sync::SyncPass> pass_;
    /// What each computer it met said last, and whether it met one since its last sync.
    std::map<std::string, Says> said_;
    std::map<std::string, sync::Progress> members_;
    bool settled_ = false;
    /// As it was told last, where that is checked.
    std::map<sync::RecordId, nlohmann::json> records_;
};

}  // namespace seventhslide::test
