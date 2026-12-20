// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linux Basic face surface and control frame (D-26, D-47, D-76): draws cards,
// inputs, menus, and selectable surfaces with Dish's roles and Linux's 2 px
// accent focus ring.

import QtQuick

Item {
    id: root

    readonly property int controlRadius: 6
    readonly property int cardRadius: 8

    property int cornerRadius: root.cardRadius
    property bool filled: true
    property bool interactive: false
    property bool hovered: false
    property bool pressed: false
    property bool selected: false
    property bool hasError: false
    property bool controlEnabled: true
    property bool visualFocus: false
    property bool activeFocusBorder: false
    property real borderWidth: 1
    property bool reducedMotion: false
    property int transitionDuration: 120

    property color surfaceColor: "transparent"
    property color borderColor: "transparent"
    property color selectedFillColor: "transparent"
    property color selectedBorderColor: "transparent"
    property color errorBorderColor: "transparent"
    property color disabledBorderColor: "transparent"
    property color hoverWashColor: "transparent"
    property color pressWashColor: "transparent"
    property color focusRingColor: "transparent"

    readonly property color resolvedFill: !root.filled
                                          ? "transparent"
                                          : root.selected
                                            ? Qt.tint(root.surfaceColor, root.selectedFillColor)
                                            : (root.interactive && root.pressed)
                                              ? Qt.tint(root.surfaceColor, root.pressWashColor)
                                              : (root.interactive && root.hovered)
                                                ? Qt.tint(root.surfaceColor, root.hoverWashColor)
                                                : root.surfaceColor

    readonly property color resolvedBorder: !root.controlEnabled
                                            ? root.disabledBorderColor
                                            : root.hasError
                                              ? root.errorBorderColor
                                              : (root.selected || root.activeFocusBorder)
                                                ? root.selectedBorderColor
                                                : root.borderColor

    Rectangle {
        anchors.fill: parent
        radius: root.cornerRadius
        color: root.resolvedFill
        border.width: root.borderWidth
        border.color: root.resolvedBorder

        Behavior on color {
            enabled: !root.reducedMotion
            ColorAnimation { duration: root.transitionDuration }
        }

        Behavior on border.color {
            enabled: !root.reducedMotion
            ColorAnimation { duration: root.transitionDuration }
        }
    }

    FocusFace {
        active: root.visualFocus
        cornerRadius: root.cornerRadius
        ringColor: root.focusRingColor
    }
}
