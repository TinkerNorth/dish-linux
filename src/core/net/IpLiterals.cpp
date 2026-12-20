// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/net/IpLiterals.h"

#include "core/Bits.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace dish::net {

namespace {

// One IPv6 group from two IPv4 octets, each already checked to be 0..255.
std::uint16_t octetPair(int high, int low) {
    return bits::low16((static_cast<std::uint32_t>(high) << 8U) | static_cast<std::uint32_t>(low));
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool isHexDigit(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// Keeps empties: the IPv6 grammar below relies on "a::b" splitting to
// ["a","","b"] rather than collapsing.
std::vector<std::string> split(const std::string& s, char delim) {
    std::vector<std::string> out;
    std::string cur;
    for (const char c : s) {
        if (c == delim) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

std::optional<std::array<int, 4>> parseIpv4(const std::string& host) {
    const auto parts = split(host, '.');
    if (parts.size() != 4) { return std::nullopt; }
    std::array<int, 4> out{};
    for (std::size_t i = 0; i < 4; ++i) {
        const std::string& p = parts[i];
        // Reject leading zeros on multi-digit octets (e.g. "010.8.8.8", "100.064.0.1"):
        // POSIX/URL parsers may interpret them as octal, bypassing the private-IPv4 gate.
        if (p.empty() || p.size() > 3 || (p.size() > 1 && p[0] == '0')) { return std::nullopt; }
        int value = 0;
        for (const char c : p) {
            if (!isDigit(c)) { return std::nullopt; }
            value = value * 10 + (c - '0');
        }
        if (value > 255) { return std::nullopt; }
        out[i] = value;
    }
    return out;
}

bool isPrivateIpv4(const std::array<int, 4>& o) {
    if (o[0] == 10) { return true; }                               // 10.0.0.0/8
    if (o[0] == 100 && o[1] >= 64 && o[1] <= 127) { return true; } // 100.64.0.0/10 (RFC 6598)
    if (o[0] == 172 && o[1] >= 16 && o[1] <= 31) { return true; }  // 172.16.0.0/12
    if (o[0] == 192 && o[1] == 168) { return true; }               // 192.168.0.0/16
    if (o[0] == 169 && o[1] == 254) { return true; }               // 169.254.0.0/16
    if (o[0] == 127) { return true; }                              // 127.0.0.0/8
    return false;
}

// A literal's two halves around its one "::", if it has one. Null for a second run of colons,
// which no legal literal carries.
struct Ipv6Halves {
    std::string head;
    std::string tail;
    bool hasCompression = false;
};

static std::optional<Ipv6Halves> splitAroundCompression(const std::string& host) {
    Ipv6Halves halves;
    const auto pos = host.find("::");
    if (pos == std::string::npos) {
        halves.head = host;
        return halves;
    }
    halves.hasCompression = true;
    halves.head = host.substr(0, pos);
    halves.tail = host.substr(pos + 2);
    if (halves.tail.find("::") != std::string::npos) { return std::nullopt; }
    return halves;
}

// One hextet: up to four hex digits, and at least one.
static std::optional<std::uint16_t> hextetOf(const std::string& piece) {
    if (piece.empty() || piece.size() > 4) { return std::nullopt; }
    int value = 0;
    for (const char c : piece) {
        if (!isHexDigit(c)) { return std::nullopt; }
        const int digit = isDigit(c) ? (c - '0') : (c >= 'a') ? (c - 'a' + 10) : (c - 'A' + 10);
        value = value * 16 + digit;
    }
    return static_cast<std::uint16_t>(value);
}

// A colon-separated list of hextets; the last may be an embedded IPv4, which occupies the final
// two groups.
static std::optional<std::vector<std::uint16_t>> hextetsOf(const std::string& part,
                                                           const bool allowEmbeddedV4) {
    std::vector<std::uint16_t> groups;
    if (part.empty()) { return groups; }
    const auto pieces = split(part, ':');
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const std::string& piece = pieces[i];
        const bool isLast = (i + 1 == pieces.size());
        if (isLast && allowEmbeddedV4 && piece.find('.') != std::string::npos) {
            const auto v4 = parseIpv4(piece);
            if (!v4.has_value()) { return std::nullopt; }
            groups.push_back(octetPair((*v4)[0], (*v4)[1]));
            groups.push_back(octetPair((*v4)[2], (*v4)[3]));
            continue;
        }
        const auto hextet = hextetOf(piece);
        if (!hextet.has_value()) { return std::nullopt; }
        groups.push_back(*hextet);
    }
    return groups;
}

// "::" stands for the run of zero groups that makes the address eight long, and for at least one
// of them. Without it the literal must already be eight.
static std::optional<std::vector<std::uint16_t>>
expandToEight(const std::vector<std::uint16_t>& head, const std::vector<std::uint16_t>& tail,
              const bool hasCompression) {
    if (!hasCompression) {
        if (head.size() != 8) { return std::nullopt; }
        return head;
    }
    const std::size_t present = head.size() + tail.size();
    if (present >= 8) { return std::nullopt; }
    std::vector<std::uint16_t> full;
    full.insert(full.end(), head.begin(), head.end());
    full.insert(full.end(), 8 - present, 0);
    full.insert(full.end(), tail.begin(), tail.end());
    return full;
}

// Handles one "::" compression and an optional embedded IPv4 in the final 32 bits. Zone ids are
// rejected rather than stripped.
std::optional<std::array<std::uint8_t, 16>> parseIpv6(const std::string& host) {
    if (host.find('%') != std::string::npos) { return std::nullopt; }

    const auto halves = splitAroundCompression(host);
    if (!halves.has_value()) { return std::nullopt; }
    const auto head = hextetsOf(halves->head, !halves->hasCompression);
    if (!head.has_value()) { return std::nullopt; }
    const auto tail = hextetsOf(halves->tail, true);
    if (!tail.has_value()) { return std::nullopt; }
    const auto full = expandToEight(*head, *tail, halves->hasCompression);
    if (!full.has_value() || full->size() != 8) { return std::nullopt; }

    std::array<std::uint8_t, 16> bytes{};
    for (std::size_t i = 0; i < 8; ++i) { bits::storeBe16(bytes.data() + (i * 2), (*full)[i]); }
    return bytes;
}

bool isPrivateIpv6(const std::array<std::uint8_t, 16>& b) {
    // ::1 loopback
    bool allZeroToFourteen = true;
    for (std::size_t i = 0; i < 15; ++i) {
        if (b[i] != 0) {
            allZeroToFourteen = false;
            break;
        }
    }
    if (allZeroToFourteen && b[15] == 1) { return true; }
    if (b[0] == 0xfc || b[0] == 0xfd) { return true; } // fc00::/7 unique-local
    if (b[0] == 0xfe && (bits::u32(b[1]) & 0xC0U) == 0x80U) { return true; } // fe80::/10 link-local
    return false;
}

} // namespace

bool isIpv4Literal(const std::string& host) { return parseIpv4(host).has_value(); }

bool isPrivateHostLiteral(const std::string& host) {
    // Strip the IPv6 URL-authority brackets, e.g. "[fe80::1]".
    std::string h = host;
    if (h.size() >= 2 && h.front() == '[' && h.back() == ']') { h = h.substr(1, h.size() - 2); }
    if (const auto v4 = parseIpv4(h)) { return isPrivateIpv4(*v4); }
    if (const auto v6 = parseIpv6(h)) { return isPrivateIpv6(*v6); }
    return false; // not a literal -> not private
}

bool isIpv6Address(const std::string& host) { return host.find(':') != std::string::npos; }

ResolvedHostPolicyResult
selectResolvedSatelliteIpv4(const std::vector<std::string>& resolvedAddresses) {
    bool sawIpv6 = false;
    bool sawPublicIpv4 = false;
    std::string firstPrivateIpv4;

    for (const auto& addr : resolvedAddresses) {
        if (isIpv6Address(addr)) {
            sawIpv6 = true;
            continue;
        }
        const auto v4 = parseIpv4(addr);
        if (!v4.has_value()) { continue; }
        if (isPrivateIpv4(*v4)) {
            if (firstPrivateIpv4.empty()) { firstPrivateIpv4 = addr; }
        } else {
            sawPublicIpv4 = true;
        }
    }

    if (sawPublicIpv4) {
        return ResolvedHostPolicyResult{ResolvedAddressVerdict::RefusedNonLocalIpv4, {}};
    }
    if (!firstPrivateIpv4.empty()) {
        return ResolvedHostPolicyResult{ResolvedAddressVerdict::AcceptedPrivateIpv4,
                                        firstPrivateIpv4};
    }
    if (sawIpv6) { return ResolvedHostPolicyResult{ResolvedAddressVerdict::RefusedIpv6Only, {}}; }
    return ResolvedHostPolicyResult{ResolvedAddressVerdict::Unresolved, {}};
}

} // namespace dish::net
