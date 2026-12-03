#pragma once

// Syncs one library with the other computers that have it, through a
// SyncStore.
//
// A sync applies what the others sent, then sends what changed here:
//
//   - **Applying.** Each other computer's files are applied in order, and a
//     file only once every file it was made on top of (its ``seen``) is
//     applied, so a change never arrives before one it builds on. A file is
//     applied in one transaction, with the record of having applied it.
//     Its deletes are applied last, what belongs to what is deleted before
//     it: what the file moved out of it stays.
//   - **Sending.** Each record marked in the outbox is compared with its
//     shared copy (``sync_bookkeeping.hpp``); the fields that differ are the
//     change. They go in change files of at most ``k_change_file_bytes``
//     each, or of one record alone, the deletes after everything else,
//     written to the store (and to the disk) before the bookkeeping is
//     committed: if a write fails nothing is lost, and the changes go in the
//     next file. A record deleted while they go stays marked, and goes in the
//     next sync, after what was moved out of it (an output goes in this one:
//     the outputs are marked together). A record too large to sync
//     (``db::k_largest_record``, or a change that would make a file past
//     ``k_largest_store_file``) stays here, marked, as media over the size
//     limit does (below), and is reported (``SyncResult::too_large``). So
//     does any record naming one never shared, or naming one kept so: the
//     others would wait for a record that never comes.
//   - **Catching up** from a snapshot (below) writes the library in one
//     transaction: half a snapshot is never left applied. It is rare (a
//     computer away past what its peers kept).
//
// The window edits the library on a connection of its own, and an edit
// waits for this one's write lock (``db::k_busy_timeout_ms``, then fails).
// So the lock is held only to write, never to read, sign or write files:
// a change file is made from a read (``db::ReadTransaction``, which no edit
// waits for), written to the store, then recorded in a transaction of its
// own, one file at a time; a record edited after it was read stays marked,
// for the next file. A snapshot is read the same way. Catching up is worked
// out from a read and written in one transaction, of what differs only. If
// the window edited meanwhile it is worked out again from a new read, and
// only after a few such edits under the lock. Joining writes
// the whole library in one, before the library can be opened.
//
// Neither holds a whole snapshot: each reads it a part at a time. Joining
// writes the parts in order as it reads them; one gone or damaged undoes
// what it wrote, and the next-newest is tried. Catching up reads the
// parts beside the shared copies, in the one order both are in, and keeps
// only where what differs is (a part, and a record in it) and what goes (by
// name); then it reads again just the parts holding what differs, each
// checked against its hash (one changed since throws, and nothing is kept).
// A record naming one of its own table that comes later (a folder's parent,
// about half of them, keys being random) waits, its document held, until its
// table is done. So memory is about a part, those waiting (folders and
// service items, small), a little for each record that differs, and what is
// unsent here.
//
// A file in the store that cannot be read was damaged here (the gate let in
// only whole files; a disk can still fail): it is set aside, and fetched
// again from a computer that has it whole. One from a newer SeventhSlide is
// kept (``NewerFormat``).
//
// A file that cannot be applied here (one from a newer SeventhSlide, one
// holding a field this library has not, one the database refuses for what it
// holds, one whose version counter is far past any here, ``k_counter_leap``)
// holds up only its writer's files: it and the ones after it wait, everyone
// else's are applied and what changed here is sent, and it is said
// (``SyncResult::not_applied``) and tried again at the next sync. A held
// change that cannot be applied stays held, and is said. A snapshot that
// cannot be caught up from is not, and is said, and the rest of the sync goes
// on, no snapshot written meanwhile; it is tried again at the next sync,
// unless it is one no computer can take (``UnusableSnapshot``: a version
// later than its counter, a counter far past any here, another library's, a
// record this schema refuses): that one is tried again only once a newer one
// comes, or the engine is made anew. Joining passes over such a one to the
// next-newest. A failure that is this computer's and not the file's (the
// database busy, full, read-only or failing) stops the sync, as before: it is
// not the file's to be held up for.
//
// A file of an earlier schema is applied without what this schema has not:
// the tables and fields dropped since. So are a snapshot's records and held
// changes, but one holding a table dropped since is not taken.
//
// Merging is field by field. An arriving change to a field takes it, unless:
//   - a change to that field with a later version is already applied here (it
//     wins on every computer alike);
//   - this computer changed the field too and has not sent it yet: it is sent
//     with a later version, so it wins everywhere when it arrives.
// A delete goes through only where no other computer changed the record, or
// anything pointing at it or belonging to it, since the deleting one last saw
// them (a delete carries what it saw). Otherwise the edit, or the use, wins:
// the record stays with everything that belongs to it, and is sent whole, so
// it comes back on every computer. One deleted here comes back here so, whole,
// when the change arrives before the delete is sent, which then is not. A
// folder's entries are deleted, and come back, with it. What named a record
// deleted reads without it, and names it again once it is back, as it was
// shared (``restore_naming``).
//
// Two computers may each move a folder into the other's, neither knowing of
// the other's move: merged, the folders go round in a circle, and no computer
// shows them or what is in them. A sync that finds such a cycle puts its
// folder with the smallest uid at the top (``open_folder_cycles``), as a
// change made here, sent and merged like any other: by version, a later move
// of it wins. Every computer with the same cycle picks the same folder, and
// putting one at the top makes no new cycle, so once they have each other's
// changes all of them come to the same folders.
//
// A change that needs a record not here yet (a service item before its
// service, or the song it names) is held, never written in part, and tried
// again after each file and at each sync. A delete made on top of a held
// change drops it.
//
// A song or Freeform document changed differently on two computers keeps
// both: the version that wins keeps the record, and the other
// becomes a copy beside it, "Amazing Grace (from Church PC)". One computer
// makes the copy, as a record it sends: the one whose change here wins over
// an arriving one it had not seen (it copies the arriving version), or the
// one whose sent change loses to such an arriving one (it copies its own).
// A field changed on both that is no reason for a copy (a song's playing
// key and capo, ``k_sync_latest_wins``) takes the later change, as in other
// tables; a copy is made only when another field differs too.
//
// A list of words (a service's or Freeform document's tags, a song's topics)
// changed on two computers at once keeps both changes: a change carries the
// list it started from, and the words each added are kept and those each
// removed go, in alphabetical order when two changes are combined.
//
// Now and then a computer writes a snapshot of the whole library as it was
// shared (``snapshot.hpp``): once ``snapshot_after`` change files have come
// since the newest one, and at once when there is none while change files
// were let go of (a computer joining then has nothing to start from). What
// is unsent here (a record too large to send, one the size limit keeps here)
// is left out of it, but for a Bible whose verses changed here and are not
// sent: they are read from the library, so it waits. It is read a record at a
// time and written a part at a time, its parts first and its index last, so a
// snapshot in the store is always whole; a part already there is only
// touched. A snapshot that cannot be written (the store, a record merged from
// others too large to go in one) is said (``SyncResult::snapshot_problem``)
// and not tried again until as many files have come once more. A computer
// joining starts from the newest snapshot and replays only the files after
// it. A computer joining a library it had before (its own files are in the
// store) gets back what it sent that the snapshot does not hold, and sends
// nothing until it has.
//
// The others' library is the newest snapshot: each count in it is stamped by
// the computer whose files it counts, checked where it came in (``Gate``).
// The engine keeps the stamp of the last file it applied of each computer
// (``db::SyncBookkeeping::applied_stamps``), from the file or the snapshot it
// caught up from, for a snapshot it writes to carry.
//
// A computer behind the newest snapshot whose next file is not here (old
// files go once every member has them: one away for long missed them)
// catches up from the snapshot instead (``sync(may_catch_up)``). First it
// sends what it has not sent, so its own changes are merged by the rules
// above like anyone's; then it takes the snapshot's records, each under the
// id it had here, keeping what is still unsent here on top (a file the size
// limit keeps here, and what names it); then it applies every file after the
// snapshot, its own just sent among them. What only the files it missed held
// is in the snapshot; what came after is in the files.
//
// A computer apart from the others (``housekeeping.hpp``) neither catches up
// nor merges: files it applied are gone from every store the others can
// reach. A sync then does nothing but say so (``SyncResult::apart``), and the
// computer takes the newest snapshot as it is, under a machine id new to the
// library (``refresh``): what it has not sent, and what it sent that the
// snapshot does not hold, go.
//
// So does a computer whose next file will never come because it refuses it:
// a file from a computer that is no member by the member list's rules now,
// which the editors took in when it was made. An editor holding such a file
// writes a snapshot straight away (``set_refused_by_others``), so no computer
// waits on one it will not take in. The snapshot is the editor's word for what
// the library holds, trusted as anything else it writes; the refused computer
// still writes nothing that counts.
//
// Media files go with the records that own them (``db::k_sync_files``), by
// name, as a name never changes and means the same bytes everywhere. A change
// file declares the files its changes bring, each with its size and
// fingerprint (``ChangeFile::media``), and every declaration that reaches a
// computer is kept (``sync_media``). Moving the bytes is the link's: it
// fetches a change file's media before putting the file in the store, so a
// picture never arrives before its bytes, and checks each against its
// declaration. A record deleted here takes its files from the disk with it.
// Pointing at a file counts as using it, as for any record: a picture deleted
// on one computer while another puts it in a service comes back. What points
// at what is read from the records themselves (``db::names_in``): a uid
// wherever it is, a file's name where a record may name one
// (``db::k_sync_file_names``); a song titled as a file is not using it.
//
// A library is complete when every file its records own is on the disk
// (``missing_media``, each with its declaration, for the link to fetch it by):
// until then it is not ready to use.
//
// The size limit (``set_size_limit``, from the member list) takes the files
// the library's records own in the order they were first declared (the
// version of the change that did), each as long as it fits: the same files on
// every computer. One that does not fit is not fetched (``missing_media``
// leaves it out), and one made here is not sent: its record, and any record
// naming it, stay here, marked, until there is room (``media_use``). A
// theme's background goes with its output, which is never held back: it is
// declared, and fetched by the others if it fits.
//
// Every file the engine writes is signed with this computer's key
// (``envelope.hpp``), and every file it reads has its signature checked.
// Whether the signer is a member who may write such a file is checked once,
// by the ``Gate``, before the link puts the file in the store.
//
// Seam: Qt Core (QCryptographicHash, for fingerprints) and Qt SQL via
// Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/sync/change_file.hpp"
#include "seventhslide/sync/change_notes.hpp"
#include "seventhslide/sync/changed.hpp"
#include "seventhslide/sync/housekeeping.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/media_pieces.hpp"
#include "seventhslide/sync/snapshot.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace seventhslide::sync {

/// Change files that come before a snapshot is due: replaying this many is
/// quick, and a snapshot is a whole library to read through (its parts that
/// did not change are not sent again).
inline constexpr std::int64_t k_snapshot_after = 200;

/// The most a change file of several records holds, as written: what changed
/// at once (a library put online, a Bible imported with others) goes in as
/// many files as it takes, each small enough to pass on and to apply without
/// much memory. A record that would take a file past this starts the next,
/// and one larger than this (a Bible) has a file of its own. One larger than
/// ``db::k_largest_record`` is not sent.
inline constexpr std::size_t k_change_file_bytes = 4 * 1024 * 1024;

/// A record marked here too large to send (``db::k_largest_record``).
struct TooLarge {
    std::string table;
    std::string key;
    /// What the record is called, from its document; empty for none.
    std::string title;
    /// Its document's bytes, as JSON; for one whose change would make a file
    /// past ``k_largest_store_file``, the change's.
    std::int64_t bytes = 0;

    friend bool operator==(const TooLarge&, const TooLarge&) = default;
};

/// The size limit's account of a library's media.
struct MediaUse {
    /// The limit, in bytes; 0 for none.
    std::int64_t limit = 0;
    /// What the files that fit use: each file records here own, in the order
    /// they were first declared, as long as it fits.
    std::int64_t used = 0;
    /// A file records here own that does not fit.
    struct Over {
        std::string path;
        std::int64_t size = 0;
        /// What the library calls it ("Easter video.mp4").
        std::string title;
        /// Made here and not sent: it stays on this computer.
        bool here = false;
    };
    std::vector<Over> over;
};

/// Something a sync could not apply.
struct NotApplied {
    /// The computer whose change file it is, and the file's number; empty
    /// and 0 for a held change or a snapshot.
    std::string machine;
    std::int64_t file = 0;
    /// Why, in words for people, naming no computer: for a change file, what
    /// is wrong with it; otherwise what it is too, and whether it is tried
    /// again.
    std::string why;
    /// What threw, for the log, as it may be shown (another computer may
    /// have chosen some of it).
    std::string detail;

    friend bool operator==(const NotApplied&, const NotApplied&) = default;
};

/// The most a sync says it could not apply (``SyncResult::not_applied``).
inline constexpr std::size_t k_most_not_applied = 20;

struct SyncResult {
    /// Change files applied from other computers.
    int files_applied = 0;
    /// Files that wait for one they were made on top of, not here yet.
    int files_waiting = 0;
    /// The computers whose change files those wait for: the next file each
    /// needs from them is not in the store. While it is on its way, for a
    /// moment; for good when this computer does not let it in (its writer
    /// is no member by the member list's rules now), until an editor that
    /// applied it writes a snapshot holding it (``set_refused_by_others``).
    std::set<std::string> waiting_on;
    /// Changes in the file this sync sent; 0 when there was nothing to send.
    int changes_sent = 0;
    /// "table key" of each change from another computer still waiting, after
    /// this sync, for what it needs: a record it cannot be without (its
    /// service, its folder), or one it points at (its song).
    std::vector<std::string> held;
    /// Whether this sync wrote a snapshot.
    bool snapshot_written = false;
    /// Media files records here own that are not on the disk, after this sync
    /// (``missing_media``).
    std::vector<db::MediaDigest> media_missing;
    /// The records changes from other computers were applied to (at least
    /// those): what a window showing this library reads again.
    Changed changed;
    /// The media against the size limit, after this sync.
    MediaUse media;
    /// Whether this sync caught up from a snapshot (above).
    bool caught_up = false;
    /// Whether this computer is apart from the others (above): the sync did
    /// nothing else, and the library is to be taken afresh (``refresh``).
    bool apart = false;
    /// What each change it sent did, for the shared log (``change_notes``).
    std::vector<SentRecord> sent;
    /// The records this sync did not send as too large. Each stays here,
    /// marked, and snapshots leave it out, as the others had it last, until
    /// it is smaller or gone. Found too while it sends nothing, waiting to
    /// have back what it sent before it joined again.
    std::vector<TooLarge> too_large;
    /// The records kept here, marked, with one of those: each names one never
    /// shared, or one kept so. Table and key.
    std::vector<std::pair<std::string, std::string>> kept_with_too_large;
    /// Why no snapshot is written while one is due, in words: the store could
    /// not write it, a record is too large to go in one, or a Bible too large
    /// to send changed here. Empty when none is due or it was written. The
    /// sync's other work is done all the same.
    std::string snapshot_problem;
    /// What this sync could not apply, the first ``k_most_not_applied``: a
    /// change file (its writer's later files wait behind it), a held change
    /// (it stays held), the snapshot to catch up from (what is here stands).
    /// Each is tried again. The sync's other work is done all the same.
    std::vector<NotApplied> not_applied;
    /// How many more it could not apply.
    std::size_t not_applied_more = 0;
};

class SyncEngine {
public:
    /// ``media`` is the library's media folder (``library::media_root``);
    /// ``me`` this computer: its id, its name for people, and the key that
    /// signs what it writes.
    SyncEngine(db::Database& db, SyncStore& store, std::filesystem::path media, Identity me);
    /// Where the pieces' hashes of the files declared here are kept, for
    /// the link to send them by (``PieceHashes``); none by default.
    void set_piece_hashes(std::filesystem::path folder) { pieces_ = PieceHashes(std::move(folder)); }

    /// Mark every record here to be sent: a library put online for the first
    /// time.
    void share_everything();

    /// Make this library, new and empty, the other computers' library
    /// ``library_uid``, from what the store here holds of it: it takes that
    /// uid and the newest snapshot's records, and the next sync brings the
    /// rest. One no computer can take (``UnusableSnapshot``) is passed over
    /// for the next-newest, and stays. Throws ``std::logic_error`` when the
    /// library holds anything already, and ``std::runtime_error`` (the
    /// library left as it was) when a snapshot came from a newer SeventhSlide,
    /// or when none can be taken whole and the change files one holds are not
    /// all here.
    void join(std::string_view library_uid);

    /// Apply what the other computers sent, then send what changed here, then
    /// write a snapshot when one is due. First, with ``may_catch_up``, catch
    /// up from the newest snapshot when this computer is behind it and a file
    /// it needs is not here (above): the link has nothing more on its way.
    /// Nothing at all while it is apart from the others, by what is known of
    /// what they applied (``heard``, ``sync::apart``), or the library sends
    /// under another of this computer's machine ids (``taken_as_another``):
    /// the result says so. A file or snapshot that cannot be applied is said
    /// (``SyncResult::not_applied``). Throws ``std::runtime_error`` (the
    /// database left as it was by the step that failed) when the store
    /// cannot be read or written.
    SyncResult sync(bool may_catch_up = true, const std::map<std::string, Progress>& heard = {});

    /// Take snapshot ``newest`` as this library, as a computer that never
    /// wrote here (above): what is unsent here, and what this computer sent
    /// that the snapshot does not hold, go, and the files after the snapshot
    /// come next. From then on the library sends under ``machine``, an id new
    /// to it, having sent nothing: an engine as that id syncs it, and one as
    /// any other does nothing (``taken_as_another``). The media files on the
    /// disk stay as they are, unchecked: a file's name is opaque and never
    /// written again, so one here is the one the snapshot means. False, doing
    /// nothing, when the snapshot turned out damaged (set aside, to be fetched
    /// again). ``before_commit`` runs once it is all worked out and written,
    /// before it is committed: the move on the member list, written only
    /// once the snapshot can be taken. Throws ``std::runtime_error``, the
    /// library unchanged, when it belongs to another library, holds a record
    /// this library cannot take, has a version counter far past any here
    /// (``k_counter_leap``), ``before_commit`` throws, or the commit fails.
    /// A move written by then stays: the library, sending under another id
    /// than the one moved to (``taken_as_another``), is taken again, with no
    /// move again.
    bool refresh(std::string_view machine, const SnapshotName& newest,
                 const std::function<void()>& before_commit = {});
    /// The newest snapshot in the store (``older``): the others' library.
    [[nodiscard]] std::optional<SnapshotName> newest_snapshot();
    /// The machine id this library here sends under
    /// (``db::SyncBookkeeping::sender``); none before it first synced.
    [[nodiscard]] std::optional<std::string> sends_as() { return book_.sender(); }
    /// Whether this library here sends under another of this computer's
    /// machine ids than this engine's (``refresh``): the engine syncs it not
    /// (``SyncResult::apart``), and it is to be taken afresh.
    [[nodiscard]] bool taken_as_another();

    /// Write a snapshot of this library now. False, writing nothing, when
    /// what this computer sent before joining again is not back yet, a
    /// Bible's verses changed here are not sent yet, or a snapshot in the
    /// store holds as many change files already. Throws
    /// ``std::runtime_error`` when the store cannot write it (its parts
    /// written so far go once old, ``housekeeping.hpp``), or a record is too
    /// large to go in it (named).
    bool snapshot();

    /// The media files records here own that are not on the disk, each as
    /// declared by the change that brought it, for the link to fetch and
    /// check it by: none when the library is complete. One lost on the
    /// computer that registered it before it was ever sent has no
    /// declaration (an empty ``root``); no computer can supply it. ``use`` is
    /// the account of the media (``media_use``).
    [[nodiscard]] std::vector<db::MediaDigest> missing_media(const MediaUse& use);

    /// The library's media against the size limit (above).
    [[nodiscard]] MediaUse media_use();
    /// The bytes of media the library may hold (``Members::size_limit``); 0
    /// for no limit.
    void set_size_limit(std::int64_t bytes) { size_limit_ = bytes; }

    /// This computer has never been an editor of the library: it takes in
    /// what they write and writes nothing of its own, neither change file nor
    /// snapshot, as no other computer would take them from it. What the merge
    /// rules kept here, the computers that kept it send.
    void set_holds_only(bool holds_only) { holds_only_ = holds_only; }
    /// Only an editor writes snapshots: no computer takes one from a viewer. A
    /// viewer that was an editor still writes change files, so edits it made
    /// are not lost: they count if it is made an editor again.
    void set_writes_snapshots(bool writes) { writes_snapshots_ = writes; }
    /// Change files that come before a snapshot is due (``k_snapshot_after``);
    /// 0 for never, not even when there is none.
    void set_snapshot_after(std::int64_t files) { snapshot_after_ = files; }
    /// Change files applied here that another computer would not let in now,
    /// by computer, up to the last of them: their writer is no member by the
    /// member list's rules now (a join that counted when it was made, and
    /// does not under a later SeventhSlide's), so the others refuse them, and
    /// every file made on top of them would wait there for good. A snapshot
    /// holding them is written as soon as the newest does not (an editor's
    /// only): the others catch up from it, taking them on this computer's
    /// word, as they take anything else it writes.
    void set_refused_by_others(std::map<std::string, std::int64_t> files)
    {
        refused_by_others_ = std::move(files);
    }
    /// Write that snapshot now, if it is due (``sync`` does, at its end):
    /// whether it wrote one.
    bool snapshot_refused();
    /// Whether another computer's change file counts now, as the gate decides
    /// it (``Gate::may_count``): one that does not, past what the member list
    /// keeps of a computer off it (one that moved: ``MemberLog::move``), is
    /// neither applied here nor counted toward a snapshot due, so what a
    /// computer left behind never comes back by a snapshot holding it. None:
    /// every one counts.
    void set_counts(std::function<bool(const std::string& machine, std::int64_t sequence)> counts)
    {
        counts_ = std::move(counts);
    }
    /// What this computer is called in the files it writes from now on.
    void set_computer_name(std::string name) { computer_ = std::move(name); }
    /// The size the snapshots it writes are cut into parts at
    /// (``k_snapshot_part_bytes``): smaller in tests, so a small library is
    /// in several parts.
    void set_part_bytes(std::int64_t bytes) { part_bytes_ = bytes; }

private:
    /// The file a change came in.
    struct Origin {
        db::SyncVersion version;
        std::int64_t sequence = 0;
        /// The file's ``seen``; empty for a held change.
        std::map<std::string, std::int64_t> seen;
        /// The uids of the records the file deletes that stay here: a
        /// reference to one the file sets to null keeps it.
        std::set<std::string> kept;
        /// The name of the computer that sent it, for people.
        std::string computer;

        /// Whether the file was made on top of ``machine``'s file ``sequence``.
        [[nodiscard]] bool saw(const std::string& machine, std::int64_t number) const;
    };

    using RecordName = std::pair<std::string, std::string>;

    void apply_incoming(SyncResult& result);
    /// The records ``file`` deletes that stay: each one something here points
    /// at, or that belongs to it, which the deleting computer had not seen
    /// (changed, new, or changed here and not sent), and with any of them
    /// what it belongs to and what belongs to it.
    [[nodiscard]] std::set<RecordName> deletes_kept(const ChangeFile& file);
    /// Keep a record another computer deleted: the shared copy takes the
    /// delete, and the record is sent whole, to come back everywhere.
    void keep(const Change& change, const Origin& origin);
    /// The entries of ``folders``'s record ``folder`` deleted with it, as it
    /// was: their shared copies take the delete ``version``. Their keys.
    std::vector<std::string> delete_entries(const std::string& folders, const std::string& folder,
                                            const db::SyncVersion& version);
    /// ``table``'s record ``key`` is shared as deleted now: not one only
    /// deleted here, which a change may bring back.
    void shared_as_deleted(std::string_view table, std::string_view key);
    /// Write each record not marked here that names one of ``returned_``, here
    /// or as it was shared, and is not as it was shared, as it was: it took
    /// the record without the reference (``RecordWriter``) while that was
    /// deleted, or the others do, and here its JSON names it again by the id
    /// it came back under.
    void restore_naming();
    /// A version of a record that another replaced, kept as a copy beside it.
    struct Copy {
        nlohmann::json document;
        /// The version of the change that made it.
        db::SyncVersion of;
        /// The computer it came from, for its name.
        std::string computer;
    };
    /// Add ``copy`` of ``table``'s record ``key``. Its uid comes from the
    /// record and the version, so the same version copied twice (by a
    /// computer that joins again, replaying what it did) is one copy.
    void add_copy(const std::string& table, const std::string& key, Copy copy);
    void apply_file(const ChangeFile& file);
    /// Apply one change. False when it needs a record that is not here: then
    /// nothing was written, and the change is the caller's to hold.
    bool apply_change(const Change& change, const Origin& origin);
    /// Try the held changes again until none more can be applied: every one,
    /// or with ``arrived`` only those naming a record in it (``db::names_in``),
    /// as a held change waits for a record that is not here. What comes
    /// meanwhile joins ``arrived``, returned. One that throws stays held, and
    /// is said (``not_applied``). With ``file``, only what came in that file.
    std::set<std::string> retry_held(std::optional<std::set<std::string>> arrived = std::nullopt,
                                     const Origin* file = nullptr);
    /// Say ``what`` was not applied, once in a sync.
    void not_applied(NotApplied what);
    /// Put one folder of each cycle of folders here at the top (above), as a
    /// change made here, also in ``result.changed``. None where this computer
    /// writes no change that counts everywhere (a viewer, one that holds
    /// only), nor while it lacks some of what the others have: a file waits,
    /// its own files are not all back after it joined again, or it is behind
    /// the newest snapshot. The order of what is at the top is left as it is.
    void open_folder_cycles(SyncResult& result);
    void send_changes(SyncResult& result);
    /// Every record marked, parents first: the mark for all outputs is each
    /// one here and each one shared (one deleted here is no longer listed).
    [[nodiscard]] std::vector<RecordName> marked_now();
    /// Every media file a record here owns, as paths under the media folder,
    /// sorted.
    [[nodiscard]] std::vector<std::string> files_owned();
    /// The media files records here own, and every file's declaration, read
    /// once for what asks about them all.
    struct MediaHere {
        std::vector<std::string> owned;
        std::map<std::string, db::MediaDigest> declared;
    };
    [[nodiscard]] MediaHere media_here();
    [[nodiscard]] MediaUse media_use(const MediaHere& here);
    [[nodiscard]] std::vector<db::MediaDigest> missing_media(const MediaUse& use, const MediaHere& here);
    /// The records marked here that the size limit keeps here: one owning a
    /// file made here that does not fit, or naming one (a folder's entry, a
    /// service item). Never an output.
    [[nodiscard]] std::set<RecordName> held_back(const MediaUse& use);
    /// Of ``records``, those of ``records[from]``'s table from there on with
    /// something to send that name a record in ``unsent`` (by key: kept here
    /// and never shared, so the others would wait for it), or a record of
    /// theirs that does. Each of them never shared is added to it, and so is
    /// each too large to send that was never shared. Read before any of them
    /// is sent, for a table whose records name each other. ``measured``
    /// gains the size of each document it dumps, as read now.
    [[nodiscard]] std::set<RecordName> waiting_ahead(const std::vector<RecordName>& records,
                                                     std::size_t from, const std::set<RecordName>& held,
                                                     std::set<std::string>& unsent,
                                                     std::map<RecordName, std::size_t>& measured);
    /// What the library calls media file ``path``.
    [[nodiscard]] std::string title_of(const std::string& path);
    /// The files ``table``'s record ``key``, holding ``current``, owns that
    /// its shared copy did not: what a change to it brings.
    [[nodiscard]] std::vector<std::string> new_files(const std::string& table,
                                                     const std::string& key,
                                                     const nlohmann::json& current);
    /// The digest of each file the marked records bring that is on the disk,
    /// read from it, by path.
    [[nodiscard]] std::map<std::string, db::MediaDigest> read_new_digests(
        const std::set<RecordName>& held);
    /// Remove from the disk each file a record here no longer owns, of those
    /// ``apply_change`` let go: once what let go of it is committed.
    void remove_unowned();
    /// The records deleted here and not yet sent, which an arriving change may
    /// use (``bring_back_used``).
    void find_deleted_here();
    /// Bring back each record deleted here and not yet sent that ``change``'s
    /// record names (``db::names_in``), with those deleted with it that are
    /// tied to it: using counts as editing, which wins over a delete. A Bible
    /// cannot be rebuilt here (its shared copy keeps only a fingerprint of its
    /// verses): the computer that used it keeps it and sends it whole.
    /// Changing one is using it too. Its entries come back with a folder. With
    /// ``returned``, ``change`` was just written as a record not here: what
    /// was deleted here and names it, or belongs to it, comes back with it.
    void bring_back_used(const Change& change, bool returned = false);
    /// Write snapshot ``name``'s records, versions, held changes and media
    /// into this library, new and empty, a part at a time. Throws
    /// ``UnusableSnapshot`` for a record this library cannot take, and,
    /// once the index is set aside, ``std::runtime_error`` for a part gone or
    /// not as the index names it. What it wrote is the caller's to undo.
    void restore(const SnapshotName& name, const SnapshotIndex& index);
    /// Whether a snapshot is due (above), given the newest in the store.
    [[nodiscard]] bool snapshot_due(const std::optional<SnapshotName>& newest);
    /// ``machine``'s change file ``n``, read whole and checked to be where it
    /// belongs. One that cannot be read was damaged here: it is set aside, to
    /// be fetched again, and nullopt. Throws ``NewerFormat`` for a newer
    /// SeventhSlide's, and ``std::runtime_error`` for one of another library.
    [[nodiscard]] std::optional<ChangeFile> read_change_file(const std::string& machine, std::int64_t n);
    /// Likewise the index of snapshot ``name``.
    [[nodiscard]] std::optional<SnapshotIndex> read_snapshot_index(const SnapshotName& name);
    /// Whether every change file ``index`` holds is here: what joining
    /// without it replays.
    [[nodiscard]] bool holds_files(const SnapshotIndex& index);
    /// Why no computer can take the snapshot of ``index`` here, by its index
    /// alone: it is of another library than ``library``, or counted far past
    /// any counter here (``k_counter_leap``). None when it may be taken.
    [[nodiscard]] std::optional<std::string> not_takeable(const SnapshotIndex& index, std::string_view library);
    /// The label of snapshot ``name``'s index, as ``read_snapshot_index``.
    [[nodiscard]] std::optional<SnapshotIndex> read_snapshot_label(const SnapshotName& name);
    /// The newest snapshot, when this computer is behind it for some
    /// computer's files and the next of them is not here, and it can read it.
    [[nodiscard]] std::optional<SnapshotName> behind();
    /// The label of snapshot ``name`` (the newest), read once; null when it
    /// cannot be read (set aside, to be fetched again).
    [[nodiscard]] const SnapshotIndex* newest_label(const SnapshotName& name);
    /// Whether the newest snapshot holds each of ``files``' change files.
    [[nodiscard]] bool newest_snapshot_holds(const std::map<std::string, std::int64_t>& files);
    /// Take the snapshot ``name`` as described above; the files it lets go
    /// of are left in ``unowned_`` until the files after it are applied.
    /// With ``afresh_as``, what is unsent here goes too, and the library
    /// sends as that machine id from then on, having sent nothing
    /// (``refresh``). False, doing nothing, when it turned out damaged (set
    /// aside), or a part changed after what it changes was worked out, or
    /// could not be read then (tried again at the next sync). Throws
    /// ``UnusableSnapshot`` for one no computer can take.
    /// ``before_commit`` runs last, in its transaction: what it throws
    /// undoes all of it.
    bool catch_up(const SnapshotName& name, SyncResult& result,
                  std::optional<std::string_view> afresh_as = std::nullopt,
                  const std::function<void()>& before_commit = {});
    /// ``snapshot()``, given how many change files the newest one holds.
    /// ``waits`` says why when a Bible too large to send keeps it from being
    /// written.
    bool write_snapshot(std::int64_t newest, std::string& waits);
    /// ``table``'s record ``key`` as it was shared, ``shared`` its shared
    /// copy's document: with its parts (a Bible's verses) read here, if they
    /// are still the ones shared. Nullopt when they are not, or it is not here.
    [[nodiscard]] std::optional<nlohmann::json> as_shared(const std::string& table, const std::string& key,
                                                         const nlohmann::json& shared);
    /// The change files in the store, all computers' together, as this sync
    /// found them.
    [[nodiscard]] std::int64_t files_in_store() const;

    db::Database& db_;
    db::SyncBookkeeping book_;
    SyncStore& store_;
    std::filesystem::path media_;
    PieceHashes pieces_{{}};
    crypto::SigningKey key_;
    std::string machine_;
    std::string computer_;
    std::int64_t snapshot_after_ = k_snapshot_after;
    std::int64_t part_bytes_ = k_snapshot_part_bytes;
    bool holds_only_ = false;
    bool writes_snapshots_ = true;
    std::int64_t size_limit_ = 0;
    std::map<std::string, std::int64_t> refused_by_others_;
    std::function<bool(const std::string&, std::int64_t)> counts_;
    /// The newest snapshot's label, read once for its name (``behind``).
    std::optional<SnapshotIndex> newest_label_;
    /// Whether this computer was apart from the others (``sync::apart``) by
    /// what it went by, read once for that.
    struct ApartKnown {
        SnapshotName newest;
        std::map<std::string, std::int64_t> gone;
        std::map<std::string, Progress> heard;
        /// The newest's writer's last change file here.
        std::int64_t writer_last = 0;
        bool apart = false;

        [[nodiscard]] bool same(const ApartKnown& o) const
        {
            return newest == o.newest && gone == o.gone && heard == o.heard && writer_last == o.writer_last;
        }
    };
    std::optional<ApartKnown> apart_known_;
    /// The last change file in the store from each computer that counts
    /// (``set_counts``), as this sync found them and sent one, or for a
    /// computer whose next file could not be applied, its last applied: how
    /// many there are, to know when a snapshot is due.
    std::map<std::string, std::int64_t> last_in_store_;
    /// How many change files were in the store when a snapshot last failed
    /// to be written: none is due again until ``snapshot_after_`` more have
    /// come, as it would most likely fail the same way.
    std::optional<std::int64_t> snapshot_failed_at_;
    /// Why the last snapshot due was not written (``SyncResult``).
    std::string snapshot_problem_;
    /// What the sync under way could not apply (``SyncResult::not_applied``).
    std::vector<NotApplied> not_applied_;
    std::size_t not_applied_more_ = 0;
    /// Each said this sync, said or counted once: computer, file, why.
    std::set<std::tuple<std::string, std::int64_t, std::string>> not_applied_said_;
    /// The last snapshot this engine found it could not take
    /// (``UnusableSnapshot``), and why: not tried again until a newer one is
    /// the one to catch up from.
    std::optional<std::pair<SnapshotName, NotApplied>> catch_up_failed_;
    /// The keys of the records added here since the file being applied began
    /// (``retry_held``).
    std::set<std::string> arrived_;
    /// The records deleted, here or everywhere, and back since, in the
    /// transaction under way (``restore_naming``), with the id each has here.
    std::map<RecordName, std::optional<std::int64_t>> returned_;
    /// Files records let go of in the transaction under way (``remove_unowned``).
    std::vector<std::string> unowned_;
    /// Records changes from others went into that the files applied do not
    /// name: held changes ``retry_held`` let through, and the copies a
    /// conflict keeps (``add_copy``). The next sync reports them.
    Changed changed_;
    /// A record deleted here and not yet sent, as the others last had it:
    /// its document, and the id it had here.
    struct DeletedHere {
        std::string table;
        std::string key;
        nlohmann::json document;
        std::optional<std::int64_t> id_here;
    };
    std::vector<DeletedHere> deleted_here_;

    /// The records marked here (not a table marked as a whole), whether each
    /// is here, whether its shared copy holds it, and what each names, kept
    /// through the files one sync applies: read once, then again only where
    /// what was applied since may have changed them. A file reads again
    /// records it may have changed; of the rest of what is marked, a delete
    /// lists the marks of a few tables.
    ///   - A record a change wrote, or marked, is read again. Only such a
    ///     change writes a shared copy.
    ///   - When one went, a foreign key may have deleted, or set to null, the
    ///     records pointing at it, and what named it by an id in JSON names
    ///     nothing there now: the tables pointing at its table list their
    ///     marks again (one query each), and the marks new among them, or
    ///     naming it, are read again, and so on for each of those that went.
    ///   - When one came back under an id it had, what still holds that id in
    ///     JSON names it again: every mark of those tables is read again. A
    ///     record new here takes an id never used (each table a record may
    ///     point at is ``AUTOINCREMENT``), so nothing named it before.
    ///   - All is read again after the window wrote.
    class MarkedHere {
    public:
        MarkedHere(db::Database& db, db::SyncBookkeeping& book) : db_(db), book_(book) {}

        /// Read everything again when next asked.
        void forget();
        /// ``table``'s record ``key`` was written, or marked.
        void changed(std::string_view table, std::string_view key);
        /// ``table``'s record ``key`` was deleted, or may have been.
        void went(std::string_view table, std::string_view key);
        /// ``table``'s record ``key`` was written under an id it had before.
        void came_back(std::string_view table, std::string_view key);
        /// Read again what may have changed since last asked. Run in the
        /// transaction the answers are used in.
        void refresh();

        /// Each marked record, by table and key.
        [[nodiscard]] auto records() const { return std::views::keys(marks_); }
        [[nodiscard]] bool marked(const RecordName& record) const { return marks_.contains(record); }
        /// Whether marked ``record`` is here.
        [[nodiscard]] bool here(const RecordName& record);
        /// Whether marked ``record``'s shared copy holds it, not a delete.
        [[nodiscard]] bool shared_live(const RecordName& record);
        /// The marked records whose record here names ``name``
        /// (``db::names_in``), leaving out the record's own key.
        [[nodiscard]] std::vector<RecordName> naming(const std::string& name);

    private:
        struct Mark {
            std::optional<bool> here;
            std::optional<bool> shared_live;
            /// What it names, once read; nothing when it is not here.
            std::optional<std::vector<std::string>> names;
        };
        /// The tables whose records point at one of ``tables``'s, and those
        /// pointing at those: a foreign key's action goes on from table to table.
        [[nodiscard]] static std::set<std::string> pointing_at(const std::set<std::string>& tables);
        /// Read ``table``'s marks again; every table's when empty.
        void read_marks(std::string_view table);
        /// Add ``table``'s marks not here yet, each also to ``added``. A mark
        /// goes only when sent, or by the window's write.
        void list_marks(std::string_view table, std::vector<RecordName>& added);
        /// Read ``record``'s mark again, if it is marked.
        void read_again(RecordName record);
        void add(RecordName record);
        void drop(std::map<RecordName, Mark>::iterator it);
        /// Read what every mark names, once.
        void read_all_names();
        /// Read what the mark at ``it`` names.
        void read_names(std::map<RecordName, Mark>::iterator it);

        db::Database& db_;
        db::SyncBookkeeping& book_;
        bool read_ = false;
        /// Whether every mark's names are read (the first ``naming``).
        bool names_read_ = false;
        std::int64_t data_version_ = 0;
        std::map<RecordName, Mark> marks_;
        std::map<std::string, std::set<RecordName>> named_;
        std::set<RecordName> changed_;
        std::set<RecordName> went_;
        std::set<std::string> came_back_;
    };
    MarkedHere marked_{db_, book_};
};

/// ``document`` with each of its parts (a Bible's verses) as a fingerprint:
/// the form a shared copy keeps, and compares by.
[[nodiscard]] nlohmann::json shared_form(std::string_view table, const nlohmann::json& document);

}  // namespace seventhslide::sync
