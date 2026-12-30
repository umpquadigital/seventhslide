// Peer: who may share what. The hello, a library offered or taken away, a
// library joined through the connection, and introductions to the others.

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/link/tls.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/version.hpp"

#include <QTimer>

#include <algorithm>
#include <utility>

namespace seventhslide::link {
namespace {

/// The largest a machine's status may be, sealed: what it has, listed.
constexpr std::size_t k_largest_status = 256 * 1024;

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

/// Whether ``machine`` is a signage machine on ``list``.
bool signage_in(const sync::Members& list, const std::string& machine)
{
    const auto* m = list.find(machine);
    return m != nullptr && !sync::holds_library(m->role);
}

/// Whether ``key``'s entries on ``list``, one or more, have it share the
/// library with the computer ``machine``: not both signage machines, as
/// neither holds anything for the other.
bool listed_to_share(const sync::Members& list, const std::string& machine, const crypto::PublicKey& key)
{
    return !signage_in(list, machine)
           || std::ranges::any_of(list.on_list(key),
                                  [](const sync::Member* m) { return sync::holds_library(m->role); });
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
        json hello{{"type", "hello"},
                   {"version", k_protocol_version},
                   {"app", std::string(version_string())},
                   {"machine", me_.machine}};
        if (pairing_) {
            // To pair a signage machine: no library, but who it is.
            offered = json::array();
            offered_.clear();
            hello["pair"] = true;
        }
        if (!offered.empty() || pairing_) {
            hello["name"] = me_.computer;
        }
        if (replaces_) {
            hello["replaces"] = true;
        }
        hello["libraries"] = std::move(offered);
        send(hello);
        said_hello_ = true;
        // The opening's last part, read whatever protocol the other end speaks.
        if (shared_.update_now) {
            if (const auto version = shared_.update_now(*this)) {
                send({{"type", "update_now"}, {"version", *version}});
            }
        }
    });
}

sync::MemberList Peer::members(const SyncedLibrary& lib) const
{
    return lib.files->view()->members;
}

sync::Gate Peer::gate_of(const SyncedLibrary& lib, const sync::MemberList& read)
{
    return gate_of(lib.files->vouches().get(), read);
}

sync::Gate Peer::gate_of(sync::Vouches* vouches, const sync::MemberList& read)
{
    const auto* list = read.now();
    if (list == nullptr) {
        throw sync::NotYet(read.unreadable());
    }
    return sync::Gate(*list, vouches);
}

void Peer::undecide(const std::string& uid)
{
    if (undecided_.try_emplace(uid, json::object()).second) {
        qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "waits to read the list of"
                                   << QString::fromStdString(uid) << "shared with"
                                   << QString::fromStdString(machine_);
        if (allowed_.contains(uid)) {
            // To the other end what was asked of it is over (``new_session``), so it is
            // here: asked for again as the library goes on.
            say_nothing(uid);
            state_[uid].said_wrote = false;
            let_go_of_asked(uid);
        }
    }
}

bool Peer::resume_undecided(const std::string& uid)
{
    const auto it = undecided_.find(uid);
    if (it == undecided_.end()) {
        return false;
    }
    auto offered = std::move(it->second);
    undecided_.erase(it);
    if (allowed_.contains(uid)) {
        // Shared already, and offered again with a join entry meanwhile (an
        // invite pasted since): let in by that one now (``admit``).
        if (offered.contains("join")) {
            (void)admit(uid, offered);
        }
        return false;
    }
    // Offered while it could not be read: taken as it came.
    take_offer(uid, offered);
    return true;
}

bool Peer::newly_listed(const SyncedLibrary& lib) const
{
    if (!ready_ || !key_ || pairing_ || allowed_.contains(lib.uid) || undecided_.contains(lib.uid)
        || offered_.contains(lib.uid)) {
        return false;
    }
    const auto read = members(lib);
    const auto* list = read.now();
    return list != nullptr && list->founded() && !list->on_list(*key_).empty()
           && listed_to_share(*list, lib.machine, *key_);
}

bool Peer::joins(const SyncedLibrary& lib, const sync::Members& list) const
{
    // Its entries, and those this computer's join saw, may be on their way.
    return std::ranges::any_of(joining_, [&](const Joining& j) { return j.library == lib.uid; })
           && (!list.founded() || list.on_list(me_.key.public_key()).empty()) && !list.turned_away(lib.machine);
}

bool Peer::allowed(const SyncedLibrary& lib, const json& offered)
{
    if (!key_) {
        return false;
    }
    if (!allowed_.contains(lib.uid)) {
        for_the_list_.erase(lib.uid);  // decided anew, by the list as it is now
    }
    const auto read = members(lib);
    if (joins(lib, read.known())) {
        return true;  // the invite named this computer's key, and TLS checked it
    }
    // Not shared anew by a list that cannot be read now: what was offered
    // waits for it, kept by this read (``resume_undecided``), though it keeps
    // no connection open.
    if (read.lost() && (may_have_lost(read) || let_in_by_join(lib, read, offered))) {
        for_the_list_.insert(lib.uid);
        return true;
    }
    if (read.now() == nullptr) {
        if (offered.empty()) {
            undecided_.try_emplace(lib.uid, json::object());
        } else {
            undecided_.insert_or_assign(lib.uid, offered);
        }
        return false;
    }
    const auto& list = *read.now();
    if (!list.founded()) {
        return false;  // only the computers this one joins through, above
    }
    if (const auto& key = key_; key && !list.on_list(*key).empty()) {
        return listed_to_share(list, lib.machine, *key);
    }
    return let_in_by_join(lib, read, offered);
}

bool Peer::let_in_by_join(const SyncedLibrary& lib, const sync::MemberList& read, const json& offered)
{
    // A computer joining by an invite: new to the library, or off its list.
    const auto entry = offered.find("join");
    const auto* left = read.but_for_lost();
    if (!key_ || left == nullptr || !left->founded() || entry == offered.end() || !entry->is_string()) {
        return false;
    }
    const auto& list = *left;
    const auto invite = sync::proved_invite(entry->get<std::string>(), lib.uid, *key_);
    if (!invite || invite->admin != list.admin || list.invites_used.contains(invite->invite.id)
        || list.invites_withdrawn.contains(invite->invite.id)) {
        return false;
    }
    if (signage_in(list, lib.machine) && !sync::holds_library(invite->invite.role)) {
        return false;
    }
    auto machine = joined_as(invite->entry);
    // Its own join, damaged here, is no reason to turn it away.
    const bool was_here = read.lacks(invite->entry);
    if (was_here && list.find(machine) == nullptr ? list.never_on.contains(machine)
                                                  : join_turned_away(list, machine, *key_)) {
        return false;
    }
    // The invite's expiry, by this computer's clock: the one letting the
    // joining computer in is the one that checks it. Not of a join that was here.
    const bool ran_out = sync::invite_expired(invite->invite);
    if (ran_out && !was_here) {
        return false;
    }
    invited_[lib.uid] = {invite->invite.id, invite->invite.role, invite->admin, std::move(machine), ran_out};
    return true;
}

bool Peer::may_have_lost(const sync::MemberList& read) const
{
    const auto* list = read.but_for_lost();
    if (!key_ || list == nullptr) {
        return false;
    }
    return !list->on_list(*key_).empty()
           || (read.had_lost(*key_)
               && std::ranges::none_of(list->members, [&](const auto& m) { return m.second.key == *key_; }));
}

bool Peer::still_allowed(const SyncedLibrary& lib, const sync::Members& list) const
{
    if (joins(lib, list)) {
        return true;
    }
    if (!key_ || !list.founded()) {
        return false;
    }
    if (!list.on_list(*key_).empty()) {
        return listed_to_share(list, lib.machine, *key_);
    }
    const auto invited = invited_.find(lib.uid);
    if (invited == invited_.end()) {
        return false;
    }
    // Signed with an admin key replaced since (a password changed), used,
    // withdrawn, or its join refused (its machine id another computer's on
    // the list counts as that): it lets no one in.
    const auto& by = invited->second;
    return !by.ran_out && by.admin == list.admin && !list.invites_used.contains(by.invite)
           && !list.invites_withdrawn.contains(by.invite) && !join_turned_away(list, by.machine, *key_);
}

bool Peer::keep_sharing(const SyncedLibrary& lib, const sync::MemberList& read)
{
    if (read.now() == nullptr) {
        // Taken back by no list but one read now: what was decided stands.
        if (read.lost()) {
            for_the_list_.insert(lib.uid);
        } else {
            undecide(lib.uid);
        }
        return true;
    }
    const auto& list = *read.now();
    auto& checked = state_[lib.uid].list_checked;
    auto now = list_said(list);
    if (checked == now) {
        for_the_list_.erase(lib.uid);
        return true;
    }
    checked = std::move(now);
    // Refused by who the list let write then: it may let them in now
    // (``library_changed`` asks for them again).
    if (auto in = lets_in(list); in != state_[lib.uid].let_in) {
        state_[lib.uid].let_in = std::move(in);
        fetches_.lift_refused(lib.uid, this, [](const std::string& name) {
            return name.starts_with("log/") || name.starts_with("admin_key/")
                   || name.starts_with(item(store_file_name(StoreFile::Snapshot), ""));
        });
    }
    if (still_allowed(lib, list)) {
        for_the_list_.erase(lib.uid);
        if (key_ && !list.on_list(*key_).empty()) {
            invited_.erase(lib.uid);  // what it may do is the list's to say now
        }
        return true;
    }
    qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "takes"
                               << QString::fromStdString(lib.uid) << "back from"
                               << QString::fromStdString(machine_);
    std::erase_if(joining_, [&](const Joining& j) { return j.library == lib.uid; });
    // It is not told that nothing more is said of it: one that left waits to hear
    // that its leave came. What it asked for before it heard is answered no more, and
    // it would ask for no entry while it waits for that: offered again, it lets go of it.
    send({{"type", "offer"}, {"library", lib.uid}, {"name", me_.computer}});
    (void)send_have(lib);
    forget_library(lib.uid);
    // What the ``have`` just sent said is here, and no more: the entry that
    // took it off the list is among them.
    const auto taking = ++take_backs_;
    listed_only_.insert_or_assign(lib.uid, ListedOnly{read, taking});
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
    if (halted()) {
        return;  // it lets go of what it asked for, as this end does
    }
    const auto& list = listed_only_.at(lib.uid).list;
    if (type == "want_entries") {
        name_entries(lib, list, message);
    } else if (type == "want") {
        check_batch(message);
        serve_members(lib, list, message);
        outbox_.pump();
    } else if (type == "have" && !seventhslide::json::bool_or(message, "nothing", false)) {
        const auto there = read_have(message).ends;
        if (std::ranges::all_of(list.ends(), [&](const auto& digest) {
                return std::ranges::find(there, digest) != there.end();
            })) {
            end_listed_only(lib.uid);
        }
    }
}

void Peer::end_listed_only(const std::string& uid)
{
    if (closed_ || listed_only_.erase(uid) == 0) {
        return;
    }
    if (allowed_.empty() && joining_.empty() && listed_only_.empty() && undecided_.empty()) {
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
    const auto read = members(lib);
    if (const auto on = read.known().on_list(*key_); !on.empty()) {
        listed_name_ = sync::fit_computer_name(on.front()->name);
    }
}

bool Peer::may_hold_admin_key(const SyncedLibrary& lib)
{
    if (!key_) {
        return false;
    }
    // Not while the list cannot be read now.
    const auto read = members(lib);
    if (read.now() == nullptr) {
        return false;
    }
    if (const auto on = read.now()->on_list(*key_); !on.empty()) {
        // Under any of its machine ids there.
        return std::ranges::any_of(on, [](const sync::Member* member) { return member->has_admin_key(); });
    }
    // Joining as an editor, which holds one from the start.
    const auto invited = invited_.find(lib.uid);
    return invited != invited_.end() && sync::edits(invited->second.role);
}

std::string Peer::machine_in(const std::string& uid) const
{
    const auto* lib = library(uid);
    if (lib == nullptr || !key_) {
        return {};
    }
    // Its name there, as the list is known (``sync::MemberList``).
    const auto read = members(*lib);
    const auto& list = read.known();
    const auto on = list.on_list(*key_);
    if (on.empty()) {
        return {};
    }
    const auto latest = std::ranges::find_if(on, [&](const sync::Member* m) { return !list.earlier_entry(*m); });
    return (latest != on.end() ? *latest : on.front())->machine;
}

std::optional<sync::Role> Peer::role_there(const SyncedLibrary& lib) const
{
    if (!key_) {
        return std::nullopt;
    }
    // What kind of connection this is goes by the list as last read: a role
    // changes only by an entry, and none is taken while it cannot be read.
    const auto read = members(lib);
    const auto& list = read.known();
    if (const auto on = list.on_list(*key_); !on.empty()) {
        // As its latest entry there says, where it joined again.
        const auto latest = std::ranges::find_if(on, [&](const sync::Member* m) { return !list.earlier_entry(*m); });
        return (latest != on.end() ? *latest : on.front())->role;
    }
    // Not on the list: as the invite it joins by says.
    const auto invited = invited_.find(lib.uid);
    return invited != invited_.end() ? std::optional(invited->second.role) : std::nullopt;
}

std::optional<sync::Role> Peer::role_here(const SyncedLibrary& lib) const
{
    // As ``role_there``.
    const auto read = members(lib);
    if (const auto* me = read.known().find(lib.machine)) {
        return me->role;
    }
    for (const auto& j : joining_) {
        if (j.library == lib.uid) {
            try {
                return sync::join_entry_invite(j.entry).invite.role;
            } catch (const std::exception&) {
                return std::nullopt;
            }
        }
    }
    return std::nullopt;
}

bool Peer::list_only(const SyncedLibrary& lib) const
{
    return with_signage(lib) || for_what_is_lost(lib);
}

bool Peer::for_what_is_lost(const SyncedLibrary& lib) const
{
    return for_the_list_.contains(lib.uid) || members(lib).lost();
}

bool Peer::with_signage(const SyncedLibrary& lib) const
{
    const auto holds = [](const std::optional<sync::Role>& role) {
        return !role || sync::holds_library(*role);
    };
    return !holds(role_there(lib)) || !holds(role_here(lib));
}

void Peer::library_added(const std::string& uid)
{
    while_open([&] {
        const auto* lib = library(uid);
        if (!ready_ || closed_ || lib == nullptr) {
            return;
        }
        if (!allowed(*lib, json::object())) {
            return;  // or once its list can be read here (``resume_undecided``)
        }
        allowed_.insert(uid);
        listed_only_.erase(uid);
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
        (void)send_have(*lib);
        emit library_shared(uid);
    });
}

void Peer::library_removed(const std::string& uid)
{
    if (allowed_.contains(uid)) {
        while_open([&] { say_nothing(uid); });
    }
    forget_library(uid);
}

void Peer::forget_library(const std::string& uid)
{
    if (!closed_) {
        contained([&] {
            edition_failed(uid, QStringLiteral("The library is shared with that computer no longer."));
        });
    }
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
    undecided_.erase(uid);
    for_the_list_.erase(uid);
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
    signage_.erase(uid);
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
        if (lib == nullptr || closed_ || offered_.contains(j.library) || !allowed(*lib, json::object())) {
            continue;
        }
        offered_.insert(j.library);
        // Offered again: what each asked of the other for it is over, at
        // both ends (``take_offer``).
        new_session(j.library);
        const json offer{{"type", "offer"}, {"library", j.library}, {"name", me_.computer}, {"join", j.entry}};
        allowed_.insert(j.library);
        send(offer);
        (void)send_have(*lib);
    }
}

void Peer::take_hello(const json& message)
{
    if (ready_ || !other_protocol_.isEmpty()) {
        malformed("a second hello");
    }
    // What it runs, before anything that may differ between versions.
    if (const auto app = message.find("app"); app != message.end() && app->is_string()
                                              && app->get_ref<const std::string&>().size() <= k_longest_version) {
        app_ = app->get<std::string>();
    }
    const auto version = number_of(message, "version");
    if (version != k_protocol_version) {
        const auto runs = app_.empty() ? QString() : QStringLiteral(" (%1)").arg(QString::fromStdString(app_));
        other_protocol_ = version > k_protocol_version
                              ? QStringLiteral("The other computer runs a newer SeventhSlide%1. Update this "
                                               "one to sync with it.")
                                    .arg(runs)
                              : QStringLiteral("The other computer runs an earlier SeventhSlide%1. Update "
                                               "it to sync with this one.")
                                    .arg(runs);
        // The opening's last part, an ``update_now``, may follow the hello:
        // closed once anything more comes, or in a moment.
        QTimer::singleShot(shared_.opening_grace_ms, this, &Peer::close_after_opening);
        return;
    }
    machine_ = text_of(message, "machine");
    if (!sync::is_machine_id(machine_)) {
        malformed("a machine id that is not one");
    }
    if (const auto name = message.find("name"); name != message.end() && name->is_string()) {
        name_ = sync::fit_computer_name(name->get_ref<const std::string&>());
    }
    replaces_ = replaces_ || seventhslide::json::bool_or(message, "replaces", false);
    // To pair: let in only while this machine waits to be paired; a pairing
    // connection made from here is ready once it hears back.
    if (seventhslide::json::bool_or(message, "pair", false)) {
        if (!shared_.pairs || !shared_.pairs()) {
            close(QStringLiteral("This signage machine is linked to a library already, or pairs with no computer "
                                 "now"));
            return;
        }
        pairing_ = true;
    }
    if (pairing_) {
        ready_ = true;
        emit opening_read();
        emit pairing_ready();
        return;
    }
    auto unnamed = offered_;
    for (const auto& offered : list_of(message, "libraries")) {
        if (!offered.is_object() || !offered.contains("library") || !offered["library"].is_string()) {
            continue;
        }
        const auto uid = offered["library"].get<std::string>();
        unnamed.erase(uid);
        admit(uid, offered);
    }
    for (const auto& uid : unnamed) {
        emit left_out(uid);
    }
    if (allowed_.empty() && joining_.empty()) {
        // This end's hello goes before the close: by it the other end knows it is left out.
        close(QStringLiteral("The other computer shares no library with this one"), true);
        return;
    }
    ready_ = true;
    emit opening_read();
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
        (void)send_have(*library(uid));
        if (shared_.share_address) {
            ask_introductions(uid);
        }
    }
    // A library joined here after the hello went: offered now.
    offer_joining();
    share_signage_status();
}

void Peer::send_pairing(const json& message)
{
    if (ready_ && !closed_ && !failing_ && pairing_) {
        contained([&] { send(message); });
    }
}

void Peer::close_after_opening()
{
    if (closed_) {
        return;
    }
    emit opening_read();
    // The other end reads this one's opening too: it goes before the close.
    close(other_protocol_, true);
}

void Peer::take_update_now(const json& message)
{
    if (!ready_ && other_protocol_.isEmpty()) {
        malformed("spoke before saying hello");
    }
    auto version = text_of(message, "version");
    if (version.empty() || version.size() > k_longest_version) {
        malformed("a version that is not one");
    }
    update_now_ = std::move(version);
    emit update_asked(update_now_);
    if (!other_protocol_.isEmpty()) {
        close_after_opening();
    }
}

void Peer::send_update_now(const std::string& version)
{
    if (!ready_ || closed_ || failing_ || pairing_) {
        return;
    }
    contained([&] { send({{"type", "update_now"}, {"version", version}}); });
}

void Peer::send_machine_name(const std::string& library, const std::string& name)
{
    if (!ready_ || closed_ || failing_ || !allowed_.contains(library)) {
        return;
    }
    contained([&] { send({{"type", "machine_name"}, {"library", library}, {"name", name}}); });
}

void Peer::send_update_settings(const std::string& library, const update::UpdateSettings& settings)
{
    if (!ready_ || closed_ || failing_ || !allowed_.contains(library)) {
        return;
    }
    contained([&] { send({{"type", "update_settings"}, {"library", library}, {"settings", settings.to_json()}}); });
}

void Peer::send_check_updates(const std::string& library)
{
    if (!ready_ || closed_ || failing_ || !allowed_.contains(library)) {
        return;
    }
    contained([&] { send({{"type", "check_updates"}, {"library", library}}); });
}

bool Peer::may_set_up(const SyncedLibrary& lib) const
{
    // Not by a list that cannot be read now (``sync::MemberList``).
    if (members(lib).now() == nullptr) {
        return false;
    }
    const auto here = role_here(lib);
    const auto there = role_there(lib);
    return here && !sync::holds_library(*here) && there && sync::edits(*there);
}

void Peer::take_machine_name(const SyncedLibrary& lib, const json& m)
{
    const auto name = text_of(m, "name");
    if (!sync::is_computer_name(name)) {
        malformed("a name a computer may not go by");
    }
    // As ``take_update_settings``.
    if (members(lib).now() == nullptr) {
        signage_[lib.uid].held_name = m;
        undecide(lib.uid);
        return;
    }
    if (const auto st = signage_.find(lib.uid); st != signage_.end()) {
        st->second.held_name.reset();
    }
    if (may_set_up(lib)) {
        emit name_set(lib.uid, name);
    }
}

void Peer::take_update_settings(const SyncedLibrary& lib, const json& m)
{
    const auto settings = update::UpdateSettings::from_json(m.value("settings", json()));
    if (!settings) {
        malformed("update settings that are not any");
    }
    // Whose they are is not known while the list cannot be read: the newest
    // is held, and taken once it can.
    if (members(lib).now() == nullptr) {
        signage_[lib.uid].held_settings = m;
        undecide(lib.uid);
        return;
    }
    // Settings taken now are newer than any still held.
    if (const auto st = signage_.find(lib.uid); st != signage_.end()) {
        st->second.held_settings.reset();
    }
    if (may_set_up(lib)) {
        emit update_settings_set(lib.uid, *settings);
    }
}

void Peer::take_check_updates(const SyncedLibrary& lib, const json&)
{
    // As ``take_update_settings``.
    if (members(lib).now() == nullptr) {
        signage_[lib.uid].held_check = true;
        undecide(lib.uid);
        return;
    }
    if (may_set_up(lib)) {
        emit update_check_asked(lib.uid);
    }
}

void Peer::read_held_setup(const std::string& library)
{
    const auto st = signage_.find(library);
    const auto* lib = this->library(library);
    if (st == signage_.end() || lib == nullptr || closed_) {
        return;
    }
    if (auto held = std::exchange(st->second.held_name, std::nullopt)) {
        take_machine_name(*lib, *held);
    }
    if (auto held = std::exchange(st->second.held_settings, std::nullopt)) {
        take_update_settings(*lib, *held);
    }
    if (std::exchange(st->second.held_check, false)) {
        take_check_updates(*lib, json::object());
    }
}

void Peer::share_signage_status()
{
    if (!ready_ || closed_ || failing_ || !shared_.signage_status) {
        return;
    }
    contained([&] {
        for (const auto& uid : allowed_) {
            const auto* lib = library(uid);
            const auto here = lib != nullptr ? role_here(*lib) : std::nullopt;
            if (!here || sync::holds_library(*here) || for_what_is_lost(*lib)) {
                continue;
            }
            auto status = shared_.signage_status(uid);
            if (!status) {
                continue;
            }
            auto& told = signage_[uid].told_status;
            if (told == *status) {
                continue;
            }
            told = *status;
            send({{"type", "signage_status"}, {"library", uid}, {"status", std::move(*status)}});
        }
    });
}

void Peer::pass_on_status(const std::string& library, const SignageStatus& status)
{
    if (!ready_ || closed_ || failing_ || !allowed_.contains(library)) {
        return;
    }
    contained([&] {
        if (!holds_both(library) || for_what_is_lost(*this->library(library))) {
            return;
        }
        auto& passed = signage_[library].passed_status[status.machine];
        if (passed >= status.n) {
            return;
        }
        passed = status.n;
        send({{"type", "signage_status"}, {"library", library}, {"status", status.sealed}, {"relayed", true}});
    });
}

void Peer::take_signage_status(const SyncedLibrary& lib, const json& m)
{
    const auto text = text_of(m, "status");
    if (text.size() > k_largest_status) {
        return;
    }
    const bool direct = !seventhslide::json::bool_or(m, "relayed", false);
    // From the machine itself, or passed on by a computer that holds the
    // library.
    const auto there = role_there(lib);
    if (!there || sync::holds_library(*there) != !direct) {
        return;
    }
    SignageStatus status;
    try {
        const auto envelope = sync::unseal(text, "A signage machine's status");
        const auto* key = envelope.signed_as(sync::k_signed_as_computer);
        const auto& body = envelope.body;
        if (key == nullptr || !body.is_object() || body.value("library", std::string()) != lib.uid
            || !body.contains("n") || !body["n"].is_number_integer() || !body.contains("status")
            || !body["status"].is_object()) {
            return;
        }
        status.machine = body.value("machine", std::string());
        status.n = body["n"].get<std::int64_t>();
        status.at = number_of(body, "at");
        status.status = body["status"];
        status.sealed = text;
        // The machine it names, as this computer's list has it: a signage
        // machine, whose key sealed it; and, from it directly, the other end.
        if (!sync::is_machine_id(status.machine)) {
            return;
        }
        // Not by a list that cannot be read now: held, and read again once
        // it can (``undecided_``).
        const auto read = members(lib);
        if (read.now() == nullptr) {
            hold_unlisted_status(lib.uid, status.machine, status.n, m);
            undecide(lib.uid);
            return;
        }
        const auto* machine = read.now()->find(status.machine);
        if (machine == nullptr) {
            hold_unlisted_status(lib.uid, status.machine, status.n, m);
            return;
        }
        if (machine->removed || sync::holds_library(machine->role) || machine->key != *key
            || (direct && (!key_ || *key_ != *key))) {
            return;
        }
    } catch (const std::exception& ex) {
        qCDebug(lc_link).noquote() << "A signage machine's status could not be read:" << ex.what();
        return;
    }
    emit signage_status(lib.uid, status, direct);
}

void Peer::hold_unlisted_status(const std::string& library, const std::string& machine, std::int64_t n,
                                const json& m)
{
    auto& held = signage_[library].unlisted_statuses;
    const auto it = held.find(machine);
    if (it == held.end()) {
        if (held.size() < k_unlisted_statuses) {
            held.emplace(machine, std::pair(n, m));
        }
    } else if (it->second.first < n) {
        it->second = {n, m};  // only the newest is worth reading again
    }
}

void Peer::read_unlisted_statuses(const std::string& library)
{
    const auto st = signage_.find(library);
    const auto* lib = this->library(library);
    if (st == signage_.end() || lib == nullptr || closed_) {
        return;
    }
    // One still not named is held again.
    const auto held = std::exchange(st->second.unlisted_statuses, {});
    for (const auto& [machine, status] : held) {
        take_signage_status(*lib, status.second);
    }
}

void Peer::take_offer(const std::string& uid, const json& message)
{
    // The other end syncs ``uid`` now (again): what either asked of the
    // other for it before is over, whatever is decided. Share it if it may,
    // and say what is here. Whether it may waits for a list here that cannot
    // be read now (``allowed``, ``resume_undecided``).
    new_session(uid);
    if (!admit(uid, message)) {
        say_nothing(uid);
        return;
    }
    if (const auto name = message.find("name"); name != message.end() && name->is_string()) {
        name_ = sync::fit_computer_name(name->get_ref<const std::string&>());
    }
    if (offered_.insert(uid).second) {
        send({{"type", "offer"}, {"library", uid}, {"name", me_.computer}});
    }
    (void)send_have(*library(uid));
    if (shared_.share_address) {
        ask_introductions(uid);
    }
    // It may have forgotten: told again at the next look (``told_coming``
    // and ``told_met`` by ``new_session``).
    auto& signage = signage_[uid];
    signage.offered.reset();
    signage.told_status.clear();
    signage.passed_status.clear();
    share_signage_status();
    emit library_shared(uid);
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
    while_open([this] {
        for (const auto& uid : allowed_) {
            ask_introductions(uid);
        }
    });
}

}  // namespace seventhslide::link
