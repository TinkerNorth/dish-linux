// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/PeerLinkProbe.h"

#include "core/model/Protocol.h"
#include "source/screen/ScreenMediaSocket.h"

#include <QDir>
#include <QHostAddress>
#include <QNetworkInterface>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

namespace dish::source::network {

QString detectLinkTypeForPeer(const QString& peerIp) {
    const auto peer = source::screen::makeIpv4Peer(peerIp.toStdString(), proto::kDefaultScreenPort);
    if (!peer.has_value()) { return QStringLiteral("wifi"); }

    const int probeSock = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
    if (probeSock < 0) { return QStringLiteral("wifi"); }
    QHostAddress localAddr;
    if (::connect(probeSock, reinterpret_cast<const sockaddr*>(&*peer), sizeof(*peer)) == 0) {
        sockaddr_in local{};
        socklen_t len = sizeof(local);
        if (::getsockname(probeSock, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
            localAddr = QHostAddress(ntohl(local.sin_addr.s_addr));
        }
    }
    ::close(probeSock);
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
