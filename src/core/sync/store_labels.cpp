#include "seventhslide/sync/store_labels.hpp"

#include "seventhslide/db/schema.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace seventhslide::sync {
namespace {

bool is_newer(int format, int of_this_build, int schema)
{
    return format > of_this_build || schema > db::k_schema_version;
}

}  // namespace

FileCounts counts_in(const SnapshotLabel& label)
{
    FileCounts out;
    for (const auto& [machine, writer] : label.files) {
        out.emplace(machine, writer.count);
    }
    return out;
}

FileCounts held_together(const std::vector<SnapshotLabel>& snapshots)
{
    FileCounts out;
    for (const auto& snapshot : snapshots) {
        raise(out, counts_in(snapshot));
    }
    return out;
}

bool of_use(const FileCounts& files, const FileCounts& together)
{
    return std::ranges::any_of(files,
                               [&](const auto& file) { return file.second > count_of(together, file.first); });
}

template <class Read>
auto StoreLabels::reading(const FileId& file, Read read) -> std::optional<decltype(read())>
{
    try {
        return read();
    } catch (const DamagedFile&) {
        if (on_damaged_) {
            on_damaged_(file);
            store_.set_aside(Numbered::Changes, file.machine, file.sequence);
        } else {
            left_damaged_ = true;
        }
    } catch (const RefusedFile& ex) {
        refused_.emplace(file, ex.what());
    }
    return std::nullopt;
}

void StoreLabels::look(const Members& list)
{
    left_damaged_ = false;
    unread_ = false;
    look_at_files(list);
    look_at_snapshots(list);
    vouches_.forget();
}

void StoreLabels::look_at_files(const Members& list)
{
    std::set<FileId> here;
    for (const auto& machine : store_.machines(Numbered::Changes)) {
        const auto* key = list.key_of(machine);
        for (const auto sequence : store_.sequences(Numbered::Changes, machine)) {
            const FileId file{machine, sequence};
            here.insert(file);
            if (key == nullptr || files_.contains(file) || refused_.contains(file)) {
                continue;
            }
            std::string text;
            try {
                text = store_.read(Numbered::Changes, machine, sequence);
            } catch (const StoreUnreadable&) {
                unread_ = true;
                continue;
            }
            if (auto read = reading(file, [&] { return read_change_file_label(list.library, file, *key, text); })) {
                add(std::move(read->label), static_cast<std::int64_t>(text.size()), std::move(read->stamp));
            }
        }
    }
    const auto gone = [&here](const auto& file) { return !here.contains(file.first); };
    std::erase_if(files_, gone);
    std::erase_if(refused_, gone);
}

void StoreLabels::look_at_snapshots(const Members& list)
{
    std::set<SnapshotName, Older> here;
    for (const auto& name : store_.snapshots()) {
        here.insert(name);
        const auto* key = list.key_of(name.machine);
        if (key == nullptr || snapshots_.contains(name)) {
            continue;
        }
        try {
            auto label = read_snapshot_index(list.library, name, *key, store_.read_snapshot(name));
            vouches_.add(label);
            const bool newer = is_newer(label.format, k_snapshot_file_format, label.schema);
            snapshots_.emplace(name, Snapshot{std::move(label), newer});
        } catch (const DamagedFile&) {
            store_.set_aside_snapshot(name);
        } catch (const RefusedFile&) {
            // Nobody gives one, and it would be in the way of one so named.
            store_.set_aside_snapshot(name);
        } catch (const StoreUnreadable&) {
            unread_ = true;
        }
    }
    knows_every_snapshot_ = std::ranges::all_of(here, [this](const auto& name) { return snapshots_.contains(name); });
    std::erase_if(snapshots_, [&here](const auto& snapshot) { return !here.contains(snapshot.first); });
}

void StoreLabels::set_aside(const SnapshotName& name)
{
    for (const auto& part : snapshots_.at(name).label.parts) {
        static_cast<void>(store_.keep_part(part.sha256));  // none is let go of meanwhile
    }
    store_.set_aside_snapshot(name);
    snapshots_.erase(name);
    vouches_.forget();
}

std::vector<SnapshotLabel> StoreLabels::joinable(const Gate& gate) const
{
    std::vector<SnapshotLabel> out;
    for (const auto& [name, snapshot] : snapshots_) {
        if (!snapshot.newer && !snapshot.refused && gate.may_join(snapshot.label)) {
            out.push_back(snapshot.label);
        }
    }
    return out;
}

Stamps StoreLabels::stamps() const
{
    Stamps out;
    for (const auto& [file, there] : files_) {
        if (!there.stamp.digest.empty()) {
            out.emplace_hint(out.end(), file, there.stamp);
        }
    }
    for (const auto& [name, snapshot] : snapshots_) {
        for (const auto& [machine, files] : snapshot.label.files) {
            out.try_emplace({machine, files.count}, files.stamp);
        }
    }
    return out;
}

void StoreLabels::add(FileLabel label, std::int64_t size, Stamp stamp)
{
    vouches_.add(label);
    const bool newer = is_newer(label.format, k_change_file_format, label.schema);
    const auto file = label.file;
    files_.insert_or_assign(file, File{std::move(label), size, newer, std::move(stamp)});
}

void StoreLabels::add(SnapshotLabel label)
{
    vouches_.add(label);
    const auto name = label.name();
    snapshots_.insert_or_assign(name, Snapshot{.label = std::move(label), .whole = true});
}

std::optional<ReadChangeFile> StoreLabels::read(const Members& list, const FileId& file)
{
    const auto text = store_.read(Numbered::Changes, file.machine, file.sequence);
    const auto* key = list.key_of(file.machine);
    if (key == nullptr) {
        throw std::logic_error("A change file whose writer is not known is read");
    }
    auto out = reading(file, [&] { return read_change_file(list.library, file, *key, text); });
    if (!out) {
        files_.erase(file);
    }
    return out;
}

std::optional<ReplicatedState> StoreLabels::read_state(const SnapshotName& name, const HeldContent& held)
{
    auto& snapshot = snapshots_.at(name);
    std::string part;
    try {
        auto out = read_snapshot_state(
            snapshot.label,
            [&](const SnapshotPartRef& ref) {
                part = ref.sha256;
                if (!store_.keep_part(part)) {
                    throw DamagedFile("A part of a sync snapshot is gone");
                }
                return store_.read_part(part);
            },
            held);
        snapshot.whole = true;
        return out;
    } catch (const RefusedFile&) {
        snapshot.refused = true;
        return std::nullopt;
    } catch (const DamagedFile&) {
        store_.set_aside_part(part);
        set_aside(name);
        return std::nullopt;
    } catch (const StoreUnreadable&) {
        snapshots_.erase(name);
        knows_every_snapshot_ = false;
        unread_ = true;
        return std::nullopt;
    }
}

}  // namespace seventhslide::sync
