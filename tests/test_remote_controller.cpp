// RemoteController - the app's side of the API: its switches as Settings
// saves them, and the tokens it makes, revokes and hands the server.
//
// The server's own tests (test_remote_server.cpp) give it tokens of their
// own; these go through the store in this computer's data folder, as the app
// does, and through the server over HTTP.

#include "already_running.hpp"
#include "facade_all.hpp"
#include "remote_controller.hpp"
#include "store_file_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/library/api_token_store.hpp>

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QUrl>
#include <QVariantMap>

using seventhslide::app::RemoteController;
using seventhslide::app::SessionFacade;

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
          == QStringLiteral("Control and rundown"));

    // A name a token may not have is refused, in words, and nothing is made.
    for (const QString& name : {QString(), QStringLiteral("stream deck")}) {
        CAPTURE(name.toStdString());
        const QVariantMap refused = remote.makeToken(name, {});
        CHECK_FALSE(refused.value(QStringLiteral("error")).toString().isEmpty());
        CHECK_FALSE(refused.contains(QStringLiteral("secret")));
    }
    CHECK(remote.tokens().size() == 4);

    // Revoked, it works no more, and saying so again is refused.
    changed.clear();
    CHECK(remote.revokeToken(id).isEmpty());
    CHECK(changed.size() == 1);
    CHECK(remote.tokens().size() == 3);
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
