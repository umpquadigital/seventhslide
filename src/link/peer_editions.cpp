// Peer: the Sends a computer of a library hands its signage machine, and the
// editions they send (see "Sends" in the header).

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace seventhslide::link {
namespace {

/// What names an edition's part in a fetch.
std::string edition_part_item(const std::string& sha256)
{
    return item(store_file_name(StoreFile::EditionPart), sha256);
}

}  // namespace

// --- handing on: a computer of the library ------------------------------------

void Peer::offer_send(const std::string& library, std::shared_ptr<const SentSend> sent)
{
    if (!ready_ || closed_ || failing_ || !allowed_.contains(library) || !sent
        || (!sent->edition && !sent->send.send.stop())) {
        return;
    }
    contained([&] {
        auto& offered = signage_[library].offered;
        if (offered && offered->send.send.uid == sent->send.send.uid) {
            // Offered again only with a file it had not got: the machine may
            // have been told so.
            const bool more = std::ranges::any_of(
                sent->files, [&](const std::string& path) { return !offered->files.contains(path); });
            if (!more) {
                offered = std::move(sent);
                return;
            }
        } else {
            // The one offered is the one served: asked for one before it, it is
            // gone, and what was still to go of it goes no more.
            outbox_.drop_edition_parts(library);
        }
        json m{{"type", "signage_send"}, {"library", library}, {"send", sent->send.text}};
        if (sent->edition) {
            m["index"] = signage::edition_index_to_json(sent->edition->index);
        }
        send(m);
        offered = std::move(sent);
    });
}

void Peer::take_signage_want(const SyncedLibrary& lib, const json& m)
{
    if (!signage_there(lib)) {
        return;  // only the machine a Send is for fetches it
    }
    if (list_of(m, "parts").size() > k_most_parts || list_of(m, "media").size() > k_media_at_once) {
        malformed("a want for more than is asked at once");
    }
    const auto hash = text_of(m, "edition");
    const auto sent = signage_[lib.uid].offered;
    if (!sent || !sent->edition || sent->edition->hash != hash) {
        // Another offered since: not served.
        send({{"type", "signage_gone"}, {"library", lib.uid}, {"edition", hash}});
        return;
    }
    const auto& edition = sent->edition;
    std::set<std::string> asked;
    for (const auto& sha256 : list_of(m, "parts")) {
        if (!sha256.is_string() || !sync::is_part_name(sha256.get_ref<const std::string&>())) {
            malformed("a want that is not one");
        }
        const auto part = edition->parts.find(sha256.get<std::string>());
        // No part of it, or asked for twice: let go by.
        if (part == edition->parts.end() || !asked.insert(part->first).second) {
            continue;
        }
        outbox_.edition_part(lib.uid, hash, part->first, std::shared_ptr<const std::string>(edition, &part->second));
    }
    for (const auto& want : list_of(m, "media")) {
        if (!want.is_object()) {
            malformed("a want that is not one");
        }
        const auto path = media_path_of(want);
        // Only a file of the edition, as it names it: no other file of the
        // library goes to a signage machine, nor another version of this one.
        if (!sent->files.contains(path)) {
            send({{"type", "missing"}, {"library", lib.uid}, {"kind", "media"}, {"path", path}});
            continue;
        }
        outbox_.media(lib, path, number_of(want, "offset"));
    }
    outbox_.pump();
}

bool Peer::signage_there(const SyncedLibrary& lib) const
{
    const auto there = role_there(lib);
    return there.has_value() && !sync::holds_library(*there);
}

// --- fetching: a signage machine -------------------------------------------------------

Peer::SendStands Peer::stands(const SyncedLibrary& lib, const signage::SealedSend& sealed) const
{
    const auto here = role_here(lib);
    const auto& send = sealed.send;
    if (!here || sync::holds_library(*here) || send.library != lib.uid || send.machine != lib.machine) {
        return SendStands::Refused;
    }
    // Its sender, as this machine's own list has it: the key that sealed it,
    // under the machine id it names. Let go of since for another id of the
    // same computer, it is the computer that counts, in the role it has now.
    // Not by a list that cannot be read now: held as one unlisted, and read
    // again once it can (``take_signage_send``).
    const auto read = members(lib);
    if (read.now() == nullptr) {
        return SendStands::Unlisted;
    }
    const auto& list = *read.now();
    const auto* sender = list.find(send.sender);
    if (sender == nullptr) {
        return SendStands::Unlisted;
    }
    const auto on = list.on_list(sealed.key);
    const auto may = [](const sync::Member* m) { return sync::may_send_to_signage(m->role); };
    if (sender->key != sealed.key || std::ranges::none_of(on, may)) {
        return SendStands::Refused;
    }
    return SendStands::Taken;
}

void Peer::take_signage_send(const SyncedLibrary& lib, const json& m)
{
    signage::SealedSend sealed;
    try {
        sealed = signage::unseal_send(text_of(m, "send"));
    } catch (const std::exception& ex) {
        qCDebug(lc_link).noquote() << "A Send offered could not be read:" << ex.what();
        return;
    }
    // The other end's newest: one held before it is not any more.
    signage_[lib.uid].unlisted_send.reset();
    switch (stands(lib, sealed)) {
    case SendStands::Refused:
        qCDebug(lc_link) << "A Send offered is not for this signage machine, or not from an editor of the library";
        return;
    case SendStands::Unlisted:
        // Its sender joined since this machine last heard the list: read
        // again as the list changes; or the list cannot be read now, and it
        // is read again once it can.
        signage_[lib.uid].unlisted_send = m;
        if (members(lib).now() == nullptr) {
            undecide(lib.uid);
        }
        return;
    case SendStands::Taken:
        break;
    }
    std::optional<signage::EditionIndex> index;
    if (!sealed.send.stop()) {
        try {
            index = signage::edition_index_from_json(m.value("index", json()));
        } catch (const std::exception& ex) {
            qCDebug(lc_link).noquote() << "A Send's program could not be read:" << ex.what();
            emit send_unreadable(lib.uid, sealed.send);
            return;
        }
        if (signage::edition_hash(*index) != sealed.send.edition || index->library != lib.uid
            || index->machine != lib.machine || index->program != sealed.send.program) {
            qCDebug(lc_link).noquote() << "A Send's program is not the one it names";
            return;
        }
    }
    emit send_offered(lib.uid, sealed, index);
}

void Peer::read_unlisted_send(const std::string& library)
{
    const auto st = signage_.find(library);
    const auto* lib = this->library(library);
    if (st == signage_.end() || lib == nullptr || closed_) {
        return;
    }
    if (auto& held = st->second.unlisted_send) {
        // One still not named is held again.
        const auto m = std::move(*held);
        held.reset();
        take_signage_send(*lib, m);
    }
}

bool Peer::fetch_edition(const std::string& library, const std::string& hash,
                         const std::map<std::string, std::int64_t>& parts,
                         const std::vector<db::MediaDigest>& files)
{
    if (!ready_ || closed_ || failing_ || !allowed_.contains(library) || this->library(library) == nullptr) {
        return false;
    }
    contained([&] {
        let_go_edition(library);
        if (parts.empty() && files.empty()) {
            return;
        }
        auto& in = signage_[library].in.emplace();
        in.hash = hash;
        in.parts = parts;
        in.files = files;
        in.heard.start();
        auto& st = state_[library];
        json want{{"type", "signage_want"}, {"library", library}, {"edition", hash}, {"parts", json::array()}};
        for (const auto& [sha256, size] : parts) {
            want["parts"].push_back(sha256);
            st.requested.insert(edition_part_item(sha256));
        }
        files_heard_.restart();
        send(want);
        ask_edition_files(library);
    });
    return !failing_;
}

Peer::EditionIn* Peer::edition_in(const std::string& uid)
{
    const auto st = signage_.find(uid);
    return st != signage_.end() && st->second.in ? &*st->second.in : nullptr;
}

void Peer::ask_edition_files(const std::string& uid)
{
    auto* in = edition_in(uid);
    const auto* lib = library(uid);
    if (in == nullptr || lib == nullptr || closed_) {
        return;
    }
    auto& st = state_[uid];
    json media = json::array();
    for (auto it = in->files.begin(); it != in->files.end() && in->asked.size() < k_media_at_once;) {
        // Another connection writing its part goes on first.
        if (!media_in_.free_to_begin(uid, it->path)) {
            ++it;
            continue;
        }
        st.media_expected[it->path] = *it;
        st.requested.insert(item("media", it->path));
        media.push_back({{"path", it->path}, {"offset", media_in_.begin(*lib, *it)}});
        in->asked.insert(it->path);
        it = in->files.erase(it);
    }
    if (!media.empty()) {
        send({{"type", "signage_want"},
              {"library", uid},
              {"edition", in->hash},
              {"parts", json::array()},
              {"media", std::move(media)}});
    }
}

bool Peer::edition_file_asked(const std::string& uid, const std::string& path)
{
    const auto* in = edition_in(uid);
    return in != nullptr && in->asked.contains(path);
}

void Peer::take_edition_part(const SyncedLibrary& lib, const json& m)
{
    files_heard_.restart();
    auto text = text_of(m, "text");
    edition_part_came(lib, text_of(m, "edition"), part_name_of(m), std::move(text));
}

void Peer::edition_part_came(const SyncedLibrary& lib, const std::string& hash, const std::string& sha256,
                             std::string text)
{
    auto* in = edition_in(lib.uid);
    if (in == nullptr || in->hash != hash) {
        return;  // not asked for, or not now
    }
    const auto part = in->parts.find(sha256);
    if (part == in->parts.end()) {
        return;
    }
    if (part->second != static_cast<std::int64_t>(text.size())) {
        edition_failed(lib.uid, QStringLiteral("A part of the program came that is not what it names."));
        return;
    }
    in->heard.restart();
    in->parts.erase(part);
    state_[lib.uid].requested.erase(edition_part_item(sha256));
    // Checked against its name where it is kept, off this thread.
    emit edition_part(lib.uid, hash, sha256, std::make_shared<const std::string>(std::move(text)));
    end_if_all_came(lib.uid);
}

void Peer::end_if_all_came(const std::string& uid)
{
    auto* in = edition_in(uid);
    if (in == nullptr || !in->parts.empty() || !in->files.empty() || !in->asked.empty()) {
        return;
    }
    const auto gone = std::move(*in);
    signage_.at(uid).in.reset();
    emit edition_ended(uid, gone.hash, gone.lacking);
}

void Peer::edition_file_placed(const std::string& uid, const std::string& path)
{
    auto* in = edition_in(uid);
    if (in == nullptr) {
        return;
    }
    const auto hash = in->hash;
    in->heard.restart();
    in->asked.erase(path);
    got(uid, item("media", path), Got::Stored);
    ask_edition_files(uid);
    emit edition_file(uid, hash, path);
    end_if_all_came(uid);
}

void Peer::edition_file_missing(const std::string& uid, const std::string& path)
{
    auto* in = edition_in(uid);
    in->heard.restart();
    in->asked.erase(path);
    in->lacking.insert(path);
    state_[uid].media_expected.erase(path);
    got(uid, item("media", path), Got::NotHere);
    ask_edition_files(uid);
    end_if_all_came(uid);
}

void Peer::stray_edition_file(const std::string& uid, const std::string& path)
{
    got(uid, item("media", path), Got::Stored);
    emit edition_file(uid, {}, path);
}

void Peer::let_go_edition(const std::string& uid)
{
    auto* in = edition_in(uid);
    if (in == nullptr) {
        return;
    }
    const auto gone = std::move(*in);
    signage_.at(uid).in.reset();
    auto& state = state_[uid];
    for (const auto& [sha256, size] : gone.parts) {
        state.requested.erase(edition_part_item(sha256));
        state.in_pieces.erase(edition_part_item(sha256));
    }
    for (const auto& path : gone.asked) {
        // What came of it stays on the disk, for a fetch to go on from.
        state.requested.erase(item("media", path));
        state.media_expected.erase(path);
        media_in_.forget(uid, path);
        if (!closed_) {
            send({{"type", "cancel"}, {"library", uid}, {"path", path}});
        }
    }
    for (const auto& file : gone.files) {
        state.media_expected.erase(file.path);
    }
}

void Peer::drop_edition(const std::string& library)
{
    if (closed_ || failing_) {
        return;
    }
    contained([&] { let_go_edition(library); });
}

void Peer::edition_failed(const std::string& uid, const QString& why)
{
    const auto* in = edition_in(uid);
    if (in == nullptr) {
        return;
    }
    const auto hash = in->hash;
    let_go_edition(uid);
    emit edition_lost(uid, hash, why);
}

void Peer::editions_end(const QString& why)
{
    std::vector<std::string> fetching;
    for (const auto& [uid, st] : signage_) {
        if (st.in) {
            fetching.push_back(uid);
        }
    }
    for (const auto& uid : fetching) {
        edition_failed(uid, why);
    }
}

void Peer::let_go_of_quiet_editions()
{
    std::vector<std::string> quiet;
    for (auto& [uid, st] : signage_) {
        if (!st.in) {
            continue;
        }
        // Not read, or being written, here: nothing could be heard.
        if (!arrived_.empty() || media_in_.busy()) {
            st.in->heard.restart();
        }
        if (st.in->heard.elapsed() >= shared_.parts_quiet_ms) {
            quiet.push_back(uid);
        }
    }
    for (const auto& uid : quiet) {
        edition_failed(uid, QStringLiteral("The computer that offered it sends nothing of it."));
    }
}

void Peer::take_signage_gone(const SyncedLibrary& lib, const json& m)
{
    if (const auto* in = edition_in(lib.uid); in != nullptr && in->hash == text_of(m, "edition")) {
        edition_failed(lib.uid, QStringLiteral("The computer that offered it offers another now."));
    }
}

}  // namespace seventhslide::link
