// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightDiscovery.h"

#include "core/Bits.h"
#include "source/connection/MdnsDiscovery.h" // net::detail::skipName / readName
#include "source/connection/MdnsScan.h"

#include <arpa/inet.h>

#include <QSet>

#include <charconv>
#include <cstring>
#include <string>
#include <unordered_map>

namespace dish::source::moon {
namespace {

constexpr std::uint16_t kTypeA = 1;
constexpr std::uint16_t kTypePtr = 12;
constexpr std::uint16_t kTypeTxt = 16;
constexpr std::uint16_t kTypeSrv = 33;
constexpr std::uint16_t kClassInQu = 0x8001;

std::uint16_t read16(const std::uint8_t* p) { return bits::loadBe16(p); }

std::vector<std::uint8_t> buildQueryFor(const char* service, const char* proto) {
    std::vector<std::uint8_t> q;
    const std::uint8_t header[12] = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    q.insert(q.end(), header, header + 12);
    for (const char* label : {service, proto, "local"}) {
        const auto len = static_cast<std::uint8_t>(std::strlen(label));
        q.push_back(len);
        q.insert(q.end(), label, label + len);
    }
    q.push_back(0);
    q.push_back(bits::byteOf(bits::u32(kTypePtr), 1U));
    q.push_back(bits::byteOf(bits::u32(kTypePtr), 0U));
    q.push_back(bits::byteOf(bits::u32(kClassInQu), 1U));
    q.push_back(bits::byteOf(bits::u32(kClassInQu), 0U));
    return q;
}

} // namespace

namespace detail {

std::optional<DiscoveredMoonlightHost> parseMoonlightResponse(const std::uint8_t* p,
                                                              std::size_t len) {
    if (len < 12) { return std::nullopt; }
    const std::uint16_t qd = read16(p + 4);
    const std::uint16_t an = read16(p + 6);
    const std::uint16_t ns = read16(p + 8);
    const std::uint16_t ar = read16(p + 10);
    const std::uint32_t totalRrs = static_cast<std::uint32_t>(an) + static_cast<std::uint32_t>(ns) +
                                   static_cast<std::uint32_t>(ar);
    std::size_t pos = 12;

    for (std::uint16_t i = 0; i < qd; ++i) {
        const std::size_t consumed = net::detail::skipName(p, len, pos);
        if (consumed == 0) { return std::nullopt; }
        pos += consumed + 4;
        if (pos > len) { return std::nullopt; }
    }

    std::string instance;
    std::string srvTarget;
    std::string txtMac;
    int txtGsPort = 0;
    // A GameStream / Punktfunk reply packs PTR/SRV/TXT/A across AN + NS + AR.
    std::unordered_map<std::string, std::string> aRecords;

    for (std::uint32_t i = 0; i < totalRrs; ++i) {
        std::string owner;
        net::detail::readName(p, len, pos, owner);
        const std::size_t nameLen = net::detail::skipName(p, len, pos);
        if (nameLen == 0) { return std::nullopt; }
        pos += nameLen;
        if (pos + 10 > len) { return std::nullopt; }
        const std::uint16_t type = read16(p + pos);
        const std::uint16_t rdlen = read16(p + pos + 8);
        const std::size_t rdata = pos + 10;
        if (rdata + rdlen > len) { return std::nullopt; }

        if (type == kTypeA && rdlen == 4) {
            char buf[INET_ADDRSTRLEN] = {};
            in_addr a{};
            std::memcpy(&a, p + rdata, 4);
            if (::inet_ntop(AF_INET, &a, buf, sizeof(buf)) != nullptr) {
                aRecords.emplace(owner, buf);
            }
        } else if (type == kTypeSrv && rdlen >= 7) {
            // priority(2) weight(2) port(2), then the target name.
            std::string target;
            if (net::detail::readName(p, len, rdata + 6, target)) { srvTarget = target; }
        } else if (type == kTypePtr && instance.empty()) {
            std::string n;
            if (net::detail::readName(p, len, rdata, n)) { instance = n.substr(0, n.find('.')); }
        } else if (type == kTypeTxt) {
            std::size_t tp = rdata;
            const std::size_t tend = rdata + rdlen;
            while (tp < tend) {
                const std::size_t segLen = p[tp++];
                if (segLen == 0U || tp + segLen > tend) { break; }
                const std::string entry(reinterpret_cast<const char*>(p + tp), segLen);
                tp += segLen;
                const std::size_t eq = entry.find('=');
                if (eq == std::string::npos || eq == 0U) { continue; }
                const std::string key = entry.substr(0, eq);
                const std::string val = entry.substr(eq + 1U);
                if (key == "mac" && !val.empty()) {
                    txtMac = val;
                } else if (key == "gs_port" && !val.empty()) {
                    int parsed = 0;
                    const auto [ptr, ec] =
                        std::from_chars(val.data(), val.data() + val.size(), parsed);
                    if (ec == std::errc{} && ptr == val.data() + val.size() && parsed > 0 &&
                        parsed <= 65535) {
                        txtGsPort = parsed;
                    }
                }
            }
        }
        pos = rdata + rdlen;
    }

    std::string address;
    if (!srvTarget.empty()) {
        const auto it = aRecords.find(srvTarget);
        if (it != aRecords.end()) { address = it->second; }
    }
    if (address.empty() && !aRecords.empty()) { address = aRecords.begin()->second; }
    if (address.empty()) { return std::nullopt; }

    DiscoveredMoonlightHost host;
    host.name =
        instance.empty() ? QString::fromStdString(address) : QString::fromStdString(instance);
    host.address = QString::fromStdString(address);
    host.httpPort = txtGsPort > 0 ? txtGsPort : 47989;
    host.macAddress = QString::fromStdString(txtMac);
    return host;
}

} // namespace detail

QList<DiscoveredMoonlightHost> MoonlightDiscovery::discover(int timeoutMs,
                                                            const std::atomic<bool>* cancel) {
    QList<DiscoveredMoonlightHost> result;
    QSet<QString> seen;
    const int halfBudget = std::max(300, timeoutMs / 2);
    // Scan _nvstream._tcp.local. (Sunshine, Apollo, Vibepollo, Wolf, Satellite
    // GameStream mode) and _punktfunk._udp.local. (Punktfunk).
    net::mdnsScan(
        buildQueryFor("_nvstream", "_tcp"), halfBudget,
        [&](const std::uint8_t* p, std::size_t n) {
            const auto host = detail::parseMoonlightResponse(p, n);
            if (!host) { return false; }
            if (seen.contains(host->address)) { return false; }
            seen.insert(host->address);
            result.append(*host);
            return true;
        },
        cancel);
    if (cancel == nullptr || !cancel->load(std::memory_order_relaxed)) {
        net::mdnsScan(
            buildQueryFor("_punktfunk", "_udp"), halfBudget,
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
            cancel);
    }
    return result;
}

} // namespace dish::source::moon
