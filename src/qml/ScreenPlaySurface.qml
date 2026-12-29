// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Desktop & Handheld Play surface hosting ScreenVideoItem aspect-fitted over
// solid Theme.pictureGround (#000000) for SDR and HDR10 frames.
//   - Game Mode (default for games): single-click toggles the command overlay
//     (debounced cleanly against double-click fullscreen); passive cursor motion
//     never reveals chrome.
//   - Desktop Mode (D-99): pointer movement, all 5 mouse buttons, and vertical
//     + horizontal scroll forward seamlessly to the remote PC. Summon the
//     overlay via Ctrl+Shift+O, top-edge hotzone, Hold Esc 1.2 s, or gamepad chord.

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome

Rectangle {
    id: surface
    color: Theme.pictureGround

    property bool hideCursor: false
    property bool desktopMode: false
    property bool overlayOpen: false
    property int singleClickDebounceMs: 220

    property real lastNormX: 0.5
    property real lastNormY: 0.5
    property int currentButtonMask: 0
    property real wheelAccumY: 0.0
    property real wheelAccumX: 0.0

    readonly property bool hasPicture: videoItem.hasFrame
    readonly property int videoWidth: videoItem.videoWidth
    readonly property int videoHeight: videoItem.videoHeight
    // DESK-EDGE-21: Pointer forwarding activates in Desktop Mode OR whenever
    // FPS pointer lock is active in Game Mode, and suspends while Play chrome is open.
    readonly property bool forwardPointer: (surface.desktopMode || App.play.input.pointerLocked)
                                           && !surface.overlayOpen

    signal cursorActivity()
    signal pointerPressed()
    signal pictureSingleClicked()
    signal toggleFullscreenRequested()
    signal summonOverlayRequested()

    function clampNorm(val, span) {
        if (span <= 0)
            return 0.5;
        return Math.max(0.0, Math.min(1.0, val / span));
    }

    function mapNormX(px) {
        const rect = videoItem.videoRect;
        if (rect && rect.width > 0)
            return surface.clampNorm(px - rect.x, rect.width);
        return surface.clampNorm(px, surface.width);
    }

    function mapNormY(py) {
        const rect = videoItem.videoRect;
        if (rect && rect.height > 0)
            return surface.clampNorm(py - rect.y, rect.height);
        return surface.clampNorm(py, surface.height);
    }

    function syncRemoteCursor() {
        if (surface.forwardPointer && !surface.hideCursor)
            videoItem.applyRemoteCursorTo(surfaceMouse);
        else
            videoItem.clearRemoteCursor(surfaceMouse);
    }

    onForwardPointerChanged: surface.syncRemoteCursor()
    onHideCursorChanged: surface.syncRemoteCursor()

    function qtButtonsToMask(buttons) {
        let mask = 0;
        if (buttons & Qt.LeftButton)
            mask |= 1;
        if (buttons & Qt.RightButton)
            mask |= 2;
        if (buttons & Qt.MiddleButton)
            mask |= 4;
        if (buttons & Qt.BackButton)
            mask |= 8;
        if (buttons & Qt.ForwardButton)
            mask |= 16;
        return mask;
    }

    function qtButtonToMoonlight(button) {
        if (button === Qt.LeftButton)
            return 1;
        if (button === Qt.MiddleButton)
            return 2;
        if (button === Qt.RightButton)
            return 3;
        if (button === Qt.BackButton)
            return 4;
        if (button === Qt.ForwardButton)
            return 5;
        return 1;
    }

    ScreenVideoItem {
        id: videoItem
        anchors.fill: parent
        onRemoteCursorRevisionChanged: surface.syncRemoteCursor()
        onHasRemoteCursorChanged: surface.syncRemoteCursor()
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
        acceptedButtons: surface.forwardPointer
            ? (Qt.LeftButton | Qt.RightButton | Qt.MiddleButton | Qt.BackButton | Qt.ForwardButton)
            : Qt.LeftButton
        cursorShape: (surface.hideCursor || App.play.input.pointerLocked) ? Qt.BlankCursor : Qt.ArrowCursor

        onPositionChanged: function (mouse) {
            surface.cursorActivity();
            if (!surface.forwardPointer || App.play.input.pointerLocked)
                return;
            surface.lastNormX = surface.mapNormX(mouse.x);
            surface.lastNormY = surface.mapNormY(mouse.y);
            surface.currentButtonMask = surface.qtButtonsToMask(mouse.buttons);
            App.play.input.sendPlayPointerAbs(surface.lastNormX, surface.lastNormY,
                                   surface.currentButtonMask, 0, 0);
        }

        onPressed: function (mouse) {
            surface.pointerPressed();
            surface.cursorActivity();
            if (!surface.forwardPointer)
                return;
            const prevMask = surface.currentButtonMask;
            const nextMask = surface.qtButtonsToMask(mouse.buttons);
            surface.lastNormX = surface.mapNormX(mouse.x);
            surface.lastNormY = surface.mapNormY(mouse.y);
            if (!App.play.input.pointerLocked)
                App.play.input.sendPlayPointerAbs(surface.lastNormX, surface.lastNormY, prevMask, 0, 0);
            surface.currentButtonMask = nextMask;
            App.play.input.sendPlayMouseButton(surface.currentButtonMask, true,
                                    surface.qtButtonToMoonlight(mouse.button));
        }

        onReleased: function (mouse) {
            const nextMask = surface.qtButtonsToMask(mouse.buttons);
            if (!surface.forwardPointer && surface.currentButtonMask === 0)
                return;
            surface.lastNormX = surface.mapNormX(mouse.x);
            surface.lastNormY = surface.mapNormY(mouse.y);
            surface.currentButtonMask = nextMask;
            App.play.input.sendPlayMouseButton(surface.currentButtonMask, false,
                                    surface.qtButtonToMoonlight(mouse.button));
        }

        onWheel: function (wheel) {
            if (!surface.forwardPointer)
                return;
            surface.wheelAccumY += wheel.angleDelta.y;
            surface.wheelAccumX += wheel.angleDelta.x;
            const dy = Math.trunc(surface.wheelAccumY / 120);
            const dx = Math.trunc(surface.wheelAccumX / 120);
            surface.wheelAccumY -= dy * 120;
            surface.wheelAccumX -= dx * 120;
            if (dy !== 0 || dx !== 0) {
                if (App.play.input.pointerLocked) {
                    App.play.input.sendPlayPointerRel(0, 0, surface.currentButtonMask, dy, dx);
                } else {
                    App.play.input.sendPlayPointerAbs(surface.lastNormX, surface.lastNormY,
                                           surface.currentButtonMask, dy, dx);
                }
            }
            wheel.accepted = true;
        }

        onClicked: {
            if (surface.forwardPointer || App.play.input.pointerLocked)
                return;
            if (surface.singleClickDebounceMs <= 0)
                surface.pictureSingleClicked();
            else
                singleClickTimer.restart();
        }

        onDoubleClicked: {
            if (surface.forwardPointer || App.play.input.pointerLocked)
                return;
            singleClickTimer.stop();
            surface.toggleFullscreenRequested();
        }
    }

    // Desktop Mode thin 4 px top-edge reveal hotzone so mouse users can summon
    // the command overlay without colliding with remote window clicks.
    MouseArea {
        id: desktopTopHotzone
        visible: surface.forwardPointer
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Tokens.s2
        hoverEnabled: true
        onClicked: surface.summonOverlayRequested()
    }
}
