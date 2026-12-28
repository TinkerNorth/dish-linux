// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayStatusBanner — D-96 floating status banner rendered top-center over the
// desktop Play surface strictly for abnormal or in-flight conditions. Completely
// invisible during healthy live streaming video.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

Item {
    id: banner

    property bool appStarting: false
    property bool hasFirstFrame: false
    property bool viewerStalled: false
    property bool cannotCapture: false
    property bool closingApp: false
    property bool appStillRunning: false
    property string stillRunningAppName: ""
    property bool soundFailedTransient: false
    property bool soundOffTransient: false
    property string reconfigureStatus: "" // "" | "applying" | "switching"
    property string reconfigureNotice: ""

    signal forceCloseRequested()
    signal dismissStillRunningRequested()

    // Strict D-96/D-103 status banner priority ladder (never reports slow decoder `behind`):
    //   starting -> stoppedResponding -> screenNotAvailable -> closing ->
    //   stillRunning -> switching -> applying -> reconfigureNotice ->
    //   couldNotPlaySound -> soundOff -> idle.
    readonly property string statusKey: {
        if (banner.appStarting || !banner.hasFirstFrame)
            return "starting";
        if (banner.viewerStalled)
            return "stoppedResponding";
        if (banner.cannotCapture)
            return "screenNotAvailable";
        if (banner.closingApp)
            return "closing";
        if (banner.appStillRunning)
            return "stillRunning";
        if (banner.reconfigureStatus === "switching")
            return "switching";
        if (banner.reconfigureStatus === "applying")
            return "applying";
        if (banner.reconfigureNotice.length > 0)
            return "reconfigureNotice";
        if (banner.soundFailedTransient)
            return "couldNotPlaySound";
        if (banner.soundOffTransient)
            return "soundOff";
        return "idle";
    }

    readonly property bool hasStatus: banner.statusKey !== "idle"
    readonly property bool isProgress: banner.statusKey === "starting"
                                       || banner.statusKey === "closing"
                                       || banner.statusKey === "applying"
                                       || banner.statusKey === "switching"
    readonly property bool isStillRunning: banner.statusKey === "stillRunning"

    readonly property string statusText: {
        if (banner.statusKey === "starting")
            return qsTr("Starting…");
        if (banner.statusKey === "stoppedResponding")
            return qsTr("Stopped responding");
        if (banner.statusKey === "screenNotAvailable")
            return qsTr("Screen not available");
        if (banner.statusKey === "closing")
            return qsTr("Closing…");
        if (banner.statusKey === "stillRunning") {
            return banner.stillRunningAppName.length > 0
                ? qsTr("%1 is still running.").arg(banner.stillRunningAppName)
                : qsTr("Still running");
        }
        if (banner.statusKey === "applying")
            return qsTr("Applying…");
        if (banner.statusKey === "switching")
            return qsTr("Switching…");
        if (banner.statusKey === "reconfigureNotice")
            return banner.reconfigureNotice;
        if (banner.statusKey === "couldNotPlaySound")
            return qsTr("Couldn’t play the sound");
        if (banner.statusKey === "soundOff")
            return qsTr("Sound off");
        return "";
    }

    readonly property color statusMarkColor: {
        if (banner.statusKey === "stoppedResponding"
            || banner.statusKey === "screenNotAvailable"
            || banner.statusKey === "stillRunning")
            return Theme.playPillWarning;
        return Theme.playPillMuted;
    }

    readonly property color statusTextColor: {
        if (banner.statusKey === "stoppedResponding"
            || banner.statusKey === "screenNotAvailable"
            || banner.statusKey === "stillRunning")
            return Theme.playPillWarning;
        if (banner.statusKey === "couldNotPlaySound" || banner.statusKey === "soundOff")
            return Theme.playPillMuted;
        return Theme.playPillText;
    }

    implicitWidth: capsule.implicitWidth
    implicitHeight: capsule.implicitHeight

    opacity: banner.hasStatus ? 1.0 : 0.0
    visible: opacity > 0.0
    // Non-blocking except when the inline Force close / dismiss controls are up.
    enabled: banner.isStillRunning

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Accessible.role: Accessible.AlertMessage
    Accessible.name: banner.statusText

    Rectangle {
        id: capsule
        anchors.centerIn: parent
        implicitWidth: contentRow.implicitWidth + Tokens.s8
        implicitHeight: Math.max(Tokens.minTouch, contentRow.implicitHeight + Tokens.s4)
        radius: Tokens.radiusPill
        color: Theme.playPillSurface
        border.width: Theme.highContrast ? 2 : 1
        border.color: Theme.playPillBorder

        layer.enabled: banner.hasStatus && !Theme.highContrast
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Theme.highContrast ? 0.0 : Math.min(1.0, Theme.shadowFloatingBlur / 64.0)
            shadowVerticalOffset: Theme.shadowFloatingY
            shadowColor: Theme.shadowFloatingColor
        }

        RowLayout {
            id: contentRow
            anchors.centerIn: parent
            spacing: Tokens.s3

            Item {
                id: bannerSpinner
                visible: banner.isProgress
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
                        readonly property real orbit: bannerSpinner.width * 0.36
                        width: Math.max(2, Math.round(bannerSpinner.width * 0.18))
                        height: width
                        radius: width / 2
                        color: Theme.playPillPrimary
                        opacity: (spinnerDot.index + 1) / 8
                        x: bannerSpinner.width / 2 + Math.cos(spinnerDot.angle) * spinnerDot.orbit - width / 2
                        y: bannerSpinner.height / 2 + Math.sin(spinnerDot.angle) * spinnerDot.orbit - height / 2
                    }
                }

                RotationAnimation on rotation {
                    running: banner.isProgress && banner.visible && !Tokens.reducedMotion
                    from: 0
                    to: 360
                    duration: Tokens.durBusy
                    loops: Animation.Infinite
                }
            }

            Rectangle {
                visible: banner.hasStatus && !banner.isProgress
                implicitWidth: Tokens.dotSize
                implicitHeight: Tokens.dotSize
                radius: Tokens.radiusPill
                color: banner.statusMarkColor
                Layout.alignment: Qt.AlignVCenter
                Accessible.ignored: true
            }

            Text {
                objectName: "playBannerStatusText"
                text: banner.statusText
                font.pixelSize: Tokens.textDetail
                font.weight: Font.DemiBold
                color: banner.statusTextColor
                elide: Text.ElideRight
                Layout.maximumWidth: Tokens.cardWidth
                Layout.alignment: Qt.AlignVCenter
            }

            AbstractButton {
                id: forceCloseBtn
                objectName: "playBannerForceCloseButton"
                visible: banner.isStillRunning
                leftPadding: Tokens.s4
                rightPadding: Tokens.s4
                topPadding: Tokens.s1
                bottomPadding: Tokens.s1
                implicitHeight: Math.max(Tokens.minTouch - Tokens.s2,
                                         forceLabel.implicitHeight + forceCloseBtn.topPadding
                                         + forceCloseBtn.bottomPadding)
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus

                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Force close")

                onClicked: banner.forceCloseRequested()

                background: Item {
                    Rectangle {
                        anchors.fill: parent
                        radius: Tokens.radiusButton
                        color: forceCloseBtn.hovered ? Theme.playPillErrorFill : "transparent"
                        border.width: 1
                        border.color: Theme.playPillError
                    }
                    Face.FocusFace {
                        active: forceCloseBtn.visualFocus
                        cornerRadius: Tokens.radiusButton
                        ringColor: Theme.playPillError
                    }
                }

                contentItem: Text {
                    id: forceLabel
                    text: qsTr("Force close")
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                    color: Theme.playPillError
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }

            AbstractButton {
                id: dismissBtn
                objectName: "playBannerDismissButton"
                visible: banner.isStillRunning
                implicitWidth: Tokens.minTouch - Tokens.s2
                implicitHeight: Tokens.minTouch - Tokens.s2
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus

                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Dismiss")

                onClicked: banner.dismissStillRunningRequested()

                background: Item {
                    Rectangle {
                        anchors.fill: parent
                        radius: Tokens.radiusChip
                        color: dismissBtn.hovered ? Theme.playPillHover : "transparent"
                    }
                    Face.FocusFace {
                        active: dismissBtn.visualFocus
                        cornerRadius: Tokens.radiusChip
                        ringColor: Theme.playPillPrimary
                    }
                }

                contentItem: Text {
                    text: "×"
                    font.pixelSize: Tokens.textBase
                    color: Theme.playPillMuted
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}
