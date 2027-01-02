// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The updater's one piece of chrome: a header control that exists only while
// there is something to say. Disabled, idle, up-to-date, checking and failed
// render NOTHING — a check is silent by requirement and a failure is a Settings
// matter — so a build that never sees an update is visually identical to one
// with no updater at all.

import QtQuick
import QtQuick.Controls
import QtQuick.Shapes
import Dish.Chrome
import "kit" as Kit

AbstractButton {
    id: pill

    visible: !App.settings.runningInFlatpak && App.updates.updatePhase === "available"

    readonly property color glyphColor: App.updates.updateRequired ? Theme.warning : Theme.primary

    readonly property string stateText: qsTr("Update available: Dish %1").arg(App.updates.updateVersion)

    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    Accessible.role: Accessible.Button
    Accessible.name: pill.stateText

    onClicked: popover.opened ? popover.close() : popover.open()

    background: Rectangle {
        radius: Tokens.radiusChip
        color: pill.hovered ? Theme.primaryHover : "transparent"
        border.width: pill.visualFocus ? 1 : 0
        border.color: Theme.primary

        Rectangle {
            visible: pill.visualFocus
            anchors.fill: parent
            anchors.margins: -Tokens.s1
            radius: Tokens.radiusChip + Tokens.s1
            color: "transparent"
            border.width: 2
            border.color: Theme.focusRing
        }
    }

    contentItem: Item {
        id: glyphCell

        // An arrow leaving a tray: Dish points at the release, it never
        // installs one.
        Shape {
            id: glyphShape
            anchors.fill: parent
            antialiasing: true
            preferredRendererType: Shape.CurveRenderer
            readonly property real cx: glyphShape.width / 2
            readonly property real cy: glyphShape.height / 2

            ShapePath {
                fillColor: "transparent"
                strokeColor: pill.glyphColor
                strokeWidth: 1.4
                capStyle: ShapePath.RoundCap
                joinStyle: ShapePath.RoundJoin
                startX: glyphShape.cx
                startY: glyphShape.cy + 1
                PathLine { x: glyphShape.cx; y: glyphShape.cy - 6 }
                PathMove { x: glyphShape.cx - 3.5; y: glyphShape.cy - 2.5 }
                PathLine { x: glyphShape.cx; y: glyphShape.cy - 6 }
                PathLine { x: glyphShape.cx + 3.5; y: glyphShape.cy - 2.5 }
                PathMove { x: glyphShape.cx - 5; y: glyphShape.cy + 2.5 }
                PathLine { x: glyphShape.cx - 5; y: glyphShape.cy + 5 }
                PathLine { x: glyphShape.cx + 5; y: glyphShape.cy + 5 }
                PathLine { x: glyphShape.cx + 5; y: glyphShape.cy + 2.5 }
            }
        }

        // The one arrival moment: a single rise plus one scale pulse when an
        // update first appears, then static forever. Never loops.
        SequentialAnimation {
            id: arriveAnimation
            running: false
            NumberAnimation {
                target: glyphCell
                property: "y"
                from: Tokens.s2
                to: 0
                duration: Tokens.durFast
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                target: glyphCell
                property: "scale"
                from: 1.0
                to: 1.12
                duration: Tokens.durFast
                easing.type: Easing.OutQuad
            }
            NumberAnimation {
                target: glyphCell
                property: "scale"
                from: 1.12
                to: 1.0
                duration: Tokens.durNormal
                easing.type: Easing.OutBack
            }
        }
    }

    onVisibleChanged: {
        if (pill.visible && !Tokens.reducedMotion)
            arriveAnimation.restart();
    }

    // 7px, smaller than the 10px StatusDot default: this is a badge on a glyph,
    // not a status row's dot. Warning tone when the running build is no longer
    // supported.
    Kit.StatusDot {
        visible: App.updates.updateRequired
        token: "warning"
        width: 7
        height: 7
        x: pill.width / 2 + Tokens.s3
        y: pill.height / 2 - Tokens.s5
    }

    // Declared, never attached — see DishToolTip in QML_UI_KIT.md.
    Kit.DishToolTip {
        id: pillTip
        visible: pill.hovered && !popover.opened
        delay: 500
        text: pill.stateText
        y: pill.height + Tokens.s2
    }

    UpdatePopover {
        id: popover
        y: pill.height + Tokens.s1
        x: pill.width - width
    }
}
