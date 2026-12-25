// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Clean Play Surface QML seam hosting ScreenVideoItem over Theme.pictureGround
// (#000000). Part 1 renders live decoded video aspect-fitted with a minimal
// status/Stop bar; D-94 Part 2 drops the dedicated desktop Play window chrome,
// auto-hiding Play pill, F11 fullscreen and sentence-case menu directly onto
// this component with zero media/renderer refactoring.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Rectangle {
    id: surface
    color: Theme.pictureGround

    signal stopRequested()

    readonly property bool hasPicture: videoItem.hasFrame

    Connections {
        target: App
        function onScreenFrameAvailable() {
            videoItem.notifyFrameAvailable();
        }
    }

    ScreenVideoItem {
        id: videoItem
        anchors.fill: parent
    }

    // Minimal Part 1 floating status + Stop bar (seam for D-94 Play pill).
    Rectangle {
        id: topBar
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: Tokens.s6
        radius: Tokens.radiusPill
        color: Theme.surfaceFloating
        border.width: 1
        border.color: Theme.outlineStrong
        implicitWidth: barRow.implicitWidth + (Tokens.s6 * 2)
        implicitHeight: Math.max(Tokens.minTouch, barRow.implicitHeight + (Tokens.s2 * 2))

        RowLayout {
            id: barRow
            anchors.centerIn: parent
            spacing: Tokens.s4

            Kit.LoadingSpinner {
                visible: !videoItem.hasFrame || App.playSurfaceStatus.length > 0
                running: visible
                Layout.preferredWidth: Tokens.glyphSm
                Layout.preferredHeight: Tokens.glyphSm
            }

            Label {
                text: App.playSurfaceTitle
                color: Theme.onSurface
                font.pixelSize: Tokens.textDetail
                font.weight: Font.DemiBold
            }

            Label {
                visible: App.playSurfaceStatus.length > 0 || !videoItem.hasFrame
                text: App.playSurfaceStatus.length > 0
                      ? App.playSurfaceStatus
                      : qsTr("Starting…")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
            }

            Label {
                visible: videoItem.hasFrame && App.playSurfaceStats.length > 0
                text: App.playSurfaceStats
                color: Theme.muted
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textDetail
                font.features: ({ "tnum": 1 })
            }

            Kit.OutlineButton {
                size: Kit.DishButton.Small
                text: qsTr("Stop")
                onClicked: surface.stopRequested()
            }
        }
    }
}
