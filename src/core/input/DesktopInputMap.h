// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Qt-free keyboard mapping between Qt::Key numeric constants / Linux evdev
// keycodes and:
//   - USB HID Usage Page 0x07 (Satellite Protocol 7 MSG_KEYBOARD 0x0019)
//   - Win32 Virtual-Key codes (Moonlight/GameStream ENet 0x00000003/0x00000004)
// Also defines standard Special Keys chords for Desktop Mode.

#pragma once

#include "core/model/Protocol.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace dish::input {

// Moonlight ENet keyboard modifier bits (clean-room Wolf control.hpp).
inline constexpr std::uint8_t kMoonlightModShift = 0x01;
inline constexpr std::uint8_t kMoonlightModCtrl = 0x02;
inline constexpr std::uint8_t kMoonlightModAlt = 0x04;
inline constexpr std::uint8_t kMoonlightModMeta = 0x08;

struct MappedDesktopKey {
    std::uint16_t hidUsage = 0; // USB HID Usage Page 0x07 (0x04..0xE7), 0 = unmapped
    std::uint16_t winVk = 0;    // Win32 VK_* code (for Moonlight ENet), 0 = unmapped
};

// Maps a Qt::Key integer (and optional Linux native evdev scan code; pass 0 if
// unknown) to USB HID Usage Page 0x07 + Win32 Virtual-Key.
inline constexpr MappedDesktopKey mapQtKeyToDesktopKey(int qtKey,
                                                       std::uint32_t nativeScanCode = 0) noexcept {
    (void)nativeScanCode;
    // Letters A..Z (Qt::Key_A = 0x41 .. Qt::Key_Z = 0x5A)
    if (qtKey >= 0x41 && qtKey <= 0x5A) {
        const auto off = static_cast<std::uint16_t>(qtKey - 0x41);
        return {static_cast<std::uint16_t>(0x04U + off), static_cast<std::uint16_t>(0x41U + off)};
    }
    // Top-row digits 1..9 (Qt::Key_1 = 0x31 .. Qt::Key_9 = 0x39) and 0 (0x30)
    if (qtKey >= 0x31 && qtKey <= 0x39) {
        const auto off = static_cast<std::uint16_t>(qtKey - 0x31);
        return {static_cast<std::uint16_t>(0x1EU + off), static_cast<std::uint16_t>(0x31U + off)};
    }
    if (qtKey == 0x30) { return {0x27U, 0x30U}; }

    // Function keys F1..F12 (Qt::Key_F1 = 0x01000030 .. Qt::Key_F12 = 0x0100003B)
    if (qtKey >= 0x01000030 && qtKey <= 0x0100003B) {
        const auto off = static_cast<std::uint16_t>(qtKey - 0x01000030);
        return {static_cast<std::uint16_t>(0x3AU + off), static_cast<std::uint16_t>(0x70U + off)};
    }

    switch (qtKey) {
    case 0x01000000:
        return {0x29U, 0x1BU}; // Escape
    case 0x01000001:           // Tab
    case 0x01000002:           // Backtab
        return {0x2BU, 0x09U};
    case 0x01000003:
        return {0x2AU, 0x08U}; // Backspace
    case 0x01000004:
        return {0x28U, 0x0DU}; // Return
    case 0x01000005:
        return {0x58U, 0x0DU}; // Enter (numpad)
    case 0x01000006:
        return {0x49U, 0x2DU}; // Insert
    case 0x01000007:
        return {0x4CU, 0x2EU}; // Delete
    case 0x01000008:
        return {0x48U, 0x13U}; // Pause
    case 0x01000009:
        return {0x46U, 0x2CU}; // Print Screen
    case 0x01000010:
        return {0x4AU, 0x24U}; // Home
    case 0x01000011:
        return {0x4DU, 0x23U}; // End
    case 0x01000012:
        return {0x50U, 0x25U}; // Left
    case 0x01000013:
        return {0x52U, 0x26U}; // Up
    case 0x01000014:
        return {0x4FU, 0x27U}; // Right
    case 0x01000015:
        return {0x51U, 0x28U}; // Down
    case 0x01000016:
        return {0x4BU, 0x21U}; // PageUp
    case 0x01000017:
        return {0x4EU, 0x22U}; // PageDown
    case 0x01000020:
        return {0xE1U, 0xA0U}; // Shift (LShift)
    case 0x01000021:
        return {0xE0U, 0xA2U}; // Control (LCtrl)
    case 0x01000022:
        return {0xE3U, 0x5BU}; // Meta (LWin)
    case 0x01000023:
        return {0xE2U, 0xA4U}; // Alt (LAlt)
    case 0x01000024:
        return {0x39U, 0x14U}; // CapsLock
    case 0x01000025:
        return {0x53U, 0x90U}; // NumLock
    case 0x01000026:
        return {0x47U, 0x91U}; // ScrollLock
    case 0x01000053:
        return {0xE3U, 0x5BU}; // Super_L
    case 0x01000054:
        return {0xE7U, 0x5CU}; // Super_R
    case 0x01000055:
        return {0x65U, 0x5DU}; // Menu / Application
    case 0x01001103:
        return {0xE6U, 0xA5U}; // AltGr (RAlt)
    case 0x20:
        return {0x2CU, 0x20U}; // Space
    case 0x2D:
    case 0x5F:
        return {0x2DU, 0xBDU}; // Minus / Underscore
    case 0x3D:
    case 0x2B:
        return {0x2EU, 0xBBU}; // Equal / Plus
    case 0x5B:
    case 0x7B:
        return {0x2FU, 0xDBU}; // Left bracket / Left brace
    case 0x5D:
    case 0x7D:
        return {0x30U, 0xDDU}; // Right bracket / Right brace
    case 0x5C:
    case 0x7C:
        return {0x31U, 0xDCU}; // Backslash / Pipe
    case 0x3B:
    case 0x3A:
        return {0x33U, 0xBAU}; // Semicolon / Colon
    case 0x27:
    case 0x22:
        return {0x34U, 0xDEU}; // Apostrophe / Double quote
    case 0x60:
    case 0x7E:
        return {0x35U, 0xC0U}; // Grave / Tilde
    case 0x2C:
    case 0x3C:
        return {0x36U, 0xBCU}; // Comma / Less-than
    case 0x2E:
    case 0x3E:
        return {0x37U, 0xBEU}; // Period / Greater-than
    case 0x2F:
    case 0x3F:
        return {0x38U, 0xBFU}; // Slash / Question mark
    // Shifted digit symbols fall back to top-row digit HID/VK codes.
    case 0x21:
        return {0x1EU, 0x31U}; // !
    case 0x40:
        return {0x1FU, 0x32U}; // @
    case 0x23:
        return {0x20U, 0x33U}; // #
    case 0x24:
        return {0x21U, 0x34U}; // $
    case 0x25:
        return {0x22U, 0x35U}; // %
    case 0x5E:
        return {0x23U, 0x36U}; // ^
    case 0x26:
        return {0x24U, 0x37U}; // &
    case 0x2A:
        return {0x25U, 0x38U}; // *
    case 0x28:
        return {0x26U, 0x39U}; // (
    case 0x29:
        return {0x27U, 0x30U}; // )
    default:
        return {};
    }
}

// Converts Qt::KeyboardModifiers bitmask (Shift=0x02000000, Ctrl=0x04000000,
// Alt=0x08000000, Meta=0x10000000) into USB HID modifier byte.
inline constexpr std::uint8_t qtModifiersToHid(std::uint32_t qtMods) noexcept {
    std::uint8_t out = 0;
    if ((qtMods & 0x04000000U) != 0U) { out |= proto::kHidModLCtrl; }
    if ((qtMods & 0x02000000U) != 0U) { out |= proto::kHidModLShift; }
    if ((qtMods & 0x08000000U) != 0U) { out |= proto::kHidModLAlt; }
    if ((qtMods & 0x10000000U) != 0U) { out |= proto::kHidModLMeta; }
    return out;
}

inline constexpr std::uint8_t hidModifiersToMoonlight(std::uint8_t hidMods) noexcept {
    const unsigned mods = hidMods;
    std::uint8_t out = 0;
    if ((mods & (static_cast<unsigned>(proto::kHidModLShift) |
                 static_cast<unsigned>(proto::kHidModRShift))) != 0U) {
        out |= kMoonlightModShift;
    }
    if ((mods & (static_cast<unsigned>(proto::kHidModLCtrl) |
                 static_cast<unsigned>(proto::kHidModRCtrl))) != 0U) {
        out |= kMoonlightModCtrl;
    }
    if ((mods & (static_cast<unsigned>(proto::kHidModLAlt) |
                 static_cast<unsigned>(proto::kHidModRAlt))) != 0U) {
        out |= kMoonlightModAlt;
    }
    if ((mods & (static_cast<unsigned>(proto::kHidModLMeta) |
                 static_cast<unsigned>(proto::kHidModRMeta))) != 0U) {
        out |= kMoonlightModMeta;
    }
    return out;
}

struct SpecialKeyChord {
    std::string_view id;
    std::uint8_t hidModifiers = 0;
    std::uint16_t hidUsage = 0;
    std::uint16_t winVk = 0;
};

inline constexpr std::array<SpecialKeyChord, 8> kSpecialKeyChords{{
    {"altTab", proto::kHidModLAlt, 0x2BU, 0x09U},
    {"win", 0, 0xE3U, 0x5BU},
    {"ctrlAltDel", proto::kHidModLCtrl | proto::kHidModLAlt, 0x4CU, 0x2EU},
    {"altF4", proto::kHidModLAlt, 0x3DU, 0x73U},
    {"ctrlShiftEsc", proto::kHidModLCtrl | proto::kHidModLShift, 0x29U, 0x1BU},
    {"f11", 0, 0x44U, 0x7AU},
    {"esc", 0, 0x29U, 0x1BU},
    {"printScreen", 0, 0x46U, 0x2CU},
}};

inline constexpr const SpecialKeyChord* findSpecialKeyChord(std::string_view id) noexcept {
    for (const auto& c : kSpecialKeyChords) {
        if (c.id == id) { return &c; }
    }
    return nullptr;
}

} // namespace dish::input
