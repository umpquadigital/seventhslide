#pragma once

// An HTTP server on this computer that takes every connection and never
// answers: a network that stalls, for the tests of what gives up on one.

#include <catch2/catch_test_macros.hpp>

#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

namespace seventhslide::test {

class SilentServer {
public:
    SilentServer()
    {
        REQUIRE(server_.listen(QHostAddress::LocalHost));
        // Each connection is kept open, and nothing is ever written to it.
        QObject::connect(&server_, &QTcpServer::newConnection, &server_, [this] {
            while (QTcpSocket* socket = server_.nextPendingConnection()) {
                socket->setParent(&server_);
                ++connections_;
            }
        });
    }

    /// A folder URL on it, ending in /.
    [[nodiscard]] QUrl url() const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/release/").arg(server_.serverPort()));
    }

    /// How many connections it has taken.
    [[nodiscard]] int connections() const { return connections_; }

private:
    QTcpServer server_;
    int connections_ = 0;
};

}  // namespace seventhslide::test
