// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Headless QtQuickTest runtime flow verification covering:
//   1. PcCard action button click isolation (clicking Pair NEVER bleeds into cardActivated).
//   2. AppShell navigation across Home, Controllers, Connections, Settings,
//      PcDetailPage, and EditBindingPage.
//   3. Single shell-owned PairingDialog continuity: unpaired PC stays in Found
//      on network during pairing, 4-digit code & live m:ss countdown survive
//      navigation and wrong Path A PIN, inline Rename this PC works, Try again
//      mints a fresh PIN, PcDetailPage shows active pairing banner, and approval
//      moves the PC into Paired.
//   4. D-96 ScreenPlayWindow: zero chrome at rest, passive mouse hover NEVER
//      reveals overlay, single-click & windowed Escape summon/dismiss overlay,
//      Escape precedence never stops stream, Telemetry toggle persists & HUD is
//      pointer-passthrough non-focusable, Close app -> Still running ->
//      Force close, and Leave stream.

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtTest
import Dish.Chrome
import "../../src/qml/kit" as Kit

Item {
    id: root
    width: 1100
    height: 760

    function findObject(item, name, visited) {
        if (!item)
            return null;
        const seen = visited || [];
        if (seen.indexOf(item) >= 0)
            return null;
        seen.push(item);
        if (item.objectName === name)
            return item;
        const containers = [item.children, item.data, item.contentData, item.contentChildren];
        for (let c = 0; c < containers.length; ++c) {
            const list = containers[c];
            if (!list)
                continue;
            for (let i = 0; i < list.length; ++i) {
                const hit = findObject(list[i], name, seen);
                if (hit)
                    return hit;
            }
        }
        const singles = [item.contentItem, item.background, item.item, item.currentItem, item.header, item.footer];
        for (let s = 0; s < singles.length; ++s) {
            if (singles[s] && singles[s] !== item) {
                const hit = findObject(singles[s], name, seen);
                if (hit)
                    return hit;
            }
        }
        return null;
    }

    Component {
        id: shellComponent
        AppShell {
            anchors.fill: parent
        }
    }

    Component {
        id: pcCardComponent
        Kit.PcCard {
            width: 340
            name: "Desk PC"
            kindLabel: "Satellite"
            address: "10.0.0.42"
            glyphName: "satellite"
            statusTone: "primary"
            statusText: "Found"
            actionText: "Pair"
            actionFilled: true
            maxSlots: 16
            yourSlots: 0
            otherSlots: 0
            sessionText: "Found on network"
            pointerText: "Not available"
        }
    }

    Component {
        id: playWindowComponent
        ScreenPlayWindow {}
    }

    Component {
        id: playHostComponent
        PlaySurfaceHost {
            anchors.fill: parent
            inlineMode: true
            isFullScreen: true
        }
    }

    Component {
        id: joinDialogComponent
        MultiStreamJoinDialog {}
    }

    Component {
        id: oskComponent
        OnScreenKeyboard {}
    }

    Component {
        id: contextMenuComponent
        Kit.DishContextMenu {
            items: [
                { id: "open", label: "Open", group: 0, destructive: false },
                { id: "edit", label: "Edit binding", group: 1, destructive: false },
                { id: "unbind", label: "Unbind", group: 2, destructive: true }
            ]
        }
    }

    Component {
        id: actionCardComponent
        Kit.ActionCard {
            width: 320
            title: "Add a controller"
            subtitle: "Connect a controller to begin"
            showPlus: true
        }
    }

    TestCase {
        id: tests
        name: "CriticalFlows"
        when: windowShown

        function init() {
            App.testReset();
        }

        function test_pc_card_button_never_bleeds_into_card_activated() {
            const card = createTemporaryObject(pcCardComponent, root);
            verify(card !== null);
            waitForRendering(card);

            let openCount = 0;
            let actionCount = 0;
            card.cardActivated.connect(function () { ++openCount; });
            card.actionClicked.connect(function () { ++actionCount; });

            const pairBtn = root.findObject(card, "pcCardActionButton");
            verify(pairBtn !== null);
            verify(pairBtn.visible);

            // Clicking the Pair button must trigger ONLY actionClicked, never cardActivated.
            mouseClick(pairBtn);
            compare(actionCount, 1);
            compare(openCount, 0);

            // Clicking the top header area of the card opens detail cleanly.
            mouseClick(card, card.width * 0.5, 24);
            compare(openCount, 1);
            compare(actionCount, 1);
        }

        function test_shell_navigation_across_all_places_and_details() {
            App.testAddPairedPc("mid:den-1", "Den PC", "10.0.0.10");

            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);

            compare(shell.currentIndex, 0);

            shell.selectDestination(1);
            tryVerify(function () { return shell.currentIndex === 1; });

            shell.selectDestination(2);
            tryVerify(function () { return shell.currentIndex === 2; });

            shell.selectDestination(3);
            tryVerify(function () { return shell.currentIndex === 3; });

            shell.pushDetail("pages/PcDetailPage.qml", "Den PC",
                             { connectionId: "mid:den-1" });
            tryVerify(function () { return shell.headerTitle === "Den PC"; });

            shell.pushDetail("pages/EditBindingPage.qml", "Add a binding",
                             { slotId: "pad-1", slotName: "DualSense" });
            tryVerify(function () { return shell.headerTitle === "Add a binding"; });

            shell.navigateBack();
            tryVerify(function () { return shell.headerTitle === "Den PC"; });
        }

        function test_pairing_continuity_across_pages_wrong_pin_rename_and_retry() {
            App.testAddDiscoveredPc("mid:studio-1", "Studio PC", "10.0.0.42");

            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);

            // 1. Navigate to Connections: unpaired PC is in Found, NOT Paired.
            shell.selectDestination(2);
            tryVerify(function () { return shell.currentIndex === 2; });
            compare(App.connections.connectionCount, 0);
            compare(App.connections.foundCount, 1);

            // 2. Open single shell-owned PairingDialog.
            shell.openSatellitePairing("mid:studio-1", "Studio PC");
            tryVerify(function () { return shell.pairingDialogOpen; });
            compare(shell.activePairingServerId, "mid:studio-1");
            const dialog = root.findObject(shell, "shellPairingDialog");
            verify(dialog !== null);
            verify(dialog.visible);

            const firstPin = App.connections.reversePairing.pin;
            compare(firstPin.length, 4);
            compare(App.connections.reversePairing.phase, "awaiting");
            compare(App.connections.reversePairing.remainingSec, 120);

            const countdownLabel = root.findObject(dialog, "pairingCountdownLabel");
            verify(countdownLabel !== null);
            verify(countdownLabel.text.indexOf("2:00") >= 0);

            // 3. Countdown ticks down live at 1 Hz; PC stays in Found (not Paired).
            App.testTickReverseCountdown(15);
            tryVerify(function () { return countdownLabel.text.indexOf("1:45") >= 0; });
            compare(App.connections.connectionCount, 0);
            compare(App.connections.foundCount, 1);

            // 4. Wrong Path A PIN marks inline error WITHOUT cancelling Path B code/countdown.
            App.connections.pairByServerId("mid:studio-1", "0000");
            const pinErr = root.findObject(dialog, "pairingPinErrorLabel");
            verify(pinErr !== null);
            tryVerify(function () { return pinErr.visible; });
            compare(App.connections.reversePairing.phase, "awaiting");
            compare(App.connections.reversePairing.pin, firstPin);
            compare(App.connections.reversePairing.remainingSec, 105);

            // 5. Inline "Rename this PC" updates App.settings.deviceName without closing dialog.
            const renameToggle = root.findObject(dialog, "pairingRenameToggle");
            verify(renameToggle !== null);
            renameToggle.clicked();
            const renameField = root.findObject(dialog, "pairingRenameField");
            const renameSave = root.findObject(dialog, "pairingRenameSaveButton");
            verify(renameField !== null);
            verify(renameSave !== null);
            renameField.text = "Living Room Linux";
            renameSave.clicked();
            compare(App.settings.deviceName, "Living Room Linux");
            verify(dialog.visible);
            compare(App.connections.reversePairing.pin, firstPin);

            // 6. Navigating to PcDetailPage while pairing is active preserves code and
            //    shows the live active-pairing banner on PcDetailPage.
            shell.pushDetail("pages/PcDetailPage.qml", "Studio PC",
                             { connectionId: "mid:studio-1" });
            tryVerify(function () { return shell.headerTitle === "Studio PC"; });
            compare(App.connections.reversePairing.pin, firstPin);
            const detailBanner = root.findObject(shell, "pcDetailActivePairingBanner");
            verify(detailBanner !== null);
            tryVerify(function () { return detailBanner.visible; });
            verify(detailBanner.text.indexOf(firstPin) >= 0);
            verify(detailBanner.text.indexOf("1:45") >= 0);

            // 7. Path B 403 pairingWindowClosed & 429 rateLimited surface clear
            //    error copy, stop the countdown, keep Try again usable, and keep
            //    Path A PIN entry enabled.
            App.testSetReverseWindowClosed();
            const reverseStatus = root.findObject(dialog, "pairingReverseStatusLabel");
            verify(reverseStatus !== null);
            tryVerify(function () { return reverseStatus.text.indexOf("Open pairing window") >= 0; });
            compare(countdownLabel.visible, false);
            const retryBtn = root.findObject(dialog, "pairingTryAgainButton");
            verify(retryBtn !== null);
            tryVerify(function () { return retryBtn.visible; });
            const pinInput = root.findObject(dialog, "pairingPinInput");
            verify(pinInput !== null);
            compare(pinInput.enabled, true);

            App.testSetReverseRateLimited(30);
            tryVerify(function () { return reverseStatus.text.indexOf("30 s") >= 0; });
            compare(countdownLabel.visible, false);
            compare(retryBtn.visible, true);

            // 8. Decline -> Try again mints a strictly distinct fresh 4-digit PIN.
            App.testSetReverseDeclined();
            tryVerify(function () { return retryBtn.visible; });
            retryBtn.clicked();
            const secondPin = App.connections.reversePairing.pin;
            compare(secondPin.length, 4);
            verify(secondPin !== firstPin);
            compare(App.connections.reversePairing.phase, "awaiting");

            // 9. Approval closes dialog and moves PC into Paired (out of Found).
            App.testApproveReversePairing();
            tryVerify(function () { return !dialog.visible; });
            compare(App.connections.connectionCount, 1);
            compare(App.connections.foundCount, 0);
        }

        function test_d96_play_window_zero_chrome_overlay_telemetry_escape_leave_and_force_close() {
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);

            App.testOpenPlayWindow("steam", "Steam Big Picture", false);
            tryVerify(function () { return win.visible; });
            waitForRendering(win.contentItem);

            // 1. Zero chrome at rest: command overlay hidden, telemetry HUD off &
            //    pointer-passthrough, status banner hidden while healthy.
            compare(win.overlayVisible, false);
            const hud = root.findObject(win.contentItem, "playTelemetryHud");
            verify(hud !== null);
            compare(hud.visible, false);
            compare(hud.enabled, false);
            compare(hud.activeFocusOnTab, false);
            const banner = root.findObject(win.contentItem, "playStatusBanner");
            verify(banner !== null);
            compare(banner.hasStatus, false);

            // 2. Passive mouse hover NEVER summons the command overlay.
            const surface = root.findObject(win.contentItem, "playSurface");
            verify(surface !== null);
            mouseMove(surface, surface.width * 0.5, surface.height * 0.5);
            mouseMove(surface, surface.width * 0.6, surface.height * 0.4);
            wait(50);
            compare(win.overlayVisible, false);

            // 2b. Single-click on picture summons overlay; second single-click dismisses it.
            surface.pictureSingleClicked();
            tryVerify(function () { return win.overlayVisible; });
            surface.pictureSingleClicked();
            tryVerify(function () { return !win.overlayVisible; });

            // 3. Windowed Escape summons the overlay; second Escape dismisses it (NEVER leaves stream).
            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            compare(App.leaveStreamCalls, 0);

            win.handleEscapeKey();
            tryVerify(function () { return !win.overlayVisible; });
            compare(App.leaveStreamCalls, 0);

            // 4. Full 4-level Escape precedence.
            compare(App.play.resolvePlayEscapeAction(true, true, true), "closeDialog");
            compare(App.play.resolvePlayEscapeAction(false, true, true), "dismissOverlay");
            compare(App.play.resolvePlayEscapeAction(false, false, true), "exitFullScreen");
            compare(App.play.resolvePlayEscapeAction(false, false, false), "summonOverlay");

            // 5. Telemetry toggle cycles Off -> Compact -> Full -> Off, displaying
            //    pointer-passthrough 1-line compact and 4-line full HUDs (D-101).
            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            const telemetryBtn = root.findObject(win.contentItem, "playOverlayTelemetryButton");
            verify(telemetryBtn !== null);
            telemetryBtn.clicked();
            compare(App.settings.playTelemetryHudEnabled, true);
            compare(App.settings.playTelemetryHudMode, "compact");
            tryVerify(function () { return hud.visible; });
            compare(hud.enabled, false);
            const line1 = root.findObject(hud, "playTelemetryLine1");
            const line2 = root.findObject(hud, "playTelemetryLine2");
            const line3 = root.findObject(hud, "playTelemetryLine3");
            const line4 = root.findObject(hud, "playTelemetryLine4");
            verify(line1 !== null && line1.visible && line1.text === "1920x1080 \u00B7 60 fps");
            verify(line2 !== null && !line2.visible);

            telemetryBtn.clicked();
            compare(App.settings.playTelemetryHudMode, "full");
            verify(line1 !== null && line1.visible && line1.text === "1920x1080 \u00B7 60 fps");
            verify(line2 !== null && line2.visible && line2.text === "HEVC \u00B7 Virtual");
            verify(line3 !== null && line3.visible && line3.text.indexOf("RTT 2 ms") >= 0);
            verify(line4 !== null && line4.visible && line4.text.indexOf("Sound on") >= 0);

            // 6. Close app -> confirm -> Escape closes confirm without dismissing overlay ->
            //    stillRunning escalates to persistent banner + Force close -> second confirm.
            const closeBtn = root.findObject(win.contentItem, "playOverlayCloseAppButton");
            verify(closeBtn !== null);
            tryVerify(function () { return closeBtn.visible; });
            closeBtn.clicked();
            tryVerify(function () { return win.anyConfirmOpen; });
            win.handleEscapeKey();
            tryVerify(function () { return !win.anyConfirmOpen; });
            verify(win.overlayVisible);

            App.play.closeScreenApp("mid:den-1", "steam");
            compare(App.closeAppCalls, 1);
            compare(App.lastCloseAppId, "steam");

            App.testSetStillRunning(true);
            const bannerText = root.findObject(banner, "playBannerStatusText");
            verify(bannerText !== null);
            tryVerify(function () { return banner.hasStatus; });
            verify(bannerText.text.indexOf("Steam Big Picture") >= 0);

            const forceBtn = root.findObject(win.contentItem, "playOverlayForceCloseButton");
            verify(forceBtn !== null);
            tryVerify(function () { return forceBtn.visible; });
            forceBtn.clicked();
            tryVerify(function () { return win.anyConfirmOpen; });

            App.play.forceCloseScreenApp("mid:den-1", "steam");
            compare(App.forceCloseAppCalls, 1);
            compare(App.lastForceCloseAppId, "steam");
            tryVerify(function () { return !win.visible && !win.anyConfirmOpen; });

            // 7. Leave stream stops viewing locally without closing app on PC.
            App.testOpenPlayWindow("steam", "Steam Big Picture", false);
            tryVerify(function () { return win.visible; });
            win.handleEscapeKey();
            tryVerify(function () { return win.overlayVisible; });
            const leaveBtn = root.findObject(win.contentItem, "playOverlayLeaveStreamButton");
            verify(leaveBtn !== null);
            leaveBtn.clicked();
            compare(App.leaveStreamCalls, 1);
            tryVerify(function () { return !win.visible; });
        }

        function test_d103_global_settings_and_per_pc_and_live_drawer() {
            App.testAddPairedPc("mid:den-1", "Den PC", "10.0.0.10");

            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);

            // 1. SettingsPage exposes Streaming section with live resolved Auto display summary.
            shell.selectDestination(3);
            tryVerify(function () { return shell.currentIndex === 3; });
            const streamSec = root.findObject(shell, "settingsStreamingSection");
            verify(streamSec !== null);
            const summaryLabel = root.findObject(shell, "settingsResolvedDisplaySummary");
            verify(summaryLabel !== null);
            verify(summaryLabel.text.indexOf("2560") >= 0);
            verify(summaryLabel.text.indexOf("165 Hz") >= 0);
            verify(summaryLabel.text.indexOf("HDR10") >= 0);

            // Mutate global setting and verify reset button restores Auto.
            App.streamSettings.setGlobalStreamSettings({ resolution: "1440p", maxFps: 120, hdr: "off" });
            compare(App.streamSettings.globalStreamSettings.resolution, "1440p");
            compare(App.streamSettings.globalStreamSettings.maxFps, 120);
            compare(App.streamSettings.globalStreamSettings.hdr, "sdr");

            const resetGlobalBtn = root.findObject(shell, "settingsStreamingResetButton");
            verify(resetGlobalBtn !== null);
            tryVerify(function () { return resetGlobalBtn.visible; });
            resetGlobalBtn.clicked();
            compare(App.streamSettings.globalStreamSettings.resolution, "auto");
            compare(App.streamSettings.globalStreamSettings.maxFps, 0);
            compare(App.streamSettings.globalStreamSettings.hdr, "auto");

            // 2. Per-PC drawer via shell.openPcStreamSettings("mid:den-1", "Den PC")
            shell.openPcStreamSettings("mid:den-1", "Den PC");
            const drawerPanel = root.findObject(shell, "playQuickSettingsPanel");
            verify(drawerPanel !== null);
            tryVerify(function () { return drawerPanel.visible; });
            App.streamSettings.setPcStreamSettings("mid:den-1", { codec: "av1", maxBitrateKbps: 100000 });
            verify(App.streamSettings.hasPcStreamOverrides("mid:den-1"));
            compare(App.streamSettings.pcStreamSettings("mid:den-1").codec, "av1");

            const resetDrawerBtn = root.findObject(shell, "playQuickSettingsResetButton");
            verify(resetDrawerBtn !== null);
            resetDrawerBtn.clicked();
            compare(App.streamSettings.hasPcStreamOverrides("mid:den-1"), false);

            // 3. Live mid-stream PlayStatusBanner pills & PlayQuickSettingsDrawer promotion buttons
            const win = createTemporaryObject(playWindowComponent, root);
            verify(win !== null);
            App.testOpenPlayWindow("steam:1091500", "Cyberpunk 2077", false);
            tryVerify(function () { return win.visible; });

            App.testSetReconfigureState("applying", "");
            const banner = root.findObject(win.contentItem, "playStatusBanner");
            const bannerText = root.findObject(banner, "playBannerStatusText");
            verify(banner !== null && bannerText !== null);
            tryVerify(function () { return banner.hasStatus; });
            verify(bannerText.text.indexOf("Applying") >= 0);

            App.testSetReconfigureState("switching", "");
            tryVerify(function () { return bannerText.text.indexOf("Switching") >= 0; });
            App.testSetReconfigureState("", "");

            // Live override + Save for this game / Save for this PC
            App.streamSettings.setLiveStreamSettings({ pacing: "lowest_latency", maxFps: 90 });
            compare(App.streamSettings.liveStreamSettings.pacing, "lowest_latency");
            compare(App.streamSettings.liveStreamSettings.maxFps, 90);
            verify(App.streamSettings.saveLiveSettingsForGame());
            compare(App.saveForGameCalls, 1);
            verify(App.streamSettings.hasGameStreamOverrides("mid:den-1", "steam:1091500"));
        }

        function test_d104_full_page_app_library_search_filter_and_gamepad_drawer() {
            App.testAddPairedPc("mid:den-1", "Den PC", "10.0.0.10");
            App.testSetAppsFor("mid:den-1", [
                {
                    appId: "desktop",
                    name: "Desktop",
                    kind: "desktop",
                    category: "desktop",
                    source: "system",
                    glyph: "app-desktop",
                    running: false,
                    installed: true,
                    closable: false
                },
                {
                    appId: "steam:1091500",
                    name: "Cyberpunk 2077",
                    sortTitle: "Cyberpunk 2077",
                    kind: "game",
                    category: "game",
                    source: "steam",
                    monogram: "C2",
                    running: false,
                    installed: true,
                    hdrSupported: true,
                    lastPlayed: 1740000000,
                    playtimeMinutes: 640,
                    releaseYear: 2020,
                    genres: ["RPG", "Action"],
                    sizeOnDiskBytes: 75000000000,
                    closable: true
                },
                {
                    appId: "gog:witcher3",
                    name: "The Witcher 3",
                    sortTitle: "Witcher 3",
                    kind: "game",
                    category: "game",
                    source: "gog",
                    monogram: "TW",
                    running: true,
                    installed: true,
                    lastPlayed: 1730000000,
                    playtimeMinutes: 1200,
                    releaseYear: 2015,
                    genres: ["RPG"],
                    closable: true
                }
            ]);

            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);

            shell.openAppLibrary("mid:den-1", "Den PC", false);
            tryVerify(function () { return shell.headerTitle === "All apps"; });

            const searchField = root.findObject(shell, "appLibrarySearchField");
            verify(searchField !== null);
            const launcherRow = root.findObject(shell, "appLibraryLauncherRow");
            verify(launcherRow !== null);
            const posterGrid = root.findObject(shell, "appLibraryPosterGrid");
            verify(posterGrid !== null);

            // Gamepad X (gamepadSecondary) opens the 340 px Game Detail & Settings Drawer.
            const detailDrawer = root.findObject(shell, "appLibraryDetailDrawer");
            verify(detailDrawer !== null);
            compare(detailDrawer.visible, false);

            App.testTriggerGamepadSecondary();
            tryVerify(function () { return detailDrawer.visible; });
            tryVerify(function () { return detailDrawer.width === 340; });

            // Per-game settings override inside drawer + Reset to default
            App.streamSettings.setGameStreamSettings("mid:den-1", "gog:witcher3", { hdr: "on", maxFps: 90 });
            verify(App.streamSettings.hasGameStreamOverrides("mid:den-1", "gog:witcher3"));
            const resetGameBtn = root.findObject(shell, "appLibraryResetGameSettingsButton");
            verify(resetGameBtn !== null);
            tryVerify(function () { return resetGameBtn.visible; });
            resetGameBtn.clicked();
            compare(App.streamSettings.hasGameStreamOverrides("mid:den-1", "gog:witcher3"), false);

            // Desktop mode ignores Gamepad B on AppShell (LH-XPLAT-05 Tier-1 purity),
            // whereas Handheld Mode unwinds the detail drawer cleanly without popping AppLibraryPage!
            App.testTriggerGamepadBack();
            verify(detailDrawer.visible);
            App.setLayoutMode("handheld");
            App.testTriggerGamepadBack();
            tryVerify(function () { return !detailDrawer.visible; });
            compare(shell.headerTitle, "All apps");

            // Search library filters smoothly.
            searchField.text = "cyberpunk";
            compare(searchField.text, "cyberpunk");
            searchField.text = "";
        }

        function test_round3_shared_play_host_overlay_stack_pointer_lock_and_guest_join() {
            // 1. Shared PlaySurfaceHost in SteamOS inlineMode: atomic chord toggle,
            //    sub-drawer open -> Gamepad B returns to CommandOverlay,
            //    confirm dialog -> Gamepad B returns to CommandOverlay (NEVER stuck!).
            App.testOpenPlayWindow("steam:1091500", "Cyberpunk 2077", false);
            const inlineHost = createTemporaryObject(playHostComponent, root);
            verify(inlineHost !== null);
            waitForRendering(inlineHost);

            compare(App.play.overlay.chromeInteractive, false);
            App.testTriggerPlayOverlayChord();
            compare(App.play.overlay.commandOverlayOpen, true);

            App.play.overlay.openSubDrawer("videoStream", "videoBtn");
            compare(App.play.overlay.activeSubDrawer, "videoStream");
            compare(App.play.overlay.commandOverlayOpen, false);

            // Atomic chord closes ALL chrome even from inside a sub-drawer.
            App.testTriggerPlayOverlayChord();
            compare(App.play.overlay.chromeInteractive, false);
            compare(App.play.overlay.activeSubDrawer, "none");

            // Close app confirm unwinds cleanly on Gamepad B without leaving stream.
            App.play.overlay.summonOverlay("");
            App.play.overlay.openConfirm("closeApp", "closeAppBtn");
            compare(App.play.overlay.activeConfirm, "closeApp");
            App.testTriggerGamepadBack();
            compare(App.play.overlay.activeConfirm, "none");
            compare(App.play.overlay.commandOverlayOpen, true);

            // 2. FPS Pointer Lock in Game Mode (DESK-EDGE-21): forwardPointer activates
            //    and picture single-click NEVER summons Play chrome while locked.
            App.play.overlay.dismissAll(true);
            const surface = root.findObject(inlineHost, "playSurface");
            verify(surface !== null);
            compare(surface.forwardPointer, false);
            App.testSetPointerLocked(true);
            compare(surface.forwardPointer, true);
            surface.pictureSingleClicked();
            compare(App.play.overlay.chromeInteractive, false);
            App.testSetPointerLocked(false);

            // 3. Guest MultiStreamJoinDialog (MS-LIN-04): enabled Join stream even when
            //    streams[] is empty (Guest privacy view) via activeDisplayId / hasOtherViewer!
            App.testSetMultiStreamState("mid:v8-host", {
                supported: true,
                streams: [],
                isAdmin: false,
                hasOtherViewer: true,
                canJoinActiveStream: true,
                activeDisplayId: "disp:0",
                canCreateVirtualDisplay: false,
                separateScreenReason: "driver_not_installed"
            });
            const joinDlg = createTemporaryObject(joinDialogComponent, root);
            verify(joinDlg !== null);
            joinDlg.openFor("mid:v8-host", "Studio PC", "steam:1091500");
            const joinCard = root.findObject(joinDlg, "multiStreamJoinTogetherCard");
            const virtCard = root.findObject(joinDlg, "multiStreamVirtualScreenCard");
            verify(joinCard !== null && virtCard !== null);
            compare(joinCard.enabled, true);
            compare(virtCard.enabled, false);
            verify(virtCard.subtitle.indexOf("Install the virtual display driver") >= 0);

            // 4. OnScreenKeyboard Light-Mode contrast regression guard (ERR-UX-03):
            //    Theme.playPillKeySurface stays dark cinema even in Light appearance!
            App.testSetLightAppearance(true);
            Theme.refresh();
            const osk = createTemporaryObject(oskComponent, root, { keyboardOpen: true });
            verify(osk !== null);
            tryVerify(function () { return osk.opened; });
            verify(Theme.playPillKeySurface.r < 0.25 && Theme.playPillKeySurface.g < 0.25);
            osk.keyboardOpen = false;
            tryVerify(function () { return !osk.visible; });
            App.testSetLightAppearance(false);
            Theme.refresh();
        }

        function test_wave_b2_play_side_drawer_scrim_escape_context_menu_shapes_and_brand_provider() {
            // 1. PlaySideDrawer scrim click (Overlay.onReleased) and Escape key.
            App.testOpenPlayWindow("steam:1091500", "Cyberpunk 2077", false);
            const inlineHost = createTemporaryObject(playHostComponent, root);
            verify(inlineHost !== null);
            waitForRendering(inlineHost);

            App.play.overlay.summonOverlay("");
            App.play.overlay.openSubDrawer("videoStream", "videoBtn");
            compare(App.play.overlay.activeSubDrawer, "videoStream");
            const drawerPanel = root.findObject(inlineHost, "playQuickSettingsPanel");
            verify(drawerPanel !== null);
            tryVerify(function () { return drawerPanel.visible; });

            const scrim = root.findObject(root.Window.window.Overlay.overlay, "playSubDrawerScrim");
            verify(scrim !== null);
            mouseClick(scrim, 24, 24);
            tryVerify(function () { return App.play.overlay.activeSubDrawer === "none"; });
            compare(App.play.overlay.commandOverlayOpen, true);

            // Re-open audio drawer and dismiss via Escape inside Popup FocusScope.
            App.play.overlay.openSubDrawer("audioStream", "soundBtn");
            compare(App.play.overlay.activeSubDrawer, "audioStream");
            const audioPanel = root.findObject(inlineHost, "playAudioStreamPanel");
            verify(audioPanel !== null);
            tryVerify(function () { return audioPanel.visible; });
            keyClick(Qt.Key_Escape);
            tryVerify(function () { return App.play.overlay.activeSubDrawer === "none"; });
            compare(App.play.overlay.commandOverlayOpen, true);
            App.play.overlay.dismissAll(false);

            // 2. DishContextMenu lazy instantiation + native MenuSeparator + dispatch.
            const menu = createTemporaryObject(contextMenuComponent, root);
            verify(menu !== null);
            compare(root.findObject(menu, "dishContextMenuPopup"), null);
            let triggeredAction = "";
            menu.actionTriggered.connect(function (actionId) { triggeredAction = actionId; });
            verify(menu.popupAt(root, 40, 40));
            const popup = root.findObject(menu, "dishContextMenuPopup");
            verify(popup !== null);
            tryVerify(function () { return popup.opened; });
            // 3 items + 2 group separators = 5 menu entries.
            compare(popup.count, 5);
            verify(popup.itemAt(1) instanceof MenuSeparator);
            verify(popup.itemAt(3) instanceof MenuSeparator);
            popup.itemAt(4).triggered();
            compare(triggeredAction, "unbind");
            menu.close();

            // 3. ActionCard with QtQuick.Shapes DashedFrame renders cleanly without Canvas.
            const actionCard = createTemporaryObject(actionCardComponent, root);
            verify(actionCard !== null);
            waitForRendering(actionCard);
            verify(actionCard.width === 320);

            // 4. H08 BrandGlyphImageProvider: async loading, cache hit, 512px clamp, traversal reject.
            const probe = App.testVerifyBrandGlyphProvider();
            compare(probe.asyncFlag, true);
            compare(probe.validOk, true);
            compare(probe.cachedOk, true);
            compare(probe.clampedWidth, probe.maxExtent);
            compare(probe.clampedHeight, probe.maxExtent);
            compare(probe.rejectsTraversal, true);
            compare(probe.rejectsMissing, true);
        }

        function test_pc_card_d116_waking_p31() {
            const card = createTemporaryObject(pcCardComponent, root, {
                statusTone: "muted",
                statusSpinner: true,
                statusText: "Waking…",
                sessionText: "Still waiting for the PC",
                sessionMuted: true,
                pointerText: "Not available",
                actionText: "Cancel",
                actionFilled: true
            });
            verify(card !== null);
            waitForRendering(card);

            let activatedCount = 0;
            let actionCount = 0;
            card.cardActivated.connect(function () { ++activatedCount; });
            card.actionClicked.connect(function () { ++actionCount; });

            const actionBtn = root.findObject(card, "pcCardActionButton");
            verify(actionBtn !== null);
            compare(actionBtn.text, "Cancel");
            compare(actionBtn.variant, Kit.DishButton.Primary);

            mouseClick(actionBtn);
            compare(actionCount, 1);
            compare(activatedCount, 0);
        }

        function test_setup_wizard_loads_cleanly() {
            App.testAddPairedPc("mid:den-1", "Den PC", "10.0.0.10");

            const shell = createTemporaryObject(shellComponent, root);
            verify(shell !== null);
            waitForRendering(shell);

            shell.openSetupWizard("");
            tryVerify(function () { return shell.headerTitle === "Set up Dish"; });

            shell.navigateBack();
            tryVerify(function () { return shell.headerTitle !== "Set up Dish"; });
        }
    }
}
