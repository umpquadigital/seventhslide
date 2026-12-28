#pragma once

// Which of its files a library's store lets go of, so that it does not grow for
// ever. Nothing is lost with them: whoever joins or comes back finds all of it
// in the snapshots that stay.
//
//   - **Change files** go once this library has them folded in, the snapshots
//     here that may be joined hold them, and every member that holds the library
//     has them too, as far as it said, or was not heard from for ``k_stale_days``;
//     one never heard from, since both of them joined. Those sent in one go go together.
//   - **Snapshots** go, the oldest first, once those newer than it that may be
//     joined hold every file it does (``of_use``). One whose writer may write
//     none any more is fetched by nobody: it goes once they hold each of its files
//     that counts. The index of one that lacks a part is set aside.
//   - **Parts** go once no snapshot here names them and nobody wanted them for
//     ``k_part_grace_days``.
//
// A snapshot serves here once it was written here or read to its end: its index
// can be here and sound while a part of it is damaged.
//
// Seam: the store and the member list; Qt Core for dates.

#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/store_labels.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace seventhslide::sync {

/// How long a member not heard from holds up letting old files go.
inline constexpr int k_stale_days = 90;
/// How long a part no snapshot names stays: a snapshot being written or
/// fetched may be about to name it.
inline constexpr int k_part_grace_days = 7;

/// How many files of each computer a member's library holds, its own among them,
/// as heard, and when: ISO 8601 UTC. One first noticed and not heard yet has none,
/// and the time it was noticed.
struct Progress {
    std::map<std::string, std::int64_t> applied;
    std::string at;

    friend bool operator==(const Progress&, const Progress&) = default;
};

/// Lets go of what ``store``, whose ``labels`` were looked at just now, needs no
/// more, for the computer ``me``, whose library holds ``held``. ``heard`` is what
/// each member said it has folded in, and when; ``now`` as ``now_utc`` says it.
/// Throws ``StoreUnreadable``, or ``std::runtime_error`` when the store cannot
/// note what it let go of.
void let_files_go(SyncStore& store, StoreLabels& labels, const Gate& gate, const std::string& me,
                  const FileCounts& held, const std::map<std::string, Progress>& heard, std::string_view now);

}  // namespace seventhslide::sync
