#pragma once

// Listener - the remote's listening socket.
//
// It decides which connections QHttpServer sees, and for how long, before a
// byte of them is read. QHttpServer (Qt 6.8) has no limits of its own: it
// reads a request of any size into memory, keeps a connection open as long
// as the other end likes, and takes as many as arrive. The routes' own checks
// (RemoteServer::peer_allowed) run only once a whole request has been read.

#include <QTcpServer>
#include <QtGlobal>

#include <chrono>
#include <functional>
#include <memory>

QT_BEGIN_NAMESPACE
class QHostAddress;
QT_END_NAMESPACE

namespace seventhslide::remote {

class Listener final : public QTcpServer {
public:
    struct Limits {
        /// HTTP connections open at once, from everyone and from one
        /// address (http::address_key). When all are taken, a newcomer whose
        /// address, with it, still holds fewer than the address holding the
        /// most closes that one's oldest; otherwise it is closed itself.
        int connections = 64;
        int connections_per_address = 16;
        /// Bytes a connection may send that are not yet answered. The
        /// largest request the remote takes is a sign-in, 64 KiB at most.
        /// Past this the connection is not read from, and its time runs
        /// out.
        qint64 request_bytes = 256 * 1024;
        /// How long a connection has to send a whole request, from when it
        /// opens and from each answer: a connection that sends nothing, or
        /// too slowly, is closed. Its time stops while it waits for an
        /// answer the server gives later (answering).
        std::chrono::milliseconds answer_within{10'000};
    };

    /// ``admits`` says which addresses may connect at all; any other is
    /// closed as it arrives.
    Listener(const Limits& limits,
             std::function<bool(const QHostAddress&)> admits,
             QObject* parent = nullptr);
    ~Listener() override;

    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;

    /// The connection from ``address`` and ``port`` is now a WebSocket: no
    /// longer an HTTP connection, and out of time no more.
    void hand_over(const QHostAddress& address, quint16 port);
    /// The connection from ``address`` and ``port`` has sent a whole request:
    /// its time stops until the answer is sent.
    void answering(const QHostAddress& address, quint16 port);

    /// What the listener and each connection's guard share: the guard may
    /// outlive the listener.
    struct State;

protected:
    void incomingConnection(qintptr descriptor) override;

private:
    std::shared_ptr<State> state_;
    std::function<bool(const QHostAddress&)> admits_;
};

} // namespace seventhslide::remote
