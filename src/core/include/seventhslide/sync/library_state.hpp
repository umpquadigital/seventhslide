#pragma once

// One sync of a library, in its order: what holds whatever step a crash or a
// commit that fails cuts it off at.
//
//   1. The caller reads who this computer is and which files are ready.
//   2. ``begin``: this computer's own files that are stored and not folded in,
//      left so by a crash or a commit that failed, are folded in first. The
//      work its user has done since stays in the rows (``LeftRecords``).
//   3. ``take`` with no files: what the user did goes in a file.
//   4. ``take`` for each batch of files and snapshots: the same, then the batch
//      is folded in and the rows are written.
//
// A library that was joined is empty until its first files come, and is made of
// those (``join_library``); steps 2 to 4 are for the syncs after that.
//
// ``begin``, each ``take``, ``join_library`` and ``start_from`` are one
// transaction each, and a file is stored before the commit that folds it in. So
// a file is never lost: either it is in the state, or the next ``begin`` finds it
// stored. One that was not stored was not sent either, and its work is still in
// the rows.
//
// The app's own writes wait while a transaction runs. So what its user did is
// told from the rows, its media files read, and its files cut, written and
// signed before one begins, and again each time the app wrote meanwhile. An app
// that writes each time is kept waiting for that too, but never for a media file
// to be read. The copies that a fold asks for, and the empty files that end what
// was sent in one go, are always made while it waits.
//
// When one throws, that sync is over: ``take`` refuses until ``begin`` has
// been called again, with the files stored since. A file written before those
// are folded in would not have seen them.
//
// Seam: Qt SQL via Database.

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/db/database.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/sync/change_notes.hpp"
#include "seventhslide/sync/copies.hpp"
#include "seventhslide/sync/file_bytes.hpp"
#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/projection_writer.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/signed_file.hpp"
#include "seventhslide/sync/snapshot_file.hpp"
#include "seventhslide/sync/snapshot_state.hpp"
#include "seventhslide/sync/state_rules.hpp"
#include "seventhslide/sync/state_storage.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::sync {

/// What the files a computer sends are made with. None of it may write to the
/// library.
struct SendWith {
    /// The media files at ``paths`` ("images/a.png"), one or more, as they are on the
    /// disk, by path; without those that are not there or cannot be read. Such a one is
    /// not declared, so the others miss it; it is tried again at each sync, and
    /// declared by itself if need be.
    std::function<std::map<std::string, db::MediaDigest>(const std::set<std::string>& paths)> read_media;
    /// Writes and signs a file.
    std::function<WrittenFile(const FileChanges&)> write;
    /// Stores files in their order, so that they are there after a crash. The
    /// library is held meanwhile.
    std::function<void(const std::vector<WrittenFile>&)> store;
    /// Told how long reading the rows and writing the files took, media files left out,
    /// once saves have made all but the last such try void: should one void that too,
    /// both are done with the library held.
    std::function<void(std::chrono::steady_clock::duration)> last_try = [](auto) {};
};

/// This computer's own files, as its store has them when a sync begins.
struct OwnFiles {
    /// Those not in the state that count: the next one and on, to the first that
    /// is not there. Of what was sent in one go all, but for the last go when
    /// there is no file past it, to be ended (``was_sending``).
    std::vector<FileChanges> files;
    /// The last of those's.
    Stamp stamp;
    /// How many it sent, as far as anything here or any other computer says.
    std::int64_t sent = 0;
};

/// What came from other computers, read and let in.
struct Arrived {
    /// Each let in by ``check_capture``. All that one computer sent in one go is
    /// here together, also those of it that are folded in.
    std::vector<FileChanges> files;
    /// Of snapshots that may be joined (``Gate::may_join``).
    std::vector<ReplicatedState> snapshots;
    /// Of each computer's last file among both.
    Stamps stamps;
};

/// Others hold more of this computer's files than it does itself: its library
/// was put back from an older copy, and its next file would be a second one
/// under a number it has given. It sends nothing until those files come, or it
/// joins again.
struct PutBack : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// The library that was to become a joined one holds something already.
struct NotEmpty : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// What a sync did to the rows, and sent.
struct SyncWork {
    /// The records whose rows were written.
    std::set<RecordId> written;
    /// The media files those rows owned and own no more (``RowsWritten``).
    std::set<std::string> media_let_go;
    /// What its files say its user did, the copies made here too, for the shared
    /// log.
    std::vector<NotedRecord> sent;
};

/// The replicated state of a library, held between its syncs, and its rows.
class LibraryState {
public:
    /// A file holds about ``file_bytes`` at most.
    LibraryState(db::Database& db, SendWith send_with, std::size_t file_bytes)
        : db_(db)
        , storage_(db)
        , send_with_(std::move(send_with))
        , file_bytes_(file_bytes)
    {
    }

    /// The state as committed; of its records' values only some.
    [[nodiscard]] const ReplicatedState& state();
    /// What it shows.
    [[nodiscard]] const StateView& view();
    /// What ``read_snapshot_state`` asks of a snapshot that ``take`` is given.
    [[nodiscard]] bool names_content(const RecordId& id, const std::string& part, std::string_view fingerprint)
    {
        return storage_.names_content(id, part, fingerprint);
    }

    /// Makes a new, empty library the one called ``library``, holding what
    /// ``arrived`` does: the first files and snapshots of a library this computer
    /// joined. ``begin`` comes before the next ``take``. Throws ``NotEmpty``. Whatever it throws, nothing is done.
    ///
    /// None of what comes may be sent under the machine id this computer has now:
    /// an earlier copy of the library here had another, as each join is by an
    /// invite of its own.
    SyncWork join_library(std::string_view library, Arrived arrived);

    /// Begins a sync on ``computer``. What it sent in one go and did not store
    /// to the end is ended with empty files, so that each number means the same
    /// everywhere. Under an id this computer is about to leave for a new one
    /// it sends no more, and does not edit. Throws ``PutBack``, with nothing
    /// done, and ``std::logic_error`` for a library that was joined and holds
    /// nothing yet.
    SyncWork begin(ThisComputer computer, OwnFiles own);

    /// Whether this library stopped as it sent, as ``machine``, what comes after
    /// the files it holds: then what is stored of that is all there is. In one put
    /// back from an older copy, which stopped at nothing, it may be only what has
    /// come back so far.
    [[nodiscard]] bool was_sending(const std::string& machine);

    /// Puts what the user did in files of its own, then folds ``arrived`` in, with
    /// the copies it asks for. ``counter_read`` is the greatest counter of any
    /// file or snapshot read for this sync but those that wait for their
    /// counter: what is sent counts past it, but no further than others take it
    /// (``most_counter``). Throws ``PutBack``, with nothing done.
    ///
    /// An editor that ``vouches`` sends a file though its user did nothing: made
    /// with all the library holds, it makes that count (``Owed::Vouch``).
    SyncWork take(Arrived arrived, std::int64_t counter_read, bool vouches = false);

    /// Makes the library what ``arrived`` holds and nothing else, as one built
    /// anew from the others, put back or not: of what the rows hold nothing
    /// is sent, and what is not in ``arrived`` goes. ``arrived`` holds something.
    /// ``begin`` comes before the next ``take``.
    SyncWork start_from(Arrived arrived);

    /// Writes the library's state as a snapshot by the computer that ``begin``
    /// was given: ``on_part`` stores each part, and the index is returned, signed
    /// with ``key``, to be stored after them. Throws ``RefusedFile`` when others
    /// would refuse it; the parts are then of no snapshot.
    [[nodiscard]] std::string write_snapshot(FileOrigin origin, const crypto::SigningKey& key,
                                             const SnapshotWriter::Emit& on_part);

    /// What was done here and not sent goes at the next ``begin``: this computer
    /// only views from now on. It goes then even when the computer edits again.
    void discard_unsent();

private:
    void load();
    void check_begun() const;
    void check_not_put_back(std::int64_t held, std::int64_t sent) const;
    void check_stamps();
    /// Files of this computer's, and what they say.
    struct Outgoing {
        std::vector<WrittenFile> files;
        ReplicatedState changes;
    };
    [[nodiscard]] std::unique_ptr<db::Transaction> read_then_lock(const std::function<bool()>& read,
                                                                  const std::function<void()>& read_media,
                                                                  const std::function<void()>& make);
    [[nodiscard]] std::set<RecordId> to_compare();
    [[nodiscard]] std::int64_t next_counter(std::int64_t counter_read) const;
    [[nodiscard]] FileChanges next_file(std::int64_t counter_read) const;
    /// What this computer's user did since the last sync.
    struct Done {
        FileChanges changes;
        std::vector<NotedRecord> notes;
        /// The rows that say so.
        std::map<RecordId, std::optional<nlohmann::json>> rows;
    };
    [[nodiscard]] std::optional<Done> done_here(std::int64_t counter);
    [[nodiscard]] LeftRecords left_since(const std::vector<FileChanges>& own);
    [[nodiscard]] Outgoing outgoing(std::vector<FileChanges> files) const;
    /// Stores ``sent``, and folds it in.
    void send(Outgoing sent, ReplicatedState& folded);
    /// Folds ``changes`` into the state, and into ``folded``.
    void fold(const ReplicatedState& changes, ReplicatedState& folded);
    /// The records copied.
    std::vector<RecordId> fold_with_copies(const ReplicatedState& changes, std::int64_t counter_read,
                                           ReplicatedState& folded);
    void keep_media(const ReplicatedState& folded);

    db::Database& db_;
    StateStorage storage_;
    SendWith send_with_;
    std::size_t file_bytes_;
    ReplicatedState state_;
    StateView view_;
    /// Whether ``state_`` and ``view_`` are what is committed.
    bool loaded_ = false;
    /// Whether ``take`` may be called.
    bool begun_ = false;
    ThisComputer computer_;
    /// Records that ``begin`` left, with their rows, though its files hide them
    /// (``RowsRead::hidden_by_own``), until a ``take`` is committed.
    std::set<RecordId> hidden_by_own_;
};

}  // namespace seventhslide::sync
