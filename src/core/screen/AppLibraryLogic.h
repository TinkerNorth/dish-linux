// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free C++20 sorting, filtering, partitioning, and fallback tile
// helpers for D-104 Offline Rich Game Library.

#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dish::screen {

enum class LibrarySortMode : std::uint8_t {
    Default = 0,        // Running desc -> Recently played desc -> Most played desc -> Name asc
    RecentlyPlayed = 1, // Recently played desc -> Name asc
    MostPlayed = 2,     // Most played desc -> Name asc
    NameAsc = 3,        // Name (A to Z) asc
};

inline LibrarySortMode parseLibrarySortMode(std::string_view token) noexcept {
    if (token == "recentlyPlayed" || token == "recent") { return LibrarySortMode::RecentlyPlayed; }
    if (token == "mostPlayed" || token == "playtime") { return LibrarySortMode::MostPlayed; }
    if (token == "name" || token == "nameAsc") { return LibrarySortMode::NameAsc; }
    return LibrarySortMode::Default;
}

struct LibraryItemKey {
    std::string id = {};
    std::string name = {};
    std::string sortTitle = {};
    std::string kind = {};
    std::string category = {};
    std::string source = {};
    bool installed = true;
    bool running = false;
    bool favorite = false;
    bool hidden = false;
    bool hasCustomSettings = false;
    std::int64_t lastPlayed = 0;
    int playtimeMinutes = 0;
    std::uint64_t sizeOnDiskBytes = 0;
};

inline bool isWidescreenLauncherItem(const LibraryItemKey& item) noexcept {
    if (item.id == "desktop" || item.kind == "desktop" || item.category == "desktop") {
        return true;
    }
    if (item.category == "launcher" || item.kind == "steamBigPicture" ||
        item.kind == "bigPicture" || item.kind == "playnite" || item.kind == "library") {
        return true;
    }
    return false;
}

inline std::string asciiLower(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char c : input) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

inline std::string effectiveSortTitleLower(const LibraryItemKey& item) {
    return asciiLower(item.sortTitle.empty() ? item.name : item.sortTitle);
}

// Deterministic D-104 default comparator:
//   Running desc -> Recently played desc -> Most played desc -> Name (A to Z) asc -> id asc
inline bool compareLibraryItems(const LibraryItemKey& a, const LibraryItemKey& b,
                                LibrarySortMode mode = LibrarySortMode::Default) {
    const auto nameLess = [&]() {
        const std::string sa = effectiveSortTitleLower(a);
        const std::string sb = effectiveSortTitleLower(b);
        if (sa != sb) { return sa < sb; }
        return a.id < b.id;
    };

    if (mode == LibrarySortMode::NameAsc) { return nameLess(); }
    if (mode == LibrarySortMode::RecentlyPlayed) {
        if (a.lastPlayed != b.lastPlayed) { return a.lastPlayed > b.lastPlayed; }
        return nameLess();
    }
    if (mode == LibrarySortMode::MostPlayed) {
        if (a.playtimeMinutes != b.playtimeMinutes) {
            return a.playtimeMinutes > b.playtimeMinutes;
        }
        return nameLess();
    }

    // Default D-104 order: Running desc -> Recently played desc -> Most played desc -> Name asc
    if (a.running != b.running) { return a.running && !b.running; }
    if (a.lastPlayed != b.lastPlayed) { return a.lastPlayed > b.lastPlayed; }
    if (a.playtimeMinutes != b.playtimeMinutes) { return a.playtimeMinutes > b.playtimeMinutes; }
    return nameLess();
}

// Deterministic ordering for the pinned 16:9 widescreen launcher row:
// Desktop always pinned first, then running launchers, then alphabetical.
inline bool compareLauncherItems(const LibraryItemKey& a, const LibraryItemKey& b) {
    const bool aDesk = (a.id == "desktop" || a.kind == "desktop" || a.category == "desktop");
    const bool bDesk = (b.id == "desktop" || b.kind == "desktop" || b.category == "desktop");
    if (aDesk != bDesk) { return aDesk && !bDesk; }
    if (a.running != b.running) { return a.running && !b.running; }
    return compareLibraryItems(a, b, LibrarySortMode::NameAsc);
}

inline bool matchesLibraryFilter(const LibraryItemKey& item, std::string_view query,
                                 std::string_view filterToken) {
    if (item.hidden) { return false; }

    if (!filterToken.empty() && filterToken != "all") {
        if (filterToken == "favorites") {
            if (!item.favorite) { return false; }
        } else if (filterToken == "installed") {
            if (!item.installed) { return false; }
        } else if (filterToken == "running") {
            if (!item.running) { return false; }
        } else if (filterToken == "custom") {
            if (!item.hasCustomSettings) { return false; }
        } else if (filterToken.rfind("source:", 0) == 0) {
            const std::string_view want = filterToken.substr(7);
            if (asciiLower(item.source) != asciiLower(want)) { return false; }
        }
    }

    if (!query.empty()) {
        const std::string q = asciiLower(query);
        const std::string nameL = asciiLower(item.name);
        const std::string sortL = asciiLower(item.sortTitle);
        const std::string sourceL = asciiLower(item.source);
        if (nameL.find(q) == std::string::npos && sortL.find(q) == std::string::npos &&
            sourceL.find(q) == std::string::npos) {
            return false;
        }
    }
    return true;
}

// Deterministic 1-2 uppercase letter monogram for the typographic fallback card
// when an app has no cached artwork.
inline std::string fallbackMonogram(std::string_view title) {
    std::string out;
    bool takeNext = true;
    for (const char ch : title) {
        const auto uc = static_cast<unsigned char>(ch);
        if (std::isalnum(uc) != 0) {
            if (takeNext) {
                out.push_back(static_cast<char>(std::toupper(uc)));
                if (out.size() == 2U) { break; }
                takeNext = false;
            }
        } else {
            takeNext = true;
        }
    }
    if (out.empty()) { return "G"; }
    return out;
}

// Validates that raw image bytes begin with PNG, JPEG, or WebP magic bytes
// (D-104 artwork safety: never pass unverified/HTML/empty bytes to decoders).
inline bool hasValidArtworkMagicBytes(const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size < 12U) { return false; }
    // PNG: 89 50 4E 47 0D 0A 1A 0A
    if (data[0] == 0x89U && data[1] == 0x50U && data[2] == 0x4EU && data[3] == 0x47U &&
        data[4] == 0x0DU && data[5] == 0x0AU && data[6] == 0x1AU && data[7] == 0x0AU) {
        return true;
    }
    // JPEG: FF D8 FF
    if (data[0] == 0xFFU && data[1] == 0xD8U && data[2] == 0xFFU) { return true; }
    // WebP: "RIFF" .... "WEBP"
    if (data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F' && data[8] == 'W' &&
        data[9] == 'E' && data[10] == 'B' && data[11] == 'P') {
        return true;
    }
    return false;
}

} // namespace dish::screen
