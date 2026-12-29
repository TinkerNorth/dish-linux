// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayCommandOverlay — D-96/D-99/D-100/D-101/D-102 on-demand command overlay
// for the Play surface. Completely hidden at rest; summoned only on explicit
// user intent (Game Mode click, Escape, Ctrl+Shift+O, Tab, Shift+F10, Menu, or
// gamepad chord LB+RB+Select+Start / Hold Select+Start / L5).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: overlay

    property string pcLabel: ""
    property string displayAppName: ""
    property string soundAction: "mute" // mute | unmute | soundWithScreen | soundHere | soundNotSupported
    property bool showCloseApp: false
    property bool appStillRunning: false
    property bool telemetryEnabled: false
    property string telemetryMode: overlay.telemetryEnabled ? "full" : "off" // off | compact | full
    property bool isFullScreen: false
    property bool confirmOpen: false
    property bool screenReaderActive: false
    property int autoHideIntervalMs: 4000

    // D-99 / D-100 / D-101 / D-102 / Protocol v8 extensions
    property string inputMode: "game" // game | desktop
    property bool handheldMode: false
    property bool soundMuted: false
    property bool soundElsewhere: false
    property string activeAppId: ""
    property var switchApps: []
    property string diagnosticToken: "" // "" | "mediaBlocked" | "congestion" | "swDecode"
    property bool supportsMultiStream: false
    property bool pointerLocked: false
    property bool canMoveToTv: true

    property bool overlayOpen: false
    property bool autoHidePaused: false

    readonly property bool interactionActive: topBarHover.hovered
                                              || controlsBar.barHovered
                                              || controlsBar.specialKeysMenuOpen
                                              || overlay.activeFocus
                                              || overlay.confirmOpen
                                              || overlay.autoHidePaused
                                              || overlay.screenReaderActive

    readonly property string titleText: overlay.displayAppName.length > 0
        ? qsTr("%1 · %2").arg(overlay.displayAppName).arg(overlay.pcLabel)
        : overlay.pcLabel

    readonly property string soundBadgeText: {
        if (overlay.soundMuted)
            return qsTr("Sound muted");
        if (overlay.soundElsewhere)
            return qsTr("Sound elsewhere");
        return "";
    }

    readonly property string diagnosticText: {
        if (overlay.diagnosticToken === "mediaBlocked")
            return qsTr("Video packets are not arriving. Check firewall rules on this device and your PC.");
        if (overlay.diagnosticToken === "congestion")
            return qsTr("Network congestion is affecting stream smoothness.");
        if (overlay.diagnosticToken === "swDecode")
            return qsTr("Hardware video decoding is unavailable. Using software decoding.");
        return "";
    }

    readonly property string diagnosticActionLabel: {
        if (overlay.diagnosticToken === "congestion")
            return qsTr("Lower bitrate");
        if (overlay.diagnosticToken === "swDecode")
            return qsTr("Switch to H.264");
        return "";
    }

    readonly property string soundButtonLabel: {
        if (overlay.soundAction === "audioStream")
            return qsTr("Audio stream");
        if (overlay.soundAction === "mute")
            return qsTr("Mute");
        if (overlay.soundAction === "unmute")
            return qsTr("Unmute");
        if (overlay.soundAction === "soundWithScreen")
            return qsTr("Sound with the screen");
        if (overlay.soundAction === "soundHere")
            return qsTr("Sound here");
        if (overlay.soundAction === "soundNotSupported")
            return qsTr("Sound not supported");
        return qsTr("Mute");
    }

    readonly property string telemetryButtonLabel: {
        if (overlay.telemetryMode === "compact")
            return qsTr("Telemetry · Compact");
        if (overlay.telemetryMode === "full")
            return qsTr("Telemetry · Full");
        return qsTr("Telemetry");
    }

    signal dismissed()
    signal leaveStreamRequested()
    signal closeAppRequested()
    signal forceCloseRequested()
    signal toggleTelemetryRequested()
    signal soundActionRequested()
    signal openAudioStreamRequested()
    signal toggleFullscreenRequested()
    signal toggleInputModeRequested()
    signal openQuickSettingsRequested()
    signal openKeyboardRequested()
    signal switchAppRequested(string appId, string appName)
    signal specialKeyRequested(string chordId)
    signal sendGuideRequested()
    signal diagnosticFixRequested(string token)
    signal moveToTvRequested()
    signal togglePointerLockRequested()
    signal sendClipboardRequested()
    signal openRosterRequested()
    signal specialKeysMenuOpenChanged(bool open)

    function focusControl(token) {
        controlsBar.focusControl(token);
    }

    function closeSubMenu() {
        controlsBar.closeSubMenu();
    }

    function summon(focusBar) {
        overlay.overlayOpen = true;
        if (focusBar)
            controlsBar.focusResume();
        overlay.restartAutoHide();
    }

    function dismiss() {
        autoHideTimer.stop();
        controlsBar.closeSubMenu();
        if (!overlay.overlayOpen)
            return;
        overlay.overlayOpen = false;
        overlay.dismissed();
    }

    function restartAutoHide() {
        if (overlay.overlayOpen && !overlay.interactionActive)
            autoHideTimer.restart();
        else
            autoHideTimer.stop();
    }

    onOverlayOpenChanged: {
        if (!overlay.overlayOpen) {
            autoHideTimer.stop();
            controlsBar.closeSubMenu();
        } else {
            overlay.restartAutoHide();
        }
    }
    onInteractionActiveChanged: overlay.restartAutoHide()

    opacity: overlay.overlayOpen ? 1.0 : 0.0
    visible: opacity > 0.0
    enabled: overlay.overlayOpen

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Timer {
        id: autoHideTimer
        interval: overlay.autoHideIntervalMs
        repeat: false
        onTriggered: overlay.dismiss()
    }

    component OverlayButton: AbstractButton {
        id: btn

        property bool activeState: false
        property bool destructive: false
        property string shortcutHint: ""

        leftPadding: Tokens.s5
        rightPadding: Tokens.s5
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch,
                                 btnRow.implicitHeight + btn.topPadding + btn.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus

        Accessible.role: Accessible.Button
        Accessible.name: btn.text

        onHoveredChanged: {
            if (btn.hovered)
                overlay.restartAutoHide();
        }
        onActiveFocusChanged: {
            if (btn.activeFocus)
                overlay.restartAutoHide();
        }

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: !btn.enabled ? "transparent"
                     : btn.destructive && btn.hovered ? Theme.playPillErrorFill
                     : btn.activeState ? Theme.playPillActiveFill
                     : btn.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: btn.activeState || btn.destructive || Theme.highContrast ? 1 : 0
                border.color: btn.destructive ? Theme.playPillError
                            : btn.activeState ? Theme.playPillPrimary
                            : Theme.playPillBorder
            }
            Face.FocusFace {
                active: btn.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: Theme.playPillPrimary
            }
        }

        contentItem: RowLayout {
            id: btnRow
            spacing: Tokens.s2

            Text {
                text: btn.text
                font.pixelSize: Tokens.textDetail
                font.weight: Font.DemiBold
                color: !btn.enabled ? Theme.playPillDisabled
                     : btn.destructive ? Theme.playPillError
                     : btn.activeState ? Theme.playPillPrimary
                     : Theme.playPillText
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }

            Text {
                visible: btn.shortcutHint.length > 0
                text: btn.shortcutHint
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textMonoDetail
                color: Theme.playPillMuted
                verticalAlignment: Text.AlignVCenter
                Accessible.ignored: true
            }
        }
    }

    // ── Soft top edge scrim + title bar ──────────────────────────────────────
    Rectangle {
        id: topScrim
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Tokens.s11 + Tokens.s11 + Tokens.s4
        gradient: Gradient {
            GradientStop { position: 0.0; color: Theme.playOverlayScrim }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }

    Item {
        id: topBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Tokens.s11 + Tokens.s8

        HoverHandler { id: topBarHover }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onClicked: overlay.restartAutoHide()
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Tokens.s8
            anchors.rightMargin: Tokens.s6
            spacing: Tokens.s4

            Text {
                id: topTitleLabel
                text: overlay.titleText
                font.pixelSize: Tokens.textBase
                font.weight: Font.DemiBold
                color: Theme.playPillText
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
            }

            // D-101 top-bar sound badge when muted or playing elsewhere
            Rectangle {
                objectName: "playOverlaySoundBadge"
                visible: overlay.soundBadgeText.length > 0
                implicitWidth: soundBadgeLabel.implicitWidth + Tokens.s5
                implicitHeight: soundBadgeLabel.implicitHeight + Tokens.s2
                radius: Tokens.radiusPill
                color: Theme.playPillSurface
                border.width: 1
                border.color: Theme.playPillWarning
                Layout.alignment: Qt.AlignVCenter

                Text {
                    id: soundBadgeLabel
                    anchors.centerIn: parent
                    text: overlay.soundBadgeText
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                    color: Theme.playPillWarning
                }
            }

            AbstractButton {
                id: closeOverlayBtn
                objectName: "playOverlayCloseButton"
                implicitWidth: Tokens.minTouch
                implicitHeight: Tokens.minTouch
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus

                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Resume")

                onClicked: overlay.dismiss()

                background: Item {
                    Rectangle {
                        anchors.fill: parent
                        radius: Tokens.radiusButton
                        color: closeOverlayBtn.hovered ? Theme.playPillHover : "transparent"
                    }
                    Face.FocusFace {
                        active: closeOverlayBtn.visualFocus
                        cornerRadius: Tokens.radiusButton
                        ringColor: Theme.playPillPrimary
                    }
                }

                contentItem: Text {
                    text: "×"
                    font.pixelSize: Tokens.textHeading
                    color: Theme.playPillText
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }

    // ── D-102 Actionable single-fix diagnostic pill ──────────────────────────
    Rectangle {
        id: diagnosticBanner
        objectName: "playOverlayDiagnosticBanner"
        visible: overlay.diagnosticText.length > 0
        anchors.top: topBar.bottom
        anchors.topMargin: Tokens.s2
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(diagRow.implicitWidth + Tokens.s8, parent.width - Tokens.s11)
        implicitHeight: Math.max(Tokens.minTouch, diagRow.implicitHeight + Tokens.s4)
        radius: Tokens.radiusFloating
        color: Theme.playPillSurface
        border.width: 1
        border.color: Theme.playPillWarning

        RowLayout {
            id: diagRow
            anchors.fill: parent
            anchors.leftMargin: Tokens.s5
            anchors.rightMargin: Tokens.s4
            spacing: Tokens.s4

            Text {
                Layout.fillWidth: true
                text: overlay.diagnosticText
                font.pixelSize: Tokens.textDetail
                color: Theme.playPillWarning
                wrapMode: Text.WordWrap
            }

            OverlayButton {
                visible: overlay.diagnosticActionLabel.length > 0
                text: overlay.diagnosticActionLabel
                activeState: true
                onClicked: overlay.diagnosticFixRequested(overlay.diagnosticToken)
            }
        }
    }

    PlayOverlayControlsBar {
        id: controlsBar
        anchors.fill: parent
        overlayOpen: overlay.overlayOpen
        handheldMode: overlay.handheldMode
        inputMode: overlay.inputMode
        activeAppId: overlay.activeAppId
        switchApps: overlay.switchApps
        supportsMultiStream: overlay.supportsMultiStream
        pointerLocked: overlay.pointerLocked
        canMoveToTv: overlay.canMoveToTv
        showCloseApp: overlay.showCloseApp
        appStillRunning: overlay.appStillRunning
        telemetryMode: overlay.telemetryMode
        telemetryButtonLabel: overlay.telemetryButtonLabel
        soundAction: overlay.soundAction
        soundButtonLabel: overlay.soundButtonLabel
        isFullScreen: overlay.isFullScreen
        onActivityDetected: overlay.restartAutoHide()
        onDismissRequested: overlay.dismiss()
        onSwitchAppRequested: function (appId, appName) { overlay.switchAppRequested(appId, appName); }
        onToggleInputModeRequested: overlay.toggleInputModeRequested()
        onOpenQuickSettingsRequested: overlay.openQuickSettingsRequested()
        onSpecialKeyRequested: function (chordId) { overlay.specialKeyRequested(chordId); }
        onSpecialKeysMenuToggled: function (open) { overlay.specialKeysMenuOpenChanged(open); }
        onOpenKeyboardRequested: overlay.openKeyboardRequested()
        onTogglePointerLockRequested: overlay.togglePointerLockRequested()
        onSendClipboardRequested: overlay.sendClipboardRequested()
        onMoveToTvRequested: overlay.moveToTvRequested()
        onOpenRosterRequested: overlay.openRosterRequested()
        onSendGuideRequested: overlay.sendGuideRequested()
        onLeaveStreamRequested: overlay.leaveStreamRequested()
        onCloseAppRequested: overlay.closeAppRequested()
        onForceCloseRequested: overlay.forceCloseRequested()
        onToggleTelemetryRequested: overlay.toggleTelemetryRequested()
        onSoundActionRequested: overlay.soundActionRequested()
        onOpenAudioStreamRequested: overlay.openAudioStreamRequested()
        onToggleFullscreenRequested: overlay.toggleFullscreenRequested()
    }

    HandheldPromptBar {
        visible: overlay.handheldMode
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        overVideo: true
        showTabSwitch: false
        confirmLabel: qsTr("Select")
        backLabel: qsTr("Resume")
    }
}
