// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// 1-click "Add Dish to Steam Gaming Mode" installer (D-100):
// Locates Steam userdata directories, backs up `shortcuts.vdf`, upserts Dish
// with `--handheld` launch options, writes `config/grid/` artwork, and writes
// a Steam Input controller template VDF cleanly and atomically.

#pragma once

#include <QString>

#include <cstdint>

namespace dish::source::system {

enum class SteamShortcutError : std::uint8_t {
    None = 0,
    NoSteamProfile = 1,
    SandboxPermissionRequired = 2,
    WriteFailed = 3,
};

struct SteamShortcutInstallResult {
    bool ok = false;
    bool alreadyPresent = false;
    int profilesUpdated = 0;
    SteamShortcutError error = SteamShortcutError::None;
    QString detail;
};

// Pure helper (DESK-EDGE-24): inside Flatpak, missing Steam userdata access
// reports SandboxPermissionRequired rather than claiming Steam is absent.
constexpr SteamShortcutError classifySteamShortcutMissingError(bool runningInFlatpak) noexcept {
    return runningInFlatpak ? SteamShortcutError::SandboxPermissionRequired
                            : SteamShortcutError::NoSteamProfile;
}

// Returns true when at least one local Steam userdata directory exists on disk.
bool isSteamInstalledLocally();

// Installs or updates the non-Steam Dish shortcut across all discovered Steam
// user profiles under ~/.local/share/Steam, ~/.steam/steam, and Flatpak Steam.
// Pass `steamRootOverride` in unit tests to target a temporary directory.
SteamShortcutInstallResult installDishSteamShortcut(const QString& steamRootOverride = QString(),
                                                    const QString& executableOverride = QString());

} // namespace dish::source::system
