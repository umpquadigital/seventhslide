// Peer: who may share what. The hello, a library offered or taken away, a
// library joined through the connection, and introductions to the others.

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include "seventhslide/link/tls.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/member_list.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::link {
namespace {

/// The machine id join entry ``entry`` adds; empty for what is not one.
std::string joined_as(const std::string& entry)
{
    try {
        return sync::unseal(entry, "A sync member list entry").body.value("machine", std::string());
    } catch (const std::exception&) {
        return {};
    }
}

/// Whether the join entry adding ``machine`` for the computer with ``key``
/// is turned away by ``list``: refused, or off the list, or its machine id
/// another computer's there.
bool join_turned_away(const sync::Members& list, const std::string& machine, const crypto::PublicKey& key)
{
    const auto* joined = list.find(machine);
    return joined != nullptr ? joined->removed || joined->key != key : list.turned_away(machine);
}

}  // namespace

void Peer::on_encrypted()
{
    // A slot: what throws closes this connection.
    contained([this] {
        // On an accepted connection the other end's hello may be in before this
        // queued step runs; on_read greets first then, and this does nothing.
        if (closed_ || said_hello_ || !socket_->isEncrypted()) {
            return;
        }
        key_ = peer_key(socket_->peerCertificate());
        if (!key_) {
            close(QStringLiteral("The other computer showed no sync key"));
            return;
        }
        if (expected_ && *expected_ != *key_) {
            close(QStringLiteral("The other computer is not the one expected"));
            return;
        }
        // A computer this one joins through may be the one that reached out.
        if (shared_.joining_with) {
            for (auto& j : shared_.joining_with(*key_)) {
                join(std::move(j));
            }
        }
        // Only the libraries this key may share (it is a member, or this
        // computer joins through it): a stranger learns nothing of the rest. One
        // the other end joins by invite is offered once its hello lets it in.
        json offered = json::array();
        for (const auto& lib : libraries_) {
            if (!allowed(lib, json::object())) {
                continue;
            }
            json entry{{"library", lib.uid}};
            for (const auto& j : joining_) {
                if (j.library == lib.uid) {
                    entry["join"] = j.entry;
                }
            }
            offered.push_back(std::move(entry));
            offered_.insert(lib.uid);
        }
        json hello{{"type", "hello"}, {"version", k_protocol_version}, {"machine", me_.machine}};
        if (!offered.empty()) {
            hello["name"] = me_.computer;
        }
        if (replaces_) {
            hello["replaces"] = true;
        }
        hello["libraries"] = std::move(offered);
        send(hello);
        said_hello_ = true;
    });
}

sync::Members Peer::members(const SyncedLibrary& lib) const
{
    return sync::read_members(*lib.store, lib.uid);
}

sync::Gate Peer::gate(const SyncedLibrary& lib)
{
    auto list = members(lib);
    // Until the list here is founded, the only founding let in is the one
    // this computer's own invite names. A library just held is offered, and
    // the others' entries come, before its thread has written the join entry
    // that holds the invite: until then a founding waits.
    std::optional<std::string> founding;
    if (!list.founded()) {
        const auto invite = sync::own_invite(*lib.store, lib.uid, lib.machine);
        founding = invite ? invite->invite.founding : std::string();
    }
    return sync::Gate(std::move(list), lib.vouches.get(), std::move(founding));
}

bool Peer::allowed(const SyncedLibrary& lib, const json& offered)
{
    if (!key_) {
        return false;
    }
    if (std::ranges::any_of(joining_, [&](const Joining& j) { return j.library == lib.uid; })) {
        return true;  // the invite named this computer's key, and TLS checked it
    }
    const auto& list = members(lib);
    if (!list.founded()) {
        return false;  // only the computers this one joins through, above
    }
    if (!list.on_list(*key_).empty()) {
        return true;
    }
    // A computer joining by an invite: new to the library, or off its list.
    const auto entry = offered.find("join");
    if (entry == offered.end() || !entry->is_string()) {
        return false;
    }
    const auto invite = sync::proved_invite(entry->get<std::string>(), lib.uid, *key_);
    // The invite's expiry, by this computer's clock: the one letting the
    // joining computer in is the one that checks it.
    if (!invite || invite->admin != list.admin || sync::invite_expired(invite->invite)
        || list.invites_used.contains(invite->invite.id) || list.invites_withdrawn.contains(invite->invite.id)) {
        return false;
    }
    auto machine = joined_as(invite->entry);
    if (join_turned_away(list, machine, *key_)) {
        return false;
    }
    invited_[lib.uid] = {invite->invite.id, invite->invite.role, invite->admin, std::move(machine)};
    return true;
}

bool Peer::still_allowed(const SyncedLibrary& lib, const sync::Members& list) const
{
    // Its entries, and those this computer's join saw, may be on their way.
    if (std::ranges::any_of(joining_, [&](const Joining& j) { return j.library == lib.uid; })
        && (!list.founded() || list.on_list(me_.key.public_key()).empty()) && !list.turned_away(lib.machine)) {
        return true;
    }
    if (!key_ || !list.founded()) {
        return false;
    }
    if (!list.on_list(*key_).empty()) {
        return true;
    }
    const auto invited = invited_.find(lib.uid);
    if (invited == invited_.end()) {
        return false;
    }
    // Signed with an admin key replaced since (a password changed), used,
    // withdrawn, or its join refused (its machine id another computer's on
    // the list counts as that): it lets no one in.
    const auto& by = invited->second;
    return by.admin == list.admin && !list.invites_used.contains(by.invite)
           && !list.invites_withdrawn.contains(by.invite) && !join_turned_away(list, by.machine, *key_);
}

bool Peer::keep_sharing(const SyncedLibrary& lib)
{
    auto list = members(lib);
    auto& checked = state_[lib.uid].heads_checked;
    auto now = list_said(list);
    if (checked == now) {
        return true;
    }
    checked = std::move(now);
    // Refused by who the list let write then: it may let them in now
    // (``library_changed`` asks for them again).
    if (auto in = lets_in(list); in != state_[lib.uid].let_in) {
        state_[lib.uid].let_in = std::move(in);
        std::erase_if(state_[lib.uid].refused, [](const std::string& name) {
            return name.starts_with("log/") || name.starts_with("admin_key/")
                   || name.starts_with(item(store_file_name(StoreFile::Snapshot), ""));
        });
    }
    if (still_allowed(lib, list)) {
        if (key_ && !list.on_list(*key_).empty()) {
            invited_.erase(lib.uid);  // what it may do is the list's to say now
        }
        return true;
    }
    qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "takes"
                               << QString::fromStdString(lib.uid) << "back from"
                               << QString::fromStdString(machine_);
    std::erase_if(joining_, [&](const Joining& j) { return j.library == lib.uid; });
    library_removed(lib.uid);
    // What the ``have`` just sent said is here, and no more: the entry that
    // took it off the list is among them.
    std::map<std::string, std::int64_t> heads;
    for (const auto& machine : lib.store->machines(sync::Numbered::Members)) {
        if (const auto sequences = lib.store->sequences(sync::Numbered::Members, machine); !sequences.empty()) {
            heads.emplace(machine, sequences.back());
        }
    }
    const auto taking = ++take_backs_;
    listed_only_.insert_or_assign(lib.uid, ListedOnly{std::move(heads), taking});
    // Not while the link goes through its connections: what this one was
    // fetching, another fetches.
    QMetaObject::invokeMethod(
        this,
        [this, uid = lib.uid] {
            if (!closed_) {
                emit let_go(uid);
            }
        },
        Qt::QueuedConnection);
    // Not one taken back again since.
    QTimer::singleShot(shared_.taken_back_ms, this, [this, uid = lib.uid, taking] {
        contained([&] {
            if (const auto it = listed_only_.find(uid); it != listed_only_.end() && it->second.taking == taking) {
                end_listed_only(uid);
            }
        });
    });
    return false;
}

void Peer::take_listed_only(const SyncedLibrary& lib, const std::string& type, const json& message)
{
    const auto& heads = listed_only_.at(lib.uid).heads;
    const auto taken_back_at = [&](const std::string& machine, std::int64_t n) {
        const auto it = heads.find(machine);
        return it != heads.end() && n <= it->second;
    };
    if (type == "want") {
        json members = json::array();
        for (const auto& entry : list_of(message, "members")) {
            if (entry.is_array() && entry.size() == 2 && entry[0].is_string() && entry[1].is_number_integer()
                && taken_back_at(entry[0].get<std::string>(), entry[1].get<std::int64_t>())) {
                members.push_back(entry);
            }
        }
        serve(lib, {{"library", lib.uid}, {"members", std::move(members)}});
        return;
    }
    if (type != "have") {
        return;
    }
    const auto have = read_have(message);
    if (std::ranges::all_of(heads, [&](const auto& head) {
            const auto there = have.members.find(head.first);
            return there != have.members.end() && there->second >= head.second;
        })) {
        end_listed_only(lib.uid);
    }
}

void Peer::end_listed_only(const std::string& uid)
{
    if (closed_ || listed_only_.erase(uid) == 0) {
        return;
    }
    if (allowed_.empty() && joining_.empty() && listed_only_.empty()) {
        close(QStringLiteral("The other computer may no longer share any library with this one"));
    }
}

bool Peer::admit(const std::string& uid, const json& offered)
{
    if (allowed_.contains(uid)) {
        // Offered again with a join entry, by an invite pasted since: the
        // invite it is let in by is that one now.
        if (const auto* lib = library(uid); lib != nullptr && offered.contains("join")) {
            (void)allowed(*lib, offered);
        }
        return true;
    }
    if (const auto* lib = library(uid); lib != nullptr && allowed(*lib, offered)) {
        allowed_.insert(uid);
        listed_only_.erase(uid);
        note_name(*lib);
        return true;
    }
    return false;
}

void Peer::note_name(const SyncedLibrary& lib)
{
    if (!key_) {
        return;
    }
    // Called by the list's name for it, not what it says it is.
    const auto list = members(lib);
    if (const auto on = list.on_list(*key_); !on.empty()) {
        listed_name_ = sync::fit_computer_name(on.front()->name);
    }
}

bool Peer::may_hold_admin_key(const SyncedLibrary& lib)
{
    if (!key_) {
        return false;
    }
    const auto& list = members(lib);
    if (const auto on = list.on_list(*key_); !on.empty()) {
        // Under any of its machine ids there.
        return std::ranges::any_of(on, [](const sync::Member* member) {
            return member->role != sync::Role::Viewer || member->holds_admin_key;
        });
    }
    // Not on the list: as the invite it joins by says.
    const auto invited = invited_.find(lib.uid);
    return invited != invited_.end() && invited->second.role != sync::Role::Viewer;
}

void Peer::library_added(const std::string& uid)
{
    if (closed_ || failing_) {
        return;
    }
    contained([&] {
        const auto* lib = library(uid);
        if (!ready_ || closed_ || lib == nullptr || !allowed(*lib, json::object())) {
            return;
        }
        allowed_.insert(uid);
        offered_.insert(uid);
        note_name(*lib);
        // Joined through this connection, with the join entry, as in a hello.
        json offer{{"type", "offer"}, {"library", uid}, {"name", me_.computer}};
        for (const auto& j : joining_) {
            if (j.library == uid) {
                offer["join"] = j.entry;
            }
        }
        send(offer);
        send(have(*lib));
    });
}

void Peer::library_removed(const std::string& uid)
{
    // What it was told is on its way here is not, any more.
    if (const auto st = state_.find(uid);
        ready_ && !closed_ && st != state_.end() && !st->second.told_coming.empty()) {
        contained([&] { send({{"type", "coming"}, {"library", uid}, {"paths", json::array()}}); });
    }
    fetches_.release_all(this, &uid);
    allowed_.erase(uid);
    offered_.erase(uid);
    invited_.erase(uid);
    listed_only_.erase(uid);
    if (allowed_.empty()) {
        listed_name_.clear();
    }
    state_.erase(uid);
    outbox_.drop_library(uid);
    media_in_.forget_library(uid);
    std::erase_if(arrived_, [&](const Arrived& file) { return file.library == uid; });
    read_soon();
    if (incoming_ && incoming_->library == uid) {
        incoming_->accept = false;
    }
    changed_.erase(uid);
}

void Peer::join(Joining joining)
{
    if (std::ranges::any_of(joining_, [&](const Joining& j) {
            return j.library == joining.library && j.entry == joining.entry;
        })) {
        return;
    }
    // A library is joined by the entry under this computer's machine id in it
    // now, not one it joined by before (another connection's, handed on).
    // Offered already, it is offered again with it: the other end may no
    // longer share it without (``keep_sharing``).
    if (const auto* lib = library(joining.library); lib != nullptr && joined_as(joining.entry) != lib->machine
        && std::ranges::any_of(joining_, [&](const Joining& j) {
               return j.library == joining.library && joined_as(j.entry) == lib->machine;
           })) {
        return;
    }
    std::erase_if(joining_, [&](const Joining& j) { return j.library == joining.library; });
    offered_.erase(joining.library);
    joining_.push_back(std::move(joining));
    // Before the hello it goes in the hello; once ready, in an offer.
    if (ready_ && !closed_ && !failing_) {
        contained([this] { offer_joining(); });
    }
}

void Peer::offer_joining()
{
    for (const auto& j : joining_) {
        const auto* lib = library(j.library);
        if (lib == nullptr || closed_ || !offered_.insert(j.library).second) {
            continue;
        }
        const json offer{{"type", "offer"}, {"library", j.library}, {"name", me_.computer}, {"join", j.entry}};
        allowed_.insert(j.library);
        send(offer);
        send(have(*lib));
    }
}

void Peer::take_hello(const json& message)
{
    const auto version = number_of(message, "version");
    if (version > k_protocol_version) {
        close(QStringLiteral("The other computer runs a newer SeventhSlide. Update this one to "
                             "sync with it."));
        return;
    }
    if (version < k_protocol_version) {
        close(QStringLiteral("The other computer runs an earlier SeventhSlide. Update it to "
                             "sync with this one."));
        return;
    }
    machine_ = text_of(message, "machine");
    if (!sync::is_machine_id(machine_)) {
        malformed("a machine id that is not one");
    }
    if (const auto name = message.find("name"); name != message.end() && name->is_string()) {
        name_ = sync::fit_computer_name(name->get_ref<const std::string&>());
    }
    if (const auto replaces = message.find("replaces"); replaces != message.end() && replaces->is_boolean()) {
        replaces_ = replaces_ || replaces->get<bool>();
    }
    for (const auto& offered : list_of(message, "libraries")) {
        if (!offered.is_object() || !offered.contains("library") || !offered["library"].is_string()) {
            continue;
        }
        admit(offered["library"].get<std::string>(), offered);
    }
    if (allowed_.empty() && joining_.empty()) {
        close(QStringLiteral("The other computer shares no library with this one"));
        return;
    }
    ready_ = true;
    emit became_ready();
    if (shared_.paused) {
        send({{"type", "pause"}, {"paused", true}});  // before what is here: nothing is to be asked yet
    }
    for (const auto& uid : allowed_) {
        if (offered_.insert(uid).second) {
            // It let itself in by an invite: it has not heard this end has it,
            // nor who this is.
            send({{"type", "offer"}, {"library", uid}, {"name", me_.computer}});
        }
        send(have(*library(uid)));
        if (shared_.share_address) {
            ask_introductions(uid);
        }
    }
    // A library joined here after the hello went: offered now.
    offer_joining();
}

void Peer::take_offer(const std::string& uid, const json& message)
{
    // The other end syncs ``uid`` now (again): share it if it may, and say
    // what is here.
    if (!admit(uid, message)) {
        return;
    }
    if (const auto name = message.find("name"); name != message.end() && name->is_string()) {
        name_ = sync::fit_computer_name(name->get_ref<const std::string&>());
    }
    if (offered_.insert(uid).second) {
        send({{"type", "offer"}, {"library", uid}, {"name", me_.computer}});
    }
    send(have(*library(uid)));
    if (shared_.share_address) {
        ask_introductions(uid);
    }
    // It may have forgotten: told again at the next look.
    state_[uid].told_coming.clear();
    state_[uid].told_met.clear();
}

void Peer::take_introduce(const SyncedLibrary& lib, const json& m)
{
    const auto port = number_of(m, "port");
    if (port > 65535) {
        malformed("a port that is not one");
    }
    auto& st = state_[lib.uid];
    st.asks_port = port == 0 ? std::nullopt : std::optional(static_cast<std::uint16_t>(port));
    emit introductions_asked(lib.uid);
}

void Peer::take_met(const SyncedLibrary& lib, const json& m)
{
    const auto fingerprint = text_of(m, "fingerprint");
    const auto address = text_of(m, "address");
    if (!sync::is_fingerprint(fingerprint) || !sync::parse_address(address)) {
        malformed("an introduction that is not one");
    }
    emit introduced(lib.uid, fingerprint, address);
}

void Peer::ask_introductions(const std::string& uid)
{
    if (!ready_ || closed_ || !allowed_.contains(uid)) {
        return;
    }
    const auto port = shared_.share_address ? shared_.listening_port : std::uint16_t{0};
    send({{"type", "introduce"}, {"library", uid}, {"port", port}});
}

std::optional<std::uint16_t> Peer::asks_introductions(const std::string& library) const
{
    const auto st = state_.find(library);
    if (closed_ || st == state_.end() || !allowed_.contains(library)) {
        return std::nullopt;
    }
    return st->second.asks_port;
}

void Peer::introduce(const std::string& library, const crypto::PublicKey& key, const std::string& address)
{
    if (!ready_ || closed_ || !allowed_.contains(library)) {
        return;
    }
    const auto fingerprint = key.fingerprint();
    if (!state_[library].told_met.insert(fingerprint + " " + address).second) {
        return;
    }
    send({{"type", "met"}, {"library", library}, {"fingerprint", fingerprint}, {"address", address}});
}

void Peer::forget_introduced(const crypto::PublicKey& key)
{
    const auto prefix = key.fingerprint() + " ";
    for (auto& [uid, st] : state_) {
        std::erase_if(st.told_met, [&](const std::string& told) { return told.starts_with(prefix); });
    }
}

void Peer::share_address_changed()
{
    if (closed_ || failing_) {
        return;
    }
    contained([this] {
        for (const auto& uid : allowed_) {
            ask_introductions(uid);
        }
    });
}

}  // namespace seventhslide::link
