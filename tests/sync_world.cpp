#include "sync_world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/link.hpp>
#include <seventhslide/link/peer.hpp>
#include <seventhslide/sync/admin_key.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/state_storage.hpp>
#include <seventhslide/sync/store_labels.hpp>

#include "../src/server/commands.hpp"
#include "random_edits.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QLoggingCategory>
#include <QObject>
#include <QSqlQuery>

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <exception>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iterator>
#include <chrono>
#include <mutex>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <utility>

namespace seventhslide::test::world {

using node_fixture::Identity;
using node_fixture::LibrarySync;
using node_fixture::MemberLog;
using node_fixture::NodeTimes;
using seventhslide::db::Database;
using seventhslide::sync::Numbered;

// ---- The script ----

namespace {

/// An event's name, and how often it is drawn.
struct Weighted {
    EventKind value;
    std::string_view name;
    int weight;
    /// Drawn only in a world with faults.
    bool fault;
};

constexpr std::array<Weighted, 17> k_weights{{
    {EventKind::Edit, "Edit", 30, false},
    {EventKind::Join, "Join", 6, false},
    {EventKind::EarlyJoin, "EarlyJoin", 3, false},
    {EventKind::Leave, "Leave", 2, false},
    {EventKind::Remove, "Remove", 2, false},
    {EventKind::Rejoin, "Rejoin", 2, false},
    {EventKind::Restart, "Restart", 5, false},
    {EventKind::Drop, "Drop", 8, false},
    {EventKind::Slowdown, "Slowdown", 4, false},
    {EventKind::Pause, "Pause", 3, false},
    {EventKind::Fault, "Fault", 15, true},
    {EventKind::Heal, "Heal", 6, true},
    {EventKind::ClockJump, "ClockJump", 4, false},
    {EventKind::SyncNow, "SyncNow", 2, false},
    {EventKind::Role, "Role", 5, false},
    {EventKind::PutBack, "PutBack", 2, false},
    {EventKind::Split, "Split", 3, false},
}};
static_assert(in_order(k_weights, EventKind::Split));

constexpr std::array<int, 4> k_gaps{0, 30, 200, 1000};

constexpr util::Named<FaultKind> k_fault_kinds[] = {
    {FaultKind::UnlistableMembers, "unlistable members/"},
    {FaultKind::UnlistableAny, "no listing"},
    {FaultKind::FolderPermission, "folder permission"},
    {FaultKind::DiskFull, "disk full"},
    {FaultKind::Unreadable, "Unreadable"},
    {FaultKind::MisRead, "MisRead"},
    {FaultKind::Vanished, "Vanished"},
    {FaultKind::Damaged, "Damaged"},
    {FaultKind::Slow, "Slow"},
    {FaultKind::Held, "Held"},
    {FaultKind::LandedThenFails, "LandedThenFails"},
    {FaultKind::StopsAtCall, "StopsAtCall"},
};
static_assert(in_order(k_fault_kinds, FaultKind::StopsAtCall));

/// Whether the computer such a fault is on is started again as soon as it fires.
bool stops_it(FaultKind kind)
{
    return kind == FaultKind::LandedThenFails || kind == FaultKind::StopsAtCall;
}

/// A library's own retry of a member list it could not read: first after
/// this long, then twice as long each time, at most ``k_list_retry_most_ms``.
/// library_sync.cpp's ``k_list_retry_first_ms`` and ``k_list_retry_most_ms``,
/// which it keeps to itself: mirrored here, and kept the same by hand.
constexpr int k_list_retry_first_ms = 2000;
constexpr int k_list_retry_most_ms = 60 * 1000;
/// How long a computer may say that it is up to date while it waits.
constexpr int k_silence_ms = 3000;

}  // namespace

bool list_unreadable_problem(std::string_view problem)
{
    // member_list.cpp's words; "The judge finds each cause" reads them back.
    return problem.starts_with("This library's list of computers can't be read on this computer now.");
}

unsigned edit_seed(unsigned seed, std::size_t event)
{
    return static_cast<unsigned>(splitmix((static_cast<std::uint64_t>(seed) << 32) | event));
}

Script make_script(unsigned seed, const WorldConfig& config)
{
    std::mt19937 rng(seed);
    const auto below = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
    Script s;
    s.seed = seed;
    s.config = config;
    s.nodes = config.nodes > 0 ? config.nodes : 3 + below(3);
    s.snapshot_after = 2 + below(5);
    s.prune_every_sync = below(2) == 0;
    s.signage = below(3) == 0;
    int total = 0;
    for (const auto& w : k_weights) {
        total += !w.fault || config.faults ? w.weight : 0;
    }
    while (static_cast<int>(s.events.size()) < config.events) {
        int pick = below(total);
        EventKind kind = EventKind::Edit;
        for (const auto& w : k_weights) {
            if (w.fault && !config.faults) {
                continue;
            }
            if (pick < w.weight) {
                kind = w.value;
                break;
            }
            pick -= w.weight;
        }
        Event e;
        e.kind = kind;
        e.target = below(16);
        e.gap_ms = k_gaps[static_cast<std::size_t>(below(static_cast<int>(k_gaps.size())))];
        e.lasting = 1 + below(3);
        e.other = below(8);
        if (kind == EventKind::Fault) {
            e.fault = static_cast<FaultKind>(below(static_cast<int>(std::size(k_fault_kinds))));
            e.prefix = below(static_cast<int>(k_prefixes.size()));
            switch (e.fault) {
            case FaultKind::Unreadable:
                e.chance = 5 + below(26);
                break;
            case FaultKind::MisRead:
                e.chance = 5;
                break;
            case FaultKind::Vanished:
            case FaultKind::Damaged:
                e.chance = 2;
                break;
            case FaultKind::Slow:
                e.slow_ms = 1 + below(30);
                break;
            case FaultKind::Held:
                e.lasting = 1 + below(3);  // how many reads it holds
                break;
            case FaultKind::StopsAtCall:
                e.calls = below(40);
                break;
            default:
                break;
            }
        }
        if (kind == EventKind::ClockJump) {
            e.other = below(2);
        }
        if (kind == EventKind::Split) {
            e.lasting = 3 + below(8);
        }
        s.events.push_back(e);
        if (kind == EventKind::Fault && stops_it(e.fault)) {
            // The process stopped: it starts again.
            Event restart;
            restart.kind = EventKind::Restart;
            restart.target = -1;  // the computer the fault was on
            restart.gap_ms = k_gaps[static_cast<std::size_t>(below(static_cast<int>(k_gaps.size())))];
            s.events.push_back(restart);
        }
    }
    return s;
}

std::string event_name(EventKind kind)
{
    return std::string(k_weights.at(static_cast<std::size_t>(kind)).name);
}

std::string fault_kind_name(FaultKind kind)
{
    return std::string(util::name_of(k_fault_kinds, kind));
}

std::string to_string(const Event& e)
{
    std::ostringstream out;
    out << event_name(e.kind);
    if (e.kind == EventKind::Fault) {
        out << " " << fault_kind_name(e.fault);
        if (e.fault == FaultKind::FolderPermission) {
            out << " " << k_prefixes[static_cast<std::size_t>(e.prefix)];
        }
        if (e.chance != 100) {
            out << " " << e.chance << "%";
        }
        if (e.fault == FaultKind::Slow) {
            out << " " << e.slow_ms << " ms";
        }
        if (e.fault == FaultKind::StopsAtCall) {
            out << " after " << e.calls << " calls";
        }
    }
    out << " #" << e.target;
    if (e.kind == EventKind::Fault || e.kind == EventKind::Pause || e.kind == EventKind::EarlyJoin
        || e.kind == EventKind::Split) {
        out << " for " << e.lasting;
    }
    if (e.kind == EventKind::Drop) {
        out << " connection " << e.other;
    }
    if (e.kind == EventKind::PutBack) {
        out << (e.other % 2 == 0 ? " the folder" : " the database");
    }
    if (e.kind == EventKind::ClockJump) {
        out << (e.other == 0 ? " unanswered" : " join wait");
    }
    if (e.wait) {
        out << ", waited for";
    }
    out << " then " << e.gap_ms << " ms";
    return out.str();
}

std::string to_string(const Script& script)
{
    std::ostringstream out;
    out << "seed " << script.seed << ": " << script.nodes << " computers, a snapshot after "
        << script.snapshot_after << " files, old files go " << (script.prune_every_sync ? "after every sync" : "never")
        << (script.signage ? ", a signage machine" : "") << (script.config.faults ? "" : ", no faults") << "\n";
    for (std::size_t i = 0; i < script.events.size(); ++i) {
        out << "  " << i << ": " << to_string(script.events[i]) << "\n";
    }
    return out.str();
}

std::string store_path(std::string_view name)
{
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> k_names{{
        {"change/", "changes/"},
        {"member/", "members/"},
        {"log/", "log/"},
        {"admin_key/", "admin_keys/"},
        {"snapshot/", "snapshot_index/"},
        {"part/", "snapshot_parts/"},
    }};
    for (const auto& [peer, store] : k_names) {
        if (name.starts_with(peer)) {
            return std::string(store) + std::string(name.substr(peer.size()));
        }
    }
    return std::string(name);
}

// ---- The judge ----

namespace {

struct CauseRow {
    Cause value;
    std::string_view name;
    /// The track it points at.
    std::string_view track;
};

constexpr auto k_causes = std::to_array<CauseRow>({
    {Cause::ThrownOutOfLoop, "ThrownOutOfLoop", "L1 (store errors escaping), else by its message"},
    {Cause::NeverQuiet, "NeverQuiet", "L2"},
    {Cause::StoresDiffer, "StoresDiffer", "L2, or L1 when the lacking computer's list could not be read"},
    {Cause::LetGoNeeded, "LetGoNeeded", "prune (L1: nothing irreversible)"},
    {Cause::AppliedDiffer, "AppliedDiffer", "engine"},
    {Cause::NotJoined, "NotJoined", "E5 / join"},
    {Cause::RecordsDiffer, "RecordsDiffer", "engine"},
    {Cause::TroubleLeft, "TroubleLeft", "L1"},
    {Cause::RefusedHonest, "RefusedHonest", "L2 / gate"},
    {Cause::ClosedOnStore, "ClosedOnStore", "L1"},
    {Cause::FounderListUnreadable, "FounderListUnreadable", "L1"},
    {Cause::Lost, "Lost", "engine: what an editor held"},
    {Cause::Waits, "Waits", "the words of a wait"},
    {Cause::NeverStill, "NeverStill", "a sync that asks for another"},
    {Cause::ListWrong, "ListWrong", "a signage machine's list"},
});
static_assert(in_order(k_causes, Cause::ListWrong));

}  // namespace

std::string cause_name(Cause cause)
{
    return std::string(k_causes.at(static_cast<std::size_t>(cause)).name);
}

std::string seen_name(Seen seen)
{
    static constexpr util::Named<Seen> k_names[] = {
        {Seen::End, "at the end"},
        {Seen::AfterDrop, "after the drop"},
        {Seen::StallUntilReconnect, "StallUntilReconnect"},
        {Seen::StallUntilNudge, "StallUntilNudge"},
        {Seen::Flapping, "Flapping"},
    };
    static_assert(in_order(k_names, Seen::Flapping));
    return std::string(util::name_of(k_names, seen));
}

namespace {

/// A store path's parts: its folder, writer and number (``changes/<m>/<n>``),
/// or its folder and name.
struct PathParts {
    std::string folder;
    std::string machine;
    std::int64_t number = 0;
};

PathParts parts_of(const std::string& path)
{
    PathParts out;
    const auto first = path.find('/');
    if (first == std::string::npos) {
        out.folder = path;
        return out;
    }
    out.folder = path.substr(0, first);
    const auto rest = path.substr(first + 1);
    const auto second = rest.find('/');
    if (second == std::string::npos) {
        out.machine = rest;
        return out;
    }
    out.machine = rest.substr(0, second);
    const auto n = rest.substr(second + 1);
    out.number = std::all_of(n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; }) && !n.empty()
                     ? std::stoll(n)
                     : 0;
    return out;
}

/// The names of what ``a`` and ``b`` do not have alike (``NodeRead::library``).
std::set<std::string> differing(const std::map<std::string, std::string>& a,
                                const std::map<std::string, std::string>& b)
{
    std::map<std::string, std::string> differ;
    std::ranges::set_symmetric_difference(a, b, std::inserter(differ, differ.end()));
    std::set<std::string> out;
    for (const auto& [name, text] : differ) {
        out.insert(name);
    }
    return out;
}

/// What the judge goes by, worked out once from a state.
class Judging {
public:
    explicit Judging(const WorldState& s) : s_(s)
    {
        for (std::size_t i = 0; i < s.nodes.size(); ++i) {
            const auto& n = s.nodes[i];
            if (n.live && !n.still_waiting_on_list && !n.list_only) {
                live_.push_back(i);
                live_machines_.insert(n.machine);
            }
        }
        for (std::size_t i = 0; i < s.lives.size(); ++i) {
            for (const auto& m : s.lives[i].machines) {
                life_of_machine_[m] = i;
            }
            for (const auto& c : s.lives[i].calls) {
                calls_by_path_[c.path].push_back(&c);
                if (c.op == StoreOp::DropChangesThrough) {
                    drops_.push_back(&c);
                }
            }
        }
        newest_snapshot();
    }

    [[nodiscard]] const std::vector<std::size_t>& live() const { return live_; }
    [[nodiscard]] bool live_machine(const std::string& m) const { return live_machines_.contains(m); }

    /// Whether ``path`` counts under the founder's final list.
    [[nodiscard]] bool counted(const std::string& path) const
    {
        const auto p = parts_of(path);
        if (p.folder == "admin_keys") {
            return true;
        }
        if (p.folder == "snapshot_index") {
            return path == newest_;
        }
        if (p.folder == "snapshot_parts") {
            return newest_parts_.contains(p.machine);
        }
        const auto it = s_.listed.find(p.machine);
        if (it == s_.listed.end()) {
            return false;
        }
        if (p.folder == "changes") {
            return p.number <= it->second.files_kept;
        }
        if (p.folder == "log") {
            return writes(p.machine);
        }
        return p.folder == "members";
    }

    /// Whether ``machine`` may write now (``Gate``): an editor on the
    /// founder's final list, not removed. Of a log entry, the computer that
    /// wrote it under any machine id it held (``Life::machines``).
    [[nodiscard]] bool writes(const std::string& machine, bool any_id = true) const
    {
        const auto editor = [&](const std::string& m) {
            const auto it = s_.listed.find(m);
            return it != s_.listed.end() && !it->second.removed && it->second.editor;
        };
        if (editor(machine)) {
            return true;
        }
        const auto life = life_of_machine_.find(machine);
        return any_id && life != life_of_machine_.end()
               && std::ranges::any_of(s_.lives[life->second].machines, editor);
    }

    /// Whether ``n`` is to hold what counts of ``folder``: an admin key only where an editor
    /// is, and the newest snapshot only where those there leave out a file it holds. One
    /// counts there as it does for the engine: with all its parts, and while its writer may
    /// write.
    [[nodiscard]] bool wanted(const NodeRead& n, const std::string& folder) const
    {
        if (folder == "admin_keys") {
            return writes(n.machine);
        }
        if (folder != "snapshot_index" && folder != "snapshot_parts") {
            return true;
        }
        seventhslide::sync::FileCounts here;
        for (const auto& [path, counts] : n.store.snapshot_files) {
            if (!writes(parts_of(path).machine, false) || !has_parts(n, path)) {
                continue;
            }
            for (const auto& [machine, files] : counts) {
                here[machine] = std::max(here[machine], files);
            }
        }
        return newest_files_.empty() || seventhslide::sync::of_use(newest_files_, here);
    }

    /// Whether a live store holds a whole copy of ``path``.
    [[nodiscard]] bool held_live(const std::string& path) const
    {
        return std::ranges::any_of(live_, [&](std::size_t i) {
            const auto it = s_.nodes[i].store.files.find(path);
            return it != s_.nodes[i].store.files.end() && it->second;
        });
    }

    /// Every counted file any live store holds whole.
    [[nodiscard]] std::set<std::string> held_counted() const
    {
        std::set<std::string> out;
        for (const auto i : live_) {
            for (const auto& [path, whole] : s_.nodes[i].store.files) {
                if (whole && counted(path)) {
                    out.insert(path);
                }
            }
        }
        return out;
    }

    /// The highest number of ``machine``'s change files any store or call
    /// shows.
    [[nodiscard]] std::int64_t top(const std::string& machine) const
    {
        std::int64_t out = 0;
        for (const auto& n : s_.nodes) {
            for (const auto& [path, whole] : n.store.files) {
                const auto p = parts_of(path);
                if (p.folder == "changes" && p.machine == machine) {
                    out = std::max(out, p.number);
                }
            }
            const auto d = n.store.dropped_through.find(machine);
            if (d != n.store.dropped_through.end()) {
                out = std::max(out, d->second);
            }
        }
        for (const auto& [path, calls] : calls_by_path_) {
            const auto p = parts_of(path);
            if (p.folder == "changes" && p.machine == machine
                && std::ranges::any_of(calls, [](const Call* c) { return is_write(c->op) && made_copy(*c); })) {
                out = std::max(out, p.number);
            }
        }
        return out;
    }

    /// The counted files lost to faults, and what ended them.
    [[nodiscard]] std::vector<LostFile> lost() const
    {
        std::set<std::string> paths;
        for (const auto& [path, calls] : calls_by_path_) {
            if (counted(path) && !held_live(path)
                && std::ranges::any_of(calls, [](const Call* c) { return is_write(c->op) && made_copy(*c); })) {
                paths.insert(path);
            }
        }
        std::vector<LostFile> out;
        for (const auto& path : paths) {
            if (auto file = lost_file(path)) {
                out.push_back(std::move(*file));
            }
        }
        return out;
    }

    [[nodiscard]] static bool made_copy(const Call& c)
    {
        return c.over && (c.threw.empty() || c.fault == Fault::LandedThenFails);
    }

private:
    /// Whether ``n`` holds every part of the snapshot at ``path`` whole.
    [[nodiscard]] static bool has_parts(const NodeRead& n, const std::string& path)
    {
        const auto parts = n.store.snapshot_parts.find(path);
        return parts == n.store.snapshot_parts.end() || std::ranges::all_of(parts->second, [&](const auto& sha256) {
            const auto it = n.store.files.find("snapshot_parts/" + sha256);
            return it != n.store.files.end() && it->second;
        });
    }

    /// The newest whole snapshot a live store holds, and its parts.
    void newest_snapshot()
    {
        std::optional<seventhslide::sync::SnapshotName> best;
        for (const auto i : live_) {
            for (const auto& [path, whole] : s_.nodes[i].store.files) {
                const auto p = parts_of(path);
                // Only one its writer may write (``Gate::snapshot_label``).
                if (p.folder != "snapshot_index" || !whole || !writes(p.machine, false)) {
                    continue;
                }
                const seventhslide::sync::SnapshotName name{p.machine, p.number};
                if (!best || seventhslide::sync::older(*best, name)) {
                    best = name;
                    newest_ = path;
                }
            }
        }
        for (const auto i : live_) {
            const auto it = s_.nodes[i].store.snapshot_parts.find(newest_);
            if (it != s_.nodes[i].store.snapshot_parts.end()) {
                newest_parts_.insert(it->second.begin(), it->second.end());
            }
            const auto files = s_.nodes[i].store.snapshot_files.find(newest_);
            if (files != s_.nodes[i].store.snapshot_files.end()) {
                newest_files_ = files->second;
            }
        }
    }

    /// ``path``, when every copy it had was ended by a fault.
    [[nodiscard]] std::optional<LostFile> lost_file(const std::string& path) const
    {
        const auto& calls = calls_by_path_.at(path);
        const auto p = parts_of(path);
        LostFile file{path, {}, {}};
        struct Copy {
            Time from;
            std::optional<Time> to;
        };
        std::vector<Copy> copies;
        std::set<std::filesystem::path> written;
        for (const auto* c : calls) {
            if (is_write(c->op) && made_copy(*c)) {
                written.insert(c->root);
            }
        }
        // A copy no call wrote, read where none was written: never excused.
        for (const auto* c : calls) {
            if (!written.contains(c->root) && (is_read(c->op) || is_set_aside(c->op))) {
                return std::nullopt;
            }
        }
        for (const auto* c : calls) {
            if (!is_write(c->op) || !made_copy(*c)) {
                continue;
            }
            // Ends at the first event after it after which it is not whole or
            // not there: by whom decides.
            std::optional<std::pair<Time, std::string>> end;
            bool by_fault = false;
            const auto consider = [&](Time at, std::string what, bool fault) {
                if (at >= c->ended && (!end || at < end->first)) {
                    end = std::make_pair(at, std::move(what));
                    by_fault = fault;
                }
            };
            for (const auto* e : calls) {
                if (e->root != c->root || e == c || !e->over) {
                    continue;
                }
                if (is_read(e->op) && (e->fault == Fault::Vanished || e->fault == Fault::Damaged)) {
                    consider(e->begun, fault_name(*e->fault) + " on " + op_name(e->op), true);
                } else if ((e->op == StoreOp::RemovePart || e->op == StoreOp::RemoveSnapshot) && e->answer
                           && *e->answer) {
                    consider(e->ended, "removed (" + op_name(e->op) + ")", false);
                } else if (is_set_aside(e->op)
                           && (e->fault == Fault::Vanished || std::ranges::find(e->still_there, path) == e->still_there.end())) {
                    consider(e->ended, "set aside (" + op_name(e->op) + ")", false);
                }
            }
            if (p.folder == "changes") {
                for (const auto* d : drops_) {
                    const auto dp = parts_of(d->path);
                    if (d->root == c->root && d->over && dp.machine == p.machine && d->through >= p.number
                        && std::ranges::find(d->still_there, path) == d->still_there.end()) {
                        consider(d->ended, "let go of (DropChangesThrough)", false);
                    }
                }
            }
            for (const auto& life : s_.lives) {
                for (const auto& [root, at] : life.let_go) {
                    if (seventhslide::library::sync_root(root) == c->root) {
                        consider(at, "its library let go of (a leave or a removal)", false);
                    }
                }
            }
            if (!end || !by_fault) {
                return std::nullopt;  // the product ended it, or it is there and not whole
            }
            file.ended_by.push_back(c->root.string() + ": " + end->second);
            copies.push_back({c->ended, end->first});
        }
        if (copies.empty()) {
            return std::nullopt;
        }
        // How long it was alone while its writer was connected.
        const auto writer = life_of_machine_.find(p.machine);
        if (writer != life_of_machine_.end()) {
            const auto& ready = s_.lives[writer->second].ready;
            for (std::size_t k = 0; k + 1 < ready.size(); ++k) {
                const auto at = ready[k].first;
                const auto alive = std::ranges::count_if(
                    copies, [&](const Copy& cp) { return cp.from <= at && (!cp.to || at < *cp.to); });
                if (ready[k].second && alive == 1) {
                    file.alone += std::chrono::duration_cast<std::chrono::milliseconds>(ready[k + 1].first - at);
                }
            }
        }
        return file;
    }

    const WorldState& s_;
    std::vector<std::size_t> live_;
    std::set<std::string> live_machines_;
    std::map<std::string, std::size_t> life_of_machine_;
    std::map<std::string, std::vector<const Call*>> calls_by_path_;
    std::vector<const Call*> drops_;
    std::string newest_;
    std::set<std::string> newest_parts_;
    seventhslide::sync::FileCounts newest_files_;
};

std::string join_words(const std::vector<std::string>& words, std::string_view between = ", ")
{
    std::string out;
    for (const auto& w : words) {
        out += (out.empty() ? "" : std::string(between)) + w;
    }
    return out;
}

}  // namespace

std::vector<LostFile> lost_to_fault(const WorldState& state)
{
    return Judging(state).lost();
}

std::vector<std::string> notes(const WorldState& state)
{
    std::vector<std::string> out;
    std::map<std::string, int> window_calls;
    for (std::size_t i = 0; i < state.nodes.size(); ++i) {
        const auto& n = state.nodes[i];
        const auto& life = state.lives[i];
        for (const auto& [path, whole] : n.store.files) {
            if (!whole) {
                out.push_back("damaged copy served: " + n.name + " " + path);
            }
        }
        for (const auto& r : life.refusals) {
            const auto path = store_path(r.name);
            const auto sender = std::ranges::find_if(state.lives, [&](const Life& l) { return l.hello == r.sender; });
            if (sender != state.lives.end() && std::ranges::any_of(sender->touched, [&](const Touched& t) {
                    return t.path == path && t.time <= r.at && t.store == StoreRole::Link && t.fault == Fault::MisRead;
                })) {
                out.push_back("refused after a short read: " + n.name + " " + path + " from " + r.sender);
            }
        }
        if (life.refused > 0 || !life.refusals.empty()) {
            out.push_back("refusals: " + n.name + " " + std::to_string(life.refusals.size()) + " Bad, "
                          + std::to_string(life.refused) + " in all");
        }
        for (const auto& machine : n.leaves_lost) {
            out.push_back("leave that never arrived: " + n.name + " (" + machine + ")");
        }
        if (n.still_waiting_on_list) {
            out.push_back("still waiting on its list in round 0: " + n.name + ", not judged then");
        }
        for (const auto& [op, count] : life.window_calls) {
            window_calls[op_name(op)] += count;
        }
    }
    std::string calls;
    for (const auto& [op, count] : window_calls) {
        calls += (calls.empty() ? "" : ", ") + op + " " + std::to_string(count);
    }
    if (!calls.empty()) {
        out.push_back("store calls on the window's thread, up to the heal: " + calls);
    }
    return out;
}

std::vector<Finding> judge(const WorldState& state)
{
    const Judging j(state);
    std::vector<Finding> out;
    const auto add = [&](Cause cause, const std::string& node, std::string what, std::string detail) {
        Finding f{cause, node, std::move(what), std::move(detail), false};
        if (std::ranges::none_of(out, [&](const Finding& had) { return had.same(f); })) {
            out.push_back(std::move(f));
        }
    };
    for (const auto& t : state.thrown) {
        add(Cause::ThrownOutOfLoop, "", "event " + std::to_string(t.event), t.what);
    }
    for (const auto& [node, why] : state.never_quiet) {
        add(Cause::NeverQuiet, node, "", why);
    }
    // With no list to go by, nobody is live: said, not passed. But where its disk
    // lost an entry that no other computer holds, none can bring it back.
    if (!state.list_unreadable.empty()) {
        add(Cause::FounderListUnreadable, "founder", "", state.list_unreadable);
        const bool gone = std::ranges::any_of(state.lives.front().touched, [&](const Touched& t) {
            return (t.fault == Fault::Damaged || t.fault == Fault::Vanished) && t.path.starts_with("members/")
                   && std::ranges::none_of(state.nodes, [&](const NodeRead& n) {
                          const auto it = n.store.files.find(t.path);
                          // Another that cannot be read may have it.
                          return (!n.store.unreadable.empty() && &n != &state.nodes.front())
                                 || (it != n.store.files.end() && it->second);
                      });
        });
        for (auto& f : out) {
            f.explained = f.explained || (gone && f.cause != Cause::ThrownOutOfLoop);
        }
    }
    const auto lost = j.lost();
    std::set<std::string> lost_paths;
    for (const auto& l : lost) {
        lost_paths.insert(l.path);
    }

    // What one live store holds that another lacks.
    bool stores_differ = false;
    for (const auto& path : j.held_counted()) {
        const auto p = parts_of(path);
        for (const auto i : j.live()) {
            const auto& n = state.nodes[i];
            const auto it = n.store.files.find(path);
            if (it != n.store.files.end() && it->second) {
                continue;
            }
            if (p.folder == "changes") {
                const auto d = n.store.dropped_through.find(p.machine);
                if (d != n.store.dropped_through.end() && d->second >= p.number) {
                    continue;
                }
            }
            if (!j.wanted(n, p.folder)) {
                continue;
            }
            // Damaged on its own disk after it was taken in: nothing reads it there again but
            // to send it, and whoever asks for it takes it from another (``notes``). A locked
            // admin key is read to unlock it too, which is to say that it is damaged.
            if (it != n.store.files.end()
                && (p.folder == "log" || (p.folder == "admin_keys" && n.store.says_key_damaged)
                    || (p.folder == "changes" && n.applied.contains(p.machine) && n.applied.at(p.machine) >= p.number))
                && std::ranges::any_of(state.lives[i].touched, [&](const Touched& t) {
                       return t.fault == Fault::Damaged && t.path == path;
                   })) {
                continue;
            }
            stores_differ = true;
            add(Cause::StoresDiffer, n.name, path,
                it != n.store.files.end() ? "held, not whole" : (n.store.unreadable.empty() ? "" : n.store.unreadable));
        }
    }

    // With no whole copy of the admin's key left, nobody can do the admin's work.
    for (const auto i : j.live()) {
        const auto& n = state.nodes[i];
        for (const auto& [path, whole] : n.store.files) {
            if (n.store.says_key_damaged && !whole && parts_of(path).folder == "admin_keys" && !j.held_live(path)) {
                add(Cause::StoresDiffer, n.name, path, "held, and whole nowhere");
            }
        }
    }

    // What a live member applied, and what it can no longer get.
    std::set<std::pair<std::string, std::string>> let_go_needed;
    for (const auto i : j.live()) {
        const auto& n = state.nodes[i];
        if (!n.joined) {
            continue;
        }
        for (const auto& [machine, listed] : state.listed) {
            const auto had = n.applied.contains(machine) ? n.applied.at(machine) : 0;
            const auto next = had + 1;
            if (next > std::min(j.top(machine), listed.files_kept)) {
                continue;
            }
            const auto path = "changes/" + machine + "/" + std::to_string(next);
            if (j.held_live(path)) {
                continue;
            }
            const bool all_let_go = std::ranges::all_of(j.live(), [&](std::size_t k) {
                const auto d = state.nodes[k].store.dropped_through.find(machine);
                return d != state.nodes[k].store.dropped_through.end() && d->second >= next;
            });
            const bool in_snapshot = std::ranges::any_of(n.store.snapshot_files, [&](const auto& snap) {
                const auto f = snap.second.find(machine);
                return f != snap.second.end() && f->second >= next;
            });
            if (all_let_go && !in_snapshot) {
                let_go_needed.insert({n.name, machine});
                Finding f{Cause::LetGoNeeded, n.name, path, "applied " + std::to_string(had), lost_paths.contains(path)};
                out.push_back(std::move(f));
            }
        }
    }

    // Stores alike, what was applied differs, or is left.
    std::vector<std::size_t> joined;
    for (const auto i : j.live()) {
        if (state.nodes[i].joined) {
            joined.push_back(i);
        }
    }
    if (!stores_differ) {
        std::map<std::string, std::int64_t> most;
        for (const auto i : joined) {
            for (const auto& [m, n] : state.nodes[i].applied) {
                most[m] = std::max(most[m], n);
            }
        }
        for (const auto i : joined) {
            const auto& n = state.nodes[i];
            for (const auto& [m, top] : most) {
                const auto had = n.applied.contains(m) ? n.applied.at(m) : 0;
                if (had >= top || let_go_needed.contains({n.name, m})) {
                    continue;
                }
                const auto path = "changes/" + m + "/" + std::to_string(had + 1);
                Finding f{Cause::AppliedDiffer, n.name, m,
                          "applied " + std::to_string(had) + " of " + std::to_string(top), lost_paths.contains(path)};
                if (std::ranges::none_of(out, [&](const Finding& had_f) { return had_f.same(f); })) {
                    out.push_back(std::move(f));
                }
            }
            if (n.unsent) {
                add(Cause::AppliedDiffer, n.name, "unsent", "");
            }
            if (!n.refused.empty()) {
                add(Cause::AppliedDiffer, n.name, "refused", join_words(n.refused));
            }
            if (!n.waits.empty()) {
                add(Cause::AppliedDiffer, n.name, "waits", join_words(n.waits));
            }
        }
    }

    for (const auto i : j.live()) {
        const auto& n = state.nodes[i];
        if (!n.joined) {
            add(Cause::NotJoined, n.name, "", n.problem);
        }
    }
    for (const auto& n : state.nodes) {
        if (n.unlisted) {
            // Where a disk lost the entry it joined by, it takes another invite.
            const auto own = "members/" + n.machine + "/";
            const bool lost_entry = std::ranges::any_of(state.lives, [&](const Life& life) {
                return std::ranges::any_of(life.touched, [&](const Touched& t) {
                    return (t.fault == Fault::Damaged || t.fault == Fault::Vanished) && t.path.starts_with(own);
                });
            });
            out.push_back({Cause::NotJoined, n.name, "not on the founder's list", "", lost_entry});
            // Until then no member lets it in.
            for (auto& f : out) {
                f.explained = f.explained
                              || (lost_entry && f.cause == Cause::NeverQuiet && f.node == n.name
                                  && f.detail == "no ready connection to a live member");
            }
        }
    }

    // Records, between each two members that applied the same.
    for (std::size_t a = 0; a < joined.size(); ++a) {
        const auto& first = state.nodes[joined[a]];
        if (!first.library) {
            continue;
        }
        for (std::size_t b = a + 1; b < joined.size(); ++b) {
            const auto& other = state.nodes[joined[b]];
            if (!other.library || other.applied != first.applied) {
                continue;
            }
            if (other.state.records != first.state.records || other.state.values != first.state.values
                || other.state.deletes != first.state.deletes) {
                add(Cause::RecordsDiffer, other.name, "state", "against " + first.name);
            }
            int said = 0;
            for (const auto& name : differing(*first.library, *other.library)) {
                if (++said <= 5) {
                    add(Cause::RecordsDiffer, other.name, name, "against " + first.name);
                }
            }
        }
    }

    // What an editor held, and what still waits.
    for (const auto i : joined) {
        const auto& n = state.nodes[i];
        for (const auto& [machine, kept] : state.kept) {
            const auto listed = state.listed.find(machine);
            const auto counts = listed == state.listed.end() ? 0 : std::min(kept, listed->second.files_kept);
            const auto had = n.applied.contains(machine) ? n.applied.at(machine) : 0;
            if (had < counts) {
                const auto path = "changes/" + machine + "/" + std::to_string(had + 1);
                out.push_back({Cause::Lost, n.name, machine,
                               "holds " + std::to_string(had) + " of " + std::to_string(counts),
                               lost_paths.contains(path)});
            }
        }
        for (const auto& [uid, song] : state.songs) {
            const auto here = n.songs.find(uid);
            if (here != n.songs.end() && (song.title.empty() || here->second == song.title)) {
                continue;
            }
            // It has none of that computer's files from a lost one on.
            const bool file_lost = std::ranges::any_of(song.machines, [&](const auto& machine) {
                const auto had = n.applied.contains(machine) ? n.applied.at(machine) : 0;
                return lost_paths.contains("changes/" + machine + "/" + std::to_string(had + 1));
            });
            out.push_back({Cause::Lost, n.name, song.edit,
                           here == n.songs.end() ? "" : "called " + here->second + ", not " + song.title, file_lost});
        }
        for (const auto& path : n.missing) {
            if (std::ranges::any_of(joined, [&](const auto other) { return state.nodes[other].media.contains(path); })) {
                add(Cause::Waits, n.name, path, "another computer has it");
            }
        }
        // Some of the media files its edits name are on no computer.
        if (n.words != "Up to date." && !(n.words.starts_with("Waiting for ") && n.words.ends_with(" media file(s)."))) {
            add(Cause::Waits, n.name, "", n.words);
        }
        if (!n.snapshot_problem.empty()) {
            add(Cause::Waits, n.name, "no snapshot", n.snapshot_problem);
        }
    }
    for (const auto& [node, why] : state.told_wrongly) {
        add(Cause::Waits, node, "told to join again", why);
    }
    for (const auto& [node, why] : state.silent) {
        add(Cause::Waits, node, "said nothing", why);
    }
    for (const auto& [node, why] : state.never_still) {
        add(Cause::NeverStill, node, "", why);
    }
    for (const auto& n : state.nodes) {
        if (!n.list_only || !n.live) {
            continue;
        }
        if (n.more_than_the_list) {
            add(Cause::ListWrong, n.name, "more than the list", "");
        }
        if (n.store.entries != state.nodes.front().store.entries) {
            add(Cause::ListWrong, n.name, "another list",
                std::to_string(n.store.entries.size()) + " entries of "
                    + std::to_string(state.nodes.front().store.entries.size()));
        }
    }

    // What is left, after the heal.
    for (const auto& n : state.nodes) {
        if (n.still_waiting_on_list) {
            continue;
        }
        if (n.live && (!n.trouble.empty() || !n.problem.empty())) {
            add(Cause::TroubleLeft, n.name, "", n.trouble.empty() ? n.problem : n.trouble);
        } else if (n.not_held) {
            add(Cause::TroubleLeft, n.name, "", "the library is not held");
        }
    }

    // Bad refusals of what an honest member wrote.
    for (std::size_t i = 0; i < state.lives.size(); ++i) {
        const auto& life = state.lives[i];
        for (const auto& r : life.refusals) {
            const auto path = store_path(r.name);
            const auto p = parts_of(path);
            const bool written_by = p.folder == "changes" || p.folder == "members" || p.folder == "log"
                                    || p.folder == "snapshot_index";
            if (!written_by || !j.live_machine(p.machine)
                || ((p.folder == "log" || p.folder == "snapshot_index") && !j.writes(p.machine, false))) {
                continue;
            }
            const auto listed = state.listed.find(p.machine);
            if (listed == state.listed.end()
                || (p.folder == "changes" && p.number > listed->second.files_kept)) {
                continue;
            }
            // Its log and snapshots can come before the list that says it is an editor
            // now: they are asked for again with that list.
            if (state.made_editors.contains(p.machine)
                && r.why.find("it is from a computer that may not write ") != std::string::npos) {
                continue;
            }
            const auto sender = std::ranges::find_if(state.lives, [&](const Life& l) { return l.hello == r.sender; });
            // A short read the sender's link sent excuses a refusal on the same
            // connection: none of the refuser's to the sender closed between.
            const auto closed_between = [&](Time from) {
                return std::ranges::any_of(life.closed_at, [&](const auto& c) {
                    return c.first == r.sender && c.second >= from && c.second <= r.at;
                });
            };
            const bool excused = sender != state.lives.end()
                                 && std::ranges::any_of(sender->touched, [&](const Touched& t) {
                                        if (t.path != path || t.time > r.at) {
                                            return false;
                                        }
                                        return t.fault == Fault::Damaged
                                               || (t.store == StoreRole::Link
                                                   && (t.fault == Fault::MisRead || t.fault == Fault::Vanished)
                                                   && !closed_between(t.time));
                                    });
            if (!excused) {
                add(Cause::RefusedHonest, life.name, path, "from " + r.sender);
            }
        }
        for (const auto& why : life.closes) {
            if (why.find("could not be read") != std::string::npos
                || why.find("could not be written") != std::string::npos
                || why.find("could not note the files") != std::string::npos) {
                add(Cause::ClosedOnStore, life.name, "", why);
            }
        }
    }
    return out;
}

std::vector<Judged> classify(const std::vector<std::vector<Finding>>& rounds, const std::vector<Finding>& drop)
{
    std::vector<Judged> out;
    const auto in = [](const std::vector<Finding>& findings, const Finding& f) {
        return std::ranges::find_if(findings, [&](const Finding& g) { return g.same(f); });
    };
    const auto take = [&](const Finding& f) {
        if (std::ranges::any_of(out, [&](const Judged& j) { return j.finding.same(f); })) {
            return;
        }
        Judged j;
        j.finding = f;
        for (std::size_t r = 0; r < rounds.size(); ++r) {
            if (const auto it = in(rounds[r], f); it != rounds[r].end()) {
                j.rounds.push_back(static_cast<int>(r));
                j.finding = *it;  // as last seen
            }
        }
        if (const auto it = in(drop, f); it != drop.end()) {
            j.in_drop = true;
            j.finding = *it;
        }
        const int last = static_cast<int>(rounds.size()) - 1;
        const auto seen_in = [&](int r) { return std::ranges::find(j.rounds, r) != j.rounds.end(); };
        // The first rule that fits.
        if (j.in_drop && seen_in(last)) {
            j.seen = Seen::End;
        } else if (j.in_drop) {
            j.seen = Seen::AfterDrop;
        } else if (seen_in(last) && last >= 1 && seen_in(last - 1)) {
            j.seen = Seen::StallUntilReconnect;
        } else if (!seen_in(last) && !j.rounds.empty() && j.rounds.front() == 0
                   && j.rounds.back() == static_cast<int>(j.rounds.size()) - 1) {
            j.seen = Seen::StallUntilNudge;
        } else {
            j.seen = Seen::Flapping;
        }
        out.push_back(std::move(j));
    };
    for (const auto& round : rounds) {
        for (const auto& f : round) {
            take(f);
        }
    }
    for (const auto& f : drop) {
        take(f);
    }
    return out;
}

std::vector<Judged> SeedResult::counted() const
{
    std::vector<Judged> out;
    for (const auto& j : judged) {
        if (!j.finding.explained) {
            out.push_back(j);
        }
    }
    return out;
}

// ---- Running ----

namespace {

/// A line logged while a world runs.
struct Line {
    Time at;
    QtMsgType type = QtDebugMsg;
    std::string category;
    std::string text;
};

/// What a world logs, from any thread: kept in memory, never printed as it
/// comes. One world at a time.
class WorldLog {
public:
    WorldLog()
    {
        ensure_qt_application();
        instance().store(this);
        previous_ = qInstallMessageHandler(&take);
        QLoggingCategory::setFilterRules(QStringLiteral("seventhslide.link.debug=true"));
    }
    ~WorldLog()
    {
        QLoggingCategory::setFilterRules(QString());
        qInstallMessageHandler(previous_);
        instance().store(nullptr);
    }
    WorldLog(const WorldLog&) = delete;
    WorldLog& operator=(const WorldLog&) = delete;

    /// The Bad refusals logged by the computer saying ``hello``.
    [[nodiscard]] std::vector<Refusal> refusals(const std::string& hello) const
    {
        const std::lock_guard lock(mutex_);
        const auto it = refusals_.find(hello);
        return it == refusals_.end() ? std::vector<Refusal>{} : it->second;
    }
    /// When a line ``matches`` takes (its category, ": ", its text) was
    /// first logged, of those kept.
    [[nodiscard]] std::optional<Time> first(const std::function<bool(const std::string&)>& matches) const
    {
        const std::lock_guard lock(mutex_);
        for (const auto& l : lines_) {
            if (matches(l.category + ": " + l.text)) {
                return l.at;
            }
        }
        return std::nullopt;
    }
    /// The lines up to ``until``, the last ``most`` of them.
    [[nodiscard]] std::string lines(Time start, Time until, std::size_t most) const
    {
        const std::lock_guard lock(mutex_);
        std::vector<const Line*> kept;
        for (const auto& l : lines_) {
            if (l.at <= until) {
                kept.push_back(&l);
            }
        }
        std::ostringstream out;
        const auto from = kept.size() > most ? kept.size() - most : 0;
        if (from > 0) {
            out << "  (" << from << " lines before these left out)\n";
        }
        for (auto k = from; k < kept.size(); ++k) {
            const auto& l = *kept[k];
            out << "  +" << std::fixed << std::setprecision(3)
                << std::chrono::duration<double>(l.at - start).count() << "s " << l.category << ": " << l.text << "\n";
        }
        return out.str();
    }

private:
    /// Read on whichever thread logs, set on the test's.
    static std::atomic<WorldLog*>& instance()
    {
        static std::atomic<WorldLog*> log = nullptr;
        return log;
    }
    static void take(QtMsgType type, const QMessageLogContext& context, const QString& text)
    {
        auto* self = instance().load();
        if (self == nullptr) {
            return;
        }
        const std::string category = context.category != nullptr ? context.category : "";
        if (category.starts_with("seventhslide.link") || category.starts_with("seventhslide.sync")
            || type >= QtWarningMsg) {
            self->keep({std::chrono::steady_clock::now(), type, category, text.toStdString()});
        }
        if ((type == QtCriticalMsg || type == QtFatalMsg) && self->previous_ != nullptr) {
            self->previous_(type, context, text);
        }
    }
    void keep(Line line)
    {
        static const std::regex k_bad(R"(^(\S+) refused (\S+) of (\S+) from (\S+) : )");
        const std::lock_guard lock(mutex_);
        std::smatch m;
        if (line.category == "seventhslide.link" && std::regex_search(line.text, m, k_bad)) {
            refusals_[m[1].str()].push_back({line.at, m[2].str(), m[4].str(), m.suffix().str()});
        }
        lines_.push_back(std::move(line));
        if (lines_.size() > k_most_lines) {
            lines_.pop_front();
        }
    }

    static constexpr std::size_t k_most_lines = 400000;
    QtMessageHandler previous_ = nullptr;
    mutable std::mutex mutex_;
    std::deque<Line> lines_;
    std::map<std::string, std::vector<Refusal>> refusals_;
};

}  // namespace

struct World::Impl {
    /// One computer, as the world follows it.
    struct Slot {
        std::unique_ptr<NodeHost> host;
        enum class State : std::uint8_t { Fresh, Member, Gone } state = State::Fresh;
        bool founder = false;
        bool signage = false;
        /// Its library folder as it was when it was last started again.
        std::filesystem::path copy;
        /// The song each edit here added, by uid: which edit, and the title given it here
        /// last, empty where that may not have been sent. All are to hold them at the end.
        struct Song {
            int edit = 0;
            std::string title;
        };
        std::map<std::string, Song> songs;
        /// Its library folder was put back since it joined.
        bool was_put_back = false;
        /// The syncs of its library since it was last looked at.
        int syncs = 0;
        Time words_looked;
        /// Since when it has said that it is up to date, though it waits.
        std::optional<Time> silent_since;
        /// The window's connection to its library now.
        std::optional<Database> window;
        int folders = 0;
        /// The library whose signals are followed.
        LibrarySync* followed = nullptr;
        /// How many syncs in a row its library found its member list could
        /// not be read (its problem says so, ``list_unreadable_problem``), or a
        /// file (``Report::unread``), and when the last did: its own retry is due a while after.
        int list_tries = 0;
        Time list_tried;
        int join_looks_moved = 0;
        /// The machine id each of its leaves left under.
        std::vector<std::string> leaves;
        std::vector<std::string> machines;
        std::vector<std::string> closes;
        std::vector<std::pair<std::string, Time>> closed_at;
        /// The rule of a fault that stops it (``stops_it``), armed; -1 for none. Once it fires, the
        /// computer is started again (``tick``).
        int landed_rule = -1;
        /// It was started again so since the last Restart event.
        bool landed_restarted = false;
        /// Its stores' calls on the window's thread at the heal.
        std::map<StoreOp, int> window_calls;
        int refused = 0;
        std::vector<std::pair<std::filesystem::path, Time>> let_go;
        std::vector<std::pair<Time, bool>> ready;
        /// The Held rules on its plan, removed at a restart.
        std::vector<int> held_rules;
        /// Its list said last that what it edits counts.
        bool may_write = false;
        bool not_held = false;
    };

    /// What ends after some events: a pause, a fault, a hold.
    struct Later {
        std::size_t at = 0;
        std::function<void()> act;
    };

    Script script;
    WorldLog log;
    seventhslide::test::TempDir dir;
    std::vector<Slot> nodes;
    std::string uid;
    std::optional<seventhslide::crypto::SigningKey> admin;
    std::vector<Later> later;
    std::vector<std::string> outcomes;
    std::vector<Thrown> thrown;
    Time start = std::chrono::steady_clock::now();
    std::vector<Time> round_ends;
    /// The computer the last fault was on: a Restart that follows a
    /// fault that stops it is of it.
    int last_fault = 0;
    /// The computers on one side of a split; none when there is none.
    std::set<std::string> split;
    std::map<std::string, std::int64_t> kept;
    std::map<std::string, std::string> silent;
    std::map<std::string, std::string> told_wrongly;
    /// How many events of each kind were done.
    std::map<std::string, int> events_done;
    /// The machine ids of those made an editor on the way.
    std::set<std::string> made_editors;
    /// What computers did at the heal because their words said so.
    std::vector<std::string> followed_words;
    bool healed = false;
    /// When the world's deadline ends (``WorldConfig::deadline_ms``), and
    /// the part of it the events leave for ``finish``.
    std::optional<Time> end_by;
    int end_reserve_ms = 0;

    explicit Impl(Script s) : script(std::move(s))
    {
        if (script.config.deadline_ms > 0) {
            const int whole = seventhslide::test::scaled(script.config.deadline_ms);
            end_by = start + std::chrono::milliseconds(whole);
            end_reserve_ms = whole / 3;
        }
        NodeTimes times;
        times.snapshot_after = script.snapshot_after;
        times.now_and_then_ms =
            script.prune_every_sync ? 0 : std::chrono::milliseconds(std::chrono::hours(24 * 365)).count();
        times.join_wait_ms = script.config.join_wait_ms;
        for (int i = 0; i < script.nodes + (script.signage ? 1 : 0); ++i) {
            Slot slot;
            slot.founder = i == 0;
            slot.signage = i == script.nodes;
            times.signage = slot.signage;
            const auto name = slot.founder   ? std::string("founder")
                              : slot.signage ? std::string("signage")
                                             : "node" + std::to_string(i);
            times.fault_seed = splitmix((static_cast<std::uint64_t>(script.seed) << 8) | static_cast<std::uint64_t>(i));
            slot.host = std::make_unique<NodeHost>(name, dir.path / name, times);
            nodes.push_back(std::move(slot));
        }
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            auto& slot = nodes[i];
            slot.host->on_start = [this, i] { follow_node(i); };
            REQUIRE(slot.host->start(within(ms(5000))));
        }
    }

    ~Impl()
    {
        later.clear();  // a fault's scope ends while its plan is there
        for (auto& slot : nodes) {
            slot.host->faults().clear();
        }
        for (auto& slot : nodes) {
            slot.window.reset();
            slot.host.reset();
        }
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    [[nodiscard]] int ms(int scaled_ms) const { return seventhslide::test::scaled(scaled_ms); }
    /// What is left of the deadline, in ms; a minute when there is none.
    [[nodiscard]] int left() const
    {
        if (!end_by) {
            return 60000;
        }
        const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(*end_by - std::chrono::steady_clock::now());
        return static_cast<int>(std::max<std::int64_t>(0, rest.count()));
    }
    /// A wait of ``most`` ms, within the deadline: the third of it kept
    /// for ``finish`` is not taken.
    [[nodiscard]] int within(int most) const
    {
        return end_by ? std::clamp(left() - end_reserve_ms, 1, most) : most;
    }
    /// What the deadline keeps back from ``finish`` for reading, judging and
    /// saying.
    static constexpr int k_said_ms = 10000;
    [[nodiscard]] std::filesystem::path root_of(const Slot& s) const
    {
        return s.host->root(uid).value_or(std::filesystem::path());
    }
    [[nodiscard]] LibrarySync* lib(const Slot& s) const { return s.host->running() ? s.host->library(uid) : nullptr; }

    /// The node's connections are followed for what the judge reads.
    void follow_node(std::size_t i)
    {
        auto& node = nodes[i].host->node();
        QObject::connect(&node.link(), &seventhslide::link::Link::refused, &node, [this, i] { ++nodes[i].refused; });
        QObject::connect(&node.link(), &seventhslide::link::Link::peer_closed, &node,
                         [this, i](seventhslide::link::Peer* peer, const QString& why) {
                             nodes[i].closes.push_back(why.toStdString());
                             nodes[i].closed_at.emplace_back(peer->machine(), std::chrono::steady_clock::now());
                         });
        QObject::connect(
            &node.link(), &seventhslide::link::Link::peer_ready, &node, [this, i] { keep_apart(i); },
            Qt::QueuedConnection);
        nodes[i].followed = nullptr;
    }

    /// Computer ``i``'s connections across the split are closed.
    void keep_apart(std::size_t i)
    {
        if (split.empty() || !nodes[i].host->running()) {
            return;
        }
        const bool side = split.contains(nodes[i].host->hello());
        const auto peers = nodes[i].host->node().link().peers();
        for (auto* p : peers) {
            if (p->ready() && split.contains(p->machine()) != side) {
                p->close(QStringLiteral("split"));
            }
        }
    }

    /// The library held now is followed: each sync that found its list
    /// could not be read, and the one that found it could. Its problem is
    /// the list's (``list_unreadable_problem``) exactly while its thread
    /// waits for the list's retry: every sync sets it, and each ends in
    /// ``reportChanged``.
    void follow_library(Slot& s)
    {
        auto* l = lib(s);
        if (l == nullptr || l == s.followed) {
            return;
        }
        s.followed = l;
        s.list_tries = 0;
        QObject::connect(l, &LibrarySync::listReadable, l, [&s] { s.list_tries = 0; });
        // Found between two syncs: its retry is due as after a first one that failed.
        QObject::connect(&l->files(), &seventhslide::link::LibraryStore::not_all_read, l, [&s] {
            if (s.list_tries == 0) {
                s.list_tries = 1;
                s.list_tried = std::chrono::steady_clock::now();
            }
        });
        QObject::connect(l, &LibrarySync::turn_ended, l, [&s] { ++s.syncs; });
        QObject::connect(l, &LibrarySync::reportChanged, l, [&s, l] {
            if (l->report().unread || list_unreadable_problem(l->report().problem)) {
                ++s.list_tries;
                s.list_tried = std::chrono::steady_clock::now();
            } else {
                s.list_tries = 0;
            }
        });
    }

    /// When ``s``'s library's own retry of its list is due: as
    /// ``LibrarySync::follow_list`` times it, from the last sync that could
    /// not read it.
    [[nodiscard]] static Time list_retry_due(const Slot& s)
    {
        int interval = k_list_retry_first_ms;
        for (int k = 1; k < s.list_tries && interval < k_list_retry_most_ms; ++k) {
            interval = std::min(interval * 2, k_list_retry_most_ms);
        }
        return s.list_tried + std::chrono::milliseconds(interval);
    }

    /// The window's connection to ``s``'s library, opened once its thread
    /// has opened it; null before.
    Database* window(Slot& s)
    {
        auto* l = lib(s);
        if (l == nullptr || s.signage) {
            return nullptr;
        }
        if (!s.window) {
            if (!l->report().opened) {
                return nullptr;
            }
            s.window.emplace(Database::open_file(seventhslide::library::database_file(l->root())));
        }
        return &*s.window;
    }

    void found()
    {
        auto& f = nodes[0];
        const auto root = f.host->dir() / ("library-" + std::to_string(++f.folders));
        std::filesystem::create_directories(root);
        auto& window = f.window.emplace(Database::open_file(seventhslide::library::database_file(root)));
        seventhslide::db::ensure_schema(window);
        RandomEdits(script.seed).fill(window);
        for (int i = 0; i < 4; ++i) {
            const auto name = "p" + std::to_string(i) + ".png";
            const auto images = seventhslide::library::media_root(root) / "images";
            std::filesystem::create_directories(images);
            std::ofstream(images / name, std::ios::binary) << "image " << name;  // as ``add_image`` writes one
        }
        uid = seventhslide::db::library_uid(window);
        const auto founded = node_fixture::put_online(*f.host, uid, root, within(ms(20000)));
        REQUIRE(founded.has_value());
        admin = founded->admin;
        f.state = Slot::State::Member;
        f.machines.push_back(lib(f)->machine());
        follow_library(f);
        REQUIRE(f.host->says_address(within(ms(20000))));
        if (script.signage) {
            const auto what = join(nodes.back(), seventhslide::sync::Role::Signage);
            INFO(what);
            REQUIRE(nodes.back().state == Slot::State::Member);
        }
    }

    /// ``s`` joins as ``role`` by an invite of the founder's, in a folder of its own.
    std::string join(Slot& s, seventhslide::sync::Role role)
    {
        release(s);
        const auto root = s.host->dir() / ("library-" + std::to_string(++s.folders));
        const auto joined = node_fixture::join_by_invite(*nodes[0].host, uid, *admin, *s.host, root, within(ms(10000)), role);
        if (joined.library == nullptr) {
            return s.host->name() + " did not join: " + joined.problem;
        }
        s.window.reset();
        s.copy.clear();
        s.state = Slot::State::Member;
        s.not_held = false;
        s.was_put_back = false;
        s.machines.push_back(joined.library->machine());
        follow_library(s);
        return s.host->name() + (role == seventhslide::sync::Role::Viewer ? " as a viewer" : "");
    }

    /// The founder does admin ``request`` as its window does: why not; empty when it did.
    std::string admin_work(nlohmann::json request)
    {
        auto* f = lib(nodes[0]);
        if (f == nullptr) {
            return "the founder does not hold the library";
        }
        release(nodes[0]);
        request["password"] = link_fixture::k_passphrase;
        std::optional<nlohmann::json> reply;
        f->admin(std::move(request), [&reply](nlohmann::json r) { reply = std::move(r); });
        // Waited for to its end: it is answered here.
        if (!seventhslide::test::wait_until([&] { return reply.has_value(); }, ms(60000))) {
            throw std::runtime_error("The founder's admin work was never answered");
        }
        return reply->value("ok", false) ? "" : "the founder did not: " + reply->value("error", std::string());
    }

    /// What the server's status would say of ``s``'s library.
    /// What the server's status has of the library at ``s``.
    nlohmann::json status_of(const Slot& s) const
    {
        const auto status = s.host->node().status();
        for (const auto& one : status["libraries"]) {
            if (one["uid"] == uid) {
                return one;
            }
        }
        return nlohmann::json::object();
    }
    std::string words(const Slot& s) const { return seventhslide::server::describe_library_state(status_of(s)); }

    /// ``s`` waits for the others and says that it is up to date: noted.
    void look_for_silence(Slot& s, Time now)
    {
        const auto* l = lib(s);
        if (s.signage || l == nullptr || l->busy() || now - s.words_looked < std::chrono::milliseconds(500)) {
            return;
        }
        s.words_looked = now;
        const auto report = l->report();
        const bool synced = !report.end || *report.end == seventhslide::sync::Outcome::End::Synced;
        // While more is on its way, nothing is said of a wait.
        const auto status = status_of(s);
        if ((synced && report.waits.empty()) || status.value("more_comes", false)
            || seventhslide::server::describe_library_state(status) != "Up to date.") {
            s.silent_since.reset();
            return;
        }
        s.silent_since = s.silent_since.value_or(now);
        if (now - *s.silent_since >= std::chrono::milliseconds(ms(k_silence_ms))) {
            silent[s.host->name()] = "end " + std::to_string(report.end ? static_cast<int>(*report.end) : -1) + ", "
                                     + std::to_string(report.waits.size()) + " waits, for "
                                     + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                          now - *s.silent_since)
                                                          .count())
                                     + " ms";
        }
    }

    /// The computers ``fits`` lets the event be done to; the event's target
    /// is one of them.
    std::optional<int> pick(int target, const std::function<bool(const Slot&)>& fits) const
    {
        std::vector<int> those;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (fits(nodes[i])) {
                those.push_back(static_cast<int>(i));
            }
        }
        if (those.empty()) {
            return std::nullopt;
        }
        return those[static_cast<std::size_t>(target) % those.size()];
    }

    /// Between events: a computer whose change file landed as it stopped
    /// started again, a joining computer's wait moved on each time it looks,
    /// and who is connected noted.
    void tick()
    {
        const auto now = std::chrono::steady_clock::now();
        for (auto& s : nodes) {
            if (!s.host->running()) {
                continue;
            }
            if (s.landed_rule >= 0 && s.host->faults().fired(s.landed_rule) > 0) {
                s.held_rules.push_back(std::exchange(s.landed_rule, -1));
                s.landed_restarted = true;
                ++events_done["stopped"];
                const auto what = restart(s);
                std::ostringstream line;
                line << "+" << std::fixed << std::setprecision(3)
                     << std::chrono::duration<double>(now - start).count() << "s " << s.host->name()
                     << " stopped at its store: started again" << what;
                outcomes.push_back(line.str());
            }
            follow_library(s);
            auto* l = lib(s);
            if (l != nullptr && !s.machines.empty() && s.machines.back() != l->machine()) {
                s.machines.push_back(l->machine());
            }
            if (script.config.move_join_clocks && l != nullptr && !l->report().arrived
                && s.host->join_looks() > s.join_looks_moved) {
                s.join_looks_moved = s.host->join_looks();
                s.host->clock().advance(ms(script.config.join_wait_ms));
            }
            look_for_silence(s, now);
            const auto& peers = s.host->node().link().peers();
            s.ready.emplace_back(now, std::ranges::any_of(peers, [](const auto* p) { return p->ready(); }));
        }
    }

    /// Run the world for ``gap`` ms, looking after it as it goes.
    void pass(int gap)
    {
        tick();
        for (int left = gap; left > 0; left -= 50) {
            // The time between events is the scenario.
            seventhslide::test::run_events_for(std::min(50, left));
            tick();
        }
    }

    /// Wait until ``done``, looking after the world, for ``most`` ms at most.
    bool wait_for(const std::function<bool()>& done, int most)
    {
        return seventhslide::test::wait_until(
            [&] {
                tick();
                return done();
            },
            most);
    }

    /// Run what is due at event ``i``.
    void run_later(std::size_t i)
    {
        std::vector<Later> due;
        std::erase_if(later, [&](Later& l) {
            if (l.at <= i) {
                due.push_back(std::move(l));
                return true;
            }
            return false;
        });
        for (auto& l : due) {
            l.act();
        }
    }

    std::string apply(std::size_t i)
    {
        const auto& e = script.events[i];
        const auto member = [&](const Slot& s) { return s.state == Slot::State::Member && lib(s) != nullptr; };
        const auto joined_one = [&](const Slot& s) { return !s.founder && !s.signage && member(s); };
        switch (e.kind) {
        case EventKind::Edit: {
            for (auto& s : nodes) {
                // Known until its list says otherwise: not that it cannot be read now.
                const auto list = member(s) ? lib(s)->members() : std::nullopt;
                s.may_write = list ? list->may_write(lib(s)->machine()) : s.may_write;
            }
            const auto at = pick(e.target, [&](const Slot& s) {
                return member(s) && lib(s)->report().shared && s.may_write;
            });
            if (!at) {
                return "skipped: no computer has the library to edit";
            }
            auto& s = nodes[static_cast<std::size_t>(*at)];
            auto* db = window(s);
            if (db == nullptr) {
                return "skipped: " + s.host->name() + "'s library is not open yet";
            }
            RandomEdits edits(edit_seed(script.seed, i));
            edits.deletes = false;
            edits.edit(*db, seventhslide::library::media_root(root_of(s)));
            if (edits.below(3) == 0) {
                edits.add_image(*db, seventhslide::library::media_root(root_of(s)));
            }
            // Nothing deletes it.
            const auto song = edits.uid();
            db->exec("INSERT INTO songs (title, lyrics, uid) VALUES ('Edit " + std::to_string(i) + "', 'x', '" + song
                     + "')");
            // What one that does not know yet that it is a viewer edits is not kept.
            const auto list = lib(nodes[0]) != nullptr ? lib(nodes[0])->members() : std::nullopt;
            // Nor what one does that has not heard yet that it was a viewer for a while: it may
            // learn that first, and that it is an editor again after.
            const auto again = [&](const auto& of) {
                const auto* one = of ? of->find(lib(s)->machine()) : nullptr;
                return one != nullptr && one->to_move();
            };
            const bool counts =
                list && list->may_write(lib(s)->machine()) && (!again(list) || again(lib(s)->members()));
            if (counts) {
                // One it added before gets another title: what is changed is not lost either.
                if (!s.songs.empty()) {
                    auto& [uid_of, had] = *std::next(s.songs.begin(), edits.below(static_cast<int>(s.songs.size())));
                    const auto title = "Edit " + std::to_string(had.edit) + ", changed by " + std::to_string(i);
                    if (!had.title.empty() && title_of(*db, uid_of) == had.title) {
                        db->exec("UPDATE songs SET title = '" + title + "' WHERE uid = '" + uid_of + "'");
                        had.title = title;
                    }
                }
                s.songs[song] = {static_cast<int>(i), "Edit " + std::to_string(i)};
            }
            return s.host->name() + (counts ? "" : ", not to be kept");
        }
        case EventKind::Join:
        case EventKind::EarlyJoin:
        case EventKind::Rejoin: {
            const auto at = pick(e.target, [&](const Slot& s) {
                return !s.founder && s.host->running()
                       && (e.kind == EventKind::Rejoin ? s.state == Slot::State::Gone : s.state == Slot::State::Fresh);
            });
            if (!at) {
                return "skipped: no computer to join";
            }
            if (lib(nodes[0]) == nullptr) {
                return "skipped: the founder does not hold the library";
            }
            // The invite names the founder's address as its list says it.
            std::string held = nodes[0].host->says_address(within(ms(3000))) ? "" : ", the founder's address not said";
            if (e.kind == EventKind::EarlyJoin) {
                held += hold_snapshot(i, e.lasting);
            }
            auto& s = nodes[static_cast<std::size_t>(*at)];
            held = join(s, e.other % 3 == 1 ? seventhslide::sync::Role::Viewer : seventhslide::sync::Role::Editor) + held;
            if (s.state != Slot::State::Member) {
                return held;
            }
            if (e.wait && !wait_for(
                              [&] {
                                  const auto* l = lib(s);
                                  return l != nullptr && l->report().shared;
                              },
                              within(ms(30000)))) {
                held += ", not arrived in time";
            }
            return held;
        }
        case EventKind::Leave: {
            const auto at = pick(e.target, joined_one);
            return at ? leave(nodes[static_cast<std::size_t>(*at)]) : "skipped: no member to leave";
        }
        case EventKind::Remove: {
            const auto at = pick(e.target, joined_one);
            return at ? remove(nodes[static_cast<std::size_t>(*at)]) : "skipped: no member to remove";
        }
        case EventKind::Role: {
            const auto at = pick(e.target, joined_one);
            return at ? change_role(nodes[static_cast<std::size_t>(*at)]) : "skipped: no member";
        }
        case EventKind::PutBack: {
            const auto at = pick(e.target, [&](const Slot& s) { return joined_one(s) && !s.copy.empty(); });
            return at ? put_back(nodes[static_cast<std::size_t>(*at)], e.other % 2 == 0) : "skipped: no copy";
        }
        case EventKind::Split: {
            split.clear();
            std::string names;
            for (std::size_t k = 0; k < nodes.size(); ++k) {
                if (((static_cast<unsigned>(e.target) >> (k % 4)) & 1U) != 0) {
                    split.insert(nodes[k].host->hello());
                    names += " " + nodes[k].host->name();
                }
            }
            for (std::size_t k = 0; k < nodes.size(); ++k) {
                keep_apart(k);
            }
            later.push_back({i + static_cast<std::size_t>(e.lasting), [this] { split.clear(); }});
            return "apart:" + names;
        }
        case EventKind::Restart: {
            if (e.target < 0) {
                // After a fault that stops it: started again as it fired, or now.
                auto& s = nodes[static_cast<std::size_t>(last_fault)];
                if (std::exchange(s.landed_restarted, false)) {
                    return s.host->name() + ", started again already";
                }
                std::string why = ", restarted";
                if (s.landed_rule >= 0) {
                    s.host->faults().remove(s.landed_rule);
                    s.landed_rule = -1;
                    why = ", the fault not reached: restarted";
                }
                return s.host->name() + why + restart(s);
            }
            const auto at = pick(e.target, [](const Slot& s) { return s.host->running(); });
            if (!at) {
                return "skipped";
            }
            auto& s = nodes[static_cast<std::size_t>(*at)];
            return s.host->name() + restart(s);
        }
        case EventKind::Drop: {
            const auto at = pick(e.target, [](const Slot& s) {
                return s.host->running()
                       && std::ranges::any_of(s.host->node().link().peers(), [](const auto* p) { return p->ready(); });
            });
            if (!at) {
                return "skipped: no connection";
            }
            auto& s = nodes[static_cast<std::size_t>(*at)];
            std::vector<seventhslide::link::Peer*> ready;
            for (auto* p : s.host->node().link().peers()) {
                if (p->ready()) {
                    ready.push_back(p);
                }
            }
            auto* p = ready[static_cast<std::size_t>(e.other) % ready.size()];
            const auto to = p->machine();
            p->close(QStringLiteral("dropped"));
            return s.host->name() + " from " + to;
        }
        case EventKind::Slowdown: {
            const auto at = pick(e.target, [](const Slot& s) { return s.host->running(); });
            if (!at) {
                return "skipped";
            }
            auto& s = nodes[static_cast<std::size_t>(*at)];
            s.host->node().link().shared().hold_reading = [] { return true; };
            later.push_back({i + 1, [this, n = *at] {
                                 if (nodes[static_cast<std::size_t>(n)].host->running()) {
                                     nodes[static_cast<std::size_t>(n)].host->node().link().shared().hold_reading = nullptr;
                                 }
                             }});
            return s.host->name();
        }
        case EventKind::Pause: {
            const auto at = pick(e.target, [](const Slot& s) { return s.host->running(); });
            if (!at) {
                return "skipped";
            }
            nodes[static_cast<std::size_t>(*at)].host->node().set_paused(true);
            later.push_back({i + static_cast<std::size_t>(e.lasting), [this, n = *at] {
                                 if (nodes[static_cast<std::size_t>(n)].host->running()) {
                                     nodes[static_cast<std::size_t>(n)].host->node().set_paused(false);
                                 }
                             }});
            return nodes[static_cast<std::size_t>(*at)].host->name();
        }
        case EventKind::Fault:
            return fault(i, e);
        case EventKind::Heal: {
            const auto at = pick(e.target, [](const Slot& s) { return s.host->running(); });
            if (!at) {
                return "skipped";
            }
            auto& s = nodes[static_cast<std::size_t>(*at)];
            s.host->faults().clear();
            s.held_rules.clear();
            return s.host->name();
        }
        case EventKind::ClockJump: {
            const auto at = pick(e.target, [](const Slot& s) { return s.host->running(); });
            if (!at) {
                return "skipped";
            }
            auto& s = nodes[static_cast<std::size_t>(*at)];
            s.host->clock().advance(e.other == 0 ? s.host->node().link().shared().unanswered_ms
                                                 : ms(script.config.join_wait_ms));
            return s.host->name();
        }
        case EventKind::SyncNow: {
            const auto at = pick(e.target, [](const Slot& s) { return s.host->running(); });
            if (!at) {
                return "skipped";
            }
            nodes[static_cast<std::size_t>(*at)].host->node().sync_now();
            return nodes[static_cast<std::size_t>(*at)].host->name();
        }
        }
        return "?";
    }

    /// ``s`` stopped and started again, as a computer is: what came of it,
    /// for the event's outcome.
    /// While it is off, a copy is made of its library folder, or ``stopped`` is done.
    std::string restart(Slot& s, const std::function<void()>& stopped = {})
    {
        for (const int rule : s.held_rules) {
            s.host->faults().remove(rule);
        }
        s.held_rules.clear();
        s.window.reset();
        s.host->stop();
        s.followed = nullptr;
        s.list_tries = 0;
        if (stopped) {
            stopped();
        } else if (s.state == Slot::State::Member && !s.founder && !s.signage) {
            s.copy = s.host->dir() / "copy";
            std::filesystem::remove_all(s.copy);
            std::filesystem::copy(root_of(s), s.copy, std::filesystem::copy_options::recursive);
        }
        const bool held = s.host->start(within(ms(3000)));
        s.not_held = s.state == Slot::State::Member && lib(s) == nullptr;
        follow_library(s);
        return s.not_held ? ", the library not held" : held ? "" : ", its address not said yet";
    }

    /// Hold the founder's link's reads of its newest snapshot, once its link
    /// has read it for itself: a joiner then waits on it. Let go
    /// ``lasting`` events later. What was done, for the event's outcome.
    std::string hold_snapshot(std::size_t i, int lasting)
    {
        auto& f = nodes[0];
        auto* l = lib(f);
        std::optional<seventhslide::sync::SnapshotName> newest;
        try {
            seventhslide::sync::FolderStore store(seventhslide::library::sync_root(l->root()));
            for (const auto& name : store.snapshots()) {
                if (!newest || seventhslide::sync::older(*newest, name)) {
                    newest = name;
                }
            }
        } catch (const std::exception& ex) {
            return std::string(", no hold: ") + ex.what();
        }
        if (!newest) {
            return ", no snapshot to hold";
        }
        const auto path = "snapshot_index/" + newest->machine + "/" + std::to_string(newest->files);
        const auto read_by_link = [&] {
            const auto calls = f.host->faults().calls_made();
            return std::ranges::any_of(calls, [&](const Call& c) {
                return c.store == StoreRole::Link && c.op == StoreOp::ReadSnapshot && c.path == path && c.over;
            });
        };
        if (!wait_for(read_by_link, within(ms(5000)))) {
            return ", no hold: the founder's link has not read " + path;
        }
        auto& faults = f.host->faults();
        const std::vector<int> rules{
            faults.add({.ops = {StoreOp::ReadSnapshot}, .stores = {StoreRole::Link}, .fault = Fault::Held}),
            faults.add({.ops = {StoreOp::ReadPart}, .stores = {StoreRole::Link}, .fault = Fault::Held}),
        };
        f.held_rules.insert(f.held_rules.end(), rules.begin(), rules.end());
        later.push_back({i + static_cast<std::size_t>(lasting), [this, rules] {
                             for (const int r : rules) {
                                 nodes[0].host->faults().remove(r);
                                 std::erase(nodes[0].held_rules, r);
                             }
                             nodes[0].host->faults().let_all();
                         }});
        return ", " + path + " held";
    }

    std::string leave(Slot& s)
    {
        release(s);
        auto* l = lib(s);
        const auto reply = node_fixture::run_on(
            *l,
            [uid = uid](seventhslide::sync::SyncStore& store, const Identity& me) {
                if (const auto read = seventhslide::sync::member_list(store, uid); read.now() == nullptr) {
                    return nlohmann::json{{"ok", false}, {"error", read.unreadable()}};
                }
                MemberLog entries(store, me, uid);
                const auto list = entries.members();
                const auto* self = list.find(me.machine);
                const bool leaving = self != nullptr && !self->removed;
                if (leaving) {
                    entries.leave();
                }
                const auto mine = self != nullptr
                                      ? seventhslide::sync::member_list(store, uid).last_of(me.key.public_key())
                                      : std::vector<std::string>();
                return nlohmann::json{{"ok", true}, {"wrote", leaving}, {"entries", mine}};
            },
            within(ms(10000)));
        if (!reply || !reply->value("ok", false)) {
            return s.host->name() + " did not leave: " + (reply ? reply->value("error", std::string()) : "no answer");
        }
        const auto entries = reply->value("entries", std::vector<std::string>());
        const auto machine = l->machine();
        // Until a computer connected says it has the leave, or a while.
        const bool heard = entries.empty()
                           || wait_for(
                               [&] {
                                   return std::ranges::any_of(s.host->node().link().peers(), [&](const auto* p) {
                                       return p->ready() && p->has_all(uid, entries);
                                   });
                               },
                               within(ms(3000)));
        let_go_for_good(s);
        s.leaves.push_back(machine);
        return s.host->name() + (heard ? "" : ", not heard");
    }

    std::string change_role(Slot& s)
    {
        const auto machine = lib(s)->machine();
        const auto* f = lib(nodes[0]);
        const auto list = f != nullptr ? f->members() : std::nullopt;
        const auto* one = list ? list->find(machine) : nullptr;
        if (one == nullptr || one->removed) {
            return "skipped: " + s.host->name() + " is not on the founder's list yet";
        }
        const auto* role = seventhslide::sync::edits(one->role) ? "viewer" : "editor";
        forget_unsent(s);
        const auto why = admin_work({{"action", "role"}, {"computer", machine}, {"role", role}});
        if (why.empty() && role == std::string_view("editor")) {
            made_editors.insert(machine);
        }
        return s.host->name() + (why.empty() ? std::string(" is now a ") + role : ": " + why);
    }

    /// ``s`` started again with its library folder as it was when it was last started
    /// again, or with the database alone as it was.
    std::string put_back(Slot& s, bool whole)
    {
        const auto root = root_of(s);
        forget_unsent(s);
        for (auto& [of, song] : s.songs) {
            song.title.clear();  // what it changes from now on goes by its old copy
        }
        s.was_put_back = true;
        return s.host->name() + (whole ? "" : ", the database alone") + restart(s, [&] {
                   if (whole) {
                       std::filesystem::remove_all(root);
                       std::filesystem::copy(s.copy, root, std::filesystem::copy_options::recursive);
                       return;
                   }
                   const auto file = seventhslide::library::database_file(root);
                   const auto copy = seventhslide::library::database_file(s.copy);
                   for (const auto* beside : {"", "-wal", "-shm"}) {
                       std::filesystem::remove(file.string() + beside);
                       if (std::filesystem::exists(copy.string() + beside)) {
                           std::filesystem::copy_file(copy.string() + beside, file.string() + beside);
                       }
                   }
               });
    }

    std::string remove(Slot& s)
    {
        const auto machine = lib(s)->machine();
        if (const auto why = admin_work({{"action", "remove"}, {"computer", machine}}); !why.empty()) {
            return s.host->name() + ": " + why;
        }
        // Until it knows, or a while: then it stops dialing.
        const auto root = root_of(s);
        const bool knows = wait_for(
            [&] {
                try {
                    seventhslide::sync::FolderStore store(seventhslide::library::sync_root(root));
                    const auto list = seventhslide::sync::read_members(store, uid);
                    const auto* self = list.find(machine);
                    return self != nullptr && self->removed;
                } catch (const std::exception&) {
                    return false;
                }
            },
            within(ms(5000)));
        let_go_for_good(s);
        return s.host->name() + (knows ? "" : ", not known there");
    }

    /// Nothing at ``s`` is held any more, and what was goes on: what a script then does there
    /// is waited for to its end.
    static void release(Slot& s)
    {
        for (const int rule : s.held_rules) {
            s.host->faults().remove(rule);
        }
        s.held_rules.clear();
        s.host->faults().let_all();
    }

    /// The title of song ``of`` in ``db``; empty when it is not there.
    static std::string title_of(Database& db, const std::string& of)
    {
        QSqlQuery q(db.handle());
        const bool found = q.exec(QString::fromStdString("SELECT title FROM songs WHERE uid = '" + of + "'")) && q.next();
        return found ? q.value(0).toString().toStdString() : std::string();
    }

    /// What the founder has not got yet of what ``s`` added or changed may go.
    void forget_unsent(Slot& s)
    {
        auto* founder = window(nodes[0]);
        std::erase_if(s.songs, [&](auto& song) {
            const auto title = founder == nullptr ? std::string() : title_of(*founder, song.first);
            if (title != song.second.title) {
                song.second.title.clear();
            }
            return title.empty();
        });
    }

    /// ``s``'s library let go of for good, its folder left as it is.
    void let_go_for_good(Slot& s)
    {
        forget_unsent(s);
        // Nothing of its held waits on: its link lets go of the library.
        release(s);
        s.let_go.emplace_back(root_of(s), std::chrono::steady_clock::now());
        s.window.reset();
        s.followed = nullptr;
        s.list_tries = 0;
        s.host->forget(uid);
        s.state = Slot::State::Gone;
    }

    std::string fault(std::size_t i, const Event& e)
    {
        const auto at = pick(e.target, [](const Slot& s) { return s.host->running(); });
        if (!at) {
            return "skipped";
        }
        last_fault = *at;
        auto& s = nodes[static_cast<std::size_t>(*at)];
        auto& plan = s.host->faults();
        const auto until = i + static_cast<std::size_t>(e.lasting);
        const std::vector<StoreOp> reads{StoreOp::Read, StoreOp::ReadSnapshot, StoreOp::ReadPart, StoreOp::ReadAdminKey};
        const auto chance = e.chance / 100.0;
        std::vector<int> rules;
        switch (e.fault) {
        case FaultKind::UnlistableMembers: {
            auto scope = std::make_shared<Scoped>(unlistable(plan, "members/"));
            later.push_back({until, [scope] { scope->end(); }});
            return s.host->name();
        }
        case FaultKind::UnlistableAny:
            rules.push_back(plan.add({.ops = {StoreOp::Machines, StoreOp::Sequences, StoreOp::Snapshots, StoreOp::Parts,
                                              StoreOp::AdminKeys},
                                      .fault = Fault::Unreadable}));
            break;
        case FaultKind::FolderPermission:
            rules.push_back(plan.add({.under = k_prefixes[static_cast<std::size_t>(e.prefix)], .fault = Fault::WriteFails}));
            break;
        case FaultKind::DiskFull:
            rules.push_back(plan.add({.ops = {StoreOp::Write, StoreOp::WriteSnapshot, StoreOp::WritePart,
                                              StoreOp::WriteAdminKey, StoreOp::DropChangesThrough},
                                      .fault = Fault::WriteFails}));
            break;
        case FaultKind::Unreadable:
            rules.push_back(plan.add({.ops = reads, .chance = chance, .fault = Fault::Unreadable}));
            break;
        case FaultKind::MisRead:
            rules.push_back(plan.add({.ops = reads, .chance = chance, .fault = Fault::MisRead}));
            break;
        case FaultKind::Vanished:
            rules.push_back(plan.add({.ops = reads, .chance = chance, .fault = Fault::Vanished}));
            break;
        case FaultKind::Damaged:
            rules.push_back(plan.add({.ops = reads, .chance = chance, .fault = Fault::Damaged}));
            break;
        case FaultKind::Slow:
            rules.push_back(plan.add({.fault = Fault::Slow, .slow = std::chrono::milliseconds(e.slow_ms)}));
            break;
        case FaultKind::Held: {
            // Let go at the heal, or at a restart.
            const int rule = plan.add({.ops = reads, .stores = {StoreRole::Link}, .times = e.lasting, .fault = Fault::Held});
            s.held_rules.push_back(rule);
            return s.host->name();
        }
        case FaultKind::LandedThenFails:
        case FaultKind::StopsAtCall:
            // Started again as soon as it fires (``tick``); gone at the Restart
            // that follows if it has not.
            if (s.landed_rule >= 0) {
                plan.remove(s.landed_rule);
            }
            s.landed_rule = plan.add(e.fault == FaultKind::StopsAtCall
                                         ? seventhslide::test::FaultRule{.stores = {StoreRole::Library},
                                                                         .skip = e.calls,
                                                                         .fault = Fault::Unreadable}
                                         : seventhslide::test::FaultRule{.ops = {StoreOp::Write},
                                                                         .under = "changes/",
                                                                         .stores = {StoreRole::Library},
                                                                         .times = 1,
                                                                         .fault = Fault::LandedThenFails});
            s.landed_restarted = false;
            return s.host->name();
        }
        later.push_back({until, [this, n = *at, rules] {
                             for (const int r : rules) {
                                 nodes[static_cast<std::size_t>(n)].host->faults().remove(r);
                             }
                         }});
        return s.host->name();
    }

    // ---- Heal, settle, read ----

    /// Every fault ends, every pause and slowdown, and every clock moves past
    /// what the link lets go of: each link has looked since, so what it would
    /// not take again it may now.
    void heal(int most)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(most);
        later.clear();
        split.clear();
        for (auto& s : nodes) {
            // The product's own, before the settle polls the stores too.
            for (const auto& [op, name] : k_store_ops) {
                if (const int c = s.host->faults().on_window_thread(op); c > 0) {
                    s.window_calls[op] = c;
                }
            }
            s.host->faults().clear();
            s.held_rules.clear();
            s.landed_rule = -1;
            if (!s.host->running()) {
                continue;
            }
            s.host->node().link().shared().hold_reading = nullptr;
            s.host->node().set_paused(false);
            // What a write under a fault came to is known only now: its wait is moved past too.
            if (const auto* files = s.host->node().link().files(uid); files != nullptr) {
                const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
                (void)seventhslide::test::wait_until([files] { return !files->busy(); },
                                                     static_cast<int>(std::max<std::int64_t>(1, rest.count())));
            }
            s.host->clock().advance(s.host->node().link().shared().unanswered_ms + 1);
            if (s.state == Slot::State::Member && lib(s) == nullptr) {
                s.not_held = !s.host->hold_again(uid);
                follow_library(s);
            }
        }
        healed = true;
        note_kept();
        for (auto& s : nodes) {
            if (s.host->running()) {
                const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
                (void)s.host->clock().looked(static_cast<int>(std::max<std::int64_t>(1, rest.count())));
            }
        }
    }

    /// How many files of each computer the editors on the list hold now.
    void note_kept()
    {
        const auto* f = lib(nodes[0]);
        const auto list = f != nullptr ? f->members() : std::nullopt;
        for (const auto& s : nodes) {
            const auto* l = lib(s);
            if (list && l != nullptr && list->may_write(l->machine())) {
                for (const auto& [machine, count] : l->report().held) {
                    kept[machine] = std::max(kept[machine], count);
                }
            }
        }
    }

    /// Whether ``s``'s member list can be read whole from its folder.
    bool list_on_disk(const Slot& s) const
    {
        try {
            seventhslide::sync::FolderStore store(seventhslide::library::sync_root(root_of(s)));
            (void)seventhslide::sync::read_members(store, uid);
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    /// ``s`` is told to join again: noted where it was not put back, and no fault was on
    /// a file it wrote itself, which may leave it with less than it had said.
    void look_at_told(const Slot& s)
    {
        ++events_done["ToldToJoin"];
        const auto touched = s.host->faults().touched();
        if (s.was_put_back || std::ranges::any_of(touched, [&](const Touched& t) {
                return (t.fault == Fault::Damaged || t.fault == Fault::Vanished || t.fault == Fault::MisRead)
                       && std::ranges::find(s.machines, parts_of(t.path).machine) != s.machines.end();
            })) {
            return;
        }
        told_wrongly[s.host->name()] = lib(s) != nullptr ? words(s) : "no place of its own";
    }

    /// Each computer whose words say what somebody is to do has it done: one put back
    /// from an older copy stops and joins again, and a viewer that alone has what
    /// others wait for is made an editor. Whether there was one.
    bool follow_words()
    {
        const auto before = followed_words.size();
        for (auto& s : nodes) {
            using NotHeld = seventhslide::link::SyncNode::NotHeld;
            if (s.not_held && !s.founder && !s.signage && s.host->running()
                && s.host->node().not_held(uid) == NotHeld::NoPlace) {
                // Put back from before it moved to another machine id.
                look_at_told(s);
                let_go_for_good(s);
                followed_words.push_back("no place of its own there: " + join(s, seventhslide::sync::Role::Editor));
                continue;
            }
            const auto* l = lib(s);
            if (live(s) && l != nullptr && l->report().problem.empty() && !list_on_disk(s)) {
                // Its disk lost an entry of the list it goes by: found out as it starts, and
                // then it is to come from another computer.
                followed_words.push_back("started again, a list entry gone from its disk: " + s.host->name() + restart(s));
                continue;
            }
            if (!live(s) || s.signage || l == nullptr) {
                continue;
            }
            const auto report = l->report();
            if (report.end == seventhslide::sync::Outcome::End::PutBack && !s.founder) {
                look_at_told(s);
                followed_words.push_back(words(s) + " " + leave(s));
                followed_words.back() += ", " + join(s, seventhslide::sync::Role::Editor);
            } else if (const auto only = l->only_viewer(); !only.empty()) {
                for (auto& viewer : nodes) {
                    if (viewer.host->name() == only && live(viewer)) {
                        followed_words.push_back(words(s) + " " + change_role(viewer));
                        break;
                    }
                }
            }
        }
        return followed_words.size() != before;
    }

    /// What each computer still does, by name, with nothing left to do: none when
    /// nothing is done for a while. A connection that comes back late brings a sync.
    std::map<std::string, std::string> goes_on()
    {
        std::map<std::string, std::string> out;
        int quiet = 0;
        for (int look = 0; look < 12 && quiet < 3; ++look) {
            for (auto& s : nodes) {
                s.syncs = 0;
            }
            // The time is what is looked at: nothing is to happen in it.
            seventhslide::test::run_events_for(ms(2000));
            out.clear();
            for (const auto& s : nodes) {
                if (live(s) && s.syncs > 0) {
                    out[s.host->name()] = std::to_string(s.syncs) + " syncs";
                }
            }
            quiet = out.empty() ? quiet + 1 : 0;
        }
        return out;
    }

    [[nodiscard]] bool live(const Slot& s) const
    {
        return s.state == Slot::State::Member && lib(s) != nullptr;
    }

    /// What keeps live ``s`` from being quiet; empty for nothing.
    std::string unquiet(Slot& s, const std::set<std::string>& live_hellos)
    {
        std::vector<std::string> why;
        auto& node = s.host->node();
        auto& link = node.link();
        if (link.busy()) {
            std::vector<std::string> peers;
            for (const auto* p : link.peers()) {
                if (p->busy()) {
                    peers.push_back(p->machine());
                }
            }
            why.push_back("link (" + std::to_string(peers.size()) + " peer(s): " + join_words(peers) + ")");
        }
        if (link.shared().storing > 0) {
            why.push_back("storing " + std::to_string(link.shared().storing));
        }
        if (!link.shared().parts_at_work.empty()) {
            why.push_back("parts at work");
        }
        if (auto* l = lib(s); l != nullptr && l->busy()) {
            why.push_back("the library");
        }
        if (link.others_lack_own()) {
            why.push_back("others lack its own");
        }
        if (live_hellos.size() > 1
            && std::ranges::none_of(link.peers(), [&](const auto* p) {
                   return p->ready() && p->machine() != s.host->hello() && live_hellos.contains(p->machine());
               })) {
            why.push_back("no ready connection to a live member");
        }
        if (auto* db = window(s); db != nullptr && db->query_int("SELECT EXISTS(SELECT 1 FROM sync_outbox)", 0) == 1) {
            why.push_back("an edit not sent");
        }
        return join_words(why, "; ");
    }

    std::set<std::string> live_hellos() const
    {
        std::set<std::string> out;
        for (const auto& s : nodes) {
            if (live(s)) {
                out.insert(s.host->hello());
            }
        }
        return out;
    }

    /// Settle within ``budget`` ms: what was still true for each computer
    /// at the end, none when it settled.
    std::map<std::string, std::string> settle(int budget)
    {
        const auto hellos = live_hellos();
        const auto busy = [&] {
            tick();
            return std::ranges::any_of(nodes, [&](Slot& s) { return live(s) && !unquiet(s, hellos).empty(); });
        };
        std::map<std::string, std::string> left;
        if (seventhslide::test::settle_while(busy, std::max(budget, 1))) {
            return left;
        }
        for (auto& s : nodes) {
            if (live(s)) {
                if (auto why = unquiet(s, hellos); !why.empty()) {
                    left[s.host->name()] = std::move(why);
                }
            }
        }
        return left;
    }

    /// Round 0's wait for each computer whose list could not be read until
    /// its own retry is due and has had the time to run: the names of those
    /// ``budget`` cut off first. One whose retry was due and did not read the
    /// list is not waited on further: round 0 judges it.
    std::set<std::string> wait_out_list_retry(int budget)
    {
        const auto run = std::chrono::milliseconds(ms(5000));
        const auto waiting = [&](const Slot& s) {
            return live(s) && s.list_tries > 0 && std::chrono::steady_clock::now() < list_retry_due(s) + run;
        };
        wait_for([&] { return std::ranges::none_of(nodes, waiting); }, std::max(budget, 1));
        std::set<std::string> cut;
        for (const auto& s : nodes) {
            if (waiting(s)) {
                cut.insert(s.host->name());
            }
        }
        return cut;
    }

    /// Every row of the library in ``db``, as ``NodeRead::library`` has it.
    static std::map<std::string, std::string> rows_of(Database& db)
    {
        std::map<std::string, std::string> out;
        for (const auto table : seventhslide::db::record_tables_in_order()) {
            for (const auto& key : seventhslide::db::record_keys(db, table)) {
                out[std::string(table) + " " + key] = seventhslide::db::read_record(db, table, key).value().dump();
            }
        }
        for (const auto& m : seventhslide::db::SyncBookkeeping(db).media_digests()) {
            const auto version = m.version.value();
            out["media " + m.path] = std::to_string(m.size) + " " + m.root + " " + std::to_string(version.counter) + " "
                                     + version.machine;
        }
        for (const auto& m : seventhslide::db::marked_records(db)) {
            out["marked " + m.table + " " + m.key] = "";
        }
        return out;
    }

    /// What the library in ``db`` holds of what was synced.
    static seventhslide::sync::ReplicatedState whole_state(Database& db)
    {
        seventhslide::sync::StateStorage storage(db);
        auto out = storage.load();
        std::set<seventhslide::sync::RecordId> records;
        for (const auto& [id, record] : out.records) {
            records.insert(id);
        }
        storage.load_values(out, records);
        return out;
    }

    /// A store read through a plain folder store.
    static StoreRead read_store(const std::filesystem::path& root, const std::string& uid)
    {
        StoreRead out;
        // Whether ``check`` says so, and throws nothing.
        const auto is_whole = [](const auto& check) {
            try {
                return check();
            } catch (const std::exception&) {
                return false;
            }
        };
        try {
            seventhslide::sync::FolderStore store(seventhslide::library::sync_root(root));
            const auto list = seventhslide::sync::read_members(store, uid);
            const auto key_of = [&list](const std::string& machine) { return list.find(machine)->key; };
            for (const auto& name : store.entries()) {
                const auto path = "members/" + name.machine + "/" + std::to_string(name.sequence);
                const bool whole =
                    is_whole([&] { return seventhslide::sync::entry_name(store.read_entry(name)) == name; });
                // Two of a number, as a computer put back from an old disk writes, are both to be.
                const auto [it, first] = out.files.emplace(path, whole);
                it->second = it->second && whole;
                out.entries.emplace("member/" + name.digest,
                                    "member/" + name.machine + "/" + std::to_string(name.sequence));
            }
            const std::array<std::pair<Numbered, const char*>, 2> kinds{
                {{Numbered::Changes, "changes"}, {Numbered::Log, "log"}}};
            for (const auto& [kind, folder] : kinds) {
                for (const auto& m : store.machines(kind)) {
                    for (const auto n : store.sequences(kind, m)) {
                        out.files[std::string(folder) + "/" + m + "/" + std::to_string(n)] = is_whole([&] {
                            const auto text = store.read(kind, m, n);
                            if (kind == Numbered::Changes) {
                                (void)seventhslide::sync::read_change_file(uid, {m, n}, key_of(m), text);
                            } else {
                                (void)seventhslide::sync::unseal(text, "a log entry");
                            }
                            return true;
                        });
                    }
                    if (kind == Numbered::Changes) {
                        out.dropped_through[m] = store.dropped_through(m);
                    }
                }
            }
            for (const auto& name : store.snapshots()) {
                const auto path = "snapshot_index/" + name.machine + "/" + std::to_string(name.files);
                out.files[path] = is_whole([&] {
                    const auto index = seventhslide::sync::read_snapshot_index(uid, name, key_of(name.machine),
                                                                               store.read_snapshot(name));
                    out.snapshot_files[path] = seventhslide::sync::counts_in(index);
                    auto& parts = out.snapshot_parts[path];
                    for (const auto& p : index.parts) {
                        parts.push_back(p.sha256);
                    }
                    return true;
                });
            }
            for (const auto& part : store.parts()) {
                out.files["snapshot_parts/" + part.sha256] = is_whole([&] {
                    return seventhslide::crypto::sha256_hex(store.read_part(part.sha256)) == part.sha256;
                });
            }
            for (const auto& fp : store.admin_keys()) {
                out.files["admin_keys/" + fp] = is_whole([&] {
                    const auto locked = seventhslide::sync::read_locked_admin_key(store.read_admin_key(fp));
                    return locked && locked->admin.fingerprint() == fp;
                });
            }
            try {
                const seventhslide::sync::Identity anyone{"anyone", "Anyone",
                                                          seventhslide::crypto::SigningKey::generate()};
                (void)seventhslide::sync::MemberLog(store, anyone, uid).unlock_admin("any");
            } catch (const std::exception& ex) {
                out.says_key_damaged =
                    std::string_view(ex.what()).starts_with("The library's locked admin key here is damaged.");
            }
        } catch (const std::exception& ex) {
            out.unreadable = ex.what();
        }
        return out;
    }

    WorldState read()
    {
        WorldState state;
        state.thrown = thrown;
        state.kept = kept;
        for (const auto& s : nodes) {
            for (const auto& [song, edit] : s.songs) {
                state.songs[song] = {"edit " + std::to_string(edit.edit) + " of " + s.host->name(), s.machines,
                                     edit.title};
            }
        }
        state.silent = silent;
        state.told_wrongly = told_wrongly;
        state.made_editors = made_editors;
        // The founder's final list; when it cannot be read, nobody is live,
        // and the judge says why.
        if (const auto root = nodes[0].host->root(uid)) {
            try {
                seventhslide::sync::FolderStore store(seventhslide::library::sync_root(*root));
                const auto list = seventhslide::sync::read_members(store, uid);
                for (const auto& [machine, m] : list.members) {
                    state.listed[machine] = {m.removed, m.files_kept, seventhslide::sync::edits(m.role)};
                }
            } catch (const std::exception& ex) {
                state.list_unreadable = ex.what();
            }
        } else {
            state.list_unreadable = "the founder keeps the library nowhere";
        }
        for (auto& s : nodes) {
            NodeRead n;
            n.name = s.host->name();
            for (const auto& m : s.leaves) {
                const auto it = state.listed.find(m);
                if (it == state.listed.end() || !it->second.removed) {
                    n.leaves_lost.push_back(m);
                }
            }
            n.not_held = s.state == Slot::State::Member && s.host->running() && lib(s) == nullptr;
            if (auto* l = lib(s); l != nullptr && s.state == Slot::State::Member) {
                n.machine = l->machine();
                n.holds = true;
                const auto listed = state.listed.find(n.machine);
                n.live = listed != state.listed.end() && !listed->second.removed;
                n.unlisted = listed == state.listed.end() && state.list_unreadable.empty();
                const auto report = l->report();
                n.joined = report.shared;
                n.unsent = report.unsent;
                n.problem = report.problem;
                n.snapshot_problem = report.snapshot_problem;
                for (const auto& r : report.refused) {
                    n.refused.push_back(r.machine);
                }
                for (const auto& [machine, last] : report.waits) {
                    n.waits.push_back(machine);
                }
                n.applied = report.held;
                // Tried again on the next tick of any connection: with none left, it waits.
                if (!s.host->node().link().peers().empty()) {
                    n.trouble = s.host->node().link().trouble(uid);
                }
                n.words = words(s);
                for (const auto& file : l->missing_media()) {
                    n.missing.insert(file.path);
                }
                if (std::filesystem::exists(l->media())) {
                    for (const auto& file : std::filesystem::recursive_directory_iterator(l->media())) {
                        if (file.is_regular_file()) {
                            const auto path = file.path().lexically_relative(l->media()).generic_string();
                            // Its bytes say its name (``add_image``).
                            std::ifstream in(file.path(), std::ios::binary);
                            const std::string bytes{std::istreambuf_iterator<char>(in), {}};
                            (bytes == "image " + file.path().filename().string() ? n.media : n.missing).insert(path);
                        }
                    }
                }
                n.list_only = s.signage;
                n.more_than_the_list = std::filesystem::exists(seventhslide::library::database_file(l->root()))
                                       || std::filesystem::exists(l->media());
                n.store = read_store(l->root(), uid);
                if (auto* db = window(s); db != nullptr && n.joined) {
                    QSqlQuery songs(db->handle());
                    if (!songs.exec(QStringLiteral("SELECT uid, title FROM songs"))) {
                        throw std::runtime_error("The songs could not be read");
                    }
                    while (songs.next()) {
                        n.songs.emplace(songs.value(0).toString().toStdString(),
                                        songs.value(1).toString().toStdString());
                    }
                    n.library = rows_of(*db);
                    n.state = whole_state(*db);
                }
            }
            state.nodes.push_back(std::move(n));

            Life life;
            life.name = s.host->name();
            life.hello = s.host->hello();
            life.machines = s.machines;
            life.calls = s.host->faults().calls_made();
            life.touched = s.host->faults().touched();
            if (healed) {
                life.window_calls = s.window_calls;
            } else {
                for (const auto& [op, name] : k_store_ops) {
                    if (const int c = s.host->faults().on_window_thread(op); c > 0) {
                        life.window_calls[op] = c;
                    }
                }
            }
            life.ready = s.ready;
            life.refusals = log.refusals(life.hello);
            life.refused = s.refused;
            life.closes = s.closes;
            life.closed_at = s.closed_at;
            life.let_go = s.let_go;
            state.lives.push_back(std::move(life));
        }
        for (auto& life : state.lives) {
            for (auto& r : life.refusals) {
                for (const auto& n : state.nodes) {
                    if (const auto it = n.store.entries.find(r.name); it != n.store.entries.end()) {
                        r.name = it->second;
                        break;
                    }
                }
            }
        }
        return state;
    }

    // ---- The end ----

    SeedResult finish()
    {
        SeedResult result;
        result.seed = script.seed;
        // The end's own time: what the deadline leaves, less the time to say
        // what was found; with none, 120 s scaled. A quarter of it is kept for
        // the drop (D).
        const int whole_ms = end_by ? std::max(1, left() - k_said_ms) : ms(120000);
        const auto whole_end = std::chrono::steady_clock::now() + std::chrono::milliseconds(whole_ms);
        const auto whole_left = [&] {
            return static_cast<int>(std::max<std::int64_t>(
                0, std::chrono::duration_cast<std::chrono::milliseconds>(whole_end - std::chrono::steady_clock::now())
                       .count()));
        };
        const int reserve = whole_ms / 4;
        std::vector<std::vector<Finding>> rounds;
        std::set<std::string> still_waiting;
        // Each link's look, within a share of the end's own time.
        heal(std::min(ms(20000), whole_ms / 8));
        for (int round = 0;; ++round) {
            // Rounds 0 to 3 at most: each what is left before D's reserve, less
            // a share for each round that may come after it.
            const auto share = [&] { return std::max(1, (whole_left() - reserve) / (4 - round)); };
            try {
                if (round == 0) {
                    // Round 0 waits out each list's own retry first: all it has
                    // but the rounds' shares.
                    still_waiting = wait_out_list_retry(std::max(1, (whole_left() - reserve) * 3 / 4));
                } else {
                    for (auto& s : nodes) {
                        if (live(s)) {
                            s.host->node().sync_now();
                        }
                    }
                }
                auto unsettled = settle(share());
                for (int k = 0; round == 0 && k < 3 && follow_words(); ++k) {
                    unsettled = settle(share());
                }
                auto state = read();
                state.never_quiet = std::move(unsettled);
                for (auto& n : state.nodes) {
                    n.still_waiting_on_list = round == 0 && still_waiting.contains(n.name);
                }
                rounds.push_back(judge(state));
            } catch (const std::exception& ex) {
                thrown.push_back({-1, std::string("settling: ") + ex.what()});
                rounds.emplace_back();
            } catch (...) {
                thrown.push_back({-1, "settling: not a std::exception"});
                rounds.emplace_back();
            }
            round_ends.push_back(std::chrono::steady_clock::now());
            const auto same = [](const std::vector<Finding>& a, const std::vector<Finding>& b) {
                return a.size() == b.size() && std::ranges::all_of(a, [&](const Finding& f) {
                           return std::ranges::any_of(b, [&](const Finding& g) { return g.same(f); });
                       });
            };
            if (round == 3 || (round == 2 && same(rounds[1], rounds[2]))) {
                break;
            }
        }
        // Every connection dropped, and settled again.
        std::vector<Finding> drop;
        WorldState last;
        try {
            for (auto& s : nodes) {
                if (!s.host->running()) {
                    continue;
                }
                const auto peers = s.host->node().link().peers();
                for (auto* p : peers) {
                    p->close(QStringLiteral("every connection dropped"));
                }
            }
            auto unsettled = settle(whole_left());
            auto going_on = unsettled.empty() ? goes_on() : std::map<std::string, std::string>();
            last = read();
            last.never_quiet = std::move(unsettled);
            last.never_still = std::move(going_on);
            drop = judge(last);
        } catch (const std::exception& ex) {
            thrown.push_back({-1, std::string("settling after the drop: ") + ex.what()});
        }
        round_ends.push_back(std::chrono::steady_clock::now());
        if (!thrown.empty()) {
            last.thrown = thrown;
            for (const auto& t : thrown) {
                drop.push_back({Cause::ThrownOutOfLoop, "", "event " + std::to_string(t.event), t.what, false});
            }
        }
        result.judged = classify(rounds, drop);
        result.lost = lost_to_fault(last);
        result.thrown = thrown;
        // The notes of the end, and who round 0 stopped waiting on.
        auto noted = last;
        for (auto& n : noted.nodes) {
            n.still_waiting_on_list = still_waiting.contains(n.name);
        }
        result.notes = notes(noted);
        for (const auto& what : followed_words) {
            result.notes.push_back("done as it was told: " + what);
        }
        result.still_waiting_on_list.assign(still_waiting.begin(), still_waiting.end());
        result.outcomes = outcomes;
        result.done = events_done;
        result.not_judged = !last.list_unreadable.empty();
        if (script.config.trace_always || !result.counted().empty() || !still_waiting.empty()) {
            result.trace = trace(result);
        }
        result.took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        return result;
    }

    /// The script, what each event came to, and the logs and store calls up
    /// to the end of the first round with a finding.
    std::string trace(const SeedResult& result) const
    {
        std::ostringstream out;
        out << to_string(script);
        out << "What each event came to:\n";
        for (const auto& o : outcomes) {
            out << "  " << o << "\n";
        }
        int first = static_cast<int>(round_ends.size()) - 1;
        for (const auto& j : result.counted()) {
            const int r = j.rounds.empty() ? static_cast<int>(round_ends.size()) - 1 : j.rounds.front();
            first = std::min(first, r);
        }
        const auto until = round_ends.empty() ? std::chrono::steady_clock::now()
                                              : round_ends[static_cast<std::size_t>(std::max(first, 0))];
        out << "The log:\n" << log.lines(start, until, 2000);
        for (const auto& s : nodes) {
            out << "Store calls of " << s.host->name() << ":\n";
            const auto calls = s.host->faults().trace();
            std::istringstream lines(calls);
            std::deque<std::string> last;
            for (std::string line; std::getline(lines, line);) {
                last.push_back(line);
                if (last.size() > 2000) {
                    last.pop_front();
                }
            }
            for (const auto& line : last) {
                out << "  " << line << "\n";
            }
        }
        return out.str();
    }
};

World::World(Script script) : impl_(std::make_unique<Impl>(std::move(script))) {}

World::~World() = default;

void World::found()
{
    impl_->found();
}

bool World::apply(std::size_t i)
{
    auto& w = *impl_;
    const auto at = std::chrono::steady_clock::now();
    std::string outcome;
    bool ok = true;
    try {
        w.run_later(i);
        outcome = w.apply(i);
        const auto& e = w.script.events[i];
        if (e.wait && e.kind != EventKind::Join && e.kind != EventKind::EarlyJoin && e.kind != EventKind::Rejoin) {
            (void)w.settle(w.within(w.ms(30000)));
        }
        w.pass(e.gap_ms);
    } catch (const std::exception& ex) {
        w.thrown.push_back({static_cast<int>(i), ex.what()});
        outcome = std::string("threw: ") + ex.what();
        ok = false;
    } catch (...) {
        w.thrown.push_back({static_cast<int>(i), "not a std::exception"});
        outcome = "threw, not a std::exception";
        ok = false;
    }
    if (ok && !outcome.starts_with("skipped") && outcome.find(" did not") == std::string::npos) {
        ++w.events_done[event_name(w.script.events[i].kind)];
    }
    std::ostringstream line;
    line << "+" << std::fixed << std::setprecision(3) << std::chrono::duration<double>(at - w.start).count() << "s "
         << i << " " << to_string(w.script.events[i]) << ": " << outcome;
    w.outcomes.push_back(line.str());
    return ok;
}

SeedResult World::run()
{
    impl_->found();
    for (std::size_t i = 0; i < impl_->script.events.size(); ++i) {
        if (!apply(i)) {
            break;  // the seed ends
        }
    }
    return finish();
}

std::string World::uid() const
{
    return impl_->uid;
}

NodeHost& World::host(int node)
{
    return *impl_->nodes.at(static_cast<std::size_t>(node)).host;
}

const seventhslide::crypto::SigningKey& World::admin() const
{
    return *impl_->admin;
}

SeedResult World::finish()
{
    return impl_->finish();
}

WorldState World::read()
{
    return impl_->read();
}

int World::left() const
{
    return impl_->left();
}

std::optional<Time> World::logged(const std::function<bool(const std::string&)>& matches) const
{
    return impl_->log.first(matches);
}

// ---- The report ----

std::string report(const std::vector<SeedResult>& results)
{
    std::ostringstream out;
    std::map<std::string, std::vector<unsigned>> by_cause;
    std::vector<std::string> stalls;
    std::vector<std::string> flapping;
    std::vector<std::string> explained;
    int failing = 0;
    for (const auto& r : results) {
        const auto counted = r.counted();
        if (!r.still_waiting_on_list.empty()) {
            out << "seed " << r.seed << ": still waiting on its list in round 0, not judged then: "
                << join_words(r.still_waiting_on_list) << "\n";
        }
        if (!counted.empty()) {
            ++failing;
            out << "seed " << r.seed << ":";
            std::string sep = " ";
            for (const auto& j : counted) {
                out << sep << cause_name(j.finding.cause) << " (" << j.finding.node;
                if (!j.finding.what.empty()) {
                    out << " " << j.finding.what;
                }
                if (!j.finding.detail.empty()) {
                    out << ": " << j.finding.detail;
                }
                out << ")";
                if (j.seen != Seen::End) {
                    out << " [" << seen_name(j.seen) << ", rounds";
                    for (const int round : j.rounds) {
                        out << " " << round;
                    }
                    out << (j.in_drop ? " D" : "") << "]";
                }
                sep = "; ";
            }
            out << "\n";
        }
        std::set<std::string> causes;
        for (const auto& j : counted) {
            const auto key = j.seen == Seen::End || j.seen == Seen::AfterDrop
                                 ? cause_name(j.finding.cause) + (j.seen == Seen::AfterDrop ? " (after the drop)" : "")
                                 : seen_name(j.seen);
            causes.insert(key);
            if (j.seen == Seen::StallUntilNudge || j.seen == Seen::StallUntilReconnect) {
                stalls.push_back("seed " + std::to_string(r.seed) + ": " + seen_name(j.seen) + " "
                                 + cause_name(j.finding.cause) + " " + j.finding.node + " " + j.finding.what);
            }
            if (j.seen == Seen::Flapping) {
                flapping.push_back("seed " + std::to_string(r.seed) + ": " + cause_name(j.finding.cause) + " "
                                   + j.finding.node + " " + j.finding.what);
            }
        }
        for (const auto& c : causes) {
            by_cause[c].push_back(r.seed);
        }
        for (const auto& j : r.judged) {
            if (j.finding.explained) {
                explained.push_back("seed " + std::to_string(r.seed) + ": " + cause_name(j.finding.cause) + " "
                                    + j.finding.node + " " + j.finding.what);
            }
        }
    }
    out << "\n" << failing << " of " << results.size() << " seeds found something.\n";
    out << "\nBy cause (seeds, the track, the first ten):\n";
    for (const auto& [cause, seeds] : by_cause) {
        std::string_view track = "stall (L2)";
        for (const auto& row : k_causes) {
            if (cause.starts_with(row.name)) {
                track = row.track;
            }
        }
        out << "  " << cause << ": " << seeds.size() << " (" << track << "):";
        for (std::size_t k = 0; k < seeds.size() && k < 10; ++k) {
            out << " " << seeds[k];
        }
        out << "\n";
    }
    const auto list = [&](const char* title, const std::vector<std::string>& lines) {
        if (lines.empty()) {
            return;
        }
        out << "\n" << title << ":\n";
        for (const auto& l : lines) {
            out << "  " << l << "\n";
        }
    };
    list("Stalls until a nudge or a reconnect", stalls);
    list("Flapping", flapping);
    list("Explained (lost to a fault)", explained);
    std::vector<std::string> lost;
    std::vector<std::string> noted;
    for (const auto& r : results) {
        for (const auto& l : r.lost) {
            lost.push_back("seed " + std::to_string(r.seed) + ": " + l.path + ", alone "
                           + std::to_string(l.alone.count()) + " ms; " + join_words(l.ended_by, "; "));
        }
        for (const auto& n : r.notes) {
            noted.push_back("seed " + std::to_string(r.seed) + ": " + n);
        }
    }
    std::vector<std::string> not_judged;
    for (const auto& r : results) {
        if (r.not_judged) {
            not_judged.push_back("seed " + std::to_string(r.seed));
        }
    }
    list("NOT JUDGED: the founder's own list could not be read at the end", not_judged);
    list("Lost to faults", lost);
    list("Noted", noted);
    return out.str();
}

}  // namespace seventhslide::test::world
