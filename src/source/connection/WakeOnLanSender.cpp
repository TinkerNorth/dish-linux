// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/WakeOnLanSender.h"

#include "core/net/WakeOnLan.h"

#include <QHostAddress>
#include <QNetworkInterface>
#include <QSet>
#include <QUdpSocket>

#include <array>

namespace dish::source::connection {

bool sendWakeOnLanPacket(const QString& macAddress, const QString& hintTargetIp) {
    const auto pkt = net::buildWolMagicPacket(macAddress.toStdString());
    if (!pkt.has_value()) { return false; }

    // Explicitly bind IPv4 (never dual-stack AnyIPProtocol) so Qt's native
    // socket engine enables SO_BROADCAST reliably for 255.255.255.255 and
    // subnet-directed IPv4 broadcasts.
    QUdpSocket sock;
    if (!sock.bind(QHostAddress::AnyIPv4, 0)) { return false; }

    QSet<QHostAddress> destinations;
    destinations.insert(QHostAddress(QHostAddress::Broadcast));

    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        if ((iface.flags() & QNetworkInterface::IsUp) == 0 ||
            (iface.flags() & QNetworkInterface::IsLoopBack) != 0) {
            continue;
        }
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol) { continue; }
            const QHostAddress bcast = entry.broadcast();
            if (!bcast.isNull() && bcast.protocol() == QAbstractSocket::IPv4Protocol) {
                destinations.insert(bcast);
            }
        }
    }

    if (!hintTargetIp.isEmpty()) {
        QHostAddress hint;
        if (hint.setAddress(hintTargetIp) && hint.protocol() == QAbstractSocket::IPv4Protocol) {
            // Also send to /24 directed broadcast derived from hintTargetIp as a fallback.
            const quint32 ip = hint.toIPv4Address();
            destinations.insert(QHostAddress((ip & 0xFFFFFF00U) | 0x000000FFU));
        }
    }

    bool sentAny = false;
    const auto* payload = reinterpret_cast<const char*>(pkt->data());
    const auto payloadLen = static_cast<qint64>(pkt->size());
    constexpr std::array<std::uint16_t, 2> kPorts{net::kWolPortPrimary, net::kWolPortSecondary};
    for (const QHostAddress& dest : destinations) {
        for (const std::uint16_t port : kPorts) {
            if (sock.writeDatagram(payload, payloadLen, dest, port) == payloadLen) {
                sentAny = true;
            }
        }
    }

    return sentAny;
}

} // namespace dish::source::connection
