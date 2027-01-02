// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/MdnsPacket.h"

#include "core/Bits.h"

#include <QHostAddress>

#include <algorithm>
#include <array>
#include <unordered_map>

namespace dish::net {

namespace {

constexpr std::uint16_t kTypeA = 1;
constexpr std::uint16_t kTypePtr = 12;
constexpr std::uint16_t kTypeTxt = 16;
constexpr std::uint16_t kTypeSrv = 33;
constexpr std::uint16_t kClassInQu = 0x8001; // IN + unicast-response (RFC 6762 §5.4)

// RFC 6762 section 3: labels and their length bytes, the terminating zero not counted.
constexpr std::size_t kMaxNameBytes = 255U;

bool isCompressionPointer(std::uint8_t b) noexcept { return (bits::u32(b) & 0xC0U) == 0xC0U; }

// RFC 1035 4.1.4 gives the top bits 01 and 10 no meaning: neither a label nor a pointer.
bool isReservedLength(std::uint8_t b) noexcept {
    const std::uint32_t topBits = bits::u32(b) & 0xC0U;
    return topBits == 0x40U || topBits == 0x80U;
}

std::size_t compressionTarget(std::uint8_t b, std::uint8_t next) noexcept {
    return static_cast<std::size_t>(((bits::u32(b) & 0x3FU) << 8U) | bits::u32(next));
}

std::string toLowerAscii(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
    });
    return out;
}

void parseTxtEntries(const std::uint8_t* p, std::size_t rdata, std::uint16_t rdlen,
                     QHash<QString, QByteArray>& txt) {
    std::size_t pos = rdata;
    const std::size_t end = rdata + rdlen;
    while (pos < end) {
        const std::size_t segLen = p[pos++];
        if (pos + segLen > end) { break; }
        if (segLen == 0U) { continue; }
        const std::string_view entry(reinterpret_cast<const char*>(p + pos), segLen);
        pos += segLen;
        if (const std::size_t eq = entry.find('='); eq != std::string_view::npos && eq > 0U) {
            const std::string_view k = entry.substr(0U, eq);
            const std::string_view v = entry.substr(eq + 1U);
            txt.insert(QString::fromUtf8(k.data(), static_cast<qsizetype>(k.size())),
                       QByteArray(v.data(), static_cast<qsizetype>(v.size())));
        }
    }
}

struct SrvRecord {
    int port = 0;
    std::string target;
};

} // namespace

std::vector<std::uint8_t> buildMdnsPtrQuery(std::string_view service, std::string_view proto) {
    constexpr std::array<std::uint8_t, 12> kHeader{0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    std::vector<std::uint8_t> q(kHeader.begin(), kHeader.end());
    for (const std::string_view label : {service, proto, std::string_view("local")}) {
        q.push_back(static_cast<std::uint8_t>(label.size()));
        q.insert(q.end(), label.begin(), label.end());
    }
    q.push_back(0U);
    q.push_back(bits::byteOf(bits::u32(kTypePtr), 1U));
    q.push_back(bits::byteOf(bits::u32(kTypePtr), 0U));
    q.push_back(bits::byteOf(bits::u32(kClassInQu), 1U));
    q.push_back(bits::byteOf(bits::u32(kClassInQu), 0U));
    return q;
}

std::size_t skipDnsName(const std::uint8_t* p, std::size_t len, std::size_t off) {
    std::size_t consumed = 0;
    std::size_t nameBytes = 0;
    bool jumped = false;
    std::size_t guard = 0;
    while (off < len) {
        if (++guard > len) { return 0; }
        const std::uint8_t b = p[off];
        if (b == 0U) { return jumped ? consumed : consumed + 1U; }
        if (isCompressionPointer(b)) {
            if (off + 1U >= len) { return 0; }
            if (!jumped) { consumed += 2U; }
            const std::size_t target = compressionTarget(b, p[off + 1U]);
            if (target >= off) { return 0; } // backward jumps only: prevents cycles
            off = target;
            jumped = true;
            continue;
        }
        if (isReservedLength(b)) { return 0; }
        const std::size_t label = static_cast<std::size_t>(b) + 1U;
        nameBytes += label;
        if (nameBytes > kMaxNameBytes || off + label > len) { return 0; }
        if (!jumped) { consumed += label; }
        off += label;
    }
    return 0;
}

bool readDnsName(const std::uint8_t* p, std::size_t len, std::size_t off, std::string& out) {
    out.clear();
    std::size_t nameBytes = 0;
    std::size_t guard = 0;
    while (off < len) {
        if (++guard > len) { return false; }
        const std::uint8_t b = p[off];
        if (b == 0U) { return true; }
        if (isCompressionPointer(b)) {
            if (off + 1U >= len) { return false; }
            const std::size_t target = compressionTarget(b, p[off + 1U]);
            if (target >= off) { return false; }
            off = target;
            continue;
        }
        if (isReservedLength(b)) { return false; }
        const std::size_t label = static_cast<std::size_t>(b) + 1U;
        nameBytes += label;
        if (nameBytes > kMaxNameBytes || off + label > len) { return false; }
        if (!out.empty()) { out.push_back('.'); }
        out.append(reinterpret_cast<const char*>(p + off + 1U), b);
        off += label;
    }
    return false;
}

std::optional<MdnsServiceRecord> parseMdnsServicePacket(const std::uint8_t* p, std::size_t len) {
    if (p == nullptr || len < 12U) { return std::nullopt; }
    const std::uint16_t qd = bits::loadBe16(p + 4);
    const std::uint32_t totalRrs = static_cast<std::uint32_t>(bits::loadBe16(p + 6)) +
                                   static_cast<std::uint32_t>(bits::loadBe16(p + 8)) +
                                   static_cast<std::uint32_t>(bits::loadBe16(p + 10));
    std::size_t pos = 12U;
    for (std::uint16_t i = 0; i < qd; ++i) {
        const std::size_t consumed = skipDnsName(p, len, pos);
        if (consumed == 0U || pos + consumed + 4U > len) { return std::nullopt; }
        pos += consumed + 4U;
    }

    std::string ptrTarget;
    std::string firstSrvOwner;
    std::string firstTxtOwner;
    std::string firstIp;
    std::unordered_map<std::string, SrvRecord> srvByOwner;
    std::unordered_map<std::string, QHash<QString, QByteArray>> txtByOwner;
    std::unordered_map<std::string, std::string> aByOwner;

    for (std::uint32_t i = 0; i < totalRrs; ++i) {
        std::string owner;
        const std::size_t nameLen = skipDnsName(p, len, pos);
        if (nameLen == 0U || !readDnsName(p, len, pos, owner)) { return std::nullopt; }
        pos += nameLen;
        if (pos + 10U > len) { return std::nullopt; }
        const std::uint16_t type = bits::loadBe16(p + pos);
        const std::uint16_t rdlen = bits::loadBe16(p + pos + 8);
        const std::size_t rdata = pos + 10U;
        if (rdata + rdlen > len) { return std::nullopt; }

        const std::string lowerOwner = toLowerAscii(owner);
        if (type == kTypePtr && ptrTarget.empty()) {
            std::string target;
            if (readDnsName(p, len, rdata, target)) { ptrTarget = std::move(target); }
        } else if (type == kTypeSrv && rdlen >= 7U) {
            std::string target;
            if (readDnsName(p, len, rdata + 6U, target)) {
                if (firstSrvOwner.empty()) { firstSrvOwner = lowerOwner; }
                srvByOwner.try_emplace(
                    lowerOwner,
                    SrvRecord{static_cast<int>(bits::loadBe16(p + rdata + 4)), std::move(target)});
            }
        } else if (type == kTypeTxt) {
            if (firstTxtOwner.empty()) { firstTxtOwner = lowerOwner; }
            parseTxtEntries(p, rdata, rdlen, txtByOwner[lowerOwner]);
        } else if (type == kTypeA && rdlen == 4U) {
            const std::string ip = QHostAddress(bits::loadBe32(p + rdata)).toString().toStdString();
            if (firstIp.empty()) { firstIp = ip; }
            aByOwner.try_emplace(lowerOwner, ip);
        }
        pos = rdata + rdlen;
    }

    MdnsServiceRecord out;
    std::string serviceOwner;
    if (!ptrTarget.empty()) {
        out.instance = ptrTarget.substr(0U, ptrTarget.find('.'));
        serviceOwner = toLowerAscii(ptrTarget);
    } else if (!firstSrvOwner.empty()) {
        serviceOwner = firstSrvOwner;
    } else {
        serviceOwner = firstTxtOwner;
    }

    std::string srvTarget;
    auto srvIt = srvByOwner.find(serviceOwner);
    if (srvIt == srvByOwner.end() && !firstSrvOwner.empty()) {
        srvIt = srvByOwner.find(firstSrvOwner);
    }
    if (srvIt != srvByOwner.end()) {
        out.srvPort = srvIt->second.port;
        out.haveSrv = true;
        srvTarget = toLowerAscii(srvIt->second.target);
    }

    auto txtIt = txtByOwner.find(serviceOwner);
    if (txtIt == txtByOwner.end() && !firstTxtOwner.empty()) {
        txtIt = txtByOwner.find(firstTxtOwner);
    }
    if (txtIt != txtByOwner.end()) {
        out.txt = txtIt->second;
        out.haveTxt = true;
    }

    if (!srvTarget.empty()) {
        if (const auto aIt = aByOwner.find(srvTarget); aIt != aByOwner.end()) {
            out.ip = aIt->second;
        }
    } else {
        out.ip = firstIp;
    }

    if (out.ip.empty()) { return std::nullopt; }
    return out;
}

} // namespace dish::net
