// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dependency-inverted localized copy key table for non-UI layers (Models,
// Network, source, app). Contains ZERO Qt translation calls; production
// startup installs dish::ui::DesktopShellCopy::resolveCopy at the UI edge
// while unit tests fall back to deterministic English strings.

#pragma once

#include <QString>

#include <cstdint>

namespace dish::util {

enum class CopyKey : std::uint8_t {
    // Models / FeatureSettings / ThemePreferenceStore
    DiscoveryBroadcast,
    DiscoveryMdns,
    DiscoveryBoth,
    LightbarOff,
    LightbarFollowGame,
    ThemeLight,
    ThemeDark,
    ThemeSystem,

    // Desktop shell / MPRIS / Notifier / Tray / Steam shortcut
    MprisIdentity,
    MprisPcSound,
    ShowDish,
    TrayIdle,
    TrayQuit,
    TrayPcsNeedAttention,
    TraySoundOn,
    TrayPcsOnline,
    TrayStreamingStatus,
    TrayStreamingTooltip,
    TrayStopSound,
    TrayUnmuteMic,
    TrayMuteMic,
    TrayStopStreaming,
    TrayScanning,
    TrayScanAgain,
    TrayDiagnostics,
    TraySettings,
    SteamShortcutNoProfile,
    SteamShortcutUpdated,
    SteamShortcutAdded,
    SteamShortcutWriteFailed,
    SteamShortcutFlatpakBlocked,

    // AppModel / MoonlightManager
    MoonlightSessionEnded,
    ConnectionNoLongerSaved,
    GenericController,
    SatelliteRejectedController,
    MoonlightAppAlreadyRunning,
    UsbSwitchToDirectFailed,
    UsbNeedsReplug,
    UsbStayedOnDirect,
    UsbRestoreToStandardFailed,
    SteamDeckControls,
    BuiltInControls,
    EmulateAuto,
    EmulatePlayStation,
    EmulateNintendo,
    EmulateXbox,
    ControllerDisconnectedUnbound,
    ControllerDisconnectedUnboundFrom,
    EnterAddressOrHostname,
    DuplicateSavedAddress,
    InstallIdentityRenewed,
    InstallIdentityResetIncomplete,

    // PairingOutcome / WifiConnectionManager
    ServerUnreachableShort,
    WifiServerUnreachable,
    WifiConnectionRefused,
    WifiTimedOut,
    WifiTlsFailed,
    WifiLinkFailed,
    WifiIpv6Unsupported,
    WifiRePairNeeded,
    WifiProtocolMismatch,
    WifiUpdateDish,
    WifiUpdateSatellite,
    WifiIdentityChanged,
    WifiWrongPin,
    WifiPairPending,
    WifiReverseDeclined,
    WifiReverseTimedOut,
    WifiReverseWindowClosed,
    WifiReverseRateLimitedSec,
    WifiReverseRateLimitedGeneric,
    WifiRefuseNonLocal,
    WifiHostIpv6Only,
    WifiHostUnresolved,
    WifiDuplicatePinConflict,
    WifiTooManyPinAttemptsSec,
    WifiTooManyPinAttemptsGeneric,
    WifiKickedDisconnected,
};

using CopyResolver = QString (*)(CopyKey key, const QString& arg1, const QString& arg2, int count);

void setCopyResolver(CopyResolver resolver) noexcept;

[[nodiscard]] QString localizedCopy(CopyKey key, const QString& arg1 = QString(),
                                    const QString& arg2 = QString(), int count = -1);

} // namespace dish::util
