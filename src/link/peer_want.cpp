// Peer: what each end says it has (``have``), what is asked for of it
// (``want``) and how each fetch ends, and what is sent when the other end
// asks.

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include "seventhslide/link/library_store.hpp"
#include "seventhslide/sync/member_list.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace seventhslide::link {
namespace {

/// Whether ``name`` names a store file of ``kind`` in a fetch.
bool is_item(StoreFile kind, const std::string& name)
{
    return name.starts_with(item(store_file_name(kind), ""));
}

/// Field ``name`` of ``message``, a list of no more than ``most``; empty when
/// it is not there.
const json& bounded_list(const json& message, const char* name, std::size_t most)
{
    const auto& list = list_of(message, name);
    if (list.size() > most) {
        malformed(std::string(name) + " lists more than any computer has or asks for");
    }
    return list;
}

/// A number of a file in a ``have``: from ``least``, short of what any file
/// may be numbered.
std::int64_t file_number(const json& n, std::int64_t least)
{
    if (!n.is_number_integer() || n.get<std::int64_t>() < least || n.get<std::int64_t>() >= sync::k_max_counter) {
        malformed("a have whose numbers are not files'");
    }
    return n.get<std::int64_t>();
}

/// A ``have``'s field ``name``: each computer's number in it, from
/// ``least``.
std::map<std::string, std::int64_t> numbers_by_machine(const json& message, const char* name, std::int64_t least)
{
    std::map<std::string, std::int64_t> out;
    const auto it = message.find(name);
    if (it == message.end()) {
        return out;
    }
    if (!it->is_object()) {
        malformed(std::string("a have whose ") + name + " is not one");
    }
    for (const auto& [machine, n] : it->items()) {
        if (!sync::is_machine_id(machine)) {
            malformed("a have naming a machine id that is not one");
        }
        out.emplace(machine, file_number(n, least));
    }
    return out;
}

}  // namespace

Peer::Have Peer::read_have(const json& message)
{
    Have have;
    read_ends(message, have);
    have.log = numbers_by_machine(message, "log", 1);
    have.changes = numbers_by_machine(message, "changes", 1);
    have.dropped = numbers_by_machine(message, "dropped", 1);
    if (message.contains("applied")) {
        have.applied = numbers_by_machine(message, "applied", 0);
    }
    if (message.contains("size")) {
        const auto& size = message.at("size");
        if (!size.is_number_integer() || size.get<std::int64_t>() < 0) {
            malformed("a have whose size is not one");
        }
        have.size = size.get<std::int64_t>();
    }
    for (const auto& s : bounded_list(message, "snapshots", k_have_most)) {
        if (!s.is_array() || s.size() != 2 || !s[0].is_string() || !sync::is_machine_id(s[0].get<std::string>())) {
            malformed("a have whose snapshot is not one");
        }
        have.snapshots.push_back({s[0].get<std::string>(), file_number(s[1], 1)});
    }
    for (const auto& fp : bounded_list(message, "admin_keys", k_have_most)) {
        if (!fp.is_string() || !sync::is_fingerprint(fp.get<std::string>())) {
            malformed("a have whose admin key is not one");
        }
        have.admin_keys.push_back(fp.get<std::string>());
    }
    return have;
}

bool Peer::asked(const std::string& uid, const std::string& name) const
{
    if (is_entry_or_file(name) && !is_member(name)) {
        return fetches_.holds(uid, name, this, FetchTable::Stage::Asked);
    }
    const auto st = state_.find(uid);
    return st != state_.end() && st->second.requested.contains(name);
}

bool Peer::asking(const std::string& uid) const
{
    using Stage = FetchTable::Stage;
    const auto on_way = FetchTable::bit(Stage::Asked) | FetchTable::bit(Stage::Arrived);
    // An entry being written may let in what is asked next: its writer, say.
    const auto entry = on_way | FetchTable::bit(Stage::Storing);
    if (fetches_.any(this, uid, item(k_member, ""), entry) || fetches_.any(this, uid, "log/", entry)
        || fetches_.any(this, uid, "admin_key/", entry)
        || fetches_.any(this, uid, item(store_file_name(StoreFile::Change), ""), on_way)
        || fetches_.any(this, uid, item(store_file_name(StoreFile::Snapshot), ""), on_way)) {
        return true;
    }
    const auto st = state_.find(uid);
    if (st == state_.end()) {
        return false;
    }
    const auto& requested = st->second.requested;
    const auto member = requested.lower_bound(item(k_member, ""));
    const auto part = requested.lower_bound(edition_part_item(""));
    return (member != requested.end() && is_member(*member))
           || (part != requested.end() && is_edition_part_item(*part));
}

bool Peer::fetching(const std::string& uid) const
{
    if (fetches_.any(this, uid)) {
        return true;
    }
    const auto st = state_.find(uid);
    return st != state_.end() && (!st->second.requested.empty() || !st->second.storing.empty());
}

std::int64_t Peer::their_last(const std::string& library, sync::Numbered kind,
                              const std::string& machine) const
{
    const auto st = state_.find(library);
    if (st == state_.end() || !allowed_.contains(library)) {
        return 0;
    }
    const auto& have = st->second.their_have;
    if (!have) {
        return 0;
    }
    const auto& lasts = have->last(kind);
    const auto last = lasts.find(machine);
    return last != lasts.end() ? last->second : 0;
}

bool Peer::told(const std::string& library) const
{
    const auto st = state_.find(library);
    return st != state_.end() && allowed_.contains(library) && st->second.their_have.has_value();
}

bool Peer::yet_to_say(const std::string& library) const
{
    const auto st = state_.find(library);
    return !closed_ && st != state_.end() && allowed_.contains(library) && st->second.yet_to_say;
}

bool Peer::holds_both(const std::string& library) const
{
    const auto* lib = this->library(library);
    if (lib == nullptr || !allowed_.contains(library)) {
        return false;
    }
    // Known to hold it, both: a role not known yet is not taken for one.
    const auto there = role_there(*lib);
    const auto here = role_here(*lib);
    return there && here && sync::holds_library(*there) && sync::holds_library(*here);
}

bool Peer::coming(const std::string& uid)
try {
    const auto it = state_.find(uid);
    const auto* lib = library(uid);
    // Nor of one waiting (``undecided_``): nothing of it is asked for.
    if (closed_ || it == state_.end() || lib == nullptr || !allowed_.contains(uid) || undecided_.contains(uid)) {
        return false;
    }
    const auto& st = it->second;
    if (fetching(uid)) {
        return true;
    }
    // The member list alone moves: asked for as soon as it is said to be had.
    // Nor anything of a connection that did not answer, until it next says
    // what it has.
    if (list_only(*lib) || fetches_.quiet(uid, this)) {
        return false;
    }
    // Nothing more is asked for while the list cannot be read here: its
    // problem says why the library is not in step.
    const auto view = lib->files->view();
    const auto& read = view->members;
    if (read.now() == nullptr) {
        return false;
    }
    // Owed by a file stored without it, unless it will not come from them.
    if (const auto owed = shared_.owed_media.find(uid); owed != shared_.owed_media.end()) {
        for (const auto& [path, digest] : owed->second) {
            if (!said_missing(uid, path)) {
                return true;
            }
        }
    }
    if (!st.their_have) {
        return false;
    }
    const auto& their_have = *st.their_have;
    // Media missing here and not asked for over this connection yet, as only a
    // few files are at a time: it may come from them, until they say they have
    // not got it. A file they do not have holds nothing back.
    if (!halted() && lib->missing_media) {
        for (const auto& digest : lib->missing_media()) {
            if (!fetches_.blocked(uid, this, item("media", digest.path))) {
                return true;
            }
        }
    }
    if (halted()) {
        // Paused, either end: nothing can be asked for, nor whether it may be
        // (the member list may be what is missing), so any member list entry
        // not here, or change file past the last here, is still to come.
        if (!std::ranges::all_of(their_have.ends, [&](const auto& digest) { return read.has(digest); })) {
            return true;
        }
        // Only a computer with files here is looked for: none of the others' are.
        const auto known = machines_here(*view, sync::Numbered::Changes);
        for (const auto& [machine, last] : their_have.changes) {
            if (!known.contains(machine)) {
                return true;
            }
            const auto& mine = numbers_here(*view, sync::Numbered::Changes, machine);
            if (last > std::max(mine.empty() ? 0 : mine.back(), dropped_through(*view, machine))) {
                return true;
            }
        }
        return false;
    }
    // A change file they have and this computer has not, as ``want_more``
    // would ask for it, whoever is fetching it.
    std::optional<sync::Gate> gate;
    const auto may_count = [&](const std::string& machine, std::int64_t n) {
        if (!gate) {
            gate.emplace(gate_of(*lib, read));
        }
        return gate->may_count(machine, n);
    };
    return !plan({.table = fetches_,
                  .library = uid,
                  .by = this,
                  .there = their_have,
                  .here = *view,
                  .may_count = may_count,
                  .coming = true})
                .changes.empty();
} catch (const sync::StoreUnreadable&) {
    // Asked from outside the connection's work: a folder that will not list
    // is the library's problem to show, not this connection's to close on.
    return false;
}

bool Peer::lacks_own(const std::string& uid)
try {
    const auto* lib = library(uid);
    // Not heard from yet, it may never be: a library let go of there is let
    // go of without a word.
    if (closed_ || their_pause_ || lib == nullptr || !told(uid) || undecided_.contains(uid)) {
        return false;
    }
    // Not while the list cannot be read here (``coming``).
    const auto view = lib->files->view();
    const auto& read = view->members;
    if (read.now() == nullptr) {
        return false;
    }
    const auto& me = lib->machine;
    const auto& own_changes = numbers_here(*view, sync::Numbered::Changes, me);
    const bool members_behind = !has_all(uid, read.last_of(me_.key.public_key()));
    // A change file applied there may have been let go of as old: no longer
    // among what it has, it is among what it applied.
    auto changes_there = their_last(uid, sync::Numbered::Changes, me);
    if (const auto& have = state_.at(uid).their_have; have && have->applied) {
        if (const auto n = have->applied->find(me); n != have->applied->end()) {
            changes_there = std::max(changes_there, n->second);
        }
    }
    // A signage machine is sent the member list alone, and sends nothing else.
    const bool changes_behind = !list_only(*lib) && !own_changes.empty() && own_changes.back() > changes_there;
    if (!members_behind && !changes_behind) {
        return false;
    }
    const auto files_gate = gate_of(*lib, read);
    // Off the list, under every machine id it had there.
    const auto& list = files_gate.members();
    if (key_ && list.on_list(*key_).empty()
        && std::ranges::any_of(list.members, [&](const auto& m) { return m.second.key == *key_; })) {
        return false;
    }
    if (members_behind) {
        return true;
    }
    // As ``want_more`` asks: the first it lacks, if it counts.
    for (const auto n : own_changes) {
        if (n > changes_there) {
            return files_gate.may_count(me, n);
        }
    }
    return false;
} catch (const sync::StoreUnreadable&) {
    return false;  // as ``coming``
}

void Peer::fetch_more(const std::string& uid)
{
    while_open([&] {
        if (ready_ && allowed_.contains(uid)) {
            want_more(uid);
            // A file of an edition may be free to begin on now.
            ask_edition_files(uid);
        }
    });
}

void Peer::take_have(const SyncedLibrary& lib, const json& message)
{
    auto have = read_have(message);
    if (key_ && have.applied) {
        // Of the computers the list knows: what is said of others is kept
        // nowhere.
        // Not while the list cannot be read here.
        const auto read = members(lib);
        if (const auto* list = read.now()) {
            std::map<std::string, std::int64_t> said;
            for (const auto& [machine, n] : *have.applied) {
                if (list->find(machine) != nullptr) {
                    said.emplace(machine, n);
                }
            }
            // Each of its machine ids on the list has it.
            for (const auto* member : list->on_list(*key_)) {
                emit progress(lib.uid, member->machine, said);
            }
        }
    }
    auto& st = state_[lib.uid];
    st.their_have = std::move(have);
    st.yet_to_say = false;
    fetches_.new_have(lib.uid, this);
    want_more(lib.uid);
}

json Peer::have(const SyncedLibrary& lib) const
{
    const auto view = lib.files->view();
    const auto last_of = [&](sync::Numbered kind) {
        json out = json::object();
        for (const auto& machine : machines_here(*view, kind)) {
            const auto& sequences = numbers_here(*view, kind, machine);
            if (!sequences.empty()) {
                out[machine] = sequences.back();
            }
        }
        return out;
    };
    json snapshots = json::array();
    for (const auto& name : view->snapshots) {
        snapshots.push_back({name.machine, name.files});
    }
    // The member list's entries, and those the other end wrote: what it has heard is here.
    const auto yours = key_ ? last_said(view->members.last_of(*key_)) : std::vector<std::string>();
    // Where the member list alone moves, that alone.
    if (list_only(lib)) {
        return {{"type", "have"},
                {"library", lib.uid},
                {"ends", last_said(view->members.ends())},
                {"yours", yours},
                {"log", json::object()},
                {"changes", json::object()},
                {"dropped", json::object()},
                {"snapshots", json::array()},
                {"admin_keys", json::array()}};
    }
    json dropped = json::object();
    for (const auto& [machine, through] : view->dropped) {
        dropped[machine] = through;
    }
    json out{{"type", "have"},
             {"library", lib.uid},
             {"ends", last_said(view->members.ends())},
             {"yours", yours},
             {"log", last_of(sync::Numbered::Log)},
             {"admin_keys", view->admin_keys},
             {"changes", last_of(sync::Numbered::Changes)},
             {"dropped", std::move(dropped)},
             {"snapshots", std::move(snapshots)}};
    if (const auto applied = lib.applied ? lib.applied() : std::nullopt) {
        out["applied"] = *applied;
    }
    if (const auto size = lib.size ? lib.size() : 0; size > 0) {
        out["size"] = size;
    }
    return out;
}

bool Peer::send_have(const SyncedLibrary& lib)
{
    auto& unlisted = state_[lib.uid].unlisted;
    try {
        send(have(lib));
        unlisted.clear();
        return true;
    } catch (const sync::StoreUnreadable& ex) {
        // A folder of this library's that will not list: it waits, as for its
        // member list, and the other libraries shared go on. Said once, until
        // it lists again.
        if (unlisted != ex.what()) {
            unlisted = ex.what();
            qCWarning(lc_link).noquote() << "Library" << QString::fromStdString(lib.uid.substr(0, 8))
                                         << "waits on the connection to" << QString::fromStdString(machine_) << ":"
                                         << ex.what();
        }
        undecide(lib.uid);
        return false;
    }
}

bool Peer::wants_admin_keys(const SyncedLibrary& lib)
{
    // On the list, the list says, as it may say so after this computer joined.
    const auto read = members(lib);
    if (const auto* me = read.known().find(lib.machine)) {
        return me->has_admin_key();
    }
    // Joining as an editor, which holds one from the start.
    for (const auto& j : joining_) {
        if (j.library == lib.uid) {
            try {
                return sync::edits(sync::join_entry_invite(j.entry).invite.role);
            } catch (const std::exception&) {
                return false;
            }
        }
    }
    return true;
}

void Peer::want_more(const std::string& uid)
{
    if (closed_) {
        return;  // a media file put in place as it closed is told of after: nothing more comes over it
    }
    if (undecided_.contains(uid)) {
        return;  // asked again as it goes on (``library_changed``)
    }
    auto& st = state_[uid];
    const auto asked = st.requested;
    std::set<std::string> held;
    for (auto& [name, stage] : fetches_.held_by(this, uid)) {
        held.insert(std::move(name));
    }
    try {
        ask_more(uid);
    } catch (const sync::StoreUnreadable&) {
        for (auto it = st.requested.begin(); it != st.requested.end();) {
            if (asked.contains(*it)) {
                ++it;
            } else {
                fetches_.release(uid, *it, this);
                it = st.requested.erase(it);
            }
        }
        for (const auto& [name, stage] : fetches_.held_by(this, uid)) {
            if (!held.contains(name)) {
                fetches_.release(uid, name, this);
            }
        }
        undecide(uid);
    }
}

void Peer::ask_more(const std::string& uid)
{
    auto& st = state_[uid];
    const auto* lib = library(uid);
    if (lib == nullptr || !st.their_have) {
        return;
    }
    // Nothing is asked for, nor claimed, by a list that cannot be read now:
    // asked again once it can (``library_changed``).
    const auto view = lib->files->view();
    const auto& read = view->members;
    if (read.but_for_lost() == nullptr) {
        undecide(uid);
        return;
    }
    // Not of a connection that did not answer, until it next says what it
    // has (``let_go_of_unanswered``).
    if (fetches_.quiet(uid, this)) {
        return;
    }
    // Asked again once what was asked for has come. Media and snapshots'
    // parts aside: a video can take an hour, and an edit made after it is not
    // to wait that long.
    if (asking(uid)) {
        want_media(uid);
        return;
    }
    std::optional<sync::Gate> gate;
    const auto may_count = [&](const std::string& machine, std::int64_t n) {
        if (!gate) {
            gate.emplace(gate_of(*lib, read));
        }
        return gate->may_count(machine, n);
    };
    // Halted, the shared log alone; or the member list alone (``list_only``).
    const bool log_only = halted();
    const bool members_only = list_only(*lib);
    if (!log_only) {
        ask_entries(*lib, read);
        if (st.requested.contains(k_entries_item)) {
            // Its other files are let in by the list, and wait for what it is to name.
            want_media(uid);
            return;
        }
    }
    if (read.lost()) {
        // The rest is asked for once the list is whole again (``store_changed``).
        fetches_.say(uid, this, k_entries_item, FetchTable::Said::NotYet);
    }
    const auto planned = plan({.table = fetches_,
                               .library = uid,
                               .by = this,
                               .there = *st.their_have,
                               .here = *view,
                               .may_count = may_count,
                               .entries = st.entries.at_fault ? std::span<const std::string>() : st.entries.listed,
                               .log_only = log_only,
                               .members_only = members_only,
                               .admin_keys = !log_only && !members_only && wants_admin_keys(*lib)});
    // Claimed, each, as it is asked for.
    const auto now = shared_.now();
    const auto claim = [&](const std::string& name) { return fetches_.claim(uid, name, this, now); };
    json want{{"type", "want"},           {"library", uid},           {"members", json::array()},
              {"log", json::array()},        {"admin_keys", json::array()}, {"changes", json::array()},
              {"snapshots", json::array()}, {"parts", json::array()}};
    const auto numbered = [&](const std::vector<std::pair<std::string, std::int64_t>>& files, const char* key,
                              const char* field) {
        for (const auto& [machine, n] : files) {
            if (claim(item(key, machine, n))) {
                want[field].push_back({machine, n});
            }
        }
    };
    numbered(planned.log, "log", "log");
    if (!planned.members.empty()) {
        st.entries.batch = std::make_shared<EntryBatch>();
    }
    for (const auto& digest : planned.members) {
        if (const auto name = item(k_member, digest); claim(name)) {
            st.requested.insert(name);
            want["members"].push_back(digest);
        }
    }
    if (!planned.held_up.empty()) {
        // Asked for once the store here changes (``store_changed``).
        fetches_.say(uid, this, item(k_member, planned.held_up), FetchTable::Said::NotYet);
    }
    for (const auto& fp : planned.admin_keys) {
        if (claim(item("admin_key", fp))) {
            want["admin_keys"].push_back(fp);
        }
    }
    numbered(planned.changes, store_file_name(StoreFile::Change), "changes");
    if (planned.snapshot && claim(item(StoreFile::Snapshot, planned.snapshot->machine, planned.snapshot->files))) {
        want["snapshots"].push_back({planned.snapshot->machine, planned.snapshot->files});
    }
    // Only what is new: what is on its way is not asked for again.
    const auto asked_more = [&] {
        for (const auto& field : want) {
            if (field.is_array() && !field.empty()) {
                return true;
            }
        }
        return false;
    };
    if (log_only || members_only) {
        if (asked_more()) {
            send(want);
        }
        return;
    }
    ask_parts(uid, want);
    if (asked_more()) {
        send(want);
    }
    emit media_wanted();
}

void Peer::ask_parts(const std::string& uid, json& want)
{
    auto& st = state_[uid];
    auto asked = static_cast<std::size_t>(
        std::ranges::count_if(st.requested, [](const std::string& name) { return is_item(StoreFile::Part, name); }));
    for (const auto& w : st.waiting) {
        for (const auto& [sha256, size] : w.needs) {
            if (asked >= k_parts_at_once) {
                return;
            }
            if (st.requested.insert(part_item(sha256)).second) {
                want["parts"].push_back(sha256);
                ++asked;
            }
        }
    }
}

std::optional<sync::SnapshotName> Peer::newest_snapshot(const SyncedLibrary& lib)
{
    const auto view = lib.files->view();
    const auto& all = view->snapshots;
    const auto newest = std::ranges::max_element(all, sync::older);
    return newest != all.end() ? std::optional(*newest) : std::nullopt;
}

void Peer::want_media(const std::string& uid)
{
    const auto st = state_.find(uid);
    const auto* lib = library(uid);
    if (!ready_ || closed_ || halted() || !allowed_.contains(uid) || lib == nullptr || st == state_.end()
        || !st->second.their_have || fetches_.quiet(uid, this) || list_only(*lib)) {
        return;
    }
    json want{{"type", "want"}, {"library", uid}, {"parts", json::array()}};
    ask_parts(uid, want);
    if (!want["parts"].empty()) {
        send(want);
    }
    emit media_wanted();
}

void Peer::check_batch(const json& want)
{
    // No more than any computer asks for at once (``want_more``,
    // ``ask_parts``, ``ask_media``).
    if (list_of(want, "log").size() + list_of(want, "members").size() + list_of(want, "changes").size()
            > static_cast<std::size_t>(k_want_batch)
        || list_of(want, "admin_keys").size() > static_cast<std::size_t>(k_want_batch)
        || list_of(want, "snapshots").size() > 1 || list_of(want, "parts").size() > k_parts_at_once
        || list_of(want, "media").size() > k_media_at_once) {
        malformed("a want for more than is asked at once");
    }
}

void Peer::serve(const SyncedLibrary& lib, const json& want)
{
    check_batch(want);
    // Each numbered file asked for: read when its turn comes, as each one
    // asked for is (``Outbox``), or ``missing`` when it is not here.
    const auto numbered = [&](const char* field, const auto& take) {
        for (const auto& entry : list_of(want, field)) {
            if (!entry.is_array() || entry.size() != 2 || !entry[0].is_string()
                || !entry[1].is_number_integer()) {
                malformed("a want that is not one");
            }
            take(entry[0].get<std::string>(), entry[1].get<std::int64_t>());
        }
    };
    if (!list_only(lib)) {
        numbered("log", [&](std::string machine, std::int64_t n) {
            outbox_.entry(lib.uid, Entry::Log, std::move(machine), n);
        });
    }
    if (halted()) {
        // The rest was asked before the pause was heard: let go of there,
        // once it is.
        outbox_.pump();
        return;
    }
    serve_members(lib, members(lib), want);
    if (list_only(lib)) {
        // The member list alone: no more was said to be had, nor is asked for
        // by one that keeps to it.
        outbox_.pump();
        return;
    }
    const bool admin_keys = may_hold_admin_key(lib);
    for (const auto& fp : list_of(want, "admin_keys")) {
        if (!fp.is_string()) {
            malformed("a want that is not one");
        }
        if (admin_keys) {
            outbox_.entry(lib.uid, Entry::AdminKey, fp.get<std::string>(), 0);
        } else {
            // A viewer holds no copy of the locked admin key: one asked for
            // is not there, for it.
            send({{"type", "missing"}, {"library", lib.uid}, {"kind", "admin_key"}, {"fingerprint", fp}});
        }
    }
    // Change files, snapshots' indexes and parts too: two hundred asked for
    // at once are not all held in memory.
    for (const auto& files : {std::pair{"changes", StoreFile::Change}, {"snapshots", StoreFile::Snapshot}}) {
        const auto kind = files.second;
        numbered(files.first,
                 [&](std::string machine, std::int64_t n) { outbox_.file(lib.uid, kind, std::move(machine), n); });
    }
    for (const auto& sha256 : list_of(want, "parts")) {
        if (!sha256.is_string() || !sync::is_part_name(sha256.get_ref<const std::string&>())) {
            malformed("a want that is not one");
        }
        outbox_.part(lib.uid, sha256.get<std::string>());
    }
    for (const auto& m : list_of(want, "media")) {
        if (!m.is_object()) {
            malformed("a want that is not one");
        }
        outbox_.media(lib, media_path_of(m), number_of(m, "offset"));
    }
    outbox_.pump();
}

void Peer::got(const std::string& uid, const std::string& name, Got how)
{
    auto& st = state_[uid];
    st.requested.erase(name);
    if (how != Got::NotHere) {
        // Something of that computer's comes from here: what is said missing
        // of it is a gap, not all there is.
        for (const auto* kind : {"log", store_file_name(StoreFile::Change)}) {
            if (const auto prefix = item(kind, ""); name.starts_with(prefix)) {
                fetches_.came(uid, this, name.substr(0, name.rfind('/') + 1));
            }
        }
    }
    if (name.starts_with("media/")) {
        media_in_.forget(uid, name.substr(6));
        emit media_wanted();  // room for another, of any library
    }
    // A file held for its media stays this connection's until it is kept.
    if (how != Got::Held) {
        fetches_.release(uid, name, this);
    }
    if (how == Got::NotHere) {
        emit let_go(uid);
    }
    // Held, what it waits for is asked for now: a snapshot's parts are not to
    // wait behind a video.
    if (st.requested.empty() && !asking(uid)) {
        want_more(uid);
    } else if (how == Got::Held || is_item(StoreFile::Part, name)) {
        want_media(uid);  // room for another, or what it waits for
    }
}

void Peer::take_missing(const SyncedLibrary& lib, const json& m)
{
    const auto kind = text_of(m, "kind");
    if (store_file_kind(kind) == StoreFile::Part) {
        part_missing_there(lib, part_name_of(m));
        return;
    }
    auto& st = state_[lib.uid];
    if (kind == "media" && edition_file_asked(lib.uid, media_path_of(m))) {
        edition_file_missing(lib.uid, media_path_of(m));
        return;
    }
    if (kind == "media") {
        const auto path = media_path_of(m);
        for (auto& p : st.pending) {
            p.needs.erase(path);  // kept without it; fetched once someone has it
        }
        settle_pending(lib.uid);
        fetches_.say(lib.uid, this, item("media", path), FetchTable::Said::Missing);
        got(lib.uid, item("media", path), Got::NotHere);
        return;
    }
    std::string name;
    if (kind == "admin_key") {
        name = item("admin_key", text_of(m, "fingerprint"));
    } else if (kind == k_member) {
        name = item(k_member, text_of(m, "digest"));
    } else {
        name = item(kind.c_str(), text_of(m, "machine"),
                    number_of(m, store_file_kind(kind) == StoreFile::Snapshot ? "files" : "sequence"));
    }
    if (!asked(lib.uid, name)) {
        return;  // not asked for: nothing to let go of
    }
    if (kind == k_member) {
        st.entries.batch->cut_off = true;
        no_more_entries(lib.uid);
    } else {
        fetches_.say(lib.uid, this, name, FetchTable::Said::Missing);
    }
    got(lib.uid, name, Got::NotHere);
}

}  // namespace seventhslide::link
