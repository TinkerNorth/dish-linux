// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linux Basic face button chrome (D-26, D-76): 6 px corners, surface-dim fill
// with 1 px outline-strong edge (muted-strong on tinted status bands), filled
// primary accent, Font.Medium labels, and words-only Configure binding.

import QtQuick

Item {
    id: root

    // Face-owned OS invariants (Windows overrides these in its FluentWinUI3 face).
    readonly property int defaultRadius: 6
    readonly property int labelWeight: Font.Medium
    readonly property bool glyphWithWords: false

    property int cornerRadius: root.defaultRadius
    property bool filled: false
    property bool destructive: false
    property bool onTint: false
    property bool controlEnabled: true
    property bool hovered: false
    property bool pressed: false
    property bool visualFocus: false
    property bool reducedMotion: false
    property int transitionDuration: 120

    property color surfaceDimColor: "transparent"
    property color primaryColor: "transparent"
    property color primaryStrongColor: "transparent"
    property color outlineStrongColor: "transparent"
    property color mutedStrongColor: "transparent"
    property color disabledColor: "transparent"
    property color errorColor: "transparent"
    property color errorFillColor: "transparent"
    property color hoverWashColor: "transparent"
    property color pressWashColor: "transparent"
    property color focusRingColor: "transparent"

    readonly property color baseFill: !root.controlEnabled
                                      ? root.surfaceDimColor
                                      : root.filled
                                        ? (root.pressed || root.hovered ? root.primaryStrongColor
                                                                        : root.primaryColor)
                                        : root.destructive
                                          ? (root.pressed ? Qt.tint(root.surfaceDimColor, root.errorFillColor)
                                             : root.hovered ? root.errorFillColor
                                             : root.surfaceDimColor)
                                          : (root.pressed ? Qt.tint(root.surfaceDimColor, root.pressWashColor)
                                             : root.hovered ? Qt.tint(root.surfaceDimColor, root.hoverWashColor)
                                             : root.surfaceDimColor)

    readonly property color strokeColor: !root.controlEnabled
                                         ? root.disabledColor
                                         : root.filled
                                           ? (root.pressed || root.hovered ? root.primaryStrongColor
                                                                           : root.primaryColor)
                                           : root.destructive
                                             ? root.errorColor
                                             : root.onTint
                                               ? root.mutedStrongColor
                                               : root.outlineStrongColor

    Rectangle {
        anchors.fill: parent
        radius: root.cornerRadius
        color: root.baseFill
        border.width: 1
        border.color: root.strokeColor

        Behavior on color {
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
