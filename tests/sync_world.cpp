#include "sync_world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/link.hpp>
#include <seventhslide/link/peer.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/state_storage.hpp>
#include <seventhslide/sync/store_labels.hpp>

#include "random_edits.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QLoggingCategory>
#include <QObject>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <deque>
#include <exception>
#include <functional>
#include <iomanip>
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

constexpr std::array<Weighted, 14> k_weights{{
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
}};
static_assert(in_order(k_weights, EventKind::SyncNow));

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
};
static_assert(in_order(k_fault_kinds, FaultKind::LandedThenFails));

/// A library's own retry of a member list it could not read: first after
/// this long, then twice as long each time, at most ``k_list_retry_most_ms``.
/// library_sync.cpp's ``k_list_retry_first_ms`` and ``k_list_retry_most_ms``,
/// which it keeps to itself: mirrored here, and kept the same by hand.
constexpr int k_list_retry_first_ms = 2000;
constexpr int k_list_retry_most_ms = 60 * 1000;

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
            default:
                break;
            }
        }
        if (kind == EventKind::ClockJump) {
            e.other = below(2);
        }
        s.events.push_back(e);
        if (kind == EventKind::Fault && e.fault == FaultKind::LandedThenFails) {
            // The process stopped as the write landed: it starts again.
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
    }
    out << " #" << e.target;
    if (e.kind == EventKind::Fault || e.kind == EventKind::Pause || e.kind == EventKind::EarlyJoin) {
        out << " for " << e.lasting;
    }
    if (e.kind == EventKind::Drop) {
        out << " connection " << e.other;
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
        << (script.config.faults ? "" : ", no faults") << "\n";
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
});
static_assert(in_order(k_causes, Cause::FounderListUnreadable));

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

/// What the judge goes by, worked out once from a state.
class Judging {
public:
    explicit Judging(const WorldState& s) : s_(s)
    {
        for (std::size_t i = 0; i < s.nodes.size(); ++i) {
            const auto& n = s.nodes[i];
            if (n.live && !n.still_waiting_on_list) {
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
            return it != s_.listed.end() && !it->second.removed;
        };
        if (editor(machine)) {
            return true;
        }
        const auto life = life_of_machine_.find(machine);
        return any_id && life != life_of_machine_.end()
               && std::ranges::any_of(s_.lives[life->second].machines, editor);
    }

    /// Whether ``n`` is to hold what counts of ``folder``: the newest snapshot only where
    /// those there leave out a file it holds. One counts there as it does for the engine:
    /// with all its parts, and while its writer may write.
    [[nodiscard]] bool wanted(const NodeRead& n, const std::string& folder) const
    {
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
                // Only one its writer may write (``Gate::snapshot``).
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
        if (n.holds) {
            out.push_back("counter: " + n.name + " " + std::to_string(n.counter));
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
    // With no list to go by, nobody is live: said, not passed.
    if (!state.list_unreadable.empty()) {
        add(Cause::FounderListUnreadable, "founder", "", state.list_unreadable);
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
            stores_differ = true;
            add(Cause::StoresDiffer, n.name, path,
                it != n.store.files.end() ? "held, not whole" : (n.store.unreadable.empty() ? "" : n.store.unreadable));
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
            for (const auto& d : order::compare(*first.library, *other.library)) {
                // Every computer edits, so each counter is its own.
                if (d.aspect == order::Aspect::Applied || d.aspect == order::Aspect::Counter) {
                    continue;
                }
                if (++said <= 5) {
                    add(Cause::RecordsDiffer, other.name,
                        std::string(order::aspect_name(d.aspect)) + " " + d.table + " " + d.key, "against " + first.name);
                }
            }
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
            if (!written_by || !j.live_machine(p.machine)) {
                continue;
            }
            const auto listed = state.listed.find(p.machine);
            if (listed == state.listed.end()
                || (p.folder == "changes" && p.number > listed->second.files_kept)) {
                continue;
            }
            const auto sender = std::ranges::find_if(state.lives, [&](const Life& l) { return l.hello == r.sender; });
            // A short read the sender's link sent excuses a refusal on the same
            // connection: none of the refuser's connections closed between.
            const auto closed_between = [&](Time from) {
                return std::ranges::any_of(life.closed_at, [&](Time c) { return c >= from && c <= r.at; });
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
            refusals_[m[1].str()].push_back({line.at, m[2].str(), m[4].str()});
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
        /// The window's connection to its library now.
        std::optional<Database> window;
        int folders = 0;
        /// The library whose signals are followed.
        LibrarySync* followed = nullptr;
        /// How many syncs in a row its library found its member list could
        /// not be read (its problem says so, ``list_unreadable_problem``), and
        /// when the last did: its own retry is due a while after.
        int list_tries = 0;
        Time list_tried;
        int join_looks_moved = 0;
        /// The machine id each of its leaves left under.
        std::vector<std::string> leaves;
        std::vector<std::string> machines;
        std::vector<std::string> closes;
        std::vector<Time> closed_at;
        /// Its LandedThenFails rule, armed; -1 for none. Once it fires, the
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
    /// LandedThenFails is of it.
    int last_fault = 0;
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
        for (int i = 0; i < script.nodes; ++i) {
            Slot slot;
            slot.founder = i == 0;
            const auto name = i == 0 ? std::string("founder") : "node" + std::to_string(i);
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
                         [this, i](seventhslide::link::Peer*, const QString& why) {
                             nodes[i].closes.push_back(why.toStdString());
                             nodes[i].closed_at.push_back(std::chrono::steady_clock::now());
                         });
        nodes[i].followed = nullptr;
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
        QObject::connect(l, &LibrarySync::reportChanged, l, [&s, l] {
            if (list_unreadable_problem(l->report().problem)) {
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
        if (l == nullptr) {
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
        uid = seventhslide::db::library_uid(window);
        auto* l = f.host->hold_new(uid, root);
        REQUIRE(l != nullptr);
        auto founded = std::make_shared<std::optional<MemberLog::Founded>>();
        const auto reply = node_fixture::run_on(
            *l,
            [uid = uid, founded](seventhslide::sync::SyncStore& store, const Identity& me) {
                *founded = MemberLog(store, me, uid).found(link_fixture::k_passphrase, link_fixture::k_quick);
                return nlohmann::json{{"ok", true}, {"wrote", true}};
            },
            within(ms(20000)));
        REQUIRE(reply.has_value());
        REQUIRE(reply->value("ok", false));
        REQUIRE(founded->has_value());
        admin = (*founded)->admin;
        f.state = Slot::State::Member;
        f.machines.push_back(l->machine());
        follow_library(f);
        REQUIRE(f.host->says_address(within(ms(20000))));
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
                s.landed_rule = -1;
                s.landed_restarted = true;
                const auto what = restart(s);
                std::ostringstream line;
                line << "+" << std::fixed << std::setprecision(3)
                     << std::chrono::duration<double>(now - start).count() << "s " << s.host->name()
                     << "'s change file landed as it stopped: started again" << what;
                outcomes.push_back(line.str());
            }
            follow_library(s);
            auto* l = lib(s);
            if (script.config.move_join_clocks && l != nullptr && !l->report().arrived
                && s.host->join_looks() > s.join_looks_moved) {
                s.join_looks_moved = s.host->join_looks();
                s.host->clock().advance(ms(script.config.join_wait_ms));
            }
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
        switch (e.kind) {
        case EventKind::Edit: {
            const auto at = pick(e.target, [&](const Slot& s) {
                auto* l = lib(s);
                return member(s) && l->report().shared;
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
            return s.host->name();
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
            const auto root = s.host->dir() / ("library-" + std::to_string(++s.folders));
            const auto joined =
                node_fixture::join_by_invite(*nodes[0].host, uid, *admin, *s.host, root, within(ms(10000)));
            if (joined.library == nullptr) {
                return s.host->name() + " did not join: " + joined.problem + held;
            }
            s.window.reset();
            s.state = Slot::State::Member;
            s.not_held = false;
            s.machines.push_back(joined.library->machine());
            follow_library(s);
            if (e.wait && !wait_for(
                              [&] {
                                  const auto* l = lib(s);
                                  return l != nullptr && l->report().shared;
                              },
                              within(ms(30000)))) {
                held += ", not arrived in time";
            }
            return s.host->name() + held;
        }
        case EventKind::Leave:
            return leave(e);
        case EventKind::Remove:
            return remove(e);
        case EventKind::Restart: {
            if (e.target < 0) {
                // After a LandedThenFails: started again as it landed, or now.
                auto& s = nodes[static_cast<std::size_t>(last_fault)];
                if (std::exchange(s.landed_restarted, false)) {
                    return s.host->name() + ", started again already as its change file landed";
                }
                std::string why = ", restarted";
                if (s.landed_rule >= 0) {
                    s.host->faults().remove(s.landed_rule);
                    s.landed_rule = -1;
                    why = ", LandedThenFails not reached: restarted";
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
    std::string restart(Slot& s)
    {
        for (const int rule : s.held_rules) {
            s.host->faults().remove(rule);
        }
        s.held_rules.clear();
        s.host->stop();
        s.followed = nullptr;
        s.list_tries = 0;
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

    std::string leave(const Event& e)
    {
        const auto at = pick(e.target, [&](const Slot& s) {
            return !s.founder && s.state == Slot::State::Member && lib(s) != nullptr;
        });
        if (!at) {
            return "skipped: no member to leave";
        }
        auto& s = nodes[static_cast<std::size_t>(*at)];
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

    std::string remove(const Event& e)
    {
        const auto at = pick(e.target, [&](const Slot& s) {
            return !s.founder && s.state == Slot::State::Member && lib(s) != nullptr;
        });
        if (!at) {
            return "skipped: no member to remove";
        }
        auto* f = lib(nodes[0]);
        if (f == nullptr) {
            return "skipped: the founder does not hold the library";
        }
        auto& s = nodes[static_cast<std::size_t>(*at)];
        const auto machine = lib(s)->machine();
        const auto reply = node_fixture::run_on(
            *f,
            [uid = uid, machine, admin = *admin](seventhslide::sync::SyncStore& store, const Identity& me) {
                MemberLog(store, me, uid).remove(machine, admin);
                return nlohmann::json{{"ok", true}, {"wrote", true}};
            },
            within(ms(10000)));
        if (!reply || !reply->value("ok", false)) {
            return "the founder did not remove " + s.host->name() + ": "
                   + (reply ? reply->value("error", std::string()) : "no answer");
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

    /// ``s``'s library let go of for good, its folder left as it is.
    void let_go_for_good(Slot& s)
    {
        // Nothing of its held waits on: its link lets go of the library.
        for (const int rule : s.held_rules) {
            s.host->faults().remove(rule);
        }
        s.held_rules.clear();
        s.host->faults().let_all();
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
            // Started again as soon as it fires (``tick``); gone at the Restart
            // that follows if it has not.
            if (s.landed_rule >= 0) {
                plan.remove(s.landed_rule);
            }
            s.landed_rule = plan.add({.ops = {StoreOp::Write},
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
            s.host->clock().advance(s.host->node().link().shared().unanswered_ms + 1);
            if (s.state == Slot::State::Member && lib(s) == nullptr) {
                s.not_held = !s.host->hold_again(uid);
                follow_library(s);
            }
        }
        healed = true;
        for (auto& s : nodes) {
            if (s.host->running()) {
                const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
                (void)s.host->clock().looked(static_cast<int>(std::max<std::int64_t>(1, rest.count())));
            }
        }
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
                    (void)store.read_admin_key(fp);
                    return true;
                });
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
        // The founder's final list; when it cannot be read, nobody is live,
        // and the judge says why.
        if (const auto root = nodes[0].host->root(uid)) {
            try {
                seventhslide::sync::FolderStore store(seventhslide::library::sync_root(*root));
                const auto list = seventhslide::sync::read_members(store, uid);
                for (const auto& [machine, m] : list.members) {
                    state.listed[machine] = {m.removed, m.files_kept};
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
                const auto report = l->report();
                n.joined = report.shared;
                n.unsent = report.unsent;
                n.problem = report.problem;
                for (const auto& r : report.refused) {
                    n.refused.push_back(r.machine);
                }
                for (const auto& [machine, last] : report.waits) {
                    n.waits.push_back(machine);
                }
                n.applied = report.held;
                n.trouble = s.host->node().link().trouble(uid);
                n.store = read_store(l->root(), uid);
                if (auto* db = window(s); db != nullptr && n.joined) {
                    auto library = order::state_of(*db);
                    const auto counter = library.value(order::Aspect::Counter, "-", "-");
                    n.counter = counter.empty() ? 0 : std::atoll(counter.c_str());
                    library.forget(order::Aspect::Counter);  // every computer edits
                    n.library = std::move(library);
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
            last = read();
            last.never_quiet = std::move(unsettled);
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
        result.still_waiting_on_list.assign(still_waiting.begin(), still_waiting.end());
        result.outcomes = outcomes;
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
            std::deque<std::string> kept;
            for (std::string line; std::getline(lines, line);) {
                kept.push_back(line);
                if (kept.size() > 2000) {
                    kept.pop_front();
                }
            }
            for (const auto& line : kept) {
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
            if (!n.starts_with("counter: ")) {
                noted.push_back("seed " + std::to_string(r.seed) + ": " + n);
            }
        }
    }
    list("Lost to faults", lost);
    list("Noted", noted);
    return out.str();
}

}  // namespace seventhslide::test::world
