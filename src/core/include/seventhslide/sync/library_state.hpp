#pragma once

// One sync of a library, in its order: what holds whatever step a crash or a
// commit that fails cuts it off at.
//
//   1. The caller reads who this computer is and which files are ready.
//   2. ``begin``: this computer's own files that are stored and not folded in,
//      left so by a crash or a commit that failed, are folded in first. The
//      work its user has done since stays in the rows (``LeftRecords``).
//   3. ``take`` with no files: what the user did goes in a file.
//   4. ``take`` for each batch of files: the same, then the batch is folded in
//      and the rows are written.
//
// ``begin`` and each ``take`` are one transaction, and a file is stored before
// the commit that folds it in. So a file is never lost: either it is in the
// state, or the next ``begin`` finds it stored. One that was not stored was
// not sent either, and its work is still in the rows.
//
// When either throws, that sync is over: ``take`` refuses until ``begin`` has
// been called again, with the files stored since. A file written before those
// are folded in would not have seen them.
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/sync/copies.hpp"
#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/projection_writer.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/state_rules.hpp"
#include "seventhslide/sync/state_storage.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace seventhslide::sync {

/// Stores files of this computer's, in their order, so that they are there
/// after a crash. The library's write lock is held meanwhile: it may not write to
/// the library, nor wait for a store that is slow.
using StoreFiles = std::function<void(const std::vector<FileChanges>&)>;

/// The replicated state of a library, held between its syncs, and its rows.
class LibraryState {
public:
    /// A file holds about ``file_bytes`` at most.
    LibraryState(db::Database& db, StoreFiles store_files, std::size_t file_bytes)
        : db_(db)
        , storage_(db)
        , store_files_(std::move(store_files))
        , file_bytes_(file_bytes)
    {
    }

    /// The state as committed; of its records' values only some.
    [[nodiscard]] const ReplicatedState& state();
    /// What it shows.
    [[nodiscard]] const StateView& view();

    /// Begins a sync on ``computer``, whose files ``own`` are stored and not in
    /// the state: every one that counts, in order. What it sent in one go and
    /// did not store to the end is ended with empty files, so that each number
    /// means the same everywhere. The records written.
    std::set<RecordId> begin(ThisComputer computer, std::vector<FileChanges> own);

    /// Puts what the user did in files of its own, then folds ``files`` in, with
    /// the copies they ask for. All that one computer sent in one go is in
    /// ``files`` together. ``counter_read`` is the greatest counter of any file
    /// read for this sync but those that wait for their counter: what is sent
    /// counts past it, but no further than others take it (``most_counter``).
    /// The records written.
    std::set<RecordId> take(const std::vector<FileChanges>& files, std::int64_t counter_read);

    /// What was done here and not sent goes at the next ``begin``: this computer
    /// only views from now on. It goes then even when the computer edits again.
    void discard_unsent();

private:
    void load();
    [[nodiscard]] std::unique_ptr<db::Transaction> read_then_lock(const std::function<void()>& read);
    [[nodiscard]] std::set<RecordId> to_compare();
    [[nodiscard]] std::int64_t next_counter(std::int64_t counter_read) const;
    [[nodiscard]] std::optional<FileChanges> done_here(std::int64_t counter);
    [[nodiscard]] LeftRecords left_since(const std::vector<FileChanges>& own);
    void end_last(std::vector<FileChanges>& own);
    /// Folds ``changes`` into the state, and into ``folded``.
    void fold(const ReplicatedState& changes, ReplicatedState& folded);
    void fold_with_copies(const std::vector<FileChanges>& files, std::int64_t counter_read, ReplicatedState& folded);
    void keep_media(const ReplicatedState& folded);

    db::Database& db_;
    StateStorage storage_;
    StoreFiles store_files_;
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
