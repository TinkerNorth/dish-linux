// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free Wake-on-LAN (AMD Magic Packet) builder & MAC parser (D-101).
// Packet layout: 6 bytes of 0xFF followed by 16 repetitions of the target's
// 6-byte Ethernet MAC address (102 bytes total), transmitted over UDP ports 9 & 7.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace dish::net {

inline constexpr std::size_t kMacAddressBytes = 6U;
inline constexpr std::size_t kWolMagicPacketBytes = 102U;
inline constexpr std::uint16_t kWolPortPrimary = 9U;
inline constexpr std::uint16_t kWolPortSecondary = 7U;

using MacBytes = std::array<std::uint8_t, kMacAddressBytes>;
using WolPacket = std::array<std::uint8_t, kWolMagicPacketBytes>;

// Parses "AA:BB:CC:DD:EE:FF", "aa-bb-cc-dd-ee-ff", or "AABBCCDDEEFF".
// Rejects all-zero and broadcast MACs.
std::optional<MacBytes> parseMacAddress(std::string_view text) noexcept;

// Builds the 102-byte Wake-on-LAN magic packet for `mac`.
WolPacket buildWolMagicPacket(const MacBytes& mac) noexcept;

// Convenience helper parsing `macText` and building the 102-byte packet.
std::optional<WolPacket> buildWolMagicPacket(std::string_view macText) noexcept;

} // namespace dish::net
