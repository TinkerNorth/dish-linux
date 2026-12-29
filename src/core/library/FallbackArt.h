// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Deterministic fallback artwork hashing and monogram generation (D-104, D-108).
// Uses unsigned 64-bit FNV-1a over ASCII-lowercased UTF-8 bytes so every Dish
// client (C++, Kotlin, Swift, TypeScript) picks the exact same palette stop for
// any appId regardless of system locale.

#pragma once

#include <algorithm>
#include <cstddef>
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

inline constexpr bool isAsciiSpace(unsigned char c) noexcept { return c <= 0x20U; }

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

inline std::size_t appendFirstCodepointUpper(std::string& out, std::string_view sv) {
    if (sv.empty()) { return 0U; }
    const auto c = static_cast<unsigned char>(sv.front());
    const std::size_t avail = std::min(utf8CodepointLength(c), sv.size());
    if (avail == 1U) {
        out.push_back(asciiUpper(sv.front()));
    } else {
        out.append(sv.substr(0U, avail));
    }
    return avail;
}

} // namespace detail

// Canonical cross-fleet 1-2 codepoint uppercase monogram:
//   1. Trim leading/trailing whitespace; empty returns "G".
//   2. Strip one leading English article ("The ", "An ", "A ", case-insensitive)
//      when a non-empty remainder follows.
//   3. Split on whitespace: multi-word -> first codepoint of word 1 + word 2
//      ("The Witcher 3" -> "W3", "Half-Life 2" -> "H2"); single-word -> first
//      two codepoints ("Cyberpunk" -> "CY", "Hades" -> "HA", "X" -> "X").
inline std::string fallbackMonogram(std::string_view title) {
    while (!title.empty() && detail::isAsciiSpace(static_cast<unsigned char>(title.front()))) {
        title.remove_prefix(1U);
    }
    while (!title.empty() && detail::isAsciiSpace(static_cast<unsigned char>(title.back()))) {
        title.remove_suffix(1U);
    }
    if (title.empty()) { return "G"; }

    if (detail::startsWithAsciiIgnoreCase(title, "The ") && title.size() > 4U) {
        title.remove_prefix(4U);
    } else if (detail::startsWithAsciiIgnoreCase(title, "An ") && title.size() > 3U) {
        title.remove_prefix(3U);
    } else if (detail::startsWithAsciiIgnoreCase(title, "A ") && title.size() > 2U) {
        title.remove_prefix(2U);
    }
    while (!title.empty() && detail::isAsciiSpace(static_cast<unsigned char>(title.front()))) {
        title.remove_prefix(1U);
    }
    if (title.empty()) { return "G"; }

    std::size_t w1End = 0U;
    while (w1End < title.size() &&
           !detail::isAsciiSpace(static_cast<unsigned char>(title[w1End]))) {
        ++w1End;
    }
    const std::string_view word1 = title.substr(0U, w1End);

    std::size_t w2Start = w1End;
    while (w2Start < title.size() &&
           detail::isAsciiSpace(static_cast<unsigned char>(title[w2Start]))) {
        ++w2Start;
    }

    std::string out;
    const std::size_t firstLen = detail::appendFirstCodepointUpper(out, word1);
    if (w2Start < title.size()) {
        detail::appendFirstCodepointUpper(out, title.substr(w2Start));
    } else if (firstLen < word1.size()) {
        detail::appendFirstCodepointUpper(out, word1.substr(firstLen));
    }
    return out.empty() ? std::string("G") : out;
}

} // namespace dish::library
