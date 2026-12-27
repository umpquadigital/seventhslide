#include "seventhslide/sync/sync_start.hpp"

#include "seventhslide/sync/member_list.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>

namespace seventhslide::sync {

FileCounts counting(const FileCounts& held, const Gate& gate)
{
    FileCounts out;
    for (const auto& [machine, count] : held) {
        out.emplace(machine, gate.may_count(machine, count) ? count : gate.counted(machine));
    }
    return out;
}

Owed owed_by(const std::string& machine, const FileCounts& held, const Gate& gate)
{
    const auto* self = gate.members().find(machine);
    if (self == nullptr || self->removed) {
        return Owed::Stop;
    }
    if (self->to_move()) {
        return Owed::Move;
    }
    if (std::ranges::all_of(held, [&](const auto& file) { return gate.may_count(file.first, file.second); })) {
        return Owed::Nothing;
    }
    if (!edits(self->role)) {
        return Owed::Rebuild;
    }
    const FileId next{machine, count_of(held, machine) + 1};
    const bool helps = std::ranges::any_of(held, [&](const auto& file) {
        return !gate.may_count(file.first, file.second) && gate.would_raise(next, file.first, file.second);
    });
    return helps ? Owed::Vouch : Owed::Nothing;
}

Sources sources_of(const FileCounts& needed, const FileCounts& held, std::vector<SnapshotLabel> joinable,
                   const std::map<std::string, std::set<std::int64_t>>& stored)
{
    Sources out;
    // How many files of each computer the library holds with what is found.
    auto through = held;
    const auto go_on = [&] {
        for (const auto& [machine, files] : stored) {
            auto& last = through[machine];
            for (auto it = files.upper_bound(last); it != files.end() && *it == last + 1; ++it) {
                ++last;
            }
        }
    };
    const auto lacks = [&](const std::string& machine) {
        return count_of(through, machine) < count_of(needed, machine);
    };
    go_on();
    std::ranges::sort(joinable, [](const auto& a, const auto& b) { return older(b.name(), a.name()); });
    for (const auto& snapshot : joinable) {
        if (std::ranges::none_of(snapshot.files, [&](const auto& writer) {
                return lacks(writer.first) && writer.second.count > count_of(through, writer.first);
            })) {
            continue;
        }
        out.snapshots.push_back(snapshot.name());
        for (const auto& [machine, writer] : snapshot.files) {
            auto& last = through[machine];
            last = std::max(last, writer.count);
        }
        go_on();
    }
    for (const auto& [machine, count] : needed) {
        if (lacks(machine)) {
            out.missing.insert(machine);
        }
    }
    return out;
}

std::vector<FileId> ready_of(FileCounts held, const std::map<FileId, FileLabel>& stored)
{
    std::set<std::string> machines;
    for (const auto& [file, label] : stored) {
        machines.insert(file.machine);
    }
    std::vector<FileId> out;
    auto counted = files_counted(held);
    // The next of ``machine``'s that were sent in one go, into ``out``.
    const auto add_next = [&](const std::string& machine) {
        const auto next = stored.find({machine, count_of(held, machine) + 1});
        if (next == stored.end() || next->second.counter > most_counter(counted + 1)) {
            return false;
        }
        const auto last = next->second.last;
        const auto in_it = [&](const auto& other, std::int64_t sequence) {
            return other->first == FileId{machine, sequence} && other->second.last == last;
        };
        auto first = next;
        while (first != stored.begin() && in_it(std::prev(first), first->first.sequence - 1)) {
            --first;
        }
        auto end = next;
        for (auto sequence = next->first.sequence; end != stored.end() && in_it(end, sequence); ++sequence) {
            ++end;
        }
        if (std::prev(end)->first.sequence != last) {
            return false;
        }
        std::ranges::transform(first, end, std::back_inserter(out), [](const auto& file) { return file.first; });
        counted += last - std::exchange(held[machine], last);
        return true;
    };
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& machine : machines) {
            while (add_next(machine)) {
                grew = true;
            }
        }
    }
    return out;
}

}  // namespace seventhslide::sync
