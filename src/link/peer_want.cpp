// Peer: what each end says it has (``have``), what is asked for of it
// (``want``) and how each fetch ends, and what is sent when the other end
// asks.

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include "seventhslide/link/library_store.hpp"
#include "seventhslide/sync/member_list.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <system_error>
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
    if (!it->is_object() || it->size() > k_have_most) {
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

/// The numbers of shared log entries or change files in ``view``, by
/// computer. Throws ``sync::StoreUnreadable`` while the folder cannot be
/// listed, as the store would: what is asked by them is not answered then.
const StoreView::Numbers& listed(const StoreView& view, sync::Numbered kind)
{
    if (!view.unlisted.empty()) {
        throw sync::StoreUnreadable(view.unlisted);
    }
    return kind == sync::Numbered::Log ? view.log : view.changes;
}

/// The numbers of ``machine``'s files of ``kind`` in ``view``, lowest first:
/// of member list entries, those its list was read from. Lives as long as
/// ``view``.
const std::vector<std::int64_t>& numbers_here(const StoreView& view, sync::Numbered kind, const std::string& machine)
{
    static const std::vector<std::int64_t> none;
    if (kind == sync::Numbered::Members) {
        const auto& entries = view.members.entries();
        const auto it = entries.find(machine);
        return it != entries.end() ? it->second : none;
    }
    const auto& by_machine = listed(view, kind);
    const auto it = by_machine.find(machine);
    return it != by_machine.end() ? *it->second : none;
}

/// The computers with files of ``kind`` in ``view``: only these have any
/// here to list.
std::set<std::string> machines_here(const StoreView& view, sync::Numbered kind)
{
    std::set<std::string> out;
    if (kind == sync::Numbered::Members) {
        for (const auto& [machine, numbers] : view.members.entries()) {
            out.insert(machine);
        }
        return out;
    }
    for (const auto& [machine, numbers] : listed(view, kind)) {
        out.insert(machine);
    }
    return out;
}

/// How far ``machine``'s change files were let go of in ``view``; 0 for none.
std::int64_t dropped_through(const StoreView& view, const std::string& machine)
{
    const auto it = view.dropped.find(machine);
    return it != view.dropped.end() ? it->second : 0;
}

}  // namespace

Peer::Have Peer::read_have(const json& message)
{
    Have have;
    have.members = numbers_by_machine(message, "members", 1);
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

bool Peer::blocked(const std::string& uid, const LibraryState& st, const std::string& name) const
{
    return st.missing_there.contains(name) || fetches_.blocked(uid, this, name);
}

bool Peer::lacks(const std::string& uid, const LibraryState& st, const std::string& name) const
{
    return st.missing_there.contains(name)
           || (fetches_.said(uid, this, name) & FetchTable::flag(FetchTable::Said::Refused)) != 0;
}

bool Peer::stopped(const std::string& uid, const char* kind, const std::string& machine) const
{
    // Of entries, which are taken in turn, one not kept here holds back the
    // rest; change files are kept out of turn.
    const bool in_turn = std::string_view(kind) == "member" || std::string_view(kind) == "log";
    return fetches_.stopped(uid, this, std::string(kind) + "/" + machine + "/", in_turn);
}

bool Peer::asked(const std::string& uid, const std::string& name) const
{
    if (is_entry_or_file(name)) {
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
    if (fetches_.any(this, uid, "member/", entry) || fetches_.any(this, uid, "log/", entry)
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
    const auto part = requested.lower_bound(edition_part_item(""));
    return part != requested.end() && is_edition_part_item(*part);
}

bool Peer::fetching(const std::string& uid) const
{
    if (fetches_.any(this, uid)) {
        return true;
    }
    const auto st = state_.find(uid);
    return st != state_.end() && (!st->second.requested.empty() || !st->second.storing.empty());
}

const std::map<std::string, std::int64_t>& Peer::Have::last(sync::Numbered kind) const
{
    switch (kind) {
    case sync::Numbered::Members:
        return members;
    case sync::Numbered::Log:
        return log;
    case sync::Numbered::Changes:
        break;
    }
    return changes;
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
            if (!lacks(uid, st, item("media", path))) {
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
            const auto name = item("media", digest.path);
            if (!blocked(uid, st, name)) {
                return true;
            }
        }
    }
    if (halted()) {
        // Paused, either end: nothing can be asked for, nor whether it may be
        // (the member list may be what is missing), so any member list entry
        // or change file they have past the last here is still to come.
        for (const auto kind : {sync::Numbered::Members, sync::Numbered::Changes}) {
            // Only a computer with files here is looked for: none of the
            // others' are.
            const auto known = machines_here(*view, kind);
            for (const auto& [machine, last] : their_have.last(kind)) {
                if (!known.contains(machine)) {
                    return true;
                }
                const auto& mine = numbers_here(*view, kind, machine);
                auto here = mine.empty() ? std::int64_t{0} : mine.back();
                if (kind == sync::Numbered::Changes) {
                    here = std::max(here, dropped_through(*view, machine));
                }
                if (last > here) {
                    return true;
                }
            }
        }
        return false;
    }
    // A change file they have and this computer has not, as ``want_more``
    // would ask for it.
    const auto may_ask = [&](const std::string& name) { return !blocked(uid, st, name); };
    std::optional<sync::Gate> files_gate;
    const auto known = machines_here(*view, sync::Numbered::Changes);
    for (const auto& [machine, last] : their_have.changes) {
        if (stopped(uid, store_file_name(StoreFile::Change), machine)) {
            continue;
        }
        // Listed and read only for a computer with change files here (or let
        // go of here): of any other, none are here.
        std::set<std::int64_t> here;
        std::int64_t dropped = 0;
        if (known.contains(machine)) {
            const auto& mine = numbers_here(*view, sync::Numbered::Changes, machine);
            here.insert(mine.begin(), mine.end());
            dropped = dropped_through(*view, machine);
        }
        // Nor those let go of there: not to be had from them.
        for (auto n = std::max(dropped, their_have.let_go(machine)) + 1; n <= last; ++n) {
            if (here.contains(n) || !may_ask(item(StoreFile::Change, machine, n))) {
                continue;
            }
            if (!files_gate) {
                files_gate.emplace(gate_of(*lib, read));
            }
            if (!files_gate->may_count(machine, n)) {
                break;  // nor any later one of this computer's, for now
            }
            return true;
        }
    }
    return false;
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
    // Two folders listed, as ``coming`` lists them: a few names.
    const auto& me = lib->machine;
    const auto& own_members = numbers_here(*view, sync::Numbered::Members, me);
    const auto& own_changes = numbers_here(*view, sync::Numbered::Changes, me);
    const bool members_behind = !own_members.empty() && own_members.back() > their_last(uid, sync::Numbered::Members, me);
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
    contained([&] {
        if (ready_ && !closed_ && !failing_ && allowed_.contains(uid)) {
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
    st.missing_there.clear();
    st.unanswered.clear();
    fetches_.new_have(lib.uid, this);
    want_more(lib.uid);
}

json Peer::have(const SyncedLibrary& lib) const
{
    // Member list entries, as the list was last read: listed once, there.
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
    // Where either end is a signage machine, the member list alone.
    if (list_only(lib)) {
        return {{"type", "have"},
                {"library", lib.uid},
                {"members", last_of(sync::Numbered::Members)},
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
             {"members", last_of(sync::Numbered::Members)},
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
    if (read.now() == nullptr) {
        undecide(uid);
        return;
    }
    // Not of a connection that did not answer, until it next says what it
    // has (``let_go_of_unanswered``).
    if (fetches_.quiet(uid, this)) {
        return;
    }
    const auto& their_have = *st.their_have;
    // Asked again once what was asked for has come. Media and snapshots'
    // parts aside: a video can take an hour, and an edit made after it is not
    // to wait that long.
    if (asking(uid)) {
        want_media(uid);
        return;
    }
    // Halted, the shared log alone: it changes nothing in the library.
    const bool log_only = halted();
    const auto now = shared_.now();
    json want{{"type", "want"},           {"library", uid},           {"members", json::array()},
              {"log", json::array()},        {"admin_keys", json::array()}, {"changes", json::array()},
              {"snapshots", json::array()}, {"parts", json::array()},     {"media", json::array()}};
    int count = 0;
    // Held here already (held for its media, say), or not to be asked of
    // this connection now.
    const auto skip = [&](const std::string& name) {
        const auto* fetch = fetches_.find(uid, name);
        return (fetch != nullptr && fetch->owner == this) || blocked(uid, st, name);
    };
    const auto numbered = [&](sync::Numbered kind, const char* field, const char* key) {
        std::optional<sync::Gate> files_gate;
        // Listed and read only for a computer with files here (or change
        // files let go of here): of any other, none are here.
        const auto known = machines_here(*view, kind);
        for (const auto& [machine, last] : their_have.last(kind)) {
            if (count >= k_want_batch) {
                return;
            }
            if (stopped(uid, key, machine)) {
                continue;
            }
            std::set<std::int64_t> have_here;
            // Every one missing here, gaps too: a file can be stored out of
            // turn (one held for its media while a later one is not). But
            // for change files let go of as old, here or there: there, one
            // past that said missing is not there as said, and stops the
            // asking (``stopped``) with no honest file left behind.
            std::int64_t from = 1;
            if (known.contains(machine)) {
                const auto& mine = numbers_here(*view, kind, machine);
                have_here.insert(mine.begin(), mine.end());
                if (kind == sync::Numbered::Changes) {
                    from = dropped_through(*view, machine) + 1;
                }
            }
            if (kind == sync::Numbered::Changes) {
                from = std::max(from, their_have.let_go(machine) + 1);
            }
            for (std::int64_t n = from; n <= last && count < k_want_batch; ++n) {
                const auto name = item(key, machine, n);
                if (have_here.contains(n) || skip(name)) {
                    continue;
                }
                if (kind == sync::Numbered::Changes) {
                    if (!files_gate) {
                        files_gate.emplace(gate_of(*lib, read));
                    }
                    if (!files_gate->may_count(machine, n)) {
                        break;  // nor any later one of this computer's, for now
                    }
                }
                if (!fetches_.claim(uid, name, this, now)) {
                    continue;  // another connection is fetching it
                }
                want[field].push_back({machine, n});
                ++count;
            }
        }
    };
    // Only what is new: what is on its way is not asked for again.
    const auto asked_more = [&] {
        for (const auto& field : want) {
            if (field.is_array() && !field.empty()) {
                return true;
            }
        }
        return false;
    };
    // Where either end is a signage machine, the member list alone.
    const bool members_only = list_only(*lib);
    if (!members_only) {
        numbered(sync::Numbered::Log, "log", "log");
    }
    if (log_only) {
        if (asked_more()) {
            send(want);
        }
        return;
    }
    numbered(sync::Numbered::Members, "members", "member");
    if (members_only) {
        if (asked_more()) {
            send(want);
        }
        return;
    }
    if (wants_admin_keys(*lib)) {
        const auto& mine = view->admin_keys;
        int keys = 0;
        for (const auto& fp : their_have.admin_keys) {
            if (keys >= k_want_batch) {
                break;
            }
            const auto name = item("admin_key", fp);
            if (std::ranges::find(mine, fp) == mine.end() && !skip(name) && fetches_.claim(uid, name, this, now)) {
                want["admin_keys"].push_back(fp);
                ++keys;
            }
        }
    }
    numbered(sync::Numbered::Changes, "changes", store_file_name(StoreFile::Change));
    // Only the newest snapshot they have that may be asked for, newer than any
    // here (``sync::older``), and one at a time: an older one holds nothing
    // more, and each waits here, index and all, for its parts.
    if (!fetches_.any(this, uid, item(store_file_name(StoreFile::Snapshot), ""))) {
        std::optional<sync::SnapshotName> newest;
        for (const auto& name : their_have.snapshots) {
            if ((!newest || sync::older(*newest, name)) && !skip(item(StoreFile::Snapshot, name.machine, name.files))) {
                newest = name;
            }
        }
        if (const auto here = newest_snapshot(*lib); newest && (!here || sync::older(*here, *newest))) {
            const auto key = item(StoreFile::Snapshot, newest->machine, newest->files);
            // Fetched by another connection, it is not; nor an older one.
            if (fetches_.claim(uid, key, this, now)) {
                want["snapshots"].push_back({newest->machine, newest->files});
            }
        }
    }
    ask_parts(uid, want);
    std::set<Peer*> better;
    ask_media(uid, want, better);
    if (asked_more()) {
        send(want);
    }
    leave_to(better, uid);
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
    json want{{"type", "want"}, {"library", uid}, {"parts", json::array()}, {"media", json::array()}};
    ask_parts(uid, want);
    std::set<Peer*> better;
    ask_media(uid, want, better);
    if (!want["media"].empty() || !want["parts"].empty()) {
        send(want);
    }
    leave_to(better, uid);
}

void Peer::ask_media(const std::string& uid, json& want, std::set<Peer*>& better)
{
    auto& st = state_[uid];
    const auto* lib = library(uid);
    if (lib == nullptr) {
        return;
    }
    // What is left to each better connection so far: no more than it has room
    // for, so that this one fetches the rest meanwhile, rather than wait.
    std::map<const Peer*, MediaFree> leaving;
    // ``anyones``: missing here, or owed, so any connection may fetch it, and a
    // better one should. What a change file held here waits for, the others do
    // not know of.
    const auto ask = [&](const std::string& path, bool anyones) {
        const auto name = item("media", path);
        const auto expected = st.media_expected.find(path);
        if (expected == st.media_expected.end() || st.requested.contains(name) || blocked(uid, st, name)
            || fetches_.claimed(uid, name)
            || !media_in_.free_to_begin(uid, path) || !media_room(expected->second.size)) {
            return;
        }
        if (anyones && shared_.better_for) {
            if (auto* other = shared_.better_for(*this, uid, expected->second)) {
                const bool large = expected->second.size >= k_large_media;
                const auto room = other->media_free();
                auto& left = leaving[other];
                if (left.files < room.files && (!large || left.large < room.large)) {
                    ++left.files;
                    left.large += large ? 1 : 0;
                    better.insert(other);
                    left_.insert(uid);
                    return;
                }
            }
        }
        if (!fetches_.claim(uid, name, this, shared_.now())) {
            return;
        }
        // Claimed: the part on the disk is this connection's to write.
        want["media"].push_back({{"path", path}, {"offset", media_in_.begin(*lib, expected->second)}});
        st.requested.insert(name);
    };
    for (const auto& p : st.pending) {
        for (const auto& path : p.needs) {
            ask(path, false);
        }
    }
    if (const auto owed = shared_.owed_media.find(uid); owed != shared_.owed_media.end()) {
        auto room = lib->media_room ? lib->media_room() : std::int64_t{-1};
        for (auto it = owed->second.begin(); it != owed->second.end();) {
            std::error_code ec;
            if (std::filesystem::exists(lib->media / it->first, ec)) {
                it = owed->second.erase(it);  // come meanwhile, by another way
                continue;
            }
            if (room >= 0) {
                // Past the size limit as it is now: owed no longer, and
                // fetched only if the library finds room for it.
                if (it->second.size > room) {
                    it = owed->second.erase(it);
                    continue;
                }
                room -= it->second.size;
            }
            st.media_expected[it->first] = it->second;
            ask(it->first, true);
            ++it;
        }
    }
    // Not looked through once there is no room: a file that comes makes room
    // for one, and a library may be missing thousands.
    if (lib->missing_media && media_free().files > 0) {
        for (const auto& digest : lib->missing_media()) {
            st.media_expected[digest.path] = digest;
            ask(digest.path, true);
            if (media_free().files == 0) {
                break;
            }
        }
    }
}

void Peer::leave_to(const std::set<Peer*>& better, const std::string& uid)
{
    // Not at once: that one may be asking, or this may be one of its own asks.
    for (auto* other : better) {
        QMetaObject::invokeMethod(
            other, [other, uid] { other->contained([other, &uid] { other->want_media(uid); }); },
            Qt::QueuedConnection);
    }
}

void Peer::serve(const SyncedLibrary& lib, const json& want)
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
    numbered("members", [&](std::string machine, std::int64_t n) {
        outbox_.entry(lib.uid, Entry::Member, std::move(machine), n);
    });
    if (list_only(lib)) {
        // Where either end is a signage machine, the member list alone: no
        // more was said to be had, nor is asked for by one that keeps to it.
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
        for (const auto* kind : {"member", "log", store_file_name(StoreFile::Change)}) {
            if (const auto prefix = item(kind, ""); name.starts_with(prefix)) {
                fetches_.came(uid, this, name.substr(0, name.rfind('/') + 1));
            }
        }
    }
    if (name.starts_with("media/")) {
        media_in_.forget(uid, name.substr(6));
        handing_to_.erase({uid, name.substr(6)});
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
    } else if (how == Got::Held || name.starts_with("media/") || is_item(StoreFile::Part, name)) {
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
        st.missing_there.insert(item("media", path));
        got(lib.uid, item("media", path), Got::NotHere);
        return;
    }
    std::string name;
    if (kind == "admin_key") {
        name = item("admin_key", text_of(m, "fingerprint"));
    } else {
        name = item(kind.c_str(), text_of(m, "machine"),
                    number_of(m, store_file_kind(kind) == StoreFile::Snapshot ? "files" : "sequence"));
    }
    if (!asked(lib.uid, name)) {
        return;  // not asked for: nothing to let go of
    }
    fetches_.say(lib.uid, this, name, FetchTable::Said::Missing);
    got(lib.uid, name, Got::NotHere);
}

}  // namespace seventhslide::link
