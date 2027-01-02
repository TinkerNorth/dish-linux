// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightDiscovery.h"

#include "source/connection/MdnsDiscovery.h"
#include "source/connection/MdnsPacket.h"
#include "source/connection/MdnsScan.h"

#include <QSet>

#include <algorithm>

namespace dish::source::moon {

namespace detail {

std::optional<DiscoveredMoonlightHost> parseMoonlightResponse(const std::uint8_t* p,
                                                              std::size_t len) {
    const auto rec = net::parseMdnsServicePacket(p, len);
    if (!rec.has_value()) { return std::nullopt; }
    const int gsPort = net::mdnsTxtInt(rec->txt, QStringLiteral("gs_port")).value_or(0);
    DiscoveredMoonlightHost host;
    host.address = QString::fromStdString(rec->ip);
    host.name = rec->instance.empty() ? host.address : QString::fromStdString(rec->instance);
    host.httpPort = (gsPort > 0 && gsPort <= 65535) ? gsPort : 47989;
    host.macAddress = net::mdnsTxtString(rec->txt, QStringLiteral("mac")).value_or(QString());
    return host;
}

} // namespace detail

QList<DiscoveredMoonlightHost> MoonlightDiscovery::discover(int timeoutMs,
                                                            const std::atomic<bool>* cancel,
                                                            const char* group, std::uint16_t port) {
    QList<DiscoveredMoonlightHost> result;
    if (timeoutMs <= 0) { return result; }
    QSet<QString> seen;
    const int halfBudget = std::max(300, timeoutMs / 2);

    net::mdnsScan(
        net::buildMdnsPtrQuery("_nvstream", "_tcp"), halfBudget,
        [&](const std::uint8_t* p, std::size_t n) {
            const auto host = detail::parseMoonlightResponse(p, n);
            if (!host || seen.contains(host->address)) { return false; }
            seen.insert(host->address);
            result.append(*host);
            return true;
        },
        cancel, group, port);
    if (cancel == nullptr || !cancel->load(std::memory_order_relaxed)) {
        net::mdnsScan(
            net::buildMdnsPtrQuery("_punktfunk", "_udp"), halfBudget,
            [&](const std::uint8_t* p, std::size_t n) {
                auto host = detail::parseMoonlightResponse(p, n);
                if (!host) { return false; }
                host->vendor = moonproto::HostVendor::Punktfunk;
                if (seen.contains(host->address)) {
                    for (auto& existing : result) {
                        if (existing.address == host->address) {
                            existing.vendor = moonproto::HostVendor::Punktfunk;
                        }
                    }
                    return false;
                }
                seen.insert(host->address);
                result.append(*host);
                return true;
            },
            cancel, group, port);
    }
    return result;
}

} // namespace dish::source::moon
