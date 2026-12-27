#pragma once

// An HTTP server on this computer that answers every request alike, or none:
// GitHub, as a test has it answer, or a network that stalls.

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <chrono>
#include <utility>

namespace seventhslide::test {

/// Answers every request with ``response``, and keeps what it was asked.
/// With no response it never answers, and keeps each connection open.
class HttpStub {
public:
    explicit HttpStub(QByteArray response = {})
        : response_(std::move(response))
    {
        REQUIRE(server_.listen(QHostAddress::LocalHost));
        QObject::connect(&server_, &QTcpServer::newConnection, &server_, [this] {
            while (QTcpSocket* socket = server_.nextPendingConnection()) {
                socket->setParent(&server_);
                ++connections_;
                // Answered once, when its own request has come whole.
                QObject::connect(socket, &QTcpSocket::readyRead, socket,
                                 [this, socket, asked = QByteArray(), answered = false]() mutable {
                                     const QByteArray more = socket->readAll();
                                     request += more;
                                     asked += more;
                                     if (!answered && !response_.isEmpty()
                                         && asked.contains("\r\n\r\n")) {
                                         answered = true;
                                         QTimer::singleShot(delay, socket, [this, socket] {
                                             socket->write(response_);
                                             if (!keep_open) {
                                                 socket->disconnectFromHost();
                                             }
                                         });
                                     }
                                 });
            }
        });
    }

    [[nodiscard]] QUrl url() const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/repos/releases").arg(server_.serverPort()));
    }

    /// How many connections it has taken: one for each request.
    [[nodiscard]] int connections() const { return connections_; }

    /// Set: the connection stays open after ``response``, as when more of it
    /// is still to come.
    bool keep_open = false;
    /// How long it takes to answer.
    std::chrono::milliseconds delay{0};
    /// What it was asked, each request after the one before.
    QByteArray request;

private:
    QTcpServer server_;
    QByteArray response_;
    int connections_ = 0;
};

}  // namespace seventhslide::test
