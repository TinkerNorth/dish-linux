// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// OnScreenKeyboard — D-99/D-100 compact gamepad-navigable on-screen keyboard
// for Desktop Mode on Steam Deck and handhelds. Built on Kit.PlaySideDrawer
// (dockBottom: true) so Escape, scrim clicks, and focus scoping stay unified.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Kit.PlaySideDrawer {
    id: osk

    property bool keyboardOpen: false
    property bool shifted: false
    property bool ctrlActive: false
    property bool altActive: false
    property bool winActive: false

    dockBottom: true
    drawerOpen: osk.keyboardOpen
    preferredBottomHeight: rowsCol.implicitHeight + Tokens.s6
    panelObjectName: "playOnScreenKeyboardPanel"
    initialFocusItem: closeKey

    onKeyboardOpenChanged: {
        if (!osk.keyboardOpen) {
            osk.ctrlActive = false;
            osk.altActive = false;
            osk.winActive = false;
        }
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

    ColumnLayout {
        id: rowsCol
        anchors.fill: parent
        anchors.margins: Tokens.s3
        spacing: Tokens.s2

        // Row 1: Esc + 1..= + Bksp
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s1

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Esc")
                onClicked: osk.pressSpecialKey(Qt.Key_Escape)
            }

            Repeater {
                model: osk.row1
                delegate: Kit.DarkCinemaButton {
                    required property var modelData
                    surface: "key"
                    Layout.fillWidth: true
                    text: osk.shifted ? modelData.s : modelData.n
                    onClicked: osk.pressChar(modelData.n, modelData.s)
                }
            }

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Bksp")
                onClicked: osk.pressSpecialKey(Qt.Key_Backspace)
            }
        }

        // Row 2: Tab + Q..]
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s1

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Tab")
                onClicked: osk.pressSpecialKey(Qt.Key_Tab)
            }

            Repeater {
                model: osk.row2
                delegate: Kit.DarkCinemaButton {
                    required property var modelData
                    surface: "key"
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

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Shift")
                active: osk.shifted
                onClicked: osk.shifted = !osk.shifted
            }

            Repeater {
                model: osk.row3
                delegate: Kit.DarkCinemaButton {
                    required property var modelData
                    surface: "key"
                    Layout.fillWidth: true
                    text: osk.shifted ? modelData.s : modelData.n
                    onClicked: osk.pressChar(modelData.n, modelData.s)
                }
            }

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Enter")
                active: true
                onClicked: osk.pressSpecialKey(Qt.Key_Return)
            }
        }

        // Row 4: Ctrl/Alt/Win + Z../ + Space + Done
        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s1

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Ctrl")
                active: osk.ctrlActive
                onClicked: osk.ctrlActive = !osk.ctrlActive
            }

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Alt")
                active: osk.altActive
                onClicked: osk.altActive = !osk.altActive
            }

            Kit.DarkCinemaButton {
                surface: "key"
                text: qsTr("Win")
                active: osk.winActive
                onClicked: osk.winActive = !osk.winActive
            }

            Repeater {
                model: osk.row4
                delegate: Kit.DarkCinemaButton {
                    required property var modelData
                    surface: "key"
                    Layout.fillWidth: true
                    text: osk.shifted ? modelData.s : modelData.n
                    onClicked: osk.pressChar(modelData.n, modelData.s)
                }
            }

            Kit.DarkCinemaButton {
                surface: "key"
                Layout.fillWidth: true
                Layout.minimumWidth: Tokens.s11 * 2
                text: qsTr("Space")
                onClicked: osk.pressSpecialKey(Qt.Key_Space)
            }

            Kit.DarkCinemaButton {
                id: closeKey
                surface: "key"
                text: qsTr("Done")
                active: true
                onClicked: osk.closeRequested("done")
            }
        }
    }
}
