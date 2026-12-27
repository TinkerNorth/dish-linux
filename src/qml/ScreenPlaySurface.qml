// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// D-96 desktop play surface hosting ScreenVideoItem aspect-fitted over solid
// Theme.pictureGround (#000000) for SDR and HDR10 frames. Frame repaints arrive
// directly in C++ via ScreenVideoItem::notifyActiveItems() with zero per-frame
// QML JS hops. Passive pointer movement ONLY unhides an idle fullscreen cursor
// on a 4-second timer and NEVER reveals overlay chrome; single-click on the
// picture toggles the command overlay (debounced cleanly against double-click
// fullscreen).

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome

Rectangle {
    id: surface
    color: Theme.pictureGround

    property bool hideCursor: false
    property int singleClickDebounceMs: 220

    readonly property bool hasPicture: videoItem.hasFrame
    readonly property int videoWidth: videoItem.videoWidth
    readonly property int videoHeight: videoItem.videoHeight

    signal cursorActivity()
    signal pointerPressed()
    signal pictureSingleClicked()
    signal toggleFullscreenRequested()

    ScreenVideoItem {
        id: videoItem
        anchors.fill: parent
    }

    Timer {
        id: singleClickTimer
        interval: Math.max(0, surface.singleClickDebounceMs)
        repeat: false
        onTriggered: surface.pictureSingleClicked()
    }

    MouseArea {
        id: surfaceMouse
        objectName: "playSurfaceMouse"
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: surface.hideCursor ? Qt.BlankCursor : Qt.ArrowCursor
        onPositionChanged: surface.cursorActivity()
        onPressed: {
            surface.pointerPressed();
            surface.cursorActivity();
        }
        onClicked: {
            if (surface.singleClickDebounceMs <= 0)
                surface.pictureSingleClicked();
            else
                singleClickTimer.restart();
        }
        onDoubleClicked: {
            singleClickTimer.stop();
            surface.toggleFullscreenRequested();
        }
    }
}
