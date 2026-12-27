// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free LAN IP/MAC deduplication across Satellite, Punktfunk, Apollo,
// Vibepollo, Sunshine, and Wolf (D-98).
// Records sharing the same normalized LAN MAC address OR the same LAN IPv4
// address merge into ONE PC card with active-protocol precedence:
//   (1) Already-paired protocol
//   (2) Satellite
//   (3) Punktfunk
//   (4) Apollo / Vibepollo
//   (5) Sunshine / Wolf / Unknown GameStream
// Users can still override the active protocol in Connection Detail -> Advanced.

#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

enum class HostProtocol : std::uint8_t {
    Satellite = 0,
    Punktfunk = 1,
    Apollo = 2,
    Vibepollo = 3,
    Sunshine = 4,
    Wolf = 5,
    MoonlightUnknown = 6,
};

inline constexpr int protocolPriorityRank(HostProtocol p) noexcept {
    switch (p) {
    case HostProtocol::Satellite:
        return 0;
    case HostProtocol::Punktfunk:
        return 1;
    case HostProtocol::Apollo:
    case HostProtocol::Vibepollo:
        return 2;
    case HostProtocol::Sunshine:
    case HostProtocol::Wolf:
        return 3;
    case HostProtocol::MoonlightUnknown:
        return 4;
    }
    return 5;
}

inline constexpr std::string_view protocolToken(HostProtocol p) noexcept {
    switch (p) {
    case HostProtocol::Satellite:
        return "satellite";
    case HostProtocol::Punktfunk:
        return "punktfunk";
    case HostProtocol::Apollo:
        return "apollo";
    case HostProtocol::Vibepollo:
        return "vibepollo";
    case HostProtocol::Sunshine:
        return "sunshine";
    case HostProtocol::Wolf:
        return "wolf";
    case HostProtocol::MoonlightUnknown:
        return "moonlight";
    }
    return "moonlight";
}

// Normalizes a MAC address ("AA:BB:CC:DD:EE:FF", "aa-bb-cc-dd-ee-ff", or
// "AABBCCDDEEFF") into lowercase 12-hex ("aabbccddeeff"). Empty if invalid.
inline std::string normalizeMacHex(std::string_view raw) {
    std::string out;
    out.reserve(12U);
    for (const char c : raw) {
        if (c == ':' || c == '-' || c == '.' || c == ' ') { continue; }
        if (std::isxdigit(static_cast<unsigned char>(c)) == 0) { return {}; }
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (out.size() != 12U) { return {}; }
    if (out == "000000000000" || out == "ffffffffffff") { return {}; }
    return out;
}

inline std::string formatMacColonUpper(std::string_view raw) {
    const std::string hex = normalizeMacHex(raw);
    if (hex.empty()) { return {}; }
    std::string out;
    out.reserve(17U);
    for (std::size_t i = 0; i < 12U; i += 2U) {
        if (i > 0U) { out.push_back(':'); }
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(hex[i]))));
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(hex[i + 1U]))));
    }
    return out;
}

struct HostCandidate {
    std::string id;
    std::string name;
    std::string ipv4;
    std::string mac; // any format; normalized internally
    HostProtocol protocol = HostProtocol::Satellite;
    bool paired = false;
    bool userPreferred = false;
};

struct DedupedHostGroup {
    HostCandidate primary;
    std::vector<HostCandidate> alternates;
};

inline bool hostCandidateBeats(const HostCandidate& a, const HostCandidate& b) noexcept {
    if (a.userPreferred != b.userPreferred) { return a.userPreferred; }
    if (a.paired != b.paired) { return a.paired; }
    return protocolPriorityRank(a.protocol) < protocolPriorityRank(b.protocol);
}

// Groups candidates sharing a normalized MAC OR a non-empty LAN IPv4 into ONE
// DedupedHostGroup per physical PC, choosing `primary` by D-98 precedence.
inline std::vector<DedupedHostGroup>
deduplicateLanHosts(const std::vector<HostCandidate>& candidates) {
    struct Bucket {
        std::string normMac;
        std::string ipv4;
        std::vector<HostCandidate> members;
    };
    std::vector<Bucket> buckets;
    for (const auto& c : candidates) {
        const std::string normMac = normalizeMacHex(c.mac);
        std::size_t found = buckets.size();
        for (std::size_t i = 0; i < buckets.size(); ++i) {
            const bool macMatch =
                !normMac.empty() && !buckets[i].normMac.empty() && normMac == buckets[i].normMac;
            const bool ipMatch =
                !c.ipv4.empty() && !buckets[i].ipv4.empty() && c.ipv4 == buckets[i].ipv4;
            if (macMatch || ipMatch) {
                found = i;
                break;
            }
        }
        if (found == buckets.size()) {
            buckets.push_back(Bucket{normMac, c.ipv4, {c}});
        } else {
            if (buckets[found].normMac.empty() && !normMac.empty()) {
                buckets[found].normMac = normMac;
            }
            if (buckets[found].ipv4.empty() && !c.ipv4.empty()) { buckets[found].ipv4 = c.ipv4; }
            buckets[found].members.push_back(c);
        }
    }

    std::vector<DedupedHostGroup> out;
    out.reserve(buckets.size());
    for (auto& b : buckets) {
        std::size_t bestIdx = 0U;
        for (std::size_t i = 1U; i < b.members.size(); ++i) {
            if (hostCandidateBeats(b.members[i], b.members[bestIdx])) { bestIdx = i; }
        }
        DedupedHostGroup group;
        group.primary = b.members[bestIdx];
        if (group.primary.mac.empty() && !b.normMac.empty()) {
            group.primary.mac = formatMacColonUpper(b.normMac);
        }
        for (std::size_t i = 0; i < b.members.size(); ++i) {
            if (i != bestIdx) { group.alternates.push_back(b.members[i]); }
        }
        out.push_back(std::move(group));
    }
    return out;
}

} // namespace dish::reducer
