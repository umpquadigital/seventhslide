#pragma once

// RemoteServer - HTTP + WebSocket transport for the public API and the web
// remote, its bundled client.
//
// One listening socket serves everything: the embedded web app, the API's HTTP
// routes, and the WebSocket the operator state, and the events a program
// subscribes to, are pushed over.
// QAbstractHttpServer performs the upgrade on the same port, so the operator
// hands out a single URL.
//
// Everything that reads the session runs on the GUI thread. Session and
// SessionFacade have no locking, and a thumbnail shows live session state.
// The one exception is making a prepared thumbnail - painting or decoding it
// and encoding the result - which reads nothing else: it runs on
// encode_pool_, and the request is answered when it finishes.

#include <seventhslide/model/machine_settings.hpp>
#include <seventhslide/remote/remote_access.hpp>
#include <seventhslide/remote/remote_auth.hpp>
#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/remote/remote_listener.hpp>
#include <seventhslide/remote/remote_thumbs.hpp>

#include <QByteArray>
#include <QFuture>
#include <QHash>
#include <QPromise>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QWebSocketProtocol>
#include <QtGlobal>

#include <bitset>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <QHttpServerResponse>

QT_BEGIN_NAMESPACE
class QHostAddress;
class QHttpServer;
class QHttpServerRequest;
class QWebSocket;
QT_END_NAMESPACE

namespace seventhslide::remote {

class RemoteServer final : public QObject {
    Q_OBJECT

public:
    /// What any one device, or everyone, may cost the computer.
    struct Limits {
        /// HTTP connections, and how much and how long each may send
        /// (Listener).
        Listener::Limits http;
        /// WebSockets open at once, from everyone and from one address
        /// (http::address_key). One more is closed as it opens.
        int sockets = 32;
        int sockets_per_address = 8;
        /// How often each socket is pinged and sent a tick
        /// (protocol::tick_frame), and how many pings in a row it may leave
        /// unanswered before it is closed: a device that went to sleep or
        /// left the network without closing its connection.
        std::chrono::milliseconds ping_interval{10'000};
        int unanswered_pings = 2;
        /// How often one address may read the state over HTTP: each read is
        /// built on the GUI thread, and a client that follows the show has
        /// the WebSocket.
        int state_reads_per_second = 5;
        /// How long a socket that is no one yet (no PIN sign-in, no token on
        /// its upgrade) may take to send its token in an ``auth`` message,
        /// and how many such may wait at once, from one sender
        /// (http::sender_key: an IPv6 host has a /64 of addresses) and from
        /// all. They hold no client's place, and one over is refused.
        std::chrono::milliseconds auth_wait{5'000};
        int waiting_sockets = 8;
        int waiting_sockets_per_sender = 2;
    };

    struct Config {
        quint16 port = static_cast<quint16>(model::k_default_remote_port);
        QString pin;
        /// Whether the web remote is served: its page, PIN sign-in, and
        /// what a device with no token may do. Off, only tokens get in.
        bool web_remote = true;
        /// How long a device stays signed in after entering the PIN. When
        /// its token expires its socket closes too, and the PIN is asked
        /// for again.
        std::chrono::seconds token_ttl = Auth::k_token_ttl;
        /// Thumbnails the bridge draws on the GUI thread (an output's
        /// picture, a Freeform item's) that cache misses may draw at once,
        /// and how often they may draw one more after those, so asking for
        /// new revisions cannot keep the GUI thread drawing. The rest wait
        /// their turn; beyond max_waiting_renders waiting a miss is answered
        /// 503. The rate is what spares the GUI thread; the queue's cap only
        /// bounds its memory, and is above a large deck's gallery.
        /// render_burst is at least 1, render_interval at least 1 ms.
        int render_burst = 32;
        std::chrono::milliseconds render_interval{25};
        std::size_t max_waiting_renders = 512;
        Limits limits;
    };

    explicit RemoteServer(IRemoteBridge& bridge, QObject* parent = nullptr);
    ~RemoteServer() override;

    /// Bind and begin serving. Returns false and sets last_error() on failure -
    /// most often the port already being in use.
    bool start(const Config& cfg);
    void stop();

    [[nodiscard]] bool running() const noexcept { return running_; }
    [[nodiscard]] quint16 port() const noexcept { return cfg_.port; }
    [[nodiscard]] QString last_error() const { return last_error_; }

    /// Update the PIN without restarting. Clearing it opens the web remote to
    /// every device; changing it ends every sign-in and closes the web
    /// remote's sockets. The same PIN again changes nothing. A program's
    /// token is not the PIN's, and stays.
    void set_pin(const QString& pin);
    /// Turn the web remote on or off without restarting (Config::web_remote).
    /// Off closes the web remote's sockets and forgets its sign-ins; tokens
    /// keep working.
    void set_web_remote(bool on);

    /// The app's tokens. Until this is called no token is known.
    void set_tokens(Tokens tokens);
    /// A token was made or revoked: every socket a revoked token opened is
    /// closed.
    void tokens_changed();

    /// Note that a section changed. Patches are coalesced and flushed on a
    /// short timer, so callers may mark freely; a single service open marking
    /// six sections still produces one broadcast.
    void mark_dirty(Section s);
    void mark_all_dirty();
    /// Send any pending patch immediately, and the events raised since the
    /// last. Used so a line-cursor move reaches the remote before a long
    /// ``present_frames`` blocks the event loop.
    void flush_now();

    /// Whether a client listens for ``event``.
    [[nodiscard]] bool wants(Event event) const;
    /// Send ``event`` to each client that listens for it now, after the next
    /// patch, so whoever hears it has already been sent the state that shows
    /// it. Nothing is kept when no one listens.
    void send_event(Event event, const nlohmann::json& data);

    // ---- For tests ----------------------------------------------------
    /// The devices connected now.
    [[nodiscard]] int client_count() const;

Q_SIGNALS:
    void runningChanged();
    /// A client subscribed, or one that listened left or the server stopped:
    /// who listens for what changed.
    void eventsWantedChanged();

private:
    struct Client {
        QWebSocket* socket = nullptr;  ///< never null in clients_
        /// Who it is: the web remote, or a program and its token.
        Access access;
        /// Whether it may still send its token (``auth``): it holds none,
        /// and has sent nothing else yet.
        bool may_auth = true;
        /// Has had its first snapshot; only greeted clients get patches.
        bool greeted = false;
        /// Pings sent since it was last heard from.
        int unanswered = 0;
        /// The events it listens for, by Event (``subscribe``).
        std::bitset<k_event_count> events;
        /// This device's own stack tab (see IRemoteBridge).
        View view;
        /// Hash of each section as this client last got it, so a
        /// marked-but-unchanged section costs nothing on the wire. The
        /// facade has no fine-grained change signals, so a desktop-side
        /// edit marks everything dirty; this is what keeps the patch small
        /// anyway. Per client: two devices on different tabs see different
        /// sections.
        QHash<int, std::size_t> last_hash;
    };

    /// Who an upgrade let in is, until its socket arrives. ``Kind::None``: it
    /// waits for its token.
    struct Admitted {
        Access access;
        /// The web remote's sign-in that let it in (its cookie's), which
        /// closes the socket when it ends; empty with no PIN.
        QString sign_in;
        /// Who sent it (http::sender_key), and when it was let in: an
        /// upgrade whose handshake then fails never arrives, and is
        /// forgotten (k_admission_life).
        QString sender;
        std::chrono::steady_clock::time_point at;
    };

    /// Who an HTTP request is, or the answer that turns it away.
    struct Caller {
        Access access;
        std::optional<QHttpServerResponse> refusal;
    };

    /// An event raised and not yet sent: it goes after the next patch.
    struct PendingEvent {
        Event event;
        /// Its frame, made once for every client.
        QString text;
        /// The clients that listened for it when it was raised.
        std::vector<QPointer<QWebSocket>> to;
    };

    /// A thumbnail missing from the cache; its requests wait in waiting_
    /// under ``key``.
    struct ThumbDraw {
        std::string key;
        std::string revision;
        ThumbRequest request;
    };

    /// Who an upgrade to the WebSocket is: a program with the token its
    /// ``Authorization`` carries, the web remote, or one to wait for its
    /// token. None when it is refused.
    [[nodiscard]] std::optional<Admitted> admit_upgrade(const QHttpServerRequest& request);
    void on_new_web_socket_connection();
    /// Serve ``socket`` as a client who is ``access``: greet it, send it
    /// the state, and hear its commands.
    void add_client(QWebSocket* socket, Access access, const QString& sign_in);
    /// Whether one more socket from ``address`` is within Limits.
    [[nodiscard]] bool room_for_socket(const QHostAddress& address) const;
    /// Hold ``socket`` until its first message, which must be its token
    /// (Limits::auth_wait).
    void wait_for_token(QWebSocket* socket);
    /// Whether one more socket from ``sender`` (http::sender_key) may wait
    /// for its token.
    [[nodiscard]] bool room_to_wait(const QString& sender) const;
    /// The first message of a socket waiting for its token.
    void on_token_message(QWebSocket* socket, const QString& text);
    void drop_waiting(QWebSocket* socket);
    void on_text_message(QWebSocket* socket, const QString& text);
    /// An ``auth`` message from ``client``; ``may_auth``, as the client's
    /// was before it.
    void on_auth(Client& client, const protocol::ClientMessage& msg, bool may_auth);
    /// A ``subscribe`` message from ``client``: the events it names are all
    /// it listens for from now on, if it may hear them.
    void on_subscribe(Client& client, const protocol::ClientMessage& msg);
    void drop_client(QWebSocket* socket);
    /// Close every web remote's socket with ``code``; a program's stays.
    void close_remote(QWebSocketProtocol::CloseCode code, const QString& reason);
    /// Close ``socket`` once ``sign_in``, which admitted it, is no longer
    /// valid: at once if it already is not, else when it would end. One
    /// dropped meanwhile to make room for newer sign-ins closes then too. Not
    /// while no PIN is set: then every device may stay; nor once it holds a
    /// token.
    void close_when_expired(QWebSocket* socket, const QString& sign_in);

    /// The token whose secret ``secret`` is, sent from ``from``: its use
    /// noted; or none, and a wrong one logged (at most once a minute from
    /// each address).
    [[nodiscard]] std::optional<TokenGrant> grant_for(std::string_view secret,
                                                      const QHostAddress& from);
    /// Whether token ``id`` is still one.
    [[nodiscard]] bool token_live(std::string_view id) const;

    /// Ping and tick every client; close those that answer no more.
    void beat();
    /// ``socket`` was heard from: it is alive.
    void heard(QWebSocket* socket);

    /// Send the pending patch, then the events raised since the last.
    void flush_dirty();
    void broadcast_dirty();
    /// Send each pending event to those it was raised for that are still
    /// clients and still listen for it.
    void send_pending_events();
    /// Send ``c`` the hello frame, with its token's scopes, and a snapshot.
    void greet(Client& c);
    void send_snapshot(Client& c);
    void send_json(QWebSocket* socket, const nlohmann::json& msg);

    [[nodiscard]] Client* find(QWebSocket* socket);

    void register_routes();
    void register_asset_routes();
    void register_api_routes();
    /// index.html with the bridge's glyph sprite where its marker is; made
    /// once, on the first request.
    [[nodiscard]] QHttpServerResponse index_page();
    /// True when the request comes from a network the server serves
    /// (``http::is_private_address``), sent to this computer by a name of
    /// its own (``http::host_is_local``). Every route but a program's checks
    /// it.
    [[nodiscard]] bool peer_allowed(const QHttpServerRequest& request) const;
    /// True with no PIN set, or when the request carries a sign-in that is
    /// still good.
    [[nodiscard]] bool signed_in(const QHttpServerRequest& request);
    /// Who ``request`` is. A program, by the token it carries, from a network
    /// the server serves; else the web remote: from a network it serves, not
    /// made by another site's page (``http::same_origin``), sent by a name of
    /// this computer's, while the web remote is on, and signed in.
    [[nodiscard]] Caller caller_of(const QHttpServerRequest& request);
    /// Why this request may not GET ``route`` (as registered, without
    /// ``/api/v1/``; a library list by its name); none when it may.
    [[nodiscard]] std::optional<QHttpServerResponse> refused_read(
        const QHttpServerRequest& request, std::string_view route);
    /// A browser's question before it sends a request from another page:
    /// 204 to anyone on a network the server serves, which allows the request
    /// only when it will carry a token (``Authorization``).
    [[nodiscard]] QHttpServerResponse answer_preflight(const QHttpServerRequest& request) const;
    /// The state, or its section ``section``.
    [[nodiscard]] QHttpServerResponse answer_state(const QHttpServerRequest& request,
                                                   const std::optional<std::string>& section);
    /// Count one read of the state by ``address``; false when it has had its
    /// share of this second (Limits::state_reads_per_second).
    [[nodiscard]] bool take_state_read(const QHostAddress& address);
    /// Run command ``name`` for a client that keeps no connection.
    [[nodiscard]] QHttpServerResponse answer_command(const QHttpServerRequest& request,
                                                     const std::string& name);
    /// Run a command for ``access`` as ``view``, and mark what it changed.
    /// Every client is answered in one order: a name the API does not have
    /// (``unknown_command``), arguments the command does not take
    /// (``invalid_args``), then what this client may not do (``forbidden``).
    [[nodiscard]] CommandResult run(const Access& access,
                                    std::string_view name,
                                    const nlohmann::json& args,
                                    View& view);
    /// A cached thumbnail at once; otherwise its pixels are rendered here
    /// (an output's picture and a Freeform item's in turn, render_waiting)
    /// and encoded on encode_pool_, and the response follows. ``route`` is
    /// the thumbnail's, as refused_read takes it; ``r`` says what is shown,
    /// and its width is the request's own (?width=).
    [[nodiscard]] QFuture<QHttpServerResponse> serve_thumb(const QHttpServerRequest& request,
                                                          std::string_view route,
                                                          ThumbRequest r);
    /// Encode ``pending`` on encode_pool_; finish_encode gets the result.
    void start_encode(const std::string& key, const std::string& revision, PendingThumb pending);
    /// Back on the GUI thread: cache ``thumb`` and answer everyone waiting
    /// for ``key``.
    void finish_encode(const std::string& key,
                      const std::string& revision,
                      std::uint64_t generation,
                      const ThumbResult& thumb);
    /// Answer everyone waiting for ``key`` with ``response()``.
    void answer_waiting(const std::string& key,
                        const std::function<QHttpServerResponse()>& response);
    /// Take one draw from the render budget (Config::render_burst); false
    /// when it is spent.
    [[nodiscard]] bool take_render();
    /// Draw the misses waiting in render_queue_ that the budget allows now,
    /// first asked first.
    void render_waiting();
    /// Have the bridge draw ``job`` and start its encode, or answer its
    /// requests if there is nothing to encode or the bridge throws.
    void draw(const ThumbDraw& job);

    IRemoteBridge& bridge_;
    /// This run's name, sent in the hello frame (see protocol::hello_frame).
    std::string boot_;
    Config cfg_;
    bool running_ = false;
    QString last_error_;

    std::unique_ptr<QHttpServer> http_;
    Listener* tcp_ = nullptr;  ///< owned by http_ once bound

    std::vector<Client> clients_;
    /// Sockets waiting for their token: no client yet, so not counted,
    /// pinged, ticked or sent anything (Limits::waiting_sockets).
    std::vector<QWebSocket*> awaiting_token_;
    Auth auth_;
    Tokens tokens_;
    /// Who each upgrade let in is, by the peer's address and port, until its
    /// socket arrives (on_new_web_socket_connection). The web remote's are
    /// dropped when the PIN changes or the web remote is turned off, a
    /// token's when it is revoked, and all when the server stops.
    QHash<QString, Admitted> admitted_;
    /// When a wrong token from each sender (http::sender_key) was last
    /// logged.
    QHash<QString, std::chrono::steady_clock::time_point> wrong_token_logged_;
    ThumbCache thumbs_;
    /// index_page's answer, once made.
    QByteArray index_html_;
    /// Requests waiting on an encode, by cache key. The first one starts the
    /// encode; the rest share it.
    std::unordered_map<std::string, std::vector<std::shared_ptr<QPromise<QHttpServerResponse>>>>
        waiting_;
    /// Bumped by stop(), which empties thumbs_: an encode that started
    /// before is not cached after.
    std::uint64_t thumb_generation_ = 0;
    /// Cache misses waiting for the render budget, in the order asked.
    std::deque<ThumbDraw> render_queue_;
    /// Draws the budget holds now, and when it last earned one.
    int render_tokens_ = 0;
    std::chrono::steady_clock::time_point render_refilled_;
    /// Runs render_waiting while render_queue_ holds anything.
    QTimer render_timer_;

    QTimer flush_timer_;
    QTimer beat_timer_;
    QHash<int, bool> dirty_;
    /// Events raised since the last flush, in the order raised.
    std::vector<PendingEvent> pending_events_;
    /// Each address's reads of the state since state_reads_since_, which
    /// starts again each second.
    QHash<QString, int> state_reads_;
    std::chrono::steady_clock::time_point state_reads_since_;
    quint64 revision_ = 0;
    /// Thumbnail encoders. Destroyed first (declared last), which waits for
    /// any still running; they hold only their own pixels.
    QThreadPool encode_pool_;
};

} // namespace seventhslide::remote
