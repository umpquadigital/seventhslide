#pragma once

// Old files go: a computer's change files, once a snapshot holds them and
// every member has applied them; snapshots older than the newest; and
// snapshots' parts no snapshot that stays names, once no one has wanted them
// for ``k_part_grace_days`` (a part is touched as it is written, or wanted
// again, ``SyncStore::keep_part``). A part shared by two snapshots stays while
// either does; one a writer stopped part way left goes after the grace. A
// store would otherwise grow by a file for every save, for good.
//
// What each member has applied is known from what it said over a connection
// (``Progress``, kept by the caller), and from what it wrote: its newest change
// file (made on top of what it had applied) and its snapshots. A member not
// heard from for ``k_stale_days`` holds nothing up; if it comes back, it
// catches up from the newest snapshot (``SyncEngine::sync``). A member never
// heard from holds everything up until then, from when it was first noticed.
//
// Computers apart that long may each let go of files the other never had: a
// laptop away of its own, once its own snapshot holds them; each half of a
// church split in two, once its partner has them. Back together, the side
// whose newest snapshot is the newest (``older``: the one holding more change
// files, which may count up to ``SyncEngine``'s ``k_snapshot_after`` fewer
// than the changes made, and counts what both had before) carries on. A
// computer of the other side is apart (``apart``): its store let go of files
// it applied that the newest's writer never had, so merging is no longer
// possible, and it takes the newest as the others have it, under a machine id
// new to the library, what it holds kept in a copy if it is wanted
// (``link::SyncNode::refresh``). Files are let go of only once every member
// heard from lately applied them, so a computer briefly behind, one just
// joined, or one with edits not sent yet is never apart. The files of the id
// it moved from past what that snapshot held count nowhere
// (``MemberLog::move``): no computer fetches them, applies them, or counts
// them toward a snapshot due (``SyncEngine::set_counts``). Those already in a
// store stay there, as many as that side wrote apart, and do nothing: letting
// go of a file cannot be undone, and one may still be made to count by a file
// built on it arriving late (``Vouches``).
//
// Being apart, and the snapshot taken then, go by the newest snapshot whose
// counts what else is known bears out (``attested``,
// ``SyncEngine::newest_attested``); a computer behind one claiming more waits
// rather than catch up wrongly. Letting old files go, below, still goes by the
// counts snapshots claim.
//
// The snapshot kept is the newest this SeventhSlide can read with all its
// parts here, and the newest of all when that is another: a computer that
// cannot read the newest still has one to catch up from. Files are let go of
// only up to what the one kept holds. While any snapshot here cannot be read
// (damaged, or a newer SeventhSlide's), no part goes: it may name them.
//
// Seam: the store, the member list, the file formats; Qt Core for dates.

#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::sync {

/// How long a member not heard from holds up letting old files go.
inline constexpr int k_stale_days = 90;
/// How long a part no snapshot names stays: a snapshot being written or
/// fetched may be about to name it.
inline constexpr int k_part_grace_days = 7;

/// What a computer has applied of each computer's change files (its
/// ``sync_applied``, its own sent among them), as heard, and when: ISO 8601
/// UTC. One first noticed and not heard yet has none, and the time it was
/// noticed.
struct Progress {
    std::map<std::string, std::int64_t> applied;
    std::string at;

    friend bool operator==(const Progress&, const Progress&) = default;
};

/// What a store may let go of.
struct OldFiles {
    /// Each computer's change files, up to these numbers.
    std::map<std::string, std::int64_t> changes_through;
    std::vector<SnapshotName> snapshots;
    /// Snapshots' parts, by name.
    std::vector<std::string> parts;
    /// Each part goes only if not touched since this (``k_part_grace_days``
    /// before now), as seen when it goes: one wanted meanwhile stays.
    std::filesystem::file_time_type parts_touched_before{};

    [[nodiscard]] bool empty() const { return changes_through.empty() && snapshots.empty() && parts.empty(); }
};

/// What ``store`` may let go of now (``now``, ISO 8601 UTC): ``me`` is this
/// computer, ``applied_here`` what it has applied (its own sent among them),
/// ``counter_here`` the highest version counter it holds, ``heard`` what each
/// other member said over a connection, by machine id. A snapshot whose
/// counter is past ``k_counter_leap`` of ``counter_here`` is not gone by: no
/// computer joins or catches up from it. One whose parts hold what no
/// computer takes (``UnusableSnapshot``) is known only by reading them all,
/// which this does not: it is gone by as any snapshot an editor writes is,
/// editors being trusted with snapshots (``gate.hpp``), and a computer joining
/// once the files it holds are gone waits for one it can take
/// (``SyncEngine::join``).
[[nodiscard]] OldFiles old_files(SyncStore& store, const Members& members, std::string_view me,
                                 const std::map<std::string, std::int64_t>& applied_here,
                                 std::int64_t counter_here, const std::map<std::string, Progress>& heard,
                                 std::string_view now);

/// Whether ``holds``, the counts of each computer's change files that a
/// snapshot claims, claim none past what is otherwise known here: the files
/// the store holds or let go of, those applied here (``applied_here``), and
/// those a member said over a connection that it applied (``heard``, which
/// its caller gives only for the members on the list, the snapshot's writer
/// among them). A count cannot be checked against the files themselves (its
/// writer may have let go of every one, and so may every computer it
/// reached), so a snapshot is trusted no further than this
/// (``SyncEngine::newest_attested``). What remains until counts are checked
/// where a snapshot comes in: an editor that lies both in its snapshot and in
/// what it says it applied, or that claims fewer files than it has, is
/// believed; the copy kept before a library is taken afresh is the safeguard.
[[nodiscard]] bool attested(SyncStore& store, const std::map<std::string, std::int64_t>& holds,
                            const std::map<std::string, std::int64_t>& applied_here,
                            const std::map<std::string, Progress>& heard);
/// Of the change files a computer applied (``applied_here``, by computer),
/// how far ``store`` let go of each: no computer reached through this one
/// gets those from it. Each computer's that it let go of none of is left out.
[[nodiscard]] std::map<std::string, std::int64_t> gone_here(SyncStore& store,
                                                            const std::map<std::string, std::int64_t>& applied_here);
/// Whether a computer is apart from the others in ``store`` (above), where
/// ``newest`` is the newest snapshot, another computer's, holding
/// ``newest_holds`` (its label's files, as its caller read them once): of the
/// change files it applied that the store let go of (``gone``, ``gone_here``),
/// one the newest's writer never applied, by what is known of it (``heard``,
/// as for ``old_files``). Apart, this computer always holds work the others
/// never had: the files let go of are in its library alone, or in those of
/// its side.
[[nodiscard]] bool apart(SyncStore& store, const SnapshotName& newest,
                         const std::map<std::string, std::int64_t>& newest_holds,
                         const std::map<std::string, std::int64_t>& gone,
                         const std::map<std::string, Progress>& heard);

/// Let go of ``old``: the snapshots before their parts, and none of the parts
/// of a snapshot that would not go. Throws ``std::runtime_error`` when the
/// store cannot let go of change files.
void let_go(SyncStore& store, const OldFiles& old);

}  // namespace seventhslide::sync
