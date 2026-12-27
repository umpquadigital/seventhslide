// Shared HTTP helpers behind the web remote.
//
// ``is_private_address`` is the only thing standing between the remote and the
// open internet, so it is pinned here as a table rather than left to the
// end-to-end server test, which can only ever reach it from loopback.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/link/link.hpp>
#include <seventhslide/remote/remote_http_util.hpp>

#include <QHostAddress>

#include <utility>
#include <vector>

using namespace seventhslide::remote;

TEST_CASE("http::is_private_address admits exactly the LAN ranges", "[remote][http]")
{
    // Loopback, link-local, RFC1918, CGNAT, IPv6 unique-local - and the
    // addresses just outside each block, which must stay public.
    const std::vector<std::pair<const char*, bool>> cases{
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
        // IPv4 seen by a dual-stack listener: as the bare address.
        {"::ffff:10.0.0.5", true},
        {"::ffff:192.168.1.20", true},
        {"::ffff:172.16.4.4", true},
        {"::ffff:100.64.0.1", true},
        {"::ffff:8.8.8.8", false},
        {"::ffff:172.32.0.1", false},
    };

    for (const auto& [literal, is_private] : cases) {
        const QHostAddress address{QString::fromLatin1(literal)};
        INFO("address " << literal);
        REQUIRE(address.protocol() != QAbstractSocket::UnknownNetworkLayerProtocol);
        REQUIRE(http::is_private_address(address) == is_private);
    }
}

TEST_CASE("http::is_private_address fails closed on unusable addresses", "[remote][http]")
{
    // A wildcard or a null address (what one that does not parse becomes) is no
    // evidence of a LAN client, so the gate must refuse rather than wave it
    // through.
    REQUIRE_FALSE(http::is_private_address(QHostAddress()));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QHostAddress::Any)));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QHostAddress::AnyIPv4)));
    REQUIRE_FALSE(http::is_private_address(QHostAddress(QHostAddress::AnyIPv6)));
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
