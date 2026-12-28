// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Deterministic fallback artwork hashing and monogram generation (D-104, D-108).
// Uses unsigned 64-bit FNV-1a over ASCII-lowercased UTF-8 bytes so every Dish
// client (C++, Kotlin, Swift, TypeScript) picks the exact same palette stop for
// any appId regardless of system locale.

#pragma once

#include <cstdint>
#include <string>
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

namespace detail {

inline constexpr char asciiUpper(char ch) noexcept {
    const auto c = static_cast<unsigned char>(ch);
    if (c >= 0x61U && c <= 0x7AU) { return static_cast<char>(c & ~0x20U); }
    return ch;
}

inline constexpr bool isAsciiAlnum(unsigned char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline constexpr bool isAsciiSpaceOrPunct(unsigned char c) noexcept {
    return c < 0x80U && !isAsciiAlnum(c);
}

inline constexpr bool startsWithAsciiIgnoreCase(std::string_view text,
                                                std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) { return false; }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (asciiUpper(text[i]) != asciiUpper(prefix[i])) { return false; }
    }
    return true;
}

inline std::size_t utf8CodepointLength(unsigned char lead) noexcept {
    if ((lead & 0x80U) == 0U) { return 1U; }
    if ((lead & 0xE0U) == 0xC0U) { return 2U; }
    if ((lead & 0xF0U) == 0xE0U) { return 3U; }
    if ((lead & 0xF8U) == 0xF0U) { return 4U; }
    return 1U;
}

} // namespace detail

// Codepoint-safe 1-2 character uppercase monogram stripping leading English
// articles ("The ", "A ", "An "). Returns "G" when no letter/digit is present.
inline std::string fallbackMonogram(std::string_view title) {
    // Trim leading ASCII whitespace.
    while (!title.empty() && static_cast<unsigned char>(title.front()) <= 0x20U) {
        title.remove_prefix(1U);
    }
    if (detail::startsWithAsciiIgnoreCase(title, "The ") && title.size() > 4U) {
        title.remove_prefix(4U);
    } else if (detail::startsWithAsciiIgnoreCase(title, "An ") && title.size() > 3U) {
        title.remove_prefix(3U);
    } else if (detail::startsWithAsciiIgnoreCase(title, "A ") && title.size() > 2U) {
        title.remove_prefix(2U);
    }

    std::string out;
    int chars = 0;
    bool takeNext = true;
    std::size_t i = 0U;
    while (i < title.size() && chars < 2) {
        const auto c = static_cast<unsigned char>(title[i]);
        const std::size_t cpLen = detail::utf8CodepointLength(c);
        const std::size_t avail = std::min(cpLen, title.size() - i);
        if (detail::isAsciiSpaceOrPunct(c)) {
            takeNext = true;
            i += avail;
            continue;
        }
        if (takeNext) {
            if (avail == 1U) {
                out.push_back(detail::asciiUpper(title[i]));
            } else {
                out.append(title.data() + i, avail);
            }
            ++chars;
            takeNext = false;
        }
        i += avail;
    }

    if (out.empty()) { return "G"; }
    return out;
}

} // namespace dish::library
