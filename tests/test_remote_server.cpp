// End-to-end transport test: a real listening socket, a real WebSocket client,
// and a fake bridge. Everything above the socket is covered by
// test_remote_protocol; this proves the wiring.

#include "file_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/remote/remote_http_util.hpp>
#include <seventhslide/remote/remote_protocol.hpp>
#include <seventhslide/remote/remote_server.hpp>

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QHttpServer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTcpSocket>
#include <QUrl>
#include <QThread>
#include <QWebSocket>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide::remote;

namespace {

class FakeBridge final : public IRemoteBridge {
public:
    std::vector<std::string> invoked;

    /// Two stacks, "console" and "lobby". A view starts on the console's;
    /// tab.select moves it, and the program section says which one a client
    /// sees.
    void settle(View& view) const override
    {
        if (view.stack != "lobby") {
            view.stack = "console";
        }
    }
    [[nodiscard]] nlohmann::json section(Section s, const View& view) const override
    {
        nlohmann::json body{{"name", std::string(section_name(s))}, {"tick", tick}};
        if (s == Section::Program) {
            body["stack"] = view.stack;
            body["exact"] = view.exact;
        }
        return body;
    }
    [[nodiscard]] CommandResult invoke(seventhslide::remote::Command command,
                                       const nlohmann::json& args,
                                       View& view) override
    {
        invoked.emplace_back(seventhslide::remote::protocol::command_spec(command).name);
        last_args = args;
        last_view = view;
        if (throws) {
            throw std::runtime_error("database is locked");
        }
        if (refuses) {
            return CommandResult::fail("Nothing is live on that stack.");
        }
        if (command == seventhslide::remote::Command::TabSelect) {
            view.stack = args.at("stack").get<std::string>();
            return CommandResult::good();
        }
        if (command == seventhslide::remote::Command::BibleResolve) {
            return CommandResult::good(nlohmann::json{{"found", true}});
        }
        ++tick;
        return CommandResult::good();
    }
    [[nodiscard]] std::optional<nlohmann::json> library_page(const LibraryQuery& q) const override
    {
        if (throws) {
            throw std::runtime_error("database is locked");
        }
        if (q.kind == "no-such-list") {
            return std::nullopt;
        }
        return nlohmann::json{{"total", 1},
                              {"offset", q.offset},
                              {"rows", nlohmann::json::array({{{"kind", q.kind},
                                                               {"query", q.query},
                                                               {"folder", q.folder},
                                                               {"bible", q.bible},
                                                               {"book", q.book},
                                                               {"chapter", q.chapter},
                                                               {"tag", q.tag},
                                                               {"limit", q.limit}}})}};
    }
    [[nodiscard]] std::string glyph_sprite() const override
    {
        return R"(<svg><defs><symbol id="ic-song"></symbol></defs></svg>)";
    }
    [[nodiscard]] PendingThumb thumb(const ThumbRequest& r) const override
    {
        ++thumb_renders;
        return thumbs ? thumbs(r) : PendingThumb{};
    }

    int tick = 0;
    std::function<PendingThumb(const ThumbRequest&)> thumbs;
    mutable int thumb_renders = 0;
    /// The library and every command fail, as with a database locked.
    bool throws = false;
    /// Every command is answered no.
    bool refuses = false;
    /// What the last command was sent with, and the view it ran for.
    nlohmann::json last_args;
    View last_view;
};

using seventhslide::test::run_events_for;
using seventhslide::test::wait_until;

/// How long a socket may take to send its token here: long enough for a
/// test to send it, short enough not to wait long for one that does not.
constexpr std::chrono::milliseconds k_auth_wait{500};

using protocol::Scope;

struct Fixture {
    FakeBridge bridge;
    RemoteServer server{bridge};
    /// The app's tokens, by secret, as its store would find them.
    std::map<std::string, TokenGrant, std::less<>> tokens;
    /// The id of each token use the server noted, in turn.
    std::vector<std::string> used;
    /// Tokens made, so each has an id and a secret of its own.
    int made = 0;

    Fixture()
    {
        server.set_tokens(Tokens{
            .find = [this](std::string_view secret) -> std::optional<TokenGrant> {
                const auto it = tokens.find(secret);
                return it != tokens.end() ? std::optional(it->second) : std::nullopt;
            },
            .live = [this](std::string_view id) {
                return std::ranges::any_of(tokens, [id](const auto& t) { return t.second.id == id; });
            },
            .used = [this](std::string_view id) { used.emplace_back(id); },
        });
    }

    /// Make a token named ``name`` that may do ``scopes`` and ``read``: its
    /// secret.
    QByteArray make_token(std::vector<Scope> scopes = {Scope::Control, Scope::Rundown},
                          const std::string& name = "Stream Deck")
    {
        ++made;
        const std::string secret = "ss_" + std::to_string(made) + "_" + name;
        scopes.insert(scopes.begin(), Scope::Read);
        tokens[secret] = TokenGrant{"id" + std::to_string(made), name, scopes};
        return QByteArray::fromStdString(secret);
    }

    /// Revoke the token whose secret is ``secret``, as the app does.
    void revoke(const QByteArray& secret)
    {
        tokens.erase(secret.toStdString());
        server.tokens_changed();
    }

    bool listen(const QString& pin = {},
                std::chrono::seconds token_ttl = seventhslide::remote::Auth::k_token_ttl)
    {
        RemoteServer::Config cfg;
        cfg.port = 0;  // ask the OS for a free port
        cfg.pin = pin;
        cfg.token_ttl = token_ttl;
        cfg.limits.auth_wait = k_auth_wait;
        return server.start(cfg);
    }

    bool start(RemoteServer::Config cfg)
    {
        cfg.port = 0;
        return server.start(cfg);
    }

    [[nodiscard]] QString base() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(server.port());
    }
};

using Headers = std::vector<std::pair<QByteArray, QByteArray>>;

/// What a request was answered.
struct Answer {
    int status = 0;
    QHash<QByteArray, QByteArray> headers;  ///< by their names in lower case
    QByteArray body;

    [[nodiscard]] nlohmann::json json() const
    {
        return nlohmann::json::parse(body.toStdString(), nullptr, false);
    }
};

Answer answer_of(QNetworkReply* reply)
{
    wait_until([reply] { return reply->isFinished(); });
    Answer out;
    out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    for (const auto& [name, value] : reply->rawHeaderPairs()) {
        out.headers.insert(name.toLower(), value);
    }
    out.body = reply->readAll();
    reply->deleteLater();
    return out;
}

/// GET ``url``, sending ``headers``.
Answer get(const QString& url, const Headers& headers = {})
{
    QNetworkAccessManager nam;
    QNetworkRequest request{QUrl(url)};
    for (const auto& [name, value] : headers) {
        request.setRawHeader(name, value);
    }
    return answer_of(nam.get(request));
}

/// POST ``body`` to ``url``, as JSON unless ``headers`` say otherwise.
Answer post(const QString& url, const QByteArray& body, const Headers& headers = {})
{
    QNetworkAccessManager nam;
    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    for (const auto& [name, value] : headers) {
        request.setRawHeader(name, value);
    }
    return answer_of(nam.post(request, body));
}

/// The body GET ``url`` answers a device signed in by ``cookie`` (none: not
/// signed in).
QByteArray http_get(const QString& url, int* status = nullptr, const QByteArray& cookie = {})
{
    const Answer answer = get(url, cookie.isEmpty() ? Headers{} : Headers{{"Cookie", cookie}});
    if (status != nullptr) {
        *status = answer.status;
    }
    return answer.body;
}

QByteArray http_post_json(const QString& url, const QByteArray& body, int* status)
{
    const Answer answer = post(url, body);
    *status = answer.status;
    return answer.body;
}

/// Sign a device in with ``pin``: its cookie, as it sends it back.
QByteArray sign_in(Fixture& fx, const QString& pin)
{
    const Answer answer =
        post(fx.base() + "/api/v1/sign-in", R"({"pin":")" + pin.toUtf8() + R"("})");
    REQUIRE(answer.status == 200);
    // The cookie is the one place the token is: no page's script sees it.
    CHECK(answer.json() == nlohmann::json{{"ok", true}});
    const QByteArray set = answer.headers.value("set-cookie");
    REQUIRE(set.startsWith("ss_remote="));
    CHECK(set.contains("; HttpOnly"));
    CHECK(set.contains("; SameSite=Strict"));
    return set.split(';').constFirst();
}

/// What a program sends with each request: its token.
Headers bearer(const QByteArray& secret)
{
    return {{"Authorization", "Bearer " + secret}};
}

/// A WebSocket client, and what it was sent.
struct Client {
    QWebSocket socket;
    std::vector<nlohmann::json> received;
    bool ended = false;

    /// A client on the page at ``origin`` (none: not a browser).
    explicit Client(const QString& origin = {})
        : socket(origin)
    {
        QObject::connect(&socket, &QWebSocket::textMessageReceived, [this](const QString& text) {
            received.push_back(nlohmann::json::parse(text.toStdString()));
        });
        QObject::connect(&socket, &QWebSocket::disconnected, [this] { ended = true; });
        QObject::connect(&socket, &QWebSocket::errorOccurred, [this] { ended = true; });
    }

    /// The first message it was sent of ``type``; null when none was.
    [[nodiscard]] nlohmann::json first(std::string_view type) const
    {
        for (const auto& m : received) {
            if (m.at("type") == type) {
                return m;
            }
        }
        return nullptr;
    }
    [[nodiscard]] bool greeted() const { return !first("snapshot").is_null(); }
    /// Wait for a snapshot; whether one came.
    [[nodiscard]] bool wait_greeted() { return wait_until([this] { return greeted(); }); }
    /// Wait for the connection to end; whether it did.
    [[nodiscard]] bool wait_ended() { return wait_until([this] { return ended; }); }
    /// Send command ``name`` with ``args`` and wait for its ack.
    nlohmann::json run(const std::string& name, const nlohmann::json& args = nlohmann::json::object())
    {
        return answered({{"type", "cmd"}, {"name", name}, {"args", args}});
    }
    /// Subscribe to ``events`` and wait for the ack.
    nlohmann::json subscribe(const nlohmann::json& events)
    {
        return answered({{"type", "subscribe"}, {"events", events}});
    }
    /// The names of the events it was sent, in order.
    [[nodiscard]] std::vector<std::string> events() const
    {
        std::vector<std::string> names;
        for (const auto& m : received) {
            if (m.at("type") == "event") {
                names.push_back(m.at("name").get<std::string>());
            }
        }
        return names;
    }
    /// Send ``message`` with an id of its own and wait for its ack (null when
    /// the connection ends first).
    nlohmann::json answered(nlohmann::json message)
    {
        static int next = 0;
        const std::string id = "t" + std::to_string(++next);
        message["id"] = id;
        socket.sendTextMessage(QString::fromStdString(message.dump()));
        nlohmann::json ack;
        wait_until([&] {
            for (const auto& m : received) {
                if (m.at("type") == "ack" && m.at("id") == id) {
                    ack = m;
                    return true;
                }
            }
            return ended;
        });
        return ack;
    }
};

/// What opens ``fx``'s WebSocket for a device signed in by ``cookie`` (none:
/// not signed in).
QNetworkRequest socket_request(Fixture& fx, const QByteArray& cookie = {})
{
    QNetworkRequest request{
        QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port()))};
    if (!cookie.isEmpty()) {
        request.setRawHeader("Cookie", cookie);
    }
    return request;
}

} // namespace

TEST_CASE("RemoteServer binds, serves the app, and stops cleanly", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;

    REQUIRE(fx.listen());
    REQUIRE(fx.server.running());
    REQUIRE(fx.server.port() > 0);
    REQUIRE(fx.server.last_error().isEmpty());

    int status = 0;
    const QByteArray page = http_get(fx.base() + "/", &status);
    REQUIRE(status == 200);
    REQUIRE(page.contains("SeventhSlide Remote"));
    // The bridge's glyph sprite is inlined where index.html marks it:
    // <use href="external.svg#id"> does not resolve in Chrome or Safari.
    REQUIRE(page.contains("<symbol id=\"ic-song\""));
    REQUIRE_FALSE(page.contains("<!-- glyphs -->"));
    // Remote chrome: left rail and controller, no outputs column.
    REQUIRE(page.contains("col-left"));
    REQUIRE(page.contains("Controller"));
    REQUIRE(page.contains("col-center"));
    REQUIRE_FALSE(page.contains("col-right"));
    // A playback remote: no service picker.
    REQUIRE_FALSE(page.contains("svcPickModal"));

    REQUIRE(page.contains("src=\"/js/main.js\""));

    // Every stylesheet the page links is served.
    const QRegularExpression sheet(QStringLiteral(R"re(href="(/css/[\w-]+\.css)")re"));
    int sheets = 0;
    for (const auto& match : sheet.globalMatch(QString::fromUtf8(page))) {
        CAPTURE(match.captured(1).toStdString());
        http_get(fx.base() + match.captured(1), &status);
        REQUIRE(status == 200);
        ++sheets;
    }
    REQUIRE(sheets > 0);
    http_get(fx.base() + "/css/nothing.css", &status);
    REQUIRE(status == 404);

    fx.server.stop();
    REQUIRE_FALSE(fx.server.running());
}

TEST_CASE("RemoteServer serves the client's modules and every module they import",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    QStringList bundled;
    for (QDirIterator it(QStringLiteral(":/remote/js"), QDir::Files); it.hasNext();) {
        bundled << it.nextFileInfo().fileName();
    }
    REQUIRE(bundled.contains(QStringLiteral("main.js")));

    const QRegularExpression import_from(QStringLiteral(R"(from '\./([\w-]+\.js)')"));
    for (const QString& name : bundled) {
        CAPTURE(name.toStdString());
        int status = 0;
        const QByteArray body = http_get(fx.base() + "/js/" + name, &status);
        REQUIRE(status == 200);
        QFile file(QStringLiteral(":/remote/js/") + name);
        REQUIRE(file.open(QIODevice::ReadOnly));
        REQUIRE(body == file.readAll());
        // A module imported but missing from the resources fails the whole
        // page in the browser, before any of it runs.
        for (const auto& match : import_from.globalMatch(QString::fromUtf8(body))) {
            CAPTURE(match.captured(1).toStdString());
            REQUIRE(bundled.contains(match.captured(1)));
        }
    }

    int status = 0;
    http_get(fx.base() + "/js/nothing.js", &status);
    REQUIRE(status == 404);
    http_get(fx.base() + "/app.js", &status);
    REQUIRE(status == 404);
}

TEST_CASE("RemoteServer serves the browser and home-screen icons", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    int status = 0;
    const QByteArray page = http_get(fx.base() + "/", &status);
    REQUIRE(status == 200);
    REQUIRE(page.contains("/favicon.png"));
    REQUIRE(page.contains("/apple-touch-icon.png"));

    // Every icon the page links, the manifest names, or a browser auto-probes.
    const QStringList png_paths{
        QStringLiteral("/favicon.png"),
        QStringLiteral("/apple-touch-icon.png"),
        QStringLiteral("/apple-touch-icon-precomposed.png"),
        QStringLiteral("/icons/icon-192.png"),
        QStringLiteral("/icons/icon-512.png"),
    };
    for (const QString& path : png_paths) {
        const QByteArray body = http_get(fx.base() + path, &status);
        INFO(path.toStdString());
        REQUIRE(status == 200);
        REQUIRE(body.startsWith(QByteArray("\x89PNG", 4)));
    }

    // Browsers probe /favicon.ico regardless of the PNG <link>.
    const QByteArray ico = http_get(fx.base() + "/favicon.ico", &status);
    REQUIRE(status == 200);
    REQUIRE(ico.startsWith(QByteArray("\x00\x00\x01\x00", 4)));

    const QByteArray manifest = http_get(fx.base() + "/manifest.webmanifest", &status);
    REQUIRE(status == 200);
    REQUIRE(manifest.contains("/icons/icon-192.png"));
    REQUIRE(manifest.contains("/icons/icon-512.png"));

    fx.server.stop();
}

TEST_CASE("RemoteServer reports a port it cannot take", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture first;
    REQUIRE(first.listen());

    FakeBridge bridge;
    RemoteServer second(bridge);
    RemoteServer::Config cfg;
    cfg.port = static_cast<quint16>(first.server.port());
    REQUIRE_FALSE(second.start(cfg));
    REQUIRE_FALSE(second.running());
    // The settings dialog shows this string, so it must not be empty.
    REQUIRE_FALSE(second.last_error().isEmpty());
}

TEST_CASE("RemoteServer: a client gets hello then a full snapshot", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    QWebSocket client;
    std::vector<nlohmann::json> received;
    QObject::connect(&client, &QWebSocket::textMessageReceived,
                     [&received](const QString& text) {
                         received.push_back(nlohmann::json::parse(text.toStdString()));
                     });
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port())));

    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    REQUIRE(received[0].at("type") == "hello");
    REQUIRE(received[1].at("type") == "snapshot");
    // With no PIN set it is the web remote, and is sent what that shows.
    CHECK(received[1].at("sections").size() == pin_access().sections.size());
    for (const Section s : pin_access().sections) {
        REQUIRE(received[1].at("sections").contains(std::string(section_name(s))));
    }
    REQUIRE(wait_until([&fx] { return fx.server.client_count() == 1; }));
}

TEST_CASE("RemoteServer: a page from another site cannot open the socket", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const QUrl ws(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port()));

    // A browser names the page that opens a socket; with no PIN, a page from
    // anywhere could otherwise drive the console. It is let in only to send
    // a token, and closed when it sends none.
    for (const QString& origin : {QStringLiteral("http://evil.example"),
                                  QStringLiteral("http://127.0.0.1:1"), QStringLiteral("null")}) {
        QWebSocket foreign(origin);
        bool greeted = false;
        bool ended = false;
        QObject::connect(&foreign, &QWebSocket::textMessageReceived,
                         [&greeted](const QString&) { greeted = true; });
        QObject::connect(&foreign, &QWebSocket::errorOccurred, [&ended] { ended = true; });
        QObject::connect(&foreign, &QWebSocket::disconnected, [&ended] { ended = true; });
        foreign.open(ws);
        INFO(origin.toStdString());
        REQUIRE(wait_until([&ended] { return ended; }));
        CHECK_FALSE(greeted);
        CHECK(fx.server.client_count() == 0);
    }

    // A browser that says another site's page opens it (as one does to a
    // loopback address), even with no Origin. Sent nothing, it is closed too.
    {
        QWebSocket foreign;
        QNetworkRequest request{ws};
        request.setRawHeader("Sec-Fetch-Site", "cross-site");
        bool greeted = false;
        bool ended = false;
        QObject::connect(&foreign, &QWebSocket::textMessageReceived,
                         [&greeted](const QString&) { greeted = true; });
        QObject::connect(&foreign, &QWebSocket::errorOccurred, [&ended] { ended = true; });
        QObject::connect(&foreign, &QWebSocket::disconnected, [&ended] { ended = true; });
        foreign.open(request);
        REQUIRE(wait_until([&ended] { return ended; }));
        CHECK_FALSE(greeted);
        CHECK(fx.server.client_count() == 0);
    }

    // The server's own page connects, saying so as Firefox and Safari do.
    QWebSocket own(QStringLiteral("http://127.0.0.1:%1").arg(fx.server.port()));
    bool greeted = false;
    QObject::connect(&own, &QWebSocket::textMessageReceived,
                     [&greeted](const QString&) { greeted = true; });
    QNetworkRequest own_request{ws};
    own_request.setRawHeader("Sec-Fetch-Site", "same-origin");
    own.open(own_request);
    REQUIRE(wait_until([&greeted] { return greeted; }));
    REQUIRE(wait_until([&fx] { return fx.server.client_count() == 1; }));
}

// A page whose own name was pointed at this computer (DNS rebinding) sends
// its own name as the Host, and matches its Origin to it: refused, while the
// addresses and names that can only be this computer's are served.
TEST_CASE("RemoteServer: a request sent by another site's name is refused", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const auto status_for = [&fx](const QByteArray& host) {
        QNetworkAccessManager nam;
        QNetworkRequest request{QUrl(fx.base() + QStringLiteral("/api/v1/hello"))};
        request.setRawHeader("Host", host);
        QNetworkReply* reply = nam.get(request);
        wait_until([reply] { return reply->isFinished(); });
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        return status;
    };
    const QByteArray port = QByteArray::number(fx.server.port());
    CHECK(status_for("evil.example:" + port) == 403);
    CHECK(status_for("church.example.org:" + port) == 403);
    CHECK(status_for("127.0.0.1:" + port) == 200);
    CHECK(status_for("localhost:" + port) == 200);
    CHECK(status_for("seventhslide.local:" + port) == 200);
}

TEST_CASE("RemoteServer: a command reaches the bridge and a patch comes back", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    QWebSocket client;
    std::vector<nlohmann::json> received;
    QObject::connect(&client, &QWebSocket::textMessageReceived,
                     [&received](const QString& text) {
                         received.push_back(nlohmann::json::parse(text.toStdString()));
                     });
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    received.clear();

    client.sendTextMessage(QStringLiteral(
        R"({"type":"cmd","id":"c1","name":"slide.next","args":{}})"));

    REQUIRE(wait_until([&received] {
        return std::any_of(received.begin(), received.end(), [](const nlohmann::json& m) {
            return m.at("type") == "ack";
        });
    }));
    REQUIRE(fx.bridge.invoked.size() == 1);
    REQUIRE(fx.bridge.invoked[0] == "slide.next");

    // The coalescing timer then produces exactly one patch for the change.
    REQUIRE(wait_until([&received] {
        return std::any_of(received.begin(), received.end(), [](const nlohmann::json& m) {
            return m.at("type") == "patch";
        });
    }));
}

TEST_CASE("RemoteServer: one client's snapshot does not swallow another client's patch", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    const auto connect_client = [&fx](QWebSocket& socket, std::vector<nlohmann::json>& received) {
        QObject::connect(&socket, &QWebSocket::textMessageReceived,
                         [&received](const QString& text) {
                             received.push_back(nlohmann::json::parse(text.toStdString()));
                         });
        socket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port())));
        return wait_until([&received] { return received.size() >= 2; });
    };
    QWebSocket first;
    std::vector<nlohmann::json> first_received;
    REQUIRE(connect_client(first, first_received));
    QWebSocket second;
    std::vector<nlohmann::json> second_received;
    REQUIRE(connect_client(second, second_received));
    first_received.clear();

    // A desktop-side change, then the second client resyncs before the
    // coalescing timer would have flushed it.
    ++fx.bridge.tick;
    fx.server.mark_dirty(Section::ProgramLines);
    second.sendTextMessage(QStringLiteral(R"({"type":"resync"})"));

    REQUIRE(wait_until([&first_received] {
        return std::any_of(first_received.begin(), first_received.end(),
                           [](const nlohmann::json& m) {
                               return m.at("type") == "patch"
                                   && m.at("sections").contains("programLines");
                           });
    }));
}

// Every device keeps its own stack tab. Before, the bridge held one tab
// for every connected device, so one phone picking a tab moved the other's.
TEST_CASE("RemoteServer: each client keeps its own stack tab", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    struct Device {
        QWebSocket socket;
        std::vector<nlohmann::json> received;
        /// The tab the newest snapshot or patch with the program says.
        [[nodiscard]] std::string tab() const
        {
            std::string seen;
            for (const auto& m : received) {
                if (m.at("type") != "snapshot" && m.at("type") != "patch") {
                    continue;
                }
                if (m.at("sections").contains("program")) {
                    seen = m.at("sections").at("program").at("stack");
                }
            }
            return seen;
        }
    };
    const auto open = [&fx](Device& d, const QString& query = {}) {
        QObject::connect(&d.socket, &QWebSocket::textMessageReceived,
                         [&d](const QString& text) {
                             d.received.push_back(nlohmann::json::parse(text.toStdString()));
                         });
        d.socket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws%2").arg(fx.server.port()).arg(query)));
        return wait_until([&d] { return d.received.size() >= 2; });
    };
    Device phone;
    Device tablet;
    REQUIRE(open(phone));
    REQUIRE(open(tablet));
    CHECK(phone.tab() == "console");
    CHECK(tablet.tab() == "console");

    phone.socket.sendTextMessage(QStringLiteral(
        R"({"type":"cmd","id":"c1","name":"tab.select","args":{"stack":"lobby"}})"));
    REQUIRE(wait_until([&phone] { return phone.tab() == "lobby"; }));
    // Let any patch for the tablet arrive: it must not move the tablet.
    run_events_for(300);
    CHECK(tablet.tab() == "console");

    // A device that reconnects names its tab and gets it back.
    Device again;
    REQUIRE(open(again, QStringLiteral("?tab=lobby")));
    CHECK(again.tab() == "lobby");
}

TEST_CASE("RemoteServer: an unknown command is refused without reaching the bridge", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    QWebSocket client;
    std::vector<nlohmann::json> received;
    QObject::connect(&client, &QWebSocket::textMessageReceived,
                     [&received](const QString& text) {
                         received.push_back(nlohmann::json::parse(text.toStdString()));
                     });
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    received.clear();

    client.sendTextMessage(QStringLiteral(
        R"({"type":"cmd","id":"c9","name":"library.erase","args":{"song":"1"}})"));

    REQUIRE(wait_until([&received] { return !received.empty(); }));
    REQUIRE(received[0].at("type") == "ack");
    REQUIRE(received[0].at("ok") == false);
    REQUIRE(received[0].at("code") == "unknown_command");
    REQUIRE(fx.bridge.invoked.empty());
}

TEST_CASE("RemoteServer: a PIN gates the API and the socket", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321")));

    int status = 0;
    // Static assets stay open - the gate page is part of the app.
    http_get(fx.base() + "/", &status);
    REQUIRE(status == 200);

    // Operator data does not.
    http_get(fx.base() + "/api/v1/library/songs", &status);
    REQUIRE(status == 401);

    // Let in to send a token, and closed when it sends none.
    QWebSocket stranger;
    bool greeted = false;
    bool ended = false;
    QObject::connect(&stranger, &QWebSocket::textMessageReceived,
                     [&greeted](const QString&) { greeted = true; });
    QObject::connect(&stranger, &QWebSocket::errorOccurred, [&ended] { ended = true; });
    QObject::connect(&stranger, &QWebSocket::disconnected, [&ended] { ended = true; });
    stranger.open(socket_request(fx));
    REQUIRE(wait_until([&ended] { return ended; }));
    CHECK_FALSE(greeted);

    const QByteArray cookie = sign_in(fx, QStringLiteral("4321"));

    http_post_json(fx.base() + "/api/v1/sign-in", R"({"pin":"0000"})", &status);
    REQUIRE(status == 401);

    http_get(fx.base() + "/api/v1/library/songs", &status, cookie);
    REQUIRE(status == 200);

    // The socket is let in by the cookie its upgrade carries, as any
    // request is, and not by the sign-in in its address: that one waits
    // for a token, and is closed.
    QWebSocket by_address;
    bool address_ended = false;
    QObject::connect(&by_address, &QWebSocket::disconnected,
                     [&address_ended] { address_ended = true; });
    QObject::connect(&by_address, &QWebSocket::errorOccurred,
                     [&address_ended] { address_ended = true; });
    const QByteArray token = cookie.mid(cookie.indexOf('=') + 1);
    by_address.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws?token=%2")
                             .arg(fx.server.port())
                             .arg(QString::fromLatin1(token))));
    REQUIRE(wait_until([&address_ended] { return address_ended; }));
    CHECK(fx.server.client_count() == 0);

    QWebSocket client;
    std::vector<nlohmann::json> received;
    QObject::connect(&client, &QWebSocket::textMessageReceived,
                     [&received](const QString& text) {
                         received.push_back(nlohmann::json::parse(text.toStdString()));
                     });
    client.open(socket_request(fx, cookie));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    REQUIRE(received[0].at("type") == "hello");
    REQUIRE(received[1].at("type") == "snapshot");
}

TEST_CASE("RemoteServer: every API route but the gate refuses a device not signed in",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321")));

    struct Route {
        const char* pattern;  // as the server registers it
        const char* url;      // nullptr: not asked here
        int status;           // for a device not signed in
        bool post = false;
        const char* body = "{}";  // posted
    };
    // A route answers 401 only from its own check of the sign-in; a URL that
    // matched no route would answer 404, so a 401 also proves the row's URL
    // reached its route.
    const std::vector<Route> routes = {
        {"/api/v1/hello", "/api/v1/hello", 200},
        {"/api/v1/sign-in", nullptr, 0, true},  // the PIN itself; its 401 is a wrong PIN
        {"/api/v1/ws", nullptr, 0},             // a WebSocket's: "a PIN gates the API and the socket"
        {"/api/v1/schema", "/api/v1/schema", 401},
        {"/api/v1/state", "/api/v1/state", 401},
        {"/api/v1/state/<arg>", "/api/v1/state/show", 401},
        {"/api/v1/commands/<arg>", "/api/v1/commands/bible.resolve", 401, true,
         R"({"bible":"0b1e","reference":"John 3:16"})"},
        {"/api/v1/library/<arg>", "/api/v1/library/songs", 401},
        {"/api/v1/thumbs/output/<arg>", "/api/v1/thumbs/output/main?slide=0", 401},
        {"/api/v1/thumbs/media/<arg>/<arg>", "/api/v1/thumbs/media/images/a.png", 401},
        {"/api/v1/thumbs/freeform/<arg>",
         "/api/v1/thumbs/freeform/6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a", 401},
        {"/api/v1/thumbs/web-page/<arg>",
         "/api/v1/thumbs/web-page/6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a", 401},
        {"/api/v1/thumbs/live-source/<arg>", "/api/v1/thumbs/live-source/cam", 401},
    };
    for (const Route& route : routes) {
        if (route.url == nullptr) {
            continue;
        }
        INFO(route.url);
        const QString url = fx.base() + QString::fromLatin1(route.url);
        const auto ask = [&](const Headers& headers) {
            return route.post ? post(url, route.body, headers) : get(url, headers);
        };
        const Answer answer = ask({});
        CHECK(answer.status == route.status);
        if (route.status == 200) {
            CHECK(answer.json().at("needsPin") == true);
            CHECK(answer.json().at("signedIn") == false);
        } else {
            CHECK(answer.json().at("code") == "unauthorized");
        }
        // One sent by another site's name is turned away before it is asked
        // to sign in.
        // So is one another site's page made: its browser names that page,
        // or says it is another site's.
        for (const Headers& headers :
             {Headers{{"Host", "evil.example"}}, Headers{{"Origin", "http://evil.example"}},
              Headers{{"Sec-Fetch-Site", "cross-site"}}}) {
            const Answer foreign = ask(headers);
            CHECK(foreign.status == 403);
            CHECK(foreign.json().at("code") == "forbidden");
        }
    }
    CHECK(fx.bridge.invoked.empty());

    // Signed in, the web remote uses what its client uses and nothing else,
    // and still only from the server's own page. A program's token, even
    // one that may only read, reads every route, from anywhere.
    const QByteArray cookie = sign_in(fx, QStringLiteral("4321"));
    const QByteArray reader = fx.make_token({});
    const auto& pin_reads = pin_access().reads;
    for (const Route& route : routes) {
        if (route.url == nullptr) {
            continue;
        }
        INFO(route.url);
        const QString url = fx.base() + QString::fromLatin1(route.url);
        const auto ask = [&](const Headers& headers) {
            return route.post ? post(url, route.body, headers) : get(url, headers);
        };
        std::string_view path = std::string_view(route.pattern).substr(8);  // past /api/v1/
        if (path == "library/<arg>") {
            path = "library/songs";  // a list goes by its own name
        }
        const Answer remote = ask({{"Cookie", cookie}});
        if (path == "hello" || std::ranges::find(pin_reads, path) != pin_reads.end()) {
            CHECK(remote.status != 401);
            CHECK(remote.status != 403);
        } else {
            CHECK(remote.status == 403);
            CHECK(remote.json().at("code") == "forbidden");
        }
        CHECK(ask({{"Cookie", cookie}, {"Host", "evil.example"}}).status == 403);
        for (const Headers& headers :
             {bearer(reader), Headers{{"Authorization", "Bearer " + reader}, {"Host", "evil.example"}},
              Headers{{"Authorization", "Bearer " + reader}, {"Origin", "http://evil.example"}}}) {
            const Answer program = ask(headers);
            CHECK(program.status != 401);
            CHECK(program.status != 403);
        }
    }

    // The lists the page does not show need a token.
    for (const char* list : {"bible-books", "bible-chapters", "bible-verses", "services", "service-tags"}) {
        INFO(list);
        const QString url = fx.base() + "/api/v1/library/" + list;
        const Answer remote = get(url, {{"Cookie", cookie}});
        CHECK(remote.status == 403);
        CHECK(remote.json().at("code") == "forbidden");
        CHECK(get(url, bearer(reader)).status == 200);
    }

    // Every route the server's sources register is in the table, once for
    // each time it is registered (a second method on a path is a route of
    // its own). A path built at run time, as the static files' are, is not
    // seen here.
    std::multiset<std::string> registered;
    const QRegularExpression api_path(QStringLiteral(R"re("(/api/[^"]+)")re"));
    for (const auto& entry : std::filesystem::directory_iterator(SEVENTHSLIDE_REMOTE_SRC_DIR)) {
        if (entry.path().extension() != ".cpp") {
            continue;
        }
        const QString source = QString::fromStdString(seventhslide::test::read_file(entry.path()));
        for (const auto& match : api_path.globalMatch(source)) {
            registered.insert(match.captured(1).toStdString());
        }
    }
    std::multiset<std::string> tested;
    for (const Route& route : routes) {
        tested.insert(route.pattern);
    }
    CHECK(registered == tested);
    // What the web remote may read is written without the prefix, so it is
    // not counted here; each is a route all the same, a library list the
    // one that takes its name.
    for (const std::string_view read : pin_reads) {
        INFO(read);
        CHECK(registered.contains(read.starts_with("library/") ? "/api/v1/library/<arg>"
                                                               : "/api/v1/" + std::string(read)));
    }
}

TEST_CASE("RemoteServer: a socket closes when the token it opened with expires", "[remote]")
{
    // The API refuses an expired token; an open socket must not outlive it,
    // or a device would keep the live state with no PIN for as long as it
    // stayed connected.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321"), std::chrono::seconds(2)));

    const QByteArray cookie = sign_in(fx, QStringLiteral("4321"));

    QWebSocket client;
    bool greeted = false;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&greeted](const QString& text) {
        greeted = greeted || nlohmann::json::parse(text.toStdString()).at("type") == "snapshot";
    });
    client.open(socket_request(fx, cookie));
    REQUIRE(wait_until([&greeted] { return greeted; }));
    CHECK(client.state() == QAbstractSocket::ConnectedState);

    REQUIRE(wait_until([&client] { return client.state() == QAbstractSocket::UnconnectedState; },
                       6000));
    // And the token is refused from here on, as the client finds when it
    // tries to reconnect.
    int status = 0;
    http_get(fx.base() + "/api/v1/library/songs", &status, cookie);
    CHECK(status == 401);
}

TEST_CASE("RemoteServer: a signed-in socket stays open past its token once the PIN is removed",
          "[remote]")
{
    // With no PIN everyone may connect, so a socket admitted under the old
    // PIN must not be dropped when that PIN's token would have expired.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321"), std::chrono::seconds(2)));

    const QByteArray cookie = sign_in(fx, QStringLiteral("4321"));

    QWebSocket client;
    bool greeted = false;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&greeted](const QString& text) {
        greeted = greeted || nlohmann::json::parse(text.toStdString()).at("type") == "snapshot";
    });
    client.open(socket_request(fx, cookie));
    REQUIRE(wait_until([&greeted] { return greeted; }));

    fx.server.set_pin({});
    // Past the token's two seconds, with margin.
    run_events_for(3500);
    CHECK(client.state() == QAbstractSocket::ConnectedState);
}

namespace {

/// Open ``client``, signed in with ``pin`` on ``fx``, and wait until it is
/// greeted; the cookie it signed in by.
QByteArray open_signed_in(Fixture& fx, QWebSocket& client, const QString& pin)
{
    const QByteArray cookie = sign_in(fx, pin);
    bool greeted = false;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&greeted](const QString& text) {
        greeted = greeted || nlohmann::json::parse(text.toStdString()).at("type") == "snapshot";
    });
    client.open(socket_request(fx, cookie));
    REQUIRE(wait_until([&greeted] { return greeted; }));
    return cookie;
}

} // namespace

TEST_CASE("RemoteServer: saving settings with the same PIN keeps signed-in devices connected",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321")));
    QWebSocket client;
    const QByteArray cookie = open_signed_in(fx, client, QStringLiteral("4321"));

    // As each save of the settings does, with or without the spaces the
    // field trims.
    fx.server.set_pin(QStringLiteral("4321"));
    fx.server.set_pin(QStringLiteral(" 4321 "));
    // Time for a close to arrive, which must not.
    run_events_for(500);
    CHECK(client.state() == QAbstractSocket::ConnectedState);
    CHECK(fx.server.client_count() == 1);
    int status = 0;
    http_get(fx.base() + "/api/v1/library/songs", &status, cookie);
    CHECK(status == 200);
}

TEST_CASE("RemoteServer: a new PIN closes every signed-in socket", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321")));
    QWebSocket first;
    QWebSocket second;
    (void)open_signed_in(fx, first, QStringLiteral("4321"));
    const QByteArray cookie = open_signed_in(fx, second, QStringLiteral("4321"));
    // A program's token is not the PIN's.
    Client program;
    QNetworkRequest with_token = socket_request(fx);
    with_token.setRawHeader("Authorization", "Bearer " + fx.make_token());
    program.socket.open(with_token);
    REQUIRE(program.wait_greeted());
    REQUIRE(fx.server.client_count() == 3);

    fx.server.set_pin(QStringLiteral("8765"));
    REQUIRE(wait_until([&] {
        return first.state() == QAbstractSocket::UnconnectedState
               && second.state() == QAbstractSocket::UnconnectedState;
    }));
    CHECK(wait_until([&fx] { return fx.server.client_count() == 1; }));
    int status = 0;
    http_get(fx.base() + "/api/v1/library/songs", &status, cookie);
    CHECK(status == 401);
    CHECK_FALSE(program.ended);
}

TEST_CASE("RemoteServer: every answer says how a browser may use it", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    fx.bridge.thumbs = [](const ThumbRequest&) {
        return PendingThumb{[] {
            ThumbResult out;
            out.ok = true;
            out.mime = "image/jpeg";
            out.bytes = "jpeg";
            return out;
        }};
    };
    REQUIRE(fx.listen());

    struct Expect {
        const char* path;
        int status;
        const char* cache;
    };
    for (const Expect& e : {Expect{"/", 200, "no-cache"},
                            Expect{"/js/main.js", 200, "no-cache"},
                            Expect{"/api/v1/hello", 200, "no-store"},
                            Expect{"/api/v1/library/songs", 200, "no-store"},
                            // The web remote reads no state, and no list its
                            // page does not show.
                            Expect{"/api/v1/state", 403, "no-store"},
                            Expect{"/api/v1/library/no-such-list", 403, "no-store"},
                            Expect{"/api/v1/thumbs/media/images/a.png?width=160&revision=1", 200,
                                   "private, max-age=31536000, immutable"},
                            Expect{"/nothing/here", 404, nullptr}}) {
        INFO(e.path);
        const auto [status, headers, body] = get(fx.base() + QString::fromLatin1(e.path));
        CHECK(status == e.status);
        CHECK(headers.value("x-content-type-options") == "nosniff");
        CHECK(headers.value("referrer-policy") == "no-referrer");
        CHECK(headers.value("cross-origin-resource-policy") == "same-origin");
        CHECK(headers.value("permissions-policy") == "camera=(), microphone=(), geolocation=()");
        const QByteArray csp = headers.value("content-security-policy");
        CHECK(csp.contains("default-src 'self'"));
        CHECK(csp.contains("frame-ancestors 'none'"));
        CHECK(csp.contains("connect-src 'self' ws://127.0.0.1:" + QByteArray::number(fx.server.port())
                           + ";"));
        if (e.cache != nullptr) {
            CHECK(headers.value("cache-control") == e.cache);
        }
        // Only a program's request is answered to any page.
        CHECK_FALSE(headers.contains("access-control-allow-origin"));
    }
}

TEST_CASE("RemoteServer: a page on another site can send neither a sign-in nor a command",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));
    const QByteArray cookie = sign_in(fx, QStringLiteral("2468"));
    const QString sign_in_url = fx.base() + "/api/v1/sign-in";
    const QString command_url = fx.base() + "/api/v1/commands/show.clear";

    // A browser says which page it sends for, and sends this device's cookie
    // with it whatever page that is.
    for (const char* origin : {"http://evil.example", "null"}) {
        INFO(origin);
        CHECK(post(sign_in_url, R"({"pin":"0000"})", {{"Origin", origin}}).status == 403);
        const Answer answer = post(command_url, "{}", {{"Origin", origin}, {"Cookie", cookie}});
        CHECK(answer.status == 403);
        CHECK(answer.json().at("code") == "forbidden");
    }
    // Or leaves that out, and sends a form: the types a page may send another
    // site without asking it first.
    for (const char* type : {"text/plain", "application/x-www-form-urlencoded"}) {
        INFO(type);
        CHECK(post(sign_in_url, R"({"pin":"0000"})", {{"Content-Type", type}}).status == 400);
        // A command over HTTP is no web remote's at all: its client runs
        // them on its socket.
        const Answer answer = post(command_url, "{}", {{"Content-Type", type}, {"Cookie", cookie}});
        CHECK(answer.status == 403);
        CHECK(answer.json().at("code") == "forbidden");
    }
    // Nor does following a link, or showing a picture, run one.
    CHECK(get(command_url, {{"Cookie", cookie}}).status == 404);

    // The server's own page may sign in, and none of those PINs was counted
    // against this device. The type is told by its name, whatever follows
    // it. It runs no command over HTTP either.
    const Headers own{{"Origin", fx.base().toLatin1()},
                      {"Content-Type", "Application/JSON; charset=utf-8"},
                      {"Cookie", cookie}};
    CHECK(post(sign_in_url, R"({"pin":"2468"})", own).status == 200);
    CHECK(post(command_url, "{}", own).status == 403);
    CHECK(fx.bridge.invoked.empty());

    // A page anywhere that holds a program's token sends it as it likes.
    const QByteArray secret = fx.make_token();
    CHECK(post(command_url, "{}",
               {{"Origin", "http://evil.example"}, {"Content-Type", "text/plain"},
                {"Authorization", "Bearer " + secret}})
              .status
          == 200);
    CHECK(fx.bridge.invoked == std::vector<std::string>{"show.clear"});
}

TEST_CASE("RemoteServer: a request that fails says why, under its status and its code", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321")));
    const Headers signed_in = bearer(fx.make_token());
    const auto api = [&fx](const char* path) -> QString {
        return fx.base() + "/api/v1/" + path;
    };
    const auto says = [](const Answer& answer, int status, const char* code) {
        INFO(answer.body.toStdString());
        CHECK(answer.status == status);
        const auto body = answer.json();
        REQUIRE(body.is_object());
        CHECK(body.at("code") == code);
        CHECK_FALSE(body.at("error").get<std::string>().empty());
        return body;
    };
    /// A command that came to nothing also says it is not ok, as its answer
    /// on the WebSocket does.
    const auto command_says = [&](const char* name, const QByteArray& args, int status,
                                  const char* code) {
        INFO(name << " " << args.toStdString());
        const auto body =
            says(post(api("commands/") + QString::fromLatin1(name), args, signed_in), status, code);
        CHECK(body.at("ok") == false);
        return body;
    };

    command_says("library.erase", "{}", 404, "unknown_command");
    command_says("slide.goTo", "{}", 400, "invalid_args");
    // What a token may not do is said last: a name the API does not have,
    // then arguments the command does not take, whoever asks.
    const Headers reader = bearer(fx.make_token({}, "Captions PC"));
    says(post(api("commands/library.erase"), "{}", reader), 404, "unknown_command");
    says(post(api("commands/slide.goTo"), "{}", reader), 400, "invalid_args");
    CHECK(says(post(api("commands/slide.goTo"), R"({"line":1})", reader), 403, "forbidden")
              .at("error")
          == "This needs a token with the control scope.");
    says(get(api("library/songs"), bearer("ss_wrong")), 401, "unauthorized");
    command_says("slide.goTo", "{nope", 400, "invalid_args");
    command_says("slide.goTo", "[1]", 400, "invalid_args");
    command_says("show.clear", "null", 400, "invalid_args");
    // It has no connection whose tab it could move.
    command_says("tab.select", R"({"stack":"lobby"})", 409, "refused");
    CHECK(fx.bridge.invoked.empty());

    fx.bridge.refuses = true;
    CHECK(command_says("song.play", R"({"song":"0b1e"})", 409, "refused").at("error")
          == "Nothing is live on that stack.");
    fx.bridge.refuses = false;
    fx.bridge.throws = true;
    command_says("slide.next", "", 500, "failed");
    says(get(api("library/songs"), signed_in), 500, "failed");
    fx.bridge.throws = false;

    says(post(api("commands/slide.next"), R"({"pad":")" + QByteArray(64 * 1024, 'x') + R"("})",
              signed_in),
         413, "too_large");
    says(get(api("library/no-such-list"), signed_in), 404, "not_found");
    says(get(api("state/library"), signed_in), 404, "not_found");
    says(get(api("state?stack=no-such-stack"), signed_in), 404, "not_found");
    says(get(api("thumbs/output/Main"), signed_in), 404, "not_found");

    says(post(api("sign-in"), R"({"pin":"0000"})"), 401, "unauthorized");
    // Straight after a wrong PIN. (A read of the state and a thumbnail asked
    // too often have tests of their own.)
    says(post(api("sign-in"), R"({"pin":"4321"})"), 429, "too_many");
}

TEST_CASE("RemoteServer: a command over HTTP runs on the console's tab and moves no one's",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    // A device on another tab, which hears of what the command changed.
    QWebSocket phone;
    std::vector<nlohmann::json> received;
    QObject::connect(&phone, &QWebSocket::textMessageReceived, [&received](const QString& text) {
        received.push_back(nlohmann::json::parse(text.toStdString()));
    });
    phone.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws?tab=lobby").arg(fx.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    CHECK(received[1].at("sections").at("program").at("stack") == "lobby");
    received.clear();

    const QString commands = fx.base() + "/api/v1/commands/";
    const Headers program = bearer(fx.make_token());
    const Answer moved = post(commands + "slide.goTo", R"({"line":2})", program);
    CHECK(moved.status == 200);
    CHECK(moved.json() == nlohmann::json{{"ok", true}});
    CHECK(fx.bridge.invoked == std::vector<std::string>{"slide.goTo"});
    CHECK(fx.bridge.last_args == nlohmann::json{{"line", 2}});
    CHECK(fx.bridge.last_view.stack == "console");
    REQUIRE(wait_until([&received] { return !received.empty(); }));
    CHECK(received[0].at("type") == "patch");
    CHECK(received[0].at("sections").at("program").at("stack") == "lobby");

    // No body is no arguments, and a stack named is the bridge's to work.
    CHECK(post(commands + "slide.next", "", program).status == 200);
    CHECK(fx.bridge.last_args == nlohmann::json::object());
    CHECK(post(commands + "slide.next", R"({"stack":"lobby"})", program).status == 200);
    CHECK(fx.bridge.last_args == nlohmann::json{{"stack", "lobby"}});
    CHECK(fx.bridge.last_view.stack == "console");

    // A command that answers a question answers it here.
    CHECK(post(commands + "bible.resolve", R"({"bible":"0b1e","reference":"John 3:16"})", program)
              .json()
          == nlohmann::json{{"ok", true}, {"data", {{"found", true}}}});
}

TEST_CASE("RemoteServer: the state over HTTP is what a snapshot holds, of the stack asked for",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    RemoteServer::Config cfg;
    cfg.limits.state_reads_per_second = 100;
    REQUIRE(fx.start(cfg));
    const QString state = fx.base() + "/api/v1/state";
    const Headers program = bearer(fx.make_token({}));
    const auto read = [&program](const QString& url) { return get(url, program); };

    View console;
    fx.bridge.settle(console);
    const Answer all = read(state);
    CHECK(all.status == 200);
    CHECK(all.json()
          == nlohmann::json{
              {"sections", protocol::section_bodies(fx.bridge, console, all_sections())}});
    for (const Section s : all_sections()) {
        const std::string name(section_name(s));
        INFO(name);
        CHECK(read(state + "/" + QString::fromStdString(name)).json()
              == fx.bridge.section(s, console));
    }

    // Asked for by name, a stack is shown whatever it holds; the console's
    // tab, not named, as a device on it sees it.
    const auto lobby = read(state + "/program?stack=lobby").json();
    CHECK(lobby.at("stack") == "lobby");
    CHECK(lobby.at("exact") == true);
    CHECK(read(state + "?stack=lobby").json().at("sections").at("program") == lobby);
    CHECK(read(state + "/program").json().at("exact") == false);
}

TEST_CASE("RemoteServer: the schema is served as the tables make it", "[remote][schema]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const Answer answer = get(fx.base() + "/api/v1/schema", bearer(fx.make_token({})));
    CHECK(answer.status == 200);
    CHECK(answer.json() == protocol::schema());
    // The web remote's client reads none.
    CHECK(get(fx.base() + "/api/v1/schema").status == 403);
}

TEST_CASE("RemoteServer: a request another site's page made reads nothing and draws nothing",
          "[remote]")
{
    // A browser says where a request comes from (Sec-Fetch-Site) to an
    // address it trusts, such as 127.0.0.1: a page in a browser on this
    // computer. With no PIN, a picture on another site's page could
    // otherwise make the remote draw.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    fx.bridge.thumbs = [](const ThumbRequest&) {
        return PendingThumb{[] {
            ThumbResult out;
            out.ok = true;
            out.mime = "image/jpeg";
            out.bytes = "jpeg";
            return out;
        }};
    };
    REQUIRE(fx.listen());

    const auto status_for = [&fx](const QString& path, const QByteArray& site,
                                  const QByteArray& origin = {}) {
        QNetworkAccessManager nam;
        QNetworkRequest request{QUrl(fx.base() + path)};
        if (!site.isEmpty()) {
            request.setRawHeader("Sec-Fetch-Site", site);
        }
        if (!origin.isEmpty()) {
            request.setRawHeader("Origin", origin);
        }
        QNetworkReply* reply = nam.get(request);
        wait_until([reply] { return reply->isFinished(); });
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        return status;
    };
    // A new revision each time, so no answer comes from the cache.
    int revision = 0;
    const auto fresh = [&revision](const char* path) {
        return QString::fromLatin1(path) + QStringLiteral("&revision=%1").arg(++revision);
    };

    // Another site's page, or another port's on this computer (the same
    // site, another origin), is refused before it is asked to sign in.
    for (const QByteArray& site : {QByteArray("cross-site"), QByteArray("same-site")}) {
        INFO(site.toStdString());
        CHECK(status_for(fresh("/api/v1/thumbs/media/images/a.png?width=160"), site) == 403);
        CHECK(status_for(fresh("/api/v1/thumbs/output/main?slide=0"), site) == 403);
        CHECK(status_for(QStringLiteral("/api/v1/library/songs"), site) == 403);
        CHECK(status_for(QStringLiteral("/api/v1/state"), site) == 403);
        CHECK(status_for(QStringLiteral("/api/v1/hello"), site) == 403);
    }
    // A browser that names another site's page as the Origin.
    CHECK(status_for(fresh("/api/v1/thumbs/media/images/a.png?width=160"), {},
                     "http://evil.example")
          == 403);
    CHECK(status_for(QStringLiteral("/api/v1/library/songs"), {}, "http://evil.example") == 403);
    CHECK(status_for(QStringLiteral("/api/v1/hello"), {}, "http://evil.example") == 403);
    CHECK(fx.bridge.thumb_renders == 0);

    // The remote's own page, the user's own address or icon, and a client
    // that says nothing.
    for (const QByteArray& site : {QByteArray("same-origin"), QByteArray("none"), QByteArray()}) {
        INFO(site.toStdString());
        CHECK(status_for(fresh("/api/v1/thumbs/media/images/a.png?width=160"), site) == 200);
        CHECK(status_for(QStringLiteral("/api/v1/library/songs"), site) == 200);
        CHECK(status_for(QStringLiteral("/api/v1/hello"), site) == 200);
    }
    CHECK(fx.bridge.thumb_renders == 3);

    // A link on another site still opens the page.
    CHECK(status_for(QStringLiteral("/"), "cross-site") == 200);
    CHECK(status_for(QStringLiteral("/js/main.js"), "cross-site") == 200);
}

TEST_CASE("RemoteServer: with no PIN the library is readable", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    int status = 0;
    const QByteArray body = http_get(fx.base() + "/api/v1/library/songs?q=abc&limit=5", &status);
    REQUIRE(status == 200);
    const auto parsed = nlohmann::json::parse(body.toStdString());
    REQUIRE(parsed.at("rows").is_array());
    REQUIRE(parsed.at("rows")[0].at("kind") == "songs");
}

TEST_CASE("RemoteServer: a search reaches the bridge as it was typed", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    // As a browser's form encoding writes it (URLSearchParams): a space is
    // "+", a "+" is "%2B"; and percent-encoded UTF-8.
    const auto query_of = [&fx](const char* encoded) {
        int status = 0;
        const QByteArray body =
            http_get(fx.base() + "/api/v1/library/songs?q=" + encoded + "&limit=5", &status);
        REQUIRE(status == 200);
        return nlohmann::json::parse(body.toStdString()).at("rows")[0].at("query").get<std::string>();
    };
    CHECK(query_of("amazing+grace") == "amazing grace");
    CHECK(query_of("amazing%20grace") == "amazing grace");
    CHECK(query_of("c%2B%2B") == "c++");
    CHECK(query_of("%C3%89glise") == "\xC3\x89glise");
}

TEST_CASE("RemoteServer: a folder reaches the bridge by its uid, as sent", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    const auto folder_of = [&fx](const QString& query) {
        int status = 0;
        const QByteArray body = http_get(fx.base() + "/api/v1/library/images" + query, &status);
        REQUIRE(status == 200);
        const auto rows = nlohmann::json::parse(body.toStdString()).at("rows");
        return rows[0].at("folder").get<std::string>();
    };
    CHECK(folder_of("?folder=6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a")
          == "6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a");
    // Absent or empty: the top level.
    CHECK(folder_of("") == "");
    CHECK(folder_of("?folder=") == "");
}

TEST_CASE("RemoteServer: a library list's own parameters reach the bridge", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    const Headers reader = bearer(fx.make_token({}));
    const auto row_of = [&](const char* asked) {
        return get(fx.base() + "/api/v1/library/" + asked, reader).json().at("rows")[0];
    };
    const auto verses = row_of("bible-verses?bible=0b1e&book=1+John&chapter=3&limit=999");
    CHECK(verses.at("bible") == "0b1e");
    CHECK(verses.at("book") == "1 John");
    CHECK(verses.at("chapter") == 3);
    CHECK(verses.at("limit") == 200);  // as many as one page holds
    CHECK(row_of("services?tag=Holy+Week&q=east").at("tag") == "Holy Week");
}

TEST_CASE("RemoteServer: a Freeform or web page thumbnail names its record by uid",
          "[remote][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    std::vector<std::pair<std::string, std::string>> asked;
    fx.bridge.thumbs = [&asked](const ThumbRequest& r) {
        asked.emplace_back(r.kind, r.name);
        return PendingThumb{};
    };
    REQUIRE(fx.listen());

    int status = 0;
    (void)http_get(fx.base() + "/api/v1/thumbs/freeform/6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a?width=160",
                   &status);
    CHECK(status == 404);  // the fake bridge has no such picture
    (void)http_get(fx.base() + "/api/v1/thumbs/web-page/0b1e?width=160", &status);
    CHECK(status == 404);
    REQUIRE(asked.size() == 2);
    CHECK(asked[0] == std::pair<std::string, std::string>{"freeform",
                                                           "6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a"});
    CHECK(asked[1] == std::pair<std::string, std::string>{"web-page", "0b1e"});
}

TEST_CASE("RemoteServer: wrong-typed or non-object frames are refused, not fatal", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    QWebSocket client;
    std::vector<nlohmann::json> received;
    QObject::connect(&client, &QWebSocket::textMessageReceived,
                     [&received](const QString& text) {
                         received.push_back(nlohmann::json::parse(text.toStdString()));
                     });
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    received.clear();

    // Each of these used to throw nlohmann::json::type_error out of the slot.
    client.sendTextMessage(QStringLiteral(R"({"type":"cmd","id":5,"name":"slide.next"})"));
    client.sendTextMessage(QStringLiteral(R"({"type":7})"));
    client.sendTextMessage(QStringLiteral(R"({"type":"cmd","id":"c2","name":["slide.next"]})"));
    client.sendTextMessage(QStringLiteral("[1,2,3]"));
    REQUIRE(wait_until([&received] { return received.size() >= 4; }));

    // The server is still serving: a well-formed command goes through.
    received.clear();
    client.sendTextMessage(
        QStringLiteral(R"({"type":"cmd","id":"ok","name":"slide.next","args":{}})"));
    REQUIRE(wait_until([&received] {
        return std::any_of(received.begin(), received.end(), [](const nlohmann::json& m) {
            return m.at("type") == "ack" && m.at("id") == "ok" && m.at("ok") == true;
        });
    }));
}

TEST_CASE("RemoteServer: a message nested as deep as a message can be is refused, not fatal",
          "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));
    const QByteArray deep = QByteArray(32 * 1024 - 64, '[') + QByteArray(32 * 1024 - 64, ']');

    // A sign-in body: refused as a wrong PIN.
    int status = 0;
    http_post_json(fx.base() + "/api/v1/sign-in", R"({"pin":"2468","a":)" + deep + "}", &status);
    CHECK(status == 401);

    // A message on the socket: refused, and the socket still serves.
    Fixture no_pin;
    REQUIRE(no_pin.listen());
    QWebSocket client;
    std::vector<nlohmann::json> received;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&received](const QString& text) {
        received.push_back(nlohmann::json::parse(text.toStdString()));
    });
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(no_pin.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    received.clear();
    client.sendTextMessage(QString::fromLatin1(
        R"({"type":"cmd","id":"deep","name":"slide.next","args":{"a":)" + deep + "}}"));
    client.sendTextMessage(QStringLiteral(R"({"type":"cmd","id":"ok","name":"slide.next"})"));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    CHECK(received[0].at("type") == "error");
    CHECK(received[0].at("code") == "invalid_args");
    CHECK(received[1].at("type") == "ack");
    CHECK(received[1].at("ok") == true);
    CHECK(no_pin.bridge.invoked.size() == 1);
}

TEST_CASE("RemoteServer: a malformed PIN body is refused before auth, not fatal", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    int status = 0;
    // Each on a server of its own: a wrong PIN locks its sender out a while.
    for (const QByteArray& body : {QByteArray(R"({"pin":123})"), QByteArray("[]"),
                                  QByteArray("5"), QByteArray("{nope")}) {
        Fixture fx;
        REQUIRE(fx.listen(QStringLiteral("0123")));
        INFO(body.toStdString());
        http_post_json(fx.base() + "/api/v1/sign-in", body, &status);
        REQUIRE(status == 401);
        // Still up.
        http_get(fx.base() + "/api/v1/hello", &status);
        REQUIRE(status == 200);
    }
    // The real PIN, leading zero intact, works.
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("0123")));
    http_post_json(fx.base() + "/api/v1/sign-in", R"({"pin":"0123"})", &status);
    REQUIRE(status == 200);
}

TEST_CASE("RemoteServer: a wrong PIN makes its sender wait before the next, and says how long",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));

    int status = 0;
    http_post_json(fx.base() + "/api/v1/sign-in", R"({"pin":"0000"})", &status);
    REQUIRE(status == 401);
    // Even the right PIN, straight after.
    const QByteArray body = http_post_json(fx.base() + "/api/v1/sign-in", R"({"pin":"2468"})", &status);
    REQUIRE(status == 429);
    CHECK(nlohmann::json::parse(body.toStdString()).at("retryAfterSec") == 1);
    // Once the second has passed, it signs in.
    REQUIRE(wait_until([&] {
        http_post_json(fx.base() + "/api/v1/sign-in", R"({"pin":"2468"})", &status);
        return status != 429;
    }, 4000));
    CHECK(status == 200);
}

TEST_CASE("RemoteServer: a message or frame over 64 KiB closes the socket", "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    QWebSocket client;
    int snapshots = 0;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&snapshots](const QString& text) {
        if (nlohmann::json::parse(text.toStdString()).at("type") == "snapshot") {
            ++snapshots;
        }
    });
    SECTION("in one frame") { client.setOutgoingFrameSize(2 * 1024 * 1024); }
    SECTION("in frames under the cap") { client.setOutgoingFrameSize(16 * 1024); }
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&snapshots] { return snapshots == 1; }));
    REQUIRE(fx.server.client_count() == 1);

    const auto padded = [](int bytes) {
        return QStringLiteral(R"({"type":"resync","pad":"%1"})").arg(QString(bytes, QLatin1Char('x')));
    };
    // Under the cap: answered.
    client.sendTextMessage(padded(60 * 1024));
    REQUIRE(wait_until([&snapshots] { return snapshots == 2; }));

    // Over it: closed. Just over, so the client has sent it all by then; even
    // so, a close while bytes are still arriving may reset the connection,
    // and a reset drops the close frame unread (macOS does). The code on the
    // wire is the next two tests', read off a raw socket.
    client.sendTextMessage(padded(65 * 1024));
    REQUIRE(wait_until([&client] { return client.state() == QAbstractSocket::UnconnectedState; }));
    INFO("close code " << client.closeCode() << ", socket error " << client.error());
    CHECK((client.closeCode() == QWebSocketProtocol::CloseCodeTooMuchData
           || client.error() == QAbstractSocket::RemoteHostClosedError));
    CHECK(wait_until([&fx] { return fx.server.client_count() == 0; }));
    CHECK(snapshots == 2);
}

namespace {

/// A frame the server sent: its opcode and payload.
struct ServerFrame {
    int opcode = 0;
    QByteArray payload;
};

/// The whole frames in ``bytes``, as the server sent them (its frames are not
/// masked); a frame not all there yet is left out.
std::vector<ServerFrame> frames_in(const QByteArray& bytes)
{
    std::vector<ServerFrame> out;
    qsizetype at = 0;
    while (at + 2 <= bytes.size()) {
        const int opcode = static_cast<quint8>(bytes[at]) & 0x0F;
        quint64 length = static_cast<quint8>(bytes[at + 1]) & 0x7F;
        qsizetype header = 2;
        const int extra = length == 126 ? 2 : length == 127 ? 8 : 0;
        if (at + header + extra > bytes.size()) {
            break;
        }
        if (extra > 0) {
            length = 0;
            for (int i = 0; i < extra; ++i) {
                length = (length << 8) | static_cast<quint8>(bytes[at + header + i]);
            }
            header += extra;
        }
        if (at + header + static_cast<qsizetype>(length) > bytes.size()) {
            break;
        }
        out.push_back({opcode, bytes.mid(at + header, static_cast<qsizetype>(length))});
        at += header + static_cast<qsizetype>(length);
    }
    return out;
}

/// The server's close code, from the frames it sent: 0 until a close frame
/// arrives.
int close_code_in(const QByteArray& bytes)
{
    for (const auto& f : frames_in(bytes)) {
        if (f.opcode == 0x8 && f.payload.size() >= 2) {
            return (static_cast<quint8>(f.payload[0]) << 8) | static_cast<quint8>(f.payload[1]);
        }
    }
    return 0;
}

/// A frame as a client sends it: ``first`` its first byte (FIN and opcode),
/// masked with zeros, which leaves ``payload`` as it is.
QByteArray client_frame(char first, const QByteArray& payload)
{
    QByteArray frame(1, first);
    const auto length = static_cast<quint64>(payload.size());
    if (length < 126) {
        frame += static_cast<char>(0x80 | length);
    } else if (length <= 0xFFFF) {
        frame += static_cast<char>(0x80 | 126);
        frame += static_cast<char>((length >> 8) & 0xFF);
        frame += static_cast<char>(length & 0xFF);
    } else {
        frame += static_cast<char>(0x80 | 127);
        for (int shift = 56; shift >= 0; shift -= 8) {
            frame += static_cast<char>((length >> shift) & 0xFF);
        }
    }
    frame += QByteArray(4, '\0');
    return frame + payload;
}

/// ``raw`` connected to ``fx``'s WebSocket and past its handshake, with what
/// the server sends from then on gathered in ``in``.
void open_raw(QTcpSocket& raw, QByteArray& in, Fixture& fx)
{
    raw.connectToHost(QHostAddress::LocalHost, fx.server.port());
    REQUIRE(raw.waitForConnected(4000));
    const QByteArray host = "127.0.0.1:" + QByteArray::number(fx.server.port());
    raw.write("GET /api/v1/ws HTTP/1.1\r\nHost: " + host + "\r\nOrigin: http://" + host
              + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n");
    QObject::connect(&raw, &QTcpSocket::readyRead, [&raw, &in] { in += raw.readAll(); });
    REQUIRE(wait_until([&in] { return in.contains("\r\n\r\n"); }));
    REQUIRE(in.startsWith("HTTP/1.1 101"));
    REQUIRE(wait_until([&fx] { return fx.server.client_count() == 1; }));
    in.remove(0, in.indexOf("\r\n\r\n") + 4);
}

}  // namespace

TEST_CASE("RemoteServer: a message over 64 KiB in frames under it closes with 1009",
          "[remote][limits]")
{
    // Read off a raw socket, so that no reset can drop the close frame: the
    // server has taken in all but the last frame before it is sent.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    QTcpSocket raw;
    QByteArray in;
    open_raw(raw, in, fx);

    // 64 KiB of a text message in four frames, the first a text frame and the
    // rest continuations, none of them final.
    raw.write(client_frame('\x01', QByteArray(16 * 1024, 'x')));
    for (int i = 0; i < 3; ++i) {
        raw.write(client_frame('\x00', QByteArray(16 * 1024, 'x')));
    }
    // A ping between frames is answered once the server has read them all.
    raw.write(client_frame('\x89', "read"));
    REQUIRE(wait_until([&in] {
        const auto frames = frames_in(in);
        return std::any_of(frames.begin(), frames.end(), [](const ServerFrame& f) {
            return f.opcode == 0xA && f.payload == "read";
        });
    }));
    CHECK(close_code_in(in) == 0);

    // The final frame takes the message past the cap.
    raw.write(client_frame('\x80', QByteArray(1024, 'x')));
    REQUIRE(wait_until([&in] { return close_code_in(in) != 0; }));
    CHECK(close_code_in(in) == QWebSocketProtocol::CloseCodeTooMuchData);
    CHECK(wait_until([&fx] { return fx.server.client_count() == 0; }));
}

TEST_CASE("RemoteServer: a frame announced over 64 KiB closes the socket before it is read",
          "[remote][limits]")
{
    // The message cap alone reads the whole frame first. A frame whose header
    // says 1 MiB, of which a little is sent, is refused at the header.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    QTcpSocket raw;
    QByteArray in;
    open_raw(raw, in, fx);

    // A final text frame of 1 MiB, masked as a client's are, and 1 KiB of it.
    QByteArray frame("\x81\xff", 2);
    for (int shift = 56; shift >= 0; shift -= 8) {
        frame += static_cast<char>((quint64{1024 * 1024} >> shift) & 0xFF);
    }
    frame += QByteArray(4, '\0');  // a mask of zeros leaves the payload as it is
    frame += QByteArray(1024, 'x');
    raw.write(frame);

    // Answered at once (QWebSocket waits 5 s for the rest of a frame).
    QElapsedTimer clock;
    clock.start();
    REQUIRE(wait_until([&in] { return close_code_in(in) != 0; }, 3000));
    CHECK(close_code_in(in) == QWebSocketProtocol::CloseCodeTooMuchData);
    CHECK(clock.elapsed() < 3000);
    CHECK(wait_until([&fx] { return fx.server.client_count() == 0; }));
}

TEST_CASE("RemoteServer: a socket that answers no pings is closed", "[remote][limits]")
{
    // As a phone that went to sleep or left the network: its connection
    // is still open, and nothing comes back on it.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    RemoteServer::Config cfg;
    cfg.limits.ping_interval = std::chrono::milliseconds(300);
    REQUIRE(fx.start(cfg));
    QTcpSocket raw;
    QByteArray in;
    open_raw(raw, in, fx);

    REQUIRE(wait_until([&fx] { return fx.server.client_count() == 0; }, 8000));
    CHECK(wait_until([&raw] { return raw.state() == QAbstractSocket::UnconnectedState; }));
    const auto frames = frames_in(in);
    CHECK(std::count_if(frames.begin(), frames.end(),
                        [](const ServerFrame& f) { return f.opcode == 0x9; })
          == cfg.limits.unanswered_pings);
}

TEST_CASE("RemoteServer: a socket that answers pings stays, and hears a tick each time",
          "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    RemoteServer::Config cfg;
    cfg.limits.ping_interval = std::chrono::milliseconds(300);
    REQUIRE(fx.start(cfg));
    QWebSocket client;
    int ticks = 0;
    double tick = 0;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&](const QString& text) {
        const auto msg = nlohmann::json::parse(text.toStdString());
        if (msg.at("type") == "hello") {
            tick = msg.at("tickSec").get<double>();
        }
        ticks += msg.at("type") == "tick" ? 1 : 0;
    });
    // A QWebSocket answers pings by itself, as a browser does.
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&ticks] { return ticks >= 5; }));
    CHECK(tick == 0.3);
    CHECK(client.state() == QAbstractSocket::ConnectedState);
    CHECK(fx.server.client_count() == 1);
}

TEST_CASE("RemoteServer: a sign-in body over 64 KiB is answered 413", "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));

    int status = 0;
    // Within what a connection may send (a larger one is cut off unread).
    const QByteArray big = R"({"pin":"2468","pad":")" + QByteArray(128 * 1024, 'x') + R"("})";
    http_post_json(fx.base() + "/api/v1/sign-in", big, &status);
    CHECK(status == 413);
    // Not a wrong PIN, and the server still signs a device in.
    http_post_json(fx.base() + "/api/v1/sign-in", R"({"pin":"2468"})", &status);
    CHECK(status == 200);
}

namespace {

/// A connection to ``port`` on ``loopback``: 127.0.0.1, or ::1, which the
/// server counts as another address. False when it does not connect.
bool connect_raw(QTcpSocket& raw,
                 quint16 port,
                 QHostAddress::SpecialAddress loopback = QHostAddress::LocalHost)
{
    raw.connectToHost(QHostAddress(loopback), port);
    return raw.waitForConnected(4000);
}

/// What ``raw`` is sent in answer to a GET of ``path``, with ``header`` if
/// any; empty when the connection is closed first.
QByteArray get_raw(QTcpSocket& raw, const QByteArray& path, const QByteArray& header = {})
{
    QByteArray in;
    const auto conn = QObject::connect(&raw, &QTcpSocket::readyRead, [&] { in += raw.readAll(); });
    raw.write("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n"
              + (header.isEmpty() ? QByteArray() : header + "\r\n") + "\r\n");
    wait_until([&] {
        return raw.state() != QAbstractSocket::ConnectedState
               || (in.contains("\r\n\r\n") && in.contains("}"));
    });
    QObject::disconnect(conn);
    return in;
}

bool closed(const QTcpSocket& raw)
{
    return raw.state() == QAbstractSocket::UnconnectedState;
}

RemoteServer::Config with_limits(const std::function<void(RemoteServer::Limits&)>& set)
{
    RemoteServer::Config cfg;
    set(cfg.limits);
    return cfg;
}

} // namespace

TEST_CASE("Listener: a connection from an address it does not admit is closed unread",
          "[remote][limits]")
{
    // RemoteServer admits only private networks; loopback is one, so the
    // listener is tried here with a rule that admits nobody.
    seventhslide::test::ensure_qt_application();
    QHttpServer http;
    int handled = 0;
    http.route(QStringLiteral("/"), [&handled] {
        ++handled;
        return QStringLiteral("served");
    });
    auto* listener = new seventhslide::remote::Listener(
        {}, [](const QHostAddress&) { return false; });
    REQUIRE(listener->listen(QHostAddress::LocalHost, 0));
    const quint16 port = listener->serverPort();
    REQUIRE(http.bind(listener));

    QTcpSocket raw;
    REQUIRE(connect_raw(raw, port));
    CHECK(get_raw(raw, "/").isEmpty());
    REQUIRE(wait_until([&raw] { return closed(raw); }));
    CHECK(handled == 0);
}

TEST_CASE("RemoteServer: past the connections it takes, one more is closed as it opens",
          "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) {
        l.http.connections = 3;
        l.http.connections_per_address = 3;
    })));

    std::vector<std::unique_ptr<QTcpSocket>> held;
    for (int i = 0; i < 3; ++i) {
        held.push_back(std::make_unique<QTcpSocket>());
        REQUIRE(connect_raw(*held.back(), fx.server.port()));
        CHECK(get_raw(*held.back(), "/api/v1/hello").startsWith("HTTP/1.1 200"));
    }
    QTcpSocket one_more;
    REQUIRE(connect_raw(one_more, fx.server.port()));
    CHECK(get_raw(one_more, "/api/v1/hello").isEmpty());
    CHECK(wait_until([&one_more] { return closed(one_more); }));

    // One of them closing makes room again.
    held.front()->abort();
    REQUIRE(wait_until([&fx] {
        QTcpSocket again;
        return connect_raw(again, fx.server.port())
               && get_raw(again, "/api/v1/hello").startsWith("HTTP/1.1 200");
    }));
    CHECK_FALSE(closed(*held[1]));
    CHECK_FALSE(closed(*held[2]));
}

TEST_CASE("RemoteServer: one address holds only its share of the connections", "[remote][limits]")
{
    // Every computer has two loopback addresses that are two addresses to
    // the server: 127.0.0.1 and ::1.
    seventhslide::test::ensure_qt_application();
    {
        Fixture fx;
        REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) {
            l.http.connections = 10;
            l.http.connections_per_address = 2;
        })));
        QTcpSocket first;
        QTcpSocket second;
        QTcpSocket third;
        REQUIRE(connect_raw(first, fx.server.port()));
        REQUIRE(connect_raw(second, fx.server.port()));
        CHECK(get_raw(second, "/api/v1/hello").startsWith("HTTP/1.1 200"));
        REQUIRE(connect_raw(third, fx.server.port()));
        CHECK(get_raw(third, "/api/v1/hello").isEmpty());

        // Another address still gets in.
        QTcpSocket other;
        if (!connect_raw(other, fx.server.port(), QHostAddress::LocalHostIPv6)) {
            SKIP("This computer has no IPv6 loopback");
        }
        CHECK(get_raw(other, "/api/v1/hello").startsWith("HTTP/1.1 200"));
    }
    {
        // When all are taken, the address holding the most gives up its
        // oldest to one holding fewer.
        Fixture fx;
        REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) {
            l.http.connections = 3;
            l.http.connections_per_address = 3;
        })));
        std::vector<std::unique_ptr<QTcpSocket>> held;
        for (int i = 0; i < 3; ++i) {
            held.push_back(std::make_unique<QTcpSocket>());
            REQUIRE(connect_raw(*held.back(), fx.server.port()));
            CHECK(get_raw(*held.back(), "/api/v1/hello").startsWith("HTTP/1.1 200"));
        }
        QTcpSocket other;
        REQUIRE(connect_raw(other, fx.server.port(), QHostAddress::LocalHostIPv6));
        CHECK(get_raw(other, "/api/v1/hello").startsWith("HTTP/1.1 200"));
        CHECK(wait_until([&held] { return closed(*held[0]); }));
        CHECK_FALSE(closed(*held[1]));
        CHECK_FALSE(closed(*held[2]));
    }
}

TEST_CASE("RemoteServer: a request larger than it takes is not read, and is cut off",
          "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) {
        l.http.answer_within = std::chrono::seconds(5);
    })));

    QTcpSocket raw;
    REQUIRE(connect_raw(raw, fx.server.port()));
    QByteArray in;
    QObject::connect(&raw, &QTcpSocket::readyRead, [&] { in += raw.readAll(); });
    // A body announced far past anything the remote takes, given to the
    // system a piece at a time, each once the last has left: Windows takes
    // a whole write of any size at once while its send buffer has room, so
    // what it takes says nothing then. Piece by piece, the system takes what
    // its buffers at both ends hold, a few MiB, and what the server reads.
    constexpr qint64 announced = 256LL * 1024 * 1024;
    constexpr qint64 piece = 1024 * 1024;
    raw.write("POST /api/v1/sign-in HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: "
              + QByteArray::number(announced) + "\r\n\r\n");
    qint64 given = 0;
    const auto feed = [&] {
        while (given < announced && raw.bytesToWrite() < piece) {
            raw.write(QByteArray(piece, 'x'));
            given += piece;
        }
    };
    QObject::connect(&raw, &QTcpSocket::bytesWritten, feed);
    feed();
    qint64 taken = 0;
    REQUIRE(wait_until([&] {
        if (!closed(raw)) {
            taken = given - raw.bytesToWrite();
        }
        return closed(raw);
    }, 10'000));
    // Read in full, it would all have gone.
    CHECK(taken < announced / 2);
    CHECK(in.isEmpty());

    int status = 0;
    http_get(fx.base() + "/api/v1/hello", &status);
    CHECK(status == 200);
}

TEST_CASE("RemoteServer: one address reads the state only so often", "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) { l.state_reads_per_second = 2; })));
    const QString url = fx.base() + "/api/v1/state/show";
    const QByteArray secret = fx.make_token({});

    // At once, though a busy computer can take more than a second to answer
    // them all.
    QNetworkAccessManager nam;
    std::vector<QNetworkReply*> replies;
    constexpr int k_asked = 12;
    for (int i = 0; i < k_asked; ++i) {
        QNetworkRequest request{QUrl(url)};
        request.setRawHeader("Authorization", "Bearer " + secret);
        replies.push_back(nam.get(request));
    }
    int served = 0;
    for (QNetworkReply* reply : replies) {
        const Answer answer = answer_of(reply);
        if (answer.status == 200) {
            ++served;
            continue;
        }
        CHECK(answer.status == 429);
        CHECK(answer.json().at("code") == "too_many");
        CHECK(answer.json().at("retryAfterSec") == 1);
        CHECK(answer.headers.value("retry-after") == "1");
    }
    CHECK(served >= 2);
    CHECK(served < k_asked);

    // Another address has its own share, where this computer has another.
    QTcpSocket other;
    if (connect_raw(other, fx.server.port(), QHostAddress::LocalHostIPv6)) {
        CHECK(get_raw(other, "/api/v1/state/show", "Authorization: Bearer " + secret)
                  .startsWith("HTTP/1.1 200"));
    }
    // Nothing else is held back, and the state is there again a second on.
    CHECK(get(fx.base() + "/api/v1/library/songs").status == 200);
    CHECK(wait_until([&] { return get(url, bearer(secret)).status == 200; }, 5000));
}

TEST_CASE("RemoteServer: a resync is a read of the state, and as limited", "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) { l.state_reads_per_second = 2; })));
    Client phone;
    phone.socket.open(socket_request(fx));
    REQUIRE(phone.wait_greeted());
    phone.received.clear();

    constexpr int k_asked = 12;
    for (int i = 0; i < k_asked; ++i) {
        phone.socket.sendTextMessage(QStringLiteral(R"({"type":"resync"})"));
    }
    // Answered in order, so all of them by the time a command is.
    REQUIRE(phone.run("slide.next").at("ok") == true);
    const auto sent = [&phone](std::string_view type) {
        return std::ranges::count(phone.received, type, [](const nlohmann::json& m) {
            return m.at("type").get<std::string>();
        });
    };
    CHECK(sent("snapshot") >= 2);
    CHECK(sent("error") > 0);
    CHECK(sent("snapshot") + sent("error") == k_asked);
    CHECK(phone.first("error").at("code") == "too_many");
}

TEST_CASE("RemoteServer: a connection that sends nothing is closed", "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) {
        l.http.answer_within = std::chrono::seconds(1);
    })));
    QTcpSocket raw;
    REQUIRE(connect_raw(raw, fx.server.port()));
    QElapsedTimer clock;
    clock.start();
    REQUIRE(wait_until([&raw] { return closed(raw); }, 8000));
    CHECK(clock.elapsed() >= 900);
}

TEST_CASE("RemoteServer: a connection answered in time is kept for its next request",
          "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) {
        l.http.answer_within = std::chrono::seconds(2);
    })));
    QTcpSocket raw;
    REQUIRE(connect_raw(raw, fx.server.port()));
    // Each answer gives the connection its time again: four requests over
    // more than the two seconds, all answered on one connection.
    QElapsedTimer clock;
    clock.start();
    for (int i = 0; i < 4; ++i) {
        CHECK(get_raw(raw, "/api/v1/hello").startsWith("HTTP/1.1 200"));
        const qint64 next = (i + 1) * 800;
        wait_until([&] { return clock.elapsed() >= next; });
    }
    CHECK(get_raw(raw, "/api/v1/hello").startsWith("HTTP/1.1 200"));
    // Then left idle, it is closed.
    CHECK(wait_until([&raw] { return closed(raw); }, 8000));
}

TEST_CASE("RemoteServer: a WebSocket is not closed for sending no request", "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) {
        l.http.answer_within = std::chrono::milliseconds(500);
    })));
    QWebSocket client;
    int snapshots = 0;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&snapshots](const QString& text) {
        snapshots += nlohmann::json::parse(text.toStdString()).at("type") == "snapshot" ? 1 : 0;
    });
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&snapshots] { return snapshots == 1; }));
    // Several times the time an HTTP connection has.
    run_events_for(2000);
    CHECK(client.state() == QAbstractSocket::ConnectedState);
    CHECK(fx.server.client_count() == 1);
}

TEST_CASE("RemoteServer: past the sockets it takes, one more is closed as it opens",
          "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    int total = 3;
    int per_address = 3;
    SECTION("from everyone") { per_address = 8; }
    SECTION("from one address") { total = 32; }
    REQUIRE(fx.start(with_limits([&](RemoteServer::Limits& l) {
        l.sockets = total;
        l.sockets_per_address = per_address;
    })));

    const QUrl url(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(fx.server.port()));
    std::vector<std::unique_ptr<QWebSocket>> sockets;
    for (int i = 0; i < 3; ++i) {
        sockets.push_back(std::make_unique<QWebSocket>());
        sockets.back()->open(url);
    }
    REQUIRE(wait_until([&fx] { return fx.server.client_count() == 3; }));
    QWebSocket one_more;
    one_more.open(url);
    REQUIRE(wait_until([&one_more] {
        return one_more.state() == QAbstractSocket::UnconnectedState;
    }));
    CHECK(one_more.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated);
    CHECK(fx.server.client_count() == 3);
}

TEST_CASE("RemoteServer: a failing route answers 500 and keeps serving", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());

    fx.bridge.throws = true;
    int status = 0;
    const QByteArray body = http_get(fx.base() + "/api/v1/library/songs", &status);
    REQUIRE(status == 500);
    REQUIRE(nlohmann::json::parse(body.toStdString()).at("error") == "internal error");

    fx.bridge.throws = false;
    http_get(fx.base() + "/api/v1/library/songs", &status);
    REQUIRE(status == 200);
}

namespace {

/// An encode the test releases, recording where it ran.
struct HeldEncode {
    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    std::atomic<int> runs = 0;
    std::atomic<bool> off_main_thread = false;
    QThread* main_thread = QThread::currentThread();

    PendingThumb pending()
    {
        return {[this] {
            ++runs;
            off_main_thread = QThread::currentThread() != main_thread;
            released.wait_for(std::chrono::seconds(5));
            ThumbResult out;
            out.ok = true;
            out.mime = "image/png";
            out.bytes = "encoded-pixels";
            return out;
        }};
    }
};

struct PendingGet {
    QNetworkAccessManager nam;
    QNetworkReply* reply = nullptr;

    explicit PendingGet(const QString& url) { reply = nam.get(QNetworkRequest{QUrl(url)}); }
    bool finish() { return wait_until([this] { return reply->isFinished(); }); }
    [[nodiscard]] int status() const
    {
        return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }
};

}  // namespace

TEST_CASE("RemoteServer encodes a thumbnail off the GUI thread and keeps serving", "[remote][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    HeldEncode held;
    fx.bridge.thumbs = [&](const ThumbRequest&) { return held.pending(); };
    REQUIRE(fx.listen());

    PendingGet thumb(fx.base() + "/api/v1/thumbs/output/Main?width=320&revision=7");
    REQUIRE(wait_until([&] { return held.runs == 1; }));

    // The encode is still held, and the server answers other requests.
    int status = 0;
    (void)http_get(fx.base() + "/api/v1/hello", &status);
    CHECK(status == 200);
    CHECK(!thumb.reply->isFinished());

    held.release.set_value();
    REQUIRE(thumb.finish());
    CHECK(thumb.status() == 200);
    CHECK(thumb.reply->header(QNetworkRequest::ContentTypeHeader).toString() == "image/png");
    // Behind the PIN: a browser may keep it, a shared cache may not.
    CHECK(thumb.reply->rawHeader("Cache-Control") == "private, max-age=31536000, immutable");
    CHECK(thumb.reply->readAll() == "encoded-pixels");
    CHECK(held.off_main_thread);
}

TEST_CASE("RemoteServer shares one encode between requests for the same thumbnail", "[remote][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    HeldEncode held;
    fx.bridge.thumbs = [&](const ThumbRequest&) { return held.pending(); };
    REQUIRE(fx.listen());

    const QString url = fx.base() + "/api/v1/thumbs/output/Main?width=640&revision=3";
    PendingGet first(url);
    REQUIRE(wait_until([&] { return held.runs == 1; }));
    PendingGet second(url);
    // Let the second request reach the server while the encode is held.
    run_events_for(200);
    held.release.set_value();
    REQUIRE(first.finish());
    REQUIRE(second.finish());
    CHECK(first.status() == 200);
    CHECK(second.status() == 200);
    CHECK(first.reply->readAll() == "encoded-pixels");
    CHECK(second.reply->readAll() == "encoded-pixels");

    // And the result was cached: a third request neither renders nor encodes.
    int status = 0;
    CHECK(http_get(url, &status) == "encoded-pixels");
    CHECK(status == 200);
    CHECK(held.runs == 1);
    CHECK(fx.bridge.thumb_renders == 1);
}

TEST_CASE("RemoteServer answers a failed thumbnail encode with 404", "[remote][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    fx.bridge.thumbs = [](const ThumbRequest&) {
        return PendingThumb{[]() -> ThumbResult { throw std::runtime_error("bad pixels"); }};
    };
    REQUIRE(fx.listen());
    int status = 0;
    (void)http_get(fx.base() + "/api/v1/thumbs/output/Main?width=320&revision=1", &status);
    CHECK(status == 404);
    // No thumbnail at all is a 404 too.
    fx.bridge.thumbs = nullptr;
    (void)http_get(fx.base() + "/api/v1/thumbs/output/Main?width=320&revision=2", &status);
    CHECK(status == 404);
}

TEST_CASE("RemoteServer recovers when rendering a thumbnail throws", "[remote][thumbs]")
{
    // A render that throws answers 500, and must leave nothing behind that a
    // later request for the same thumbnail would wait on.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    bool fail = true;
    fx.bridge.thumbs = [&](const ThumbRequest&) -> PendingThumb {
        if (fail) {
            throw std::runtime_error("render failed");
        }
        return {[] {
            ThumbResult out;
            out.ok = true;
            out.mime = "image/png";
            out.bytes = "second-try";
            return out;
        }};
    };
    REQUIRE(fx.listen());
    const QString url = fx.base() + "/api/v1/thumbs/output/Main?width=320&revision=5";
    int status = 0;
    (void)http_get(url, &status);
    CHECK(status == 500);

    fail = false;
    status = 0;
    CHECK(http_get(url, &status) == "second-try");
    CHECK(status == 200);
}

TEST_CASE("RemoteServer stops cleanly with a thumbnail encode in flight", "[remote][thumbs]")
{
    // stop() drops the waiting requests and the cache. The encode still
    // running must not answer a dead request or refill the cache, and the
    // restarted server encodes afresh.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    HeldEncode held;
    fx.bridge.thumbs = [&](const ThumbRequest&) { return held.pending(); };
    REQUIRE(fx.listen());
    {
        PendingGet thumb(fx.base() + "/api/v1/thumbs/output/Main?width=320&revision=9");
        REQUIRE(wait_until([&] { return held.runs == 1; }));
        fx.server.stop();
        held.release.set_value();
        // Let the finished encode's result reach the stopped server.
        run_events_for(200);
    }

    REQUIRE(fx.listen());
    int status = 0;
    CHECK(http_get(fx.base() + "/api/v1/thumbs/output/Main?width=320&revision=9", &status) == "encoded-pixels");
    CHECK(status == 200);
    CHECK(held.runs == 2);
}

namespace {

PendingThumb ready_thumb(const ThumbRequest&)
{
    return {[] {
        ThumbResult out;
        out.ok = true;
        out.mime = "image/png";
        out.bytes = "pixels";
        return out;
    }};
}

}  // namespace

TEST_CASE("RemoteServer draws a burst of new thumbnails at once and the rest in turn",
          "[remote][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    fx.bridge.thumbs = ready_thumb;
    RemoteServer::Config cfg;
    cfg.render_burst = 2;
    cfg.render_interval = std::chrono::milliseconds(100);
    REQUIRE(fx.start(cfg));

    QElapsedTimer clock;
    clock.start();
    std::vector<std::unique_ptr<PendingGet>> gets;
    for (int r = 0; r < 5; ++r) {
        gets.push_back(std::make_unique<PendingGet>(
            fx.base() + QStringLiteral("/api/v1/thumbs/output/Main?width=320&revision=%1").arg(r)));
    }
    for (const auto& get : gets) {
        REQUIRE(get->finish());
        CHECK(get->status() == 200);
    }
    CHECK(fx.bridge.thumb_renders == 5);
    // Two at once, then one each 100 ms: the fifth is drawn 300 ms after the
    // server starts at the soonest.
    CHECK(clock.elapsed() >= 250);
}

TEST_CASE("RemoteServer draws no new revision past its budget, and answers 503 past the queue",
          "[remote][thumbs]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    fx.bridge.thumbs = ready_thumb;
    RemoteServer::Config cfg;
    cfg.render_burst = 1;
    cfg.render_interval = std::chrono::hours(1);
    cfg.max_waiting_renders = 2;
    REQUIRE(fx.start(cfg));

    const auto url = [&fx](int r) {
        return fx.base() + QStringLiteral("/api/v1/thumbs/freeform/a7?width=320&revision=%1").arg(r);
    };
    int status = 0;
    CHECK(http_get(url(0), &status) == "pixels");
    CHECK(status == 200);
    CHECK(fx.bridge.thumb_renders == 1);

    // Revisions asked for past the budget: two wait, the third is turned away.
    std::vector<std::unique_ptr<PendingGet>> gets;
    for (int r = 1; r <= 3; ++r) {
        gets.push_back(std::make_unique<PendingGet>(url(r)));
    }
    const auto finished = [&gets] {
        return std::count_if(gets.begin(), gets.end(),
                             [](const auto& get) { return get->reply->isFinished(); });
    };
    REQUIRE(wait_until([&finished] { return finished() == 1; }));
    run_events_for(200);
    CHECK(finished() == 1);
    for (const auto& get : gets) {
        if (get->reply->isFinished()) {
            CHECK(get->status() == 503);
            CHECK(get->reply->rawHeader("Retry-After") == "1");
            CHECK(nlohmann::json::parse(get->reply->readAll().toStdString()).at("code") == "busy");
        }
    }
    CHECK(fx.bridge.thumb_renders == 1);

    // What is cached is still served.
    CHECK(http_get(url(0), &status) == "pixels");
    CHECK(status == 200);
}

TEST_CASE("RemoteServer draws waiting thumbnails first asked first drawn", "[remote][thumbs]")
{
    // One draw every three seconds. The first is drawn at once and the
    // second waits; a third asked once the budget has earned a draw, but
    // before the queue's timer has run, is drawn after the second, not
    // ahead of it.
    seventhslide::test::ensure_qt_application();
    std::vector<int> drawn;
    Fixture fx;
    fx.bridge.thumbs = [&drawn](const ThumbRequest& r) {
        drawn.push_back(r.slide_index);
        return ready_thumb(r);
    };
    constexpr int k_interval_ms = 3000;
    RemoteServer::Config cfg;
    cfg.render_burst = 1;
    cfg.render_interval = std::chrono::milliseconds(k_interval_ms);
    REQUIRE(fx.start(cfg));
    // Started once the server has, whose budget counts from its start: a time
    // on this clock is at least as long on the budget's.
    QElapsedTimer clock;
    clock.start();

    const auto slide = [&fx](int i) {
        return std::make_unique<PendingGet>(
            fx.base() + QStringLiteral("/api/v1/thumbs/output/Main?width=320&slide=%1&revision=%1").arg(i));
    };
    std::vector<std::unique_ptr<PendingGet>> gets;
    gets.push_back(slide(0));
    REQUIRE(wait_until([&drawn] { return drawn.size() == 1; }));
    // The budget earns its next draw an interval from the start, and the
    // second slide's timer runs an interval after it is asked for: asked at
    // half an interval, it leaves half an interval between the two for the
    // third. A busy computer's event loop can be late into either by far
    // less than that; how late it was is said, should it be too late.
    wait_until([&clock] { return clock.elapsed() >= k_interval_ms / 2; }, k_interval_ms);
    const qint64 second_at = clock.elapsed();
    INFO("the first drawn and the second asked at " << second_at << " ms");
    REQUIRE(second_at < k_interval_ms - 500);
    gets.push_back(slide(1));  // waits; its timer runs an interval from now
    wait_until([&clock] { return clock.elapsed() >= k_interval_ms + 100; }, 2 * k_interval_ms);
    const qint64 third_at = clock.elapsed();
    INFO("the third asked at " << third_at << " ms");
    REQUIRE(drawn.size() == 1);
    REQUIRE(third_at < second_at + k_interval_ms - 200);
    gets.push_back(slide(2));
    for (const auto& get : gets) {
        REQUIRE(get->finish());
        CHECK(get->status() == 200);
    }
    CHECK(drawn == std::vector<int>{0, 1, 2});
}

TEST_CASE("RemoteServer serves a large deck's gallery of new thumbnails, none turned away",
          "[remote][thumbs]")
{
    // A tablet showing a deck of 120 slides asks for them all at once, each
    // on a connection of its own here, so all wait together. macOS keeps no
    // more than 128 waiting to be taken, whatever the listener asks for.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    fx.bridge.thumbs = ready_thumb;
    RemoteServer::Config cfg;
    cfg.limits.http.connections = 200;
    cfg.limits.http.connections_per_address = 200;
    REQUIRE(fx.start(cfg));

    std::vector<std::unique_ptr<PendingGet>> gets;
    for (int i = 0; i < 120; ++i) {
        gets.push_back(std::make_unique<PendingGet>(
            fx.base() + QStringLiteral("/api/v1/thumbs/output/Main?width=320&slide=%1&revision=1").arg(i)));
    }
    int served = 0;
    for (const auto& get : gets) {
        REQUIRE(get->finish());
        served += get->status() == 200 ? 1 : 0;
    }
    CHECK(served == 120);
    CHECK(fx.bridge.thumb_renders == 120);
}

TEST_CASE("RemoteServer answers a waiting thumbnail the bridge cannot draw",
          "[remote][thumbs]")
{
    // Slide 1's render throws (500) and slide 2 has no thumbnail (404), both
    // drawn after waiting their turn behind slide 0. Neither answer is kept:
    // asked again, each is drawn again.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    bool fail = true;
    fx.bridge.thumbs = [&fail](const ThumbRequest& r) -> PendingThumb {
        if (fail && r.slide_index == 1) {
            throw std::runtime_error("render failed");
        }
        if (fail && r.slide_index == 2) {
            return {};
        }
        return ready_thumb(r);
    };
    RemoteServer::Config cfg;
    cfg.render_burst = 1;
    cfg.render_interval = std::chrono::milliseconds(500);
    REQUIRE(fx.start(cfg));

    const auto url = [&fx](int i) {
        return fx.base() + QStringLiteral("/api/v1/thumbs/output/Main?width=320&slide=%1&revision=1").arg(i);
    };
    int status = 0;
    CHECK(http_get(url(0), &status) == "pixels");
    PendingGet throws(url(1));
    PendingGet missing(url(2));
    REQUIRE(throws.finish());
    REQUIRE(missing.finish());
    CHECK(throws.status() == 500);
    CHECK(missing.status() == 404);
    CHECK(fx.bridge.thumb_renders == 3);

    fail = false;
    CHECK(http_get(url(1), &status) == "pixels");
    CHECK(status == 200);
    CHECK(http_get(url(2), &status) == "pixels");
    CHECK(status == 200);
}

TEST_CASE("RemoteServer draws thumbnails with a burst of none", "[remote][thumbs]")
{
    // Taken as a burst of one: a budget of nothing would leave every miss
    // waiting for ever.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    fx.bridge.thumbs = ready_thumb;
    RemoteServer::Config cfg;
    cfg.render_burst = 0;
    cfg.render_interval = std::chrono::milliseconds(10);
    REQUIRE(fx.start(cfg));

    std::vector<std::unique_ptr<PendingGet>> gets;
    for (int r = 0; r < 3; ++r) {
        gets.push_back(std::make_unique<PendingGet>(
            fx.base() + QStringLiteral("/api/v1/thumbs/freeform/a7?width=320&revision=%1").arg(r)));
    }
    for (const auto& get : gets) {
        REQUIRE(get->finish());
        CHECK(get->status() == 200);
    }
}

TEST_CASE("RemoteServer: a thumbnail drawn past the time to send a request is still answered",
          "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    HeldEncode held;
    fx.bridge.thumbs = [&held](const ThumbRequest&) { return held.pending(); };
    REQUIRE(fx.start(with_limits([](RemoteServer::Limits& l) {
        l.http.answer_within = std::chrono::seconds(1);
    })));

    PendingGet get(fx.base() + "/api/v1/thumbs/output/main?width=160&revision=held");
    REQUIRE(wait_until([&held] { return held.runs == 1; }));
    // Twice the time a connection has to send, waiting for the server.
    QElapsedTimer clock;
    clock.start();
    wait_until([&clock] { return clock.elapsed() >= 2000; });
    held.release.set_value();
    REQUIRE(get.finish());
    CHECK(get.status() == 200);
}

// ---- Programs and their tokens ---------------------------------------------

namespace {

/// Ask ``url`` what a browser asks before it sends a request from another
/// page.
Answer options(const QString& url, const Headers& headers)
{
    QNetworkAccessManager nam;
    QNetworkRequest request{QUrl(url)};
    for (const auto& [name, value] : headers) {
        request.setRawHeader(name, value);
    }
    return answer_of(nam.sendCustomRequest(request, "OPTIONS"));
}

/// The message that gives a socket ``secret``.
QString auth_message(const QByteArray& secret)
{
    return QString::fromStdString(
        nlohmann::json{{"type", "auth"}, {"token", secret.toStdString()}}.dump());
}

/// Open ``client`` on ``fx`` with ``secret`` on its upgrade.
void open_with_token(Fixture& fx, Client& client, const QByteArray& secret)
{
    QNetworkRequest request = socket_request(fx);
    request.setRawHeader("Authorization", "Bearer " + secret);
    client.socket.open(request);
}

/// Wait until ``client`` is connected; whether it is.
bool wait_connected(Client& client)
{
    return wait_until([&client] {
        return client.socket.state() == QAbstractSocket::ConnectedState || client.ended;
    }) && !client.ended;
}

}  // namespace

TEST_CASE("RemoteServer: a program's token reads and runs from any page, by any name",
          "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));
    const QByteArray secret = fx.make_token({Scope::Control});
    const QString state = fx.base() + "/api/v1/state/show";

    // It is told what it may do.
    const Answer hello = get(fx.base() + "/api/v1/hello", bearer(secret));
    CHECK(hello.status == 200);
    CHECK(hello.json().at("scopes") == nlohmann::json{"read", "control"});
    CHECK(hello.json().at("needsPin") == true);
    CHECK(hello.json().at("signedIn") == true);
    CHECK(hello.json().at("webRemote") == true);

    // A program's request is no browser's own: no one asks which name it was
    // sent to or which page sent it, and any page may read the answer. Never
    // with credentials: a browser sends the web remote's cookie to no other
    // page.
    const Headers elsewhere{{"Authorization", "Bearer " + secret},
                            {"Host", "deck.example"},
                            {"Origin", "http://dashboard.example"}};
    const Answer read = get(state, elsewhere);
    CHECK(read.status == 200);
    CHECK(read.headers.value("access-control-allow-origin") == "*");
    CHECK(read.headers.value("access-control-expose-headers") == "Retry-After");
    CHECK_FALSE(read.headers.contains("access-control-allow-credentials"));
    CHECK(post(fx.base() + "/api/v1/commands/slide.next", "", elsewhere).status == 200);
    CHECK(fx.bridge.invoked == std::vector<std::string>{"slide.next"});
    // Each use is noted, for Settings to show when it was last used.
    CHECK(fx.used == std::vector<std::string>{"id1", "id1", "id1"});

    // A token this computer did not give is refused, and the page that sent
    // it may read why.
    for (const QByteArray& wrong : {QByteArray("Bearer ss_wrong"), QByteArray("Bearer"),
                                    QByteArray("Basic c2VjcmV0"), QByteArray("ss_wrong")}) {
        INFO(wrong.toStdString());
        const Answer refused = get(state, {{"Authorization", wrong}});
        CHECK(refused.status == 401);
        CHECK(refused.json().at("code") == "unauthorized");
        CHECK(refused.headers.value("access-control-allow-origin") == "*");
    }
    CHECK(get(fx.base() + "/api/v1/hello", bearer("ss_wrong")).status == 401);
    // So is one revoked.
    fx.revoke(secret);
    CHECK(get(state, bearer(secret)).status == 401);

    // Wrong tokens are no wrong PINs: a program left with a revoked one
    // locks no phone out.
    CHECK(post(fx.base() + "/api/v1/sign-in", R"({"pin":"2468"})").status == 200);
    // And the PIN is the web remote's: a program signs in with nothing.
    const QByteArray other = fx.make_token();
    const Answer sign_in_too = post(fx.base() + "/api/v1/sign-in", R"({"pin":"2468"})", bearer(other));
    CHECK(sign_in_too.status == 403);
    CHECK(sign_in_too.json().at("code") == "forbidden");
}

TEST_CASE("RemoteServer: a token runs only the commands its scopes grant", "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const QString commands = fx.base() + "/api/v1/commands/";
    const auto ask = [&](const QByteArray& secret, const char* name, const QByteArray& args) {
        return post(commands + QString::fromLatin1(name), args, bearer(secret));
    };
    const auto refused = [](const Answer& answer, const char* scope) {
        CHECK(answer.status == 403);
        CHECK(answer.json().at("code") == "forbidden");
        CHECK(answer.json().at("error")
              == "This needs a token with the " + std::string(scope) + " scope.");
    };
    const QByteArray song = R"({"song":"0b1e"})";
    const QByteArray reference = R"({"bible":"0b1e","reference":"John 3:16"})";

    const QByteArray reader = fx.make_token({}, "Captions PC");
    CHECK(ask(reader, "bible.resolve", reference).status == 200);
    refused(ask(reader, "slide.next", "{}"), "control");
    refused(ask(reader, "rundown.addSong", song), "rundown");

    const QByteArray deck = fx.make_token({Scope::Control}, "Stream Deck");
    CHECK(ask(deck, "slide.next", "{}").status == 200);
    refused(ask(deck, "rundown.addSong", song), "rundown");

    const QByteArray planner = fx.make_token({Scope::Rundown}, "Planner");
    CHECK(ask(planner, "rundown.addSong", song).status == 200);
    refused(ask(planner, "song.play", song), "control");

    // Every scope but Setup leaves the outputs as they are.
    const QByteArray most =
        fx.make_token({Scope::Control, Scope::Rundown, Scope::Library}, "Desk");
    refused(ask(most, "show.setLive", R"({"on":false})"), "setup");
    refused(ask(most, "output.setOn", R"({"output":"a","on":false})"), "setup");
    refused(ask(most, "destination.setOn", R"({"destination":"a","on":false})"), "setup");
    const QByteArray rack = fx.make_token({Scope::Setup}, "Rack");
    CHECK(ask(rack, "show.setLive", R"({"on":false})").status == 200);
    refused(ask(rack, "slide.next", "{}"), "control");

    CHECK(fx.bridge.invoked
          == std::vector<std::string>{"bible.resolve", "slide.next", "rundown.addSong",
                                      "show.setLive"});
}

TEST_CASE("RemoteServer: a browser may ask before it sends a program's request", "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    RemoteServer::Config cfg;
    cfg.web_remote = false;  // answered all the same: tokens work then too
    REQUIRE(fx.start(cfg));

    // A browser asks with no token, from the page that will send it, which
    // may have any name for this computer.
    const Headers asking{{"Host", "deck.example"},
                         {"Origin", "http://dashboard.example"},
                         {"Access-Control-Request-Method", "POST"},
                         {"Access-Control-Request-Headers", "authorization,content-type"}};
    for (const char* path : {"/api/v1/hello", "/api/v1/state", "/api/v1/state/show",
                             "/api/v1/commands/slide.next", "/api/v1/library/songs",
                             "/api/v1/thumbs/media/images/a.png"}) {
        INFO(path);
        const Answer answer = options(fx.base() + QString::fromLatin1(path), asking);
        CHECK(answer.status == 204);
        CHECK(answer.headers.value("access-control-allow-origin") == "*");
        CHECK(answer.headers.value("access-control-allow-methods") == "GET, POST");
        CHECK(answer.headers.value("access-control-allow-headers") == "Authorization, Content-Type");
        CHECK(answer.headers.value("access-control-max-age") == "600");
        CHECK_FALSE(answer.headers.contains("access-control-allow-credentials"));
    }
    // Only where there is a route.
    CHECK(options(fx.base() + "/api/v1/nothing", asking).status == 404);
    CHECK(fx.bridge.invoked.empty());
}

TEST_CASE("RemoteServer: a browser is let send another page's request only with a token",
          "[remote][tokens]")
{
    // A request without a token is the web remote's, which only its own
    // page may send: a page elsewhere is not let send it JSON.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const QString commands = fx.base() + "/api/v1/commands/slide.next";
    const auto asking = [](const QByteArray& names) {
        return Headers{{"Origin", "http://dashboard.example"},
                       {"Access-Control-Request-Method", "POST"},
                       {"Access-Control-Request-Headers", names}};
    };

    for (const QByteArray& names :
         {QByteArray("authorization"), QByteArray("content-type, Authorization"),
          QByteArray(" AUTHORIZATION ,content-type")}) {
        INFO(names.toStdString());
        const Answer answer = options(commands, asking(names));
        CHECK(answer.status == 204);
        CHECK(answer.headers.value("access-control-allow-origin") == "*");
        CHECK(answer.headers.value("access-control-allow-headers") == "Authorization, Content-Type");
    }
    for (const QByteArray& names :
         {QByteArray("content-type"), QByteArray("x-authorization, content-type"), QByteArray()}) {
        INFO(names.toStdString());
        const Answer answer = options(commands, asking(names));
        CHECK(answer.status == 204);
        CHECK_FALSE(answer.headers.contains("access-control-allow-origin"));
        CHECK_FALSE(answer.headers.contains("access-control-allow-methods"));
        CHECK_FALSE(answer.headers.contains("access-control-allow-headers"));
    }
}

TEST_CASE("RemoteServer: a program's socket is let in by the token on its upgrade",
          "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));
    const QByteArray reader = fx.make_token({}, "Captions PC");

    // From any page: it carries what no page elsewhere has.
    Client program(QStringLiteral("http://dashboard.example"));
    open_with_token(fx, program, reader);
    REQUIRE(program.wait_greeted());
    CHECK(program.first("hello").at("scopes") == nlohmann::json{"read"});
    CHECK(fx.server.client_count() == 1);

    // Its commands are held to its scopes, as over HTTP.
    const auto refused = program.run("slide.next");
    CHECK(refused.at("ok") == false);
    CHECK(refused.at("code") == "forbidden");
    CHECK(program.run("tab.select", {{"stack", "lobby"}}).at("ok") == true);
    CHECK(fx.bridge.invoked == std::vector<std::string>{"tab.select"});
    // The upgrade and each command are its uses.
    CHECK(fx.used.size() == 3);

    // A token not given is refused at the upgrade.
    Client wrong;
    open_with_token(fx, wrong, "ss_wrong");
    REQUIRE(wrong.wait_ended());
    CHECK_FALSE(wrong.greeted());
    CHECK(fx.server.client_count() == 1);
}

TEST_CASE("RemoteServer: a socket with no token may send one first", "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));
    const QByteArray secret = fx.make_token();

    // A page on another site, which a browser lets set no header: let in to
    // send its token, and sent nothing until then.
    Client page(QStringLiteral("http://dashboard.example"));
    page.socket.open(socket_request(fx));
    REQUIRE(wait_connected(page));
    CHECK(fx.server.client_count() == 0);

    SECTION("its token: served as the token's")
    {
        page.socket.sendTextMessage(auth_message(secret));
        REQUIRE(page.wait_greeted());
        CHECK(page.received.front().at("type") == "hello");
        CHECK(page.first("hello").at("scopes") == nlohmann::json{"read", "control", "rundown"});
        CHECK(fx.server.client_count() == 1);
        CHECK(page.run("show.clear").at("ok") == true);
        // One token is all a socket has.
        page.socket.sendTextMessage(auth_message(secret));
        REQUIRE(wait_until([&page] { return !page.first("error").is_null(); }));
        CHECK_FALSE(page.ended);
    }
    SECTION("a token not given: closed")
    {
        page.socket.sendTextMessage(auth_message("ss_wrong"));
        REQUIRE(page.wait_ended());
        CHECK(page.socket.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated);
        CHECK(page.received.empty());
    }
    SECTION("anything else first: closed")
    {
        page.socket.sendTextMessage(QStringLiteral(R"({"type":"cmd","id":"1","name":"show.clear"})"));
        REQUIRE(page.wait_ended());
        CHECK(page.socket.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated);
        CHECK(page.received.empty());
        CHECK(fx.bridge.invoked.empty());
    }
    SECTION("nothing in time: closed")
    {
        QElapsedTimer clock;
        clock.start();
        REQUIRE(page.wait_ended());
        CHECK(clock.elapsed() >= k_auth_wait.count() - 100);
        CHECK(page.socket.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated);
        CHECK(page.received.empty());
    }
}

TEST_CASE("RemoteServer: a web remote's socket that sends a token first is the token's",
          "[remote][tokens]")
{
    // No PIN: a program's socket from the server's own name is let in as
    // the web remote, and behaves as it would with a PIN set by sending its
    // token first.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const QByteArray planner = fx.make_token({Scope::Rundown}, "Planner");

    Client program;
    program.socket.open(socket_request(fx));
    REQUIRE(program.wait_greeted());
    CHECK_FALSE(program.first("hello").contains("scopes"));
    program.socket.sendTextMessage(auth_message(planner));
    REQUIRE(wait_until([&program] {
        return std::ranges::count_if(program.received,
                                     [](const auto& m) { return m.at("type") == "snapshot"; })
               == 2;
    }));
    CHECK(program.received.back().at("type") == "snapshot");
    CHECK(program.received[program.received.size() - 2].at("scopes")
          == nlohmann::json{"read", "rundown"});
    // The token's scopes are all it has now: the web remote's list is not
    // added to them.
    CHECK(program.run("slide.next").at("code") == "forbidden");
    CHECK(program.run("rundown.addSong", {{"song", "0b1e"}}).at("ok") == true);

    // A web remote that has done anything else stays what it is.
    Client phone;
    phone.socket.open(socket_request(fx));
    REQUIRE(phone.wait_greeted());
    CHECK(phone.run("slide.next").at("ok") == true);
    phone.socket.sendTextMessage(auth_message(planner));
    REQUIRE(wait_until([&phone] { return !phone.first("error").is_null(); }));
    CHECK(phone.run("rundown.addSong", {{"song", "0b1e"}}).at("code") == "forbidden");
    CHECK_FALSE(phone.ended);

    // A PIN set now ends the web remote's sockets, and not the one that
    // became the token's.
    fx.server.set_pin(QStringLiteral("135790"));
    REQUIRE(phone.wait_ended());
    CHECK_FALSE(program.ended);
    CHECK(program.run("rundown.addSong", {{"song", "0b1e"}}).at("ok") == true);
}

TEST_CASE("RemoteServer: a request with a token is the token's, whatever cookie it carries",
          "[remote][tokens]")
{
    // A token never falls back to the web remote's sign-in beside it.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));
    const QByteArray cookie = sign_in(fx, QStringLiteral("2468"));
    const QByteArray reader = fx.make_token({});

    const Answer wrong = get(fx.base() + "/api/v1/library/songs",
                             {{"Cookie", cookie}, {"Authorization", "Bearer ss_wrong"}});
    CHECK(wrong.status == 401);
    const Answer reading = post(fx.base() + "/api/v1/commands/show.clear", "{}",
                                {{"Cookie", cookie}, {"Authorization", "Bearer " + reader}});
    CHECK(reading.status == 403);
    CHECK(reading.json().at("code") == "forbidden");
    CHECK(fx.bridge.invoked.empty());
}

TEST_CASE("RemoteServer: a program is sent every section, and the web remote only its own",
          "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    Client program;
    open_with_token(fx, program, fx.make_token({}));
    Client phone;
    phone.socket.open(socket_request(fx));
    REQUIRE(program.wait_greeted());
    REQUIRE(phone.wait_greeted());
    CHECK(program.first("snapshot").at("sections").size() == all_sections().size());
    CHECK_FALSE(phone.first("snapshot").at("sections").contains("mixer"));
    CHECK_FALSE(phone.first("snapshot").at("sections").contains("destinations"));

    // A change of the mixer alone, then one of everything: the phone hears of
    // the second and nothing of the first.
    ++fx.bridge.tick;
    fx.server.mark_dirty(Section::Mixer);
    fx.server.flush_now();
    REQUIRE(wait_until([&program] { return !program.first("patch").is_null(); }));
    CHECK(program.first("patch").at("sections")
          == nlohmann::json{{"mixer", program.first("patch").at("sections").at("mixer")}});
    ++fx.bridge.tick;
    fx.server.mark_all_dirty();
    fx.server.flush_now();
    REQUIRE(wait_until([&phone] { return !phone.first("patch").is_null(); }));
    CHECK(phone.first("patch").at("sections").size() == pin_access().sections.size());
    CHECK_FALSE(phone.first("patch").at("sections").contains("mixer"));
    CHECK_FALSE(phone.first("patch").at("sections").contains("destinations"));
}

TEST_CASE("RemoteServer: revoking a token closes its sockets and no others", "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const QByteArray deck = fx.make_token({Scope::Control}, "Stream Deck");
    const QByteArray captions = fx.make_token({}, "Captions PC");

    Client deck_socket;
    open_with_token(fx, deck_socket, deck);
    Client captions_socket;
    open_with_token(fx, captions_socket, captions);
    Client phone;
    phone.socket.open(socket_request(fx));
    REQUIRE(deck_socket.wait_greeted());
    REQUIRE(captions_socket.wait_greeted());
    REQUIRE(phone.wait_greeted());

    fx.server.tokens_changed();  // one made: nothing to close
    fx.revoke(deck);
    REQUIRE(deck_socket.wait_ended());
    CHECK(deck_socket.socket.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated);
    // The others were closed, if at all, before they are answered.
    CHECK(captions_socket.run("slide.next").at("code") == "forbidden");
    CHECK(phone.run("slide.next").at("ok") == true);
    CHECK_FALSE(captions_socket.ended);
    CHECK_FALSE(phone.ended);
    CHECK(wait_until([&fx] { return fx.server.client_count() == 2; }));
}

TEST_CASE("RemoteServer: revoking a token closes a socket that sent it in its first message",
          "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));
    const QByteArray deck = fx.make_token({Scope::Control}, "Stream Deck");
    const QByteArray captions = fx.make_token({}, "Captions PC");

    // Pages on another site, which a browser lets set no header on the
    // upgrade.
    Client deck_page(QStringLiteral("http://dashboard.example"));
    deck_page.socket.open(socket_request(fx));
    Client captions_page(QStringLiteral("http://dashboard.example"));
    captions_page.socket.open(socket_request(fx));
    REQUIRE(wait_connected(deck_page));
    REQUIRE(wait_connected(captions_page));
    deck_page.socket.sendTextMessage(auth_message(deck));
    captions_page.socket.sendTextMessage(auth_message(captions));
    REQUIRE(deck_page.wait_greeted());
    REQUIRE(captions_page.wait_greeted());

    fx.revoke(deck);
    REQUIRE(deck_page.wait_ended());
    CHECK(deck_page.socket.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated);
    CHECK(captions_page.run("bible.resolve", {{"bible", "0b1e"}, {"reference", "John 3:16"}})
              .at("ok")
          == true);
    CHECK_FALSE(captions_page.ended);
    CHECK(wait_until([&fx] { return fx.server.client_count() == 1; }));
}

TEST_CASE("RemoteServer: the web remote does what its client does, and no more", "[remote][tokens]")
{
    // No PIN: every device on the network is the web remote, and the list
    // is all it may do.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    Client phone;
    phone.socket.open(socket_request(fx));
    REQUIRE(phone.wait_greeted());

    CHECK(phone.run("stack.take", {{"stack", "main"}, {"transition", "cut"}, {"durationMs", 0}})
              .at("ok")
          == true);
    CHECK(phone.run("slide.goTo", {{"line", 1}, {"side", "preview"}}).at("ok") == true);

    // A command its client does not send, or an argument it does not send
    // with it.
    struct Refused {
        const char* name;
        nlohmann::json args;
        const char* error;
    };
    for (const Refused& r :
         {Refused{"service.open", {{"service", "0b1e"}},
                  "The web remote may not run service.open: this needs a token."},
          Refused{"stack.take", {{"stack", "main"}, {"easing", "linear"}},
                  "The web remote may not send stack.take with 'easing': this needs a token."},
          Refused{"show.blank", {{"on", true}},
                  "The web remote may not send show.blank with 'on': this needs a token."},
          Refused{"slide.next", {{"stack", "main"}},
                  "The web remote may not send slide.next with 'stack': this needs a token."},
          Refused{"rundown.next", nlohmann::json::object(),
                  "The web remote may not run rundown.next: this needs a token."},
          Refused{"slide.goTo", {{"line", 0}, {"step", 1}},
                  "The web remote may not send slide.goTo with 'step': this needs a token."}}) {
        INFO(r.name << " " << r.args.dump());
        const auto ack = phone.run(r.name, r.args);
        CHECK(ack.at("ok") == false);
        CHECK(ack.at("code") == "forbidden");
        CHECK(ack.at("error") == r.error);
    }
    // An argument sent as null is one not sent.
    CHECK(phone.run("slide.next", {{"stack", nullptr}}).at("ok") == true);
    // In the API's order: a name it does not have, then arguments the
    // command does not take, before what it may not do.
    CHECK(phone.run("library.erase").at("code") == "unknown_command");
    CHECK(phone.run("service.open").at("code") == "invalid_args");
    CHECK(fx.bridge.invoked
          == std::vector<std::string>{"stack.take", "slide.goTo", "slide.next"});
}

TEST_CASE("RemoteServer: with the web remote off, only programs get in", "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());  // no PIN: open to every device until now
    const QByteArray secret = fx.make_token();
    Client phone;
    phone.socket.open(socket_request(fx));
    Client program;
    open_with_token(fx, program, secret);
    REQUIRE(phone.wait_greeted());
    REQUIRE(program.wait_greeted());

    fx.server.set_web_remote(false);
    REQUIRE(phone.wait_ended());
    CHECK(phone.socket.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated);

    // Its page is not there, and no request without a token is answered.
    for (const char* path : {"/", "/index.html", "/js/main.js", "/css/base.css", "/favicon.png",
                             "/manifest.webmanifest"}) {
        INFO(path);
        CHECK(get(fx.base() + QString::fromLatin1(path)).status == 404);
    }
    const Answer library = get(fx.base() + "/api/v1/library/songs");
    CHECK(library.status == 403);
    CHECK(library.json().at("error") == "The web remote is off.");
    const Answer sign_in_off = post(fx.base() + "/api/v1/sign-in", R"({"pin":""})");
    CHECK(sign_in_off.status == 403);
    CHECK(sign_in_off.json().at("error") == "The web remote is off.");
    // A phone that asks is shown the PIN's gate, where it is told so.
    const auto hello = get(fx.base() + "/api/v1/hello").json();
    CHECK(hello.at("needsPin") == true);
    CHECK(hello.at("signedIn") == false);
    // A program is told why.
    CHECK(hello.at("webRemote") == false);
    // A socket without a token waits for one, as from anywhere.
    Client late;
    late.socket.open(socket_request(fx));
    REQUIRE(late.wait_ended());
    CHECK_FALSE(late.greeted());

    // Programs go on as before.
    CHECK_FALSE(program.ended);
    CHECK(program.run("slide.next").at("ok") == true);
    CHECK(get(fx.base() + "/api/v1/library/songs", bearer(secret)).status == 200);

    // Back on, it is open again.
    fx.server.set_web_remote(true);
    CHECK(get(fx.base() + "/").status == 200);
    CHECK(get(fx.base() + "/api/v1/library/songs").status == 200);
}

TEST_CASE("RemoteServer: turning the web remote off ends every sign-in", "[remote][tokens]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));
    QWebSocket phone;
    const QByteArray cookie = open_signed_in(fx, phone, QStringLiteral("2468"));

    SECTION("as it runs")
    {
        fx.server.set_web_remote(false);
        REQUIRE(wait_until(
            [&phone] { return phone.state() == QAbstractSocket::UnconnectedState; }));
        fx.server.set_web_remote(true);
    }
    SECTION("by starting again with it off, as a new port or the API's switch does")
    {
        RemoteServer::Config cfg;
        cfg.pin = QStringLiteral("2468");
        cfg.web_remote = false;
        REQUIRE(fx.start(cfg));
        cfg.web_remote = true;
        REQUIRE(fx.start(cfg));
    }
    int status = 0;
    http_get(fx.base() + "/api/v1/library/songs", &status, cookie);
    CHECK(status == 401);
    CHECK(get(fx.base() + "/api/v1/hello", {{"Cookie", cookie}}).json().at("signedIn") == false);
}

TEST_CASE("RemoteServer: only so many sockets wait for a token, and none is a client",
          "[remote][limits]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    int total = 2;
    int per_sender = 2;
    SECTION("from everyone") { per_sender = 8; }
    SECTION("from one sender") { total = 8; }
    RemoteServer::Config cfg;
    cfg.limits.auth_wait = std::chrono::seconds(20);
    cfg.limits.waiting_sockets = total;
    cfg.limits.waiting_sockets_per_sender = per_sender;
    cfg.limits.sockets = 1;
    cfg.limits.ping_interval = std::chrono::milliseconds(100);
    REQUIRE(fx.start(cfg));
    const QByteArray secret = fx.make_token();

    std::vector<std::unique_ptr<Client>> waiting;
    for (int i = 0; i < 2; ++i) {
        waiting.push_back(std::make_unique<Client>(QStringLiteral("http://dashboard.example")));
        waiting.back()->socket.open(socket_request(fx));
        REQUIRE(wait_connected(*waiting.back()));
    }
    Client one_more(QStringLiteral("http://dashboard.example"));
    one_more.socket.open(socket_request(fx));
    REQUIRE(one_more.wait_ended());

    // They take no client's place, and hear nothing: not even a tick.
    Client phone;
    phone.socket.open(socket_request(fx));
    REQUIRE(phone.wait_greeted());
    REQUIRE(wait_until([&phone] { return !phone.first("tick").is_null(); }));
    CHECK(fx.server.client_count() == 1);
    for (const auto& w : waiting) {
        CHECK(w->received.empty());
        CHECK_FALSE(w->ended);
    }

    // Once its token makes it one, it is a client, and counted.
    waiting.front()->socket.sendTextMessage(auth_message(secret));
    REQUIRE(waiting.front()->wait_ended());
    CHECK(waiting.front()->socket.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated);
    CHECK(fx.server.client_count() == 1);
}

namespace {

/// The events ``names``, as a subscription sends them.
nlohmann::json names(std::initializer_list<const char*> each)
{
    nlohmann::json list = nlohmann::json::array();
    for (const char* name : each) {
        list.push_back(name);
    }
    return list;
}

/// Whatever ``fx`` has to send now is on its way to every client; once
/// ``client`` has the ack of what it sends next, it has all of it.
void sent_before_next(Fixture& fx, Client& client)
{
    fx.server.flush_now();
    REQUIRE(client.run("tab.select", {{"stack", "console"}}).at("ok") == true);
}

}  // namespace

TEST_CASE("RemoteServer: a client is sent no event until it subscribes, then only those it named",
          "[remote][events]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    Client listener;
    open_with_token(fx, listener, fx.make_token({}, "Captions PC"));
    Client program;
    open_with_token(fx, program, fx.make_token({}, "Stream Deck"));
    REQUIRE(listener.wait_greeted());
    REQUIRE(program.wait_greeted());
    CHECK(listener.subscribe(names({"item.live"})).at("ok") == true);

    // Raised while another listens: not this one's.
    fx.server.send_event(Event::ItemLive, {{"stack", "console"}});
    sent_before_next(fx, program);
    REQUIRE(wait_until([&listener] { return listener.events().size() == 1; }));
    CHECK(program.events().empty());

    const nlohmann::json ack = program.subscribe(names({"item.live", "slide.changed"}));
    CHECK(ack.at("ok") == true);
    CHECK_FALSE(ack.contains("error"));
    CHECK(fx.server.wants(Event::ItemLive));
    CHECK(fx.server.wants(Event::SlideChanged));
    CHECK_FALSE(fx.server.wants(Event::MediaEnded));
    fx.server.send_event(Event::MediaEnded, {{"stack", "console"}});
    fx.server.send_event(Event::SlideChanged, {{"stack", "console"}, {"line", 1}});
    fx.server.send_event(Event::ItemLive, {{"stack", "lobby"}});
    sent_before_next(fx, program);
    CHECK(program.events() == std::vector<std::string>{"slide.changed", "item.live"});
    CHECK(program.first("event")
          == nlohmann::json{{"type", "event"},
                            {"name", "slide.changed"},
                            {"data", {{"stack", "console"}, {"line", 1}}}});
    REQUIRE(wait_until([&listener] { return listener.events().size() == 2; }));
}

TEST_CASE("RemoteServer: a subscription replaces the last, and an empty one ends them",
          "[remote][events]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    Client program;
    open_with_token(fx, program, fx.make_token({}));
    REQUIRE(program.wait_greeted());

    CHECK(program.subscribe(names({"item.live"})).at("ok") == true);
    // A name twice is the name once.
    CHECK(program.subscribe(names({"slide.changed", "slide.changed"})).at("ok") == true);
    CHECK_FALSE(fx.server.wants(Event::ItemLive));
    CHECK(fx.server.wants(Event::SlideChanged));
    fx.server.send_event(Event::ItemLive, {{"stack", "console"}});
    fx.server.send_event(Event::SlideChanged, {{"stack", "console"}});
    sent_before_next(fx, program);
    CHECK(program.events() == std::vector<std::string>{"slide.changed"});

    CHECK(program.subscribe(nlohmann::json::array()).at("ok") == true);
    CHECK_FALSE(fx.server.wants(Event::SlideChanged));
    fx.server.send_event(Event::SlideChanged, {{"stack", "console"}});
    sent_before_next(fx, program);
    CHECK(program.events() == std::vector<std::string>{"slide.changed"});
}

TEST_CASE("RemoteServer: an unknown event, or events that are not a list, is refused and the "
          "subscription stays as it was",
          "[remote][events]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    Client program;
    open_with_token(fx, program, fx.make_token({}));
    REQUIRE(program.wait_greeted());
    CHECK(program.subscribe(names({"item.live"})).at("ok") == true);
    QSignalSpy wanted(&fx.server, &RemoteServer::eventsWantedChanged);

    struct Refused {
        nlohmann::json message;
        std::string error;
    };
    const std::string not_a_list = "events must be a list of event names";
    for (const Refused& r :
         {Refused{{{"type", "subscribe"}, {"events", names({"item.lived"})}},
                  R"(No event is named "item.lived".)"},
          Refused{{{"type", "subscribe"}, {"events", names({"slide.changed", "Item.Live"})}},
                  R"(No event is named "Item.Live".)"},
          Refused{{{"type", "subscribe"}, {"events", "item.live"}}, not_a_list},
          Refused{{{"type", "subscribe"}, {"events", {{"item.live", true}}}}, not_a_list},
          Refused{{{"type", "subscribe"}, {"events", nlohmann::json::array({"item.live", 5})}},
                  not_a_list},
          Refused{{{"type", "subscribe"}, {"events", nullptr}}, not_a_list},
          Refused{{{"type", "subscribe"}}, not_a_list}}) {
        INFO(r.message.dump());
        const nlohmann::json ack = program.answered(r.message);
        REQUIRE_FALSE(ack.is_null());
        CHECK(ack.at("ok") == false);
        CHECK(ack.at("code") == "invalid_args");
        CHECK(ack.at("error") == r.error);
    }
    CHECK(wanted.count() == 0);
    CHECK(fx.server.wants(Event::ItemLive));
    CHECK_FALSE(fx.server.wants(Event::SlideChanged));
    fx.server.send_event(Event::ItemLive, {{"stack", "console"}});
    sent_before_next(fx, program);
    CHECK(program.events() == std::vector<std::string>{"item.live"});
}

TEST_CASE("RemoteServer: the web remote may not subscribe", "[remote][events]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    Client phone;
    SECTION("with no PIN set")
    {
        REQUIRE(fx.listen());
        phone.socket.open(socket_request(fx));
    }
    SECTION("signed in with the PIN")
    {
        REQUIRE(fx.listen(QStringLiteral("2468")));
        phone.socket.open(socket_request(fx, sign_in(fx, QStringLiteral("2468"))));
    }
    REQUIRE(phone.wait_greeted());
    QSignalSpy wanted(&fx.server, &RemoteServer::eventsWantedChanged);

    // Not even to none: its client listens for nothing.
    for (const nlohmann::json& events : {names({"item.live"}), nlohmann::json::array()}) {
        INFO(events.dump());
        const nlohmann::json ack = phone.subscribe(events);
        CHECK(ack.at("ok") == false);
        CHECK(ack.at("code") == "forbidden");
        CHECK(ack.at("error") == "The web remote is not sent events.");
    }
    // What it sends wrong is answered first, as with a command.
    CHECK(phone.subscribe(names({"item.lived"})).at("code") == "invalid_args");
    CHECK_FALSE(fx.server.wants(Event::ItemLive));
    CHECK(wanted.count() == 0);
    CHECK_FALSE(phone.ended);
}

TEST_CASE("RemoteServer: an event comes after the patch that shows its change, with nothing else "
          "marked",
          "[remote][events]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    Client program;
    open_with_token(fx, program, fx.make_token({}));
    REQUIRE(program.wait_greeted());
    CHECK(program.subscribe(names({"item.live"})).at("ok") == true);
    program.received.clear();

    // The show changed: every section the fake bridge makes says so.
    ++fx.bridge.tick;
    SECTION("only the event raised")
    {
        fx.server.send_event(Event::ItemLive, {{"stack", "console"}});
    }
    SECTION("the program's patch sent between the change and the event")
    {
        fx.server.mark_dirty(Section::Program);
        fx.server.flush_now();
        fx.server.send_event(Event::ItemLive, {{"stack", "console"}});
    }
    REQUIRE(wait_until([&program] { return !program.first("event").is_null(); }));

    // Every section that changed reached it, each before the event.
    std::set<std::string> shown;
    bool event_seen = false;
    for (const auto& m : program.received) {
        if (m.at("type") == "event") {
            event_seen = true;
        } else if (m.at("type") == "patch") {
            CHECK_FALSE(event_seen);
            for (const auto& [name, body] : m.at("sections").items()) {
                CHECK(body.at("tick") == fx.bridge.tick);
                shown.insert(name);
            }
        }
    }
    CHECK(shown.size() == all_sections().size());
    CHECK(program.events() == std::vector<std::string>{"item.live"});
}

TEST_CASE("RemoteServer: an event raised before a client subscribed is not sent to it, though the "
          "flush comes after",
          "[remote][events]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    Client first;
    open_with_token(fx, first, fx.make_token({}, "Captions PC"));
    Client later;
    open_with_token(fx, later, fx.make_token({}, "Stream Deck"));
    REQUIRE(first.wait_greeted());
    REQUIRE(later.wait_greeted());
    CHECK(first.subscribe(names({"item.live"})).at("ok") == true);

    // The subscription is on its way as the event is raised, and is read
    // before the patch's timer sends the event.
    later.socket.sendTextMessage(QString::fromStdString(
        nlohmann::json{{"type", "subscribe"}, {"id", "s1"}, {"events", names({"item.live"})}}
            .dump()));
    fx.server.send_event(Event::ItemLive, {{"stack", "console"}});
    REQUIRE(wait_until([&later] { return !later.first("ack").is_null(); }));
    CHECK(later.first("ack").at("ok") == true);
    sent_before_next(fx, later);
    REQUIRE(wait_until([&first] { return first.events().size() == 1; }));
    CHECK(later.events().empty());

    // What is raised after it subscribed reaches it.
    fx.server.send_event(Event::ItemLive, {{"stack", "lobby"}});
    REQUIRE(wait_until([&later] { return later.events().size() == 1; }));
    REQUIRE(wait_until([&first] { return first.events().size() == 2; }));
}

TEST_CASE("RemoteServer: an event no one listens for is not kept for one who subscribes later",
          "[remote][events]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    Client program;
    open_with_token(fx, program, fx.make_token({}));
    REQUIRE(program.wait_greeted());

    fx.server.send_event(Event::ItemLive, {{"stack", "console"}});
    CHECK(program.subscribe(names({"item.live"})).at("ok") == true);
    sent_before_next(fx, program);
    CHECK(program.events().empty());
}

TEST_CASE("RemoteServer: subscribing, leaving and a revoked token tell the app who listens",
          "[remote][events]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const QByteArray deck_token = fx.make_token({Scope::Control}, "Stream Deck");
    Client deck;
    open_with_token(fx, deck, deck_token);
    Client captions;
    open_with_token(fx, captions, fx.make_token({}, "Captions PC"));
    Client quiet;
    open_with_token(fx, quiet, fx.make_token({}, "Planner"));
    REQUIRE(deck.wait_greeted());
    REQUIRE(captions.wait_greeted());
    REQUIRE(quiet.wait_greeted());
    QSignalSpy wanted(&fx.server, &RemoteServer::eventsWantedChanged);

    // Told before the ack.
    CHECK(deck.subscribe(names({"item.live"})).at("ok") == true);
    CHECK(wanted.count() == 1);
    CHECK(fx.server.wants(Event::ItemLive));
    // The same again, or none for one that listened for none, changes nothing.
    CHECK(deck.subscribe(names({"item.live"})).at("ok") == true);
    CHECK(captions.subscribe(nlohmann::json::array()).at("ok") == true);
    CHECK(wanted.count() == 1);
    CHECK(captions.subscribe(names({"slide.changed"})).at("ok") == true);
    CHECK(wanted.count() == 2);

    // A client that listened for nothing leaves.
    quiet.socket.close();
    REQUIRE(wait_until([&fx] { return fx.server.client_count() == 2; }));
    CHECK(wanted.count() == 2);

    captions.socket.close();
    REQUIRE(wait_until([&wanted] { return wanted.count() == 3; }));
    CHECK_FALSE(fx.server.wants(Event::SlideChanged));
    CHECK(fx.server.wants(Event::ItemLive));

    fx.revoke(deck_token);
    REQUIRE(wait_until([&wanted] { return wanted.count() == 4; }));
    CHECK_FALSE(fx.server.wants(Event::ItemLive));

    // Stopping the server ends every subscription at once.
    Client last;
    open_with_token(fx, last, fx.make_token({}, "Lights"));
    REQUIRE(last.wait_greeted());
    CHECK(last.subscribe(names({"media.ended", "stack.cleared"})).at("ok") == true);
    CHECK(wanted.count() == 5);
    fx.server.stop();
    CHECK(wanted.count() == 6);
    CHECK_FALSE(fx.server.wants(Event::MediaEnded));
}
