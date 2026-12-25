// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayPill — D-94 floating capsule over the desktop Play window's picture.
// Always rendered in Dish's dark palette (stepping muted text and borders under
// Linux high contrast per D-47), auto-hides after 3 s of pointer/keyboard
// stillness, stays visible for every D-91 status, menu open, hover, keyboard
// focus, or active screen reader (Orca), uses Linux sentence-case menu labels,
// and never reports slow decoder (`behind`).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Item {
    id: pill

    property string pcLabel: ""
    property bool appStarting: false
    property bool hasFirstFrame: false
    property bool viewerStalled: false
    property bool cannotCapture: false
    property bool closingApp: false
    property bool stillRunningTransient: false
    property bool soundFailedTransient: false
    property bool soundOffTransient: false
    property string soundAction: "none"       // none | soundWithScreen | soundHere | soundNotSupported
    property string pictureFigures: ""
    property bool isFullScreen: false
    property bool showCloseApp: false
    property bool screenReaderActive: false

    readonly property bool menuOpen: pillMenu.visible

    // Strict D-91 / D-94 status priority (matches core/screen/ScreenDecisions.h).
    readonly property string statusKey: {
        if (pill.appStarting || !pill.hasFirstFrame)
            return "starting";
        if (pill.viewerStalled)
            return "stoppedResponding";
        if (pill.cannotCapture)
            return "screenNotAvailable";
        if (pill.closingApp)
            return "closing";
        if (pill.stillRunningTransient)
            return "stillRunning";
        if (pill.soundFailedTransient)
            return "couldNotPlaySound";
        if (pill.soundOffTransient)
            return "soundOff";
        return "idle";
    }

    readonly property bool hasStatus: pill.statusKey !== "idle"
    readonly property bool statusIsProgress: pill.statusKey === "starting" || pill.statusKey === "closing"

    readonly property string statusText: {
        if (pill.statusKey === "starting")
            return qsTr("Starting…");
        if (pill.statusKey === "stoppedResponding")
            return qsTr("Stopped responding");
        if (pill.statusKey === "screenNotAvailable")
            return qsTr("Screen not available");
        if (pill.statusKey === "closing")
            return qsTr("Closing…");
        if (pill.statusKey === "stillRunning")
            return qsTr("Still running");
        if (pill.statusKey === "couldNotPlaySound")
            return qsTr("Couldn’t play the sound");
        if (pill.statusKey === "soundOff")
            return qsTr("Sound off");
        return pill.pcLabel;
    }

    readonly property color statusMarkColor: {
        if (pill.statusKey === "stoppedResponding" || pill.statusKey === "screenNotAvailable")
            return Theme.playPillWarning;
        return Theme.playPillMuted;
    }

    readonly property color statusTextColor: {
        if (pill.statusKey === "stoppedResponding" || pill.statusKey === "screenNotAvailable")
            return Theme.playPillWarning;
        if (pill.statusKey === "stillRunning" || pill.statusKey === "couldNotPlaySound"
            || pill.statusKey === "soundOff")
            return Theme.playPillMuted;
        return Theme.playPillText;
    }

    property bool recentActivity: true

    readonly property bool pillVisible: pill.hasStatus
        || pill.menuOpen
        || pillButton.hovered
        || pillButton.activeFocus
        || pill.screenReaderActive
        || pill.recentActivity

    signal soundWithScreenRequested()
    signal soundHereRequested()
    signal toggleFullscreenRequested()
    signal closeAppRequested()
    signal stopRequested()

    function reveal() {
        pill.recentActivity = true;
        hideTimer.restart();
    }

    function openMenu() {
        pill.reveal();
        if (!pillMenu.visible)
            pillMenu.open();
    }

    function closeMenu() {
        if (pillMenu.visible)
            pillMenu.close();
    }

    implicitWidth: pillButton.implicitWidth
    implicitHeight: pillButton.implicitHeight

    opacity: pill.pillVisible ? 1.0 : 0.0
    visible: opacity > 0.0

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durNormal
            easing.type: Easing.OutCubic
        }
    }

    Timer {
        id: hideTimer
        interval: 3000
        repeat: false
        running: true
        onTriggered: pill.recentActivity = false
    }

    AbstractButton {
        id: pillButton
        anchors.centerIn: parent
        leftPadding: Tokens.s5
        rightPadding: Tokens.s5
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch,
                                 pillButton.implicitContentHeight
                                 + pillButton.topPadding + pillButton.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus

        Accessible.role: Accessible.Button
        Accessible.name: pill.hasStatus
            ? qsTr("%1 · %2").arg(pill.pcLabel).arg(pill.statusText)
            : pill.pcLabel

        onHoveredChanged: {
            if (pillButton.hovered)
                pill.reveal();
        }
        onActiveFocusChanged: {
            if (pillButton.activeFocus)
                pill.reveal();
        }
        onClicked: {
            if (pillMenu.visible)
                pillMenu.close();
            else
                pill.openMenu();
        }

        HoverHandler { cursorShape: Qt.ArrowCursor }

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusPill
                color: pillButton.hovered
                       ? Qt.tint(Theme.playPillSurface, Theme.playPillHover)
                       : Theme.playPillSurface
                border.width: Theme.highContrast ? 2 : 1
                border.color: Theme.playPillBorder

                layer.enabled: pill.pillVisible && !Theme.highContrast
                layer.effect: MultiEffect {
                    shadowEnabled: true
                    shadowBlur: Theme.highContrast ? 0.0 : Math.min(1.0, Theme.shadowFloatingBlur / 64.0)
                    shadowVerticalOffset: Theme.shadowFloatingY
                    shadowColor: Theme.shadowFloatingColor
                }
            }

            Face.FocusFace {
                active: pillButton.visualFocus
                cornerRadius: Tokens.radiusPill
                ringColor: Theme.playPillPrimary
            }
        }

        contentItem: RowLayout {
            spacing: Tokens.s3

            Item {
                id: pillSpinner
                visible: pill.statusIsProgress
                Layout.preferredWidth: Tokens.glyphSm
                Layout.preferredHeight: Tokens.glyphSm
                Layout.alignment: Qt.AlignVCenter
                Accessible.ignored: true

                Repeater {
                    model: 8
                    delegate: Rectangle {
                        id: spinnerDot
                        required property int index
                        readonly property real angle: spinnerDot.index / 8 * 2 * Math.PI
                        readonly property real orbit: pillSpinner.width * 0.36
                        width: Math.max(2, Math.round(pillSpinner.width * 0.18))
                        height: width
                        radius: width / 2
                        color: Theme.playPillPrimary
                        opacity: (spinnerDot.index + 1) / 8
                        x: pillSpinner.width / 2 + Math.cos(spinnerDot.angle) * spinnerDot.orbit - width / 2
                        y: pillSpinner.height / 2 + Math.sin(spinnerDot.angle) * spinnerDot.orbit - height / 2
                    }
                }

                RotationAnimation on rotation {
                    running: pill.statusIsProgress && pill.pillVisible && !Tokens.reducedMotion
                    from: 0
                    to: 360
                    duration: Tokens.durBusy
                    loops: Animation.Infinite
                }
            }

            Rectangle {
                visible: pill.hasStatus && !pill.statusIsProgress
                implicitWidth: Tokens.dotSize
                implicitHeight: Tokens.dotSize
                radius: Tokens.radiusPill
                color: pill.statusMarkColor
                Layout.alignment: Qt.AlignVCenter
                Accessible.ignored: true
            }

            Text {
                text: pill.statusText
                font.pixelSize: Tokens.textDetail
                font.weight: Font.DemiBold
                color: pill.statusTextColor
                elide: Text.ElideRight
                Layout.maximumWidth: Tokens.cardWidth
                Layout.alignment: Qt.AlignVCenter
            }

            Text {
                text: "▾"
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textCaption
                color: Theme.playPillMuted
                Layout.alignment: Qt.AlignVCenter
                Accessible.ignored: true
            }
        }
    }

    Menu {
        id: pillMenu
        x: Math.round((pillButton.width - width) / 2)
        y: pillButton.height + Tokens.s3
        padding: Tokens.s2
        margins: Tokens.s4
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        onOpened: pill.reveal()
        onClosed: pill.reveal()

        background: Rectangle {
            implicitWidth: Math.max(Tokens.menuMinWidth, Tokens.cardMinWidth)
            color: Theme.playPillSurface
            border.width: Theme.highContrast ? 2 : 1
            border.color: Theme.playPillBorder
            radius: Tokens.radiusButton

            layer.enabled: pillMenu.visible && !Theme.highContrast
            layer.effect: MultiEffect {
                shadowEnabled: true
                shadowBlur: Theme.highContrast ? 0.0 : Math.min(1.0, Theme.shadowOverlayBlur / 64.0)
                shadowVerticalOffset: Theme.shadowOverlayY
                shadowColor: Theme.shadowOverlayColor
            }
        }

        // 1. Sound with the screen / Sound here / Sound not supported (omitted when sound plays here).
        MenuItem {
            id: soundItem
            visible: pill.soundAction !== "none"
            height: visible ? implicitHeight : 0
            enabled: pill.soundAction !== "soundNotSupported"
            leftPadding: Tokens.s4
            rightPadding: Tokens.s4
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            implicitHeight: Math.max(Tokens.minTouch,
                                     soundItem.implicitContentHeight
                                     + soundItem.topPadding + soundItem.bottomPadding)

            Accessible.role: Accessible.MenuItem
            Accessible.name: pill.soundAction === "soundWithScreen"
                ? qsTr("Sound with the screen")
                : qsTr("Sound here")
            Accessible.description: pill.soundAction === "soundNotSupported"
                ? qsTr("Sound not supported")
                : ""

            background: Rectangle {
                radius: Tokens.radiusChip
                color: soundItem.highlighted && soundItem.enabled ? Theme.playPillHover : "transparent"
            }

            contentItem: ColumnLayout {
                spacing: Tokens.s1

                Text {
                    text: pill.soundAction === "soundWithScreen"
                          ? qsTr("Sound with the screen")
                          : qsTr("Sound here")
                    font.pixelSize: Tokens.textBase
                    color: soundItem.enabled ? Theme.playPillText : Theme.playPillDisabled
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                Text {
                    visible: pill.soundAction === "soundNotSupported"
                    text: qsTr("Sound not supported")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }

            onTriggered: {
                if (pill.soundAction === "soundWithScreen")
                    pill.soundWithScreenRequested();
                else if (pill.soundAction === "soundHere")
                    pill.soundHereRequested();
            }
        }

        // 2. Picture figures (non-interactive, focusable for screen readers).
        MenuItem {
            id: pictureRow
            visible: pill.pictureFigures.length > 0
            height: visible ? implicitHeight : 0
            leftPadding: Tokens.s4
            rightPadding: Tokens.s4
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            implicitHeight: Math.max(Tokens.minTouch,
                                     pictureRow.implicitContentHeight
                                     + pictureRow.topPadding + pictureRow.bottomPadding)

            Accessible.role: Accessible.StaticText
            Accessible.name: qsTr("Picture")
            Accessible.description: pill.pictureFigures

            background: Rectangle {
                radius: Tokens.radiusChip
                color: "transparent"
            }

            contentItem: ColumnLayout {
                spacing: Tokens.s1

                Text {
                    text: qsTr("Picture")
                    font.pixelSize: Tokens.textCaption
                    color: Theme.playPillMuted
                    Layout.fillWidth: true
                }

                Text {
                    text: pill.pictureFigures
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textMonoDetail
                    font.features: ({ "tnum": 1 })
                    color: Theme.playPillText
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }
        }

        // 3. Full screen / Exit full screen (F11).
        MenuItem {
            id: fullscreenItem
            leftPadding: Tokens.s4
            rightPadding: Tokens.s4
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            implicitHeight: Math.max(Tokens.minTouch,
                                     fullscreenItem.implicitContentHeight
                                     + fullscreenItem.topPadding + fullscreenItem.bottomPadding)

            Accessible.role: Accessible.MenuItem
            Accessible.name: pill.isFullScreen ? qsTr("Exit full screen") : qsTr("Full screen")

            background: Rectangle {
                radius: Tokens.radiusChip
                color: fullscreenItem.highlighted ? Theme.playPillHover : "transparent"
            }

            contentItem: RowLayout {
                spacing: Tokens.s4

                Text {
                    text: pill.isFullScreen ? qsTr("Exit full screen") : qsTr("Full screen")
                    font.pixelSize: Tokens.textBase
                    color: Theme.playPillText
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                Text {
                    text: "F11"
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textMonoDetail
                    color: Theme.playPillMuted
                    Accessible.ignored: true
                }
            }

            onTriggered: pill.toggleFullscreenRequested()
        }

        // 4. Close app (non-Desktop only).
        MenuItem {
            id: closeAppItem
            visible: pill.showCloseApp
            height: visible ? implicitHeight : 0
            leftPadding: Tokens.s4
            rightPadding: Tokens.s4
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            implicitHeight: Math.max(Tokens.minTouch,
                                     closeAppItem.implicitContentHeight
                                     + closeAppItem.topPadding + closeAppItem.bottomPadding)

            Accessible.role: Accessible.MenuItem
            Accessible.name: qsTr("Close app")

            background: Rectangle {
                radius: Tokens.radiusChip
                color: closeAppItem.highlighted ? Theme.playPillHover : "transparent"
            }

            contentItem: Text {
                text: qsTr("Close app")
                font.pixelSize: Tokens.textBase
                color: Theme.playPillText
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }

            onTriggered: pill.closeAppRequested()
        }

        // 5. Stop (stops picture and attached sound, closes Play window).
        MenuItem {
            id: stopItem
            leftPadding: Tokens.s4
            rightPadding: Tokens.s4
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            implicitHeight: Math.max(Tokens.minTouch,
                                     stopItem.implicitContentHeight
                                     + stopItem.topPadding + stopItem.bottomPadding)

            Accessible.role: Accessible.MenuItem
            Accessible.name: qsTr("Stop")

            background: Rectangle {
                radius: Tokens.radiusChip
                color: stopItem.highlighted ? Theme.playPillErrorFill : "transparent"
            }

            contentItem: Text {
                text: qsTr("Stop")
                font.pixelSize: Tokens.textBase
                color: Theme.playPillError
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }

            onTriggered: pill.stopRequested()
        }
    }
}
