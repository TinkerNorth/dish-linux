// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Deterministic fallback artwork hashing (D-104, D-108).
// Uses unsigned 64-bit FNV-1a over ASCII-lowercased UTF-8 bytes so every Dish
// client (C++, Kotlin, Swift, TypeScript) picks the exact same palette stop for
// any appId regardless of system locale.

#pragma once

#include <cstdint>
#include <string_view>

namespace dish::library {

inline constexpr std::uint64_t kFnv1a64OffsetBasis = 0xCBF29CE484222325ULL;
inline constexpr std::uint64_t kFnv1a64Prime = 0x00000100000001B3ULL;

// Unsigned 64-bit FNV-1a folding ASCII uppercase bytes (0x41..0x5A) ONLY.
// Non-ASCII UTF-8 bytes pass through verbatim for locale-independent parity.
inline constexpr std::uint64_t fnv1a64AppId(std::string_view utf8) noexcept {
    std::uint64_t h = kFnv1a64OffsetBasis;
    for (const char ch : utf8) {
        const auto c = static_cast<unsigned char>(ch);
        const std::uint8_t b =
            (c >= 0x41U && c <= 0x5AU) ? static_cast<std::uint8_t>(c | 0x20U) : c;
        h ^= b;
        h *= kFnv1a64Prime;
    }
    return h;
}

inline constexpr int fallbackPaletteIndex(std::string_view appId) noexcept {
    return static_cast<int>(fnv1a64AppId(appId) & 7ULL);
}

} // namespace dish::library
