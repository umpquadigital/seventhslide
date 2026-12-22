#include <seventhslide/remote/remote_http_util.hpp>

#include <QByteArrayView>
#include <QHostAddress>
#include <QHostInfo>
#include <QHttpHeaders>
#include <QHttpServerRequest>
#include <QUrl>

#include <algorithm>
#include <iterator>

namespace seventhslide::remote::http {

QByteArray mime_for(const QString& path)
{
    if (path.endsWith(QLatin1String(".html"))) return "text/html; charset=utf-8";
    if (path.endsWith(QLatin1String(".css"))) return "text/css; charset=utf-8";
    if (path.endsWith(QLatin1String(".js"))) return "application/javascript; charset=utf-8";
    if (path.endsWith(QLatin1String(".svg"))) return "image/svg+xml";
    if (path.endsWith(QLatin1String(".png"))) return "image/png";
    if (path.endsWith(QLatin1String(".ico"))) return "image/x-icon";
    if (path.endsWith(QLatin1String(".webmanifest"))) return "application/manifest+json";
    return "application/octet-stream";
}

QHttpServerResponse json_response(const nlohmann::json& body,
                                  QHttpServerResponse::StatusCode status)
{
    return QHttpServerResponse(QByteArray("application/json; charset=utf-8"),
                               QByteArray::fromStdString(body.dump()), status);
}

QHttpServerResponse::StatusCode status_of(ErrorCode code) noexcept
{
    using Status = QHttpServerResponse::StatusCode;
    switch (code) {
    case ErrorCode::UnknownCommand:
    case ErrorCode::NotFound:
        return Status::NotFound;
    case ErrorCode::InvalidArgs: return Status::BadRequest;
    case ErrorCode::Unauthorized: return Status::Unauthorized;
    case ErrorCode::Forbidden: return Status::Forbidden;
    case ErrorCode::Refused: return Status::Conflict;
    case ErrorCode::TooLarge: return Status::PayloadTooLarge;
    case ErrorCode::TooMany: return Status::TooManyRequests;
    case ErrorCode::Busy: return Status::ServiceUnavailable;
    case ErrorCode::Failed: return Status::InternalServerError;
    }
    return Status::InternalServerError;
}

QHttpServerResponse json_error(ErrorCode code, const std::string& message)
{
    return json_response(nlohmann::json{{"error", message}, {"code", error_name(code)}},
                         status_of(code));
}

QString token_from(const QHttpServerRequest& request)
{
    const QByteArray cookies =
        request.headers().value(QHttpHeaders::WellKnownHeader::Cookie).toByteArray();
    const QByteArray prefix = QByteArray(k_cookie_name) + "=";
    for (const QByteArray& part : cookies.split(';')) {
        const QByteArray trimmed = part.trimmed();
        if (trimmed.startsWith(prefix)) {
            return QString::fromLatin1(trimmed.mid(prefix.size()));
        }
    }
    return {};
}

std::optional<std::string> bearer_token(const QHttpServerRequest& request)
{
    const QHttpHeaders headers = request.headers();
    if (!headers.contains(QHttpHeaders::WellKnownHeader::Authorization)) {
        return std::nullopt;
    }
    const QByteArray value =
        headers.value(QHttpHeaders::WellKnownHeader::Authorization).toByteArray().trimmed();
    const qsizetype space = value.indexOf(' ');
    if (space < 0 || value.left(space).compare("Bearer", Qt::CaseInsensitive) != 0) {
        return std::string();
    }
    return value.mid(space + 1).trimmed().toStdString();
}

bool is_json(const QHttpServerRequest& request)
{
    const QByteArray type =
        request.headers().value(QHttpHeaders::WellKnownHeader::ContentType).toByteArray();
    return type.split(';').constFirst().trimmed().compare("application/json", Qt::CaseInsensitive)
           == 0;
}

bool same_origin(const QHttpServerRequest& request)
{
    const QHttpHeaders headers = request.headers();
    if (headers.contains("Sec-Fetch-Site")) {
        const QByteArrayView site = headers.value("Sec-Fetch-Site");
        if (site != "same-origin" && site != "none") {
            return false;
        }
    }
    if (!headers.contains(QHttpHeaders::WellKnownHeader::Origin)) {
        return true;
    }
    const QUrl origin(QString::fromLatin1(
        headers.value(QHttpHeaders::WellKnownHeader::Origin).toByteArray()));
    const QUrl host(QStringLiteral("http://")
                    + QString::fromLatin1(
                        headers.value(QHttpHeaders::WellKnownHeader::Host).toByteArray()));
    // "null" (a sandboxed frame, a file) names no host, so it is refused.
    if (origin.host().isEmpty() || host.host().isEmpty()) {
        return false;
    }
    const int origin_port =
        origin.port(origin.scheme() == QLatin1String("https") ? 443 : 80);
    return origin.host().compare(host.host(), Qt::CaseInsensitive) == 0
        && origin_port == host.port(80);
}

bool host_is_local(const QHttpServerRequest& request)
{
    const QHttpHeaders headers = request.headers();
    if (!headers.contains(QHttpHeaders::WellKnownHeader::Host)) {
        return true;
    }
    // QUrl takes the brackets off an IPv6 address and folds the case.
    const QString name =
        QUrl(QStringLiteral("http://")
             + QString::fromLatin1(headers.value(QHttpHeaders::WellKnownHeader::Host).toByteArray()))
            .host();
    if (name.isEmpty()) {
        return false;
    }
    if (QHostAddress address; address.setAddress(name)) {
        return true;
    }
    if (name == QLatin1String("localhost") || name.endsWith(QLatin1String(".local"))) {
        return true;
    }
    const QString own = QHostInfo::localHostName().toLower();
    const QString domain = QHostInfo::localDomainName().toLower();
    return !own.isEmpty()
           && (name == own || (!domain.isEmpty() && name == own + QLatin1Char('.') + domain));
}

namespace {

/// ``address`` as IPv4 when it is an IPv4 address mapped into IPv6.
QHostAddress unmapped(const QHostAddress& address)
{
    bool v4 = false;
    const QHostAddress mapped(address.toIPv4Address(&v4));
    return v4 ? mapped : address;
}

} // namespace

bool is_private_address(const QHostAddress& address)
{
    // An IPv4 client reaching a dual-stack listener arrives mapped into IPv6.
    const QHostAddress plain = unmapped(address);
    return plain.isLoopback() || plain.isLinkLocal() || plain.isPrivateUse()
        || plain.isInSubnet(QHostAddress(QStringLiteral("100.64.0.0")), 10);  // CGNAT
}

QString address_key(const QHostAddress& address)
{
    QHostAddress plain = unmapped(address);
    plain.setScopeId({});
    return plain.toString();
}

QString sender_key(const QHostAddress& address)
{
    const QHostAddress plain = unmapped(address);
    if (plain.protocol() != QAbstractSocket::IPv6Protocol) {
        return plain.toString();
    }
    Q_IPV6ADDR network = plain.toIPv6Address();
    std::fill(std::begin(network.c) + 8, std::end(network.c), quint8{0});
    return QHostAddress(network).toString() + QStringLiteral("/64");
}

} // namespace seventhslide::remote::http
