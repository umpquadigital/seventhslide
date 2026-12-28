#pragma once

// What to ask of one connection next (``plan``): worked out from what the
// other end says it has, what is here, and the fetch table, changing nothing.
// The connection claims what it gives and asks for it (``Peer::ask_more``);
// whether a change file is still to come over it is the same rule, asked
// once (``Peer::coming``).
//
// Seam: plain C++20, over the store's view and the gate's word.

#include "seventhslide/link/fetch_table.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::link {

struct StoreView;

/// The most member list entries, shared log entries and change files, together,
/// one ``want`` asks for, and the most admin keys: what is asked for again only once
/// they have come.
inline constexpr int k_want_batch = 200;

/// A snapshot, and how many files of each computer it holds.
struct SnapshotCounts {
    sync::SnapshotName name;
    sync::FileCounts files;

    friend bool operator==(const SnapshotCounts&, const SnapshotCounts&) = default;
};

/// What the other end said its store holds of a library (``have``), read
/// whole when it came, within bounds (``Peer::take_have``).
struct Have {
    /// The last member list entries (``sync::MemberList::ends``), and the last ones this
    /// computer wrote (``sync::MemberList::last_of``), by digest.
    std::vector<std::string> ends;
    std::vector<std::string> yours;
    /// Its ``ends``, not asked for since one of its entries came damaged
    /// (``Peer::ask_damaged_again``).
    std::vector<std::string> ends_after_damage;
    /// The last shared log entry and change file of each computer.
    std::map<std::string, std::int64_t> log;
    std::map<std::string, std::int64_t> changes;
    /// How far each computer's change files were let go of there, or are held in
    /// a snapshot alone: none up to it is asked for, and one past it said missing
    /// is not there as said.
    std::map<std::string, std::int64_t> dropped;
    std::vector<SnapshotCounts> snapshots;
    /// The locked admin keys, by fingerprint.
    std::vector<std::string> admin_keys;
    /// How many of each computer's change files its library holds
    /// (``SyncedLibrary::applied``); none from a signage machine.
    std::optional<std::map<std::string, std::int64_t>> applied;
    /// For each computer some of whose files it, or one it hears of, waits for
    /// and no computer can give, the last that is needed
    /// (``sync::Outcome::waits``).
    sync::FileCounts waits;
    /// The library's size there (``SyncedLibrary::size``); 0 when it said
    /// none.
    std::int64_t size = 0;

    [[nodiscard]] const std::map<std::string, std::int64_t>& last(sync::Numbered kind) const;
    /// How far ``machine``'s change files were let go of there; 0 for none.
    [[nodiscard]] std::int64_t let_go(const std::string& machine) const
    {
        const auto it = dropped.find(machine);
        return it != dropped.end() ? it->second : 0;
    }
};

/// What to ask for, of each kind, in the order to ask.
struct WantPlan {
    /// Member list entries, by digest, each after all it rests on that is not here.
    std::vector<std::string> members;
    /// The next of those there that is not asked for, as another connection fetches it or
    /// it could not be kept here; empty for none. Any after it may rest on it.
    std::string held_up;
    std::vector<std::string> admin_keys;
    std::vector<std::pair<std::string, std::int64_t>> changes;
    std::optional<sync::SnapshotName> snapshot;
    std::vector<std::pair<std::string, std::int64_t>> log;

    [[nodiscard]] bool empty() const
    {
        return log.empty() && members.empty() && admin_keys.empty() && changes.empty() && !snapshot;
    }
};

/// What ``plan`` is worked out from.
struct PlanAsk {
    const FetchTable& table;
    const std::string& library;
    /// The connection asked.
    FetchTable::Owner by = nullptr;
    const Have& there;
    const StoreView& here;
    /// Whether the gate here lets ``machine``'s change file ``n`` in for now:
    /// none of its later ones is asked for past one it does not. Asked only
    /// when a change file may be asked for.
    std::function<bool(const std::string& machine, std::int64_t n)> may_count;
    /// The member list entries it named that this computer lacked, in the order they are
    /// taken in (``Peer::ask_entries``).
    std::span<const std::string> entries = {};
    /// Halted: the shared log alone, which changes nothing in the library.
    bool log_only = false;
    /// A signage machine at either end: the member list alone.
    bool members_only = false;
    /// The locked admin keys are asked for too.
    bool admin_keys = false;
    /// Whether a change file or snapshot is still to come over ``by``: the first
    /// it has that may be asked of it, whoever is fetching it, and nothing else.
    bool coming = false;
};

/// The numbers of ``machine``'s files of ``kind`` in ``view``, lowest first.
/// Lives as long as ``view``. Throws ``sync::StoreUnreadable`` while the folder
/// cannot be listed, as the store would.
[[nodiscard]] const std::vector<std::int64_t>& numbers_here(const StoreView& view, sync::Numbered kind,
                                                            const std::string& machine);
/// The computers with files of ``kind`` in ``view``: only these have any
/// here to list. Throws as ``numbers_here``.
[[nodiscard]] std::set<std::string> machines_here(const StoreView& view, sync::Numbered kind);
/// How far ``machine``'s change files were let go of in ``view``; 0 for none.
[[nodiscard]] std::int64_t dropped_through(const StoreView& view, const std::string& machine);

/// What to ask of ``ask.by`` now: every one missing here, gaps too, of what
/// it has, but what it said something of (``FetchTable::blocked``), what is
/// held here already, what another connection is fetching, and any of a
/// computer it is not to be asked about (``FetchTable::stopped``); at most a
/// batch of numbered files (``k_want_batch``), and the newest snapshot that is of
/// use beside those here (``sync::of_use``), while none is fetched over it. Throws
/// ``sync::StoreUnreadable`` while the folder cannot be listed.
[[nodiscard]] WantPlan plan(const PlanAsk& ask);

}  // namespace seventhslide::link
