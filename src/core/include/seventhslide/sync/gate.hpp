#pragma once

// What a computer checks before putting another computer's file in its store:
// the signature is the writer's key, and the writer is a member. For a change
// file, the writer may also have written it: an editor always; a viewer or a
// removed computer up to the files the list keeps for it, or any later one
// another computer's file was made on top of (``Vouches``). That last makes
// every computer agree: one that took a file before hearing its writer was
// removed, and built on it, makes it count everywhere, so no computer waits
// for a file the others refused. A snapshot only an editor writes. A signage
// machine writes nothing: its change files are refused before any vouching,
// whoever built on them. So a
// removed laptop or a viewer cannot slip changes in through a church computer
// on the local network, and a viewer that holds the library for the others and
// faces the internet cannot write its contents even with its key in the wrong
// hands: what it passes on, the computers that wrote it signed.
//
// A change file carries its writer's stamp (``ChangeFile::stamp``), checked
// by the writer's key here.
//
// A file is read whole, and each record it names is of a table that syncs,
// keyed as that table's records are (``db::is_sync_key``): a file's name, a
// uid, never a path. Whether every field is one its table has here is left
// to the engine, which knows the library's schema: a file it cannot apply
// holds up only its writer's files, and is said (``SyncEngine::sync``). Of a
// file from a newer SeventhSlide only its label is read
// (``change_file_label``, ``snapshot_index_label``), and it is let in by that,
// to be kept and passed on: the engine says this computer is too old to apply
// it, and the computers that can read it whole did when they took it.
//
// A snapshot's index is let in when each count of a computer's change files
// in it is that computer's word: the stamp of the last file counted, by the
// key of a computer the list knows of, on it, off it or never let on it
// (``Members::key_of``; ``NotYet`` while none is known). Its
// writer may have let go of every file it counts, and so may every computer
// it reached: the stamps still say they were written. So every computer goes
// by the newest snapshot, catching up, being apart, letting old files go and
// joining alike. An editor can stamp any count of its own files, and so make
// its snapshot the newest: it then hides its own later files, which it could
// as well delete, and with the stamps it holds of the others' files it can
// put computers apart, or past files of the others they let go of. An editor
// is trusted with the library's content anyway.
//
// A snapshot's index is signed; its parts are not. A part is let in when it
// is what an index let in names, by its hash (``snapshot_part``), and is read
// whole too, but for one of a newer format, which its hash alone lets in.
//
// A member list entry is let in (``EntryGate``) by what it says and by the
// entries it names, and by nothing else that is or isn't here: a computer
// refuses for good only what every other would, and lacks for a while only
// what whoever has the entry has too. So any two computers come to have the
// same entries. It is let in when it is genuine: signed by the computer it is
// from and by whoever else it says signs it, in the one form
// (``seal_entry``); of the size, and naming as many, as an honest one does; a
// computer's first by the key it gives, whose machine id is worked out from
// it, an invite it proves it holds or an id it leaves; any later by the key of
// the one before, which it names. And when every entry it names is here
// (``NotYet``): so a store has all that the entries in it rest on. The
// founding is let in first, when this computer's own invite names it
// (``Invite::founding``), or again after it was lost, when an entry here or
// its damaged file does. Whether an entry counts is the list's to say (``member_list``), the
// same on every computer: other computers may have counted what does not, and
// what they wrote since rests on it.
//
// A shared log entry (``shared_log.hpp``) is let in when its writer signed
// it and is an editor on the list now, under that machine id or another it
// joined again under: a viewer says nothing there, as it writes nothing
// else.
//
// The link asks the gate for every file it is offered, member list entries
// first (they may change who the others are), then locked admin keys,
// change files, snapshots' indexes and their parts. ``NotYet`` says a file
// may be let in later: once this computer knows its writer, or a file built
// on it.
//
// Reading a large file through is the cost, and it needs only the list: a
// gate on a copy of it may check files on another thread
// (``read_change_file``, ``snapshot``), with no ``Vouches``. Whether a change
// file counts on another's word (``admit_change_file``) reads the store, and
// is asked where the ``Vouches`` live.
//
// Seam: the sync engine's file formats and the member list.

#include "seventhslide/sync/change_file.hpp"
#include "seventhslide/sync/file_bytes.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/snapshot.hpp"
#include "seventhslide/sync/snapshot_file.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::sync {

struct Envelope;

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
/// Reading is ``refresh``'s alone, each file's label once, and may take a
/// while (a store holds many files): it runs off the window's thread, so a
/// gate asking ``up_to`` on any thread reads nothing.
///
/// A refresh forgets what the store let go of since, so that a count is the same
/// before and after a start of the app.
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

    /// Forgets what the store let go of: for one that is told of every file by
    /// ``add``. On any thread; it does not throw.
    void forget();
    /// Read the files stored since the last refresh, and forget those let go of.
    /// On any thread, one at a time; it does not throw.
    void refresh();
    /// Read the one change file, or snapshot, just stored: what ``refresh``
    /// would find, without listing the whole store. Like ``refresh``, safe on
    /// any thread and never throws.
    void stored(std::string_view machine, std::int64_t sequence);
    void stored(const SnapshotName& name);

    /// By ``list``, as of the last refresh; 0 when none was.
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
    /// What the files not read yet vouch for, into ``found``.
    void read_new(Found& found);
    /// What change file ``sequence`` of ``machine``, or snapshot ``name``,
    /// vouches for, into ``found``, unless it was read already.
    void read_change(const std::string& machine, std::int64_t sequence, Found& found);
    void read_snapshot(const SnapshotName& name, Found& found);
    /// ``found`` into what ``up_to`` answers.
    void take(Found& found);
    /// Under ``refreshing_``: the files the store let go of, and the snapshots not
    /// there, out of it; none while the store cannot say.
    void forget_gone();

    SyncStore& store_;
    /// One refresh at a time; it alone touches ``read_`` and
    /// ``read_snapshots_``.
    std::mutex refreshing_;
    std::set<std::pair<std::string, std::int64_t>> read_;
    std::set<std::pair<std::string, std::int64_t>> read_snapshots_;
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

    /// ``machine``'s change file ``sequence``, read and checked (of a newer
    /// SeventhSlide's, its label). Throws ``NotYet``, or
    /// ``std::runtime_error`` saying why it is refused. ``read_change_file``
    /// then ``admit_change_file``.
    [[nodiscard]] ChangeFile change_file(std::string_view machine, std::int64_t sequence,
                                         std::string_view text) const;
    /// Every check of ``change_file`` but whether the file counts yet: the
    /// signature, the writer, the library and the name. It reads nothing but
    /// ``text`` and this gate's copy of the member list, so it may run on
    /// another thread (a large file takes a while to parse and verify).
    [[nodiscard]] ChangeFile read_change_file(std::string_view machine, std::int64_t sequence,
                                              std::string_view text) const;
    /// The change file ``file`` (``file_bytes.hpp``), its writer known and its
    /// signature that writer's. As ``read_change_file``, it does not say
    /// whether the file counts, and may run on another thread. Throws
    /// ``NotYet``, ``DamagedFile`` or ``RefusedFile``, or
    /// ``std::runtime_error`` for a file no computer would write.
    [[nodiscard]] ReadChangeFile changes(const FileId& file, std::string_view text) const;
    /// Throws ``NotYet`` unless ``machine``'s change file ``sequence`` counts
    /// (``may_count``). Reads the vouches: the thread that owns them only.
    void admit_change_file(std::string_view machine, std::int64_t sequence) const;
    /// Likewise a snapshot's index. It reads only ``text`` and the member
    /// list, so it may run on another thread.
    [[nodiscard]] SnapshotIndex snapshot(const SnapshotName& name, std::string_view text) const;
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
    /// The part ``sha256`` of a snapshot let in, from ``text``: refused, with
    /// ``std::runtime_error``, unless it is that part and, of this format, a
    /// part whole. On any thread.
    static void snapshot_part(std::string_view sha256, std::string_view text);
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
    /// Refuse ``what`` unless ``machine`` is known here and signed it.
    void check_writer(const Envelope& envelope, std::string_view machine,
                      std::string_view what) const;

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
