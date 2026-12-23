// Shared HTTP helpers behind the web remote.
//
// ``is_private_address`` is the only thing standing between the remote and the
// open internet, so it is pinned here as a table rather than left to the
// end-to-end server test, which can only ever reach it from loopback.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/link/link.hpp>
#include <seventhslide/remote/remote_http_util.hpp>

#include <QHostAddress>

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using namespace seventhslide::remote;
using Status = QHttpServerResponse::StatusCode;

namespace {

struct AddressCase {
    const char* literal;
    bool priv;
};

} // namespace

TEST_CASE("http::is_private_address admits exactly the LAN ranges", "[remote][http]")
{
    // Loopback, link-local, RFC1918, CGNAT, IPv6 unique-local - and the
    // addresses just outside each block, which must stay public.
    const std::vector<AddressCase> cases{
        // Loopback.
        {"127.0.0.1", true},
        {"127.255.255.254", true},
        {"::1", true},
        // Link-local (v4 169.254/16 and v6 fe80::/10).
        {"169.254.1.1", true},
        {"fe80::1", true},
        // RFC1918 10/8.
        {"10.0.0.0", true},
        {"10.255.255.255", true},
        {"9.255.255.255", false},
        {"11.0.0.1", false},
        // RFC1918 172.16/12 - the block that is easiest to get wrong.
        {"172.15.255.255", false},
        {"172.16.0.0", true},
        {"172.31.255.255", true},
        {"172.32.0.1", false},
        // RFC1918 192.168/16.
        {"192.167.255.255", false},
        {"192.168.0.1", true},
        {"192.168.255.255", true},
        {"192.169.0.1", false},
        // CGNAT 100.64/10.
        {"100.63.255.255", false},
        {"100.64.0.1", true},
        {"100.127.255.255", true},
        {"100.128.0.1", false},
        // IPv6 unique-local fc00::/7.
        {"fc00::1", true},
        {"fd00::1", true},
        {"fdff:ffff::1", true},
        {"fe00::1", false},
        // Public.
        {"8.8.8.8", false},
        {"1.1.1.1", false},
        {"203.0.113.5", false},
        {"2001:db8::1", false},
        {"2606:4700:4700::1111", false},
    };

    for (const AddressCase& c : cases) {
        const QHostAddress address{QString::fromLatin1(c.literal)};
        INFO("address " << c.literal);
        REQUIRE(address.protocol() != QAbstractSocket::UnknownNetworkLayerProtocol);
        REQUIRE(http::is_private_address(address) == c.priv);
    }
}

TEST_CASE("http::is_private_address unwraps IPv4-mapped IPv6 clients", "[remote][http]")
{
    // A v4 client reaching a dual-stack listener arrives as ::ffff:a.b.c.d. The
    // mapped form must classify the same as the bare v4 address, or a LAN phone
    // is locked out (or a WAN client let in) depending on how the socket bound.
    REQUIRE(http::is_private_address(QHostAddress(QStringLiteral("::ffff:10.0.0.5"))));
    REQUIRE(http::is_private_address(QHostAddress(QStringLiteral("::ffff:192.168.1.20"))));
    REQUIRE(http::is_private_address(QHostAddress(QStringLiteral("::ffff:172.16.4.4"))));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QStringLiteral("::ffff:8.8.8.8"))));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QStringLiteral("::ffff:172.32.0.1"))));
}

TEST_CASE("http::is_private_address fails closed on unusable addresses", "[remote][http]")
{
    // A wildcard or unparseable peer is not evidence of a LAN client, so the
    // gate must refuse rather than wave it through.
    REQUIRE_FALSE(http::is_private_address(QHostAddress()));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QStringLiteral("not-an-address"))));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QHostAddress::Any)));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QHostAddress::AnyIPv4)));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QHostAddress::AnyIPv6)));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QStringLiteral("0.0.0.0"))));
}

TEST_CASE("The remote counts wrong PINs by the link's rule for one source", "[remote][http]")
{
    // An IPv4 address alone, an IPv6 one with its whole /64: sender_key must
    // say two addresses are one exactly when link::same_source does.
    const std::vector<const char*> addresses{
        "10.0.0.1",         "10.0.0.2",           "::ffff:10.0.0.1",  "::ffff:10.0.0.2",
        "192.168.1.20",     "::1",                "127.0.0.1",        "2a01:4f8:1:2::5",
        "2a01:4f8:1:2:ffff:1:2:3", "2a01:4f8:1:3::5", "fd00:1:2:3::1", "fd00:1:2:3:abcd::9",
        "fe80::1",          "fe80::2:3",          "fe80:0:0:1::1",
    };
    for (const char* a : addresses) {
        for (const char* b : addresses) {
            const QHostAddress x{QString::fromLatin1(a)};
            const QHostAddress y{QString::fromLatin1(b)};
            INFO(a << " and " << b);
            CHECK((http::sender_key(x) == http::sender_key(y)) == seventhslide::link::same_source(x, y));
        }
    }
}

TEST_CASE("http::address_key is one device's address however it arrives", "[remote][http]")
{
    const auto key = [](const char* text) {
        return http::address_key(QHostAddress(QString::fromLatin1(text)));
    };
    CHECK(key("::ffff:192.168.1.20") == key("192.168.1.20"));
    CHECK(key("192.168.1.20") != key("192.168.1.21"));
    // Unlike for wrong PINs, every IPv6 address is a device of its own: the
    // phones on one network share its /64.
    CHECK(key("fd00:1:2:3::1") != key("fd00:1:2:3::2"));
    QHostAddress scoped(QStringLiteral("fe80::1"));
    scoped.setScopeId(QStringLiteral("eth0"));
    CHECK(http::address_key(scoped) == key("fe80::1"));
}

TEST_CASE("http::mime_for types every asset the remote ships", "[remote][http]")
{
    REQUIRE(http::mime_for(QStringLiteral("index.html")) == "text/html; charset=utf-8");
    REQUIRE(http::mime_for(QStringLiteral("app.css")) == "text/css; charset=utf-8");
    REQUIRE(http::mime_for(QStringLiteral("js/main.js")) == "application/javascript; charset=utf-8");
    REQUIRE(http::mime_for(QStringLiteral("icons/logo.svg")) == "image/svg+xml");
    REQUIRE(http::mime_for(QStringLiteral("icons/favicon.png")) == "image/png");
    REQUIRE(http::mime_for(QStringLiteral("icons/favicon.ico")) == "image/x-icon");
    REQUIRE(http::mime_for(QStringLiteral("manifest.webmanifest"))
            == "application/manifest+json");

    // Unknown and extensionless paths fall back to a type no browser will
    // execute or render.
    REQUIRE(http::mime_for(QStringLiteral("notes.txt")) == "application/octet-stream");
    REQUIRE(http::mime_for(QString()) == "application/octet-stream");

    // Matching is on the suffix, so a directory that merely contains the
    // spelling must not win.
    REQUIRE(http::mime_for(QStringLiteral(".html/evil.bin")) == "application/octet-stream");
}

TEST_CASE("http::json_response and json_error carry body, type, and status", "[remote][http]")
{
    const QHttpServerResponse ok =
        http::json_response(nlohmann::json{{"a", 1}, {"b", "two"}});
    REQUIRE(ok.statusCode() == Status::Ok);
    REQUIRE(ok.mimeType() == "application/json; charset=utf-8");
    const nlohmann::json parsed = nlohmann::json::parse(ok.data().toStdString());
    REQUIRE(parsed["a"] == 1);
    REQUIRE(parsed["b"] == "two");

    const QHttpServerResponse created =
        http::json_response(nlohmann::json::object(), Status::Created);
    REQUIRE(created.statusCode() == Status::Created);

    // Each reason says its status, and the body says the reason by the name
    // clients are told it under.
    struct Reason {
        ErrorCode code;
        Status status;
        const char* name;
    };
    for (const Reason& r : {Reason{ErrorCode::UnknownCommand, Status::NotFound, "unknown_command"},
                            Reason{ErrorCode::InvalidArgs, Status::BadRequest, "invalid_args"},
                            Reason{ErrorCode::Unauthorized, Status::Unauthorized, "unauthorized"},
                            Reason{ErrorCode::Forbidden, Status::Forbidden, "forbidden"},
                            Reason{ErrorCode::Refused, Status::Conflict, "refused"},
                            Reason{ErrorCode::NotFound, Status::NotFound, "not_found"},
                            Reason{ErrorCode::TooLarge, Status::PayloadTooLarge, "too_large"},
                            Reason{ErrorCode::TooMany, Status::TooManyRequests, "too_many"},
                            Reason{ErrorCode::Busy, Status::ServiceUnavailable, "busy"},
                            Reason{ErrorCode::Failed, Status::InternalServerError, "failed"}}) {
        INFO(r.name);
        const QHttpServerResponse err = http::json_error(r.code, "Why it failed.");
        CHECK(err.statusCode() == r.status);
        CHECK(nlohmann::json::parse(err.data().toStdString())
              == nlohmann::json{{"error", "Why it failed."}, {"code", r.name}});
    }
}
