// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/WakeOnLanSender.h"

#include "core/net/WakeOnLan.h"

#include <QHostAddress>
#include <QNetworkInterface>
#include <QSet>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>

namespace dish::source::connection {

bool sendWakeOnLanPacket(const QString& macAddress, const QString& hintTargetIp) {
    const auto pkt = net::buildWolMagicPacket(macAddress.toStdString());
    if (!pkt.has_value()) { return false; }

    const int sock = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_UDP);
    if (sock < 0) { return false; }
    int enable = 1;
    (void)::setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable));

    QSet<QString> destinations;
    destinations.insert(QStringLiteral("255.255.255.255"));

    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        if ((iface.flags() & QNetworkInterface::IsUp) == 0 ||
            (iface.flags() & QNetworkInterface::IsLoopBack) != 0) {
            continue;
        }
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol) { continue; }
            if (!entry.broadcast().isNull()) { destinations.insert(entry.broadcast().toString()); }
        }
    }

    if (!hintTargetIp.isEmpty()) {
        QHostAddress hint;
        if (hint.setAddress(hintTargetIp) && hint.protocol() == QAbstractSocket::IPv4Protocol) {
            // Also send to /24 directed broadcast derived from hintTargetIp as a fallback.
            const quint32 ip = hint.toIPv4Address();
            const QHostAddress directed((ip & 0xFFFFFF00U) | 0x000000FFU);
            destinations.insert(directed.toString());
        }
    }

    bool sentAny = false;
    constexpr std::array<std::uint16_t, 2> kPorts{net::kWolPortPrimary, net::kWolPortSecondary};
    for (const QString& destStr : destinations) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        if (::inet_pton(AF_INET, destStr.toUtf8().constData(), &addr.sin_addr) != 1) { continue; }
        for (const std::uint16_t port : kPorts) {
            addr.sin_port = htons(port);
            const ssize_t n = ::sendto(sock, pkt->data(), pkt->size(), MSG_DONTWAIT,
                                       reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
            if (n == static_cast<ssize_t>(pkt->size())) { sentAny = true; }
        }
    }

    ::close(sock);
    return sentAny;
}

} // namespace dish::source::connection
