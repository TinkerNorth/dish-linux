// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Util/LocalizedCopy.h"

#include <atomic>

namespace dish::util {

namespace {

std::atomic<CopyResolver> g_resolver{nullptr};

QString fallbackPlural(const QString& singular, const QString& plural, int count) {
    return (count == 1 ? singular : plural).arg(count);
}

QString fallbackDesktopCopy(CopyKey key, const QString& arg1, int count) {
    switch (key) {
    case CopyKey::DiscoveryBroadcast:
        return QStringLiteral("UDP broadcast");
    case CopyKey::DiscoveryMdns:
        return QStringLiteral("mDNS");
    case CopyKey::DiscoveryBoth:
        return QStringLiteral("mDNS + broadcast");
    case CopyKey::LightbarOff:
        return QStringLiteral("Off");
    case CopyKey::LightbarFollowGame:
        return QStringLiteral("Follow game");
    case CopyKey::ThemeLight:
        return QStringLiteral("Light");
    case CopyKey::ThemeDark:
        return QStringLiteral("Dark");
    case CopyKey::ThemeSystem:
        return QStringLiteral("System");
    case CopyKey::MprisIdentity:
        return QStringLiteral("Dish");
    case CopyKey::MprisPcSound:
        return QStringLiteral("PC sound");
    case CopyKey::ShowDish:
        return QStringLiteral("Show Dish");
    case CopyKey::TrayIdle:
        return QStringLiteral("Idle");
    case CopyKey::TrayQuit:
        return QStringLiteral("Quit");
    case CopyKey::TrayPcsNeedAttention:
        return fallbackPlural(QStringLiteral("%1 PC needs attention"),
                              QStringLiteral("%1 PCs need attention"), count);
    case CopyKey::TraySoundOn:
        return QStringLiteral("Sound on %1").arg(arg1);
    case CopyKey::TrayPcsOnline:
        return fallbackPlural(QStringLiteral("%1 PC online"), QStringLiteral("%1 PCs online"),
                              count);
    case CopyKey::TrayStreamingStatus:
        return fallbackPlural(QStringLiteral("Streaming · %1 controller"),
                              QStringLiteral("Streaming · %1 controllers"), count);
    case CopyKey::TrayStreamingTooltip:
        return fallbackPlural(QStringLiteral("Streaming %1 controller"),
                              QStringLiteral("Streaming %1 controllers"), count);
    case CopyKey::TrayStopSound:
        return QStringLiteral("Stop playing the sound");
    case CopyKey::TrayUnmuteMic:
        return QStringLiteral("Unmute microphone");
    case CopyKey::TrayMuteMic:
        return QStringLiteral("Mute microphone");
    case CopyKey::TrayStopStreaming:
        return QStringLiteral("Stop streaming");
    case CopyKey::TrayScanning:
        return QStringLiteral("Scanning…");
    case CopyKey::TrayScanAgain:
        return QStringLiteral("Scan again");
    case CopyKey::TrayDiagnostics:
        return QStringLiteral("Diagnostics");
    case CopyKey::TraySettings:
        return QStringLiteral("Settings");
    default:
        return {};
    }
}

QString fallbackAppCopy(CopyKey key, const QString& arg1) {
    switch (key) {
    case CopyKey::SteamShortcutNoProfile:
        return QStringLiteral("No local Steam profile was found.");
    case CopyKey::SteamShortcutUpdated:
        return QStringLiteral(
            "Dish shortcut updated. Restart Steam to see changes in Gaming Mode.");
    case CopyKey::SteamShortcutAdded:
        return QStringLiteral("Dish added to Steam. Restart Steam to launch it from Gaming Mode.");
    case CopyKey::SteamShortcutWriteFailed:
        return QStringLiteral("Couldn’t write to Steam’s shortcuts file.");
    case CopyKey::SteamShortcutFlatpakBlocked:
        return QStringLiteral("Flatpak sandbox blocked Steam access. Run: flatpak override --user "
                              "--filesystem=xdg-data/Steam:rw com.tinkernorth.Dish");
    case CopyKey::MoonlightSessionEnded:
        return QStringLiteral("The Moonlight session ended.");
    case CopyKey::ConnectionNoLongerSaved:
        return QStringLiteral("That connection is no longer saved.");
    case CopyKey::GenericController:
        return QStringLiteral("Controller");
    case CopyKey::SatelliteRejectedController:
        return QStringLiteral("The satellite wouldn’t accept that controller. Binding undone.");
    case CopyKey::MoonlightAppAlreadyRunning:
        return QStringLiteral(
            "That PC is already running an app. Stop it on the PC, then try again.");
    case CopyKey::UsbSwitchToDirectFailed:
        return QStringLiteral("Couldn’t switch %1 to Direct mode. Keeping it on Standard.")
            .arg(arg1);
    case CopyKey::UsbNeedsReplug:
        return QStringLiteral("%1 needs to be unplugged and reconnected.").arg(arg1);
    case CopyKey::UsbStayedOnDirect:
        return QStringLiteral("%1 stayed on Direct mode.").arg(arg1);
    case CopyKey::UsbRestoreToStandardFailed:
        return QStringLiteral("Couldn’t return %1 to Standard mode.").arg(arg1);
    case CopyKey::SteamDeckControls:
        return QStringLiteral("This Steam Deck's controls");
    case CopyKey::BuiltInControls:
        return QStringLiteral("Built-in controls");
    case CopyKey::EmulateAuto:
        return QStringLiteral("Auto");
    case CopyKey::EmulatePlayStation:
        return QStringLiteral("PlayStation");
    case CopyKey::EmulateNintendo:
        return QStringLiteral("Nintendo");
    case CopyKey::EmulateXbox:
        return QStringLiteral("Xbox");
    case CopyKey::ControllerDisconnectedUnbound:
        return QStringLiteral("Controller disconnected. Its binding was removed.");
    case CopyKey::ControllerDisconnectedUnboundFrom:
        return QStringLiteral("Controller disconnected. Unbound from %1.").arg(arg1);
    case CopyKey::EnterAddressOrHostname:
        return QStringLiteral("Enter an address or hostname.");
    case CopyKey::DuplicateSavedAddress:
        return QStringLiteral("Another saved connection already uses that address.");
    case CopyKey::InstallIdentityRenewed:
        return QStringLiteral(
            "This PC was set up as a new device so it won’t conflict with another PC. "
            "Pair your PCs again.");
    case CopyKey::InstallIdentityResetIncomplete:
        return QStringLiteral(
            "Dish couldn’t finish resetting this PC’s device identity. Restart Dish "
            "before pairing PCs.");
    default:
        return {};
    }
}

QString fallbackNetworkCopy(CopyKey key, const QString& arg1) {
    switch (key) {
    case CopyKey::ServerUnreachableShort:
        return QStringLiteral("Server unreachable");
    case CopyKey::WifiServerUnreachable:
        return QStringLiteral("Server unreachable. Check it's powered on and on the same Wi-Fi.");
    case CopyKey::WifiConnectionRefused:
        return QStringLiteral(
            "That machine is reachable, but no satellite is listening on it. Start "
            "Satellite there, then try again.");
    case CopyKey::WifiTimedOut:
        return QStringLiteral(
            "The satellite stopped responding. It may have gone to sleep or left the network.");
    case CopyKey::WifiTlsFailed:
        return QStringLiteral("Could not set up a secure connection to the satellite.");
    case CopyKey::WifiLinkFailed:
        return QStringLiteral(
            "The satellite accepted, but the controller link would not open. Try again.");
    case CopyKey::WifiIpv6Unsupported:
        return QStringLiteral(
            "This satellite's address is IPv6, and a satellite can only be reached over IPv4.");
    case CopyKey::WifiRePairNeeded:
        return QStringLiteral("This satellite no longer recognizes this device. Re-pair needed.");
    case CopyKey::WifiProtocolMismatch:
        return QStringLiteral("This app and the satellite speak different protocol versions.");
    case CopyKey::WifiUpdateDish:
        return QStringLiteral(
            "This satellite needs a newer version of Dish. Update the app and retry.");
    case CopyKey::WifiUpdateSatellite:
        return QStringLiteral(
            "This satellite is too old for this version of Dish. Update the satellite.");
    case CopyKey::WifiIdentityChanged:
        return QStringLiteral(
            "This satellite's security identity changed. If it was reinstalled, forget it here "
            "and pair again.");
    case CopyKey::WifiWrongPin:
        return QStringLiteral(
            "That PIN wasn't accepted. Check the code on the satellite and try again.");
    case CopyKey::WifiPairPending:
        return QStringLiteral("The satellite hasn't confirmed pairing yet. Try again in a moment.");
    case CopyKey::WifiReverseDeclined:
        return QStringLiteral("The satellite declined this device. Pairing was not approved.");
    case CopyKey::WifiReverseTimedOut:
        return QStringLiteral("Timed out waiting for approval on the satellite. Try again.");
    case CopyKey::WifiReverseWindowClosed:
        return QStringLiteral("Open Pair a device on the PC first, or enter the PC's PIN.");
    case CopyKey::WifiReverseRateLimitedSec:
        return QStringLiteral("Too many pairing requests. Wait %1 s, then try again.").arg(arg1);
    case CopyKey::WifiReverseRateLimitedGeneric:
        return QStringLiteral("Too many pairing requests. Wait a moment, then try again.");
    case CopyKey::WifiRefuseNonLocal:
        return QStringLiteral("Refusing to connect to a non-local address (%1).").arg(arg1);
    case CopyKey::WifiHostIpv6Only:
        return QStringLiteral(
                   "%1 resolved only to IPv6, and a satellite can only be reached over IPv4.")
            .arg(arg1);
    case CopyKey::WifiHostUnresolved:
        return QStringLiteral("Could not resolve %1. Check the hostname and your network.")
            .arg(arg1);
    case CopyKey::WifiDuplicatePinConflict:
        return QStringLiteral(
            "Another saved PC already uses a different security certificate at that address.");
    case CopyKey::WifiTooManyPinAttemptsSec:
        return QStringLiteral("Too many pairing attempts. Generate a new code on the PC in %1 s.")
            .arg(arg1);
    case CopyKey::WifiTooManyPinAttemptsGeneric:
        return QStringLiteral("Too many pairing attempts. Generate a new code on the PC.");
    case CopyKey::WifiKickedDisconnected:
        return QStringLiteral("Disconnected on %1.").arg(arg1);
    default:
        return {};
    }
}

} // namespace

void setCopyResolver(CopyResolver resolver) noexcept {
    g_resolver.store(resolver, std::memory_order_release);
}

QString localizedCopy(CopyKey key, const QString& arg1, const QString& arg2, int count) {
    if (const auto fn = g_resolver.load(std::memory_order_acquire); fn != nullptr) {
        return fn(key, arg1, arg2, count);
    }
    if (const QString desktop = fallbackDesktopCopy(key, arg1, count); !desktop.isEmpty()) {
        return desktop;
    }
    if (const QString app = fallbackAppCopy(key, arg1); !app.isEmpty()) { return app; }
    return fallbackNetworkCopy(key, arg1);
}

} // namespace dish::util
