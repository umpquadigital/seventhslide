#pragma once

// What the change files and snapshots in a library's store say of themselves,
// each read once and its label kept while the app runs. So whoever syncs, or
// lets files go, goes by them without reading the store again.
//
// A file that says what no computer takes (``RefusedFile``) stays where it is and
// is not read again: it would be refused each time. One that was damaged here
// (``DamagedFile``) is set aside, to be fetched again. One that cannot be read
// now, or whose writer is not known yet, is tried at the next look.
//
// Seam: the store and the member list.

#include "seventhslide/sync/file_bytes.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/snapshot_file.hpp"
#include "seventhslide/sync/snapshot_state.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::sync {

/// How many files of each computer ``snapshots`` hold together.
[[nodiscard]] FileCounts held_together(const std::vector<SnapshotLabel>& snapshots);
/// Whether a snapshot that holds ``files`` is of use beside those that hold
/// ``together``: it has a file they do not, counting or not. A computer fetches
/// one that is, and lets go of one that is not, so none is let go of and fetched
/// again.
[[nodiscard]] bool of_use(const FileCounts& files, const FileCounts& together);
/// How many files of each computer the snapshot ``label`` holds.
[[nodiscard]] FileCounts counts_in(const SnapshotLabel& label);

class StoreLabels {
public:
    struct File {
        FileLabel label;
        std::int64_t size = 0;
        /// A newer SeventhSlide's: only its label is read here.
        bool newer = false;
        /// Empty for one written here (``add``).
        Stamp stamp;
    };
    struct Snapshot {
        SnapshotLabel label;
        bool newer = false;
        /// Its parts say what no computer takes.
        bool refused = false;
        /// It was written here, or read to its end: all of it is here and sound.
        bool whole = false;
    };
    struct Older {
        bool operator()(const SnapshotName& a, const SnapshotName& b) const { return older(a, b); }
    };

    /// ``on_damaged`` is told of each damaged change file before it is set aside.
    /// With none, it is left where it is, and read again at each look: for one
    /// that reads beside the library's sync, which first keeps the number of one of
    /// this computer's own.
    StoreLabels(SyncStore& store, std::function<void(const FileId&)> on_damaged)
        : store_(store)
        , vouches_(store)
        , on_damaged_(std::move(on_damaged))
    {
    }

    /// Reads what is new in the store, by ``list``, and forgets what is gone.
    /// Throws ``StoreUnreadable`` when the store cannot be listed.
    void look(const Members& list);

    [[nodiscard]] const std::map<FileId, File>& files() const noexcept { return files_; }
    [[nodiscard]] const std::map<SnapshotName, Snapshot, Older>& snapshots() const noexcept { return snapshots_; }
    /// The change files that say what no computer takes, and why.
    [[nodiscard]] const std::map<FileId, std::string>& refused() const noexcept { return refused_; }
    /// Whether the last look left a damaged change file where it is.
    [[nodiscard]] bool left_damaged() const noexcept { return left_damaged_; }
    /// Whether a change file, a snapshot or a part of one could not be read since the last
    /// look began: it is read again at the next.
    [[nodiscard]] bool unread() const noexcept { return unread_; }
    /// Whether the label of every snapshot in the store is here.
    [[nodiscard]] bool knows_every_snapshot() const noexcept { return knows_every_snapshot_; }
    [[nodiscard]] Vouches& vouches() noexcept { return vouches_; }
    /// The stamp of each change file that ``look`` read here, and of the last file of
    /// each computer that a snapshot here holds.
    [[nodiscard]] Stamps stamps() const;

    /// The snapshots that may be joined by ``gate``.
    [[nodiscard]] std::vector<SnapshotLabel> joinable(const Gate& gate) const;

    /// One that is in the store since now, written here.
    void add(FileLabel label, std::int64_t size, Stamp stamp = {});
    void add(SnapshotLabel label);

    /// All that the change file ``file`` says; nullopt where it is damaged or
    /// refused after all, and is among ``files`` no more. Throws
    /// ``StoreUnreadable``.
    [[nodiscard]] std::optional<ReadChangeFile> read(const Members& list, const FileId& file);
    /// Likewise the state in the snapshot ``name``, its parts read; nullopt where
    /// it may not be joined after all, or not now. ``held`` as
    /// ``read_snapshot_state`` has it.
    [[nodiscard]] std::optional<ReplicatedState> read_state(const SnapshotName& name, const HeldContent& held = {});
    /// Sets the index of the snapshot ``name``, some of which is not here, aside: it
    /// is fetched, or written, again with what lacks.
    void set_aside(const SnapshotName& name);

private:
    void look_at_files(const Members& list);
    void look_at_snapshots(const Members& list);
    /// ``read()``, a reading of ``file``; nullopt where that is damaged, and set
    /// aside, or refused.
    template <class Read>
    auto reading(const FileId& file, Read read) -> std::optional<decltype(read())>;

    SyncStore& store_;
    Vouches vouches_;
    std::function<void(const FileId&)> on_damaged_;
    std::map<FileId, File> files_;
    std::map<SnapshotName, Snapshot, Older> snapshots_;
    std::map<FileId, std::string> refused_;
    bool knows_every_snapshot_ = false;
    bool left_damaged_ = false;
    bool unread_ = false;
};

}  // namespace seventhslide::sync
