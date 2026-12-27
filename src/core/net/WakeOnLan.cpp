// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/net/WakeOnLan.h"

#include <cstring>

namespace dish::net {

namespace {

std::optional<std::uint8_t> hexNibble(char c) noexcept {
    if (c >= '0' && c <= '9') { return static_cast<std::uint8_t>(c - '0'); }
    if (c >= 'a' && c <= 'f') { return static_cast<std::uint8_t>(10 + (c - 'a')); }
    if (c >= 'A' && c <= 'F') { return static_cast<std::uint8_t>(10 + (c - 'A')); }
    return std::nullopt;
}

} // namespace

std::optional<MacBytes> parseMacAddress(std::string_view text) noexcept {
    std::array<std::uint8_t, 12> nibbles{};
    std::size_t count = 0U;
    for (const char c : text) {
        if (c == ':' || c == '-' || c == '.' || c == ' ') { continue; }
        const auto n = hexNibble(c);
        if (!n.has_value() || count >= 12U) { return std::nullopt; }
        nibbles[count++] = *n;
    }
    if (count != 12U) { return std::nullopt; }

    MacBytes mac{};
    bool allZero = true;
    bool allFf = true;
    for (std::size_t i = 0; i < kMacAddressBytes; ++i) {
        const auto b = static_cast<std::uint8_t>((static_cast<unsigned>(nibbles[i * 2U]) << 4U) |
                                                 static_cast<unsigned>(nibbles[(i * 2U) + 1U]));
        mac[i] = b;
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
