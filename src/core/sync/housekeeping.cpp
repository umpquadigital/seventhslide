#include "seventhslide/sync/housekeeping.hpp"

#include "seventhslide/db/schema.hpp"
#include "seventhslide/sync/change_file.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/snapshot.hpp"

#include <QDateTime>
#include <QString>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <optional>
#include <set>

namespace seventhslide::sync {
namespace {

QDateTime when(std::string_view iso)
{
    return QDateTime::fromString(QString::fromUtf8(iso), Qt::ISODate);
}

/// ``into`` with each of ``more``'s the higher.
void take_highest(std::map<std::string, std::int64_t>& into, const std::map<std::string, std::int64_t>& more)
{
    for (const auto& [machine, n] : more) {
        auto& had = into[machine];
        had = std::max(had, n);
    }
}

struct Labelled {
    SnapshotName name;
    SnapshotIndex label;
};

/// ``now`` (ISO 8601 UTC) on the clock parts are touched by.
std::optional<std::filesystem::file_time_type> file_time(std::string_view now)
{
    const auto at = when(now);
    if (!at.isValid()) {
        return std::nullopt;
    }
    // By how far it is from now on either clock: every platform has both.
    const auto from_now = std::chrono::milliseconds(at.toMSecsSinceEpoch() - QDateTime::currentMSecsSinceEpoch());
    return std::filesystem::file_time_type::clock::now()
           + std::chrono::duration_cast<std::filesystem::file_time_type::duration>(from_now);
}

/// Of ``here``, the parts no snapshot that stays names, untouched since
/// ``touched_before``.
std::vector<std::string> old_parts(const std::vector<PartFile>& here, const std::vector<Labelled>& snapshots,
                                   const std::vector<SnapshotName>& going,
                                   std::filesystem::file_time_type touched_before)
{
    std::set<std::string> named;
    for (const auto& s : snapshots) {
        if (std::ranges::find(going, s.name) == going.end()) {
            for (const auto& part : s.label.parts) {
                named.insert(part.sha256);
            }
        }
    }
    std::vector<std::string> out;
    for (const auto& part : here) {
        if (!named.contains(part.sha256) && part.touched < touched_before) {
            out.push_back(part.sha256);
        }
    }
    return out;
}

/// Whether every part ``label`` names is here, of its size (``sizes``, by
/// name).
bool whole(const SnapshotIndex& label, const std::map<std::string, std::int64_t>& sizes)
{
    return std::ranges::all_of(label.parts, [&](const SnapshotPartRef& ref) {
        const auto it = sizes.find(ref.sha256);
        return it != sizes.end() && it->second == ref.size;
    });
}

/// The label of snapshot ``name``'s index in ``store``.
/// Snapshot ``name``'s label; the whole index, its counter too, of one this
/// SeventhSlide reads whole.
SnapshotIndex label_of(SyncStore& store, const SnapshotName& name)
{
    const auto body = unseal(store.read_snapshot(name), "A sync snapshot").body;
    auto label = snapshot_index_label(body);
    if (label.format > k_snapshot_format || label.schema > db::k_schema_version) {
        return label;
    }
    return snapshot_index_from_json(body);
}

/// What computer ``machine`` is known to have applied of each computer's
/// change files, and when it was last heard from: what it said over a
/// connection (``heard``), and what it wrote, made on top of what it had
/// applied: its newest change file in ``store``, and its snapshots among
/// ``snapshots``.
struct Known {
    std::map<std::string, std::int64_t> applied;
    QDateTime latest;
};
Known known_of(SyncStore& store, const std::vector<Labelled>& snapshots, const std::string& machine,
               const std::map<std::string, Progress>& heard)
{
    Known out;
    const auto later = [&](const std::string& at) {
        if (const auto t = when(at); t.isValid() && (!out.latest.isValid() || t > out.latest)) {
            out.latest = t;
        }
    };
    if (const auto it = heard.find(machine); it != heard.end()) {
        take_highest(out.applied, it->second.applied);
        later(it->second.at);
    }
    if (const auto own = store.sequences(Numbered::Changes, machine); !own.empty()) {
        try {
            const auto file = change_file_label(
                unseal(store.read(Numbered::Changes, machine, own.back()), "A sync change file").body);
            take_highest(out.applied, file.seen);
            take_highest(out.applied, {{machine, file.sequence}});
            later(file.time);
        } catch (const std::exception&) {
            // its others say
        }
    }
    for (const auto& s : snapshots) {
        if (s.name.machine == machine) {
            take_highest(out.applied, s.label.files);
            later(s.label.time);
        }
    }
    return out;
}

/// ``applied``'s count for ``machine``; 0 for none.
std::int64_t count_in(const std::map<std::string, std::int64_t>& applied, const std::string& machine)
{
    const auto it = applied.find(machine);
    return it != applied.end() ? it->second : 0;
}

}  // namespace

OldFiles old_files(SyncStore& store, const Members& members, std::string_view me,
                   const std::map<std::string, std::int64_t>& applied_here, std::int64_t counter_here,
                   const std::map<std::string, Progress>& heard, std::string_view now)
{
    OldFiles out;
    std::vector<Labelled> snapshots;
    bool all_read = true;
    for (const auto& name : store.snapshots()) {
        try {
            snapshots.push_back({name, label_of(store, name)});
        } catch (const std::exception&) {
            // One that cannot be read is no one's to go by, and may name any
            // part here.
            all_read = false;
        }
    }
    const auto parts = store.parts();
    std::map<std::string, std::int64_t> sizes;
    for (const auto& part : parts) {
        sizes.emplace(part.sha256, part.size);
    }
    const auto most = [](const Labelled& a, const Labelled& b) { return older(a.name, b.name); };
    const auto newest = std::ranges::max_element(snapshots, most);
    // One to go by, with its parts here: a computer joining from it takes it
    // whole.
    std::vector<Labelled> readable;
    std::ranges::copy_if(snapshots, std::back_inserter(readable), [&](const Labelled& s) {
        return s.label.format <= k_snapshot_format && s.label.schema <= db::k_schema_version
               && s.label.counter <= counter_here + k_counter_leap && whole(s.label, sizes);
    });
    const auto basis = std::ranges::max_element(readable, most);
    if (basis != readable.end()) {
        for (const auto& s : snapshots) {
            if (s.name != basis->name && s.name != newest->name && older(s.name, basis->name)) {
                out.snapshots.push_back(s.name);
            }
        }
    }
    // Parts go even with no snapshot to go by (a writer stopped part way),
    // but none while a snapshot here cannot be read.
    if (const auto at = file_time(now); at && all_read) {
        out.parts_touched_before = *at - std::chrono::days(k_part_grace_days);
        out.parts = old_parts(parts, snapshots, out.snapshots, out.parts_touched_before);
    }
    if (basis == readable.end()) {
        return out;
    }

    // As far as the snapshot holds and this computer has applied...
    auto through = basis->label.files;
    for (auto& [machine, n] : through) {
        n = std::min(n, count_in(applied_here, machine));
    }
    // ...and every member heard from lately has applied.
    const auto now_at = when(now);
    for (const auto& [machine, member] : members.members) {
        if (member.removed || machine == me) {
            continue;
        }
        const auto known = known_of(store, snapshots, machine, heard);
        if (known.latest.isValid() && now_at.isValid() && known.latest.daysTo(now_at) > k_stale_days) {
            continue;  // away for long: when it is back, it catches up, or is apart (``apart``)
        }
        for (auto& [m, n] : through) {
            n = std::min(n, count_in(known.applied, m));
        }
    }
    for (const auto& [machine, n] : through) {
        if (n > store.dropped_through(machine)) {
            out.changes_through.emplace(machine, n);
        }
    }
    return out;
}

std::map<std::string, std::int64_t> gone_here(SyncStore& store,
                                              const std::map<std::string, std::int64_t>& applied_here)
{
    std::map<std::string, std::int64_t> gone;
    for (const auto& [machine, applied] : applied_here) {
        if (const auto n = std::min(store.dropped_through(machine), applied); n > 0) {
            gone.emplace(machine, n);
        }
    }
    return gone;
}

bool attested(SyncStore& store, const std::map<std::string, std::int64_t>& holds,
              const std::map<std::string, std::int64_t>& applied_here, const std::map<std::string, Progress>& heard)
{
    return std::ranges::all_of(holds, [&](const auto& held) {
        const auto& [machine, n] = held;
        if (n <= count_in(applied_here, machine) || n <= store.dropped_through(machine)) {
            return true;
        }
        if (const auto here = store.sequences(Numbered::Changes, machine); !here.empty() && n <= here.back()) {
            return true;
        }
        return std::ranges::any_of(heard, [&](const auto& h) { return n <= count_in(h.second.applied, machine); });
    });
}

bool apart(SyncStore& store, const SnapshotName& newest, const std::map<std::string, std::int64_t>& newest_holds,
           const std::map<std::string, std::int64_t>& gone, const std::map<std::string, Progress>& heard)
{
    if (gone.empty()) {
        return false;
    }
    // Its writer has at least what it holds: read further only past that.
    const auto beyond = [&](const std::map<std::string, std::int64_t>& had) {
        return std::ranges::any_of(gone, [&](const auto& g) { return g.second > count_in(had, g.first); });
    };
    if (!beyond(newest_holds)) {
        return false;
    }
    std::vector<Labelled> its;
    for (const auto& name : store.snapshots()) {
        if (name.machine == newest.machine) {
            try {
                its.push_back({name, label_of(store, name)});
            } catch (const std::exception&) {
                // its others say
            }
        }
    }
    return beyond(known_of(store, its, newest.machine, heard).applied);
}

void let_go(SyncStore& store, const OldFiles& old)
{
    for (const auto& [machine, n] : old.changes_through) {
        store.drop_changes_through(machine, n);
    }
    // The snapshots first: one in the store is always whole. The parts of one
    // that stays, stay.
    std::set<std::string> kept;
    for (const auto& name : old.snapshots) {
        if (store.remove_snapshot(name)) {
            continue;
        }
        try {
            for (const auto& part : label_of(store, name).parts) {
                kept.insert(part.sha256);
            }
        } catch (const std::exception&) {
            return;  // it may name any of them
        }
    }
    for (const auto& sha256 : old.parts) {
        if (!kept.contains(sha256)) {
            store.remove_part(sha256, old.parts_touched_before);
        }
    }
}

}  // namespace seventhslide::sync
