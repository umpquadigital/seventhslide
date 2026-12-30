#pragma once

// The sync of one library, in its order. Whatever step a crash, a full disk or a
// commit that fails cuts it off at, the next sync goes on from what is on the
// disk, and nothing is lost, sent twice or given a number twice.
//
//   1. What is here is read: the member list, and what the files and snapshots
//      in the store say of themselves.
//   2. A library that was joined and holds nothing yet is made of the first of
//      them.
//   3. What this computer is to do by the list (``owed_by``): nothing, once it
//      is off it; go on under another machine id; or build its library anew.
//      One that was an editor and is not now drops what it did not send.
//   4. Its own files that are stored and not folded in are.
//   5. What its user did goes in a file.
//   6. What came from the others is folded in, in batches: the snapshots
//      together first, then the change files, what was sent in one go together.
//      What its user did meanwhile goes before each. So the app's own writes
//      wait for no more than one batch.
//   7. Media files that no record owns any more are taken off the disk.
//   8. An editor writes a snapshot when one is due, and the store lets go of
//      files it needs no more (``letting_go.hpp``).
//
// The first join, a move to another id and a library built anew each start over
// at 1, by what is there then.
//
// **When a snapshot is due.** When this library holds ``SyncWith::snapshot_after``
// files that the snapshots here that may be joined do not; when it holds one that
// is nowhere here, by itself or in one of those; or when a computer waits for one
// that its library holds and those do not (``Heard::waits``).
//
// **What waits.** A computer that lacks files no computer connected can give says
// which (``Outcome::waits``). An editor whose library holds them answers with a
// snapshot, whether or not the two are ever connected: whoever hears of it says it
// on. Once that is here, the same wait calls for no other.
//
// Seam: the store, the member list, the media folder; Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/sync/change_notes.hpp"
#include "seventhslide/sync/changed.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/letting_go.hpp"
#include "seventhslide/sync/media_pieces.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::sync {

/// What this computer heard over its connections, when a sync starts.
struct Heard {
    /// A computer is connected that has said what it has, and none that is
    /// connected has a member list entry, change file or snapshot to give that is
    /// not here.
    bool settled = false;
    /// For each computer some of whose files another one waits for, the last it
    /// needs.
    FileCounts waits;
    /// For each computer, the most files of it that one connected has only in a
    /// snapshot, or let go of.
    FileCounts let_go;
    /// By machine id, what each member said its library holds, and when.
    std::map<std::string, Progress> members;
    /// By machine id, how many files of each computer that one has in any way: in
    /// its library, as files or in a snapshot, or let go of. Of a library put back
    /// from an older copy it may be all that says which numbers were given. What
    /// those connected now say is enough: a sync keeps what it needs of it.
    std::map<std::string, FileCounts> has;
    /// The machine ids under which this computer gave a number twice: another has a
    /// file of its own, with its signature, that is not the one here. Its library was
    /// put back from an older copy, and edited before it heard from the others.
    std::set<std::string> given_twice;
};

/// What a sync goes by that is neither the library's nor the store's.
struct SyncWith {
    /// The library's media folder.
    std::filesystem::path media;
    PieceHashes pieces;
    /// Told true before a transaction that may hold the library longer than the
    /// app's own writes wait (a joined snapshot, a library built anew, one very large
    /// go, a large library's first, once its media files are read, or one that saves
    /// had start over and that takes long), and false after it, also when it failed.
    /// True may come within that transaction: it waits for nobody who writes to the
    /// library. False comes too while media files are read before it, then true again.
    std::function<void(bool)> holds_long = [](bool) {};
    /// Told the records whose rows a transaction wrote, once that is committed and
    /// before anything else is done: whoever shows one of them shows it as it was
    /// until then. Before the ``holds_long(false)`` of that transaction.
    /// Neither of the two may throw. Both are called on the sync's thread.
    std::function<void(const Changed&)> changed = [](const Changed&) {};
    /// Asked between transactions, between a snapshot's parts, and as media files are
    /// read: whether to end there. The next sync goes on.
    std::function<bool()> stop = [] { return false; };
    /// About how much a change file holds, and a batch of them.
    std::size_t file_bytes = 4U * 1024 * 1024;
    std::int64_t batch_bytes = 4LL * 1024 * 1024;
    /// A go of more than this holds the library long: its files' size, and for each
    /// record in them as much as writing one takes. So much is folded in within some
    /// 1.5 s, and 3 s on a computer half as fast; the app's writes wait for 5.
    std::int64_t long_go_bytes = 24LL * 1024 * 1024;
    /// What is sent is read with the library held once saves have made that void each
    /// time before. Where it takes longer than this, they are told of it first.
    std::chrono::milliseconds long_read{1000};
    std::int64_t snapshot_after = 200;
    /// How often files are let go of, a snapshot is written because another
    /// computer waits, and one that failed is tried again.
    std::chrono::milliseconds now_and_then = std::chrono::hours(1);
};

/// What a sync came to.
struct Outcome {
    enum class End {
        Synced,
        /// Joined, and nothing of the library is here yet.
        Arriving,
        /// Off the member list: the library stays as its user left it.
        Removed,
        /// It goes on under another machine id, once the list says so.
        WaitsForMove,
        /// The library is to be built anew, and some of its files are nowhere.
        WaitsForFiles,
        /// ``SyncWith::stop`` said so.
        Interrupted,
        // Those below have a ``problem``.
        ListUnreadable,
        /// The library was put back from an older copy (``sync::PutBack``).
        PutBack,
        /// One that was to be joined holds something already.
        NotEmpty,
        /// ``too_large`` is larger than a file may be.
        TooLarge,
        Failed,
    };
    End end = End::Failed;
    /// In words.
    std::string problem;
    /// The machine id this computer has now.
    std::string machine;
    /// The library holds what it was put online or joined with.
    bool arrived = false;
    /// It was built anew.
    bool rebuilt = false;
    /// Files of others that its library holds and did not before.
    int files_applied = 0;
    int files_sent = 0;
    /// Work of its user's went, as it only views now: not sent, or sent and not
    /// counted.
    bool discarded = false;
    /// Whether it wrote a snapshot, or why one that was due failed.
    bool snapshot = false;
    std::string snapshot_problem;
    /// What it sent changed, for the shared log.
    std::vector<NotedRecord> sent;
    std::optional<NotedRecord> too_large;
    /// A change file here that was read and is not folded in, nor any later one of
    /// its writer:
    /// for good, or, where it is not all that was sent in one go, until a snapshot
    /// that holds it comes (``waits``).
    struct Refused {
        FileId file;
        std::string why;
        /// A newer SeventhSlide made it: this one is to be updated.
        bool newer = false;
    };
    std::vector<Refused> refused;
    /// How many files of each computer the library holds.
    FileCounts held;
    /// For each computer whose files it lacks, the last it needs.
    FileCounts waits;
    /// How many files the snapshots here that may be joined hold together, and how
    /// large the one with the most is.
    FileCounts in_snapshots;
    std::int64_t snapshot_bytes = 0;
    /// A file here, of the store or a media file to be declared, could not be read
    /// just now and was passed over: a sync a while later is to try again.
    bool unread = false;
};

class SyncPass {
public:
    /// The library ``library`` in ``db``, which has the state's tables
    /// (``db::create_state_tables``), and in ``store``. ``me`` is this computer,
    /// under any machine id it had since it joined or founded the library.
    SyncPass(db::Database& db, SyncStore& store, std::string library, Identity me, SyncWith with);
    ~SyncPass();
    SyncPass(const SyncPass&) = delete;
    SyncPass& operator=(const SyncPass&) = delete;
    SyncPass(SyncPass&&) = delete;
    SyncPass& operator=(SyncPass&&) = delete;

    /// Syncs once. It throws nothing: ``Outcome`` says what failed. On one
    /// thread.
    [[nodiscard]] Outcome run(const Heard& heard);

    /// What it writes from the next sync on says that ``name`` wrote it. Between
    /// syncs, on their thread.
    void set_computer_name(std::string name);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace seventhslide::sync
