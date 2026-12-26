// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// D-94 desktop play surface hosting ScreenVideoItem aspect-fitted over solid
// Theme.pictureGround (#000000). Pointer activity reveals the PlayPill;
// double-clicking toggles native fullscreen; the idle cursor hides in
// fullscreen on the same 3-second timer as the pill.

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome

Rectangle {
    id: surface
    color: Theme.pictureGround

    property bool hideCursor: false

    readonly property bool hasPicture: videoItem.hasFrame
    readonly property int videoWidth: videoItem.videoWidth
    readonly property int videoHeight: videoItem.videoHeight

    signal pointerActivity()
    signal toggleFullscreenRequested()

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

    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: surface.hideCursor ? Qt.BlankCursor : Qt.ArrowCursor
        onPositionChanged: surface.pointerActivity()
        onPressed: surface.pointerActivity()
        onDoubleClicked: surface.toggleFullscreenRequested()
    }
}
