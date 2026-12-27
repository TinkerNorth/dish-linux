// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayCommandOverlay — D-96 on-demand video-player command overlay for the
// desktop Play window. Completely hidden at rest; summoned only on explicit
// user intent (single-click on picture, windowed Escape, Tab, Shift+F10, Menu)
// and dismissed on Resume, second click, Escape, or 4 s idle (paused while
// hovered, keyboard-focused, confirmation dialog open, or screen reader active).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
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
    property bool isFullScreen: false
    property bool confirmOpen: false
    property bool screenReaderActive: false
    property int autoHideIntervalMs: 4000

    property bool overlayOpen: false

    readonly property bool interactionActive: topBarHover.hovered
                                              || bottomBarHover.hovered
                                              || overlay.activeFocus
                                              || overlay.confirmOpen
                                              || overlay.screenReaderActive

    readonly property string titleText: overlay.displayAppName.length > 0
        ? qsTr("%1 · %2").arg(overlay.displayAppName).arg(overlay.pcLabel)
        : overlay.pcLabel

    readonly property string soundButtonLabel: {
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

    signal dismissed()
    signal leaveStreamRequested()
    signal closeAppRequested()
    signal forceCloseRequested()
    signal toggleTelemetryRequested()
    signal soundActionRequested()
    signal toggleFullscreenRequested()

    function summon(focusBar) {
        overlay.overlayOpen = true;
        if (focusBar)
            resumeBtn.forceActiveFocus(Qt.TabFocusReason);
        overlay.restartAutoHide();
    }

    function dismiss() {
        autoHideTimer.stop();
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

        // Eat clicks on the top bar so they don't fall through to the picture.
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

    // ── Soft bottom edge scrim + floating video-player command bar ───────────
    Rectangle {
        id: bottomScrim
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: (Tokens.s11 + Tokens.s8) * 2
        gradient: Gradient {
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 1.0; color: Theme.playOverlayScrim }
        }
    }

    Rectangle {
        id: commandBar
        objectName: "playOverlayCommandBar"
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Tokens.s8
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(commandFlow.implicitWidth + Tokens.s6,
                        Math.max(Tokens.cardMinWidth, parent.width - Tokens.s11))
        height: commandFlow.implicitHeight + Tokens.s4
        radius: Tokens.radiusFloating
        color: Theme.playPillSurface
        border.width: Theme.highContrast ? 2 : 1
        border.color: Theme.playPillBorder

        HoverHandler { id: bottomBarHover }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onClicked: overlay.restartAutoHide()
        }

        layer.enabled: overlay.overlayOpen && !Theme.highContrast
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Theme.highContrast ? 0.0 : Math.min(1.0, Theme.shadowOverlayBlur / 64.0)
            shadowVerticalOffset: Theme.shadowOverlayY
            shadowColor: Theme.shadowOverlayColor
        }

        Flow {
            id: commandFlow
            anchors.centerIn: parent
            width: Math.min(implicitWidth, Math.max(0, commandBar.width - Tokens.s6))
            spacing: Tokens.s2

            OverlayButton {
                id: resumeBtn
                objectName: "playOverlayResumeButton"
                text: qsTr("Resume")
                onClicked: overlay.dismiss()
            }

            OverlayButton {
                id: leaveStreamBtn
                objectName: "playOverlayLeaveStreamButton"
                text: qsTr("Leave stream")
                onClicked: overlay.leaveStreamRequested()
            }

            OverlayButton {
                id: closeAppBtn
                objectName: "playOverlayCloseAppButton"
                visible: overlay.showCloseApp && !overlay.appStillRunning
                text: qsTr("Close app")
                onClicked: overlay.closeAppRequested()
            }

            OverlayButton {
                id: forceCloseBtn
                objectName: "playOverlayForceCloseButton"
                visible: overlay.showCloseApp && overlay.appStillRunning
                text: qsTr("Force close")
                destructive: true
                onClicked: overlay.forceCloseRequested()
            }

            OverlayButton {
                id: telemetryBtn
                objectName: "playOverlayTelemetryButton"
                text: qsTr("Telemetry")
                activeState: overlay.telemetryEnabled
                onClicked: overlay.toggleTelemetryRequested()
            }

            OverlayButton {
                id: soundBtn
                objectName: "playOverlaySoundButton"
                enabled: overlay.soundAction !== "soundNotSupported"
                text: overlay.soundButtonLabel
                onClicked: overlay.soundActionRequested()
            }

            OverlayButton {
                id: fullscreenBtn
                objectName: "playOverlayFullscreenButton"
                text: overlay.isFullScreen ? qsTr("Exit full screen") : qsTr("Full screen")
                shortcutHint: "F11"
                onClicked: overlay.toggleFullscreenRequested()
            }
        }
    }
}
