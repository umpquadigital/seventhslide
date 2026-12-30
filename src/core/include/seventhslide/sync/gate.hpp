#pragma once

// What a computer checks before putting another computer's file in its store:
// the signature is the writer's key, and the writer is a member that may write
// it. The link asks the gate for every file it is offered. ``NotYet`` says one may
// be let in later: once this computer knows its writer, or a file built on it.
//
// **A change file**: every one of an editor's, but for one that is to move
// (``Member::to_move``); that one's, a viewer's or a removed computer's up to the files
// the list keeps for it, or any later one another computer's file was made on top of
// (``Vouches``), so that every computer agrees on one that somebody took,
// and built on, before hearing that its writer was removed. Never a signage
// machine's. So a removed laptop or a viewer cannot slip changes in, nor whoever
// has the key of a viewer that faces the internet: what it passes on is signed by
// the computers that wrote it. Its label (``FileLabel``), its stamp and what it says
// are checked; of one from a newer SeventhSlide the label and stamp alone, and it is
// kept and passed on.
//
// **A snapshot's index**: an editor's, signed, where each count of a computer's
// change files in it is that computer's own word: the stamp of the last file
// counted, by a key the list knows (``Members::key_of``). Its parts are not signed:
// one is let in when it is what an index let in names, by its hash.
//
// **A member list entry** (``EntryGate``) by what it says and the entries it names,
// and by nothing else that is or isn't here, so that any two computers come to have
// the same ones: genuine, in the one form (``seal_entry``), of the size of an honest
// one, and with every entry it names here. A computer's first is signed by the key it
// gives, any later by the key of the one before. The founding is let in when this
// computer's own invite names it (``Invite::founding``), or again after it was lost,
// when an entry here or its damaged file does. Whether an entry counts is the list's
// to say (``member_list.hpp``).
//
// **A shared log entry** (``shared_log.hpp``) when its writer signed it and is an
// editor on the list now, under that machine id or another it joined again under.
//
// Reading a large file through is the cost, and it needs only the list: a gate on a
// copy of it may check files on another thread (``changes``, ``snapshot_label``), with
// no ``Vouches``. Whether a change file counts on another's word
// (``admit_change_file``) is asked where the ``Vouches`` live.
//
// Seam: the files' formats and the member list.

#include "seventhslide/sync/file_bytes.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/snapshot_file.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::sync {

/// A file refused for now: it may be let in once more is known here.
struct NotYet : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// How far other computers built on each computer's change files: for each
/// computer, the highest of its change files that a change file of another
/// computer, or a snapshot by another, in the store was made on top of. Only
/// a file that counts by the member list alone vouches (``may_have_written``),
/// and a snapshot by a computer that may write one: files left over past what
/// the list keeps of two computers off it never keep each other counting.
/// It is told of each file (``add``), and a gate asking ``up_to`` reads nothing.
///
/// It forgets what the store let go of since (``forget``), so that a count is the
/// same before and after a start of the app.
///
/// Of a snapshot it knows also what each writer's files in it were made on top
/// of (``WriterFiles::built_on``): that is its word for the last of them, as
/// long as the list counts that one.
class Vouches {
public:
    explicit Vouches(SyncStore& store) : store_(store) {}

    /// What a change file, or a snapshot, in the store says its files were made
    /// on top of. Safe on any thread.
    void add(const FileLabel& label);
    void add(const SnapshotLabel& label);

    /// Forgets the files the store let go of, and the snapshots not there; none
    /// while the store cannot say. On any thread; it does not throw.
    void forget();

    /// By ``list``; 0 when nothing was added.
    [[nodiscard]] std::int64_t up_to(std::string_view machine, const Members& list) const;

private:
    /// What one file or snapshot was made on top of, by computer.
    using Seen = std::map<std::string, std::int64_t>;
    struct Snapshot {
        /// How many files of others it holds.
        Seen counts;
        /// What it says each writer's files were made on top of, by the last
        /// of them.
        std::map<FileId, Seen> built_on;
    };
    /// What a computer's files and snapshots were made on top of.
    struct Writer {
        /// By file.
        std::map<std::int64_t, Seen> files;
        /// By how many files they hold.
        std::map<std::int64_t, Snapshot> snapshots;
    };
    using Found = std::map<std::string, Writer>;
    /// ``found`` into what ``up_to`` answers.
    void take(Found& found);

    SyncStore& store_;
    mutable std::mutex mu_;
    Found writers_;
};

class Gate {
public:
    /// ``vouches`` may be null: no file is then let in on another's word.
    explicit Gate(Members members, Vouches* vouches = nullptr) : members_(std::move(members)), vouches_(vouches) {}

    [[nodiscard]] const Members& members() const noexcept { return members_; }

    /// How many of ``machine``'s change files count, from the first: by the
    /// list, or on another computer's word. A signage machine's count on no
    /// one's. Reads the vouches.
    [[nodiscard]] std::int64_t counted(std::string_view machine) const;
    /// Whether more of ``machine``'s would, were ``file`` made on top of
    /// ``count`` of them.
    [[nodiscard]] bool would_raise(const FileId& file, std::string_view machine, std::int64_t count) const;
    /// Whether ``machine``'s change file ``sequence`` is one of them.
    [[nodiscard]] bool may_count(std::string_view machine, std::int64_t sequence) const;

    /// The change file ``file`` (``file_bytes.hpp``), its writer known and its
    /// signature that writer's. It does not say whether the file counts
    /// (``admit_change_file``). It reads nothing but ``text`` and this gate's copy
    /// of the member list, so it may run on another thread (a large file takes a
    /// while to parse and verify). Throws ``NotYet``, ``DamagedFile`` or ``RefusedFile``, or
    /// ``std::runtime_error`` for a file no computer would write.
    [[nodiscard]] ReadChangeFile changes(const FileId& file, std::string_view text) const;
    /// Throws ``NotYet`` unless ``machine``'s change file ``sequence`` counts
    /// (``may_count``). Reads the vouches: the thread that owns them only.
    void admit_change_file(std::string_view machine, std::int64_t sequence) const;
    /// The label of the snapshot ``name`` (``snapshot_file.hpp``) from its index:
    /// its writer may write snapshots, and each count in it is that computer's
    /// word. It may run on another thread. Throws ``NotYet``, ``DamagedFile`` or
    /// ``RefusedFile``, or ``std::runtime_error`` for one no computer would
    /// write. For letting one in: a kept one is refused too once its writer may
    /// not write.
    [[nodiscard]] SnapshotLabel snapshot_label(const SnapshotName& name, std::string_view text) const;
    /// Whether the snapshot whose index says ``label`` may be joined now: its
    /// writer may write snapshots, and every file in it counts (``may_count``). A
    /// computer that joined another would hold files the others do not, and what
    /// it writes next would make them count everywhere. Reads the vouches: the
    /// thread that owns them only.
    [[nodiscard]] bool may_join(const SnapshotLabel& label) const;
    /// ``machine``'s shared log entry ``sequence``, checked. Throws
    /// ``NotYet`` while its writer is not known here, or
    /// ``std::runtime_error`` saying why it is refused.
    void log_entry(std::string_view machine, std::int64_t sequence, std::string_view text) const;
    /// A locked admin key is let in when it is the admin key's own, and that
    /// key signed it. Throws ``NotYet`` while the list that names the admin
    /// key is not here.
    void admin_key(std::string_view fingerprint, std::string_view text) const;

private:
    /// The key of ``machine``, on the list, off it, or never let on it. Throws
    /// ``NotYet``, for ``what``, while none is known here.
    [[nodiscard]] const crypto::PublicKey& writer(std::string_view machine, std::string_view what) const;

    Members members_;
    Vouches* vouches_;
};

/// The gate for member list entries, and where they are stored: it goes by the
/// entries in the store alone, never by the list they come to, so any number may be
/// taken one after the other.
class EntryGate {
public:
    /// ``machine``: the machine id of this computer in the library. Throws
    /// ``StoreUnreadable``.
    EntryGate(SyncStore& store, std::string library, std::string_view machine);
    ~EntryGate();
    EntryGate(const EntryGate&) = delete;
    EntryGate& operator=(const EntryGate&) = delete;
    EntryGate(EntryGate&&) = delete;
    EntryGate& operator=(EntryGate&&) = delete;

    /// Checks ``text``, asked for as the entry named ``digest``. Throws ``NotYet``
    /// where it rests on one not here, or ``std::runtime_error`` saying why it is
    /// refused.
    void check(std::string_view digest, std::string_view text);
    /// Stores the entry checked last, in the place of a damaged one if that is here.
    /// Throws ``AlreadyThere`` where it is here whole.
    void keep();

private:
    struct State;
    SyncStore& store_;
    std::string library_;
    std::unique_ptr<State> state_;
};

}  // namespace seventhslide::sync
