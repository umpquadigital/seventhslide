// RemoteController - the app's side of the API: its switches as Settings
// saves them, the tokens it makes, revokes and hands the server, and the
// show's events it raises there.
//
// The server's own tests (test_remote_server.cpp) give it tokens of their
// own; these go through the store in this computer's data folder, as the app
// does, and through the server over HTTP.

#include "already_running.hpp"
#include "facade_helpers.hpp"
#include "library_registry_controller.hpp"
#include "live_controller.hpp"
#include "pixel_compare.hpp"
#include "remote_controller.hpp"
#include "row_values.hpp"
#include "rundown_controller.hpp"
#include "sample_library.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "timers_controller.hpp"

#include <seventhslide/library/api_token_store.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/session/session.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QImage>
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
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using seventhslide::app::RemoteController;
using seventhslide::app::SessionFacade;
using seventhslide::session::Land;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::demo_song;
using seventhslide::test::map_with;
using seventhslide::test::save_picture;

namespace {

/// A port nothing else holds now.
int free_port()
{
    QTcpServer probe;
    REQUIRE(probe.listen(QHostAddress::LocalHost, 0));
    return probe.serverPort();
}

struct Answer {
    int status = 0;
    QByteArray body;
};

/// The answer to GET ``path`` on ``port``, with ``secret`` as its token when
/// one is given.
Answer get(int port, const QString& path, const QString& secret = {})
{
    QNetworkAccessManager nam;
    QNetworkRequest request{QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(port).arg(path))};
    if (!secret.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + secret.toUtf8());
    }
    QNetworkReply* reply = nam.get(request);
    REQUIRE(seventhslide::test::wait_until([reply] { return reply->isFinished(); }));
    Answer answer{reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll()};
    reply->deleteLater();
    return answer;
}

int status_of(int port, const QString& path, const QString& secret = {})
{
    return get(port, path, secret).status;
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

/// A library in a data folder of its own, with the API on at ``port``.
struct ApiOn {
    const seventhslide::test::TempDir tmp;
    LibrariesFacade facade{tmp.path};
    const int port = free_port();
    /// Made once the settings are read, as the app makes it.
    std::optional<RemoteController> controller;

    ApiOn()
    {
        turn_on(facade, port);
        controller.emplace(facade);
        REQUIRE(controller->running());
    }

    /// The secret of a new token ``name``, which may only read.
    [[nodiscard]] QString token(const QString& name)
    {
        return controller->makeToken(name, {}).value(QStringLiteral("secret")).toString();
    }
};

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

    /// Where the first message it was sent of ``type`` and meeting ``also``
    /// is; past the end when none is.
    template <class Also>
    [[nodiscard]] std::size_t at(std::string_view type, Also also) const
    {
        for (std::size_t i = 0; i < received.size(); ++i) {
            if (received[i].at("type") == type && also(received[i])) {
                return i;
            }
        }
        return received.size();
    }
    [[nodiscard]] std::size_t at(std::string_view type) const
    {
        return at(type, [](const nlohmann::json&) { return true; });
    }
    /// Wait to be sent a patch that ``shows`` is true of; whether it came.
    template <class Shows>
    [[nodiscard]] bool waited_patch(Shows shows) const
    {
        return seventhslide::test::wait_until([&] { return at("patch", shows) < received.size(); });
    }
    /// Where event ``name`` is; past the end when it was not sent.
    [[nodiscard]] std::size_t event(std::string_view name) const
    {
        return at("event", [name](const nlohmann::json& m) { return m.at("name") == name; });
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

    /// Listen for the events ``names`` names, once; whether it was let.
    bool subscribe(const nlohmann::json& names)
    {
        socket.sendTextMessage(QString::fromStdString(
            nlohmann::json{{"type", "subscribe"}, {"id", "s"}, {"events", names}}.dump()));
        REQUIRE(seventhslide::test::wait_until([this] { return at("ack") < received.size(); }));
        return received[at("ack")].at("ok") == true;
    }
};

/// A test of a patch: it has ``section``, with ``want`` at ``path`` in it.
/// A patch without the section is passed over; a section without the path
/// throws.
auto showing(const std::string& section, const std::string& path, const nlohmann::json& want)
{
    return [section, where = nlohmann::json::json_pointer(path), want](const nlohmann::json& patch) {
        const auto& sections = patch.at("sections");
        const auto found = sections.find(section);
        return found != sections.end() && found->at(where) == want;
    };
}

}  // namespace

TEST_CASE("A token is made and revoked at once, and the server takes it from the store", "[app][remote]")
{
    ApiOn api;
    auto& remote = *api.controller;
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
    CHECK(status_of(api.port, QStringLiteral("/api/v1/schema"), secret) == 200);
    CHECK(status_of(api.port, QStringLiteral("/api/v1/schema"), QStringLiteral("ss_") + QString(43, u'x')) == 401);
    // Its use shows on the page.
    CHECK_FALSE(remote.tokens().front().toMap().value(QStringLiteral("lastUsed")).toString().isEmpty());

    // What each may do, in words.
    const auto access_of = [&](const QStringList& scopes) {
        const QString name = (QStringList{QStringLiteral("Program")} + scopes).join(QLatin1Char(' '));
        REQUIRE(remote.makeToken(name, scopes).contains(QStringLiteral("secret")));
        return map_with(remote.tokens(), "name", name).value(QStringLiteral("access")).toString();
    };
    CHECK(access_of({}) == QStringLiteral("Read"));
    CHECK(access_of({QStringLiteral("rundown")}) == QStringLiteral("Services"));
    CHECK(access_of({QStringLiteral("control"), QStringLiteral("rundown")})
          == QLocale().createSeparatedList({QStringLiteral("Control"), QStringLiteral("Services")}));
    CHECK(access_of({QStringLiteral("library")}) == QStringLiteral("Library"));
    CHECK(access_of({QStringLiteral("setup")}) == QStringLiteral("Outputs"));

    // A name a token may not have is refused, in words, and nothing is made.
    for (const QString& name : {QString(), QStringLiteral("stream deck")}) {
        CAPTURE(name.toStdString());
        const QVariantMap refused = remote.makeToken(name, {});
        CHECK_FALSE(refused.value(QStringLiteral("error")).toString().isEmpty());
        CHECK_FALSE(refused.contains(QStringLiteral("secret")));
    }
    CHECK(remote.tokens().size() == 6);

    // Revoked, neither it nor its open socket works, and saying so again is
    // refused.
    Program deck(api.port, secret);
    changed.clear();
    CHECK(remote.revokeToken(id).isEmpty());
    CHECK(changed.size() == 1);
    CHECK(remote.tokens().size() == 5);
    CHECK(status_of(api.port, QStringLiteral("/api/v1/schema"), secret) == 401);
    CHECK(seventhslide::test::wait_until(
        [&deck] { return deck.socket.state() == QAbstractSocket::UnconnectedState; }));
    CHECK_FALSE(remote.revokeToken(id).isEmpty());
}

TEST_CASE("When each token was last used is written when it is saved, not at each use", "[app][remote]")
{
    ApiOn api;
    const QString secret = api.token(QStringLiteral("Captions"));
    REQUIRE(status_of(api.port, QStringLiteral("/api/v1/schema"), secret) == 200);

    const auto last_used = [&] {
        const seventhslide::library::ApiTokenStore reread(api.tmp.path);
        const auto tokens = reread.list();
        REQUIRE(tokens.size() == 1);
        return tokens.front().last_used;
    };
    // Each use is not a write.
    CHECK(last_used().empty());
    api.controller->save_last_used();
    CHECK_FALSE(last_used().empty());
}

TEST_CASE("The web remote is turned off and on without the API restarting", "[app][remote]")
{
    ApiOn api;
    auto& facade = api.facade;
    auto& remote = *api.controller;
    const int port = api.port;
    const QString secret = api.token(QStringLiteral("Captions"));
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

TEST_CASE("A new PIN is asked for even where the library's settings cannot be saved", "[app][remote]")
{
    ApiOn api;
    const auto songs = QStringLiteral("/api/v1/library/songs");
    REQUIRE(status_of(api.port, songs) == 200);

    auto& db = *api.facade.open_library().database();
    db.exec("PRAGMA query_only = ON");
    CHECK_FALSE(api.facade
                    .updateAppSettings({{QStringLiteral("remotePin"), QStringLiteral("246810")},
                                        {QStringLiteral("organizationName"), QStringLiteral("Grace Church")}})
                    .isEmpty());
    db.exec("PRAGMA query_only = OFF");
    CHECK(api.facade.remote_pin() == QStringLiteral("246810"));
    CHECK(status_of(api.port, songs) == 401);
}

TEST_CASE("A port that cannot be had is said, and another serves in its place", "[app][remote]")
{
    ApiOn api;
    auto& remote = *api.controller;
    QTcpServer held;
    REQUIRE(held.listen(QHostAddress::Any, 0));

    QSignalSpy status(&remote, &RemoteController::statusChanged);
    turn_on(api.facade, held.serverPort());
    CHECK_FALSE(remote.running());
    CHECK(remote.lastError().contains(QString::number(held.serverPort())));
    // The old port stopped, then the new one refused.
    CHECK(status.count() == 2);

    status.clear();
    const int port = free_port();
    turn_on(api.facade, port);
    CHECK(remote.running());
    CHECK(remote.lastError().isEmpty());
    CHECK(status_of(port, QStringLiteral("/")) == 200);
    CHECK(status.count() == 1);

    status.clear();
    REQUIRE(api.facade.updateAppSettings({{QStringLiteral("remoteEnabled"), false}}).isEmpty());
    CHECK_FALSE(remote.running());
    CHECK(status.count() == 1);
}

TEST_CASE("Beside another copy, tokens are neither made nor revoked", "[app][remote]")
{
    const seventhslide::test::TempDir tmp;
    QString id;
    QString secret;
    {
        LibrariesFacade first(tmp.path);
        RemoteController remote(first);
        secret = remote.makeToken(QStringLiteral("Captions"), {}).value(QStringLiteral("secret")).toString();
        REQUIRE_FALSE(secret.isEmpty());
        id = remote.tokens().front().toMap().value(QStringLiteral("id")).toString();
    }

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
    CHECK(remote.tokens().size() == 1);
    // Its token works here.
    CHECK(status_of(port, QStringLiteral("/api/v1/schema"), secret) == 200);
}

TEST_CASE("A picture asked for with the libraryRevision is the open library's",
          "[app][remote][thumbs]")
{
    ApiOn api;
    auto& facade = api.facade;
    const QString secret = api.token(QStringLiteral("Wall"));
    const auto picture = [&] {
        const auto show = nlohmann::json::parse(
            get(api.port, QStringLiteral("/api/v1/state/show"), secret).body.toStdString());
        const auto image = QImage::fromData(
            get(api.port,
                QStringLiteral("/api/v1/thumbs/media/images/logo.png?width=160&revision=%1")
                    .arg(show.at("libraryRevision").get<int>()),
                secret)
                .body);
        REQUIRE_FALSE(image.isNull());
        return image.pixelColor(image.rect().center());
    };
    const auto file = [&] { return facade.media_root() / "images" / "logo.png"; };

    save_picture(file(), {320, 180}, Qt::red);
    CHECK(picture().red() > 200);

    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    save_picture(file(), {320, 180}, Qt::blue);
    CHECK(picture().blue() > 200);

    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    CHECK(picture().red() > 200);
}

TEST_CASE("A program is sent the Audio Mixer as a fader moves on the console", "[app][remote]")
{
    ApiOn api;
    Program program(api.port, api.token(QStringLiteral("Desk")));

    auto& show = api.facade.library_show();
    const std::string stack = show.session().stack_defs().front().id;
    const std::string output = show.session().outputs().front().id;
    REQUIRE(show.mixer()->setGainDb(QStringLiteral("stack"), QString::fromStdString(stack), -6.0)
                .isEmpty());
    REQUIRE(program.waited_patch(showing("mixer", "/stacks/" + stack + "/gainDb", -6.0)));
    REQUIRE(show.mixer()->setGainDb(QStringLiteral("output"), QString::fromStdString(output), -9.0)
                .isEmpty());
    REQUIRE(program.waited_patch(showing("mixer", "/outputs/" + output + "/gainDb", -9.0)));
}

TEST_CASE("A program is sent a timer as it counts, and a message sent on the console", "[app][remote]")
{
    ApiOn api;
    auto& timers = *api.facade.timers();
    Program program(api.port, api.token(QStringLiteral("Stage")));
    auto fields = timers.newFields();
    fields[QStringLiteral("name")] = QStringLiteral("Up");
    fields[QStringLiteral("kind")] = QStringLiteral("elapsed");
    REQUIRE(timers.keepTimer(fields).isEmpty());
    timers.startOrPause(timers.globalFields().front().toMap().value(QStringLiteral("uid")).toString());
    // Not which times: a busy machine may miss a second.
    const auto shows_seconds = [](int at_least) {
        return [at_least](const nlohmann::json& patch) {
            const auto& sections = patch.at("sections");
            return sections.contains("timers") && !sections["timers"]["library"].empty()
                   && sections["timers"]["library"][0]["shownSec"] >= at_least;
        };
    };
    REQUIRE(program.waited_patch(shows_seconds(1)));
    REQUIRE(program.waited_patch(shows_seconds(2)));

    api.facade.library_show().live()->sendMessage(QStringLiteral("Please stand"));
    REQUIRE(program.waited_patch(showing("show", "/message", "Please stand")));
}

TEST_CASE("A program is sent the open service's new name as it is renamed", "[app][remote]")
{
    ApiOn api;
    auto* library = api.facade.library();
    const auto service = library->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    Program program(api.port, api.token(QStringLiteral("Planner")));

    REQUIRE(library->updateService(service, {{QStringLiteral("name"), QStringLiteral("Evening")}}).isEmpty());
    REQUIRE(program.waited_patch(showing("rundown", "/service/name", "Evening")));
}

TEST_CASE("A program is sent an item without its action as the action's timer is deleted", "[app][remote][actions]")
{
    ApiOn api;
    auto& facade = api.facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    auto& timers = *facade.timers();
    auto fields = timers.newFields();
    fields[QStringLiteral("name")] = QStringLiteral("Sermon");
    REQUIRE(timers.keepTimer(fields).isEmpty());
    const auto uid = timers.globalFields().front().toMap().value(QStringLiteral("uid")).toString();
    auto& rundown = *facade.library_show().rundown();
    REQUIRE(rundown.addDivider(QStringLiteral("Welcome")));
    REQUIRE(rundown.set_item_actions(
                       *facade.library_show().session().service_items().front().item_id,
                       {seventhslide::model::TimerAction{seventhslide::model::TimerWork::Start, uid.toStdString()}})
                .isEmpty());
    Program program(api.port, api.token(QStringLiteral("Planner")));

    REQUIRE(timers.deleteTimer(uid).isEmpty());
    REQUIRE(program.waited_patch(showing("rundown", "/items/0/actions", nlohmann::json::array())));
}

TEST_CASE("A program is sent a destination as it is switched on the console", "[app][remote]")
{
    ApiOn api;
    auto& facade = api.facade;
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    const QString output = seventhslide::test::first_output_id(facade);
    const QString dest = host.add_destination(output, QStringLiteral("window"));
    Program program(api.port, api.token(QStringLiteral("Rack")));

    const std::string state = "/outputs/0/destinations/0/state";
    REQUIRE(facade.library_show().destinations()->setEnabled(dest, true).isEmpty());
    REQUIRE(program.waited_patch(showing("destinations", state, "sending")));
    // Its window closed at the computer: nothing else of the show changes.
    QTest::keyClick(host.window(output), Qt::Key_Escape);
    REQUIRE(program.waited_patch(showing("destinations", state, "closed")));
}

TEST_CASE("Closing the library: a subscriber gets the patch that shows it, then service.opened and stack.cleared",
          "[app][remote][events]")
{
    ApiOn api;
    auto& facade = api.facade;
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    auto& show = facade.library_show();
    show.live()->play_song(demo_song(), Land::Live, show.session().focused_stack_id());
    Program listening(api.port, api.token(QStringLiteral("Captions")));
    REQUIRE(listening.subscribe(nlohmann::json::array({"service.opened", "stack.cleared"})));

    facade.close_library();
    REQUIRE(seventhslide::test::wait_until(
        [&] { return listening.event("stack.cleared") < listening.received.size(); }));
    CHECK(listening.events() == std::vector<std::string>{"service.opened", "stack.cleared"});
    const std::size_t shown = listening.at("patch", showing("rundown", "/service", nullptr));
    CHECK(shown < listening.event("service.opened"));
    CHECK(listening.received[listening.event("service.opened")].at("data")
          == nlohmann::json{{"service", nullptr}, {"name", nullptr}});
}
