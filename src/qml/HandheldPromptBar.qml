// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HandheldPromptBar — D-100 compact 36 px contextual button prompt bar for
// SteamOS / Gaming Handheld Mode. Dynamically adapts button legends to the
// active controller family (Steam Deck, Xbox, PlayStation, Nintendo).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Rectangle {
    id: promptBar

    property string confirmLabel: qsTr("Select")
    property string backLabel: qsTr("Back")
    property string secondaryLabel: ""
    property string tertiaryLabel: ""
    property bool showTabSwitch: true
    property bool overVideo: false

    readonly property string family: App.controllers.activeGamepadFamily
    // Positional SDL mapping (SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS="0"):
    // South=Confirm (Nintendo B), East=Back (Nintendo A), West=Secondary (Y), North=Tertiary (X).
    readonly property string glyphConfirm: promptBar.family === "playstation" ? "✕"
                                           : promptBar.family === "nintendo" ? "B" : "A"
    readonly property string glyphBack: promptBar.family === "playstation" ? "○"
                                        : promptBar.family === "nintendo" ? "A" : "B"
    readonly property string glyphSecondary: promptBar.family === "playstation" ? "□"
                                             : promptBar.family === "nintendo" ? "Y" : "X"
    readonly property string glyphTertiary: promptBar.family === "playstation" ? "△"
                                            : promptBar.family === "nintendo" ? "X" : "Y"
    readonly property string glyphLb: {
        if (promptBar.family === "playstation" || promptBar.family === "steamDeck")
            return "L1";
        if (promptBar.family === "nintendo")
            return "L";
        return "LB";
    }
    readonly property string glyphRb: {
        if (promptBar.family === "playstation" || promptBar.family === "steamDeck")
            return "R1";
        if (promptBar.family === "nintendo")
            return "R";
        return "RB";
    }

    implicitHeight: Tokens.handheldPromptBar
    color: promptBar.overVideo ? Theme.playPillSurface : Theme.surface

    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 1
        color: promptBar.overVideo ? Theme.playPillBorder : Theme.outline
    }

    component PromptChip: RowLayout {
        id: chip
        required property string badge
        required property string label
        spacing: Tokens.s2
        visible: chip.label.length > 0

        Rectangle {
            implicitWidth: Math.max(Tokens.glyphMd, badgeText.implicitWidth + Tokens.s3)
            implicitHeight: Tokens.glyphMd
            radius: Tokens.radiusChip
            color: promptBar.overVideo ? Theme.playPillHover : Theme.surfaceDim
            border.width: 1
            border.color: promptBar.overVideo ? Theme.playPillBorder : Theme.outlineStrong

            Text {
                id: badgeText
                anchors.centerIn: parent
                text: chip.badge
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textCaption
                font.weight: Font.DemiBold
                color: promptBar.overVideo ? Theme.playPillText : Theme.onSurface
            }
        }

        Label {
            text: chip.label
            font.pixelSize: Tokens.textDetail
            color: promptBar.overVideo ? Theme.playPillMuted : Theme.muted
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Tokens.s6
        anchors.rightMargin: Tokens.s6
        spacing: Tokens.s6

        PromptChip {
            visible: promptBar.showTabSwitch
            badge: promptBar.glyphLb + "/" + promptBar.glyphRb
            label: qsTr("Switch tab")
        }

        Item { Layout.fillWidth: true }

        PromptChip {
            badge: promptBar.glyphSecondary
            label: promptBar.secondaryLabel
        }

        PromptChip {
            badge: promptBar.glyphTertiary
            label: promptBar.tertiaryLabel
        }

        PromptChip {
            badge: promptBar.glyphBack
            label: promptBar.backLabel
        }

        PromptChip {
            badge: promptBar.glyphConfirm
            label: promptBar.confirmLabel
        }
    }
}
