// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "MdnsDiscovery.h"

#include "MdnsPacket.h"
#include "MdnsScan.h"

#include <QSet>

namespace dish::net {

namespace detail {

std::size_t skipName(const std::uint8_t* p, std::size_t len, std::size_t off) {
    return skipDnsName(p, len, off);
}

bool readName(const std::uint8_t* p, std::size_t len, std::size_t off, std::string& out) {
    return readDnsName(p, len, off, out);
}

std::optional<models::DiscoveredServer> parseResponse(const std::uint8_t* p, std::size_t len) {
    const auto rec = parseMdnsServicePacket(p, len);
    if (!rec.has_value() || (!rec->haveSrv && !rec->haveTxt)) { return std::nullopt; }
    return mdnsServiceToServer(QString::fromStdString(rec->instance),
                               QString::fromStdString(rec->ip), rec->srvPort, rec->txt);
}

} // namespace detail

std::optional<int> mdnsTxtInt(const QHash<QString, QByteArray>& txt, const QString& key) {
    const auto it = txt.constFind(key);
    if (it == txt.constEnd() || it->isNull()) { return std::nullopt; }
    const QString trimmed = QString::fromUtf8(*it).trimmed();
    if (trimmed.isEmpty()) { return std::nullopt; }
    bool ok = false;
    const int value = trimmed.toInt(&ok);
    return ok ? std::optional<int>(value) : std::nullopt;
}

std::optional<QString> mdnsTxtString(const QHash<QString, QByteArray>& txt, const QString& key) {
    const auto it = txt.constFind(key);
    if (it == txt.constEnd() || it->isNull()) { return std::nullopt; }
    QString trimmed = QString::fromUtf8(*it).trimmed();
    if (trimmed.isEmpty()) { return std::nullopt; }
    return trimmed;
}

std::optional<models::DiscoveredServer> mdnsServiceToServer(const QString& serviceName,
                                                            const QString& hostAddress, int srvPort,
                                                            const QHash<QString, QByteArray>& txt) {
    if (hostAddress.isEmpty()) { return std::nullopt; }

    models::DiscoveredServer s;
    s.name = serviceName.isEmpty() ? hostAddress : serviceName;
    s.ip = hostAddress;
    if (const auto txtUdp = mdnsTxtInt(txt, QStringLiteral("udp"))) {
        s.udpPort = *txtUdp;
    } else if (srvPort > 0) {
        s.udpPort = srvPort;
    } else {
        s.udpPort = kMdnsDefaultUdp;
    }
    s.pairPort = mdnsTxtInt(txt, QStringLiteral("pair")).value_or(kMdnsDefaultPair);
    s.httpPort = mdnsTxtInt(txt, QStringLiteral("http")).value_or(kMdnsDefaultHttp);
    s.machineId = mdnsTxtString(txt, QStringLiteral("mid")).value_or(QString());
    s.macAddress = mdnsTxtString(txt, QStringLiteral("mac")).value_or(QString());
    s.advertisedProtocolVersion = mdnsTxtInt(txt, QStringLiteral("proto")).value_or(0);
    s.gamestreamHostEnabled = mdnsTxtInt(txt, QStringLiteral("gs")).value_or(0) != 0;
    s.source = models::DiscoverySource::Mdns;
    return s;
}

QList<models::DiscoveredServer> MdnsDiscovery::discover(int timeoutMs,
                                                        const std::atomic<bool>* cancel) {
    QList<models::DiscoveredServer> result;
    QSet<QString> seen;
    mdnsScan(
        buildMdnsPtrQuery("_satellite", "_udp"), timeoutMs,
        [&](const std::uint8_t* p, std::size_t n) {
            const auto server = detail::parseResponse(p, n);
            if (!server) { return false; }
            const QString key = server->ip + QStringLiteral(":") + QString::number(server->udpPort);
            if (seen.contains(key)) { return false; }
            seen.insert(key);
            result.append(*server);
            return true;
        },
        cancel);
    return result;
}

} // namespace dish::net
