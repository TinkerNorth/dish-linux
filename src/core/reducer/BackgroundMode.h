// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What closing the window means when Dish is allowed to keep running, whether
// the user has to be told, whether --background may start hidden, and the
// 96-byte UTF-8 cap for org.freedesktop.portal.Background::SetStatus.
// Pure: the shell performs, this decides.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace dish::reducer {

inline constexpr std::size_t kBackgroundStatusMaxUtf8Bytes = 96;

enum class WindowCloseAction : std::uint8_t { Quit, HideToBackground };

// Hiding with no tray host strands a running process behind no window and no
// menu, so the preference alone never decides.
inline WindowCloseAction decideWindowCloseAction(bool backgroundEnabled, bool trayAvailable) {
    if (backgroundEnabled && trayAvailable) { return WindowCloseAction::HideToBackground; }
    return WindowCloseAction::Quit;
}

// A window that vanishes without a word reads as a crash.
inline bool shouldAnnounceBackground(WindowCloseAction action, bool alreadyAnnounced) {
    return action == WindowCloseAction::HideToBackground && !alreadyAnnounced;
}

// Launching hidden via --background is only safe when the user allows
// background running AND a tray host is present to restore the window.
inline bool shouldStartHidden(bool backgroundFlag, bool backgroundEnabled,
                              bool trayAvailable) noexcept {
    return backgroundFlag && backgroundEnabled && trayAvailable;
}

// Truncates UTF-8 text to at most maxBytes bytes without splitting a multi-byte
// code point (org.freedesktop.portal.Background::SetStatus caps at 96 bytes).
inline std::string truncateUtf8Bytes(std::string_view input,
                                     std::size_t maxBytes = kBackgroundStatusMaxUtf8Bytes) {
    if (input.size() <= maxBytes) { return std::string(input); }
    if (maxBytes == 0) { return {}; }
    std::size_t len = maxBytes;
    while (len > 0 && (static_cast<unsigned char>(input[len]) & 0xC0u) == 0x80u) { --len; }
    return std::string(input.substr(0, len));
}

} // namespace dish::reducer
