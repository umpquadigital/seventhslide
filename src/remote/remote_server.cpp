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

/// How often a wrong token from one sender is logged, at most: a program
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

/// Patch coalescing window. One service open marks every section and fires
/// sessionChanged several times; this turns that into a single broadcast.
constexpr int k_flush_interval_ms = 50;
/// How often the meters are read while a client has them on. A level falls
/// less than 2 dB in this time, so no peak goes unseen.
constexpr int k_meter_interval_ms = 66;

void send_json(QWebSocket* socket, const nlohmann::json& msg)
{
    socket->sendTextMessage(QString::fromStdString(msg.dump()));
}

/// Mark what ``spec``, which has run, may have changed: every section, of
/// which the hashes tell those that did. A read changes nothing but the
/// connection's tab, and no section holds the library.
void mark_changed(RemoteServer& server, const protocol::CommandSpec& spec)
{
    switch (spec.command) {
    // Sent many times a second while a finger drags, so not every section is
    // built for each. The app marks the mixer for a level.
    case Command::StackSetGain:
    case Command::OutputSetGain:
        return;
    case Command::PlaybackSeek:
        server.mark_dirty(Section::Program);
        server.mark_dirty(Section::Preview);
        return;
    default:
        break;
    }
    if (spec.command == Command::TabSelect
        || (spec.scope != protocol::Scope::Read && spec.scope != protocol::Scope::Library)) {
        server.mark_all_dirty();
    }
}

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
    meter_timer_.setInterval(k_meter_interval_ms);
    // Two at a time: a phone and a tablet asking for a new frame's preview.
    encode_pool_.setMaxThreadCount(2);
    connect(&flush_timer_, &QTimer::timeout, this, &RemoteServer::flush_now);
    connect(&beat_timer_, &QTimer::timeout, this, &RemoteServer::beat);
    connect(&meter_timer_, &QTimer::timeout, this, &RemoteServer::send_meters);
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
    set_web_remote(cfg.web_remote);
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
            // The upgrade is the sign-in. One whose socket never arrived (its
            // handshake failed) is forgotten here.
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
            tcp_->hand_over(request.remoteAddress(), request.remotePort());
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
    tcp_ = tcp.get();
    connect(tcp_, &QTcpServer::acceptError, tcp_, [this] {
        QTimer::singleShot(1000, tcp_, &QTcpServer::resumeAccepting);
    });
    // It refuses only a server that is not listening.
    http_->bind(tcp.release());

    running_ = true;
    beat_timer_.start(cfg_.limits.ping_interval);
    Q_EMIT runningChanged();
    return true;
}

void RemoteServer::stop()
{
    flush_timer_.stop();
    beat_timer_.stop();
    meter_timer_.stop();
    dirty_.clear();
    pending_events_.clear();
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
    upload_waiters_ = std::make_shared<UploadWaiters>();
    render_queue_.clear();
    render_timer_.stop();
    ++thumb_generation_;
    http_.reset();
    tcp_ = nullptr;
    if (running_) {
        running_ = false;
        Q_EMIT runningChanged();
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
    close_remote(QWebSocketProtocol::CloseCodePolicyViolated, QStringLiteral("The web remote is off"));
}

void RemoteServer::set_tokens(Tokens tokens)
{
    tokens_ = std::move(tokens);
}

void RemoteServer::token_revoked(std::string_view id)
{
    const auto revoked = [id](const Access& access) { return access.token && access.token->id == id; };
    admitted_.removeIf(
        [&revoked](QHash<QString, Admitted>::iterator it) { return revoked(it->access); });
    for (const Client& c : clients_) {
        if (revoked(c.access)) {
            c.socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                            QStringLiteral("Token revoked"));
        }
    }
}

std::optional<library::ApiToken> RemoteServer::token_for(std::string_view secret,
                                                         const QHostAddress& from)
{
    std::optional<library::ApiToken> token;
    if (!secret.empty() && tokens_.find) {
        token = tokens_.find(secret);
    }
    if (token) {
        tokens_.used(token->id);
        return token;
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
    admitted_.removeIf([](QHash<QString, Admitted>::iterator it) {
        return it->access.kind == Access::Kind::Remote;
    });
    for (const Client& c : clients_) {
        if (c.access.kind == Access::Kind::Remote) {
            c.socket->close(code, reason);
        }
    }
}

void RemoteServer::mark_dirty(Section s)
{
    if (!running_ || clients_.empty()) {
        return;
    }
    dirty_.insert(s);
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
    // No event waits while nothing is marked: send_event marks every section.
    if (dirty_.empty()) {
        return;
    }
    // An event goes only after the state that shows it: with no patch, it
    // would tell of what its listeners cannot see, so it is dropped.
    guarded("patch", [this] {
        broadcast_dirty();
        send_pending_events();
    });
    dirty_.clear();
    pending_events_.clear();
}

bool RemoteServer::wants(Event event) const
{
    const auto bit = static_cast<std::size_t>(event);
    return std::ranges::any_of(clients_, [bit](const Client& c) { return c.events.test(bit); });
}

void RemoteServer::send_event(Event event, const nlohmann::json& data)
{
    if (!wants(event)) {
        return;
    }
    pending_events_.emplace_back(event,
                                 QString::fromStdString(protocol::event_frame(event, data).dump()));
    // The event goes after the patch that shows it, whoever else marked
    // what, and when: a section that did not change for a client is not
    // sent to it again.
    mark_all_dirty();
}

void RemoteServer::send_pending_events()
{
    for (const auto& [event, text] : pending_events_) {
        for (const Client& c : clients_) {
            if (c.events.test(static_cast<std::size_t>(event))) {
                c.socket->sendTextMessage(text);
            }
        }
    }
}

void RemoteServer::send_meters()
{
    if (std::ranges::none_of(clients_, &Client::meters)) {
        meter_timer_.stop();
        return;
    }
    guarded("meters", [this] {
        const QString text =
            QString::fromStdString(protocol::meters_frame(bridge_.meters()).dump());
        for (Client& c : clients_) {
            // One still being sent something waits for the next reading, so
            // old ones do not pile up here for a slow connection.
            if (!c.meters || c.meters_sent == text || c.socket->bytesToWrite() > 0) {
                continue;
            }
            c.socket->sendTextMessage(text);
            c.meters_sent = text;
        }
    });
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
    std::map<std::pair<Section, std::string>, Read> read;
    for (Client& c : clients_) {
        bridge_.settle(c.view);
        // Everything that can throw (reading the bridge) happens before this
        // client's hashes are touched: a section only counts as sent once the
        // frame carrying it has been built.
        nlohmann::json sections = nlohmann::json::object();
        std::map<Section, std::size_t> hashes = c.last_hash;
        for (const Section s : sections_of(c.access)) {
            if (!dirty_.contains(s)) {
                continue;
            }
            auto [it, fresh] = read.try_emplace({s, c.view.stack});
            if (fresh) {
                it->second.body = bridge_.section(s, c.view);
                it->second.hash = std::hash<std::string>{}(it->second.body.dump());
            }
            std::size_t& known = hashes[s];
            if (known == it->second.hash) {
                continue;  // marked, but identical to what this client has
            }
            known = it->second.hash;
            sections[std::string(section_name(s))] = it->second.body;
        }
        if (sections.empty()) {
            continue;
        }
        c.last_hash = std::move(hashes);
        send_json(c.socket, nlohmann::json{{"type", "patch"}, {"sections", std::move(sections)}});
    }
}

std::optional<RemoteServer::Admitted> RemoteServer::admit_upgrade(const QHttpServerRequest& request)
{
    if (Caller caller = caller_of(request); !caller.refusal) {
        return Admitted{std::move(caller.access), http::token_from(request)};
    }
    // Anyone else on the network may send a token as its first message:
    // a page on another site that holds one, or a program on a computer
    // whose web remote has a PIN or is off. Nothing is sent it until then.
    if (!http::is_private_address(request.remoteAddress()) || http::bearer_token(request)
        || !room_to_wait(http::sender_key(request.remoteAddress()))) {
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
    // Queued, so that no client goes while one is being sent something.
    connect(
        socket, &QWebSocket::disconnected, this, [this, socket]() { drop_client(socket); },
        Qt::QueuedConnection);
    connect(socket, &QWebSocket::pong, this, [this, socket] {
        if (Client* c = find(socket)) {
            c->unanswered = 0;
        }
    });

    // A device that reconnects names the tab it had (the client keeps it
    // across a dropped connection or a reload); a new one starts on the
    // console's.
    clients_.push_back(Client{socket, std::move(access)});
    Client& client = clients_.back();
    client.view.stack =
        QUrlQuery(socket->requestUrl()).queryItemValue(QStringLiteral("tab")).toStdString();

    // A signed-in device's socket lasts as long as its sign-in: when that
    // expires, the socket closes and the device asks for the PIN again,
    // as its next request would. One let in before a PIN was set or
    // changed has none that is good now, and closes at once.
    if (client.access.kind == Access::Kind::Remote) {
        close_when_expired(socket, sign_in);
    }
    if (socket->state() == QAbstractSocket::ConnectedState) {
        greet(client);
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
    awaiting_token_.push_back(socket);
    connect(socket, &QWebSocket::textMessageReceived, this,
            [this, socket](const QString& text) { on_token_message(socket, text); });
    connect(socket, &QWebSocket::disconnected, this, [this, socket] {
        std::erase(awaiting_token_, socket);
        socket->deleteLater();
    });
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
    // arrived yet count too, so one let in has its place when it arrives.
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
    std::optional<library::ApiToken> token;
    if (decoded.message && decoded.message->type == "auth") {
        token = token_for(decoded.message->token, socket->peerAddress());
    }
    if (!token) {
        socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                      QStringLiteral("A token is needed first"));
        socket->deleteLater();
        return;
    }
    add_client(socket, Access{Access::Kind::Token, std::move(token)}, {});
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
    std::vector<QWebSocket*> gone;
    for (Client& c : clients_) {
        if (c.unanswered >= cfg_.limits.unanswered_pings) {
            gone.push_back(c.socket);
            continue;
        }
        ++c.unanswered;
        c.socket->ping();
        send_json(c.socket, protocol::tick_frame());
    }
    for (QWebSocket* socket : gone) {
        socket->abort();
        // Here, for a socket already unconnected says nothing when aborted.
        drop_client(socket);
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
    clients_.erase(clients_.begin() + (client - clients_.data()));
    socket->deleteLater();
}

void RemoteServer::greet(Client& c)
{
    nlohmann::json hello = protocol::hello_frame(boot_, cfg_.limits.ping_interval);
    if (c.access.token) {
        hello["scopes"] = c.access.token->scopes;
    }
    send_json(c.socket, hello);
    send_snapshot(c);
}

void RemoteServer::send_snapshot(Client& c)
{
    guarded("snapshot", [this, &c] {
        bridge_.settle(c.view);
        const std::vector<Section>& sections = sections_of(c.access);
        const nlohmann::json frame = protocol::snapshot_frame(bridge_, c.view, sections);
        // Re-baseline this client's diff table: everything in a snapshot is
        // now known-sent to it.
        c.last_hash.clear();
        for (const Section s : sections) {
            const auto& body = frame.at("sections").at(std::string(section_name(s)));
            c.last_hash[s] = std::hash<std::string>{}(body.dump());
        }
        send_json(c.socket, frame);
    });
}

void RemoteServer::on_text_message(QWebSocket* socket, const QString& text)
{
    Client* client = find(socket);
    if (client == nullptr) {
        return;
    }
    client->unanswered = 0;

    const protocol::DecodedMessage decoded = protocol::decode_client_message(text.toStdString());
    if (!decoded.message) {
        send_json(socket, protocol::error_frame(ErrorCode::InvalidArgs, decoded.error));
        return;
    }
    const protocol::ClientMessage& msg = *decoded.message;
    if (msg.type == "auth") {
        on_auth(*client, msg);
        return;
    }
    if (msg.type == "resync") {
        if (take_state_read(socket->peerAddress())) {
            send_snapshot(*client);
        } else {
            send_json(socket, protocol::error_frame(ErrorCode::TooMany,
                                                    "too many reads of the state"));
        }
        return;
    }
    if (msg.type == "subscribe") {
        on_subscribe(*client, msg);
        return;
    }
    if (msg.type == "meters") {
        on_meters(*client, msg);
        return;
    }
    if (msg.type != "cmd") {
        send_json(socket,
                  protocol::error_frame(ErrorCode::InvalidArgs, "unsupported message type"));
        return;
    }

    // On copies: the command runs the session, and the client list may
    // change before it returns.
    const Access access = client->access;
    if (access.token) {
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

void RemoteServer::on_auth(Client& client, const protocol::ClientMessage& msg)
{
    if (client.access.token) {
        send_json(client.socket, protocol::error_frame(ErrorCode::Refused,
                                                       "this connection has a token already"));
        return;
    }
    std::optional<library::ApiToken> token = token_for(msg.token, client.socket->peerAddress());
    if (!token) {
        client.socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                             QStringLiteral("Wrong token"));
        return;
    }
    // In place of the web remote's access, never added to it.
    client.access = Access{Access::Kind::Token, std::move(token)};
    greet(client);
}

void RemoteServer::on_subscribe(Client& client, const protocol::ClientMessage& msg)
{
    const auto answer = [&](const CommandResult& result) {
        send_json(client.socket, protocol::ack_frame(msg.id, result));
    };
    // Every token may read, which is all an event needs.
    if (!client.access.token) {
        answer(CommandResult::fail("The web remote is not sent events.", ErrorCode::Forbidden));
        return;
    }
    const protocol::Subscription asked = protocol::read_subscription(msg.events);
    if (!asked.error.empty()) {
        answer(CommandResult::fail(asked.error, ErrorCode::InvalidArgs));
        return;
    }
    std::bitset<k_event_count> events;
    QStringList names;
    for (const Event event : asked.events) {
        events.set(static_cast<std::size_t>(event));
        names.append(QString::fromUtf8(event_name(event)));
    }
    qCInfo(lc_api).noquote() << QStringLiteral("Token \"%1\" listens for %2")
                                    .arg(QString::fromStdString(client.access.token->name),
                                         names.isEmpty() ? QStringLiteral("nothing")
                                                         : names.join(QStringLiteral(", ")));
    // What was raised before goes to those who listened then.
    if (!pending_events_.empty()) {
        flush_now();
    }
    client.events = events;
    answer(CommandResult::good());
}

void RemoteServer::on_meters(Client& client, const protocol::ClientMessage& msg)
{
    const auto answer = [&](const CommandResult& result) {
        send_json(client.socket, protocol::ack_frame(msg.id, result));
    };
    // Every token may read, which is all a meter needs.
    if (!client.access.token) {
        answer(CommandResult::fail("The web remote is not sent meters.", ErrorCode::Forbidden));
        return;
    }
    if (!msg.on) {
        answer(CommandResult::fail("on must be true or false", ErrorCode::InvalidArgs));
        return;
    }
    client.meters = *msg.on;
    client.meters_sent.clear();
    if (client.meters && !meter_timer_.isActive()) {
        meter_timer_.start();
    }
    answer(CommandResult::good());
}

CommandResult RemoteServer::run(const Access& access,
                                std::string_view name,
                                const nlohmann::json& args,
                                View& view)
{
    const protocol::CommandSpec* spec = protocol::find_command(name);
    if (spec != nullptr) {
        if (std::string why = command_refusal(access, *spec, args); !why.empty()) {
            return CommandResult::fail(std::move(why), ErrorCode::Forbidden);
        }
        if (access.token) {
            qCInfo(lc_api).noquote() << QStringLiteral("Token \"%1\" sent %2")
                                            .arg(QString::fromStdString(access.token->name),
                                                 QString::fromUtf8(spec->name));
        }
    }
    CommandResult result = protocol::dispatch(bridge_, name, args, view);
    if (result.ok && spec != nullptr) {
        mark_changed(*this, *spec);
    }
    return result;
}

} // namespace seventhslide::remote
