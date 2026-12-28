// Peer: how the member list's entries go from one computer to the other, by
// what names each (``sync::EntryName::digest``). A ``have`` says the last ones
// there (``sync::MemberList::ends``). Where one of those is not here, or it said
// as many as one message does, the other end is asked for the names of all that
// this computer may lack (``want_entries``, ``entries``), and then for the
// entries, in the order it gave: each after all it rests on, so each can be put
// in the store as it comes, and what is there is whole wherever this is cut off.

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/link/library_store.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/member_list.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::link {
namespace {

/// The most entries here, the last ones, that a question names beside the ends: where
/// both ends of a connection wrote apart, neither knows the other's last one, but one a
/// little before it.
constexpr std::size_t k_latest_named = 100;

/// The entries' names in ``message``'s field ``name``.
std::vector<std::string> digests_of(const json& message, const char* name)
{
    std::vector<std::string> out;
    for (const auto& digest : list_of(message, name)) {
        if (!digest.is_string() || !sync::is_fingerprint(digest.get_ref<const std::string&>())) {
            malformed("a member list entry named by something not a SHA-256");
        }
        out.push_back(digest.get<std::string>());
    }
    return out;
}

}  // namespace

void Peer::read_ends(const json& message, Have& have)
{
    have.ends = digests_of(message, "ends");
    have.yours = digests_of(message, "yours");
}

bool Peer::has_all(const std::string& library, const std::vector<std::string>& ours) const
{
    const auto st = state_.find(library);
    if (st == state_.end() || !allowed_.contains(library)) {
        return false;
    }
    const auto& theirs = st->second.their_have;
    return theirs && std::ranges::all_of(ours, [&yours = theirs->yours](const auto& digest) {
               return std::ranges::find(yours, digest) != yours.end();
           });
}

bool Peer::has_own(const std::string& uid) const
{
    const auto st = state_.find(uid);
    const auto* lib = library(uid);
    if (lib == nullptr || st == state_.end()) {
        return false;
    }
    const auto list = members(*lib);
    const auto& theirs = st->second.their_have;
    return theirs && std::ranges::any_of(theirs->yours, [&](const auto& digest) {
        const auto name = list.name_of(digest);
        return name && name->machine == lib->machine;
    });
}

bool Peer::has_more_of_ours(const std::string& uid) const
{
    const auto st = state_.find(uid);
    const auto* lib = library(uid);
    if (lib == nullptr || st == state_.end() || !allowed_.contains(uid)) {
        return false;
    }
    const auto list = members(*lib);
    const auto& theirs = st->second.their_have;
    return theirs && !std::ranges::all_of(theirs->yours, [&](const auto& digest) { return list.has(digest); });
}

void Peer::ask_entries(const SyncedLibrary& lib, const sync::MemberList& list)
{
    auto& st = state_[lib.uid];
    auto& in = st.entries;
    if (in.at_fault || !st.their_have || st.requested.contains(k_entries_item)) {
        return;
    }
    auto& said = st.their_have->ends;
    // A library just held is offered before its thread has written the join entry that
    // holds the invite: until then no founding is known for the library's.
    if (list.ends().empty() && !list.lost()
        && !(list.but_for_lost() != nullptr && sync::own_invite(*list.but_for_lost(), lib.machine))) {
        fetches_.say(lib.uid, this, k_entries_item, FetchTable::Said::NotYet);
        return;
    }
    if (list.lost() && !asked_since_lost(lib.uid)) {
        // What it named before that is not all that this computer lacks now.
        in = {.batch = std::move(in.batch)};
    }
    const auto here = [&](const std::string& digest) { return list.has(digest); };
    if (std::erase_if(in.listed, here); !in.listed.empty()) {
        return;
    }
    if (!in.more) {
        if (!std::ranges::all_of(in.ends, here)) {
            entries_at_fault(lib.uid, "it did not name all that the last ones it has rest on");
            return;
        }
        in.ends = said;
        std::erase_if(in.ends, here);
        if (in.ends.empty()) {
            // Where it said as many as one message does, it may have others, a removal among
            // them: asked once for each time it says so, it names all that is not here.
            if (said.size() < k_most_listed) {
                return;
            }
            said.clear();
        }
        in.last.clear();
        in.named = 0;
    }
    auto mine = last_said(list.ends());
    for (auto& digest : list.latest(k_latest_named)) {
        mine.push_back(std::move(digest));
    }
    json question{{"type", "want_entries"}, {"library", lib.uid}, {"have", std::move(mine)}};
    if (!in.last.empty()) {
        question["after"] = in.last;
    }
    if (list.lost()) {
        fetches_.say(lib.uid, this, k_entries_item, FetchTable::Said::NotYet);
    }
    st.requested.insert(k_entries_item);
    send(question);
}

bool Peer::asked_since_lost(const std::string& uid) const
{
    return (fetches_.said(uid, this, k_entries_item) & FetchTable::flag(FetchTable::Said::NotYet)) != 0;
}

void Peer::take_entries(const SyncedLibrary& lib, const json& message)
{
    auto& st = state_[lib.uid];
    if (st.requested.erase(k_entries_item) == 0) {
        return;
    }
    auto& in = st.entries;
    in.listed = digests_of(message, "entries");
    if (in.listed.size() > k_most_listed) {
        malformed("more member list entries named than one answer does");
    }
    in.more = seventhslide::json::bool_or(message, "more", false);
    if (!in.listed.empty()) {
        in.last = in.listed.back();
    }
    in.named += in.listed.size();
    const auto list = members(lib);
    // It may name many that are here: this computer says no more than its last ones. But
    // whoever names more than there are, or none and says there are more, does so without
    // end: asked again once it next says what it has.
    if (in.more && (in.listed.empty() || in.named > list.size())
        && std::ranges::all_of(in.listed, [&](const auto& digest) { return list.has(digest); })) {
        no_more_entries(lib.uid);
    }
    want_more(lib.uid);
}

void Peer::no_more_entries(const std::string& uid)
{
    auto& st = state_[uid];
    st.entries = {.at_fault = st.entries.at_fault, .batch = std::move(st.entries.batch)};
    if (st.their_have) {
        st.their_have->ends.clear();
    }
}

void Peer::entries_at_fault(const std::string& uid, const std::string& why)
{
    qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "asks" << QString::fromStdString(machine_)
                               << "for no more member list entries of" << QString::fromStdString(uid) << ":"
                               << QString::fromStdString(why);
    state_[uid].entries.at_fault = true;
}

void Peer::serve_entries(const SyncedLibrary& lib, const json& message)
{
    if (!halted()) {
        name_entries(lib, members(lib), message);
    }
}

void Peer::name_entries(const SyncedLibrary& lib, const sync::MemberList& list, const json& message)
{
    const auto lacking = list.beyond(digests_of(message, "have"));
    auto from = lacking.begin();
    if (message.contains("after")) {
        // One it has by now: from the first on.
        const auto after = std::ranges::find(lacking, text_of(message, "after"), &sync::EntryName::digest);
        from = after != lacking.end() ? std::next(after) : from;
    }
    json entries = json::array();
    for (; from != lacking.end() && entries.size() < k_most_listed; ++from) {
        entries.push_back(from->digest);
    }
    send({{"type", "entries"}, {"library", lib.uid}, {"entries", std::move(entries)}, {"more", from != lacking.end()}});
}

void Peer::serve_members(const SyncedLibrary& lib, const sync::MemberList& list, const json& want)
{
    for (const auto& digest : digests_of(want, "members")) {
        if (auto name = list.name_of(digest)) {
            outbox_.member(lib.uid, std::move(*name));
        } else {
            send({{"type", "missing"}, {"library", lib.uid}, {"kind", "member"}, {"digest", digest}});
        }
    }
}

void Peer::take_member(const SyncedLibrary& lib, const json& m)
{
    const auto digest = text_of(m, "digest");
    const auto name = item(k_member, digest);
    auto text = std::make_shared<const std::string>(text_of(m, "text"));
    const auto batch = state_[lib.uid].entries.batch;
    put_entry(
        lib, name,
        [batch, uid = lib.uid, machine = lib.machine, digest, text](sync::SyncStore& store) {
            return put(
                [&] {
                    try {
                        if (!batch->gate) {
                            batch->gate = std::make_unique<sync::EntryGate>(store, uid, machine);
                        }
                    } catch (const sync::StoreUnreadable& ex) {
                        batch->unread = true;
                        throw sync::NotYet(ex.what());
                    }
                    return batch->gate.get();
                },
                [&](sync::EntryGate* entry) {
                    try {
                        entry->check(digest, *text);
                    } catch (const sync::StoreUnreadable& ex) {
                        batch->unread = true;
                        throw sync::NotYet(ex.what());
                    }
                },
                [](sync::EntryGate* entry) { entry->keep(); });
        },
        [this, uid = lib.uid, name, batch](const Taken& taken) { member_not_taken(uid, name, *batch, taken); });
}

void Peer::member_not_taken(const std::string& uid, const std::string& name, EntryBatch& batch, const Taken& taken)
{
    const auto* lib = library(uid);
    if (taken.put == Put::NotYet && lib != nullptr && members(*lib).lost() && !asked_since_lost(uid)) {
        // It rests on what was lost here since it was named: no fault of whoever sent it,
        // who is asked anew once all that was asked for has come.
        batch.cut_off = true;
        QMetaObject::invokeMethod(this, [this, uid] { fetch_more(uid); }, Qt::QueuedConnection);
        return;
    }
    // One after it may rest on it, and says nothing of whoever sent it. Nor does one that
    // came while the list here could not be read: it is asked for again once it can.
    if (std::exchange(batch.cut_off, true) || batch.unread) {
        return;
    }
    if (taken.put != Put::NotYet) {
        not_taken(uid, name, taken);
    }
    if (taken.put == Put::Damaged) {
        // As one it has not got, which those after it may rest on.
        auto& have = state_[uid].their_have;
        auto ends = have ? have->ends : std::vector<std::string>();
        no_more_entries(uid);
        if (have) {
            have->ends_after_damage = std::move(ends);
        }
    } else if (taken.put != Put::Ours) {
        entries_at_fault(uid, taken.why);
    }
}

void Peer::pass_on_overdue_entries()
{
    const auto since = shared_.now() - std::chrono::milliseconds(shared_.unanswered_ms);
    std::vector<std::string> passed;
    for (const auto& [uid, st] : state_) {
        bool any = false;
        for (const auto& [name, stage] : fetches_.held_by(this, uid)) {
            if (is_member(name) && stage == FetchTable::Stage::Asked && fetches_.find(uid, name)->since <= since) {
                fetches_.release(uid, name, this);
                any = true;
            }
        }
        if (any) {
            passed.push_back(uid);
        }
    }
    for (const auto& uid : passed) {
        emit let_go(uid);
    }
}

}  // namespace seventhslide::link
