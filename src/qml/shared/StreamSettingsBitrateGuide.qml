// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome

Rectangle {
    id: guideBox

    required property color guideBgColor
    required property color borderColor
    required property color headingColor
    required property color mutedColor

    Layout.fillWidth: true
    implicitHeight: guideCol.implicitHeight + Tokens.s6
    radius: Tokens.radiusButton
    color: guideBox.guideBgColor
    border.width: 1
    border.color: guideBox.borderColor

    ColumnLayout {
        id: guideCol
        anchors.fill: parent
        anchors.margins: Tokens.s3
        spacing: Tokens.s1

        Text {
            text: qsTranslate("StreamSettingsEditor",
                              "Auto: Adapts live from 2 to 150 Mbps based on resolution, frame rate, codec, and network headroom (Moonlight picks a fixed target).")
            font.pixelSize: Tokens.textCaption
            color: guideBox.headingColor
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Text {
            text: qsTranslate("StreamSettingsEditor",
                              "5 to 20 Mbps: Weak or busy Wi-Fi and cellular links (720p to 1080p at 60 Hz).")
            font.pixelSize: Tokens.textCaption
            color: guideBox.mutedColor
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Text {
            text: qsTranslate("StreamSettingsEditor",
                              "35 to 80 Mbps: Everyday to fast Wi-Fi 6 (1080p at 120 Hz or 1440p at 60 to 120 Hz).")
            font.pixelSize: Tokens.textCaption
            color: guideBox.mutedColor
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Text {
            text: qsTranslate("StreamSettingsEditor",
                              "100 to 150 Mbps: Fast Wi-Fi or Gigabit Ethernet (1440p at 144 Hz or 4K at 60 to 120 Hz HDR).")
            font.pixelSize: Tokens.textCaption
            color: guideBox.mutedColor
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Text {
            text: qsTranslate("StreamSettingsEditor",
                              "200 to 250 Mbps: Wired LAN headroom above Auto's 150 Mbps cap for 4K at 120 to 240 Hz, HDR, or 4:4:4.")
            font.pixelSize: Tokens.textCaption
            color: guideBox.mutedColor
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }
}
