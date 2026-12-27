#pragma once

// What a sync begins with: whether this computer folds in at all, and which of
// the files and snapshots it has it does so from.
//
// Which files count changes with the member list: a computer may hold some
// folded in that no longer do (``counting``). An editor keeps them, and its
// next file, made with them, makes them count for everybody. A computer that
// only views, or holds the library for the others, writes no files: it builds
// its library anew (``LibraryState::start_from``) from what counts, once it has
// all of that, and until then changes nothing. One off the list changes
// nothing either: its library stays as its user left it.
//
// Seam: the member list by ``Gate``. It reads no file.

#include "seventhslide/sync/file_bytes.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/snapshot_file.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::sync {

/// What a computer is to do before it folds in anything.
enum class Owed {
    /// Every file it holds counts; or it is an editor, and no file it could
    /// write would make more of them count.
    Nothing,
    /// It is not on the list: no sync.
    Stop,
    /// It is an editor again: it goes on under another machine id
    /// (``MemberLog::move``), and keeps every file it holds. While the entry of
    /// an earlier move of its waits for one not here, it has the old id still,
    /// and does not sync: it wrote under the new one.
    Move,
    /// An editor that holds files that do not count, and of which more would by a
    /// file made with them: that file, one that says nothing if its user did
    /// nothing (``LibraryState::take``). So each raises a count, and none is
    /// owed for good.
    Vouch,
    /// Any other that holds some: its library is built anew without them, from
    /// all that is here, once every other file it holds is. It may hold no other,
    /// and waits only while nothing is here.
    Rebuild,
};

/// Those of the files ``held`` that count.
[[nodiscard]] FileCounts counting(const FileCounts& held, const Gate& gate);

/// What ``machine``, whose library holds ``held``, is to do. The vouches of
/// ``gate`` are refreshed since this computer last let go of files: what one of
/// those said counts no more (``Vouches``).
[[nodiscard]] Owed owed_by(const std::string& machine, const FileCounts& held, const Gate& gate);

/// Where the files a library lacks are.
struct Sources {
    /// The snapshots to join: none where change files do.
    std::vector<SnapshotName> snapshots;
    /// The computers some of whose files are nowhere.
    std::set<std::string> missing;
};

/// Where the files ``needed`` are, for a library that holds ``held``: those the
/// joinable snapshots hold, and for one built anew, which holds none, those of
/// its that count too.
/// ``joinable`` are the snapshots here that may be joined (``Gate::may_join``),
/// and ``stored`` the numbers of the change files here that count, past those
/// held: none that this computer cannot read, or has refused. A snapshot is
/// joined only for a needed file that is not here, the newest that has it first.
///
/// A snapshot may end within what a computer sent in one go, so that the rest is
/// refused (``check_capture``). All of it is missing then: the caller takes those
/// files out of ``stored``, and asks again.
[[nodiscard]] Sources sources_of(const FileCounts& needed, const FileCounts& held,
                                 std::vector<SnapshotLabel> joinable,
                                 const std::map<std::string, std::set<std::int64_t>>& stored);

/// Those of the change files ``stored`` that a library holding ``held`` can fold
/// in, in an order it can: each after its writer's earlier ones, all that was
/// sent in one go together, and none before the library holds enough files for
/// its counter (``most_counter``). Of what was sent in one go, those that are
/// folded in already are among them, if they are here. The others wait for more
/// files.
[[nodiscard]] std::vector<FileId> ready_of(FileCounts held, const std::map<FileId, FileLabel>& stored);

}  // namespace seventhslide::sync
