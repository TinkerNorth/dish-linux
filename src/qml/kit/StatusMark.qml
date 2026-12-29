// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shape + color status indicator so status never relies on color alone
// (WCAG 1.4.1):
//   - "success" | "primary": filled circle with contrast edge
//   - "muted"   | "offline": hollow ring
//   - "warning":             rotated diamond
//   - "error":               filled square with inner cross

import QtQuick
import Dish.Chrome

Item {
    id: mark

    property string token: "muted"

    readonly property color tone: mark.token === "success" ? Theme.success
                                : mark.token === "warning" ? Theme.warning
                                : mark.token === "primary" ? Theme.primary
                                : mark.token === "error" ? Theme.error
                                : Theme.muted

    implicitWidth: 12
    implicitHeight: 12
    Accessible.ignored: true

    // Online / active / primary: filled circle with darker border.
    Rectangle {
        visible: mark.token === "success" || mark.token === "primary"
        anchors.centerIn: parent
        width: 10
        height: 10
        radius: width / 2
        color: mark.tone
        border.width: 1
        border.color: Qt.darker(mark.tone, 1.4)
    }

    // Offline / saved / muted: hollow ring.
    Rectangle {
        visible: mark.token !== "success" && mark.token !== "primary"
                 && mark.token !== "warning" && mark.token !== "error"
        anchors.centerIn: parent
        width: 10
        height: 10
        radius: width / 2
        color: "transparent"
        border.width: 2
        border.color: mark.tone
    }

    // Warning: 45-degree diamond.
    Rectangle {
        visible: mark.token === "warning"
        anchors.centerIn: parent
        width: 8
        height: 8
        radius: 1
        rotation: 45
        antialiasing: true
        color: mark.tone
        border.width: 1
        border.color: Qt.darker(mark.tone, 1.4)
    }

    // Error: rounded square with contrasting cross.
    Rectangle {
        visible: mark.token === "error"
        anchors.centerIn: parent
        width: 11
        height: 11
        radius: 2
        color: mark.tone
        border.width: 1
        border.color: Qt.darker(mark.tone, 1.4)

        Rectangle {
            anchors.centerIn: parent
            width: 7
            height: 2
            rotation: 45
            antialiasing: true
            color: Theme.onPrimary
        }
        Rectangle {
            anchors.centerIn: parent
            width: 7
            height: 2
            rotation: -45
            antialiasing: true
            color: Theme.onPrimary
        }
    }
}
