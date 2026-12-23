#pragma once

// Small HTTP helpers shared by the server and its route table.

#include <seventhslide/remote/remote_bridge.hpp>

#include <nlohmann/json.hpp>

#include <QByteArray>
#include <QHttpServerResponse>
#include <QString>

#include <optional>
#include <string>

QT_BEGIN_NAMESPACE
class QHostAddress;
class QHttpServerRequest;
QT_END_NAMESPACE

namespace seventhslide::remote::http {

inline constexpr char k_cookie_name[] = "ss_remote";

[[nodiscard]] QByteArray mime_for(const QString& path);

[[nodiscard]] QHttpServerResponse json_response(
    const nlohmann::json& body,
    QHttpServerResponse::StatusCode status = QHttpServerResponse::StatusCode::Ok);

/// The HTTP status that says what ``code`` does.
[[nodiscard]] QHttpServerResponse::StatusCode status_of(ErrorCode code) noexcept;

/// ``{"error": message, "code": ...}``, under ``code``'s status.
[[nodiscard]] QHttpServerResponse json_error(ErrorCode code, const std::string& message);

/// The token of the device's sign-in, from its cookie: the one place it is
/// kept, so it is in no URL and no page's script can read it.
[[nodiscard]] QString token_from(const QHttpServerRequest& request);

/// The API token ``request`` carries: what its ``Authorization: Bearer``
/// header holds. None when it has no ``Authorization`` header; empty when the
/// header holds anything else. A request with the header is a program's,
/// whatever it holds, and is answered as one.
[[nodiscard]] std::optional<std::string> bearer_token(const QHttpServerRequest& request);

/// Whether the body says it is JSON. A page on another site cannot send that
/// without asking this server first, which says yes only to a request that
/// carries a token.
[[nodiscard]] bool is_json(const QHttpServerRequest& request);

/// Whether the request may come from where it says. An ``Origin``, if there is
/// one, names the host and port it was sent to (a page this server served);
/// none comes from a client that is not a browser, or with a browser's GET of
/// a picture or a file. A ``Sec-Fetch-Site``, if there is one, is
/// ``same-origin`` or ``none`` (the user's own address, bookmark or
/// home-screen icon). A browser sends ``Sec-Fetch-Site`` only to an address it
/// trusts (``localhost``, a loopback address, HTTPS), so it guards the remote
/// from a page in a browser on this computer; it says nothing for a request
/// to a LAN address. A browser lets any page open a WebSocket anywhere, and
/// load a picture from anywhere, so without this a page on another site could
/// drive the remote or make it draw.
[[nodiscard]] bool same_origin(const QHttpServerRequest& request);

/// Whether the request was sent to this computer by a name that can only be
/// this computer's: an address, ``localhost``, a ``.local`` name, or this
/// computer's own name (or none, from a client that sends no ``Host``).
/// Otherwise it may be a page whose own name was pointed at this computer
/// (DNS rebinding), which ``same_origin`` alone lets through.
[[nodiscard]] bool host_is_local(const QHttpServerRequest& request);

/// Loopback, link-local, RFC1918, CGNAT, and IPv6 unique-local.
[[nodiscard]] bool is_private_address(const QHostAddress& address);

/// The device ``address`` is, for the limits on connections: an IPv4
/// address as itself (also as ``::ffff:``-mapped, as a port taking both
/// shows it), an IPv6 one without its scope.
[[nodiscard]] QString address_key(const QHostAddress& address);

/// Who ``address`` counts as, for wrong PINs and the limits per sender: an
/// IPv4 address as itself (also ``::ffff:``-mapped), an IPv6 one as its whole
/// /64, in which a device can make itself any number of addresses. This is
/// the link's rule for one source (link::same_source); a test holds the two
/// together.
[[nodiscard]] QString sender_key(const QHostAddress& address);

} // namespace seventhslide::remote::http
