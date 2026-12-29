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

// Translates a Linux evdev keycode (`KEY_*`, i.e., X11/Wayland
// `QKeyEvent::nativeScanCode() - 8`) directly to USB HID Usage Page 0x07 +
// Win32 Virtual-Key, ensuring layout-independent ISO/DE/FR keys, Numpad,
// F13..F24, and distinct Left/Right modifiers. Returns {0, 0} if unmapped.
inline constexpr MappedDesktopKey mapEvdevKeycodeToDesktopKey(std::uint32_t evdevCode) noexcept {
    switch (evdevCode) {
    case 1U:
        return {0x29U, 0x1BU}; // KEY_ESC
    case 2U:
        return {0x1EU, 0x31U}; // KEY_1
    case 3U:
        return {0x1FU, 0x32U}; // KEY_2
    case 4U:
        return {0x20U, 0x33U}; // KEY_3
    case 5U:
        return {0x21U, 0x34U}; // KEY_4
    case 6U:
        return {0x22U, 0x35U}; // KEY_5
    case 7U:
        return {0x23U, 0x36U}; // KEY_6
    case 8U:
        return {0x24U, 0x37U}; // KEY_7
    case 9U:
        return {0x25U, 0x38U}; // KEY_8
    case 10U:
        return {0x26U, 0x39U}; // KEY_9
    case 11U:
        return {0x27U, 0x30U}; // KEY_0
    case 12U:
        return {0x2DU, 0xBDU}; // KEY_MINUS
    case 13U:
        return {0x2EU, 0xBBU}; // KEY_EQUAL
    case 14U:
        return {0x2AU, 0x08U}; // KEY_BACKSPACE
    case 15U:
        return {0x2BU, 0x09U}; // KEY_TAB
    case 16U:
        return {0x14U, 0x51U}; // KEY_Q
    case 17U:
        return {0x1AU, 0x57U}; // KEY_W
    case 18U:
        return {0x08U, 0x45U}; // KEY_E
    case 19U:
        return {0x15U, 0x52U}; // KEY_R
    case 20U:
        return {0x17U, 0x54U}; // KEY_T
    case 21U:
        return {0x1CU, 0x59U}; // KEY_Y
    case 22U:
        return {0x18U, 0x55U}; // KEY_U
    case 23U:
        return {0x0CU, 0x49U}; // KEY_I
    case 24U:
        return {0x12U, 0x4FU}; // KEY_O
    case 25U:
        return {0x13U, 0x50U}; // KEY_P
    case 26U:
        return {0x2FU, 0xDBU}; // KEY_LEFTBRACE
    case 27U:
        return {0x30U, 0xDDU}; // KEY_RIGHTBRACE
    case 28U:
        return {0x28U, 0x0DU}; // KEY_ENTER
    case 29U:
        return {0xE0U, 0xA2U}; // KEY_LEFTCTRL
    case 30U:
        return {0x04U, 0x41U}; // KEY_A
    case 31U:
        return {0x16U, 0x53U}; // KEY_S
    case 32U:
        return {0x07U, 0x44U}; // KEY_D
    case 33U:
        return {0x09U, 0x46U}; // KEY_F
    case 34U:
        return {0x0AU, 0x47U}; // KEY_G
    case 35U:
        return {0x0BU, 0x48U}; // KEY_H
    case 36U:
        return {0x0DU, 0x4AU}; // KEY_J
    case 37U:
        return {0x0EU, 0x4BU}; // KEY_K
    case 38U:
        return {0x0FU, 0x4CU}; // KEY_L
    case 39U:
        return {0x33U, 0xBAU}; // KEY_SEMICOLON
    case 40U:
        return {0x34U, 0xDEU}; // KEY_APOSTROPHE
    case 41U:
        return {0x35U, 0xC0U}; // KEY_GRAVE
    case 42U:
        return {0xE1U, 0xA0U}; // KEY_LEFTSHIFT
    case 43U:
        return {0x31U, 0xDCU}; // KEY_BACKSLASH
    case 44U:
        return {0x1DU, 0x5AU}; // KEY_Z
    case 45U:
        return {0x1BU, 0x58U}; // KEY_X
    case 46U:
        return {0x06U, 0x43U}; // KEY_C
    case 47U:
        return {0x19U, 0x56U}; // KEY_V
    case 48U:
        return {0x05U, 0x42U}; // KEY_B
    case 49U:
        return {0x11U, 0x4EU}; // KEY_N
    case 50U:
        return {0x10U, 0x4DU}; // KEY_M
    case 51U:
        return {0x36U, 0xBCU}; // KEY_COMMA
    case 52U:
        return {0x37U, 0xBEU}; // KEY_DOT
    case 53U:
        return {0x38U, 0xBFU}; // KEY_SLASH
    case 54U:
        return {0xE5U, 0xA1U}; // KEY_RIGHTSHIFT
    case 55U:
        return {0x55U, 0x6AU}; // KEY_KPASTERISK
    case 56U:
        return {0xE2U, 0xA4U}; // KEY_LEFTALT
    case 57U:
        return {0x2CU, 0x20U}; // KEY_SPACE
    case 58U:
        return {0x39U, 0x14U}; // KEY_CAPSLOCK
    case 59U:
        return {0x3AU, 0x70U}; // KEY_F1
    case 60U:
        return {0x3BU, 0x71U}; // KEY_F2
    case 61U:
        return {0x3CU, 0x72U}; // KEY_F3
    case 62U:
        return {0x3DU, 0x73U}; // KEY_F4
    case 63U:
        return {0x3EU, 0x74U}; // KEY_F5
    case 64U:
        return {0x3FU, 0x75U}; // KEY_F6
    case 65U:
        return {0x40U, 0x76U}; // KEY_F7
    case 66U:
        return {0x41U, 0x77U}; // KEY_F8
    case 67U:
        return {0x42U, 0x78U}; // KEY_F9
    case 68U:
        return {0x43U, 0x79U}; // KEY_F10
    case 69U:
        return {0x53U, 0x90U}; // KEY_NUMLOCK
    case 70U:
        return {0x47U, 0x91U}; // KEY_SCROLLLOCK
    case 71U:
        return {0x5FU, 0x67U}; // KEY_KP7
    case 72U:
        return {0x60U, 0x68U}; // KEY_KP8
    case 73U:
        return {0x61U, 0x69U}; // KEY_KP9
    case 74U:
        return {0x56U, 0x6DU}; // KEY_KPMINUS
    case 75U:
        return {0x5CU, 0x64U}; // KEY_KP4
    case 76U:
        return {0x5DU, 0x65U}; // KEY_KP5
    case 77U:
        return {0x5EU, 0x66U}; // KEY_KP6
    case 78U:
        return {0x57U, 0x6BU}; // KEY_KPPLUS
    case 79U:
        return {0x59U, 0x61U}; // KEY_KP1
    case 80U:
        return {0x5AU, 0x62U}; // KEY_KP2
    case 81U:
        return {0x5BU, 0x63U}; // KEY_KP3
    case 82U:
        return {0x62U, 0x60U}; // KEY_KP0
    case 83U:
        return {0x63U, 0x6EU}; // KEY_KPDOT
    case 86U:
        return {0x64U, 0xE2U}; // KEY_102ND (ISO <>|)
    case 87U:
        return {0x44U, 0x7AU}; // KEY_F11
    case 88U:
        return {0x45U, 0x7BU}; // KEY_F12
    case 96U:
        return {0x58U, 0x0DU}; // KEY_KPENTER
    case 97U:
        return {0xE4U, 0xA3U}; // KEY_RIGHTCTRL
    case 98U:
        return {0x54U, 0x6FU}; // KEY_KPSLASH
    case 99U:
        return {0x46U, 0x2CU}; // KEY_SYSRQ (PrintScreen)
    case 100U:
        return {0xE6U, 0xA5U}; // KEY_RIGHTALT
    case 102U:
        return {0x4AU, 0x24U}; // KEY_HOME
    case 103U:
        return {0x52U, 0x26U}; // KEY_UP
    case 104U:
        return {0x4BU, 0x21U}; // KEY_PAGEUP
    case 105U:
        return {0x50U, 0x25U}; // KEY_LEFT
    case 106U:
        return {0x4FU, 0x27U}; // KEY_RIGHT
    case 107U:
        return {0x4DU, 0x23U}; // KEY_END
    case 108U:
        return {0x51U, 0x28U}; // KEY_DOWN
    case 109U:
        return {0x4EU, 0x22U}; // KEY_PAGEDOWN
    case 110U:
        return {0x49U, 0x2DU}; // KEY_INSERT
    case 111U:
        return {0x4CU, 0x2EU}; // KEY_DELETE
    case 117U:
        return {0x67U, 0x92U}; // KEY_KPEQUAL
    case 119U:
        return {0x48U, 0x13U}; // KEY_PAUSE
    case 125U:
        return {0xE3U, 0x5BU}; // KEY_LEFTMETA
    case 126U:
        return {0xE7U, 0x5CU}; // KEY_RIGHTMETA
    case 127U:
        return {0x65U, 0x5DU}; // KEY_COMPOSE (Menu)
    case 183U:
        return {0x68U, 0x7CU}; // KEY_F13
    case 184U:
        return {0x69U, 0x7DU}; // KEY_F14
    case 185U:
        return {0x6AU, 0x7EU}; // KEY_F15
    case 186U:
        return {0x6BU, 0x7FU}; // KEY_F16
    case 187U:
        return {0x6CU, 0x80U}; // KEY_F17
    case 188U:
        return {0x6DU, 0x81U}; // KEY_F18
    case 189U:
        return {0x6EU, 0x82U}; // KEY_F19
    case 190U:
        return {0x6FU, 0x83U}; // KEY_F20
    case 191U:
        return {0x70U, 0x84U}; // KEY_F21
    case 192U:
        return {0x71U, 0x85U}; // KEY_F22
    case 193U:
        return {0x72U, 0x86U}; // KEY_F23
    case 194U:
        return {0x73U, 0x87U}; // KEY_F24
    default:
        return {};
    }
}

// Maps a Qt::Key integer (and optional Linux native evdev scan code; pass 0 if
// unknown) to USB HID Usage Page 0x07 + Win32 Virtual-Key.
inline constexpr MappedDesktopKey mapQtKeyToDesktopKey(int qtKey,
                                                       std::uint32_t nativeScanCode = 0) noexcept {
    if (nativeScanCode >= 8U) {
        const MappedDesktopKey fromEvdev = mapEvdevKeycodeToDesktopKey(nativeScanCode - 8U);
        if (fromEvdev.hidUsage != 0U) { return fromEvdev; }
    }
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
