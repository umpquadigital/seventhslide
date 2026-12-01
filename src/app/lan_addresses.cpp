#include "lan_addresses.hpp"

#include <seventhslide/remote/remote_http_util.hpp>

#include <QNetworkAddressEntry>
#include <QNetworkInterface>

#include <algorithm>
#include <utility>

namespace seventhslide::app {

namespace {

std::vector<LocalAddress> local_addresses()
{
    std::vector<LocalAddress> out;
    for (const QNetworkInterface& face : QNetworkInterface::allInterfaces()) {
        const auto flags = face.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp)) {
            continue;
        }
        const bool physical = flags.testFlag(QNetworkInterface::IsRunning)
                              && (face.type() == QNetworkInterface::Ethernet
                                  || face.type() == QNetworkInterface::Wifi);
        for (const QNetworkAddressEntry& entry : face.addressEntries()) {
            out.push_back({entry.ip(), physical});
        }
    }
    return out;
}

/// 0 for the ranges homes and churches number their networks from, 1 for
/// the rest.
int range_rank(const QHostAddress& address)
{
    const auto within = [&address](const char* network, int bits) {
        return address.isInSubnet(QHostAddress(QLatin1String(network)), bits);
    };
    return within("192.168.0.0", 16) || within("10.0.0.0", 8) ? 0 : 1;
}

}  // namespace

QStringList lan_addresses(const std::vector<LocalAddress>& addresses)
{
    std::vector<LocalAddress> kept;
    for (const LocalAddress& a : addresses) {
        if (a.address.isLoopback() || a.address.isLinkLocal()
            || a.address.protocol() != QAbstractSocket::IPv4Protocol) {
            continue;
        }
        kept.push_back(a);
    }
    std::ranges::stable_sort(kept, {}, [](const LocalAddress& a) {
        return std::pair{a.physical ? 0 : 1, range_rank(a.address)};
    });
    QStringList out;
    for (const LocalAddress& a : kept) {
        out.push_back(a.address.toString());
    }
    out.removeDuplicates();
    return out;
}

QStringList lan_addresses()
{
    return lan_addresses(local_addresses());
}

QStringList remote_addresses(const std::vector<LocalAddress>& addresses)
{
    QStringList out = lan_addresses(addresses);
    out.removeIf([](const QString& a) { return !remote::http::is_private_address(QHostAddress(a)); });
    return out;
}

QStringList remote_addresses()
{
    return remote_addresses(local_addresses());
}

}  // namespace seventhslide::app
