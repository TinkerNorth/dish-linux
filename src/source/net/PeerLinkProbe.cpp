// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/PeerLinkProbe.h"

#include "core/model/Protocol.h"
#include "source/net/LanSocket.h"

#include <QDir>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QUdpSocket>

#include <memory>

namespace dish::source::network {

QString detectLinkTypeForPeer(const QString& peerIp) {
    // Pre-parse to QHostAddress (never pass QString to connectToHost, which
    // would trigger async DNS!) so UDP connect resolves the route synchronously.
    QHostAddress peerAddr;
    if (!peerAddr.setAddress(peerIp)) { return QStringLiteral("wifi"); }
    // Loopback never rides a Wi-Fi or Ethernet NIC, so probing port 9880 on lo
    // would only issue an unnecessary socket connect and fall back to "wifi".
    if (peerAddr.isLoopback()) { return QStringLiteral("wifi"); }

    const std::unique_ptr<QUdpSocket> probeSock(net::lanSocket<QUdpSocket>());
    probeSock->connectToHost(peerAddr, proto::kDefaultScreenPort);
    if (probeSock->state() != QAbstractSocket::ConnectedState) { return QStringLiteral("wifi"); }
    const QHostAddress localAddr = probeSock->localAddress();
    if (localAddr.isNull()) { return QStringLiteral("wifi"); }

    const QList<QNetworkInterface> ifaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& iface : ifaces) {
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            if (entry.ip() != localAddr) { continue; }
            const bool hasWirelessDir =
                QDir(QStringLiteral("/sys/class/net/%1/wireless").arg(iface.name())).exists();
            if (hasWirelessDir || iface.type() == QNetworkInterface::Wifi) {
                return QStringLiteral("wifi");
            }
            if (iface.type() == QNetworkInterface::Ethernet) { return QStringLiteral("ethernet"); }
            return QStringLiteral("wifi");
        }
    }
    return QStringLiteral("wifi");
}

} // namespace dish::source::network
