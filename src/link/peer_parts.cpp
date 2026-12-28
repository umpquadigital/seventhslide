// Peer: snapshots' parts, checked and written off this thread, and the
// indexes waiting for them: stored once they are all here, or let go of.

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/link/off_thread.hpp"

#include <QPointer>

#include <algorithm>
#include <utility>

namespace seventhslide::link {

void Peer::take_part(const SyncedLibrary& lib, const json& m)
{
    const auto sha256 = part_name_of(m);
    auto text = text_of(m, "text");
    if (state_[lib.uid].requested.contains(part_item(sha256))
        && !size_as_named(lib.uid, sha256, static_cast<std::int64_t>(text.size()))) {
        return;
    }
    part_came(lib, sha256, std::move(text));
}

bool Peer::size_as_named(const std::string& uid, const std::string& sha256, std::int64_t size)
{
    auto& st = state_[uid];
    if (std::ranges::none_of(st.waiting, [&](const Waiting& w) {
            const auto need = w.needs.find(sha256);
            return need != w.needs.end() && need->second != size;
        })) {
        return true;
    }
    // The disk's room was counted by the size named.
    emit refused(QStringLiteral("A sync snapshot's part was not of the size its snapshot names, and was dropped: %1 "
                                "(%2 bytes)")
                     .arg(QString::fromStdString(sha256))
                     .arg(size));
    drop_waiting(uid, sha256);
    got(uid, part_item(sha256), Got::NotHere);
    return false;
}

void Peer::settle_waiting(const std::string& uid)
{
    const auto* lib = library(uid);
    const auto found = state_.find(uid);
    if (lib == nullptr || closed_ || found == state_.end() || found->second.waiting.empty()) {
        return;
    }
    auto& st = found->second;
    // One stored meanwhile, through any connection, or of no use any more beside
    // those that were.
    const auto view = lib->files->view();
    let_go_waiting(
        uid,
        [&](const Waiting& w) {
            return !sync::of_use(sync::counts_in(*w.label), view->in_snapshots)
                   || std::ranges::find(view->snapshots, w.label->name(), &SnapshotCounts::name) != view->snapshots.end();
        },
        nullptr);
    for (auto it = st.waiting.begin(); it != st.waiting.end();) {
        if (!it->needs.empty()) {
            ++it;
            continue;
        }
        store_file(*lib, it->machine, it->files, it->text, it->label);
        it = st.waiting.erase(it);
    }
}

void Peer::part_arrived(const std::string& uid, const std::string& sha256)
{
    while_open([&] {
        const auto it = state_.find(uid);
        if (it == state_.end()) {
            return;
        }
        for (auto& w : it->second.waiting) {
            w.needs.erase(sha256);
        }
        const auto asked = it->second.requested.size();
        forget_unneeded_parts(it->second);
        settle_waiting(uid);
        // Room to ask for others.
        if (it->second.requested.size() < asked) {
            want_media(uid);
        }
    });
}

void Peer::forget_unneeded_parts(LibraryState& st)
{
    const auto prefix = part_item("");
    std::erase_if(st.requested, [&](const std::string& name) {
        return name.starts_with(prefix) && std::ranges::none_of(st.waiting, [&](const Waiting& w) {
                   return w.needs.contains(name.substr(prefix.size()));
               });
    });
}

void Peer::part_came(const SyncedLibrary& lib, const std::string& sha256, std::string text)
{
    const auto name = part_item(sha256);
    auto& st = state_[lib.uid];
    // Let go of meanwhile, or come again while it is checked and written:
    // it stays asked for meanwhile, not asked again.
    if (halted() || !st.requested.contains(name) || !st.storing.insert(name).second) {
        return;
    }
    emit files_coming(lib.uid);
    // Reported through what outlasts this connection, as ``store_file``'s.
    ++shared_.storing;
    run_off_thread(
        &shared_.context, shared_.files,
        [store = lib.store, sha256, text = std::move(text)] {
            PartCheck out;
            // Read as the snapshot's when the library joins it.
            const auto check = [&](bool) {
                if (crypto::sha256_hex(text) != sha256) {
                    throw sync::DamagedFile("A part of a sync snapshot is not the one its name says: " + sha256);
                }
            };
            out.taken = put([] { return true; }, check, [&](bool) { store->write_checked_part(sha256, text); });
            return out;
        },
        [this, here = QPointer(this), shared = &shared_, uid = lib.uid, sha256](const PartCheck& checked) {
            --shared->storing;
            // The other connections need it no more.
            if (checked.taken.kept() && shared->part_stored) {
                shared->part_stored(here, uid, sha256);
            }
            if (here) {
                contained([&] { part_checked(uid, sha256, checked); });
            }
        });
}

void Peer::part_checked(const std::string& uid, const std::string& sha256, const PartCheck& checked)
{
    const auto name = part_item(sha256);
    const auto it = state_.find(uid);
    if (it != state_.end()) {
        it->second.storing.erase(name);
    }
    if (closed_ || library(uid) == nullptr || it == state_.end() || !it->second.requested.contains(name)) {
        return;  // let go of meanwhile: written or not, nothing waits for it here
    }
    heard_answer();
    if (checked.taken.kept()) {
        part_arrived(uid, sha256);
        got(uid, name, Got::Stored);
        return;
    }
    if (checked.taken.put == Put::Ours) {
        drop_waiting(uid, sha256, &checked.taken);
    } else {
        emit refused(QString::fromStdString(checked.taken.why));
        drop_waiting(uid, sha256);
    }
    got(uid, name, Got::NotHere);
}

void Peer::drop_waiting(const std::string& uid, const std::string& sha256, const Taken* ours)
{
    std::set<std::string> dropped;
    if (!let_go_waiting(uid, [&](const Waiting& w) { return w.needs.contains(sha256); }, &dropped)) {
        return;
    }
    // Not to be had there whole, or not to be kept here.
    for (const auto& name : dropped) {
        if (ours != nullptr) {
            not_taken(uid, name, *ours);
        } else {
            fetches_.say(uid, this, name, FetchTable::Said::Missing);
        }
    }
    emit let_go(uid);
}

bool Peer::let_go_waiting(const std::string& uid, const std::function<bool(const Waiting&)>& which,
                          std::set<std::string>* mark)
{
    auto& st = state_[uid];
    bool any = false;
    for (auto it = st.waiting.begin(); it != st.waiting.end();) {
        if (!which(*it)) {
            ++it;
            continue;
        }
        const auto name = it->name();
        if (mark != nullptr) {
            mark->insert(name);
        }
        fetches_.release(uid, name, this);
        it = st.waiting.erase(it);
        any = true;
    }
    if (any) {
        forget_unneeded_parts(st);
    }
    return any;
}

void Peer::part_missing_there(const SyncedLibrary& lib, const std::string& sha256)
{
    const auto name = part_item(sha256);
    if (!state_[lib.uid].requested.contains(name)) {
        return;
    }
    // Here meanwhile (by another connection, or this computer's own
    // snapshot), it is not waited for. Else its snapshot cannot be had whole
    // from them.
    run_off_thread(
        this, shared_.files, [store = lib.store, sha256] { return store->keep_part(sha256); },
        [this, uid = lib.uid, sha256, name](bool here) {
            contained([&] {
                const auto it = state_.find(uid);
                if (closed_ || library(uid) == nullptr || it == state_.end() || !it->second.requested.contains(name)) {
                    return;  // let go of meanwhile
                }
                if (here) {
                    part_arrived(uid, sha256);
                    got(uid, name, Got::Stored);
                    return;
                }
                drop_waiting(uid, sha256);
                got(uid, name, Got::NotHere);
            });
        });
}

}  // namespace seventhslide::link
