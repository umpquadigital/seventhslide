#include "seventhslide/link/fetch_plan.hpp"

#include "peer_internal.hpp"

#include "seventhslide/link/library_store.hpp"

#include <algorithm>
#include <iterator>

namespace seventhslide::link {
namespace {

/// The numbers of shared log entries or change files in ``view``, by
/// computer.
const StoreView::Numbers& listed(const StoreView& view, sync::Numbered kind)
{
    if (!view.unlisted.empty()) {
        throw sync::StoreUnreadable(view.unlisted);
    }
    return kind == sync::Numbered::Log ? view.log : view.changes;
}

}  // namespace

const std::map<std::string, std::int64_t>& Have::last(sync::Numbered kind) const
{
    switch (kind) {
    case sync::Numbered::Log:
        return log;
    case sync::Numbered::Changes:
        break;
    }
    return changes;
}

const std::vector<std::int64_t>& numbers_here(const StoreView& view, sync::Numbered kind, const std::string& machine)
{
    static const std::vector<std::int64_t> none;
    const auto& by_machine = listed(view, kind);
    const auto it = by_machine.find(machine);
    return it != by_machine.end() ? *it->second : none;
}

std::set<std::string> machines_here(const StoreView& view, sync::Numbered kind)
{
    std::set<std::string> out;
    for (const auto& [machine, numbers] : listed(view, kind)) {
        out.insert(machine);
    }
    return out;
}

std::int64_t dropped_through(const StoreView& view, const std::string& machine)
{
    const auto it = view.dropped.find(machine);
    return it != view.dropped.end() ? it->second : 0;
}

WantPlan plan(const PlanAsk& ask)
{
    const auto& table = ask.table;
    const auto& uid = ask.library;
    WantPlan out;
    // Not to be asked of it now (``FetchTable::blocked``), or held or fetched
    // here already, over any connection. Coming, only what blocks it counts:
    // what is held or fetched elsewhere is still on its way.
    const auto skip = [&](const std::string& name) {
        if (table.blocked(uid, ask.by, name)) {
            return true;
        }
        const auto* fetch = table.find(uid, name);
        return !ask.coming && fetch != nullptr;
    };
    int count = 0;
    const auto full = [&] { return !ask.coming && count >= k_want_batch; };
    const auto numbered = [&](sync::Numbered kind, const char* key,
                              std::vector<std::pair<std::string, std::int64_t>>& into) {
        // Listed and read only for a computer with files here (or change
        // files let go of here): of any other, none are here.
        const auto known = machines_here(ask.here, kind);
        // Of log entries, which are taken in turn, one not kept here holds back
        // the rest; change files are kept out of turn.
        const bool in_turn = kind != sync::Numbered::Changes;
        for (const auto& [machine, last] : ask.there.last(kind)) {
            if (full()) {
                return;
            }
            if (table.stopped(uid, ask.by, std::string(key) + "/" + machine + "/", in_turn)) {
                continue;
            }
            // Every one missing here, gaps too: a file can be stored out of
            // turn (one held for its media while a later one is not). But
            // for change files let go of as old, here or there: there, one
            // past that said missing is not there as said, and stops the
            // asking (``FetchTable::stopped``) with no honest file left
            // behind.
            const std::vector<std::int64_t>* mine = nullptr;
            std::int64_t from = 1;
            if (known.contains(machine)) {
                mine = &numbers_here(ask.here, kind, machine);
                if (kind == sync::Numbered::Changes) {
                    from = dropped_through(ask.here, machine) + 1;
                }
            }
            if (kind == sync::Numbered::Changes) {
                from = std::max(from, ask.there.let_go(machine) + 1);
            }
            for (auto n = from; n <= last && !full(); ++n) {
                if (mine != nullptr && std::ranges::binary_search(*mine, n)) {
                    continue;
                }
                const auto name = item(key, machine, n);
                if (in_turn && (table.said(uid, ask.by, name) & FetchTable::flag(FetchTable::Said::NotYet)) != 0) {
                    break;  // nor any after it, till it is let in
                }
                if (skip(name)) {
                    continue;
                }
                if (kind == sync::Numbered::Changes && !ask.may_count(machine, n)) {
                    break;  // nor any later one of this computer's, for now
                }
                into.emplace_back(machine, n);
                ++count;
                if (ask.coming) {
                    return;
                }
            }
        }
    };
    // The newest that holds a file those here that may be joined do not hold
    // together: no snapshot holds all of every other. Fetched by another
    // connection, none is, nor an older one.
    const auto snapshot_of_use = [&]() -> std::optional<sync::SnapshotName> {
        const auto name_of = [](const SnapshotCounts& s) {
            return item(StoreFile::Snapshot, s.name.machine, s.name.files);
        };
        const SnapshotCounts* newest = nullptr;
        for (const auto& there : ask.there.snapshots) {
            if ((newest == nullptr || sync::older(newest->name, there.name))
                && std::ranges::find(ask.here.snapshots, there.name, &SnapshotCounts::name) == ask.here.snapshots.end()
                && sync::of_use(there.files, ask.here.in_snapshots) && !table.blocked(uid, ask.by, name_of(there))) {
                newest = &there;
            }
        }
        if (newest == nullptr || (!ask.coming && table.claimed(uid, name_of(*newest)))) {
            return std::nullopt;
        }
        return newest->name;
    };
    if (ask.coming) {
        numbered(sync::Numbered::Changes, store_file_name(StoreFile::Change), out.changes);
        if (out.changes.empty()) {
            out.snapshot = snapshot_of_use();
        }
        return out;
    }
    if (ask.log_only) {
        if (!ask.members_only) {
            numbered(sync::Numbered::Log, "log", out.log);
        }
        return out;
    }
    for (const auto& digest : ask.entries) {
        if (ask.here.members.has(digest)) {
            continue;
        }
        if (full()) {
            break;
        }
        const auto name = item("member", digest);
        if (table.claimed(uid, name) || table.troubled(uid, name)) {
            out.held_up = digest;
            break;
        }
        out.members.push_back(digest);
        ++count;
    }
    if (ask.members_only) {
        return out;
    }
    if (ask.admin_keys) {
        const auto& mine = ask.here.admin_keys;
        for (const auto& fp : ask.there.admin_keys) {
            if (std::ssize(out.admin_keys) >= k_want_batch) {
                break;
            }
            const bool planned = std::ranges::find(out.admin_keys, fp) != out.admin_keys.end();
            if (std::ranges::find(mine, fp) == mine.end() && !planned && !skip(item("admin_key", fp))) {
                out.admin_keys.push_back(fp);
            }
        }
    }
    numbered(sync::Numbered::Changes, store_file_name(StoreFile::Change), out.changes);
    // One at a time: each waits here, index and all, for its parts.
    if (!table.any(ask.by, uid, item(store_file_name(StoreFile::Snapshot), ""))) {
        out.snapshot = snapshot_of_use();
    }
    // In what room the others leave: nothing waits for it, and it only grows.
    numbered(sync::Numbered::Log, "log", out.log);
    return out;
}

}  // namespace seventhslide::link
