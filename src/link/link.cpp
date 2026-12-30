#include "seventhslide/link/link.hpp"

#include "seventhslide/link/off_thread.hpp"
#include "seventhslide/link/reach.hpp"
#include "seventhslide/link/tls.hpp"
#include "seventhslide/sync/member_list.hpp"

#include "peer_internal.hpp"

#include <QNetworkProxy>

#ifdef Q_OS_WIN
#include <winsock2.h>
#else
#include <unistd.h>
#endif

#include <QLoggingCategory>

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace seventhslide::link {
namespace {

Q_LOGGING_CATEGORY(lc_link_contained, "seventhslide.link", QtWarningMsg)

/// ``work()``, on one of the link's timers or as a write ends: what throws
/// there is said, after ``problem``, and leaves no slot.
template <class Work>
void contained(const char* problem, Work&& work)
{
    try {
        std::forward<Work>(work)();
    } catch (const std::exception& ex) {
        qCWarning(lc_link_contained).noquote() << problem << ex.what();
    }
}

constexpr auto k_not_looked_over = "The link's connections could not be looked over:";

/// ``address`` with ``port``, as the member list writes one ("host:port",
/// "[v6]:port").
std::string address_and_port(const QHostAddress& address, std::uint16_t port)
{
    auto plain = plain_address(address);
    plain.setScopeId({});
    const auto host = plain.toString().toStdString();
    return (plain.protocol() == QAbstractSocket::IPv4Protocol ? host : "[" + host + "]") + ":" + std::to_string(port);
}

}  // namespace

QHostAddress plain_address(const QHostAddress& address)
{
    bool v4 = false;
    const auto ipv4 = address.toIPv4Address(&v4);
    return v4 ? QHostAddress(ipv4) : address;
}

bool same_source(const QHostAddress& a, const QHostAddress& b)
{
    const auto x = plain_address(a);
    const auto y = plain_address(b);
    if (x.protocol() != y.protocol()) {
        return false;
    }
    return x.protocol() == QAbstractSocket::IPv6Protocol ? x.isInSubnet(y, 64) : x == y;
}

Link::Link(sync::Identity me, QObject* parent)
    : QObject(parent), me_(std::move(me)), tls_(tls_configuration(me_))
{
    // A file at a time on each (``PeerShared``).
    shared_.checks.setMaxThreadCount(1);
    shared_.pieces.setMaxThreadCount(1);
    shared_.files.setMaxThreadCount(1);
    shared_.entries.setMaxThreadCount(1);
    shared_.part_free = [this](const std::string& uid) { fetch_more(uid); };
    // What this computer could not keep, told, and tried again
    // (``Peer::not_taken``).
    shared_.troubled = [this](const std::string& uid, const std::string& why) {
        emit troubled(uid, QString::fromStdString(why));
    };
    shared_.keeps_again = [this](const std::string& uid) { emit keeps_again(uid); };
    shared_.fetch_again = shared_.part_free;
    shared_.stored = [this](const std::string& uid) {
        contained("The other computers were not told of all that was stored:", [&] { stored(uid); });
    };
    shared_.logged = [this](const std::string& uid) {
        contained("The other computers were not told of all that was stored:", [&] { logged(uid); });
    };
    shared_.waits_heard = [this](const std::string& uid) {
        contained("The other computers were not told what is waited for:", [&] {
            for (auto* peer : peers_) {
                peer->waits_changed(uid);
            }
        });
    };
    shared_.part_stored = [this](const Peer* by, const std::string& uid, const std::string& sha256) {
        for (auto* other : peers_) {
            if (other != by) {
                other->part_arrived(uid, sha256);
            }
        }
    };
    // Other computers connect straight here. Left to Qt, listening asks for
    // the system's proxy settings, which on Windows can start WinHTTP's proxy
    // detection for nothing.
    server_.setProxy(QNetworkProxy::NoProxy);
    // When accept() fails other than for a moment (out of open files:
    // EMFILE), QTcpServer pauses accepting and never starts again by itself,
    // so this computer would take no connection until it restarts. Try
    // again in a second.
    connect(&server_, &QTcpServer::acceptError, this, [this](QAbstractSocket::SocketError) {
        QTimer::singleShot(1000, &server_, [this] { server_.resumeAccepting(); });
    });
    tell_coming_.setInterval(1000);
    connect(&tell_coming_, &QTimer::timeout, this, [this] {
        contained(k_not_looked_over, [this] {
            for (const auto& lib : libraries_) {
                // Each is told what is on its way here from the others. What is
                // coming only from it is not: told so, it would read the file as
                // coming through this computer, when this one is asking it (and
                // it may have said it has not got it). Then nobody_has and
                // coming_through, there, would be wrong.
                std::vector<std::pair<const Peer*, std::set<std::string>>> from;
                for (const auto* peer : peers_) {
                    if (peer->ready()) {
                        from.emplace_back(peer, peer->media_coming(lib.uid));
                    }
                }
                for (auto* peer : peers_) {
                    std::set<std::string> paths;
                    for (const auto& [other, coming] : from) {
                        if (other != peer) {
                            paths.insert(coming.begin(), coming.end());
                        }
                    }
                    peer->tell_coming(lib.uid, paths);
                }
            }
        });
    });
    tell_coming_.start();
    measured_ = shared_.now();
    routes_.setInterval(1000);
    connect(&routes_, &QTimer::timeout, this, [this] {
        contained(k_not_looked_over, [this] {
            measure_routes();
            if (peers_.size() > 1
                && std::ranges::any_of(peers_, [](const Peer* p) { return !p->media_on_way().empty(); })) {
                share_media();
            }
        });
    });
    routes_.start();
    server_.arrived = [this](qintptr descriptor) {
        auto* socket = new QSslSocket;
        if (!socket->setSocketDescriptor(descriptor)) {
            // Not the socket's, so not closed by it.
#ifdef Q_OS_WIN
            ::closesocket(static_cast<SOCKET>(descriptor));
#else
            ::close(static_cast<int>(descriptor));
#endif
            socket->deleteLater();
            return;
        }
        if (!make_room_for(socket->peerAddress())) {
            socket->abort();
            socket->deleteLater();
            return;
        }
        socket->setSslConfiguration(tls_);
        adopt(socket, std::nullopt, {}, false);
        socket->startServerEncryption();
    };
}

void Link::add_library(SyncedLibrary library)
{
    remove_library(library.uid);
    const auto uid = library.uid;
    if (library.files == nullptr) {
        library.files = own_files_.insert_or_assign(uid, std::make_unique<LibraryStore>(uid, library.store))
                            .first->second.get();
    }
    libraries_.push_back(std::move(library));
    for (auto* peer : peers_) {
        peer->library_added(uid);
    }
    // What its files say of themselves is read there: each connection says then what
    // is here.
    files(uid)->refresh(this, [this, uid] { library_changed(uid); });
}

void Link::remove_library(const std::string& uid)
{
    for (auto* peer : peers_) {
        peer->library_removed(uid);
    }
    std::erase_if(libraries_, [&](const SyncedLibrary& lib) { return lib.uid == uid; });
    own_files_.erase(uid);
    shared_.owed_media.erase(uid);
    shared_.heard_waits.erase(uid);
    shared_.given_twice.erase(uid);
    shared_.fetches.forget(uid);
    std::erase_if(shared_.said_too_large, [&](const auto& file) { return std::get<1>(file) == uid; });
    share_media_soon();  // room, for the others' files
}

bool Link::listen(const QHostAddress& address, quint16 port)
{
    const bool listening = server_.listen(address, port);
    shared_.listening_port = server_.serverPort();
    // Those connected already hear where it is now.
    if (shared_.share_address) {
        for (auto* peer : peers_) {
            peer->share_address_changed();
        }
    }
    return listening;
}

quint16 Link::port() const
{
    return server_.serverPort();
}

Peer* Link::connect_to(const QString& host, quint16 port, std::optional<crypto::PublicKey> expected,
                       std::vector<Joining> joining)
{
    if (expected) {
        if (auto* peer = peer_with(*expected)) {
            for (auto& j : joining) {
                peer->join(std::move(j));
            }
            return peer;
        }
    }
    return open_to(host, port, std::move(expected), std::move(joining), false);
}

Peer* Link::open_to(const QString& host, quint16 port, std::optional<crypto::PublicKey> expected,
                    std::vector<Joining> joining, bool replaces)
{
    auto* socket = new QSslSocket;
    socket->setSslConfiguration(tls_);
    Peer* peer = adopt(socket, std::move(expected), std::move(joining), true);
    if (replaces) {
        peer->set_replaces();
    }
    socket->connectToHostEncrypted(host, port);
    return peer;
}

Peer* Link::connect_to_pair(const QString& host, quint16 port)
{
    auto* socket = new QSslSocket;
    socket->setSslConfiguration(tls_);
    Peer* peer = adopt(socket, std::nullopt, {}, true);
    peer->set_pairing();
    socket->connectToHostEncrypted(host, port);
    return peer;
}

Peer* Link::connect_instead(const QString& host, quint16 port, const crypto::PublicKey& key)
{
    return open_to(host, port, key, {}, true);
}

Peer* Link::peer_with(const crypto::PublicKey& key) const
{
    Peer* on_its_way = nullptr;
    for (auto* peer : peers_) {
        if (peer->is_closed() || !(peer->key() == key || (!peer->key() && peer->expected() == key))) {
            continue;
        }
        if (peer->ready()) {
            return peer;
        }
        if (on_its_way == nullptr) {
            on_its_way = peer;
        }
    }
    return on_its_way;
}

bool Link::make_room_for(const QHostAddress& address)
{
    Peer* longest = nullptr;  // peers_ is in the order they came
    int waiting = 0;
    int from_there = 0;
    for (auto* peer : peers_) {
        if (peer->is_closed() || peer->outgoing() || peer->admitted()) {
            continue;
        }
        if (longest == nullptr) {
            longest = peer;
        }
        ++waiting;
        if (same_source(peer->address(), address)) {
            ++from_there;
        }
    }
    if (from_there >= k_max_unadmitted_per_address) {
        return false;
    }
    if (waiting >= k_max_unadmitted) {
        longest->close(QStringLiteral("Too many connections waiting: the longest gave way"));
    }
    return true;
}

Peer* Link::adopt(QSslSocket* socket, std::optional<crypto::PublicKey> expected,
                  std::vector<Joining> joining, bool outgoing)
{
    auto* peer = new Peer(socket, me_, libraries_, shared_, std::move(expected),
                          std::move(joining), outgoing, this);
    peers_.push_back(peer);
    connect(peer, &Peer::stored, this, &Link::stored);
    connect(peer, &Peer::media_gone, this, &Link::media_gone);
    connect(peer, &Peer::media_wanted, this, &Link::share_media_soon);
    connect(peer, &Peer::logged, this, &Link::logged);
    connect(peer, &Peer::let_go, this, [this, peer](const std::string& uid) {
        for (auto* other : peers_) {
            if (other != peer) {
                other->fetch_more(uid);
            }
        }
        share_media_soon();  // room here, for another library's files
        emit not_there(uid);
    });
    connect(peer, &Peer::media_done, this, [this, peer](const std::string& uid, const std::string& path) {
        // First, so that what the library says is missing no longer has it
        // when the others look.
        emit media_stored(uid, path);
        for (auto* other : peers_) {
            if (other != peer) {
                other->media_arrived(uid, path);
            }
        }
    });
    connect(peer, &Peer::became_ready, this, [this, peer] {
        keep_one(peer);
        if (!peer->is_closed()) {
            emit peer_ready(peer);
        }
    });
    connect(peer, &Peer::introductions_asked, this, &Link::introduce);
    connect(peer, &Peer::introduced, this,
            [this, peer](const std::string& uid, const std::string& fingerprint, const std::string& address) {
                if (peer->key()) {
                    emit introduced(uid, peer->key()->fingerprint(), fingerprint, address);
                }
            });
    connect(peer, &Peer::refused, this, &Link::refused);
    connect(peer, &Peer::not_yet, this, &Link::not_yet);
    connect(peer, &Peer::opening_read, this, [this, peer] { emit opening_read(peer); });
    connect(peer, &Peer::left_out, this, [this, peer](const std::string& uid) { emit left_out(peer, uid); });
    connect(peer, &Peer::update_asked, this,
            [this, peer](const std::string& version) { emit update_asked(peer, version); });
    connect(peer, &Peer::name_set, this, &Link::name_set);
    connect(peer, &Peer::update_settings_set, this, &Link::update_settings_set);
    connect(peer, &Peer::update_check_asked, this, &Link::update_check_asked);
    connect(peer, &Peer::pairing_ready, this, [this, peer] { emit pairing_ready(peer); });
    connect(peer, &Peer::pairing_message, this,
            [this, peer](const nlohmann::json& message) { emit pairing_message(peer, message); });
    connect(peer, &Peer::signage_status, this,
            [this, peer](const std::string& uid, const SignageStatus& status, bool direct) {
                emit signage_status(peer, uid, status, direct);
            });
    connect(peer, &Peer::progress, this, &Link::progress);
    connect(peer, &Peer::heard, this, &Link::heard_from);
    connect(peer, &Peer::files_coming, this, &Link::files_coming);
    connect(peer, &Peer::closed, this, [this, peer](const QString& why) {
        std::erase(peers_, peer);
        // A sync may have waited to hear what it has. By name: a sync that begins may
        // share a library anew.
        std::vector<std::string> uids;
        for (const auto& lib : libraries_) {
            uids.push_back(lib.uid);
        }
        for (const auto& uid : uids) {
            emit heard_from(uid);
        }
        // Back by another connection, it is introduced to the others again.
        if (peer->key()) {
            for (auto* other : peers_) {
                other->forget_introduced(*peer->key());
            }
        }
        // What it was fetching, another may fetch.
        for (const auto& uid : shared_.fetches.release_all(peer)) {
            fetch_more(uid);
        }
        share_media_soon();
        peer->deleteLater();
        emit peer_closed(peer, why);
    });
    return peer;
}

void Link::stored(const std::string& uid)
{
    // Every peer hears what we have now: the others, to fetch it from us;
    // the one it came from, to know it came through (``Peer::their_last``).
    for (auto* each : peers_) {
        each->library_changed(uid);
    }
    emit store_changed(uid);
    // The member list may name another of those connected now. Last: the
    // list may be one that cannot be read for a moment.
    introduce(uid);
}

void Link::logged(const std::string& uid)
{
    // As for any file: every peer hears what we have now.
    for (auto* each : peers_) {
        each->library_changed(uid);
    }
    emit log_stored(uid);
}

LibraryStore* Link::files(const std::string& uid) const
{
    const auto lib = std::ranges::find(libraries_, uid, &SyncedLibrary::uid);
    return lib != libraries_.end() ? lib->files : nullptr;
}

void Link::keep_one(Peer* fresh)
{
    const auto& fresh_key = fresh->key();
    if (!fresh_key) {
        return;  // not ready: no key to be the same as another's
    }
    for (auto* other : peers_) {
        if (other == fresh || other->is_closed() || !other->ready() || other->key() != fresh_key) {
            continue;
        }
        Peer* keep = fresh;  // it replaces the other, or two made the same way: the newer
        const bool takes_over = fresh->replaces() && !other->replaces();
        if (!takes_over && fresh->outgoing() != other->outgoing()) {
            const bool lower_here = me_.key.public_key().fingerprint() < fresh_key->fingerprint();
            keep = fresh->outgoing() == lower_here ? fresh : other;
        }
        Peer* drop = keep == fresh ? other : fresh;
        for (const auto& j : drop->joining()) {
            keep->join(j);
        }
        drop->close(QStringLiteral("Connected to that computer already"));
        return;
    }
}

void Link::library_changed(const std::string& uid)
{
    // Every peer hears at once: the view holds what changed, so one taken
    // off the list is served nothing more from now.
    for (auto* peer : peers_) {
        peer->library_changed(uid);
    }
}

void Link::wait_for_writes()
{
    shared_.pieces.waitForDone();
    shared_.checks.waitForDone();
    // What a closing connection held is written there.
    shared_.files.waitForDone();
    // Entries asked for are read there: none holds a file open once this returns.
    shared_.entries.waitForDone();
    // What came is written through each library's worker.
    for (const auto& lib : libraries_) {
        lib.files->wait_for_writes();
    }
}

bool Link::busy() const
{
    // What a closed connection was putting in the store is the link's until
    // it is in.
    return sharing_media_ || !shared_.parts_at_work.empty() || shared_.storing > 0
           || shared_.fetches.any(shared_.fetches.link())
           || std::ranges::any_of(peers_, [](const Peer* p) { return p->busy(); })
           || std::ranges::any_of(libraries_, [](const SyncedLibrary& lib) { return lib.files->busy(); });
}

bool Link::moving(const std::string& library) const
{
    return std::ranges::any_of(peers_, [&](const Peer* p) { return p->ready() && p->moving(library); });
}

std::set<std::string> Link::media_coming(const std::string& library) const
{
    std::set<std::string> out;
    for (const auto* peer : peers_) {
        if (peer->ready()) {
            out.merge(peer->media_coming(library));
        }
    }
    return out;
}

std::map<std::string, Arriving> Link::media_arriving(const std::string& library) const
{
    std::map<std::string, Arriving> out;
    for (const auto* peer : peers_) {
        if (peer->ready()) {
            out.merge(peer->media_arriving(library));
        }
    }
    return out;
}

std::set<std::string> Link::media_going(const std::string& library) const
{
    std::set<std::string> out;
    for (const auto* peer : peers_) {
        if (peer->ready()) {
            out.merge(peer->media_going(library));
        }
    }
    return out;
}

std::string Link::trouble(const std::string& library) const
{
    return shared_.fetches.trouble(library);
}

std::string Link::failing(const std::string& library) const
{
    const bool shared = std::ranges::any_of(
        peers_, [&](const Peer* peer) { return peer->ready() && peer->libraries().contains(library); });
    return shared ? shared_.fetches.failing(library) : std::string();
}

bool Link::nobody_has(const std::string& library, const std::string& path) const
{
    bool asked = false;
    for (const auto* peer : peers_) {
        if (!peer->ready() || peer->is_closed() || !peer->libraries().contains(library)) {
            continue;
        }
        // One still getting it has not got it, but it is not lost.
        if (!peer->said_missing(library, path) || peer->says_coming(library, path)) {
            return false;
        }
        asked = true;
    }
    return asked;
}

std::int64_t Link::library_size(const std::string& library) const
{
    std::int64_t size = 0;
    for (const auto* peer : peers_) {
        if (peer->ready() && !peer->is_closed()) {
            size = std::max(size, peer->library_size(library));
        }
    }
    return size;
}

std::optional<std::string> Link::coming_through(const std::string& library, const std::string& path) const
{
    for (const auto* peer : peers_) {
        if (peer->ready() && !peer->is_closed() && peer->says_coming(library, path)) {
            return peer->name();
        }
    }
    return std::nullopt;
}

void Link::fetch_more(const std::string& library)
{
    for (auto* peer : peers_) {
        peer->fetch_more(library);
    }
}

void Link::set_share_address(bool share)
{
    if (share == shared_.share_address) {
        return;
    }
    shared_.share_address = share;
    for (auto* peer : peers_) {
        peer->share_address_changed();
    }
}

void Link::share_signage_status()
{
    for (auto* peer : peers_) {
        peer->share_signage_status();
    }
}

void Link::introduce(const std::string& library)
{
    const auto lib = std::ranges::find(libraries_, library, &SyncedLibrary::uid);
    const auto asks = [&](const Peer* p) { return p->ready() && p->asks_introductions(library).has_value(); };
    // The list is read only when there are two to introduce.
    if (lib == libraries_.end() || std::ranges::count_if(peers_, asks) < 2) {
        return;
    }
    // Members only, as this computer's list has them: a computer joining, or
    // one removed, learns where nobody is. Nobody while it cannot be read now:
    // they ask again.
    const auto view = lib->files->view();
    if (view->members.now() == nullptr) {
        return;
    }
    const auto& list = *view->members.now();
    const auto& is_local = shared_.is_local ? shared_.is_local : is_local_address;
    struct Asking {
        Peer* peer = nullptr;
        crypto::PublicKey key;
        std::string address;
        /// It holds the library: not a signage machine.
        bool holds = true;
    };
    std::vector<Asking> asking;
    for (auto* peer : peers_) {
        if (!peer->ready() || peer->is_closed() || !peer->key()) {
            continue;
        }
        const auto port = peer->asks_introductions(library);
        const auto on = list.on_list(*peer->key());
        if (!port || on.empty()) {
            continue;
        }
        // Never an address of this place's own networks to another network.
        if (is_local(plain_address(peer->address()))) {
            continue;
        }
        asking.push_back({peer, *peer->key(), address_and_port(peer->address(), *port),
                          std::ranges::any_of(on, [](const sync::Member* m) { return sync::holds_library(m->role); })});
    }
    // Two signage machines are never introduced: they never connect.
    for (const auto& a : asking) {
        for (const auto& b : asking) {
            if (a.peer != b.peer && (a.holds || b.holds)) {
                a.peer->introduce(library, b.key, b.address);
            }
        }
    }
}

void Link::set_upload_cap(std::int64_t bytes_per_second)
{
    if (bytes_per_second == shared_.upload.rate()) {
        return;
    }
    shared_.upload.set_rate(bytes_per_second);
    for (auto* peer : peers_) {
        peer->upload_cap_changed();
    }
}

void Link::measure_routes()
{
    const auto now = shared_.now();
    const double seconds = std::chrono::duration<double>(now - measured_).count();
    if (seconds <= 0) {
        return;  // a clock the tests hold still
    }
    measured_ = now;
    for (auto* peer : peers_) {
        if (peer->ready()) {
            peer->measure(seconds);
        }
    }
}

void Link::share_media_soon()
{
    if (std::exchange(sharing_media_, true)) {
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this] {
            sharing_media_ = false;
            contained("The media still to come was not asked for:", [this] { share_media(); });
        },
        Qt::QueuedConnection);
}

std::vector<db::MediaDigest> Link::media_owed(const SyncedLibrary& lib)
{
    std::vector<db::MediaDigest> out;
    const auto owed = shared_.owed_media.find(lib.uid);
    if (owed == shared_.owed_media.end()) {
        return out;
    }
    auto room = lib.media_room ? lib.media_room() : std::int64_t{-1};
    std::erase_if(owed->second, [&](const auto& entry) {
        const auto& digest = entry.second;
        std::error_code ec;
        if (std::filesystem::exists(lib.media / digest.path, ec)) {
            return true;
        }
        if (room >= 0) {
            // Fetched only if the library finds room for it.
            if (digest.size > room) {
                return true;
            }
            room -= digest.size;
        }
        out.push_back(digest);
        return false;
    });
    return out;
}

void Link::share_media()
{
    MediaPlanAsk ask{.table = shared_.fetches,
                     .at_work = shared_.parts_at_work,
                     .sources = {},
                     .wanted = {},
                     .on_way = {},
                     .now = shared_.now()};
    for (const auto* peer : peers_) {
        if (auto source = peer->media_source()) {
            ask.sources.push_back(*std::move(source));
        }
    }
    // A library may be missing thousands: not looked through while there is no
    // room. A file that comes makes some.
    if (std::ranges::none_of(ask.sources, [](const MediaSource& s) { return s.files < k_media_at_once; })) {
        return;
    }
    for (const auto* peer : peers_) {
        std::ranges::move(peer->media_waited_for(), std::back_inserter(ask.wanted));
        std::ranges::move(peer->media_on_way(), std::back_inserter(ask.on_way));
    }
    for (const auto& lib : libraries_) {
        ask.wanted.push_back({lib.uid, media_owed(lib)});
    }
    for (const auto& lib : libraries_) {
        if (lib.missing_media) {
            ask.wanted.push_back({lib.uid, lib.missing_media()});
        }
    }

    // A connection may close as it is asked, and is gone from ``peers_`` then.
    const auto connection = [this](FetchTable::Owner owner) -> Peer* {
        const auto it = std::ranges::find_if(peers_, [&](const Peer* peer) { return peer == owner; });
        return it != peers_.end() ? *it : nullptr;
    };
    std::map<std::pair<FetchTable::Owner, std::string>, std::vector<db::MediaDigest>> to_ask;
    for (auto& give : plan_media(std::move(ask))) {
        if (auto* from = connection(give.from)) {
            from->let_go_of_media(give.library, give.file.path);
        }
        to_ask[{give.of, give.library}].push_back(std::move(give.file));
    }
    for (const auto& [to, files] : to_ask) {
        if (auto* peer = connection(to.first)) {
            peer->ask_media(to.second, files);
        }
    }
}

void Link::set_paused(bool paused)
{
    if (shared_.paused == paused) {
        return;
    }
    shared_.paused = paused;
    for (auto* peer : peers_) {
        peer->pause_changed();
    }
}

bool Link::others_lack_own()
{
    return std::ranges::any_of(peers_, [this](Peer* peer) {
        return peer->ready() && std::ranges::any_of(libraries_, [peer](const SyncedLibrary& lib) {
                   return peer->lacks_own(lib.uid);
               });
    });
}

bool Link::others_yet_to_say() const
{
    return std::ranges::any_of(peers_, [this](const Peer* peer) {
        return peer->ready() && std::ranges::any_of(libraries_, [peer](const SyncedLibrary& lib) {
                   return peer->yet_to_say(lib.uid);
               });
    });
}

bool Link::none_to_come(const std::string& library, bool records_only)
{
    const auto* files = this->files(library);
    if (files == nullptr) {
        return false;
    }
    // Nor while what is here is not known, or a record that came could not be kept.
    // A media file that could not is missing, and holds nothing back; nor does the log.
    const auto view = files->view();
    if (view->members.now() == nullptr || !view->unlisted.empty() || !view->labeled || view->damaged
        || shared_.fetches.has_trouble(library, {"media/", "log/"})) {
        return false;
    }
    bool told = false;
    for (auto* peer : peers_) {
        if (!peer->ready() || peer->is_closed()) {
            continue;
        }
        if (peer->coming(library, records_only)) {
            return false;
        }
        told = told || (peer->holds_both(library) && peer->told(library) && !shared_.fetches.quiet(library, peer));
    }
    return told;
}

bool Link::settled(const std::string& library)
{
    return none_to_come(library, true);
}

bool Link::has_all_of(const std::string& library)
{
    return none_to_come(library, false);
}

HeardOf Link::heard(const std::string& library)
{
    HeardOf out;
    for (auto* peer : peers_) {
        if (!peer->ready() || peer->is_closed() || !peer->libraries().contains(library)) {
            continue;
        }
        out.connected = out.connected || peer->holds_both(library);
        out.yet_to_say = out.yet_to_say || peer->awaited(library);
        peer->hear(library, out.heard);
    }
    if (const auto waits = shared_.heard_waits.find(library); waits != shared_.heard_waits.end()) {
        for (const auto& [by, counts] : waits->second) {
            sync::raise(out.heard.waits, counts);
        }
    }
    if (const auto twice = shared_.given_twice.find(library); twice != shared_.given_twice.end()) {
        out.heard.given_twice = twice->second;
    }
    out.heard.settled = settled(library);
    return out;
}

}  // namespace seventhslide::link
