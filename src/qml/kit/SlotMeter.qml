// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Adaptive PC slot occupancy meter (D-75):
//   maxSlots <= 4  -> discrete 6 px rounded segments with 2 px gap
//   maxSlots >= 5  -> proportional contiguous 6 px rounded bar (5..16 slots)
// The bar itself is decorative; the caller supplies spoken slot text.

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome

Item {
    id: meter

    property int maxSlots: 4
    property int yourSlots: 0
    property int otherSlots: 0
    property bool blocked: false

    readonly property int safeMax: Math.max(1, Math.min(16, meter.maxSlots))
    readonly property int safeYours: Math.max(0, Math.min(meter.safeMax, meter.yourSlots))
    readonly property int safeOthers: Math.max(0, Math.min(meter.safeMax - meter.safeYours, meter.otherSlots))
    readonly property bool discrete: meter.safeMax <= 4
    readonly property color yoursColor: meter.blocked ? Theme.warning : Theme.primary
    readonly property color emptyStroke: Theme.highContrast ? Theme.outlineStrong : Theme.outline

    implicitWidth: 64
    implicitHeight: 6
    Accessible.ignored: true

    // Discrete pip mode (maxSlots <= 4)
    Row {
        visible: meter.discrete
        anchors.fill: parent
        spacing: Tokens.s1

        Repeater {
            model: meter.discrete ? meter.safeMax : 0
            delegate: Rectangle {
                id: pip
                required property int index
                readonly property bool isYours: pip.index < meter.safeYours
                readonly property bool isOther: !pip.isYours && pip.index < (meter.safeYours + meter.safeOthers)

                width: Math.max(4, (meter.width - (meter.safeMax - 1) * Tokens.s1) / meter.safeMax)
                height: meter.height
                radius: Tokens.radiusBar
                color: pip.isYours ? meter.yoursColor
                     : pip.isOther ? Theme.mutedStrong
                     : Theme.surfaceDim
                border.width: (!pip.isYours && !pip.isOther) ? 1 : 0
                border.color: meter.emptyStroke
            }
        }
    }

    // Proportional continuous bar mode (5 <= maxSlots <= 16)
    Rectangle {
        visible: !meter.discrete
        anchors.fill: parent
        radius: Tokens.radiusBar
        color: Theme.surfaceDim
        border.width: 1
        border.color: meter.emptyStroke
        clip: true

        Rectangle {
            id: yoursFill
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Math.round(parent.width * (meter.safeYours / meter.safeMax))
            radius: Tokens.radiusBar
            color: meter.yoursColor
        }

        Rectangle {
            anchors.left: yoursFill.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Math.round(parent.width * (meter.safeOthers / meter.safeMax))
            color: Theme.mutedStrong
        }
    }
}
