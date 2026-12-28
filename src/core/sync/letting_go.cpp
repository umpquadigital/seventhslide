#include "seventhslide/sync/letting_go.hpp"

#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/sync_start.hpp"

#include <QDateTime>
#include <QString>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <vector>

namespace seventhslide::sync {
namespace {

QDateTime when(std::string_view iso)
{
    return QDateTime::fromString(QString::fromUtf8(iso), Qt::ISODate);
}

/// ``counts``, each no more than in ``most``.
void hold_to(FileCounts& counts, const FileCounts& most)
{
    for (auto& [machine, count] : counts) {
        count = std::min(count, count_of(most, machine));
    }
}

/// What a member is known to have folded in, and when it was last heard from: by
/// what it said, and by what it wrote, made with all it had.
struct Known {
    FileCounts holds;
    QDateTime latest;
};

Known known_of(const std::string& machine, const StoreLabels& labels, const std::map<std::string, Progress>& heard)
{
    Known out;
    const auto later = [&out](const std::string& at) {
        if (const auto time = when(at); time.isValid() && (!out.latest.isValid() || time > out.latest)) {
            out.latest = time;
        }
    };
    if (const auto said = heard.find(machine); said != heard.end()) {
        raise(out.holds, said->second.applied);
        later(said->second.at);
    }
    const auto& files = labels.files();
    for (auto it = files.lower_bound({machine, 0}); it != files.end() && it->first.machine == machine; ++it) {
        const auto& label = it->second.label;
        raise(out.holds, label.seen);
        raise(out.holds, {{machine, label.file.sequence}});
        later(label.origin.time);
    }
    for (const auto& [name, snapshot] : labels.snapshots()) {
        if (name.machine == machine) {
            raise(out.holds, counts_in(snapshot.label));
            later(snapshot.label.origin.time);
        }
    }
    return out;
}

/// The last of ``machine``'s files up to ``through`` that ends what was sent in
/// one go, as far as the files here tell.
std::int64_t end_of_one_go(const StoreLabels& labels, const std::string& machine, std::int64_t through)
{
    for (; through > 0; --through) {
        const auto file = labels.files().find({machine, through});
        if (file == labels.files().end() || file->second.label.last == through) {
            break;
        }
    }
    return through;
}

/// How far each computer's change files may go, by snapshots that hold
/// ``together``.
FileCounts files_to_go(SyncStore& store, const StoreLabels& labels, const Members& list, const std::string& me,
                       const FileCounts& held, const std::map<std::string, Progress>& heard, FileCounts together,
                       std::string_view now)
{
    hold_to(together, held);
    const auto today = when(now);
    for (const auto& [machine, member] : list.members) {
        if (member.removed || machine == me || !holds_library(member.role)) {
            continue;
        }
        auto known = known_of(machine, labels, heard);
        if (!known.latest.isValid()) {
            known.latest = std::max(when(member.joined), when(list.members.at(me).joined));
        }
        if (known.latest.isValid() && known.latest.daysTo(today) > k_stale_days) {
            continue;
        }
        hold_to(together, known.holds);
    }
    FileCounts out;
    for (const auto& [machine, count] : together) {
        const auto through = end_of_one_go(labels, machine, count);
        if (through > store.dropped_through(machine)) {
            out.emplace(machine, through);
        }
    }
    return out;
}

/// The snapshots that ``joinable`` need no more.
std::vector<SnapshotName> snapshots_to_go(const StoreLabels& labels, const Gate& gate,
                                          std::vector<SnapshotLabel> joinable)
{
    std::vector<SnapshotName> out;
    const auto all = held_together(joinable);
    std::set<SnapshotName, StoreLabels::Older> serve;
    std::ranges::sort(joinable, [](const auto& a, const auto& b) { return older(a.name(), b.name()); });
    while (!joinable.empty()) {
        const auto oldest = joinable.front();
        joinable.erase(joinable.begin());
        serve.insert(oldest.name());
        if (!of_use(counts_in(oldest), held_together(joinable))) {
            out.push_back(oldest.name());
        }
    }
    for (const auto& [name, snapshot] : labels.snapshots()) {
        if (serve.contains(name)) {
            continue;
        }
        auto counts = counts_in(snapshot.label);
        if (!gate.members().may_write(name.machine)) {
            counts = counting(counts, gate);
        }
        if (!of_use(counts, all)) {
            out.push_back(name);
        }
    }
    return out;
}

/// ``now`` less ``days``, on the clock parts are touched by.
std::filesystem::file_time_type days_before(std::string_view now, int days)
{
    // By how far it is from now on either clock: every platform has both.
    const std::chrono::milliseconds from_now(QDateTime::currentDateTimeUtc().msecsTo(when(now)));
    return std::filesystem::file_time_type::clock::now()
           + std::chrono::duration_cast<std::filesystem::file_time_type::duration>(from_now
                                                                                   - std::chrono::days(days));
}

}  // namespace

void let_files_go(SyncStore& store, StoreLabels& labels, const Gate& gate, const std::string& me,
                  const FileCounts& held, const std::map<std::string, Progress>& heard, std::string_view now)
{
    if (!when(now).isValid()) {
        return;
    }
    // Whoever gives a snapshot to another computer sets a damaged part of it aside.
    const auto parts = store.parts();
    const auto here = [&](const SnapshotPartRef& ref) {
        return std::ranges::binary_search(parts, ref.sha256, {}, &PartFile::sha256);
    };
    std::vector<SnapshotName> broken;
    for (const auto& [name, snapshot] : labels.snapshots()) {
        if (!std::ranges::all_of(snapshot.label.parts, here)) {
            broken.push_back(name);
        }
    }
    std::ranges::for_each(broken, [&](const auto& name) { labels.set_aside(name); });

    FileCounts files;
    std::vector<SnapshotName> snapshots;
    for (bool sound = false; !sound;) {
        const auto joinable = labels.joinable(gate);
        files = files_to_go(store, labels, gate.members(), me, held, heard, held_together(joinable), now);
        snapshots = snapshots_to_go(labels, gate, joinable);
        // Read only where something goes by them. One that turns out not to serve
        // is among them no more.
        sound = (files.empty() && snapshots.empty()) || std::ranges::all_of(joinable, [&](const auto& label) {
                    return labels.snapshots().at(label.name()).whole || labels.read_state(label.name());
                });
    }
    for (const auto& [machine, through] : files) {
        store.drop_changes_through(machine, through);
    }
    // The snapshots first: one in the store is always whole.
    std::set<std::string> named;
    for (const auto& [name, snapshot] : labels.snapshots()) {
        if (std::ranges::find(snapshots, name) != snapshots.end() && store.remove_snapshot(name)) {
            continue;
        }
        for (const auto& part : snapshot.label.parts) {
            named.insert(part.sha256);
        }
    }
    if (labels.knows_every_snapshot()) {
        const auto wanted_since = days_before(now, k_part_grace_days);
        for (const auto& part : parts) {
            if (!named.contains(part.sha256) && part.touched < wanted_since) {
                store.remove_part(part.sha256, wanted_since);
            }
        }
    }
}

}  // namespace seventhslide::sync
