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
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace seventhslide::remote;

namespace {

class FakeBridge final : public IRemoteBridge {
public:
    std::vector<std::string> invoked;

    /// A view starts on the "console" tab; setFocusedStackId moves it, and
    /// the Stacks section says which tab a client sees.
    void settle(View& view) const override
    {
        if (view.stack.empty()) {
            view.stack = "console";
        }
    }
    [[nodiscard]] nlohmann::json section(Section s, const View& view) const override
    {
        nlohmann::json body{{"name", std::string(section_name(s))}, {"tick", tick}};
        if (s == Section::Stacks) {
            body["focusedStackId"] = view.stack;
        }
        return body;
    }
    [[nodiscard]] CommandResult invoke(seventhslide::remote::Command command,
                                       const nlohmann::json& args,
                                       View& view) override
    {
        const auto& table = seventhslide::remote::protocol::command_table();
        invoked.emplace_back(table.at(static_cast<std::size_t>(command)).name);
        if (command == seventhslide::remote::Command::SetFocusedStackId) {
            view.stack = args.at("stackId").get<std::string>();
            return CommandResult::good();
        }
        ++tick;
        return CommandResult::good();
    }
    [[nodiscard]] nlohmann::json library_page(const LibraryQuery& q) const override
    {
        if (library_throws) {
            throw std::runtime_error("database is locked");
        }
        return {{"total", 1}, {"offset", q.offset},
                {"rows", nlohmann::json::array(
                             {{{"kind", q.kind}, {"query", q.query}, {"folder", q.folder}}})}};
    }
    [[nodiscard]] nlohmann::json service_list(std::string_view tag,
                                              std::string_view) const override
    {
        return {{"tag", tag}, {"tags", nlohmann::json::array()},
                {"services", nlohmann::json::array()}};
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
    bool library_throws = false;
};

using seventhslide::test::run_events_for;
using seventhslide::test::wait_until;

struct Fixture {
    FakeBridge bridge;
    RemoteServer server{bridge};

    bool listen(const QString& pin = {},
                std::chrono::seconds token_ttl = seventhslide::remote::Auth::k_token_ttl)
    {
        RemoteServer::Config cfg;
        cfg.port = 0;  // ask the OS for a free port
        cfg.pin = pin;
        cfg.token_ttl = token_ttl;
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

/// The Cookie header that carries ``token``, as a browser sends it.
QByteArray session_cookie(const QByteArray& token)
{
    return QByteArray(seventhslide::remote::http::k_cookie_name) + "=" + token;
}

QByteArray http_get(const QString& url, int* status = nullptr,
                    const QByteArray& token = {})
{
    QNetworkAccessManager nam;
    QNetworkRequest request{QUrl(url)};
    if (!token.isEmpty()) {
        request.setRawHeader("Cookie", session_cookie(token));
    }
    QNetworkReply* reply = nam.get(request);
    wait_until([reply] { return reply->isFinished(); });
    if (status != nullptr) {
        *status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }
    const QByteArray body = reply->readAll();
    reply->deleteLater();
    return body;
}

QByteArray http_post_json(const QString& url, const QByteArray& body, int* status,
                          QByteArray* set_cookie = nullptr)
{
    QNetworkAccessManager nam;
    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    QNetworkReply* reply = nam.post(request, body);
    wait_until([reply] { return reply->isFinished(); });
    *status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (set_cookie != nullptr) {
        *set_cookie = reply->rawHeader("Set-Cookie");
    }
    const QByteArray out = reply->readAll();
    reply->deleteLater();
    return out;
}

/// Sign in at ``base`` with ``pin``; the token the answer's cookie carries.
QByteArray sign_in(const QString& base, const QString& pin)
{
    int status = 0;
    QByteArray set_cookie;
    http_post_json(base + "/api/auth", QByteArray(R"({"pin":")") + pin.toUtf8() + R"("})",
                   &status, &set_cookie);
    REQUIRE(status == 200);
    const QByteArray prefix = QByteArray(seventhslide::remote::http::k_cookie_name) + "=";
    REQUIRE(set_cookie.startsWith(prefix));
    return set_cookie.mid(prefix.size()).split(';').front();
}

/// Open ``client``'s socket to ``port`` as the remote's page does, signed in
/// with ``token``.
void open_socket(QWebSocket& client, quint16 port, const QByteArray& token)
{
    QNetworkRequest request{QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(port))};
    request.setRawHeader("Cookie", session_cookie(token));
    client.open(request);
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
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port())));

    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    REQUIRE(received[0].at("type") == "hello");
    REQUIRE(received[1].at("type") == "snapshot");
    for (const Section s : all_sections()) {
        REQUIRE(received[1].at("state").contains(std::string(section_name(s))));
    }
    REQUIRE(wait_until([&fx] { return fx.server.client_count() == 1; }));
}

TEST_CASE("RemoteServer: a page from another site cannot open the socket", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen());
    const QUrl ws(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port()));

    // A browser names the page that opens a socket; with no PIN, a page from
    // anywhere could otherwise drive the console.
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
    // loopback address), even with no Origin.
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
        QNetworkRequest request{QUrl(fx.base() + QStringLiteral("/api/hello"))};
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
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    received.clear();

    client.sendTextMessage(QStringLiteral(
        R"({"type":"cmd","id":"c1","name":"nextSlide","args":{}})"));

    REQUIRE(wait_until([&received] {
        return std::any_of(received.begin(), received.end(), [](const nlohmann::json& m) {
            return m.at("type") == "ack";
        });
    }));
    REQUIRE(fx.bridge.invoked.size() == 1);
    REQUIRE(fx.bridge.invoked[0] == "nextSlide");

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
        socket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port())));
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
    fx.server.mark_dirty(Section::Lines);
    second.sendTextMessage(QStringLiteral(R"({"type":"resync"})"));

    REQUIRE(wait_until([&first_received] {
        return std::any_of(first_received.begin(), first_received.end(),
                           [](const nlohmann::json& m) {
                               return m.at("type") == "patch"
                                   && m.at("sections").contains("lines");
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
        /// The tab the newest snapshot or patch carrying Stacks says.
        [[nodiscard]] std::string tab() const
        {
            std::string seen;
            for (const auto& m : received) {
                if (m.at("type") == "snapshot") {
                    seen = m.at("state").at("stacks").at("focusedStackId");
                } else if (m.at("type") == "patch" && m.at("sections").contains("stacks")) {
                    seen = m.at("sections").at("stacks").at("focusedStackId");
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
        d.socket.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws%2").arg(fx.server.port()).arg(query)));
        return wait_until([&d] { return d.received.size() >= 2; });
    };
    Device phone;
    Device tablet;
    REQUIRE(open(phone));
    REQUIRE(open(tablet));
    CHECK(phone.tab() == "console");
    CHECK(tablet.tab() == "console");

    phone.socket.sendTextMessage(QStringLiteral(
        R"({"type":"cmd","id":"c1","name":"setFocusedStackId","args":{"stackId":"lobby"}})"));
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
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    received.clear();

    client.sendTextMessage(QStringLiteral(
        R"({"type":"cmd","id":"c9","name":"deleteLibrarySong","args":{"songId":1}})"));

    REQUIRE(wait_until([&received] { return !received.empty(); }));
    REQUIRE(received[0].at("type") == "ack");
    REQUIRE(received[0].at("ok") == false);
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
    http_get(fx.base() + "/api/library/songs", &status);
    REQUIRE(status == 401);

    // The token comes only in the cookie, where no script on the page can
    // read it.
    QByteArray set_cookie;
    const QByteArray body =
        http_post_json(fx.base() + "/api/auth", R"({"pin":"4321"})", &status, &set_cookie);
    REQUIRE(status == 200);
    CHECK(nlohmann::json::parse(body.toStdString()) == nlohmann::json{{"open", false}});
    CHECK(set_cookie.contains("; HttpOnly"));
    const QByteArray prefix = QByteArray(seventhslide::remote::http::k_cookie_name) + "=";
    REQUIRE(set_cookie.startsWith(prefix));
    const QByteArray token = set_cookie.mid(prefix.size()).split(';').front();
    REQUIRE_FALSE(token.isEmpty());

    http_post_json(fx.base() + "/api/auth", R"({"pin":"0000"})", &status);
    REQUIRE(status == 401);

    http_get(fx.base() + "/api/library/songs", &status, token);
    REQUIRE(status == 200);

    // The socket is let in by the cookie its upgrade carries, and not by the
    // token in its address.
    QWebSocket refused;
    bool ended = false;
    QObject::connect(&refused, &QWebSocket::disconnected, [&ended] { ended = true; });
    QObject::connect(&refused, &QWebSocket::errorOccurred, [&ended] { ended = true; });
    refused.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws?token=%2")
                          .arg(fx.server.port())
                          .arg(QString::fromLatin1(token))));
    REQUIRE(wait_until([&ended] { return ended; }));
    CHECK(fx.server.client_count() == 0);

    QWebSocket client;
    std::vector<nlohmann::json> received;
    QObject::connect(&client, &QWebSocket::textMessageReceived,
                     [&received](const QString& text) {
                         received.push_back(nlohmann::json::parse(text.toStdString()));
                     });
    open_socket(client, fx.server.port(), token);
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    REQUIRE(received[0].at("type") == "hello");
    REQUIRE(received[1].at("type") == "snapshot");
}

TEST_CASE("RemoteServer: every API route but the gate refuses a request with no token",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321")));

    struct Route {
        const char* pattern;  // as the server registers it
        const char* url;      // nullptr: not asked here
        int status;           // with no token
    };
    // A route answers 401 only from its own check of the token; a URL that
    // matched no route would answer 404, so a 401 also proves the row's URL
    // reached its route.
    const std::vector<Route> routes = {
        {"/api/hello", "/api/hello", 200},
        {"/api/auth", nullptr, 0},  // POST, the PIN itself; its 401 is a wrong PIN
        {"/api/library/<arg>", "/api/library/songs", 401},
        {"/api/services", "/api/services", 401},
        {"/api/preview/<arg>", "/api/preview/main?slide=0", 401},
        {"/api/thumb/<arg>/<arg>", "/api/thumb/images/a.png", 401},
        {"/api/freeform-thumb/<arg>", "/api/freeform-thumb/6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a", 401},
        {"/api/web-thumb/<arg>", "/api/web-thumb/6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a", 401},
        {"/api/live-thumb/<arg>", "/api/live-thumb/cam", 401},
    };
    for (const Route& route : routes) {
        if (route.url == nullptr) {
            continue;
        }
        INFO(route.url);
        int status = 0;
        const QByteArray body = http_get(fx.base() + QString::fromLatin1(route.url), &status);
        CHECK(status == route.status);
        if (route.status == 200) {
            const auto hello = nlohmann::json::parse(body.toStdString());
            CHECK(hello.at("needsPin") == true);
            CHECK(hello.at("authed") == false);
        }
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
}

TEST_CASE("RemoteServer: a socket closes when the token it opened with expires", "[remote]")
{
    // The API refuses an expired token; an open socket must not outlive it,
    // or a device would keep the live state with no PIN for as long as it
    // stayed connected.
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321"), std::chrono::seconds(2)));

    const QByteArray token = sign_in(fx.base(), QStringLiteral("4321"));

    QWebSocket client;
    bool greeted = false;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&greeted](const QString& text) {
        greeted = greeted || nlohmann::json::parse(text.toStdString()).at("type") == "snapshot";
    });
    open_socket(client, fx.server.port(), token);
    REQUIRE(wait_until([&greeted] { return greeted; }));
    CHECK(client.state() == QAbstractSocket::ConnectedState);

    REQUIRE(wait_until([&client] { return client.state() == QAbstractSocket::UnconnectedState; },
                       6000));
    // And the token is refused from here on, as the client finds when it
    // tries to reconnect.
    int status = 0;
    http_get(fx.base() + "/api/library/songs", &status, token);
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

    const QByteArray token = sign_in(fx.base(), QStringLiteral("4321"));

    QWebSocket client;
    bool greeted = false;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&greeted](const QString& text) {
        greeted = greeted || nlohmann::json::parse(text.toStdString()).at("type") == "snapshot";
    });
    open_socket(client, fx.server.port(), token);
    REQUIRE(wait_until([&greeted] { return greeted; }));

    fx.server.set_pin({});
    // Past the token's two seconds, with margin.
    run_events_for(3500);
    CHECK(client.state() == QAbstractSocket::ConnectedState);
}

namespace {

/// A socket signed in with ``pin`` on ``fx``, greeted; its token in
/// ``token``.
void open_signed_in(Fixture& fx, QWebSocket& client, const QString& pin, QByteArray& token)
{
    token = sign_in(fx.base(), pin);
    bool greeted = false;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&greeted](const QString& text) {
        greeted = greeted || nlohmann::json::parse(text.toStdString()).at("type") == "snapshot";
    });
    open_socket(client, fx.server.port(), token);
    REQUIRE(wait_until([&greeted] { return greeted; }));
}

} // namespace

TEST_CASE("RemoteServer: saving settings with the same PIN keeps signed-in devices connected",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321")));
    QWebSocket client;
    QByteArray token;
    open_signed_in(fx, client, QStringLiteral("4321"), token);

    // As each save of the settings does, with or without the spaces the
    // field trims.
    fx.server.set_pin(QStringLiteral("4321"));
    fx.server.set_pin(QStringLiteral(" 4321 "));
    // Time for a close to arrive, which must not.
    run_events_for(500);
    CHECK(client.state() == QAbstractSocket::ConnectedState);
    CHECK(fx.server.client_count() == 1);
    int status = 0;
    http_get(fx.base() + "/api/library/songs", &status, token);
    CHECK(status == 200);
}

TEST_CASE("RemoteServer: a new PIN closes every signed-in socket", "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("4321")));
    QWebSocket first;
    QWebSocket second;
    QByteArray token;
    open_signed_in(fx, first, QStringLiteral("4321"), token);
    open_signed_in(fx, second, QStringLiteral("4321"), token);
    REQUIRE(fx.server.client_count() == 2);

    fx.server.set_pin(QStringLiteral("8765"));
    REQUIRE(wait_until([&] {
        return first.state() == QAbstractSocket::UnconnectedState
               && second.state() == QAbstractSocket::UnconnectedState;
    }));
    CHECK(wait_until([&fx] { return fx.server.client_count() == 0; }));
    int status = 0;
    http_get(fx.base() + "/api/library/songs", &status, token);
    CHECK(status == 401);
}

namespace {

/// The headers of the answer to a GET of ``url``.
QHash<QByteArray, QByteArray> headers_of(const QString& url, int* status = nullptr)
{
    QNetworkAccessManager nam;
    QNetworkReply* reply = nam.get(QNetworkRequest{QUrl(url)});
    wait_until([reply] { return reply->isFinished(); });
    if (status != nullptr) {
        *status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }
    QHash<QByteArray, QByteArray> out;
    for (const auto& [name, value] : reply->rawHeaderPairs()) {
        out.insert(name.toLower(), value);
    }
    reply->deleteLater();
    return out;
}

} // namespace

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
                            Expect{"/api/hello", 200, "no-store"},
                            Expect{"/api/library/songs", 200, "no-store"},
                            Expect{"/api/thumb/images/a.png?w=160&r=1", 200,
                                   "private, max-age=31536000, immutable"},
                            Expect{"/nothing/here", 404, nullptr}}) {
        INFO(e.path);
        int status = 0;
        const auto headers = headers_of(fx.base() + QString::fromLatin1(e.path), &status);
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
    }
}

TEST_CASE("RemoteServer: a sign-in from a page on another site is refused, and costs no wait",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));

    for (const char* origin : {"http://evil.example", "null"}) {
        INFO(origin);
        QNetworkAccessManager nam;
        QNetworkRequest request{QUrl(fx.base() + "/api/auth")};
        request.setHeader(QNetworkRequest::ContentTypeHeader, "text/plain");
        request.setRawHeader("Origin", origin);
        QNetworkReply* reply = nam.post(request, QByteArray(R"({"pin":"0000"})"));
        REQUIRE(wait_until([reply] { return reply->isFinished(); }));
        CHECK(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403);
        reply->deleteLater();
    }
    // Its own page may, and nothing was counted against this device.
    QNetworkAccessManager nam;
    QNetworkRequest request{QUrl(fx.base() + "/api/auth")};
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("Origin", fx.base().toLatin1());
    QNetworkReply* reply = nam.post(request, QByteArray(R"({"pin":"2468"})"));
    REQUIRE(wait_until([reply] { return reply->isFinished(); }));
    CHECK(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200);
    reply->deleteLater();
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
        return QString::fromLatin1(path) + QStringLiteral("&r=%1").arg(++revision);
    };

    // Another site's page, or another port's on this computer (the same
    // site, another origin).
    for (const QByteArray& site : {QByteArray("cross-site"), QByteArray("same-site")}) {
        INFO(site.toStdString());
        CHECK(status_for(fresh("/api/thumb/images/a.png?w=160"), site) == 401);
        CHECK(status_for(fresh("/api/preview/main?slide=0"), site) == 401);
        CHECK(status_for(QStringLiteral("/api/library/songs"), site) == 401);
        CHECK(status_for(QStringLiteral("/api/hello"), site) == 403);
    }
    // A browser that names another site's page as the Origin.
    CHECK(status_for(fresh("/api/thumb/images/a.png?w=160"), {}, "http://evil.example") == 401);
    CHECK(status_for(QStringLiteral("/api/library/songs"), {}, "http://evil.example") == 401);
    CHECK(status_for(QStringLiteral("/api/hello"), {}, "http://evil.example") == 403);
    CHECK(fx.bridge.thumb_renders == 0);

    // The remote's own page, the user's own address or icon, and a client
    // that says nothing.
    for (const QByteArray& site : {QByteArray("same-origin"), QByteArray("none"), QByteArray()}) {
        INFO(site.toStdString());
        CHECK(status_for(fresh("/api/thumb/images/a.png?w=160"), site) == 200);
        CHECK(status_for(QStringLiteral("/api/library/songs"), site) == 200);
        CHECK(status_for(QStringLiteral("/api/hello"), site) == 200);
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
    const QByteArray body = http_get(fx.base() + "/api/library/songs?q=abc&limit=5", &status);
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
            http_get(fx.base() + "/api/library/songs?q=" + encoded + "&limit=5", &status);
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
        const QByteArray body = http_get(fx.base() + "/api/library/images" + query, &status);
        REQUIRE(status == 200);
        const auto rows = nlohmann::json::parse(body.toStdString()).at("rows");
        return rows[0].at("folder").get<std::string>();
    };
    CHECK(folder_of("?folderId=6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a")
          == "6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a");
    // Absent or empty: the top level.
    CHECK(folder_of("") == "");
    CHECK(folder_of("?folderId=") == "");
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
    (void)http_get(fx.base() + "/api/freeform-thumb/6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a?w=160",
                   &status);
    CHECK(status == 404);  // the fake bridge has no such picture
    (void)http_get(fx.base() + "/api/web-thumb/0b1e?w=160", &status);
    CHECK(status == 404);
    REQUIRE(asked.size() == 2);
    CHECK(asked[0] == std::pair<std::string, std::string>{"freeform",
                                                           "6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a"});
    CHECK(asked[1] == std::pair<std::string, std::string>{"web", "0b1e"});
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
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    received.clear();

    // Each of these used to throw nlohmann::json::type_error out of the slot.
    client.sendTextMessage(QStringLiteral(R"({"type":"cmd","id":5,"name":"nextSlide"})"));
    client.sendTextMessage(QStringLiteral(R"({"type":7})"));
    client.sendTextMessage(QStringLiteral(R"({"type":"cmd","id":"c2","name":["nextSlide"]})"));
    client.sendTextMessage(QStringLiteral("[1,2,3]"));
    REQUIRE(wait_until([&received] { return received.size() >= 4; }));

    // The server is still serving: a well-formed command goes through.
    received.clear();
    client.sendTextMessage(
        QStringLiteral(R"({"type":"cmd","id":"ok","name":"nextSlide","args":{}})"));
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
    http_post_json(fx.base() + "/api/auth", R"({"pin":"2468","a":)" + deep + "}", &status);
    CHECK(status == 401);

    // A message on the socket: refused, and the socket still serves.
    Fixture no_pin;
    REQUIRE(no_pin.listen());
    QWebSocket client;
    std::vector<nlohmann::json> received;
    QObject::connect(&client, &QWebSocket::textMessageReceived, [&received](const QString& text) {
        received.push_back(nlohmann::json::parse(text.toStdString()));
    });
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(no_pin.server.port())));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    received.clear();
    client.sendTextMessage(QString::fromLatin1(
        R"({"type":"cmd","id":"deep","name":"nextSlide","args":{"a":)" + deep + "}}"));
    client.sendTextMessage(QStringLiteral(R"({"type":"cmd","id":"ok","name":"nextSlide"})"));
    REQUIRE(wait_until([&received] { return received.size() >= 2; }));
    CHECK(received[0].at("type") == "error");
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
        http_post_json(fx.base() + "/api/auth", body, &status);
        REQUIRE(status == 401);
        // Still up.
        http_get(fx.base() + "/api/hello", &status);
        REQUIRE(status == 200);
    }
    // The real PIN, leading zero intact, works.
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("0123")));
    http_post_json(fx.base() + "/api/auth", R"({"pin":"0123"})", &status);
    REQUIRE(status == 200);
}

TEST_CASE("RemoteServer: a wrong PIN makes its sender wait before the next, and says how long",
          "[remote]")
{
    seventhslide::test::ensure_qt_application();
    Fixture fx;
    REQUIRE(fx.listen(QStringLiteral("2468")));

    int status = 0;
    http_post_json(fx.base() + "/api/auth", R"({"pin":"0000"})", &status);
    REQUIRE(status == 401);
    // Even the right PIN, straight after.
    const QByteArray body = http_post_json(fx.base() + "/api/auth", R"({"pin":"2468"})", &status);
    REQUIRE(status == 429);
    CHECK(nlohmann::json::parse(body.toStdString()).at("retryAfter") == 1);
    // Once the second has passed, it signs in.
    REQUIRE(wait_until([&] {
        http_post_json(fx.base() + "/api/auth", R"({"pin":"2468"})", &status);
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
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port())));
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
    raw.write("GET /ws HTTP/1.1\r\nHost: " + host + "\r\nOrigin: http://" + host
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
            tick = msg.at("tick").get<double>();
        }
        ticks += msg.at("type") == "tick" ? 1 : 0;
    });
    // A QWebSocket answers pings by itself, as a browser does.
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port())));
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
    http_post_json(fx.base() + "/api/auth", big, &status);
    CHECK(status == 413);
    // Not a wrong PIN, and the server still signs a device in.
    http_post_json(fx.base() + "/api/auth", R"({"pin":"2468"})", &status);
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

/// What ``raw`` is sent in answer to a GET of ``path``; empty when the
/// connection is closed first.
QByteArray get_raw(QTcpSocket& raw, const QByteArray& path)
{
    QByteArray in;
    const auto conn = QObject::connect(&raw, &QTcpSocket::readyRead, [&] { in += raw.readAll(); });
    raw.write("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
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
        CHECK(get_raw(*held.back(), "/api/hello").startsWith("HTTP/1.1 200"));
    }
    QTcpSocket one_more;
    REQUIRE(connect_raw(one_more, fx.server.port()));
    CHECK(get_raw(one_more, "/api/hello").isEmpty());
    CHECK(wait_until([&one_more] { return closed(one_more); }));

    // One of them closing makes room again.
    held.front()->abort();
    REQUIRE(wait_until([&fx] {
        QTcpSocket again;
        return connect_raw(again, fx.server.port())
               && get_raw(again, "/api/hello").startsWith("HTTP/1.1 200");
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
        CHECK(get_raw(second, "/api/hello").startsWith("HTTP/1.1 200"));
        REQUIRE(connect_raw(third, fx.server.port()));
        CHECK(get_raw(third, "/api/hello").isEmpty());

        // Another address still gets in.
        QTcpSocket other;
        if (!connect_raw(other, fx.server.port(), QHostAddress::LocalHostIPv6)) {
            SKIP("This computer has no IPv6 loopback");
        }
        CHECK(get_raw(other, "/api/hello").startsWith("HTTP/1.1 200"));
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
            CHECK(get_raw(*held.back(), "/api/hello").startsWith("HTTP/1.1 200"));
        }
        QTcpSocket other;
        REQUIRE(connect_raw(other, fx.server.port(), QHostAddress::LocalHostIPv6));
        CHECK(get_raw(other, "/api/hello").startsWith("HTTP/1.1 200"));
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
    raw.write("POST /api/auth HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: "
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
    http_get(fx.base() + "/api/hello", &status);
    CHECK(status == 200);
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
        CHECK(get_raw(raw, "/api/hello").startsWith("HTTP/1.1 200"));
        const qint64 next = (i + 1) * 800;
        wait_until([&] { return clock.elapsed() >= next; });
    }
    CHECK(get_raw(raw, "/api/hello").startsWith("HTTP/1.1 200"));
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
    client.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port())));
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

    const QUrl url(QStringLiteral("ws://127.0.0.1:%1/ws").arg(fx.server.port()));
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

    fx.bridge.library_throws = true;
    int status = 0;
    const QByteArray body = http_get(fx.base() + "/api/library/songs", &status);
    REQUIRE(status == 500);
    REQUIRE(nlohmann::json::parse(body.toStdString()).at("error") == "internal error");

    fx.bridge.library_throws = false;
    http_get(fx.base() + "/api/library/songs", &status);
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

    PendingGet thumb(fx.base() + "/api/preview/Main?w=320&r=7");
    REQUIRE(wait_until([&] { return held.runs == 1; }));

    // The encode is still held, and the server answers other requests.
    int status = 0;
    (void)http_get(fx.base() + "/api/hello", &status);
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

    const QString url = fx.base() + "/api/preview/Main?w=640&r=3";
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
    (void)http_get(fx.base() + "/api/preview/Main?w=320&r=1", &status);
    CHECK(status == 404);
    // No thumbnail at all is a 404 too.
    fx.bridge.thumbs = nullptr;
    (void)http_get(fx.base() + "/api/preview/Main?w=320&r=2", &status);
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
    const QString url = fx.base() + "/api/preview/Main?w=320&r=5";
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
        PendingGet thumb(fx.base() + "/api/preview/Main?w=320&r=9");
        REQUIRE(wait_until([&] { return held.runs == 1; }));
        fx.server.stop();
        held.release.set_value();
        // Let the finished encode's result reach the stopped server.
        run_events_for(200);
    }

    REQUIRE(fx.listen());
    int status = 0;
    CHECK(http_get(fx.base() + "/api/preview/Main?w=320&r=9", &status) == "encoded-pixels");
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
            fx.base() + QStringLiteral("/api/preview/Main?w=320&r=%1").arg(r)));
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
        return fx.base() + QStringLiteral("/api/freeform-thumb/a7?w=320&r=%1").arg(r);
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
            fx.base() + QStringLiteral("/api/preview/Main?w=320&slide=%1&r=%1").arg(i));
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
            fx.base() + QStringLiteral("/api/preview/Main?w=320&slide=%1&r=1").arg(i)));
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
        return fx.base() + QStringLiteral("/api/preview/Main?w=320&slide=%1&r=1").arg(i);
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
            fx.base() + QStringLiteral("/api/freeform-thumb/a7?w=320&r=%1").arg(r)));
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

    PendingGet get(fx.base() + "/api/preview/main?w=160&r=held");
    REQUIRE(wait_until([&held] { return held.runs == 1; }));
    // Twice the time a connection has to send, waiting for the server.
    QElapsedTimer clock;
    clock.start();
    wait_until([&clock] { return clock.elapsed() >= 2000; });
    held.release.set_value();
    REQUIRE(get.finish());
    CHECK(get.status() == 200);
}
