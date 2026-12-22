#pragma once

// RemoteController - owns the API's server, which serves the web remote too,
// and exposes its status and its tokens to Settings' Remote & API page.
//
// Keeping this out of main.cpp gives QML something to bind to: whether the
// server is up, which port it took, why a start failed, and the tokens
// programs use it with.
//
// What happens in the library show reaches the programs that listen as the
// API's events (ShowEventFeed), which the server sends after the state that
// shows them.
//
// Tokens are made and revoked at once, not with Settings' Save: the server
// asks the store for each token it is shown, so one revoked stops working
// there and then, and its connections close. When each was last used is
// kept in memory as it is used, shown at most once a minute, and written
// when the app quits (``save_last_used``).

#include "session_remote_bridge.hpp"
#include "show_events.hpp"
#include "throttle.hpp"

#include <seventhslide/library/api_token_store.hpp>
#include <seventhslide/remote/remote_server.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <string_view>

namespace seventhslide::app {

class SessionFacade;

class RemoteController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("main() creates the one remote controller")

    Q_PROPERTY(bool running READ running NOTIFY statusChanged)
    Q_PROPERTY(int port READ port NOTIFY statusChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY statusChanged)
    Q_PROPERTY(QStringList joinUrls READ joinUrls NOTIFY statusChanged)
    /// The tokens programs use the API with, in the order they were made:
    /// each ``{id, name, access, made, lastUsed}``, ``access`` what it may
    /// do in words, ``made`` and ``lastUsed`` ISO 8601 (``lastUsed`` ""
    /// when never).
    Q_PROPERTY(QVariantList tokens READ tokens NOTIFY tokensChanged)
    /// Why tokens cannot be made or revoked in this run (another copy has
    /// the data folder); empty when they can.
    Q_PROPERTY(QString tokensHeld READ tokensHeld NOTIFY tokensChanged)

public:
    explicit RemoteController(SessionFacade& facade, QObject* parent = nullptr);

    [[nodiscard]] bool running() const { return server_.running(); }
    [[nodiscard]] int port() const { return server_.port(); }
    [[nodiscard]] QString lastError() const { return server_.last_error(); }
    [[nodiscard]] QStringList joinUrls() const;
    [[nodiscard]] QVariantList tokens() const;
    [[nodiscard]] QString tokensHeld() const;

    /// Make a token named ``name`` that may also do ``scopes`` ("control",
    /// "rundown", "library"; every token may read): ``{secret}``, the token
    /// to show once, or ``{error}``.
    Q_INVOKABLE QVariantMap makeToken(const QString& name, const QStringList& scopes);
    /// Revoke token ``id``: it stops working, and its connections close.
    /// The refusal, or "".
    Q_INVOKABLE QString revokeToken(const QString& id);

    /// Write when each token was last used, as the app quits.
    void save_last_used();

Q_SIGNALS:
    void statusChanged();
    void tokensChanged();

private:
    /// Bring the server in line with the current app settings. Safe to call on
    /// every settings save: it restarts only when the port actually moved.
    void apply_settings();
    void wire_facade_signals();
    /// The store, null without one (a library opened alone, in tests).
    [[nodiscard]] library::ApiTokenStore* token_store() const;
    /// Token ``id`` was used now.
    void note_used(std::string_view id);
    /// A token was made or revoked.
    void tokens_edited();

    SessionFacade& facade_;
    SessionRemoteBridge bridge_;
    remote::RemoteServer server_;
    /// Raises the show's events on the server, for the clients that listen.
    ShowEventFeed events_;
    int started_port_ = 0;
    /// The playing clock, sent to the remote four times a second rather than
    /// with every tick.
    Throttle position_pushes_;
    /// A web page's or live source's new picture, likewise.
    Throttle source_pushes_;
    /// A token used: the page's Last used, at most once a minute, so a
    /// program that sends a command a second does not redraw it as often.
    Throttle used_pushes_;
};

} // namespace seventhslide::app
