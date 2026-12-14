// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The two-up choice card. Same selection rule as SelectRow; the difference is
// shape, not semantics — a card gives the body room to explain the trade-off.
// ←/→ move AND select among sibling cards.

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

AbstractButton {
    id: control

    property bool selected: false
    property string title: ""
    property string body: ""
    property string badgeText: ""
    property int badgeTone: CapabilityChip.Ok
    property string dotToken: ""
    property bool radioIndicator: true

    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    topPadding: Tokens.s4
    bottomPadding: Tokens.s4
    leftPadding: Tokens.s5
    rightPadding: Tokens.s5

    opacity: control.enabled ? 1.0 : Tokens.disabledOpacity

    Accessible.role: Accessible.RadioButton
    Accessible.checked: control.selected
    Accessible.name: control.title
                     + (control.badgeText.length > 0 ? " · " + control.badgeText : "")
    Accessible.description: control.body

    Keys.onLeftPressed: control.stepSelection(false)
    Keys.onRightPressed: control.stepSelection(true)

    HoverHandler { cursorShape: Qt.PointingHandCursor }

    // Clamped at both ends; the sibling test is structural (same parent,
    // exposes `selected`) so it never escapes the group into the footer.
    function stepSelection(forward) {
        if (!control.enabled)
            return;
        // Indexed through variables, not `item.selected`: the focus chain is
        // typed as a bare Item, so a dotted access would not resolve statically.
        const flag = "selected";
        const sig = "clicked";
        let item = control;
        for (let guard = 0; guard < 64; ++guard) {
            item = item.nextItemInFocusChain(forward);
            if (!item || item === control)
                return;
            if (item.parent === control.parent && typeof item[flag] === "boolean") {
                item.forceActiveFocus(Qt.TabFocusReason);
                item[sig]();
                return;
            }
        }
    }

    background: Face.ControlFace {
        cornerRadius: Tokens.radiusCard
        filled: true
        interactive: true
        selected: control.selected
        hovered: control.hovered
        pressed: control.down
        controlEnabled: control.enabled
        visualFocus: control.visualFocus
        reducedMotion: Tokens.reducedMotion
        transitionDuration: Tokens.durFast
        surfaceColor: Theme.surface
        borderColor: Theme.outlineSubtle
        borderWidth: control.selected ? 1.5 : 1
        selectedFillColor: Theme.primaryFill
        selectedBorderColor: Theme.primary
        disabledBorderColor: Theme.disabledFg
        hoverWashColor: Theme.hoverWash
        pressWashColor: Theme.pressWash
        focusRingColor: Theme.focusRing
    }

    contentItem: RowLayout {
        spacing: Tokens.s5

        RadioMark {
            visible: control.radioIndicator
            selected: control.selected
            enabled: control.enabled
            Layout.alignment: Qt.AlignVCenter
        }

        ColumnLayout {
            spacing: Tokens.s1
            Layout.fillWidth: true

            RowLayout {
                spacing: Tokens.s4
                Layout.fillWidth: true

                StatusDot {
                    visible: control.dotToken.length > 0
                    token: control.dotToken
                    Layout.alignment: Qt.AlignVCenter
                }

                Text {
                    text: control.title
                    color: !control.enabled ? Theme.disabledFg
                         : control.selected ? Theme.primary : Theme.onSurface
                    font.pixelSize: Tokens.textSummary
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                CapabilityChip {
                    text: control.badgeText
                    tone: control.badgeTone
                    visible: control.badgeText.length > 0
                    Layout.alignment: Qt.AlignVCenter
                }
            }

            Text {
                text: control.body
                visible: control.body.length > 0
                color: Theme.mutedStrong
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }
}
