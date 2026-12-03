#include "seventhslide/link/local_control.hpp"

#include "seventhslide/json/parse.hpp"
#include "seventhslide/link/frames.hpp"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <QPointer>

#include <memory>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace seventhslide::link {
namespace {

using nlohmann::json;

/// Longest path a local socket takes everywhere (Linux allows 107 bytes,
/// macOS 103).
constexpr std::size_t k_longest_socket_path = 100;

/// A request or reply, as messages between computers are read: none when it
/// is not JSON, or nests deeper than any.
std::optional<json> parsed(const QByteArray& payload)
{
    return seventhslide::json::parse_limited(
        std::string_view(payload.constData(), static_cast<std::size_t>(payload.size())), k_max_message_depth);
}

}  // namespace

QString local_control_name(const std::filesystem::path& data, std::string_view prefix)
{
    std::error_code ec;
    auto absolute = std::filesystem::absolute(data, ec);
    if (ec) {
        absolute = data;
    }
#ifndef Q_OS_WIN
    const auto path = (absolute / "control").string();
    if (path.size() <= k_longest_socket_path) {
        return QString::fromStdString(path);
    }
#endif
    const auto hash = QCryptographicHash::hash(QByteArray::fromStdString(absolute.string()),
                                               QCryptographicHash::Sha256);
    return QString::fromUtf8(prefix) + QLatin1Char('-') + QString::fromLatin1(hash.toHex().left(16));
}

LocalControl::LocalControl(Answer answer, QObject* parent) : QObject(parent), answer_(std::move(answer))
{
    local_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&local_, &QLocalServer::newConnection, this, [this] {
        while (auto* socket = local_.nextPendingConnection()) {
            auto reader = std::make_shared<FrameReader>();
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QLocalSocket::readyRead, this, [this, socket, reader] {
                reader->feed(socket->readAll());
                try {
                    if (const auto frame = reader->next(); frame && !frame->bytes) {
                        const auto request = parsed(frame->payload).value_or(json());
                        // The socket may have gone by the time the reply comes.
                        const QPointer<QLocalSocket> to(socket);
                        answer_(request, [to](const json& reply) {
                            if (to) {
                                to->write(encode_message(reply));
                                to->flush();
                            }
                        });
                    }
                } catch (const std::exception&) {
                    socket->abort();
                }
            });
        }
    });
}

void LocalControl::listen(const QString& name)
{
    QLocalServer::removeServer(name);
    if (!local_.listen(name)) {
        throw std::runtime_error("The socket for the commands (" + name.toStdString()
                                 + ") could not be opened: " + local_.errorString().toStdString());
    }
}

json ask_local(const QString& name, const json& request, int timeout_ms)
{
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(3000)) {
        throw NobodyListening("Nothing takes requests at " + name.toStdString());
    }
    socket.write(encode_message(request));
    socket.flush();
    FrameReader reader;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeout_ms) {
        if (socket.bytesAvailable() == 0
            && !socket.waitForReadyRead(static_cast<int>(timeout_ms - timer.elapsed()))) {
            break;
        }
        reader.feed(socket.readAll());
        if (const auto frame = reader.next(); frame && !frame->bytes) {
            if (auto reply = parsed(frame->payload); reply && reply->is_object()) {
                return std::move(*reply);
            }
            break;
        }
    }
    throw std::runtime_error("No answer came.");
}

}  // namespace seventhslide::link
