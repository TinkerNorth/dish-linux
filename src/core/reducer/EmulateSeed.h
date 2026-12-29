// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which offered virtual type is the natural default for a detected physical pad,
// resolved from the catalog's optional per-type `emulates` hints. Pure Qt-free C++20.

#pragma once

#include "core/Bits.h"
#include "core/catalog/CatalogTypes.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

// The catalog's `usb` identities are lowercase zero-padded hex "vid:pid". A 0/0
// identity means SDL could not read the descriptor, so it yields empty.
inline std::string vidPidKey(int vendorId, int productId) {
    if (vendorId == 0 && productId == 0) { return {}; }
    static constexpr char kHex[] = "0123456789abcdef";
    const std::uint32_t vid = bits::asUint32(vendorId) & 0xFFFFU;
    const std::uint32_t pid = bits::asUint32(productId) & 0xFFFFU;
    std::array<char, 9> buf{};
    buf[0] = kHex[(vid >> 12U) & 0xFU];
    buf[1] = kHex[(vid >> 8U) & 0xFU];
    buf[2] = kHex[(vid >> 4U) & 0xFU];
    buf[3] = kHex[vid & 0xFU];
    buf[4] = ':';
    buf[5] = kHex[(pid >> 12U) & 0xFU];
    buf[6] = kHex[(pid >> 8U) & 0xFU];
    buf[7] = kHex[(pid >> 4U) & 0xFU];
    buf[8] = kHex[pid & 0xFU];
    return std::string(buf.data(), buf.size());
}

inline bool emulatesMatches(const catalog::CatalogEmulatesFact& hint, std::string_view sdlTypeSlug,
                            std::string_view vidPid) {
    if (!sdlTypeSlug.empty() && hint.sdlType == sdlTypeSlug) { return true; }
    if (vidPid.empty()) { return false; }
    return std::find(hint.usb.cbegin(), hint.usb.cend(), vidPid) != hint.usb.cend();
}

inline std::optional<int>
seedFromEmulates(const std::vector<catalog::CatalogTypeFact>& offeredTypes,
                 std::string_view sdlTypeSlug, std::string_view vidPid) {
    for (const auto& type : offeredTypes) {
        if (!type.emulates) { continue; }
        if (emulatesMatches(*type.emulates, sdlTypeSlug, vidPid)) { return type.id; }
    }
    return std::nullopt;
}

} // namespace dish::reducer
