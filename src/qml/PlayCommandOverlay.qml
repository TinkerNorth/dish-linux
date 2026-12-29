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
                                              || bottomBarHover.hovered
                                              || specialKeysMenu.opened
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
            return qsTr("Video packets are not arriving on UDP 9880. Check firewall rules on this device and your PC.");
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
        if (token === "videoBtn")
            quickSettingsBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "soundBtn" && soundBtn.visible && soundBtn.enabled)
            soundBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "rosterBtn" && rosterBtn.visible)
            rosterBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "keyboardBtn" && keyboardBtn.visible)
            keyboardBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "destinationBtn" && moveTvBtn.visible)
            moveTvBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "closeAppBtn" && closeAppBtn.visible)
            closeAppBtn.forceActiveFocus(Qt.TabFocusReason);
        else if (token === "leaveBtn")
            leaveStreamBtn.forceActiveFocus(Qt.TabFocusReason);
        else
            resumeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function closeSubMenu() {
        if (specialKeysMenu.opened)
            specialKeysMenu.close();
    }

    function summon(focusBar) {
        overlay.overlayOpen = true;
        if (focusBar)
            resumeBtn.forceActiveFocus(Qt.TabFocusReason);
        overlay.restartAutoHide();
    }

    function dismiss() {
        autoHideTimer.stop();
        if (specialKeysMenu.opened)
            specialKeysMenu.close();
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
            if (specialKeysMenu.opened)
                specialKeysMenu.close();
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

    // ── Soft bottom edge scrim + switch-app strip + floating command bar ─────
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

    // D-99 Switch app strip (bounded horizontal ListView so large libraries never overflow)
    Rectangle {
        id: switchAppStrip
        objectName: "playOverlaySwitchApps"
        visible: (overlay.switchApps || []).length > 1
        anchors.bottom: commandBar.top
        anchors.bottomMargin: Tokens.s3
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(switchLabel.implicitWidth + switchList.contentWidth + Tokens.s8 + Tokens.s4,
                        Math.max(Tokens.cardMinWidth, parent.width - Tokens.s11))
        implicitHeight: Tokens.minTouch + Tokens.s3
        radius: Tokens.radiusFloating
        color: Theme.playPillSurface
        border.width: 1
        border.color: Theme.playPillBorder

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Tokens.s4
            anchors.rightMargin: Tokens.s4
            spacing: Tokens.s2

            Text {
                id: switchLabel
                text: qsTr("Switch app")
                font.pixelSize: Tokens.textDetail
                color: Theme.playPillMuted
                Layout.alignment: Qt.AlignVCenter
            }

            ListView {
                id: switchList
                Layout.fillWidth: true
                Layout.fillHeight: true
                orientation: ListView.Horizontal
                clip: true
                spacing: Tokens.s2
                boundsBehavior: Flickable.StopAtBounds
                model: overlay.switchApps || []
                delegate: OverlayButton {
                    required property var modelData
                    readonly property string itemAppId: String(modelData.appId || "")
                    readonly property string itemAppName: String(modelData.name || "")
                    anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                    text: itemAppName
                    activeState: Boolean(modelData.selected)
                                 || (overlay.activeAppId.length > 0 && itemAppId === overlay.activeAppId)
                    onClicked: overlay.switchAppRequested(itemAppId, itemAppName)
                }
            }
        }
    }

    Rectangle {
        id: commandBar
        objectName: "playOverlayCommandBar"
        anchors.bottom: parent.bottom
        anchors.bottomMargin: overlay.handheldMode
            ? (Tokens.handheldPromptBar + Tokens.s4)
            : Tokens.s8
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
                id: inputModeBtn
                objectName: "playOverlayInputModeButton"
                text: overlay.inputMode === "desktop"
                      ? qsTr("Input: Desktop")
                      : qsTr("Input: Game")
                activeState: overlay.inputMode === "desktop"
                onClicked: {
                    overlay.toggleInputModeRequested();
                    overlay.restartAutoHide();
                }
            }

            OverlayButton {
                id: quickSettingsBtn
                objectName: "playOverlayQuickSettingsButton"
                text: qsTr("Video stream")
                onClicked: overlay.openQuickSettingsRequested()
            }

            OverlayButton {
                id: specialKeysBtn
                objectName: "playOverlaySpecialKeysButton"
                visible: overlay.inputMode === "desktop"
                text: qsTr("Special keys")
                onClicked: specialKeysMenu.popup(specialKeysBtn, 0, -specialKeysMenu.height)

                Menu {
                    id: specialKeysMenu
                    onOpenedChanged: overlay.specialKeysMenuOpenChanged(specialKeysMenu.opened)
                    background: Rectangle {
                        implicitWidth: Tokens.cardMinWidth
                        radius: Tokens.radiusCard
                        color: Theme.playPillSurface
                        border.width: 1
                        border.color: Theme.playPillBorder
                    }
                    delegate: MenuItem {
                        id: skItem
                        implicitHeight: Tokens.minTouch
                        contentItem: Text {
                            text: skItem.text
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.Medium
                            color: Theme.playPillText
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: Tokens.radiusButton
                            color: skItem.highlighted || skItem.hovered
                                   ? Theme.playPillHover : "transparent"
                        }
                    }
                    MenuItem {
                        text: qsTr("Alt+Tab")
                        onTriggered: overlay.specialKeyRequested("altTab")
                    }
                    MenuItem {
                        text: qsTr("Start / Win")
                        onTriggered: overlay.specialKeyRequested("win")
                    }
                    MenuItem {
                        text: qsTr("Ctrl+Alt+Del")
                        onTriggered: overlay.specialKeyRequested("ctrlAltDel")
                    }
                    MenuItem {
                        text: qsTr("Alt+F4")
                        onTriggered: overlay.specialKeyRequested("altF4")
                    }
                    MenuItem {
                        text: qsTr("Task Manager (Ctrl+Shift+Esc)")
                        onTriggered: overlay.specialKeyRequested("ctrlShiftEsc")
                    }
                    MenuItem {
                        text: qsTr("F11")
                        onTriggered: overlay.specialKeyRequested("f11")
                    }
                    MenuItem {
                        text: qsTr("Escape")
                        onTriggered: overlay.specialKeyRequested("esc")
                    }
                    MenuItem {
                        text: qsTr("Print Screen")
                        onTriggered: overlay.specialKeyRequested("printScreen")
                    }
                }
            }

            OverlayButton {
                id: keyboardBtn
                objectName: "playOverlayKeyboardButton"
                visible: overlay.inputMode === "desktop" || overlay.handheldMode
                text: qsTr("Keyboard")
                onClicked: overlay.openKeyboardRequested()
            }

            OverlayButton {
                id: pointerLockBtn
                objectName: "playOverlayPointerLockButton"
                visible: !overlay.handheldMode
                text: overlay.pointerLocked ? qsTr("Unlock pointer") : qsTr("Lock pointer")
                activeState: overlay.pointerLocked
                onClicked: overlay.togglePointerLockRequested()
            }

            OverlayButton {
                id: clipboardBtn
                objectName: "playOverlayClipboardButton"
                visible: overlay.inputMode === "desktop"
                text: qsTr("Send clipboard")
                onClicked: {
                    overlay.sendClipboardRequested();
                    overlay.restartAutoHide();
                }
            }

            OverlayButton {
                id: moveTvBtn
                objectName: "playOverlayMoveToTvButton"
                visible: overlay.canMoveToTv
                text: qsTr("Move screen to…")
                onClicked: overlay.moveToTvRequested()
            }

            OverlayButton {
                id: rosterBtn
                objectName: "playOverlayViewersButton"
                visible: overlay.supportsMultiStream
                text: qsTr("Viewers")
                onClicked: overlay.openRosterRequested()
            }

            OverlayButton {
                id: sendGuideBtn
                objectName: "playOverlaySendGuideButton"
                visible: overlay.handheldMode
                text: qsTr("Send Guide")
                onClicked: {
                    overlay.sendGuideRequested();
                    overlay.dismiss();
                }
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
                text: overlay.telemetryButtonLabel
                activeState: overlay.telemetryMode !== "off"
                onClicked: overlay.toggleTelemetryRequested()
            }

            OverlayButton {
                id: soundBtn
                objectName: "playOverlaySoundButton"
                visible: overlay.soundAction !== "none"
                enabled: overlay.soundAction !== "soundNotSupported"
                text: overlay.soundButtonLabel
                onClicked: {
                    if (overlay.soundAction === "audioStream")
                        overlay.openAudioStreamRequested();
                    else
                        overlay.soundActionRequested();
                }
            }

            OverlayButton {
                id: fullscreenBtn
                objectName: "playOverlayFullscreenButton"
                visible: !overlay.handheldMode
                text: overlay.isFullScreen ? qsTr("Exit full screen") : qsTr("Full screen")
                shortcutHint: "F11"
                onClicked: overlay.toggleFullscreenRequested()
            }
        }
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
