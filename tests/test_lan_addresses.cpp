// The addresses this computer offers others on the local network: the
// remote's links (and their QR code, the first) and an SRT stream's.

#include <catch2/catch_test_macros.hpp>

#include "lan_addresses.hpp"

#include <QHostAddress>
#include <QString>

#include <vector>

using seventhslide::app::LocalAddress;

namespace {

LocalAddress on(const char* address, bool physical)
{
    return {QHostAddress(QString::fromLatin1(address)), physical};
}

} // namespace

TEST_CASE("The local network's addresses come first", "[lan]")
{
    const std::vector<LocalAddress> found{
        on("127.0.0.1", false),     // loopback
        on("172.17.0.1", true),     // a container bridge, up with a container
        on("100.101.1.2", false),   // a VPN
        on("169.254.3.4", true),    // link-local
        on("192.168.122.1", false), // a virtual machines' network, not running
        on("fd00::5", true),        // IPv6
        on("203.0.113.7", true),    // a public address
        on("192.168.1.20", true),   // the church's network
        on("10.0.5.9", true),
        on("192.168.1.20", true),   // twice
    };
    CHECK(seventhslide::app::lan_addresses(found)
          == QStringList{"192.168.1.20", "10.0.5.9", "172.17.0.1", "203.0.113.7",
                         "192.168.122.1", "100.101.1.2"});
}

TEST_CASE("The remote offers only the addresses it answers", "[lan]")
{
    const std::vector<LocalAddress> found{
        on("203.0.113.7", true),
        on("192.168.1.20", true),
        on("100.101.1.2", false),
    };
    // A phone given the public address would be refused.
    CHECK(seventhslide::app::remote_addresses(found)
          == QStringList{"192.168.1.20", "100.101.1.2"});
}
