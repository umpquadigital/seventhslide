#include "seventhslide/sync/gate.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/sync/admin_key.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/shared_log.hpp"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <string>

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

/// ``check()``, with anything the JSON library throws about a value of the
/// wrong type reported as ``what`` being refused.
template <typename Check>
auto guarded(std::string_view what, Check check)
{
    try {
        return check();
    } catch (const nlohmann::json::exception& ex) {
        refuse(what, std::string("it could not be read (") + ex.what() + ")");
    }
}

/// The whole file when this SeventhSlide reads its format, so one that
/// would stop the engine is never let in; only its label when a newer
/// SeventhSlide wrote it, to keep and pass on until this one is updated
/// (the computers that wrote and took it read it whole).
ChangeFile readable_change_file(const nlohmann::json& body)
{
    auto label = change_file_label(body);
    if (label.format > k_change_format || label.schema > db::k_schema_version) {
        return label;
    }
    return change_file_from_json(body);
}

/// Likewise a snapshot's index.
SnapshotIndex readable_index(const nlohmann::json& body)
{
    auto label = snapshot_index_label(body);
    if (label.format > k_snapshot_format || label.schema > db::k_schema_version) {
        return label;
    }
    return snapshot_index_from_json(body);
}

}  // namespace

void Vouches::read_change(const std::string& machine, std::int64_t sequence, Found& found)
{
    if (!read_.emplace(machine, sequence).second) {
        return;
    }
    try {
        std::string text;
        try {
            text = store_.read(Numbered::Changes, machine, sequence);
        } catch (const StoreUnreadable&) {
            read_.erase({machine, sequence});  // read at the next look
            return;
        }
        const auto file = change_file_label(unseal(text, "A sync change file").body);
        auto& seen = found[machine].files[sequence];
        for (const auto& [other, last] : file.seen) {
            if (other != machine) {
                seen[other] = last;
            }
        }
    } catch (const std::exception&) {
        // Not one: it vouches for nothing.
    }
}

void Vouches::read_snapshot(const SnapshotName& name, Found& found)
{
    if (!read_snapshots_.emplace(name.machine, name.files).second) {
        return;
    }
    try {
        std::string text;
        try {
            text = store_.read_snapshot(name);
        } catch (const StoreUnreadable&) {
            read_snapshots_.erase({name.machine, name.files});  // read at the next look
            return;
        }
        const auto snapshot = snapshot_index_label(unseal(text, "A sync snapshot").body);
        auto& seen = found[name.machine].snapshots[name.files].counts;
        for (const auto& [other, count] : snapshot.files) {
            if (other != name.machine) {
                seen.emplace(other, count);
            }
        }
    } catch (const std::exception&) {
    }
}

void Vouches::read_new(Found& found)
{
    for (const auto& machine : store_.machines(Numbered::Changes)) {
        for (const auto n : store_.sequences(Numbered::Changes, machine)) {
            read_change(machine, n, found);
        }
    }
    for (const auto& name : store_.snapshots()) {
        read_snapshot(name, found);
    }
}

void Vouches::take(Found& found)
{
    const auto raise = [](Seen& had, const Seen& more) {
        for (const auto& [other, count] : more) {
            auto& up = had[other];
            up = std::max(up, count);
        }
    };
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

void Vouches::forget_gone()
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
    std::erase_if(read_snapshots_, [&](const auto& name) { return !here.contains(name); });
}

void Vouches::refresh()
{
    std::lock_guard refreshing(refreshing_);
    // Gathered first, and taken in under the lock at the end, so a gate
    // asking meanwhile never waits on a read.
    Found found;
    try {
        read_new(found);
    } catch (const std::exception&) {
        // A store that cannot be listed now: what was read is kept, and the
        // rest is read on the next refresh.
    }
    take(found);
    forget_gone();
}

void Vouches::stored(std::string_view machine, std::int64_t sequence)
{
    std::lock_guard refreshing(refreshing_);
    Found found;
    read_change(std::string(machine), sequence, found);
    take(found);
}

void Vouches::stored(const SnapshotName& name)
{
    std::lock_guard refreshing(refreshing_);
    Found found;
    read_snapshot(name, found);
    take(found);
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

void Gate::check_writer(const Envelope& envelope, std::string_view machine,
                        std::string_view what) const
{
    const auto* key = envelope.signed_as(k_signed_as_computer);
    if (const auto& writers = writer(machine, what); key == nullptr || *key != writers) {
        refuse(what, "it is signed with a key that is not that computer's");
    }
}

namespace {
constexpr std::string_view k_change_file = "A sync change file";
constexpr std::string_view k_snapshot = "A sync snapshot";
}  // namespace

ChangeFile Gate::change_file(std::string_view machine, std::int64_t sequence,
                             std::string_view text) const
{
    auto file = read_change_file(machine, sequence, text);
    admit_change_file(machine, sequence);
    return file;
}

ChangeFile Gate::read_change_file(std::string_view machine, std::int64_t sequence,
                                  std::string_view text) const
{
    constexpr std::string_view what = k_change_file;
    return guarded(what, [&] {
        const auto envelope = unseal(text, what);
        check_writer(envelope, machine, what);
        if (!members_.holds_library(machine)) {
            refuse(what, "it is from a signage machine, which writes nothing to a library");
        }
        auto file = readable_change_file(envelope.body);
        if (file.library != members_.library) {
            refuse(what, "it belongs to another library");
        }
        if (file.machine != machine || file.sequence != sequence) {
            refuse(what, "it is not the file its name says");
        }
        if (!is_stamp(writer(machine, what), file.stamp, members_.library, machine, sequence)) {
            refuse(what, "its stamp is not its writer's");
        }
        return file;
    });
}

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

SnapshotIndex Gate::snapshot(const SnapshotName& name, std::string_view text) const
{
    constexpr std::string_view what = k_snapshot;
    return guarded(what, [&] {
        const auto envelope = unseal(text, what);
        check_writer(envelope, name.machine, what);
        if (!members_.may_write(name.machine)) {
            refuse(what, "it is from a computer that may not write snapshots of this library");
        }
        auto snapshot = readable_index(envelope.body);
        if (snapshot.library != members_.library) {
            refuse(what, "it belongs to another library");
        }
        if (snapshot.machine != name.machine || snapshot.file_count() != name.files) {
            refuse(what, "it is not the snapshot its name says");
        }
        // Each count is its computer's word: only a computer the list knows
        // of has change files, an entry of its own here, counted or refused.
        for (const auto& [machine, n] : snapshot.files) {
            if (n == 0) {
                continue;
            }
            const auto* key = members_.key_of(machine);
            if (key == nullptr) {
                not_yet(what, "it counts the files of a computer this one does not know");
            }
            const auto stamp = snapshot.stamps.find(machine);  // one for each it counts (``snapshot_index_label``)
            if (stamp == snapshot.stamps.end()
                || !is_stamp(*key, stamp->second, members_.library, machine, n)) {
                refuse(what, "it counts files of a computer that did not stamp them");
            }
        }
        return snapshot;
    });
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

void Gate::snapshot_part(std::string_view sha256, std::string_view text)
{
    constexpr std::string_view what = "A snapshot's part";
    if (crypto::sha256_hex(text) != sha256) {
        refuse(what, "it is not the part its snapshot names");
    }
    try {
        (void)read_checked_snapshot_part(text);
    } catch (const NewerFormat&) {
        // A newer SeventhSlide's: its hash says it is the part named.
    } catch (const std::exception& ex) {
        refuse(what, std::string("it could not be read (") + ex.what() + ")");
    }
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

void Gate::member_entry(std::string_view machine, std::int64_t sequence,
                        std::string_view text) const
{
    constexpr std::string_view what = "A sync member list entry";
    if (text.size() > k_largest_member_entry) {
        refuse(what, "it is larger than any is");
    }
    guarded(what, [&] {
        const auto envelope = unseal(text, what);
        const auto& b = envelope.body;
        const auto text_at = [&](const char* name) {
            const auto it = b.find(name);
            return it != b.end() && it->is_string() ? it->get<std::string>() : std::string();
        };
        const auto seq = b.find("sequence");
        if (text_at("machine") != machine || seq == b.end() || !seq->is_number_integer()
            || seq->get<std::int64_t>() != sequence) {
            refuse(what, "it is not the entry its name says");
        }
        if (text_at("library") != members_.library) {
            refuse(what, "it belongs to another library");
        }
        const auto kind = text_at("kind");
        if (kind == "name" && text.size() > k_largest_name_entry) {
            refuse(what, "it is larger than any is");
        }
        if (kind == "name" && !is_computer_name(text_at("name"))) {
            refuse(what, "it names its computer by no name a computer may go by");
        }
        if (kind != "found" && kind != "join" && kind != "move") {
            // One whose join or move does not count included: the list refuses
            // what it wrote, and an entry of a member's may have seen it.
            const auto* key = members_.key_of(machine);
            if (key == nullptr) {
                not_yet(what, "it is from a computer this one does not know");
            }
            if (const auto* signer = envelope.signed_as(k_signed_as_computer);
                signer == nullptr || *signer != *key) {
                refuse(what, "it is signed with a key that is not that computer's");
            }
            return;
        }
        const auto added = [&] {
            try {
                return detail::added_by(envelope);
            } catch (const std::runtime_error& ex) {
                refuse(what, ex.what());
            }
        }();
        if (kind == "found") {
            if (members_.founded()) {
                refuse(what, "this library was founded already");
            }
            if (founding_ && founding_->empty()) {
                not_yet(what, "this computer's own invite, which names the founding, is not here yet");
            }
            if (founding_ && crypto::sha256_hex(text) != *founding_) {
                refuse(what, "it is not the founding this computer's invite names");
            }
        } else if (kind == "join") {
            if (!members_.admins.contains(added.invite.admin)) {
                not_yet(what, "its invite is signed by an admin key this computer does not know");
            }
        } else if (const auto* from = members_.key_of(added.from); from == nullptr) {
            not_yet(what, "it moves from a computer this one does not know");
        } else if (*from != added.computer.key) {
            refuse(what, "it moves from a computer that is not its own");
        }
    });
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
