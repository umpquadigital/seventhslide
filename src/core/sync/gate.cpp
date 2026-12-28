#include "seventhslide/sync/gate.hpp"

#include "seventhslide/sync/admin_key.hpp"
#include "seventhslide/sync/shared_log.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace seventhslide::sync {
namespace {

[[noreturn]] void refuse(std::string_view what, const std::string& why)
{
    throw std::runtime_error(std::string(what) + " was refused: " + why + ".");
}

[[noreturn]] void not_yet(std::string_view what, const std::string& why)
{
    throw NotYet(std::string(what) + " was refused: " + why + ".");
}

}  // namespace

void Vouches::take(Found& found)
{
    std::lock_guard lock(mu_);
    for (auto& [machine, writer] : found) {
        auto& had = writers_[machine];
        had.files.merge(writer.files);
        for (const auto& [files, snapshot] : writer.snapshots) {
            auto& same = had.snapshots[files];
            raise(same.counts, snapshot.counts);
            for (const auto& [last, seen] : snapshot.built_on) {
                raise(same.built_on[last], seen);
            }
        }
    }
}

void Vouches::add(const FileLabel& label)
{
    Found found;
    found[label.file.machine].files.emplace(label.file.sequence, label.seen);
    take(found);
}

void Vouches::add(const SnapshotLabel& label)
{
    Found found;
    auto& made = found[label.machine].snapshots[label.name().files];
    for (const auto& [machine, files] : label.files) {
        if (machine != label.machine) {
            made.counts.emplace(machine, files.count);
        }
        made.built_on.emplace(FileId{machine, files.count}, files.built_on);
    }
    take(found);
}

void Vouches::forget()
{
    std::map<std::string, std::int64_t> gone;
    std::set<std::pair<std::string, std::int64_t>> here;
    try {
        for (const auto& machine : store_.machines(Numbered::Changes)) {
            gone.emplace(machine, store_.dropped_through(machine));
        }
        for (const auto& name : store_.snapshots()) {
            here.emplace(name.machine, name.files);
        }
    } catch (const StoreUnreadable&) {
        return;  // not known now: at the next look
    }
    std::lock_guard lock(mu_);
    for (const auto& [machine, through] : gone) {
        if (const auto it = writers_.find(machine); it != writers_.end()) {
            it->second.files.erase(it->second.files.begin(), it->second.files.upper_bound(through));
        }
    }
    for (auto& writer : writers_) {
        std::erase_if(writer.second.snapshots,
                      [&](const auto& snapshot) { return !here.contains({writer.first, snapshot.first}); });
    }
}

std::int64_t Vouches::up_to(std::string_view machine, const Members& list) const
{
    const std::string of(machine);
    std::int64_t out = 0;
    const auto said = [&](const Seen& seen) {
        const auto it = seen.find(of);
        return it != seen.end() ? it->second : 0;
    };
    // What ``writer``'s file ``at`` was made on top of.
    const auto take_claim = [&](const std::string& writer, std::int64_t at, const Seen& seen) {
        if (const auto count = said(seen); count > out && writer != of) {
            out = std::max(out, list.claimed(of, writer, at, count));
        }
    };
    std::lock_guard lock(mu_);
    for (const auto& [writer, made] : writers_) {
        // The last first: it mostly says the most, and the rest are passed by.
        const auto end = made.files.upper_bound(list.counted(writer));
        for (auto it = std::make_reverse_iterator(end); it != made.files.rend(); ++it) {
            take_claim(writer, it->first, it->second);
        }
        if (!list.may_write(writer)) {
            continue;
        }
        for (const auto& [files, snapshot] : made.snapshots) {
            out = std::max(out, said(snapshot.counts));
            for (const auto& [last, seen] : snapshot.built_on) {
                if (list.may_have_written(last.machine, last.sequence)) {
                    take_claim(last.machine, last.sequence, seen);
                }
            }
        }
    }
    return out;
}

std::int64_t Gate::counted(std::string_view machine) const
{
    if (!members_.holds_library(machine)) {
        return 0;
    }
    const auto by_list = members_.counted(machine);
    return vouches_ != nullptr && by_list != k_all_files ? std::max(by_list, vouches_->up_to(machine, members_))
                                                         : by_list;
}

bool Gate::would_raise(const FileId& file, std::string_view machine, std::int64_t count) const
{
    return members_.holds_library(machine) && members_.may_have_written(file.machine, file.sequence)
           && members_.claimed(machine, file.machine, file.sequence, count) > counted(machine);
}

bool Gate::may_count(std::string_view machine, std::int64_t sequence) const
{
    return members_.may_have_written(machine, sequence) || sequence <= counted(machine);
}

const crypto::PublicKey& Gate::writer(std::string_view machine, std::string_view what) const
{
    const auto* key = members_.key_of(machine);
    if (key == nullptr) {
        not_yet(what, "it is from a computer this one does not know as a member");
    }
    return *key;
}

namespace {
constexpr std::string_view k_change_file = "A sync change file";
constexpr std::string_view k_snapshot = "A sync snapshot";
}  // namespace

ReadChangeFile Gate::changes(const FileId& file, std::string_view text) const
{
    constexpr std::string_view what = k_change_file;
    const auto& key = writer(file.machine, what);
    if (!members_.holds_library(file.machine)) {
        refuse(what, "it is from a signage machine, which writes nothing to a library");
    }
    return sync::read_change_file(members_.library, file, key, text);
}

void Gate::admit_change_file(std::string_view machine, std::int64_t sequence) const
{
    if (!may_count(machine, sequence)) {
        not_yet(k_change_file, "it is from a computer that may not change this library");
    }
}

SnapshotLabel Gate::snapshot_label(const SnapshotName& name, std::string_view text) const
{
    constexpr std::string_view what = k_snapshot;
    const auto& writers = writer(name.machine, what);
    if (!members_.may_write(name.machine)) {
        refuse(what, "it is from a computer that may not write snapshots of this library");
    }
    auto label = read_snapshot_index(members_.library, name, writers, text);
    for (const auto& [machine, files] : label.files) {
        const auto* key = members_.key_of(machine);
        if (key == nullptr) {
            not_yet(what, "it counts the files of a computer this one does not know");
        }
        if (!is_stamp(*key, files.stamp, change_file_name(members_.library, {machine, files.count}))) {
            refuse(what, "it counts files of a computer that did not stamp them");
        }
    }
    return label;
}

bool Gate::may_join(const SnapshotLabel& label) const
{
    return members_.may_write(label.machine) && std::ranges::all_of(label.files, [this](const auto& files) {
        return may_count(files.first, files.second.count);
    });
}

void Gate::log_entry(std::string_view machine, std::int64_t sequence, std::string_view text) const
{
    constexpr std::string_view what = "A shared log entry";
    ReadLogEntry read;
    try {
        read = read_log_entry(text);
    } catch (const NewerFormat&) {
        throw;
    } catch (const std::exception& ex) {
        refuse(what, std::string("it could not be read (") + ex.what() + ")");
    }
    const auto* member = members_.find(machine);
    if (member == nullptr) {
        not_yet(what, "it is from a computer this one does not know as a member");
    }
    if (read.signer != member->key) {
        refuse(what, "it is signed with a key that is not that computer's");
    }
    if (read.entry.machine != machine || read.entry.sequence != sequence) {
        refuse(what, "it is not the entry its name says");
    }
    if (read.library != members_.library) {
        refuse(what, "it belongs to another library");
    }
    // Its computer an editor on the list now, under whichever machine id: a
    // note it wrote under one it left stays in the log.
    if (std::ranges::none_of(members_.on_list(member->key),
                             [&](const Member* now) { return members_.may_write(now->machine); })) {
        refuse(what, "it is from a computer that may not write to this library");
    }
}

void Gate::admin_key(std::string_view fingerprint, std::string_view text) const
{
    constexpr std::string_view what = "A sync locked admin key";
    const auto locked = read_locked_admin_key(text);
    if (!locked) {
        refuse(what, "it is not one signed by the key it locks");
    }
    if (locked->admin.fingerprint() != fingerprint) {
        refuse(what, "it is not the key its name says");
    }
    if (!members_.founded()) {
        not_yet(what, "the member list it is checked against is not here yet");
    }
    if (locked->admin != members_.admin) {
        refuse(what, "it is not this library's admin key");
    }
}

}  // namespace seventhslide::sync
