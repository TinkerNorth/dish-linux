// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/WakeOnLanSender.h"

#include "source/net/LanSocket.h"

#include <QHostAddress>
#include <QNetworkInterface>
#include <QUdpSocket>

#include <array>
#include <memory>

namespace dish::source::connection {

namespace {

QList<QNetworkAddressEntry> addressesOfThisPc() {
    QList<QNetworkAddressEntry> own;
    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) {
            continue;
        }
        own.append(iface.addressEntries());
    }
    return own;
}

} // namespace

QList<QHostAddress> wakeOnLanTargetsFor(const QList<QNetworkAddressEntry>& ownAddresses,
                                        const QString& hintTargetIp) {
    QList<QHostAddress> destinations;
    const auto add = [&destinations](const QHostAddress& bcast) {
        if (!bcast.isNull() && bcast.protocol() == QAbstractSocket::IPv4Protocol &&
            !destinations.contains(bcast)) {
            destinations.append(bcast);
        }
    };

    add(QHostAddress(QHostAddress::Broadcast));
    for (const QNetworkAddressEntry& entry : ownAddresses) {
        if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol) { continue; }
        add(entry.broadcast());
    }

    if (!hintTargetIp.isEmpty()) {
        QHostAddress hint;
        if (hint.setAddress(hintTargetIp) && hint.protocol() == QAbstractSocket::IPv4Protocol) {
            // Also send to /24 directed broadcast derived from hintTargetIp as a fallback.
            const quint32 ip = hint.toIPv4Address();
            add(QHostAddress((ip & 0xFFFFFF00U) | 0x000000FFU));
        }
    }
    return destinations;
}

bool sendWakeOnLanToEach(const QList<QHostAddress>& targets, const dish::net::WolPacket& packet) {
    // Explicitly bind IPv4 (never dual-stack AnyIPProtocol) so Qt's native
    // socket engine enables SO_BROADCAST reliably for 255.255.255.255 and
    // subnet-directed IPv4 broadcasts.
    const std::unique_ptr<QUdpSocket> sock(net::lanSocket<QUdpSocket>());
    if (!sock->bind(QHostAddress::AnyIPv4, 0)) { return false; }

    bool sentAny = false;
    const auto* payload = reinterpret_cast<const char*>(packet.data());
    const auto payloadLen = static_cast<qint64>(packet.size());
    constexpr std::array<std::uint16_t, 2> kPorts{dish::net::kWolPortPrimary,
                                                  dish::net::kWolPortSecondary};
    for (const QHostAddress& dest : targets) {
        for (const std::uint16_t port : kPorts) {
            if (sock->writeDatagram(payload, payloadLen, dest, port) == payloadLen) {
                sentAny = true;
            }
        }
    }
    return sentAny;
}

bool sendWakeOnLanPacket(const QString& macAddress, const QString& hintTargetIp) {
    const auto pkt = dish::net::buildWolMagicPacket(macAddress.toStdString());
    if (!pkt.has_value()) { return false; }
    return sendWakeOnLanToEach(wakeOnLanTargetsFor(addressesOfThisPc(), hintTargetIp), *pkt);
}

} // namespace dish::source::connection
