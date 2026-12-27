// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A pad that is part of the machine Dish runs on (D-100):
//   - Valve Steam Deck Neptune: 28de:1205
//   - ASUS ROG Ally / Ally X:   0b05:1abe, 0b05:1b4c
//   - Lenovo Legion Go / Go S:  17ef:6182, 17ef:6183, 17ef:61eb
//   - MSI Claw:                 0db0:1901
// On Desktop mode the setup wizard prefers external pads ahead of built-in
// controls; in Handheld Mode the built-in pad is auto-selected and auto-bound.

#pragma once

#include <cstddef>
#include <vector>

namespace dish::reducer {

inline constexpr bool isHostBuiltInPad(int vendorId, int productId) noexcept {
    // Valve Steam Deck Neptune
    if (vendorId == 0x28DE && productId == 0x1205) { return true; }
    // ASUS ROG Ally / Ally X
    if (vendorId == 0x0B05 && (productId == 0x1ABE || productId == 0x1B4C)) { return true; }
    // Lenovo Legion Go / Legion Go S
    if (vendorId == 0x17EF && (productId == 0x6182 || productId == 0x6183 || productId == 0x61EB)) {
        return true;
    }
    // MSI Claw
    if (vendorId == 0x0DB0 && productId == 0x1901) { return true; }
    return false;
}

// The pad the setup wizard adopts when nothing seeded it:
//   - Desktop (`preferBuiltIn == false`): first external pad, else first at all, else -1.
//   - Handheld (`preferBuiltIn == true`): first built-in pad, else first at all, else -1.
inline int defaultPadIndex(const std::vector<bool>& hostBuiltIn, bool preferBuiltIn = false) {
    if (preferBuiltIn) {
        for (std::size_t i = 0; i < hostBuiltIn.size(); ++i) {
            if (hostBuiltIn[i]) { return static_cast<int>(i); }
        }
    } else {
        for (std::size_t i = 0; i < hostBuiltIn.size(); ++i) {
            if (!hostBuiltIn[i]) { return static_cast<int>(i); }
        }
    }
    return hostBuiltIn.empty() ? -1 : 0;
}

} // namespace dish::reducer
