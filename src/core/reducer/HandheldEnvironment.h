// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free SteamOS / Gamescope / Gaming Handheld environment detector
// (D-100). Evaluates environment signals, CLI flags, built-in handheld
// hardware, and user layout override ("auto" | "desktop" | "handheld").

#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace dish::reducer {

enum class UiLayoutPreference : std::uint8_t {
    Auto = 0,
    Desktop = 1,
    Handheld = 2,
};

inline constexpr std::string_view uiLayoutPreferenceToken(UiLayoutPreference pref) noexcept {
    switch (pref) {
    case UiLayoutPreference::Desktop:
        return "desktop";
    case UiLayoutPreference::Handheld:
        return "handheld";
    case UiLayoutPreference::Auto:
    default:
        return "auto";
    }
}

inline UiLayoutPreference parseUiLayoutPreference(std::string_view token) noexcept {
    if (token == "desktop") { return UiLayoutPreference::Desktop; }
    if (token == "handheld") { return UiLayoutPreference::Handheld; }
    return UiLayoutPreference::Auto;
}

struct HandheldSignals {
    bool cliHandheldFlag = false;       // --handheld or --gamescope
    bool steamGamepadUi = false;        // STEAM_GAMEPADUI=1
    bool steamTenfoot = false;          // SteamTenfoot=1
    bool steamDeckEnv = false;          // STEAM_DECK=1
    bool gamescopeWayland = false;      // GAMESCOPE_WAYLAND_DISPLAY non-empty
    bool gamescopeDesktop = false;      // XDG_CURRENT_DESKTOP contains gamescope
    bool builtInHandheldPad = false;    // HostBuiltInPad matched (Deck/Ally/Legion/Claw)
    bool compactPrimaryDisplay = false; // Logical height <= 900 px
};

struct HandheldVerdict {
    bool handheldMode = false;
    bool insideGamescope = false;
    bool disableCloseToTray = false;
    bool singleWindowPlay = false;
    bool autoBindBuiltInPad = false;
};

inline bool envIsTruthy(const char* name) noexcept {
    const char* v = std::getenv(name);
    if (v == nullptr || v[0] == '\0') { return false; }
    return std::strcmp(v, "0") != 0 && std::strcmp(v, "false") != 0 && std::strcmp(v, "FALSE") != 0;
}

inline bool envIsNonEmpty(const char* name) noexcept {
    const char* v = std::getenv(name);
    return v != nullptr && v[0] != '\0';
}

inline bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || needle.size() > haystack.size()) { return false; }
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool ok = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            auto a = static_cast<unsigned char>(haystack[i + j]);
            auto b = static_cast<unsigned char>(needle[j]);
            if (a >= 'A' && a <= 'Z') { a = static_cast<unsigned char>(a + 32U); }
            if (b >= 'A' && b <= 'Z') { b = static_cast<unsigned char>(b + 32U); }
            if (a != b) {
                ok = false;
                break;
            }
        }
        if (ok) { return true; }
    }
    return false;
}

inline HandheldSignals probeProcessHandheldSignals(bool cliHandheldFlag, bool builtInHandheldPad,
                                                   int primaryDisplayHeightPx) noexcept {
    HandheldSignals s;
    s.cliHandheldFlag = cliHandheldFlag;
    s.steamGamepadUi = envIsTruthy("STEAM_GAMEPADUI");
    s.steamTenfoot = envIsTruthy("SteamTenfoot");
    s.steamDeckEnv = envIsTruthy("STEAM_DECK");
    s.gamescopeWayland = envIsNonEmpty("GAMESCOPE_WAYLAND_DISPLAY");
    const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
    s.gamescopeDesktop = desktop != nullptr && containsCaseInsensitive(desktop, "gamescope");
    s.builtInHandheldPad = builtInHandheldPad;
    s.compactPrimaryDisplay = primaryDisplayHeightPx > 0 && primaryDisplayHeightPx <= 900;
    return s;
}

inline constexpr HandheldVerdict evaluateHandheldMode(UiLayoutPreference pref,
                                                      const HandheldSignals& s) noexcept {
    HandheldVerdict v;
    v.insideGamescope =
        s.steamGamepadUi || s.steamTenfoot || s.gamescopeWayland || s.gamescopeDesktop;

    // LH-XPLAT-04 / DIV-LIN-08: Strictly Gamescope or explicit --handheld CLI flag.
    // Never auto-flip docked Steam Decks (STEAM_DECK=1) or fractionally-scaled 1080p
    // desktop displays (<= 900 logical px) into Handheld Mode!
    const bool autoHandheld = s.cliHandheldFlag || v.insideGamescope;

    switch (pref) {
    case UiLayoutPreference::Handheld:
        v.handheldMode = true;
        break;
    case UiLayoutPreference::Desktop:
        // Inside Gamescope Gaming Mode, single-window fullscreen is still mandatory
        // even if the user asked for Desktop layout chrome.
        v.handheldMode = false;
        break;
    case UiLayoutPreference::Auto:
    default:
        v.handheldMode = autoHandheld;
        break;
    }

    v.singleWindowPlay = v.insideGamescope || v.handheldMode;
    v.disableCloseToTray = v.insideGamescope || v.handheldMode;
    v.autoBindBuiltInPad = v.handheldMode || v.insideGamescope;
    return v;
}

} // namespace dish::reducer
