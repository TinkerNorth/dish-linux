// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/net/WakeOnLan.h"

#include <sodium.h>

#include <cstring>

namespace dish::net {

std::optional<MacBytes> parseMacAddress(std::string_view text) noexcept {
    while (!text.empty() &&
           (text.back() == ':' || text.back() == '-' || text.back() == '.' || text.back() == ' ')) {
        text.remove_suffix(1U);
    }
    MacBytes mac{};
    std::size_t binLen = 0U;
    const char* hexEnd = nullptr;
    if (sodium_hex2bin(mac.data(), mac.size(), text.data(), text.size(), ":-. ", &binLen,
                       &hexEnd) != 0 ||
        binLen != kMacAddressBytes || hexEnd != text.data() + text.size()) {
        return std::nullopt;
    }

    bool allZero = true;
    bool allFf = true;
    for (const std::uint8_t b : mac) {
        if (b != 0x00U) { allZero = false; }
        if (b != 0xFFU) { allFf = false; }
    }
    if (allZero || allFf) { return std::nullopt; }
    return mac;
}

WolPacket buildWolMagicPacket(const MacBytes& mac) noexcept {
    WolPacket pkt{};
    std::memset(pkt.data(), 0xFF, 6U);
    for (std::size_t rep = 0; rep < 16U; ++rep) {
        std::memcpy(pkt.data() + 6U + (rep * kMacAddressBytes), mac.data(), kMacAddressBytes);
    }
    return pkt;
}

std::optional<WolPacket> buildWolMagicPacket(std::string_view macText) noexcept {
    const auto mac = parseMacAddress(macText);
    if (!mac.has_value()) { return std::nullopt; }
    return buildWolMagicPacket(*mac);
}

} // namespace dish::net
