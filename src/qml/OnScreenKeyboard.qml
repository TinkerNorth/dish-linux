// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// OnScreenKeyboard — D-99/D-100 compact gamepad-navigable on-screen keyboard
// for Desktop Mode on Steam Deck and handhelds. Dispatches standard USB HID
// keys or UTF-8 text commits directly to the active Play session.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: osk

    property bool keyboardOpen: false
    property bool shifted: false
    property bool ctrlActive: false
    property bool altActive: false
    property bool winActive: false

    signal closed()

    function open() {
        osk.keyboardOpen = true;
        closeKey.forceActiveFocus(Qt.TabFocusReason);
    }

    function close() {
        if (!osk.keyboardOpen)
            return;
        osk.keyboardOpen = false;
        osk.ctrlActive = false;
        osk.altActive = false;
        osk.winActive = false;
        osk.closed();
    }

    function currentModifiers() {
        let mods = 0;
        if (osk.shifted)
            mods |= Qt.ShiftModifier;
        if (osk.ctrlActive)
            mods |= Qt.ControlModifier;
        if (osk.altActive)
            mods |= Qt.AltModifier;
        if (osk.winActive)
            mods |= Qt.MetaModifier;
        return mods;
    }

    function clearStickyModifiers() {
        osk.shifted = false;
        osk.ctrlActive = false;
        osk.altActive = false;
        osk.winActive = false;
    }

    function pressSpecialKey(qtKey) {
        const mods = osk.currentModifiers();
        App.play.input.sendPlayKeyEvent(qtKey, mods, true, false);
        App.play.input.sendPlayKeyEvent(qtKey, mods, false, false);
        osk.clearStickyModifiers();
    }

    function pressChar(normalCh, shiftCh) {
        if (osk.ctrlActive || osk.altActive || osk.winActive) {
            const code = normalCh.toUpperCase().charCodeAt(0);
            const mods = osk.currentModifiers();
            App.play.input.sendPlayKeyEvent(code, mods, true, false);
            App.play.input.sendPlayKeyEvent(code, mods, false, false);
            osk.clearStickyModifiers();
            return;
        }
        const ch = osk.shifted ? shiftCh : normalCh;
        App.play.input.sendPlayTextCommit(ch);
        if (osk.shifted)
            osk.shifted = false;
    }

    readonly property var row1: [
        { n: "1", s: "!" }, { n: "2", s: "@" }, { n: "3", s: "#" }, { n: "4", s: "$" },
        { n: "5", s: "%" }, { n: "6", s: "^" }, { n: "7", s: "&" }, { n: "8", s: "*" },
        { n: "9", s: "(" }, { n: "0", s: ")" }, { n: "-", s: "_" }, { n: "=", s: "+" }
    ]
    readonly property var row2: [
        { n: "q", s: "Q" }, { n: "w", s: "W" }, { n: "e", s: "E" }, { n: "r", s: "R" },
        { n: "t", s: "T" }, { n: "y", s: "Y" }, { n: "u", s: "U" }, { n: "i", s: "I" },
        { n: "o", s: "O" }, { n: "p", s: "P" }, { n: "[", s: "{" }, { n: "]", s: "}" }
    ]
    readonly property var row3: [
        { n: "a", s: "A" }, { n: "s", s: "S" }, { n: "d", s: "D" }, { n: "f", s: "F" },
        { n: "g", s: "G" }, { n: "h", s: "H" }, { n: "j", s: "J" }, { n: "k", s: "K" },
        { n: "l", s: "L" }, { n: ";", s: ":" }, { n: "'", s: "\"" }
    ]
    readonly property var row4: [
        { n: "z", s: "Z" }, { n: "x", s: "X" }, { n: "c", s: "C" }, { n: "v", s: "V" },
        { n: "b", s: "B" }, { n: "n", s: "N" }, { n: "m", s: "M" }, { n: ",", s: "<" },
        { n: ".", s: ">" }, { n: "/", s: "?" }
    ]

    opacity: osk.keyboardOpen ? 1.0 : 0.0
    visible: opacity > 0.0
    enabled: osk.keyboardOpen

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Keys.onEscapePressed: function (event) {
        osk.close();
        event.accepted = true;
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.playOverlayScrim

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onClicked: osk.close()
        }
    }

    component KeyBtn: AbstractButton {
        id: kb
        property bool accent: false
        property bool activeToggle: false

        implicitWidth: Math.max(Tokens.minTouch, kbText.implicitWidth + Tokens.s5)
        implicitHeight: Tokens.minTouch
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus

        Accessible.role: Accessible.Button
        Accessible.name: kb.text

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: kb.activeToggle || kb.accent ? Theme.playPillActiveFill
                     : kb.hovered ? Theme.playPillHover
                     : Theme.playPillKeySurface
                border.width: 1
                border.color: kb.activeToggle || kb.accent
                              ? Theme.playPillPrimary
                              : Theme.playPillBorder
            }
            Face.FocusFace {
                active: kb.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: Theme.playPillPrimary
            }
        }

        contentItem: Text {
            id: kbText
            text: kb.text
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: kb.activeToggle || kb.accent ? Theme.playPillPrimary : Theme.playPillText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    Rectangle {
        id: deck
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Tokens.s6
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - Tokens.s8, Tokens.floatingBarMaxWidth)
        implicitHeight: rowsCol.implicitHeight + Tokens.s6
        radius: Tokens.radiusFloating
        color: Theme.playPillSurface
        border.width: 1
        border.color: Theme.playPillBorder

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
        }

        ColumnLayout {
            id: rowsCol
            anchors.fill: parent
            anchors.margins: Tokens.s3
            spacing: Tokens.s2

            // Row 1: Esc + 1..= + Bksp
            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                KeyBtn {
                    text: qsTr("Esc")
                    onClicked: osk.pressSpecialKey(Qt.Key_Escape)
                }

                Repeater {
                    model: osk.row1
                    delegate: KeyBtn {
                        required property var modelData
                        Layout.fillWidth: true
                        text: osk.shifted ? modelData.s : modelData.n
                        onClicked: osk.pressChar(modelData.n, modelData.s)
                    }
                }

                KeyBtn {
                    text: qsTr("Bksp")
                    onClicked: osk.pressSpecialKey(Qt.Key_Backspace)
                }
            }

            // Row 2: Tab + Q..]
            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                KeyBtn {
                    text: qsTr("Tab")
                    onClicked: osk.pressSpecialKey(Qt.Key_Tab)
                }

                Repeater {
                    model: osk.row2
                    delegate: KeyBtn {
                        required property var modelData
                        Layout.fillWidth: true
                        text: osk.shifted ? modelData.s : modelData.n
                        onClicked: osk.pressChar(modelData.n, modelData.s)
                    }
                }
            }

            // Row 3: Shift + A..' + Enter
            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                KeyBtn {
                    text: qsTr("Shift")
                    activeToggle: osk.shifted
                    onClicked: osk.shifted = !osk.shifted
                }

                Repeater {
                    model: osk.row3
                    delegate: KeyBtn {
                        required property var modelData
                        Layout.fillWidth: true
                        text: osk.shifted ? modelData.s : modelData.n
                        onClicked: osk.pressChar(modelData.n, modelData.s)
                    }
                }

                KeyBtn {
                    text: qsTr("Enter")
                    accent: true
                    onClicked: osk.pressSpecialKey(Qt.Key_Return)
                }
            }

            // Row 4: Ctrl/Alt/Win + Z../ + Space + Done
            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                KeyBtn {
                    text: qsTr("Ctrl")
                    activeToggle: osk.ctrlActive
                    onClicked: osk.ctrlActive = !osk.ctrlActive
                }

                KeyBtn {
                    text: qsTr("Alt")
                    activeToggle: osk.altActive
                    onClicked: osk.altActive = !osk.altActive
                }

                KeyBtn {
                    text: qsTr("Win")
                    activeToggle: osk.winActive
                    onClicked: osk.winActive = !osk.winActive
                }

                Repeater {
                    model: osk.row4
                    delegate: KeyBtn {
                        required property var modelData
                        Layout.fillWidth: true
                        text: osk.shifted ? modelData.s : modelData.n
                        onClicked: osk.pressChar(modelData.n, modelData.s)
                    }
                }

                KeyBtn {
                    Layout.fillWidth: true
                    Layout.minimumWidth: Tokens.s11 * 2
                    text: qsTr("Space")
                    onClicked: osk.pressSpecialKey(Qt.Key_Space)
                }

                KeyBtn {
                    id: closeKey
                    text: qsTr("Done")
                    accent: true
                    onClicked: osk.close()
                }
            }
        }
    }
}
