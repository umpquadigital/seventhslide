#pragma once

// This computer's addresses another on the local network can reach it at:
// what the remote's links and an SRT stream waiting for a receiver are
// given as.
// Seam: Qt Network.

#include <QHostAddress>
#include <QStringList>

#include <vector>

namespace seventhslide::app {

/// One of this computer's addresses, on an interface that is up, and
/// whether that interface looks like the network people are on: running,
/// and Ethernet or Wi-Fi.
struct LocalAddress {
    QHostAddress address;
    bool physical = false;
};

/// The IPv4 addresses of ``addresses``, but loopback and link-local ones,
/// once each, the likeliest to be the local network first: those on a
/// physical interface, then those in 192.168/16 or 10/8 before 172.16/12
/// and 100.64/10, which containers and VPNs take. In the order given
/// otherwise.
[[nodiscard]] QStringList lan_addresses(const std::vector<LocalAddress>& addresses);
/// This computer's.
[[nodiscard]] QStringList lan_addresses();

/// Those of lan_addresses() the remote answers (remote::http::
/// is_private_address): a phone given any other is refused.
[[nodiscard]] QStringList remote_addresses(const std::vector<LocalAddress>& addresses);
[[nodiscard]] QStringList remote_addresses();

}  // namespace seventhslide::app
