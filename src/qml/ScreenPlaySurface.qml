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

    readonly property bool hasPicture: videoItem.hasFrame
    readonly property int videoWidth: videoItem.videoWidth
    readonly property int videoHeight: videoItem.videoHeight
    readonly property bool forwardPointer: surface.desktopMode && !surface.overlayOpen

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
        onRemoteCursorRevisionChanged: {
            if (surface.forwardPointer && !surface.hideCursor)
                videoItem.applyRemoteCursorTo(surfaceMouse);
        }
        onHasRemoteCursorChanged: {
            if (surface.forwardPointer && !surface.hideCursor)
                videoItem.applyRemoteCursorTo(surfaceMouse);
        }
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
        cursorShape: surface.hideCursor ? Qt.BlankCursor : Qt.ArrowCursor

        onPositionChanged: function (mouse) {
            surface.cursorActivity();
            if (!surface.forwardPointer)
                return;
            surface.lastNormX = surface.clampNorm(mouse.x, surface.width);
            surface.lastNormY = surface.clampNorm(mouse.y, surface.height);
            surface.currentButtonMask = surface.qtButtonsToMask(mouse.buttons);
            App.sendPlayPointerAbs(surface.lastNormX, surface.lastNormY,
                                   surface.currentButtonMask, 0, 0);
        }

        onPressed: function (mouse) {
            surface.pointerPressed();
            surface.cursorActivity();
            if (!surface.forwardPointer)
                return;
            surface.lastNormX = surface.clampNorm(mouse.x, surface.width);
            surface.lastNormY = surface.clampNorm(mouse.y, surface.height);
            surface.currentButtonMask = surface.qtButtonsToMask(mouse.buttons);
            App.sendPlayPointerAbs(surface.lastNormX, surface.lastNormY,
                                   surface.currentButtonMask, 0, 0);
            App.sendPlayMouseButton(surface.currentButtonMask, true,
                                    surface.qtButtonToMoonlight(mouse.button));
        }

        onReleased: function (mouse) {
            if (!surface.forwardPointer)
                return;
            surface.lastNormX = surface.clampNorm(mouse.x, surface.width);
            surface.lastNormY = surface.clampNorm(mouse.y, surface.height);
            surface.currentButtonMask = surface.qtButtonsToMask(mouse.buttons);
            App.sendPlayMouseButton(surface.currentButtonMask, false,
                                    surface.qtButtonToMoonlight(mouse.button));
        }

        onWheel: function (wheel) {
            if (!surface.forwardPointer)
                return;
            const dy = Math.round(wheel.angleDelta.y / 120);
            const dx = Math.round(wheel.angleDelta.x / 120);
            if (dy !== 0 || dx !== 0) {
                App.sendPlayPointerAbs(surface.lastNormX, surface.lastNormY,
                                       surface.currentButtonMask, dy, dx);
            }
            wheel.accepted = true;
        }

        onClicked: {
            if (surface.forwardPointer)
                return;
            if (surface.singleClickDebounceMs <= 0)
                surface.pictureSingleClicked();
            else
                singleClickTimer.restart();
        }

        onDoubleClicked: {
            if (surface.forwardPointer)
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
