// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free platform policy for Linux native vs Flatpak sandbox tracks
// (D-84.1): separates container-blind udev/settings probes from native host
// behaviour so Flatpak builds never falsely report "Not detected" or silently
// launch /app desktop binaries.

#pragma once

#include <cstdint>

namespace dish::reducer {

enum class UdevRuleStatus : std::uint8_t { FlatpakHostManaged, Installed, NotDetected };

enum class BluetoothSettingsRoute : std::uint8_t { FlatpakManualGuidance, NativeDesktopSettings };

inline bool shouldProbeHostUdevPaths(bool runningInFlatpak) noexcept { return !runningInFlatpak; }

inline UdevRuleStatus resolveUdevRuleStatus(bool runningInFlatpak, bool hostRuleExists) noexcept {
    if (runningInFlatpak) { return UdevRuleStatus::FlatpakHostManaged; }
    return hostRuleExists ? UdevRuleStatus::Installed : UdevRuleStatus::NotDetected;
}

inline BluetoothSettingsRoute resolveBluetoothSettingsRoute(bool runningInFlatpak) noexcept {
    return runningInFlatpak ? BluetoothSettingsRoute::FlatpakManualGuidance
                            : BluetoothSettingsRoute::NativeDesktopSettings;
}

} // namespace dish::reducer
