#include "seventhslide/link/sync_node.hpp"

#include "seventhslide/link/off_thread.hpp"
#include "seventhslide/link/peer.hpp"
#include "seventhslide/library/library.hpp"
#include "seventhslide/model/signage_machine.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/now_utc.hpp"
#include "seventhslide/sync/shared_log.hpp"
#include "seventhslide/sync/sync_store.hpp"
#include "seventhslide/util/atomic_file.hpp"
#include "seventhslide/util/error_text.hpp"
#include "seventhslide/util/read_file.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/version.hpp"

#include <QDateTime>
#include <QLoggingCategory>
#include <QNetworkInterface>
#include <QRegularExpression>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace seventhslide::link {
namespace {

Q_LOGGING_CATEGORY(lc_node, "seventhslide.sync", QtInfoMsg)

using nlohmann::json;

constexpr std::string_view k_addresses_filename = "sync_addresses.json";
constexpr std::string_view k_heard_filename = "sync_heard.json";
constexpr std::string_view k_status_filename = "signage_status.json";
/// How far ahead of the last one used the numbers of statuses are kept as
/// used, so the file is written at most so often.
constexpr std::int64_t k_status_numbers_kept = 60'000;

QString q(const std::string& s)
{
    return QString::fromStdString(s);
}

/// How often the disk is looked at.
constexpr int k_disk_check_ms = 10 * 60 * 1000;

/// Whether ``a`` and ``b`` are the same addresses, in whatever order: the
/// order they are found in says nothing.
bool same_addresses(const std::vector<std::string>& a, const std::vector<std::string>& b)
{
    return std::set<std::string>(a.begin(), a.end()) == std::set<std::string>(b.begin(), b.end());
}

/// Whether ``list``, founded, has ``machine`` as a computer with another key
/// than ``key``. One it does not have yet (a join or a move still on its way)
/// is none.
bool another_computers(const sync::Members& list, const std::string& machine, const crypto::PublicKey& key)
{
    const auto* member = list.founded() ? list.find(machine) : nullptr;
    return member != nullptr && member->key != key;
}

/// Whether the member list in ``root``, library ``uid``'s folder, is there and
/// not founded yet: it has this computer's join at most.
bool still_unfounded(sync::SyncStore& store, const std::string& uid, const std::filesystem::path& root)
{
    try {
        const auto read = sync::member_list(store, uid);
        // A folder deleted reads as an empty list.
        return read.now() != nullptr && !read.now()->founded()
               && std::filesystem::is_directory(library::sync_root(root));
    } catch (const std::exception&) {
        return false;
    }
}

/// ``end`` as ``status`` names it.
const char* end_name(sync::Outcome::End end)
{
    using End = sync::Outcome::End;
    switch (end) {
    case End::Synced:
        return "synced";
    case End::Arriving:
        return "arriving";
    case End::Removed:
        return "removed";
    case End::WaitsForMove:
        return "waits_for_move";
    case End::WaitsForFiles:
        return "waits_for_files";
    case End::Interrupted:
        return "interrupted";
    case End::ListUnreadable:
        return "list_unreadable";
    case End::PutBack:
        return "put_back";
    case End::NotEmpty:
        return "not_empty";
    case End::TooLarge:
        return "too_large";
    case End::Failed:
        break;
    }
    return "failed";
}

/// Whether ``listen`` stands for all of the computer's addresses, not one.
bool on_every_network(const QHostAddress& listen)
{
    return listen == QHostAddress::Any || listen == QHostAddress::AnyIPv4 || listen == QHostAddress::AnyIPv6;
}

/// ``me``, going by its name as a computer may (``sync::fit_computer_name``).
sync::Identity named_fit(sync::Identity me)
{
    me.computer = sync::fit_computer_name(me.computer);
    return me;
}

}  // namespace

bool disk_nearly_full(std::int64_t free, std::int64_t total)
{
    return free >= 0 && total > 0 && (free < total / 20 || free < 2'000'000'000);
}

std::string address_with_port(const std::string& address, std::uint16_t port)
{
    std::string out;
    if (sync::parse_address(address)) {
        out = address;
    } else if (address.starts_with('[')) {
        out = address + ":" + std::to_string(port);  // an IPv6 address in brackets
    } else if (address.find(':') != std::string::npos) {
        out = "[" + address + "]:" + std::to_string(port);  // an IPv6 address
    } else {
        out = address + ":" + std::to_string(port);
    }
    const auto at = sync::parse_address(out);
    if (!at || std::ranges::any_of(at->host, util::is_space)
        || (out.starts_with('[') && QHostAddress(QString::fromStdString(at->host)).protocol() != QAbstractSocket::IPv6Protocol)) {
        return {};
    }
    return out;
}

bool ipv6_to_give(const QNetworkAddressEntry& entry)
{
    const auto& ip = entry.ip();
    return ip.protocol() == QAbstractSocket::IPv6Protocol && ip.isGlobal() && !ip.isUniqueLocalUnicast()
           && entry.dnsEligibility() != QNetworkAddressEntry::DnsIneligible
           && !(entry.isLifetimeKnown() && entry.preferredLifetime().hasExpired());
}

SyncNode::SyncNode(sync::Identity me, Options options, QObject* parent)
    : QObject(parent), options_(std::move(options)),
      link_(std::make_unique<Link>(named_fit(std::move(me)))),
      turns_(std::make_shared<SyncTurns>(options_.syncs_at_once))
{
    log_pool_.setMaxThreadCount(1);
    if (!options_.signage) {
        auto_sender_ = std::make_unique<AutoSender>(*this, options_.auto_send);
        connect(this, &SyncNode::sends_changed, auto_sender_.get(), &AutoSender::changed);
    }
    if (options_.signage && !options_.editions.empty()) {
        editions_in_ = std::make_unique<EditionsIn>(options_.editions);
        connect(editions_in_.get(), &EditionsIn::arrived, this, &SyncNode::edition_arrived);
        connect(editions_in_.get(), &EditionsIn::stopped, this, &SyncNode::stop_asked);
        connect(editions_in_.get(), &EditionsIn::progressed, this, &SyncNode::changed);
    }
    link_->set_upload_cap(upload_cap_bytes(options_.upload_cap_kbit));
    link_->set_share_address(options_.share_address);
    // Without a port it may use, a host that cannot go on says so itself
    // (``listening``); one that may, goes on reaching out.
    if (options_.network && !link_->listen(options_.listen, options_.port) && options_.any_port_when_taken
        && !link_->listen(options_.listen, 0)) {
        qCWarning(lc_node).noquote() << "Cannot take connections on port" << options_.port
                                     << ": the others reach this computer only when it reaches them";
    }

    connect(link_.get(), &Link::store_changed, this, [this](const std::string& uid) {
        if (auto* lib = library(uid)) {
            lib->schedule_sync();
        }
        emit changed();
    });
    connect(link_.get(), &Link::files_coming, this, [this](const std::string& uid) {
        if (auto* lib = library(uid)) {
            lib->files_coming();
        }
    });
    connect(link_.get(), &Link::heard_from, this, [this](const std::string& uid) {
        if (auto* lib = library(uid)) {
            lib->heard_from();
        }
        emit changed();
    });
    connect(link_.get(), &Link::log_stored, this, [this](const std::string& uid) { emit log_changed(uid); });
    connect(link_.get(), &Link::media_stored, this, [this](const std::string& uid, const std::string& path) {
        if (auto* lib = library(uid)) {
            lib->media_arrived(path);
        }
        // A program may have waited for it to be sent.
        if (auto_sender_) {
            auto_sender_->changed(uid);
        }
        emit changed();
    });
    connect(link_.get(), &Link::progress, this,
            [this](const std::string& uid, const std::string& member,
                   const std::map<std::string, std::int64_t>& applied) {
                if (auto* lib = library(uid)) {
                    lib->heard_progress(member, applied);
                }
            });
    connect(link_.get(), &Link::peer_ready, this, [this](Peer* peer) {
        qCInfo(lc_node).noquote()
            << QStringLiteral("%1 connected, for %2 library(ies)").arg(q(peer->name())).arg(peer->libraries().size());
        heard(*peer);
        follow_editions(*peer);
        // What is heard of each machine of a library both hold, passed on.
        for (const auto& [uid, machines] : found_) {
            pass_on_statuses(*peer, uid);
        }
        connect(peer, &Peer::library_shared, this, [this, peer](const std::string& uid) {
            if (const auto* lib = library(uid)) {
                std::set<std::string> machines;
                for (const auto& [machine, sent] : lib->sends()) {
                    machines.insert(machine);
                }
                offer_sends(*peer, uid, machines);
                pass_on_statuses(*peer, uid);
            }
        });
        emit changed();
    });
    connect(link_.get(), &Link::signage_status, this,
            [this](Peer* peer, const std::string& uid, const SignageStatus& status, bool direct) {
                machine_heard(*peer, uid, status, direct);
            });
    connect(link_.get(), &Link::opening_read, this, [this](Peer* peer) {
        if (peer->other_protocol()) {
            hear_other_protocol(*peer);
        }
    });
    link_->shared().update_now = [this](const Peer& peer) -> std::optional<std::string> {
        const auto to = peer.key() ? tell_to_update_.find(peer.key()->fingerprint()) : tell_to_update_.end();
        if (to == tell_to_update_.end()) {
            return std::nullopt;
        }
        to->second = &peer;
        return std::string(version_string());
    };
    connect(link_.get(), &Link::peer_closed, this, [this](Peer* peer, const QString& why) {
        if (auto_sender_) {
            auto_sender_->connections_changed();
        }
        // Connected here no more: what was heard of it stays.
        for (auto& [uid, machines] : found_) {
            bool gone = false;
            for (auto& [machine, found] : machines) {
                if (found.over == peer) {
                    found.over = nullptr;
                    found.machine.connected = false;
                    gone = true;
                }
            }
            if (gone) {
                emit machines_changed(uid);
            }
        }
        if (peer->ready()) {
            heard(*peer);
            qCInfo(lc_node).noquote() << QStringLiteral("%1 disconnected: %2").arg(q(peer->name()), why);
        } else {
            qCInfo(lc_node).noquote() << "A connection closed before it was let in:" << why;
        }
        emit changed();
    });
    connect(link_.get(), &Link::refused, this,
            [](const QString& why) { qCInfo(lc_node).noquote() << "Refused:" << why; });
    connect(link_.get(), &Link::not_yet, this,
            [](const QString& why) { qCDebug(lc_node).noquote() << "Not taken yet:" << why; });
    connect(link_.get(), &Link::troubled, this, [this](const std::string& library, const QString& why) {
        qCWarning(lc_node).noquote()
            << QStringLiteral("This computer could not keep what came for %1: %2").arg(q(library), why);
        emit changed();
    });
    connect(link_.get(), &Link::keeps_again, this, [this](const std::string&) { emit changed(); });
    connect(link_.get(), &Link::not_there, this, [this](const std::string&) { emit changed(); });
    // What is sending is told by what is going: once a file has gone, that
    // changes, though nothing comes back to say so.
    connect(link_.get(), &Link::media_gone, this, [this](const std::string&) { emit changed(); });

    load_heard();
    // Nothing is heard without announcing, so nothing is waited for.
    auto reach_options = options_.reach_options;
    if (!options_.discovery) {
        reach_options.startup_wait_ms = 0;
    }
    reach_ = std::make_unique<Reach>(*link_, options_.data / k_addresses_filename, reach_options);
    // Announced only where it can be connected to.
    if (options_.network && options_.discovery && listening()) {
        discovery_ = std::make_unique<Discovery>(identity().key.public_key().fingerprint(), port(),
                                                 options_.discovery_options);
        connect(discovery_.get(), &Discovery::heard, reach_.get(), &Reach::heard);
        if (!discovery_->start()) {
            qCWarning(lc_node).noquote() << "This computer will not hear the other SeventhSlides on "
                                            "the network; they reach it by its address.";
        }
    }
    if (options_.network) {
        reach_->start();
    }
    connect(&sync_now_watch_, &QTimer::timeout, this, &SyncNode::watch_sync_now);
    sync_now_watch_.setInterval(250);
    follow_pause();
    for (const auto& bad : unusable_addresses()) {
        qCWarning(lc_node).noquote() << QStringLiteral("\"%1\" is not an address, so it is not said.").arg(q(bad));
    }
    disk_check_.setInterval(k_disk_check_ms);
    connect(&disk_check_, &QTimer::timeout, this, &SyncNode::watch_disk);
    disk_check_.start();
    watch_disk();
}

SyncNode::~SyncNode()
{
    discovery_.reset();
    reach_.reset();
    // Whoever is connected was heard from until now.
    for (const auto* peer : link_->peers()) {
        if (peer->ready()) {
            heard(*peer);
        }
    }
    // Each stops at once, rather than one after the other.
    for (const auto& [uid, held] : held_) {
        held.sync->stop();
    }
    // Off the link before the libraries whose stores it reads go.
    for (const auto& [uid, held] : held_) {
        link_->remove_library(uid);
    }
    held_.clear();
}

TypedAddresses read_typed_addresses(std::string_view text)
{
    TypedAddresses out;
    const auto s = QString::fromUtf8(text);
    for (const auto& part : s.split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts)) {
        const auto address = part.toStdString();
        if (address_with_port(address, k_usual_port).empty()) {
            out.not_an_address = address;
            return out;
        }
        out.addresses.push_back(address);
    }
    out.too_many = out.addresses.size() > sync::k_most_addresses;
    return out;
}

AddressesFor read_addresses_for(const std::vector<std::string>& typed, const std::vector<std::string>& its_own)
{
    AddressesFor out;
    for (const auto& t : typed) {
        const auto trimmed = QString::fromStdString(t).trimmed().toStdString();
        if (trimmed.empty()) {
            continue;
        }
        auto address = address_with_port(trimmed, k_usual_port);
        if (address.empty()) {
            out.not_an_address = trimmed;
            return out;
        }
        if (std::ranges::find(its_own, address) != its_own.end()) {
            out.its_own = trimmed;
            return out;
        }
        if (std::ranges::find(out.addresses, address) == out.addresses.end()) {
            out.addresses.push_back(std::move(address));
        }
    }
    out.too_many = out.addresses.size() > sync::k_most_addresses;
    return out;
}

std::vector<std::string> SyncNode::addresses() const
{
    const auto port = std::to_string(this->port());
    const auto set_to = options_.port != 0 ? options_.port : this->port();
    std::vector<std::string> out;
    for (const auto& a : options_.addresses) {
        // Without a port of its own, only one that gives its own.
        auto address = listening() || sync::parse_address(a) ? address_with_port(a, set_to) : std::string();
        if (!address.empty()) {
            out.push_back(std::move(address));
        }
    }
    // Found only when none were given: never in place of what was typed.
    if (options_.addresses.empty() && listening() && !on_every_network(options_.listen)) {
        // At that one address, and at no other it has.
        if (auto only = address_with_port(options_.listen.toString().toStdString(), this->port()); !only.empty()) {
            out.push_back(std::move(only));
        }
    } else if (options_.addresses.empty() && listening()) {
        // On the church network, at least.
        for (const auto& address : QNetworkInterface::allAddresses()) {
            if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback()
                && !address.isLinkLocal()) {
                out.push_back(address.toString().toStdString() + ":" + port);
            }
        }
        // Reached from anywhere a firewall lets it, with no port forwarded.
        for (const auto& iface : QNetworkInterface::allInterfaces()) {
            if (!iface.flags().testFlag(QNetworkInterface::IsUp)) {
                continue;
            }
            for (const auto& entry : iface.addressEntries()) {
                if (ipv6_to_give(entry)) {
                    out.push_back("[" + entry.ip().toString().toStdString() + "]:" + port);
                }
            }
        }
    }
    // As many as the member list takes (a computer with many virtual
    // networks has more).
    if (out.size() > sync::k_most_addresses) {
        out.resize(sync::k_most_addresses);
    }
    return out;
}

std::vector<std::string> SyncNode::typed_addresses(const sync::Member& computer) const
{
    auto typed = reach_->typed_addresses(computer.key.fingerprint());
    std::erase_if(typed, [&](const std::string& a) {
        return std::ranges::find(computer.addresses, a) != computer.addresses.end();
    });
    return typed;
}

std::vector<std::string> SyncNode::unusable_addresses() const
{
    std::vector<std::string> out;
    for (const auto& a : options_.addresses) {
        if (address_with_port(a, k_usual_port).empty()) {
            out.push_back(a);
        }
    }
    return out;
}

std::vector<std::string> SyncNode::published_addresses() const
{
    if (options_.addresses.empty() && !options_.publish_found_addresses) {
        return {};
    }
    return addresses();
}

void SyncNode::set_addresses(std::vector<std::string> addresses)
{
    options_.addresses = std::move(addresses);
    for (const auto& uid : library_uids()) {
        follow_self(uid);
    }
}

void SyncNode::set_computer_name(std::string name)
{
    name = sync::fit_computer_name(name);
    link_->set_computer_name(name);
    for (auto& [uid, held] : held_) {
        held.sync->set_computer_name(name);
    }
    for (const auto& uid : library_uids()) {
        follow_self(uid);
    }
}

void SyncNode::set_computer_picture(sync::Picture picture)
{
    options_.picture = std::move(picture);
    for (const auto& uid : library_uids()) {
        follow_self(uid);
    }
}

void SyncNode::set_signage_status(std::function<std::optional<nlohmann::json>(const std::string& library)> status)
{
    // Sealed once each time it changes, numbered after the one before (and
    // after any said before this computer started, by its clock), so every
    // computer passing it on knows the newest.
    link_->shared().signage_status = [this, status = std::move(status)](const std::string& uid)
        -> std::optional<std::string> {
        auto now = status(uid);
        const auto* lib = library(uid);
        if (!now || lib == nullptr) {
            return std::nullopt;
        }
        auto& told = told_status_[uid];
        if (told.sealed.empty() || told.status != *now || told.machine != lib->machine()) {
            told.status = std::move(*now);
            told.n = next_status_number();
            told.at = QDateTime::currentMSecsSinceEpoch();
            told.machine = lib->machine();
            told.sealed = sync::seal({{"library", uid},
                                      {"machine", told.machine},
                                      {"n", told.n},
                                      {"at", told.at},
                                      {"status", told.status}},
                                     {{sync::k_signed_as_computer, &identity().key}});
        }
        return told.sealed;
    };
    link_->share_signage_status();
}

std::int64_t SyncNode::next_status_number()
{
    const auto file = options_.data / k_status_filename;
    if (status_from_ == 0) {
        const auto text = util::read_file(file);
        const auto j = text ? json::parse(*text, nullptr, /*allow_exceptions=*/false) : json();
        const auto n = j.is_object() ? j.find("n") : j.end();
        status_from_ = n != j.end() && n->is_number_integer() ? n->get<std::int64_t>() : 1;
        status_kept_ = status_from_ - 1;
    }
    const auto n = std::max<std::int64_t>(QDateTime::currentMSecsSinceEpoch(), status_from_);
    status_from_ = n + 1;
    if (n > status_kept_) {
        status_kept_ = n + k_status_numbers_kept;
        if (!util::write_file_atomically(file, json{{"n", status_kept_ + 1}}.dump())) {
            qCWarning(lc_node).noquote() << "The number of its status could not be kept in" << q(file.string());
        }
    }
    return n;
}

void SyncNode::pass_on_statuses(Peer& peer, const std::string& uid)
{
    if (const auto it = found_.find(uid); it != found_.end()) {
        for (const auto& [machine, found] : it->second) {
            if (!found.status.sealed.empty()) {
                peer.pass_on_status(uid, found.status);
            }
        }
    }
}

void SyncNode::signage_status_changed()
{
    link_->share_signage_status();
}

std::map<std::string, SyncNode::FoundMachine> SyncNode::found_machines(const std::string& uid) const
{
    std::map<std::string, FoundMachine> out;
    if (const auto it = found_.find(uid); it != found_.end()) {
        for (const auto& [machine, found] : it->second) {
            out.emplace(machine, found.machine);
        }
    }
    return out;
}

void SyncNode::machine_heard(Peer& peer, const std::string& uid, const SignageStatus& status, bool direct)
{
    auto* lib = library(uid);
    if (lib == nullptr) {
        return;
    }
    const auto now = sync::now_utc();
    auto& found = found_[uid][status.machine];
    if (found.status.n > status.n || (found.status.n == status.n && (!direct || found.over == &peer))) {
        return;  // an older one, or this one again
    }
    const bool news = found.status.n != status.n;
    found.status = status;
    if (direct) {
        found.over = &peer;
        if (peer.key()) {
            tell_to_update_.erase(peer.key()->fingerprint());
        }
    }
    found.machine = {status.machine, status.status, now, direct ? std::string() : peer.name(), found.over != nullptr,
                     false};
    // What it has, written by a computer that edits the library: one whose
    // writes count.
    if (news) {
        try {
            const auto view = lib->files().view();
            const auto& list = view->members_now();
            if (const auto* me = list.find(lib->machine()); me != nullptr && !me->removed && sync::edits(me->role)) {
                lib->record_machine(model::SignageMachine::from_status(status.machine, status.status, now));
            }
        } catch (const std::exception& ex) {
            qCWarning(lc_node).noquote() << "What a signage machine has was not kept:" << ex.what();
        }
        // Passed on to the others connected that hold the library.
        for (auto* other : link_->peers()) {
            if (other != &peer) {
                other->pass_on_status(uid, status);
            }
        }
    }
    emit machines_changed(uid);
    // Its newest Send, should the library have one now it had not then.
    if (direct) {
        offer_sends(peer, uid, {status.machine});
    }
    emit changed();
}

void SyncNode::hear_other_protocol(const Peer& peer)
{
    if (!peer.key() || peer.app().empty()) {
        return;
    }
    // Told in this opening: it is the one telling.
    if (const auto told = tell_to_update_.find(peer.key()->fingerprint());
        told != tell_to_update_.end() && told->second == &peer && reach_->close_by(peer)) {
        tell_to_update_.erase(told);
    }
    for (const auto& [uid, held] : held_) {
        bool news = false;
        try {
            const auto view = held.sync->files().view();
            for (const auto* m : view->members_now().on_list(*peer.key())) {
                if (sync::holds_library(m->role)) {
                    continue;
                }
                auto& found = found_[uid][m->machine];
                found.over = nullptr;
                found.machine = {m->machine, {{"app", peer.app()}}, sync::now_utc(), {}, false, true};
                news = true;
            }
        } catch (const std::exception& ex) {
            qCDebug(lc_node).noquote() << "The library's member list could not be read:" << ex.what();
        }
        if (news) {
            emit machines_changed(uid);
        }
    }
}

std::string SyncNode::why_not_machine(const std::string& uid, const std::string& machine, bool (*may)(sync::Role),
                                      const char* refusal) const
{
    auto* lib = library(uid);
    if (lib == nullptr) {
        return "This library is not synced on this computer.";
    }
    try {
        const auto view = lib->files().view();
        const auto& list = view->members_now();
        const auto* me = list.find(lib->machine());
        if (me == nullptr || me->removed || !may(me->role)) {
            return refusal;
        }
        const auto* to = list.find(machine);
        if (to == nullptr || to->removed || sync::holds_library(to->role)) {
            return "That is not a signage machine of the library.";
        }
    } catch (const std::exception& ex) {
        return "The library's member list could not be read: " + util::message_for_people(ex);
    }
    return {};
}

Peer* SyncNode::machine_peer(const std::string& uid, const std::string& machine) const
{
    for (auto* peer : link_->peers()) {
        if (peer->ready() && !peer->is_closed() && peer->libraries().contains(uid)
            && peer->machine_in(uid) == machine) {
            return peer;
        }
    }
    return nullptr;
}

std::string SyncNode::update_machine(const std::string& uid, const std::string& machine, const std::string& version)
{
    if (auto why = why_not_machine(uid, machine); !why.empty()) {
        return why;
    }
    if (auto* peer = machine_peer(uid, machine)) {
        if (!reach_->close_by(*peer)) {
            return "A signage machine takes Update Now only from a computer on its own network.";
        }
        peer->send_update_now(version.empty() ? std::string(version_string()) : version);
        return {};
    }
    const auto found = found_.find(uid);
    if (found == found_.end() || !found->second.contains(machine)
        || !found->second.at(machine).machine.other_protocol) {
        return "That machine is not connected to this computer.";
    }
    try {
        const auto view = library(uid)->files().view();
        if (const auto* to = view->members_now().find(machine)) {
            tell_to_update_.insert_or_assign(to->key.fingerprint(), nullptr);
        }
    } catch (const std::exception& ex) {
        return "The library's member list could not be read: " + util::message_for_people(ex);
    }
    reach_->check();
    return {};
}

std::string SyncNode::rename_machine(const std::string& uid, const std::string& machine, const std::string& name)
{
    if (auto why = why_not_machine(uid, machine); !why.empty()) {
        return why;
    }
    auto* peer = machine_peer(uid, machine);
    if (peer == nullptr) {
        return "That machine is not connected to this computer.";
    }
    peer->send_machine_name(uid, name);
    return {};
}

std::string SyncNode::set_update_settings(const std::string& uid, const std::string& machine,
                                          const update::UpdateSettings& settings)
{
    if (auto why = why_not_machine(uid, machine); !why.empty()) {
        return why;
    }
    auto* peer = machine_peer(uid, machine);
    if (peer == nullptr) {
        return "That machine is not connected to this computer.";
    }
    peer->send_update_settings(uid, settings);
    return {};
}

std::string SyncNode::check_machine_updates(const std::string& uid, const std::string& machine)
{
    if (auto why = why_not_machine(uid, machine); !why.empty()) {
        return why;
    }
    auto* peer = machine_peer(uid, machine);
    if (peer == nullptr) {
        return "That machine is not connected to this computer.";
    }
    peer->send_check_updates(uid);
    return {};
}

void SyncNode::send(const std::string& uid, const std::string& machine, const std::string& program,
                    std::shared_ptr<const signage::Edition> edition, std::function<void(std::string)> done,
                    const std::string& replaces)
{
    auto* lib = library(uid);
    if (lib == nullptr) {
        done("This library is not synced on this computer.");
        return;
    }
    if (edition && (edition->index.library != uid || edition->index.machine != machine
                    || edition->index.program != program)) {
        done("That program was not made for this signage machine.");
        return;
    }
    if (auto why = why_not_machine(uid, machine, sync::may_send_to_signage,
                                   "Only an editor of the library may send a signage machine a program.");
        !why.empty()) {
        done(std::move(why));
        return;
    }
    std::int64_t clock = 0;
    if (const auto found = found_.find(uid); found != found_.end() && found->second.contains(machine)) {
        clock = found->second.at(machine).status.at;
    }
    lib->write_send({machine, program, std::move(edition), replaces, clock}, std::move(done));
}

std::shared_ptr<const SentSend> SyncNode::newest_send(const std::string& uid, const std::string& machine) const
{
    const auto* lib = library(uid);
    if (lib == nullptr) {
        return nullptr;
    }
    const auto it = lib->sends().find(machine);
    return it != lib->sends().end() ? it->second : nullptr;
}

void SyncNode::offer_sends(Peer& peer, const std::string& uid, const std::set<std::string>& machines)
{
    if (!peer.ready() || peer.is_closed() || !peer.libraries().contains(uid)) {
        return;
    }
    const auto machine = peer.machine_in(uid);
    if (machine.empty() || !machines.contains(machine)) {
        return;
    }
    if (auto sent = newest_send(uid, machine)) {
        peer.offer_send(uid, std::move(sent));
    }
}

void SyncNode::offer_sends(Peer& peer)
{
    for (const auto& uid : peer.libraries()) {
        const auto* lib = library(uid);
        if (lib == nullptr) {
            continue;
        }
        std::set<std::string> machines;
        for (const auto& [machine, sent] : lib->sends()) {
            machines.insert(machine);
        }
        offer_sends(peer, uid, machines);
    }
}

void SyncNode::follow_editions(Peer& peer)
{
    // Handed on from here: the newest Send for the machine at the other end.
    offer_sends(peer);
    if (!editions_in_) {
        return;
    }
    // Offered here.
    connect(&peer, &Peer::send_offered, this,
            [this, peer = &peer](const std::string& uid, const signage::SealedSend& send,
                                 const std::optional<signage::EditionIndex>& index) {
                if (const auto* lib = library(uid)) {
                    editions_in_->offered(*peer, send, index, lib->media());
                }
            });
    connect(&peer, &Peer::send_unreadable, this,
            [this](const std::string& uid, const signage::Send& send) {
                if (const auto taken = editions_in_->taken(uid); !taken || signage::newer(send, *taken)) {
                    emit send_unreadable(uid, send);
                }
            });
    connect(&peer, &Peer::edition_part, this,
            [this, peer = &peer](const std::string& uid, const std::string& hash, const std::string& sha256,
                                 std::shared_ptr<const std::string> text) {
                editions_in_->part_came(*peer, uid, hash, sha256, std::move(text));
            });
    connect(&peer, &Peer::edition_file, this,
            [this](const std::string& uid, const std::string& hash, const std::string& path) {
                if (const auto* lib = library(uid)) {
                    editions_in_->file_came(uid, hash, path, lib->media());
                }
            });
    connect(&peer, &Peer::edition_ended, this,
            [this, peer = &peer](const std::string& uid, const std::string& hash,
                                 const std::set<std::string>& lacking) {
                editions_in_->ended(*peer, uid, hash, lacking);
            });
    connect(&peer, &Peer::edition_lost, this,
            [this, peer = &peer](const std::string& uid, const std::string& hash, const QString& why) {
                editions_in_->lost(*peer, uid, hash, why);
            });
}

void SyncNode::post_message(const std::string& uid, std::string text, std::function<void(std::string)> done)
{
    const auto* lib = library(uid);
    if (lib == nullptr) {
        done("This library is not synced on this computer.");
        return;
    }
    if (options_.signage) {
        done("A signage machine says nothing in a library's shared log.");
        return;
    }
    run_off_thread(
        this, log_pool_,
        [store = lib->shared_store(), me = identity(uid), uid, text = std::move(text)]() -> std::string {
            try {
                sync::LogBook(*store, me, uid).post_message(text);
                return {};
            } catch (const std::invalid_argument& ex) {
                return ex.what();
            } catch (const std::exception& ex) {
                qCWarning(lc_node).noquote() << "A message could not be written:" << ex.what();
                return "The message could not be saved on this computer.";
            }
        },
        [this, uid, done = std::move(done)](std::string error) {
            const bool posted = error.empty();
            done(std::move(error));
            if (!posted) {
                return;
            }
            emit log_changed(uid);
            if (!options_.sync_automatically) {
                sync_now();
            }
            // Written behind the view: read again before the link is told.
            if (auto* held = library(uid)) {
                held->files().refresh(this, [this, uid] { link_->library_changed(uid); });
            }
        });
}

sync::Identity SyncNode::identity(const std::string& uid) const
{
    auto me = identity();
    me.machine = held_.at(uid).sync->machine();
    return me;
}

LibrarySync* SyncNode::hold(const std::string& uid, const std::filesystem::path& root)
{
    const auto before = not_held(uid);
    not_held_.erase(uid);
    const auto refuse = [&](NotHeld reason, const QString& why) {
        // Said once, however often it is tried again.
        if (before != reason) {
            qCWarning(lc_node).noquote() << QStringLiteral("Library %1 is not synced: %2").arg(q(uid.substr(0, 8)), why);
        }
        let_go(uid);
        not_held_[uid] = reason;
        return nullptr;
    };
    try {
        // Its id there, and the copy of the library it joined or founded with
        // it: an older copy would have it write numbers it wrote before.
        auto machine = options_.machines.machine_id_in(uid);
        // Through the store the library's options give (tests fail it).
        auto folder = std::make_shared<sync::FolderStore>(library::sync_root(root));
        const auto store = options_.library.store ? options_.library.store(folder, StoreRole::Hold)
                                                  : std::shared_ptr<sync::SyncStore>(folder);
        if (!store) {
            throw std::invalid_argument("A library's Options::store gave no store");
        }
        if (folder->of_earlier_version()) {
            return refuse(NotHeld::Earlier, QStringLiteral("it was shared by an earlier SeventhSlide. Share it again "
                                                           "from one computer, then join it by a new invite."));
        }
        // Read before anything of it is held: what reads it later, the link
        // and the window among it, goes by one that could be read once.
        // Held where part of the list is lost too: the other computers have it.
        const auto read = sync::member_list(*store, uid);
        if (read.but_for_lost() == nullptr) {
            return refuse(NotHeld::Unreadable, q(read.unreadable()));
        }
        const auto& list = *read.but_for_lost();
        const auto& key = identity().key.public_key();
        if (machine && another_computers(list, *machine, key)) {
            return refuse(NotHeld::AnotherKey,
                          QStringLiteral("this computer's sync key is not the one it joined with. Put the key back, or "
                                         "join it again by a new invite."));
        }
        if (!machine || !sync::came_in_here(list, *machine)) {
            return refuse(NotHeld::NoPlace, QStringLiteral("this computer has no place of its own in it here. Join it "
                                                           "again by a new invite."));
        }
        return &hold_as(uid, root, std::move(*machine));
    } catch (const std::exception& ex) {
        // This library's problem alone: the others are held.
        return refuse(NotHeld::Unreadable, q(ex.what()));
    }
}

LibrarySync* SyncNode::hold_new(const std::string& uid, const std::filesystem::path& root)
{
    auto machine = library::new_machine_id();
    const bool kept = options_.machines.set_machine_id_in(uid, machine);
    return hold_under(uid, root, std::move(machine), kept);
}

bool SyncNode::joined_before(const sync::Invite& invite) const
{
    return options_.machines.joined_as(sync::joined_id(invite.proof, identity().key.public_key()));
}

LibrarySync* SyncNode::hold_joining(const sync::Invite& invite, const std::filesystem::path& root)
{
    if (joined_before(invite)) {
        return nullptr;
    }
    auto machine = sync::joined_id(invite.proof, identity().key.public_key());
    const bool kept = options_.machines.join_as(invite.library, machine);
    return hold_under(invite.library, root, std::move(machine), kept);
}

LibrarySync* SyncNode::hold_under(const std::string& uid, const std::filesystem::path& root, std::string machine,
                                  bool kept)
{
    if (!kept) {
        qCWarning(lc_node).noquote() << "This computer's machine id in library" << q(uid.substr(0, 8))
                                     << "could not be kept in" << q(options_.machines.file().string());
        return nullptr;
    }
    return &hold_as(uid, root, std::move(machine));
}

void SyncNode::forget(const std::string& uid)
{
    let_go(uid);
    if (const auto machine = options_.machines.machine_id_in(uid)) {
        reach_->forget(*machine);
    }
    const bool unheard_of = reached_nobody_.erase(uid) > 0;
    if (!(unheard_of ? options_.machines.take_back_join(uid) : options_.machines.forget_machine_id_in(uid))) {
        qCWarning(lc_node).noquote() << "This computer's machine id in library" << q(uid.substr(0, 8))
                                     << "could not be forgotten in" << q(options_.machines.file().string());
    }
}

LibrarySync& SyncNode::hold_as(const std::string& uid, const std::filesystem::path& root, std::string machine)
{
    // Held again: the one before goes first, so one library is never open on
    // two threads.
    let_go(uid);
    reached_nobody_.erase(uid);
    not_held_.erase(uid);
    auto options = options_.library;
    options.list_only = options_.signage;
    options.turns = turns_;
    auto me = identity();
    me.machine = std::move(machine);
    auto sync = std::make_unique<LibrarySync>(root, uid, std::move(me), [this, uid] { return link_->heard(uid); }, options);
    auto* lib = sync.get();
    lib->set_paused(paused());  // taken on while paused: it waits too
    connect(lib, &LibrarySync::wrote, this, [this, uid] { link_->library_changed(uid); });
    connect(lib, &LibrarySync::logged, this, [this, uid] { emit log_changed(uid); });
    connect(lib, &LibrarySync::reportChanged, this, [this, uid, lib] {
        // Missing after a sync (kept without it, or lost here): asked for
        // now, so it comes, or the others say they have not got it.
        if (!lib->missing_media().empty()) {
            link_->fetch_more(uid);
        }
        follow_machine(uid);
        // The list may name this computer now, or by another name.
        follow_self(uid);
        // What the others go by can change with nothing written to the store (files
        // folded in, media come): told.
        Held::Told now{lib->size(), lib->held_files(), lib->waits()};
        if (const auto held = held_.find(uid); held != held_.end() && held->second.told != now) {
            held->second.told = std::move(now);
            link_->library_changed(uid);
        }
        emit changed();
    });
    // A problem is said once, however often the sync is tried again, until one goes well.
    const auto last = std::make_shared<QString>();
    connect(lib, &LibrarySync::turn_ended, this, [last](bool ok) {
        if (ok) {
            last->clear();
        }
    });
    connect(lib, &LibrarySync::synced, this, [uid, last](int applied, bool snapshot, const QString& problem) {
        if (!problem.isEmpty()) {
            if (std::exchange(*last, problem) == problem) {
                return;
            }
            qCWarning(lc_node).noquote()
                << QStringLiteral("Library %1 could not sync: %2").arg(q(uid.substr(0, 8)), problem);
        } else if (applied > 0 || snapshot) {
            qCInfo(lc_node).noquote()
                << QStringLiteral("Library %1: applied %2 change file(s)%3")
                       .arg(q(uid.substr(0, 8)))
                       .arg(applied)
                       .arg(snapshot ? QStringLiteral(" and wrote a snapshot") : QString());
        }
    });
    // The newest Sends, read after each turn, are handed to their machines.
    connect(lib, &LibrarySync::turn_ended, lib, &LibrarySync::read_sends);
    connect(lib, &LibrarySync::sends_changed, this, [this, uid](const std::set<std::string>& machines) {
        for (auto* peer : link_->peers()) {
            offer_sends(*peer, uid, machines);
        }
        emit sends_changed(uid);
    });
    // What waited for its list to be read goes on: the computers not reached
    // meanwhile, or let go of as nothing could be shared, are tried now. The
    // connections open share it again on their own (``Peer::keep_alive``).
    connect(lib, &LibrarySync::listReadable, this, [this, uid] {
        if (options_.network) {
            reach_->try_again_now();
        }
        follow_self(uid);
        emit changed();
    });
    auto& held = held_[uid];
    held.machine = lib->machine();
    held.sync = std::move(sync);
    share(uid);
    follow_self(uid);
    if (auto_sender_) {
        auto_sender_->follow(*lib);
    }
    if (!options_.signage) {
        lib->read_sends();
    }
    return *lib;
}

void SyncNode::follow_machine(const std::string& uid)
{
    const auto held = held_.find(uid);
    if (held == held_.end() || held->second.machine == held->second.sync->machine()) {
        return;
    }
    const auto& machine = held->second.sync->machine();
    if (!options_.machines.set_machine_id_in(uid, machine)) {
        // Asked again at the next change. Should this computer stop first, its next
        // sync finds the id by the list.
        qCWarning(lc_node).noquote() << "This computer's machine id in library" << q(uid.substr(0, 8))
                                     << "could not be kept in" << q(options_.machines.file().string());
        return;
    }
    held->second.machine = machine;
    share(uid);
}

void SyncNode::share(const std::string& uid)
{
    auto& held = held_.at(uid);
    auto* lib = held.sync.get();
    SyncedLibrary shared{uid, lib->machine(), lib->shared_store(), lib->media(), lib->pieces(),
                         [lib] { return lib->missing_media(); }, [lib] { return lib->media_room(); },
                         [lib] { return lib->held_files(); }, [lib] { return lib->size(); },
                         [lib] { return lib->waits(); }};
    shared.files = &lib->files();
    link_->add_library(std::move(shared));
}

void SyncNode::let_go(const std::string& uid)
{
    const auto it = held_.find(uid);
    if (it == held_.end()) {
        return;
    }
    link_->remove_library(uid);
    found_.erase(uid);
    told_status_.erase(uid);
    if (auto_sender_) {
        auto_sender_->forget(uid);
    }
    const bool founded = it->second.founded;
    const auto store = it->second.sync->shared_store();
    const auto root = it->second.sync->root();
    held_.erase(it);  // waits for its thread
    if (!founded && still_unfounded(*store, uid, root)) {
        reached_nobody_.insert(uid);
    }
}

LibrarySync* SyncNode::library(const std::string& uid) const
{
    const auto it = held_.find(uid);
    return it == held_.end() ? nullptr : it->second.sync.get();
}

std::vector<std::string> SyncNode::library_uids() const
{
    std::vector<std::string> out;
    out.reserve(held_.size());
    for (const auto& [uid, held] : held_) {
        out.push_back(uid);
    }
    return out;
}

void SyncNode::set_paused(bool paused)
{
    host_paused_ = paused;
    follow_pause();
}

void SyncNode::set_sync_automatically(bool automatically)
{
    options_.sync_automatically = automatically;
    sync_now_ = false;
    sync_now_watch_.stop();
    follow_pause();
    emit changed();
}

void SyncNode::set_upload_cap(std::int64_t kbit)
{
    options_.upload_cap_kbit = kbit;
    link_->set_upload_cap(upload_cap_bytes(kbit));
}

void SyncNode::set_share_address(bool share)
{
    options_.share_address = share;
    link_->set_share_address(share);
}

void SyncNode::follow_pause()
{
    const bool paused = host_paused_ || (!options_.sync_automatically && !sync_now_);
    link_->set_paused(paused);
    for (const auto& [uid, held] : held_) {
        held.sync->set_paused(paused);
    }
}

void SyncNode::watch_sync_now()
{
    // Held back by its host, nothing moves: it has not synced yet.
    if (paused()) {
        sync_now_looking_.restart();
    }
    const bool looking = options_.network && sync_now_looking_.elapsed() < options_.sync_now_reach_ms
                         && !reach_->all_reached();
    const bool joining_now = joining();
    // The others are waited for from when this computer last had work of its
    // own: a sync, a join, or a file going or coming. A ping, a connection
    // being made, or the look for computers not connected is none.
    const bool working = std::ranges::any_of(held_, [this](const auto& entry) {
        return entry.second.sync->busy() || link_->moving(entry.first);
    });
    if (paused() || joining_now || working) {
        sync_now_answer_.restart();
    }
    if (paused() || busy() || looking || joining_now) {
        sync_now_quiet_.restart();
        return;
    }
    // Told what is new here, the others ask for it, and say they have it once
    // they do. They also answer with what is new there. Until then it is not
    // synced, though nothing moves here, and once paused nothing would.
    const bool waited_long = sync_now_answer_.elapsed() >= options_.sync_now_answer_ms;
    if (!waited_long && (link_->others_lack_own() || link_->others_yet_to_say())) {
        sync_now_quiet_.restart();
        return;
    }
    if (sync_now_quiet_.elapsed() >= options_.sync_now_quiet_ms) {
        for (auto* peer : link_->peers()) {
            if (waited_long && peer->ready()
                && std::ranges::any_of(held_, [peer](const auto& entry) {
                       return peer->lacks_own(entry.first) || peer->yet_to_say(entry.first);
                   })) {
                qCInfo(lc_node).noquote()
                    << QStringLiteral("Sync Now ends before all has moved between %1 and this computer: what is left "
                                      "goes at the next Sync Now")
                           .arg(q(peer->name()));
            }
        }
        sync_now_ = false;
        sync_now_watch_.stop();
        follow_pause();
        emit changed();
    }
}

bool SyncNode::joining() const
{
    return std::ranges::any_of(held_, [](const auto& entry) {
        const auto& [uid, held] = entry;
        // One whose list cannot be read is joining nothing now: its problem
        // says so (``sync::MemberList``).
        const auto view = held.sync->files().view();
        const auto* now = view->members.now();
        if (now == nullptr || now->founded()) {
            return false;
        }
        const auto invite = sync::own_invite(*now, held.sync->machine());
        return invite && !sync::invite_expired(invite->invite);
    });
}

SyncNode::ShutOut SyncNode::shut_out(const std::string& uid) const
{
    auto* lib = library(uid);
    const auto view = lib->files().view();
    const auto* now = view->members.now();
    if (now == nullptr || now->turned_away(lib->machine())) {
        return ShutOut::No;
    }
    const auto invite = sync::own_invite(*now, lib->machine());
    if (!invite) {
        return ShutOut::No;
    }
    if ((!now->founded() || reach_->unheard(lib->machine())) && sync::invite_expired(invite->invite)) {
        return ShutOut::RanOut;
    }
    // One connected for another library shares this one only once it says what it has.
    const auto shares = [&](const Peer* peer) { return peer->holds_both(uid) && peer->told(uid); };
    return reach_->left_out(lib->machine()) && std::ranges::none_of(link_->peers(), shares) ? ShutOut::LeftOut
                                                                                         : ShutOut::No;
}

void SyncNode::sync_now()
{
    if (!options_.sync_automatically) {
        sync_now_ = true;
        sync_now_quiet_.restart();
        sync_now_looking_.restart();
        sync_now_answer_.restart();
        sync_now_watch_.start();
        follow_pause();
        emit changed();
    }
    for (const auto& [uid, held] : held_) {
        held.sync->sync_now();
    }
    if (options_.network) {
        reach_->try_again_now();
        reach_->check();
    }
}

bool SyncNode::busy() const
{
    return link_->busy()
           || std::ranges::any_of(held_, [](const auto& entry) { return entry.second.sync->busy(); });
}

std::string SyncNode::last_heard(const crypto::PublicKey& key) const
{
    const bool connected = std::ranges::any_of(link_->peers(), [&](const Peer* p) {
        return p->ready() && !p->is_closed() && p->key() == key;
    });
    if (connected) {
        return sync::now_utc();
    }
    const auto it = heard_.find(key.fingerprint());
    return it != heard_.end() ? it->second : std::string();
}

void SyncNode::follow_self(const std::string& uid)
try {
    const auto it = held_.find(uid);
    if (it == held_.end()) {
        return;
    }
    auto& held = it->second;
    const auto me = identity(uid);
    // Written only by a list read now: the next look that can read it writes.
    const auto view = held.sync->files().view();
    if (view->members.now() == nullptr) {
        return;
    }
    const auto& list = *view->members.now();
    held.founded = held.founded || list.founded();
    const auto* self = list.find(me.machine);
    if (self == nullptr || self->removed) {
        return;
    }
    // A code used again after this computer's copy was deleted gives it the
    // machine id it had. What it wrote under that comes first, to go on from.
    if (std::ranges::any_of(link_->peers(), [&](const Peer* peer) { return peer->has_more_of_ours(uid); })) {
        return;
    }
    const auto wrote = [this](const QString& what) {
        return [this, what](const json& reply) {
            if (!reply.value("ok", false)) {
                qCWarning(lc_node).noquote() << what << q(reply.value("error", std::string()));
            }
            emit changed();
        };
    };
    // Every computer shows this one by its name on the list: put the name it
    // goes by here there, after a rename, and for a rename made while the
    // library was not here or by a SeventhSlide that did not.
    const bool differs = self->name != me.computer || self->picture != options_.picture;
    const bool tried = held.named_as == me.computer && held.pictured_as == options_.picture;
    if (!me.computer.empty() && differs && !tried) {
        held.named_as = me.computer;
        held.pictured_as = options_.picture;
        held.sync->run(
            [uid, name = me.computer, picture = options_.picture](sync::SyncStore& store, const sync::Identity& who) {
                sync::MemberLog(store, who, uid).rename(name, picture);
                return json{{"ok", true}, {"wrote", true}};
            },
            wrote(QStringLiteral("This computer's new name is not on the list:")));
    }
    // Where it takes connections, once they are not what the list says. None
    // found just now (the network not up yet), or none of those typed being an
    // address, says nothing: those on the list stand. None typed says it takes
    // none.
    if (listening()) {
        auto addresses = published_addresses();
        const bool nothing_to_say = addresses.empty() && (options_.publish_found_addresses || !options_.addresses.empty());
        if (!nothing_to_say && !same_addresses(self->addresses, addresses)
            && (!held.addressed_as || !same_addresses(*held.addressed_as, addresses))) {
            held.addressed_as = addresses;
            held.sync->run(
                [uid, addresses = std::move(addresses)](sync::SyncStore& store, const sync::Identity& who) {
                    sync::MemberLog(store, who, uid).set_addresses(addresses);
                    return json{{"ok", true}, {"wrote", true}};
                },
                wrote(QStringLiteral("Where this computer takes connections is not on the list:")));
        }
    }
} catch (const std::exception& ex) {
    // Said of this computer at the next look that can read the list.
    qCWarning(lc_node).noquote() << QStringLiteral("Library %1's list of computers could not be read: %2")
                                        .arg(q(uid.substr(0, 8)), q(ex.what()));
}

void SyncNode::watch_disk()
{
    std::error_code ec;
    const auto space = std::filesystem::space(options_.data, ec);
    if (ec) {
        return;
    }
    const bool full = disk_nearly_full(static_cast<std::int64_t>(space.available),
                                       static_cast<std::int64_t>(space.capacity));
    if (full && !disk_full_) {
        qCWarning(lc_node).noquote()
            << QStringLiteral("The disk %1 is on is nearly full (%2 MB free). Libraries stop "
                              "syncing when it is: free some space, or move the data folder.")
                   .arg(q(options_.data.string()))
                   .arg(space.available / 1'000'000);
    } else if (!full && disk_full_) {
        qCInfo(lc_node).noquote() << "The disk has room again.";
    }
    disk_full_ = full;
}

json SyncNode::status() const
{
    // Who is connected now, by library.
    std::map<std::string, std::vector<crypto::PublicKey>> connected;
    json connections = json::array();
    for (const auto* peer : link_->peers()) {
        if (!peer->ready() || !peer->key()) {
            continue;
        }
        json libs = json::array();
        for (const auto& uid : peer->libraries()) {
            connected[uid].push_back(*peer->key());
            libs.push_back(uid);
        }
        connections.push_back({{"name", peer->name()}, {"machine", peer->machine()}, {"libraries", libs}});
    }

    const auto now = sync::now_utc();
    json libraries = json::array();
    for (const auto& uid : library_uids()) {
        auto* lib = library(uid);
        // What is known of the list, and why it cannot be read now if not.
        const auto view = lib->files().view();
        const auto& read = view->members;
        const auto& list = read.known();
        const auto report = lib->report();
        const auto here = connected.find(uid);
        // Those on the list: one off it (removed, left, or joined again under
        // another machine id) is kept there for the files it sent, and shown
        // no more.
        json computers = json::array();
        for (const auto& [machine, m] : list.members) {
            if (m.removed) {
                continue;
            }
            const bool on = here != connected.end()
                            && std::ranges::find(here->second, m.key) != here->second.end();
            // A computer connected is heard from now.
            const auto last = on ? now : last_heard(m.key);
            computers.push_back({{"machine", machine},
                                 {"name", m.name},
                                 {"role", std::string(sync::role_name(m.role))},
                                 {"holds_admin_key", m.has_admin_key()},
                                 {"this_computer", machine == lib->machine()},
                                 {"addresses", m.addresses},
                                 {"typed_addresses", typed_addresses(m)},
                                 {"connected", on},
                                 {"last_heard", last},
                                 {"joined", m.joined},
                                 {"earlier_entry", list.earlier_entry(m)}});
        }
        json invites = json::array();
        for (const auto& made : sync::waiting_invites(list)) {
            const auto* by = list.find(made.made_by);
            invites.push_back({{"id", made.id},
                               {"role", std::string(sync::role_name(made.role))},
                               {"expires", made.expires},
                               {"made_by", by != nullptr ? by->name : made.made_by},
                               {"addresses", reach_->invite_addresses(uid, made.id)}});
        }
        const auto* self = list.find(lib->machine());
        const auto shut = shut_out(uid);
        // Not counted while the folder cannot be read: left out.
        std::optional<std::int64_t> change_files;
        try {
            change_files = view->change_files();
        } catch (const sync::StoreUnreadable&) {
            change_files.reset();
        }
        json refused = json::array();
        for (const auto& computer : report.refused) {
            refused.push_back({{"machine", computer.machine}, {"name", computer.name}, {"newer", computer.newer}});
        }
        json entry{{"uid", uid},
                   {"founded", list.founded()},
                   // Never let on the list where it came in here (a move a removal
                   // cancelled) is removed all the same.
                   {"standing", !read.unreadable().empty() ? "unreadable"
                                : shut == ShutOut::RanOut  ? "ran_out"
                                : shut == ShutOut::LeftOut ? "left_out"
                                : !list.founded()          ? "waiting"
                                : self == nullptr
                                    ? (list.turned_away(lib->machine()) ? "removed" : "absent")
                                : self->removed ? "removed"
                                                : "member"},
                   {"opened", report.opened},
                   {"arrived", report.arrived},
                   {"end", report.end ? end_name(*report.end) : ""},
                   {"problem", !read.unreadable().empty() ? read.unreadable() : report.problem},
                   {"snapshot_problem", report.snapshot_problem},
                   {"not_kept", link_->failing(uid)},
                   {"refused", std::move(refused)},
                   {"too_large", report.too_large ? report.too_large->title : std::string()},
                   {"waits", !report.waits.empty() || report.end == sync::Outcome::End::WaitsForFiles},
                   {"connected", link_->heard(uid).connected},
                   {"more_comes", more_comes(uid)},
                   {"only_viewer", lib->only_viewer()},
                   {"waiting_since", report.waiting_since.isValid()
                                         ? report.waiting_since.toString(Qt::ISODate).toStdString()
                                         : std::string()},
                   {"last_sync", report.last_sync.isValid() ? report.last_sync.toString(Qt::ISODate).toStdString()
                                                            : std::string()},
                   {"files_applied", report.files_applied},
                   {"snapshots_written", report.snapshots_written},
                   {"missing_media", lib->missing_media().size()},
                   {"media_coming", link_->media_coming(uid).size()},
                   {"media_going", link_->media_going(uid).size()},
                   {"media_bytes", library::media_bytes(lib->media(), false)},
                   {"size_limit", list.size_limit},
                   {"size_used", report.media.used},
                   {"over_limit", report.media.over.size()},
                   {"computers", std::move(computers)},
                   {"invites", std::move(invites)}};
        if (change_files) {
            entry["change_files"] = *change_files;
        }
        libraries.push_back(std::move(entry));
    }

    // SeventhSlides heard on the network, by name where a library knows them.
    json neighbours = json::array();
    for (const auto& n : reach_->neighbours()) {
        std::string name;
        for (const auto& uid : library_uids()) {
            const auto view = library(uid)->files().view();
            for (const auto& [machine, m] : view->members.known().members) {
                if (m.key.fingerprint() == n.fingerprint) {
                    name = m.name;
                }
            }
        }
        neighbours.push_back({{"fingerprint", n.fingerprint.substr(0, 16)},
                              {"name", name},
                              {"address", n.address.toString().toStdString() + ":" + std::to_string(n.port)},
                              {"last_heard", n.last_heard.toString(Qt::ISODate).toStdString()}});
    }
    return {{"libraries", std::move(libraries)},
            {"connections", std::move(connections)},
            {"neighbours", std::move(neighbours)}};
}

bool SyncNode::more_comes(const std::string& uid) const
{
    const auto* lib = library(uid);
    const auto now = link_->heard(uid);
    return lib != nullptr && now.connected && (lib->busy() || !now.heard.settled);
}

void SyncNode::heard(const Peer& peer)
{
    if (!peer.key()) {
        return;
    }
    heard_[peer.key()->fingerprint()] = sync::now_utc();
    save_heard();
}

void SyncNode::load_heard()
{
    const auto text = util::read_file(options_.data / k_heard_filename);
    if (!text) {
        return;
    }
    const auto j = json::parse(*text, nullptr, /*allow_exceptions=*/false);
    if (!j.is_object()) {
        return;
    }
    for (const auto& [fp, when] : j.items()) {
        if (sync::is_fingerprint(fp) && when.is_string()) {
            heard_[fp] = when.get<std::string>();
        }
    }
}

void SyncNode::save_heard() const
{
    if (!util::write_file_atomically(options_.data / k_heard_filename, json(heard_).dump())) {
        qCWarning(lc_node).noquote() << "Could not write" << q((options_.data / k_heard_filename).string());
    }
}

}  // namespace seventhslide::link
