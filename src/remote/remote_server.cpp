#include <seventhslide/remote/remote_server.hpp>

#include "remote_failure_internal.hpp"

#include <seventhslide/remote/remote_http_util.hpp>
#include <seventhslide/remote/remote_protocol.hpp>
#include <seventhslide/util/find.hpp>

#include <QHostAddress>
#include <QHttpServer>
#include <QHttpServerRequest>
#include <QHttpServerWebSocketUpgradeResponse>
#include <QLoggingCategory>
#include <QPointer>
#include <QRandomGenerator>
#include <QStringList>
#include <QTcpServer>
#include <QUrlQuery>
#include <QWebSocket>

#include <algorithm>
#include <bitset>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::remote {

namespace {

Q_LOGGING_CATEGORY(lc_api, "seventhslide.api", QtInfoMsg)

/// How often a wrong token from one address is logged, at most: a program
/// left with a revoked token may ask every second.
constexpr std::chrono::minutes k_wrong_token_log_interval{1};
/// How long an upgrade that was let in may take to become its socket.
constexpr std::chrono::seconds k_admission_life{10};

/// A connection's address and port, which its upgrade request and the
/// socket made from it share.
QString peer_key(const QHostAddress& address, quint16 port)
{
    return address.toString() + QLatin1Char('#') + QString::number(port);
}

/// Patch coalescing window. One service open marks six sections and fires
/// sessionChanged several times; this turns that into a single broadcast.
constexpr int k_flush_interval_ms = 50;

/// Run a slot body that reads the bridge. Slots are called from the event
/// loop, where an escaping exception terminates the process, so a failure is
/// logged and that one delivery is skipped instead.
template <typename Fn>
void guarded(const char* what, Fn&& fn) noexcept
{
    try {
        fn();
    } catch (...) {
        log_failure(what);
    }
}

} // namespace

RemoteServer::RemoteServer(IRemoteBridge& bridge, QObject* parent)
    : QObject(parent)
    , bridge_(bridge)
{
    boot_ = QString::number(QRandomGenerator::system()->generate64(), 16).toStdString();
    flush_timer_.setSingleShot(true);
    flush_timer_.setInterval(k_flush_interval_ms);
    // Two at a time: a phone and a tablet asking for a new frame's preview.
    encode_pool_.setMaxThreadCount(2);
    connect(&flush_timer_, &QTimer::timeout, this, &RemoteServer::flush_dirty);
    connect(&beat_timer_, &QTimer::timeout, this, &RemoteServer::beat);
    connect(&render_timer_, &QTimer::timeout, this, &RemoteServer::render_waiting);
}

RemoteServer::~RemoteServer()
{
    stop();
}

bool RemoteServer::start(const Config& cfg)
{
    stop();
    cfg_ = cfg;
    last_error_.clear();
    auth_.set_pin(cfg.pin);
    // Started with the web remote off, as set_web_remote(false) leaves it:
    // the phones' sign-ins end, and do not come back with it.
    if (!cfg.web_remote) {
        auth_.forget_tokens();
    }
    auth_.set_token_ttl(cfg.token_ttl);
    cfg_.render_burst = std::max(cfg_.render_burst, 1);
    cfg_.render_interval = std::max(cfg_.render_interval, std::chrono::milliseconds{1});
    render_tokens_ = cfg_.render_burst;
    render_refilled_ = std::chrono::steady_clock::now();
    render_timer_.setInterval(cfg_.render_interval);

    http_ = std::make_unique<QHttpServer>();
    register_routes();

    http_->addWebSocketUpgradeVerifier(
        http_.get(), [this](const QHttpServerRequest& request) {
            if (request.url().path() != QLatin1String("/api/v1/ws")) {
                return QHttpServerWebSocketUpgradeResponse::passToNext();
            }
            // The upgrade is the authentication step: an accepted socket is
            // already who it is, until its sign-in ends or its token is
            // revoked; or it is let in only to send its token.
            // A socket arrives just after its upgrade is let in; one that has
            // not by now never will (its handshake failed), and is forgotten,
            // so no one can fill this with upgrades that go nowhere.
            const auto now = std::chrono::steady_clock::now();
            admitted_.removeIf([now](QHash<QString, Admitted>::iterator it) {
                return now - it->at > k_admission_life;
            });
            std::optional<Admitted> admitted = admit_upgrade(request);
            if (!admitted) {
                return QHttpServerWebSocketUpgradeResponse::deny();
            }
            admitted->sender = http::sender_key(request.remoteAddress());
            admitted->at = now;
            admitted_.insert(peer_key(request.remoteAddress(), request.remotePort()),
                             std::move(*admitted));
            if (tcp_ != nullptr) {
                tcp_->hand_over(request.remoteAddress(), request.remotePort());
            }
            return QHttpServerWebSocketUpgradeResponse::accept();
        });

    connect(http_.get(), &QHttpServer::newWebSocketConnection, this,
            &RemoteServer::on_new_web_socket_connection);

    // Every route checks the address again; this closes a connection from
    // elsewhere before QHttpServer reads any of it.
    auto tcp = std::make_unique<Listener>(cfg_.limits.http, &http::is_private_address);
    if (!tcp->listen(QHostAddress::Any, cfg.port)) {
        last_error_ = tr("Could not listen on port %1: %2")
                          .arg(cfg.port)
                          .arg(tcp->errorString());
        http_.reset();
        return false;
    }
    cfg_.port = tcp->serverPort();
    // Out of open files (EMFILE), QTcpServer pauses accepting for good: the
    // remote would stop answering until the app restarts. Try again in a
    // second (the timer goes with the server).
    QTcpServer* listener = tcp.get();
    connect(listener, &QTcpServer::acceptError, listener, [listener](QAbstractSocket::SocketError) {
        QTimer::singleShot(1000, listener, [listener] { listener->resumeAccepting(); });
    });
    tcp_ = tcp.get();
    if (!http_->bind(tcp.release())) {
        last_error_ = tr("Could not bind the HTTP server to port %1.").arg(cfg_.port);
        tcp_ = nullptr;
        http_.reset();
        return false;
    }

    running_ = true;
    revision_ = 0;
    beat_timer_.start(cfg_.limits.ping_interval);
    Q_EMIT runningChanged();
    return true;
}

void RemoteServer::stop()
{
    flush_timer_.stop();
    beat_timer_.stop();
    dirty_.clear();
    pending_events_.clear();
    const bool listened =
        std::ranges::any_of(clients_, [](const Client& c) { return c.events.any(); });
    for (Client& c : clients_) {
        c.socket->disconnect(this);
        c.socket->close();
        c.socket->deleteLater();
    }
    clients_.clear();
    for (QWebSocket* socket : awaiting_token_) {
        socket->disconnect(this);
        socket->close();
        socket->deleteLater();
    }
    awaiting_token_.clear();
    admitted_.clear();
    thumbs_.clear();
    waiting_.clear();  // their connections are gone with http_
    render_queue_.clear();
    render_timer_.stop();
    ++thumb_generation_;
    http_.reset();
    tcp_ = nullptr;
    if (running_) {
        running_ = false;
        Q_EMIT runningChanged();
    }
    if (listened) {
        Q_EMIT eventsWantedChanged();
    }
}

int RemoteServer::client_count() const
{
    return static_cast<int>(clients_.size());
}

void RemoteServer::set_pin(const QString& pin)
{
    // Settings are saved for many reasons; the same PIN again changes
    // nothing, and every signed-in device stays.
    if (!auth_.set_pin(pin)) {
        return;
    }
    // Sign-ins are gone; drop every web remote the new PIN no longer admits.
    if (!auth_.open_access()) {
        admitted_.removeIf([](QHash<QString, Admitted>::iterator it) {
            return it.value().access.kind == Access::Kind::Remote;
        });
        close_remote(QWebSocketProtocol::CloseCodeNormal, {});
    }
}

void RemoteServer::set_web_remote(bool on)
{
    cfg_.web_remote = on;
    if (on) {
        return;
    }
    auth_.forget_tokens();
    admitted_.removeIf([](QHash<QString, Admitted>::iterator it) {
        return it.value().access.kind == Access::Kind::Remote;
    });
    close_remote(QWebSocketProtocol::CloseCodePolicyViolated, QStringLiteral("The web remote is off"));
}

void RemoteServer::set_tokens(Tokens tokens)
{
    tokens_ = std::move(tokens);
}

void RemoteServer::tokens_changed()
{
    admitted_.removeIf([this](QHash<QString, Admitted>::iterator it) {
        const Access& access = it.value().access;
        return access.token && !token_live(access.token->id);
    });
    // Closing a socket may drop its client at once, so not while walking
    // clients_.
    std::vector<QPointer<QWebSocket>> revoked;
    for (const Client& c : clients_) {
        if (c.access.token && !token_live(c.access.token->id)) {
            revoked.emplace_back(c.socket);
        }
    }
    for (const QPointer<QWebSocket>& socket : revoked) {
        if (socket != nullptr) {
            socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                          QStringLiteral("Token revoked"));
        }
    }
}

bool RemoteServer::token_live(std::string_view id) const
{
    return tokens_.live && tokens_.live(id);
}

std::optional<TokenGrant> RemoteServer::grant_for(std::string_view secret, const QHostAddress& from)
{
    std::optional<TokenGrant> grant;
    if (!secret.empty() && tokens_.find) {
        grant = tokens_.find(secret);
    }
    if (grant) {
        if (tokens_.used) {
            tokens_.used(grant->id);
        }
        return grant;
    }
    // Not counted against the PIN: a program left with a revoked token must
    // not lock the phones out. Logged, but not every time it asks.
    const auto now = std::chrono::steady_clock::now();
    wrong_token_logged_.removeIf(
        [now](QHash<QString, std::chrono::steady_clock::time_point>::iterator it) {
            return now - it.value() >= k_wrong_token_log_interval;
        });
    // By sender: an IPv6 host has a /64 of addresses to ask from.
    const QString address = http::sender_key(from);
    if (!wrong_token_logged_.contains(address)) {
        wrong_token_logged_.insert(address, now);
        qCWarning(lc_api).noquote() << "Refused a token this computer did not give, or revoked, from"
                                    << address;
    }
    return std::nullopt;
}

void RemoteServer::close_remote(QWebSocketProtocol::CloseCode code, const QString& reason)
{
    // Closing a socket may drop its client at once, so not while walking
    // clients_.
    std::vector<QPointer<QWebSocket>> sockets;
    for (const Client& c : clients_) {
        if (c.access.kind == Access::Kind::Remote) {
            sockets.emplace_back(c.socket);
        }
    }
    for (const QPointer<QWebSocket>& socket : sockets) {
        if (socket != nullptr) {
            socket->close(code, reason);
        }
    }
}

void RemoteServer::mark_dirty(Section s)
{
    if (!running_ || clients_.empty()) {
        return;
    }
    dirty_.insert(static_cast<int>(s), true);
    if (!flush_timer_.isActive()) {
        flush_timer_.start();
    }
}

void RemoteServer::mark_all_dirty()
{
    for (const Section s : all_sections()) {
        mark_dirty(s);
    }
}

void RemoteServer::flush_now()
{
    flush_timer_.stop();
    flush_dirty();
}

void RemoteServer::flush_dirty()
{
    if (!running_) {
        return;
    }
    bool patched = true;
    if (!dirty_.isEmpty()) {
        patched = false;
        guarded("patch", [this, &patched] {
            broadcast_dirty();
            patched = true;
        });
        dirty_.clear();
    }
    // An event goes only after the state that shows it: with no patch, it
    // would tell of what its listeners cannot see, so it is dropped.
    if (patched) {
        send_pending_events();
    } else {
        pending_events_.clear();
    }
}

bool RemoteServer::wants(Event event) const
{
    const auto bit = static_cast<std::size_t>(event);
    return std::ranges::any_of(clients_, [bit](const Client& c) {
        return c.socket != nullptr && c.greeted && c.events.test(bit);
    });
}

void RemoteServer::send_event(Event event, const nlohmann::json& data)
{
    if (!running_ || !wants(event)) {
        return;
    }
    // Only those that listen now: one that subscribes before the flush
    // hears nothing from before it did.
    const auto bit = static_cast<std::size_t>(event);
    PendingEvent pending{event, QString::fromStdString(protocol::event_frame(event, data).dump()),
                         {}};
    for (const Client& c : clients_) {
        if (c.socket != nullptr && c.greeted && c.events.test(bit)) {
            pending.to.emplace_back(c.socket);
        }
    }
    pending_events_.push_back(std::move(pending));
    // The event goes after the patch that shows it, whoever else marked
    // what, and when: a section that did not change for a client is not
    // sent to it again.
    mark_all_dirty();
}

void RemoteServer::send_pending_events()
{
    // Taken first: a socket that fails as it is written to may drop its
    // client at once.
    const std::vector<PendingEvent> events = std::exchange(pending_events_, {});
    for (const PendingEvent& pending : events) {
        const auto bit = static_cast<std::size_t>(pending.event);
        for (const QPointer<QWebSocket>& socket : pending.to) {
            const Client* c = socket != nullptr ? find(socket.data()) : nullptr;
            if (c != nullptr && c->events.test(bit)) {
                socket->sendTextMessage(pending.text);
            }
        }
    }
}

void RemoteServer::broadcast_dirty()
{
    // Each client sees the sections through its own tab, so each gets its
    // own patch: what changed for it since it was last sent. Clients on the
    // same tab share one read of each section, and its hash.
    struct Read {
        nlohmann::json body;
        std::size_t hash = 0;
    };
    std::map<std::pair<int, std::string>, Read> read;
    bool sent = false;
    for (Client& c : clients_) {
        if (!c.greeted) {
            continue;
        }
        bridge_.settle(c.view);
        // Everything that can throw (reading the bridge) happens before this
        // client's hashes are touched: a section only counts as sent once the
        // frame carrying it has been built.
        nlohmann::json sections = nlohmann::json::object();
        std::vector<std::pair<int, std::size_t>> sent_hashes;
        for (const Section s : sections_of(c.access)) {
            const int key = static_cast<int>(s);
            if (!dirty_.value(key, false)) {
                continue;
            }
            auto [it, fresh] = read.try_emplace({key, c.view.stack});
            if (fresh) {
                it->second.body = bridge_.section(s, c.view);
                it->second.hash = std::hash<std::string>{}(it->second.body.dump());
            }
            const std::size_t hash = it->second.hash;
            if (c.last_hash.value(key, 0) == hash) {
                continue;  // marked, but identical to what this client has
            }
            sent_hashes.emplace_back(key, hash);
            sections[std::string(section_name(s))] = it->second.body;
        }
        if (sections.empty()) {
            continue;
        }
        for (const auto& [key, hash] : sent_hashes) {
            c.last_hash.insert(key, hash);
        }
        if (!sent) {
            ++revision_;
            sent = true;
        }
        send_json(c.socket, nlohmann::json{
                                {"type", "patch"}, {"rev", revision_}, {"sections", std::move(sections)}});
    }
}

std::optional<RemoteServer::Admitted> RemoteServer::admit_upgrade(const QHttpServerRequest& request)
{
    if (!http::is_private_address(request.remoteAddress())) {
        return std::nullopt;
    }
    // A program that sends its token on the upgrade (a browser cannot):
    // from any page, by any name of this computer's.
    if (const auto secret = http::bearer_token(request)) {
        std::optional<TokenGrant> grant = grant_for(*secret, request.remoteAddress());
        if (!grant) {
            return std::nullopt;
        }
        return Admitted{Access{Access::Kind::Token, std::move(grant)}, {}};
    }
    if (cfg_.web_remote && peer_allowed(request) && http::same_origin(request)) {
        const QString sign_in = http::token_from(request);
        if (auth_.open_access() || auth_.valid_token(sign_in)) {
            return Admitted{Access{Access::Kind::Remote, std::nullopt}, sign_in};
        }
    }
    // Anyone else on the network may send a token as its first message:
    // a page on another site that holds one, or a program on a computer
    // whose web remote has a PIN or is off. Nothing is sent it until then.
    if (!room_to_wait(http::sender_key(request.remoteAddress()))) {
        return std::nullopt;
    }
    return Admitted{};
}

void RemoteServer::on_new_web_socket_connection()
{
    while (http_ && http_->hasPendingWebSocketConnections()) {
        QWebSocket* socket = http_->nextPendingWebSocketConnection().release();
        socket->setParent(this);
        // A frame or message over this closes the socket
        // (CloseCodeTooMuchData) unread; Qt's own limit is 2 GiB.
        socket->setMaxAllowedIncomingMessageSize(protocol::k_max_client_message);
        socket->setMaxAllowedIncomingFrameSize(protocol::k_max_client_message);
        const auto admitted = admitted_.find(peer_key(socket->peerAddress(), socket->peerPort()));
        if (admitted == admitted_.end()) {
            // Its admission went meanwhile: its sign-in or its token ended.
            socket->close(QWebSocketProtocol::CloseCodePolicyViolated);
            socket->deleteLater();
            continue;
        }
        const Admitted who = *admitted;
        admitted_.erase(admitted);
        if (who.access.kind == Access::Kind::None) {
            wait_for_token(socket);
        } else {
            add_client(socket, who.access, who.sign_in);
        }
    }
}

void RemoteServer::add_client(QWebSocket* socket, Access access, const QString& sign_in)
{
    // Counted here, where each socket arrives: the handshake finishes after
    // the upgrade was let in, so several may be on their way.
    if (!room_for_socket(socket->peerAddress())) {
        socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                      QStringLiteral("Too many connections"));
        socket->deleteLater();
        return;
    }
    connect(socket, &QWebSocket::textMessageReceived, this,
            [this, socket](const QString& text) { on_text_message(socket, text); });
    connect(socket, &QWebSocket::disconnected, this, [this, socket]() { drop_client(socket); });
    connect(socket, &QWebSocket::pong, this,
            [this, socket](quint64, const QByteArray&) { heard(socket); });

    // A device that reconnects names the tab it had (the client keeps it
    // across a dropped connection or a reload); a new one starts on the
    // console's.
    Client client{socket, std::move(access)};
    client.may_auth = client.access.kind != Access::Kind::Token;
    client.view.stack =
        QUrlQuery(socket->requestUrl()).queryItemValue(QStringLiteral("tab")).toStdString();
    const bool remote = client.access.kind == Access::Kind::Remote;
    clients_.push_back(std::move(client));

    // A signed-in device's socket lasts as long as its sign-in: when that
    // expires, the socket closes and the device asks for the PIN again,
    // as its next request would. One let in before a PIN was set or
    // changed has none that is good now, and closes at once.
    if (remote) {
        close_when_expired(socket, sign_in);
    }
    Client* c = find(socket);
    if (c != nullptr && socket->state() == QAbstractSocket::ConnectedState) {
        greet(*c);
    }
}

bool RemoteServer::room_for_socket(const QHostAddress& address) const
{
    const QString key = http::address_key(address);
    const auto from_there = std::count_if(clients_.begin(), clients_.end(), [&](const Client& c) {
        return http::address_key(c.socket->peerAddress()) == key;
    });
    return std::cmp_less(clients_.size(), cfg_.limits.sockets)
           && from_there < cfg_.limits.sockets_per_address;
}

void RemoteServer::wait_for_token(QWebSocket* socket)
{
    // Counted again here, as clients are: several may be on their way.
    if (!room_to_wait(http::sender_key(socket->peerAddress()))) {
        socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                      QStringLiteral("Too many connections"));
        socket->deleteLater();
        return;
    }
    awaiting_token_.push_back(socket);
    connect(socket, &QWebSocket::textMessageReceived, this,
            [this, socket](const QString& text) { on_token_message(socket, text); });
    connect(socket, &QWebSocket::disconnected, this, [this, socket]() { drop_waiting(socket); });
    QTimer::singleShot(cfg_.limits.auth_wait, socket, [this, socket] {
        if (std::ranges::find(awaiting_token_, socket) != awaiting_token_.end()) {
            socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                          QStringLiteral("No token in time"));
        }
    });
}

bool RemoteServer::room_to_wait(const QString& sender) const
{
    // Counted by sender, as wrong PINs are: an IPv6 host has a /64 of
    // addresses to wait from. Those let in to wait whose sockets have not
    // arrived yet count too.
    qsizetype all = awaiting_token_.size();
    qsizetype from_there = std::ranges::count_if(awaiting_token_, [&](const QWebSocket* socket) {
        return http::sender_key(socket->peerAddress()) == sender;
    });
    for (const Admitted& pending : std::as_const(admitted_)) {
        if (pending.access.kind == Access::Kind::None) {
            ++all;
            from_there += pending.sender == sender ? 1 : 0;
        }
    }
    return all < cfg_.limits.waiting_sockets
           && from_there < cfg_.limits.waiting_sockets_per_sender;
}

void RemoteServer::on_token_message(QWebSocket* socket, const QString& text)
{
    if (std::erase(awaiting_token_, socket) == 0) {
        return;
    }
    socket->disconnect(this);
    const protocol::DecodedMessage decoded = protocol::decode_client_message(text.toStdString());
    std::optional<TokenGrant> grant;
    if (decoded.message && decoded.message->type == "auth") {
        grant = grant_for(decoded.message->token, socket->peerAddress());
    }
    if (!grant) {
        socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                      QStringLiteral("A token is needed first"));
        socket->deleteLater();
        return;
    }
    add_client(socket, Access{Access::Kind::Token, std::move(grant)}, {});
}

void RemoteServer::drop_waiting(QWebSocket* socket)
{
    if (std::erase(awaiting_token_, socket) != 0) {
        socket->deleteLater();
    }
}

void RemoteServer::close_when_expired(QWebSocket* socket, const QString& sign_in)
{
    // With no PIN now, every device may stay; and a token is not the PIN's.
    const Client* c = find(socket);
    if (auth_.open_access() || (c != nullptr && c->access.kind == Access::Kind::Token)) {
        return;
    }
    const auto left = auth_.token_remaining(sign_in);
    if (!left) {
        socket->close();
        return;
    }
    // Precise, and looked at again on waking: a coarse timer may fire up to
    // 5% early, half an hour before a 12-hour token runs out.
    QTimer::singleShot(std::chrono::ceil<std::chrono::milliseconds>(*left)
                           + std::chrono::milliseconds(1),
                       Qt::PreciseTimer, socket,
                       [this, socket, sign_in] { close_when_expired(socket, sign_in); });
}

void RemoteServer::beat()
{
    // Closing a socket may drop its client at once, so not while walking
    // clients_.
    std::vector<QPointer<QWebSocket>> gone;
    for (Client& c : clients_) {
        if (c.unanswered >= cfg_.limits.unanswered_pings) {
            gone.emplace_back(c.socket);
            continue;
        }
        ++c.unanswered;
        c.socket->ping();
        send_json(c.socket, protocol::tick_frame());
    }
    for (const QPointer<QWebSocket>& socket : gone) {
        if (socket != nullptr) {
            // A socket already unconnected says nothing when aborted.
            socket->abort();
            drop_client(socket);
        }
    }
}

void RemoteServer::heard(QWebSocket* socket)
{
    if (Client* c = find(socket)) {
        c->unanswered = 0;
    }
}

RemoteServer::Client* RemoteServer::find(QWebSocket* socket)
{
    return util::find_by(clients_, socket, &Client::socket);
}

void RemoteServer::drop_client(QWebSocket* socket)
{
    const Client* client = find(socket);
    if (client == nullptr) {
        return;
    }
    const bool listened = client->events.any();
    clients_.erase(clients_.begin() + (client - clients_.data()));
    socket->deleteLater();
    if (listened) {
        Q_EMIT eventsWantedChanged();
    }
}

void RemoteServer::greet(Client& c)
{
    nlohmann::json hello = protocol::hello_frame(boot_, cfg_.limits.ping_interval);
    if (c.access.token) {
        hello["scopes"] = scope_names(*c.access.token);
    }
    send_json(c.socket, hello);
    send_snapshot(c);
}

void RemoteServer::send_snapshot(Client& c)
{
    c.greeted = true;
    guarded("snapshot", [this, &c] {
        bridge_.settle(c.view);
        const std::vector<Section>& sections = sections_of(c.access);
        const nlohmann::json frame =
            protocol::snapshot_frame(bridge_, c.view, sections, revision_);
        // Re-baseline this client's diff table: everything in a snapshot is
        // now known-sent to it.
        c.last_hash.clear();
        for (const Section s : sections) {
            const auto& body = frame.at("sections").at(std::string(section_name(s)));
            c.last_hash.insert(static_cast<int>(s), std::hash<std::string>{}(body.dump()));
        }
        send_json(c.socket, frame);
    });
}

void RemoteServer::send_json(QWebSocket* socket, const nlohmann::json& msg)
{
    socket->sendTextMessage(QString::fromStdString(msg.dump()));
}

void RemoteServer::on_text_message(QWebSocket* socket, const QString& text)
{
    Client* client = find(socket);
    if (client == nullptr) {
        return;
    }
    client->unanswered = 0;
    // Only the first message may be a token.
    const bool may_auth = std::exchange(client->may_auth, false);

    const protocol::DecodedMessage decoded = protocol::decode_client_message(text.toStdString());
    if (!decoded.message) {
        send_json(socket, protocol::error_frame(decoded.error));
        return;
    }
    const protocol::ClientMessage& msg = *decoded.message;
    if (msg.type == "auth") {
        on_auth(*client, msg, may_auth);
        return;
    }
    if (msg.type == "resync") {
        send_snapshot(*client);
        return;
    }
    if (msg.type == "subscribe") {
        on_subscribe(*client, msg);
        return;
    }
    if (msg.type != "cmd") {
        send_json(socket, protocol::error_frame("unsupported message type"));
        return;
    }

    // On copies: the command runs the session, and the client list may
    // change before it returns.
    const Access access = client->access;
    if (access.token && tokens_.used) {
        tokens_.used(access.token->id);
    }
    bridge_.settle(client->view);
    View view = client->view;
    const CommandResult result = run(access, msg.name, msg.args, view);
    if (Client* still = find(socket)) {
        still->view = std::move(view);
    }
    send_json(socket, protocol::ack_frame(msg.id, result));
}

void RemoteServer::on_auth(Client& client, const protocol::ClientMessage& msg, bool may_auth)
{
    // A token replaces the web remote's access, on a socket that has done
    // nothing with it yet; it is never added to it, nor changed.
    if (!may_auth) {
        send_json(client.socket,
                  protocol::error_frame("auth is the first message, on a connection with no token"));
        return;
    }
    std::optional<TokenGrant> grant = grant_for(msg.token, client.socket->peerAddress());
    if (!grant) {
        client.socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                             QStringLiteral("Wrong token"));
        return;
    }
    client.access = Access{Access::Kind::Token, std::move(grant)};
    greet(client);
}

void RemoteServer::on_subscribe(Client& client, const protocol::ClientMessage& msg)
{
    // In the order a command is answered in: what was sent, then whether
    // this client may. A refused subscription changes nothing.
    protocol::Subscription asked = protocol::read_subscription(msg.events);
    if (!asked.error.empty()) {
        send_json(client.socket,
                  protocol::ack_frame(msg.id, CommandResult::fail(std::move(asked.error),
                                                                  ErrorCode::InvalidArgs)));
        return;
    }
    if (std::string why = event_refusal(client.access, asked.events); !why.empty()) {
        send_json(client.socket,
                  protocol::ack_frame(msg.id,
                                      CommandResult::fail(std::move(why), ErrorCode::Forbidden)));
        return;
    }
    std::bitset<k_event_count> events;
    QStringList names;
    for (const Event event : all_events()) {
        if (std::ranges::find(asked.events, event) != asked.events.end()) {
            events.set(static_cast<std::size_t>(event));
            names.append(QString::fromUtf8(event_name(event)));
        }
    }
    if (client.access.token) {
        qCInfo(lc_api).noquote() << QStringLiteral("Token \"%1\" listens for %2")
                                        .arg(QString::fromStdString(client.access.token->name),
                                             names.isEmpty() ? QStringLiteral("nothing")
                                                             : names.join(QStringLiteral(", ")));
    }
    const bool changed = client.events != events;
    client.events = events;
    // The app is told before the client is answered, so it starts from the
    // show as it is now: the client hears what changes after its ack.
    QWebSocket* socket = client.socket;
    if (changed) {
        Q_EMIT eventsWantedChanged();
    }
    send_json(socket, protocol::ack_frame(msg.id, CommandResult::good()));
}

CommandResult RemoteServer::run(const Access& access,
                                std::string_view name,
                                const nlohmann::json& args,
                                View& view)
{
    // Only a command the table has, with arguments it takes, is asked
    // about; dispatch answers the rest. No arguments are an empty object
    // here as in dispatch, so the two never judge different ones.
    const nlohmann::json asked = args.is_null() ? nlohmann::json::object() : args;
    if (const protocol::CommandSpec* spec = protocol::find_command(name);
        spec != nullptr && protocol::validate_args(*spec, asked).empty()) {
        if (std::string why = command_refusal(access, *spec, asked); !why.empty()) {
            return CommandResult::fail(std::move(why), ErrorCode::Forbidden);
        }
        if (access.token) {
            qCInfo(lc_api).noquote() << QStringLiteral("Token \"%1\" ran %2")
                                            .arg(QString::fromStdString(access.token->name),
                                                 QString::fromUtf8(spec->name));
        }
    }
    protocol::Dispatch outcome = protocol::dispatch(bridge_, name, asked, view);
    for (const Section s : outcome.dirty) {
        mark_dirty(s);
    }
    return std::move(outcome.result);
}

} // namespace seventhslide::remote
