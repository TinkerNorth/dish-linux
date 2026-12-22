// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome

DishButton {
    id: disclosure
    required property bool compactMode
    required property string summary
    text: disclosure.compactMode ? qsTr("Expand session controls") : qsTr("Collapse session controls")
    Accessible.description: disclosure.summary
    // Distribution builds support Qt 6.7+. Expose expansion as a toggle.
    Accessible.checkable: true
    Accessible.checked: !disclosure.compactMode
    implicitWidth: Math.max(Tokens.minTouch, disclosure.implicitHeight)
    leftPadding: Tokens.s0
    rightPadding: Tokens.s0

    contentItem: Text {
        text: disclosure.compactMode ? "›" : "‹"
        color: Theme.onSurface
        font.pixelSize: Tokens.textHeading
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        Accessible.ignored: true
    }
    DishToolTip {
        visible: disclosure.hovered || disclosure.visualFocus
        text: disclosure.text
    }
}
