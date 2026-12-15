// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linux Basic face focus ring (D-26, D-76): a 2 px ring drawn 2 px outside
// the control on keyboard visualFocus only, in the desktop's accent lifted to
// >= 3:1 contrast on surface and background.

import QtQuick

Item {
    id: root

    property bool active: false
    property int cornerRadius: 6
    property color ringColor: "transparent"
    property int ringWidth: 2
    property int ringOffset: 2

    anchors.fill: parent
    anchors.margins: -(root.ringOffset + root.ringWidth)
    visible: root.active
    z: 10

    Rectangle {
        anchors.fill: parent
        radius: root.cornerRadius + root.ringOffset
        color: "transparent"
        border.width: root.ringWidth
        border.color: root.ringColor
    }
}
