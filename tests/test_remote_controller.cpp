// RemoteController - the app's side of the API: its switches as Settings
// saves them, the tokens it makes, revokes and hands the server, and the
// show's events it raises there.
//
// The server's own tests (test_remote_server.cpp) give it tokens of their
// own; these go through the store in this computer's data folder, as the app
// does, and through the server over HTTP.

#include "already_running.hpp"
#include "facade_all.hpp"
#include "library_switcher.hpp"
#include "remote_controller.hpp"
#include "store_file_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/library/api_token_store.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/session/session.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QTest>
#include <QUrl>
#include <QVariantMap>
#include <QWebSocket>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

using seventhslide::app::RemoteController;
using seventhslide::app::SessionFacade;
using seventhslide::session::Land;

namespace {

/// A port nothing else holds now.
int free_port()
{
    QTcpServer probe;
    REQUIRE(probe.listen(QHostAddress::LocalHost, 0));
    return probe.serverPort();
}

/// The status of GET ``path`` on ``port``, with ``secret`` as its token when
/// one is given.
int status_of(int port, const QString& path, const QString& secret = {})
{
    QNetworkAccessManager nam;
    QNetworkRequest request{QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(port).arg(path))};
    if (!secret.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + secret.toUtf8());
    }
    QNetworkReply* reply = nam.get(request);
    REQUIRE(seventhslide::test::wait_until([reply] { return reply->isFinished(); }));
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    reply->deleteLater();
    return status;
}

/// The API on at ``port``, the web remote ``web_remote``.
void turn_on(SessionFacade& facade, int port, bool web_remote = true)
{
    REQUIRE(facade
                .updateAppSettings({{QStringLiteral("remoteEnabled"), true},
                                    {QStringLiteral("webRemoteEnabled"), web_remote},
                                    {QStringLiteral("remotePort"), port}})
                .isEmpty());
}

/// A program on the API's WebSocket at ``port``, with token ``secret``, and
/// what it was sent.
struct Program {
    QWebSocket socket;
    std::vector<nlohmann::json> received;

    Program(int port, const QString& secret)
    {
        QObject::connect(&socket, &QWebSocket::textMessageReceived, [this](const QString& text) {
            received.push_back(nlohmann::json::parse(text.toStdString()));
        });
        QNetworkRequest request{QUrl(QStringLiteral("ws://127.0.0.1:%1/api/v1/ws").arg(port))};
        request.setRawHeader("Authorization", "Bearer " + secret.toUtf8());
        socket.open(request);
        REQUIRE(seventhslide::test::wait_until([this] { return at("snapshot") < received.size(); }));
    }

    /// Where the first message it was sent of ``type`` is, from ``from`` on,
    /// and meeting ``also``; past the end when none is.
    template <class Also>
    [[nodiscard]] std::size_t at(std::string_view type, std::size_t from, Also also) const
    {
        for (std::size_t i = from; i < received.size(); ++i) {
            if (received[i].at("type") == type && also(received[i])) {
                return i;
            }
        }
        return received.size();
    }
    [[nodiscard]] std::size_t at(std::string_view type) const
    {
        return at(type, 0, [](const nlohmann::json&) { return true; });
    }
    /// Where event ``name`` is; past the end when it was not sent.
    [[nodiscard]] std::size_t event(std::string_view name) const
    {
        return at("event", 0, [name](const nlohmann::json& m) { return m.at("name") == name; });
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

    /// Listen for the events ``names`` names; whether it was let.
    bool subscribe(const nlohmann::json& names)
    {
        static int next = 0;
        const std::string id = "s" + std::to_string(++next);
        socket.sendTextMessage(QString::fromStdString(
            nlohmann::json{{"type", "subscribe"}, {"id", id}, {"events", names}}.dump()));
        const auto acked = [&] {
            return at("ack", 0, [&id](const nlohmann::json& m) { return m.at("id") == id; });
        };
        REQUIRE(seventhslide::test::wait_until([&] { return acked() < received.size(); }));
        return received[acked()].at("ok") == true;
    }
};

/// Whether a patch's stacks show something live.
bool shows_live(const nlohmann::json& patch)
{
    const auto& sections = patch.at("sections");
    const auto stacks = sections.find("stacks");
    if (stacks == sections.end()) {
        return false;
    }
    for (const auto& stack : stacks->at("list")) {
        if (stack.at("live") == true) {
            return true;
        }
    }
    return false;
}

/// Two slides, of one line each.
seventhslide::model::Song demo_song()
{
    seventhslide::model::Song out;
    out.title = "Opening";
    out.lyrics = "---[Verse:1]---\nOpening line 1\n[---][---]\nOpening line 2\n";
    out.verse_order = "v1";
    return out;
}

}  // namespace

TEST_CASE("A token is made and revoked at once, and the server takes it from the store", "[app][remote]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    const int port = free_port();
    turn_on(facade, port);
    RemoteController remote(facade);
    REQUIRE(remote.running());
    QSignalSpy changed(&remote, &RemoteController::tokensChanged);

    const QVariantMap made = remote.makeToken(QStringLiteral(" Stream Deck "), {QStringLiteral("control")});
    const QString secret = made.value(QStringLiteral("secret")).toString();
    REQUIRE(secret.startsWith(QStringLiteral("ss_")));
    CHECK_FALSE(made.contains(QStringLiteral("error")));
    CHECK(changed.size() == 1);
    REQUIRE(remote.tokens().size() == 1);
    const QVariantMap row = remote.tokens().front().toMap();
    const QString id = row.value(QStringLiteral("id")).toString();
    CHECK(row.value(QStringLiteral("name")).toString() == QStringLiteral("Stream Deck"));
    CHECK(row.value(QStringLiteral("access")).toString() == QStringLiteral("Control"));
    CHECK(row.value(QStringLiteral("made")).toString().endsWith(QLatin1Char('Z')));
    CHECK(row.value(QStringLiteral("lastUsed")).toString().isEmpty());
    // The secret is the program's alone: the page never lists it.
    CHECK_FALSE(row.values().contains(secret));

    // Every token may read; a wrong one may not.
    CHECK(status_of(port, QStringLiteral("/api/v1/schema"), secret) == 200);
    CHECK(status_of(port, QStringLiteral("/api/v1/schema"), QStringLiteral("ss_") + QString(43, u'x')) == 401);
    // Its use shows on the page.
    CHECK_FALSE(remote.tokens().front().toMap().value(QStringLiteral("lastUsed")).toString().isEmpty());

    // What each may do, in words.
    const auto access_of = [&](const QStringList& scopes) {
        const QString name = (QStringList{QStringLiteral("Program")} + scopes).join(QLatin1Char(' '));
        REQUIRE(remote.makeToken(name, scopes).contains(QStringLiteral("secret")));
        for (const QVariant& token : remote.tokens()) {
            if (token.toMap().value(QStringLiteral("name")).toString() == name) {
                return token.toMap().value(QStringLiteral("access")).toString();
            }
        }
        return QString();
    };
    CHECK(access_of({}) == QStringLiteral("Read"));
    CHECK(access_of({QStringLiteral("rundown")}) == QStringLiteral("Rundown"));
    CHECK(access_of({QStringLiteral("control"), QStringLiteral("rundown")})
          == QLocale().createSeparatedList({QStringLiteral("Control"), QStringLiteral("Rundown")}));
    CHECK(access_of({QStringLiteral("library")}) == QStringLiteral("Library"));
    CHECK(access_of({QStringLiteral("setup")}) == QStringLiteral("Setup"));

    // A name a token may not have is refused, in words, and nothing is made.
    for (const QString& name : {QString(), QStringLiteral("stream deck")}) {
        CAPTURE(name.toStdString());
        const QVariantMap refused = remote.makeToken(name, {});
        CHECK_FALSE(refused.value(QStringLiteral("error")).toString().isEmpty());
        CHECK_FALSE(refused.contains(QStringLiteral("secret")));
    }
    CHECK(remote.tokens().size() == 6);

    // Revoked, it works no more, and saying so again is refused.
    changed.clear();
    CHECK(remote.revokeToken(id).isEmpty());
    CHECK(changed.size() == 1);
    CHECK(remote.tokens().size() == 5);
    CHECK(status_of(port, QStringLiteral("/api/v1/schema"), secret) == 401);
    CHECK_FALSE(remote.revokeToken(id).isEmpty());
}

TEST_CASE("When each token was last used is written when it is saved, not at each use", "[app][remote]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    const int port = free_port();
    turn_on(facade, port);
    RemoteController remote(facade);
    const QString secret =
        remote.makeToken(QStringLiteral("Captions"), {}).value(QStringLiteral("secret")).toString();
    REQUIRE(status_of(port, QStringLiteral("/api/v1/schema"), secret) == 200);

    const auto last_used = [&] {
        const seventhslide::library::ApiTokenStore reread(tmp.path);
        const auto tokens = reread.list();
        REQUIRE(tokens.size() == 1);
        return tokens.front().last_used;
    };
    // Each use is not a write.
    CHECK(last_used().empty());
    remote.save_last_used();
    CHECK_FALSE(last_used().empty());
}

TEST_CASE("The web remote is turned off and on without the API restarting", "[app][remote]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    const int port = free_port();
    turn_on(facade, port);
    RemoteController remote(facade);
    REQUIRE(remote.running());
    const QString secret =
        remote.makeToken(QStringLiteral("Captions"), {}).value(QStringLiteral("secret")).toString();
    CHECK(status_of(port, QStringLiteral("/")) == 200);

    QSignalSpy status(&remote, &RemoteController::statusChanged);
    REQUIRE(facade.updateAppSettings({{QStringLiteral("webRemoteEnabled"), false}}).isEmpty());
    CHECK(remote.running());
    CHECK(status.isEmpty());
    CHECK(status_of(port, QStringLiteral("/")) == 404);
    // Tokens work either way.
    CHECK(status_of(port, QStringLiteral("/api/v1/schema"), secret) == 200);
    REQUIRE(facade.updateAppSettings({{QStringLiteral("webRemoteEnabled"), true}}).isEmpty());
    CHECK(status_of(port, QStringLiteral("/")) == 200);

    // Started with it off, as saved.
    REQUIRE(facade.updateAppSettings({{QStringLiteral("remoteEnabled"), false}}).isEmpty());
    CHECK_FALSE(remote.running());
    turn_on(facade, port, false);
    REQUIRE(remote.running());
    CHECK(status_of(port, QStringLiteral("/")) == 404);
    CHECK(status_of(port, QStringLiteral("/api/v1/schema"), secret) == 200);
}

TEST_CASE("Beside another copy, tokens are neither made nor revoked", "[app][remote]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / std::string(seventhslide::library::k_api_tokens_filename);
    QString id;
    QString secret;
    {
        SessionFacade first;
        REQUIRE(first.init_libraries(tmp.path));
        RemoteController remote(first);
        secret = remote.makeToken(QStringLiteral("Captions"), {}).value(QStringLiteral("secret")).toString();
        REQUIRE_FALSE(secret.isEmpty());
        id = remote.tokens().front().toMap().value(QStringLiteral("id")).toString();
    }
    const auto bytes = seventhslide::test::file_bytes(file);

    const QString why = seventhslide::app::opened_beside_another();
    SessionFacade beside;
    beside.load_libraries(tmp.path, why);
    REQUIRE(beside.open_active_library());
    const int port = free_port();
    turn_on(beside, port);
    RemoteController remote(beside);
    REQUIRE(remote.running());
    // Said of tokens, not of the data folder's other files.
    const QString held = remote.tokensHeld();
    CHECK(held.contains(QStringLiteral("tokens cannot be made or revoked")));
    CHECK(remote.tokens().size() == 1);
    CHECK(remote.makeToken(QStringLiteral("Stage"), {}).value(QStringLiteral("error")).toString() == held);
    CHECK(remote.revokeToken(id) == held);
    // Its token works here, and its use is noted, but not written.
    CHECK(status_of(port, QStringLiteral("/api/v1/schema"), secret) == 200);
    CHECK_FALSE(remote.tokens().front().toMap().value(QStringLiteral("lastUsed")).toString().isEmpty());
    remote.save_last_used();
    CHECK(remote.tokens().size() == 1);
    CHECK(seventhslide::test::file_bytes(file) == bytes);
}

TEST_CASE("A program that subscribes hears what the console does, after the state shows it", "[app][remote][events]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    const int port = free_port();
    turn_on(facade, port);
    RemoteController remote(facade);
    REQUIRE(remote.running());
    const QString secret =
        remote.makeToken(QStringLiteral("Captions"), {}).value(QStringLiteral("secret")).toString();
    Program listening(port, secret);
    Program other(port, secret);
    REQUIRE(listening.subscribe(nlohmann::json::array({"item.live", "slide.changed"})));

    auto& show = facade.library_show();
    show.live()->play_song(demo_song(), Land::Live, show.session().focused_stack_id());
    REQUIRE(show.program()->nextSlide());
    REQUIRE(seventhslide::test::wait_until(
        [&] { return listening.event("slide.changed") < listening.received.size(); }));
    CHECK(listening.events() == std::vector<std::string>{"item.live", "slide.changed"});
    // The patch that shows it live comes first, so a program that reads
    // the state when it hears an event reads it as the event says.
    const std::size_t shown = listening.at("patch", 0, shows_live);
    CHECK(shown < listening.event("item.live"));
    CHECK(listening.event("item.live") < listening.event("slide.changed"));

    // One that did not subscribe has the patches, and no events: anything
    // sent it before its answer here came first.
    REQUIRE(seventhslide::test::wait_until(
        [&] { return other.at("patch", 0, shows_live) < other.received.size(); }));
    REQUIRE(other.subscribe(nlohmann::json::array()));
    CHECK(other.events().empty());
}

TEST_CASE("A program is sent the Audio Mixer as a fader moves on the console", "[app][remote]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    const int port = free_port();
    turn_on(facade, port);
    RemoteController remote(facade);
    REQUIRE(remote.running());
    Program program(port, remote.makeToken(QStringLiteral("Desk"), {})
                              .value(QStringLiteral("secret")).toString());

    auto& show = facade.library_show();
    const std::string stack = show.session().stack_defs().front().id;
    const std::string output = show.session().outputs().front().id;
    const auto shown = [&](const char* tab, const std::string& id, double db) {
        return program.at("patch", 0, [&](const nlohmann::json& m) {
            const auto mixer = m.at("sections").find("mixer");
            return mixer != m.at("sections").end() && mixer->at(tab).at(id).at("gainDb") == db;
        }) < program.received.size();
    };
    REQUIRE(show.mixer()->setGainDb(QStringLiteral("stack"), QString::fromStdString(stack), -6.0)
                .isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return shown("stacks", stack, -6.0); }));
    REQUIRE(show.mixer()->setGainDb(QStringLiteral("output"), QString::fromStdString(output), -9.0)
                .isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return shown("outputs", output, -9.0); }));
}

TEST_CASE("A program is sent a destination as it is switched on the console", "[app][remote]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    const QString output =
        QString::fromStdString(facade.library_show().session().outputs().front().id);
    const QString dest = host.add_destination(output, QStringLiteral("window"));
    const int port = free_port();
    turn_on(facade, port);
    RemoteController remote(facade);
    REQUIRE(remote.running());
    Program program(port, remote.makeToken(QStringLiteral("Rack"), {})
                              .value(QStringLiteral("secret")).toString());

    const auto shown = [&](const char* state) {
        return program.at("patch", 0, [&](const nlohmann::json& m) {
            const auto section = m.at("sections").find("destinations");
            return section != m.at("sections").end()
                   && section->at("outputs").at(0).at("destinations").at(0).at("state") == state;
        }) < program.received.size();
    };
    REQUIRE(facade.library_show().destinations()->setEnabled(dest, true).isEmpty());
    REQUIRE(seventhslide::test::wait_until([&] { return shown("sending"); }));
    // Its window closed at the computer: nothing else of the show changes.
    QTest::keyClick(host.window(output), Qt::Key_Escape);
    REQUIRE(seventhslide::test::wait_until([&] { return shown("closed"); }));
}

TEST_CASE("Closing the library: a subscriber gets the patch that shows it, then service.opened and stack.cleared",
          "[app][remote][events]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(tmp.path));
    const int port = free_port();
    turn_on(facade, port);
    RemoteController remote(facade);
    REQUIRE(remote.running());
    const QString secret =
        remote.makeToken(QStringLiteral("Captions"), {}).value(QStringLiteral("secret")).toString();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    auto& show = facade.library_show();
    show.live()->play_song(demo_song(), Land::Live, show.session().focused_stack_id());
    Program listening(port, secret);
    REQUIRE(listening.subscribe(nlohmann::json::array({"service.opened", "stack.cleared"})));
    const std::size_t before = listening.received.size();

    static_cast<seventhslide::app::ILibrarySwitcher&>(facade).close_library();
    REQUIRE(seventhslide::test::wait_until(
        [&] { return listening.event("stack.cleared") < listening.received.size(); }));
    CHECK(listening.events() == std::vector<std::string>{"service.opened", "stack.cleared"});
    const auto closed = [](const nlohmann::json& patch) {
        const auto& sections = patch.at("sections");
        const auto rundown = sections.find("rundown");
        return rundown != sections.end() && rundown->at("service").is_null();
    };
    const std::size_t shown = listening.at("patch", before, closed);
    CHECK(shown < listening.event("service.opened"));
    CHECK(listening.event("service.opened") < listening.event("stack.cleared"));
    CHECK(listening.received[listening.event("service.opened")].at("data")
          == nlohmann::json{{"service", nullptr}, {"name", nullptr}});
}
