// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "UI/DesktopShellCopy.h"

namespace dish::ui {

QString DesktopShellCopy::backgroundAutostartReason() {
    return tr("Start Dish in the background when you sign in so controllers can stream "
              "without opening the window.");
}

QString DesktopShellCopy::backgroundPortalStatus(const reducer::TrayPresentation& p) {
    if (p.activity == reducer::TrayActivity::Streaming) {
        return tr("Streaming · %n controller(s)", "", p.streamingSlots);
    }
    if (!p.soundAlonePcName.empty()) {
        return tr("Sound on %1").arg(QString::fromStdString(p.soundAlonePcName));
    }
    if (p.onlinePcs > 0) { return tr("%n PC(s) online", "", p.onlinePcs); }
    return tr("Running in background");
}

std::pair<QString, QString> DesktopShellCopy::backgroundStillRunningNotice() {
    return {tr("Dish is still running"),
            tr("Controllers keep streaming. Quit from the tray icon.")};
}

QString DesktopShellCopy::resolveDesktopAndTray(util::CopyKey key, const QString& arg1, int count) {
    switch (key) {
    case util::CopyKey::DiscoveryBroadcast:
        return QStringLiteral("UDP broadcast");
    case util::CopyKey::DiscoveryMdns:
        return QStringLiteral("mDNS");
    case util::CopyKey::DiscoveryBoth:
        return QStringLiteral("mDNS + broadcast");
    case util::CopyKey::LightbarOff:
        return tr("Off");
    case util::CopyKey::LightbarFollowGame:
        return tr("Follow game");
    case util::CopyKey::ThemeLight:
        return tr("Light");
    case util::CopyKey::ThemeDark:
        return tr("Dark");
    case util::CopyKey::ThemeSystem:
        return tr("System");
    case util::CopyKey::MprisIdentity:
        return tr("Dish");
    case util::CopyKey::MprisPcSound:
        return tr("PC sound");
    case util::CopyKey::ShowDish:
        return tr("Show Dish");
    case util::CopyKey::TrayIdle:
        return tr("Idle");
    case util::CopyKey::TrayQuit:
        return tr("Quit");
    case util::CopyKey::TrayPcsNeedAttention:
        return tr("%n PC(s) need attention", "", count);
    case util::CopyKey::TraySoundOn:
        return tr("Sound on %1").arg(arg1);
    case util::CopyKey::TrayPcsOnline:
        return tr("%n PC(s) online", "", count);
    case util::CopyKey::TrayStreamingStatus:
        return tr("Streaming · %n controller(s)", "", count);
    case util::CopyKey::TrayStreamingTooltip:
        return tr("Streaming %n controller(s)", "", count);
    case util::CopyKey::TrayStopSound:
        return tr("Stop playing the sound");
    case util::CopyKey::TrayUnmuteMic:
        return tr("Unmute microphone");
    case util::CopyKey::TrayMuteMic:
        return tr("Mute microphone");
    case util::CopyKey::TrayStopStreaming:
        return tr("Stop streaming");
    case util::CopyKey::TrayScanning:
        return tr("Scanning…");
    case util::CopyKey::TrayScanAgain:
        return tr("Scan again");
    case util::CopyKey::TrayDiagnostics:
        return tr("Diagnostics");
    case util::CopyKey::TraySettings:
        return tr("Settings");
    default:
        return {};
    }
}

QString DesktopShellCopy::resolveAppAndSteam(util::CopyKey key, const QString& arg1) {
    switch (key) {
    case util::CopyKey::SteamShortcutNoProfile:
        return tr("No local Steam profile was found.");
    case util::CopyKey::SteamShortcutUpdated:
        return tr("Dish shortcut updated. Restart Steam to see changes in Gaming Mode.");
    case util::CopyKey::SteamShortcutAdded:
        return tr("Dish added to Steam. Restart Steam to launch it from Gaming Mode.");
    case util::CopyKey::SteamShortcutWriteFailed:
        return tr("Couldn’t write to Steam’s shortcuts file.");
    case util::CopyKey::SteamShortcutFlatpakBlocked:
        return tr("Flatpak sandbox blocked Steam access. Run: flatpak override --user "
                  "--filesystem=xdg-data/Steam:rw com.tinkernorth.Dish");
    case util::CopyKey::MoonlightSessionEnded:
        return tr("The Moonlight session ended.");
    case util::CopyKey::ConnectionNoLongerSaved:
        return tr("That connection is no longer saved.");
    case util::CopyKey::GenericController:
        return tr("Controller");
    case util::CopyKey::SatelliteRejectedController:
        return tr("The satellite wouldn’t accept that controller. Binding undone.");
    case util::CopyKey::MoonlightAppAlreadyRunning:
        return tr("That PC is already running an app. Stop it on the PC, then try again.");
    case util::CopyKey::UsbSwitchToDirectFailed:
        return tr("Couldn’t switch %1 to Direct mode. Keeping it on Standard.").arg(arg1);
    case util::CopyKey::UsbNeedsReplug:
        return tr("%1 needs to be unplugged and reconnected.").arg(arg1);
    case util::CopyKey::UsbStayedOnDirect:
        return tr("%1 stayed on Direct mode.").arg(arg1);
    case util::CopyKey::UsbRestoreToStandardFailed:
        return tr("Couldn’t return %1 to Standard mode.").arg(arg1);
    case util::CopyKey::SteamDeckControls:
        return tr("This Steam Deck's controls");
    case util::CopyKey::BuiltInControls:
        return tr("Built-in controls");
    case util::CopyKey::EmulateAuto:
        return tr("Auto");
    case util::CopyKey::EmulatePlayStation:
        return tr("PlayStation");
    case util::CopyKey::EmulateNintendo:
        return tr("Nintendo");
    case util::CopyKey::EmulateXbox:
        return tr("Xbox");
    case util::CopyKey::ControllerDisconnectedUnbound:
        return tr("Controller disconnected. Its binding was removed.");
    case util::CopyKey::ControllerDisconnectedUnboundFrom:
        return tr("Controller disconnected. Unbound from %1.").arg(arg1);
    case util::CopyKey::EnterAddressOrHostname:
        return tr("Enter an address or hostname.");
    case util::CopyKey::DuplicateSavedAddress:
        return tr("Another saved connection already uses that address.");
    case util::CopyKey::InstallIdentityRenewed:
        return tr("This PC was set up as a new device so it won’t conflict with another PC. "
                  "Pair your PCs again.");
    case util::CopyKey::InstallIdentityResetIncomplete:
        return tr("Dish couldn’t finish resetting this PC’s device identity. Restart Dish "
                  "before pairing PCs.");
    default:
        return {};
    }
}

QString DesktopShellCopy::resolveNetwork(util::CopyKey key, const QString& arg1) {
    switch (key) {
    case util::CopyKey::ServerUnreachableShort:
        return tr("Server unreachable");
    case util::CopyKey::WifiServerUnreachable:
        return tr("Server unreachable. Check it's powered on and on the same Wi-Fi.");
    case util::CopyKey::WifiConnectionRefused:
        return tr("That machine is reachable, but no satellite is listening on it. Start "
                  "Satellite there, then try again.");
    case util::CopyKey::WifiTimedOut:
        return tr(
            "The satellite stopped responding. It may have gone to sleep or left the network.");
    case util::CopyKey::WifiTlsFailed:
        return tr("Could not set up a secure connection to the satellite.");
    case util::CopyKey::WifiLinkFailed:
        return tr("The satellite accepted, but the controller link would not open. Try again.");
    case util::CopyKey::WifiIpv6Unsupported:
        return tr(
            "This satellite's address is IPv6, and a satellite can only be reached over IPv4.");
    case util::CopyKey::WifiRePairNeeded:
        return tr("This satellite no longer recognizes this device. Re-pair needed.");
    case util::CopyKey::WifiProtocolMismatch:
        return tr("This app and the satellite speak different protocol versions.");
    case util::CopyKey::WifiUpdateDish:
        return tr("This satellite needs a newer version of Dish. Update the app and retry.");
    case util::CopyKey::WifiUpdateSatellite:
        return tr("This satellite is too old for this version of Dish. Update the satellite.");
    case util::CopyKey::WifiIdentityChanged:
        return tr("This satellite's security identity changed. If it was reinstalled, forget it "
                  "here and pair again.");
    case util::CopyKey::WifiWrongPin:
        return tr("That PIN wasn't accepted. Check the code on the satellite and try again.");
    case util::CopyKey::WifiPairPending:
        return tr("The satellite hasn't confirmed pairing yet. Try again in a moment.");
    case util::CopyKey::WifiReverseDeclined:
        return tr("The satellite declined this device. Pairing was not approved.");
    case util::CopyKey::WifiReverseTimedOut:
        return tr("Timed out waiting for approval on the satellite. Try again.");
    case util::CopyKey::WifiReverseWindowClosed:
        return tr("Open Pair a device on the PC first, or enter the PC's PIN.");
    case util::CopyKey::WifiReverseRateLimitedSec:
        return tr("Too many pairing requests. Wait %1 s, then try again.").arg(arg1);
    case util::CopyKey::WifiReverseRateLimitedGeneric:
        return tr("Too many pairing requests. Wait a moment, then try again.");
    case util::CopyKey::WifiRefuseNonLocal:
        return tr("Refusing to connect to a non-local address (%1).").arg(arg1);
    case util::CopyKey::WifiHostIpv6Only:
        return tr("%1 resolved only to IPv6, and a satellite can only be reached over IPv4.")
            .arg(arg1);
    case util::CopyKey::WifiHostUnresolved:
        return tr("Could not resolve %1. Check the hostname and your network.").arg(arg1);
    case util::CopyKey::WifiDuplicatePinConflict:
        return tr("Another saved PC already uses a different security certificate at that "
                  "address.");
    case util::CopyKey::WifiTooManyPinAttemptsSec:
        return tr("Too many pairing attempts. Generate a new code on the PC in %1 s.").arg(arg1);
    case util::CopyKey::WifiTooManyPinAttemptsGeneric:
        return tr("Too many pairing attempts. Generate a new code on the PC.");
    case util::CopyKey::WifiKickedDisconnected:
        return tr("Disconnected on %1.").arg(arg1);
    default:
        return {};
    }
}

QString DesktopShellCopy::resolveCopy(util::CopyKey key, const QString& arg1,
                                      const QString& /*arg2*/, int count) {
    if (const QString desktop = resolveDesktopAndTray(key, arg1, count); !desktop.isEmpty()) {
        return desktop;
    }
    if (const QString app = resolveAppAndSteam(key, arg1); !app.isEmpty()) { return app; }
    return resolveNetwork(key, arg1);
}

} // namespace dish::ui
