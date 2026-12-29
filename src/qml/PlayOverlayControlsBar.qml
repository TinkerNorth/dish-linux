// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Item {
    id: barRoot

    required property bool overlayOpen
    required property bool handheldMode
    required property string inputMode
    required property string activeAppId
    required property var switchApps
    required property bool supportsMultiStream
    required property bool pointerLocked
    required property bool canMoveToTv
    required property bool showCloseApp
    required property bool appStillRunning
    required property string telemetryMode
    required property string telemetryButtonLabel
    required property string soundAction
    required property string soundButtonLabel
    required property bool isFullScreen

    readonly property bool barHovered: bottomBarHover.hovered
    readonly property bool specialKeysMenuOpen: specialKeysMenu.opened

    signal activityDetected()
    signal dismissRequested()
    signal switchAppRequested(string appId, string appName)
    signal toggleInputModeRequested()
    signal openQuickSettingsRequested()
    signal specialKeyRequested(string chordId)
    signal specialKeysMenuToggled(bool open)
    signal openKeyboardRequested()
    signal togglePointerLockRequested()
    signal sendClipboardRequested()
    signal moveToTvRequested()
    signal openRosterRequested()
    signal sendGuideRequested()
    signal leaveStreamRequested()
    signal closeAppRequested()
    signal forceCloseRequested()
    signal toggleTelemetryRequested()
    signal soundActionRequested()
    signal openAudioStreamRequested()
    signal toggleFullscreenRequested()

    function focusResume() {
        resumeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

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

    component BarButton: AbstractButton {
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

        onHoveredChanged: if (btn.hovered) barRoot.activityDetected()
        onActiveFocusChanged: if (btn.activeFocus) barRoot.activityDetected()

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
        id: switchAppStrip
        objectName: "playOverlaySwitchApps"
        visible: (barRoot.switchApps || []).length > 1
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
                text: qsTranslate("PlayCommandOverlay", "Switch app")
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
                model: barRoot.switchApps || []
                delegate: BarButton {
                    required property var modelData
                    readonly property string itemAppId: String(modelData.appId || "")
                    readonly property string itemAppName: String(modelData.name || "")
                    anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                    text: itemAppName
                    activeState: Boolean(modelData.selected)
                                 || (barRoot.activeAppId.length > 0 && itemAppId === barRoot.activeAppId)
                    onClicked: barRoot.switchAppRequested(itemAppId, itemAppName)
                }
            }
        }
    }

    Rectangle {
        id: commandBar
        objectName: "playOverlayCommandBar"
        anchors.bottom: parent.bottom
        anchors.bottomMargin: barRoot.handheldMode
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
            onClicked: barRoot.activityDetected()
        }

        layer.enabled: barRoot.overlayOpen && !Theme.highContrast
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

            BarButton {
                id: resumeBtn
                objectName: "playOverlayResumeButton"
                text: qsTranslate("PlayCommandOverlay", "Resume")
                onClicked: barRoot.dismissRequested()
            }

            BarButton {
                id: inputModeBtn
                objectName: "playOverlayInputModeButton"
                text: barRoot.inputMode === "desktop"
                      ? qsTranslate("PlayCommandOverlay", "Input: Desktop")
                      : qsTranslate("PlayCommandOverlay", "Input: Game")
                activeState: barRoot.inputMode === "desktop"
                onClicked: {
                    barRoot.toggleInputModeRequested();
                    barRoot.activityDetected();
                }
            }

            BarButton {
                id: quickSettingsBtn
                objectName: "playOverlayQuickSettingsButton"
                text: qsTranslate("PlayCommandOverlay", "Video stream")
                onClicked: barRoot.openQuickSettingsRequested()
            }

            BarButton {
                id: specialKeysBtn
                objectName: "playOverlaySpecialKeysButton"
                visible: barRoot.inputMode === "desktop"
                text: qsTranslate("PlayCommandOverlay", "Special keys")
                onClicked: specialKeysMenu.popup(specialKeysBtn, 0, -specialKeysMenu.height)

                Menu {
                    id: specialKeysMenu
                    onOpenedChanged: barRoot.specialKeysMenuToggled(specialKeysMenu.opened)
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
                        text: qsTranslate("PlayCommandOverlay", "Alt+Tab")
                        onTriggered: barRoot.specialKeyRequested("altTab")
                    }
                    MenuItem {
                        text: qsTranslate("PlayCommandOverlay", "Start / Win")
                        onTriggered: barRoot.specialKeyRequested("win")
                    }
                    MenuItem {
                        text: qsTranslate("PlayCommandOverlay", "Ctrl+Alt+Del")
                        onTriggered: barRoot.specialKeyRequested("ctrlAltDel")
                    }
                    MenuItem {
                        text: qsTranslate("PlayCommandOverlay", "Alt+F4")
                        onTriggered: barRoot.specialKeyRequested("altF4")
                    }
                    MenuItem {
                        text: qsTranslate("PlayCommandOverlay", "Task Manager (Ctrl+Shift+Esc)")
                        onTriggered: barRoot.specialKeyRequested("ctrlShiftEsc")
                    }
                    MenuItem {
                        text: qsTranslate("PlayCommandOverlay", "F11")
                        onTriggered: barRoot.specialKeyRequested("f11")
                    }
                    MenuItem {
                        text: qsTranslate("PlayCommandOverlay", "Escape")
                        onTriggered: barRoot.specialKeyRequested("esc")
                    }
                    MenuItem {
                        text: qsTranslate("PlayCommandOverlay", "Print Screen")
                        onTriggered: barRoot.specialKeyRequested("printScreen")
                    }
                }
            }

            BarButton {
                id: keyboardBtn
                objectName: "playOverlayKeyboardButton"
                visible: barRoot.inputMode === "desktop" || barRoot.handheldMode
                text: qsTranslate("PlayCommandOverlay", "Keyboard")
                onClicked: barRoot.openKeyboardRequested()
            }

            BarButton {
                id: pointerLockBtn
                objectName: "playOverlayPointerLockButton"
                visible: !barRoot.handheldMode
                text: barRoot.pointerLocked
                      ? qsTranslate("PlayCommandOverlay", "Unlock pointer")
                      : qsTranslate("PlayCommandOverlay", "Lock pointer")
                activeState: barRoot.pointerLocked
                onClicked: barRoot.togglePointerLockRequested()
            }

            BarButton {
                id: clipboardBtn
                objectName: "playOverlayClipboardButton"
                visible: barRoot.inputMode === "desktop"
                text: qsTranslate("PlayCommandOverlay", "Send clipboard")
                onClicked: {
                    barRoot.sendClipboardRequested();
                    barRoot.activityDetected();
                }
            }

            BarButton {
                id: moveTvBtn
                objectName: "playOverlayMoveToTvButton"
                visible: barRoot.canMoveToTv
                text: qsTranslate("PlayCommandOverlay", "Move screen to…")
                onClicked: barRoot.moveToTvRequested()
            }

            BarButton {
                id: rosterBtn
                objectName: "playOverlayViewersButton"
                visible: barRoot.supportsMultiStream
                text: qsTranslate("PlayCommandOverlay", "Viewers")
                onClicked: barRoot.openRosterRequested()
            }

            BarButton {
                id: sendGuideBtn
                objectName: "playOverlaySendGuideButton"
                visible: barRoot.handheldMode
                text: qsTranslate("PlayCommandOverlay", "Send Guide")
                onClicked: {
                    barRoot.sendGuideRequested();
                    barRoot.dismissRequested();
                }
            }

            BarButton {
                id: leaveStreamBtn
                objectName: "playOverlayLeaveStreamButton"
                text: qsTranslate("PlayCommandOverlay", "Leave stream")
                onClicked: barRoot.leaveStreamRequested()
            }

            BarButton {
                id: closeAppBtn
                objectName: "playOverlayCloseAppButton"
                visible: barRoot.showCloseApp && !barRoot.appStillRunning
                text: qsTranslate("PlayCommandOverlay", "Close app")
                onClicked: barRoot.closeAppRequested()
            }

            BarButton {
                id: forceCloseBtn
                objectName: "playOverlayForceCloseButton"
                visible: barRoot.showCloseApp && barRoot.appStillRunning
                text: qsTranslate("PlayCommandOverlay", "Force close")
                destructive: true
                onClicked: barRoot.forceCloseRequested()
            }

            BarButton {
                id: telemetryBtn
                objectName: "playOverlayTelemetryButton"
                text: barRoot.telemetryButtonLabel
                activeState: barRoot.telemetryMode !== "off"
                onClicked: barRoot.toggleTelemetryRequested()
            }

            BarButton {
                id: soundBtn
                objectName: "playOverlaySoundButton"
                visible: barRoot.soundAction !== "none"
                enabled: barRoot.soundAction !== "soundNotSupported"
                text: barRoot.soundButtonLabel
                onClicked: {
                    if (barRoot.soundAction === "audioStream")
                        barRoot.openAudioStreamRequested();
                    else
                        barRoot.soundActionRequested();
                }
            }

            BarButton {
                id: fullscreenBtn
                objectName: "playOverlayFullscreenButton"
                visible: !barRoot.handheldMode
                text: barRoot.isFullScreen
                      ? qsTranslate("PlayCommandOverlay", "Exit full screen")
                      : qsTranslate("PlayCommandOverlay", "Full screen")
                shortcutHint: "F11"
                onClicked: barRoot.toggleFullscreenRequested()
            }
        }
    }
}
