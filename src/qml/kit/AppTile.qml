// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish D-91 Desktop App Tile (app-tile.md): 76 px high at 1.00x (Tokens.appTileHeight),
// 24 px brand glyph over a two-line caption slot, 8 px success running dot in the top
// corner, and primary-fill + 16 x 3 primary foot bar when the picture follows it.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import Dish.Chrome

AbstractButton {
    id: tile

    property string appName: ""
    property string glyphName: "app"
    property string artUrl: ""
    property string artAspect: ""
    property int fallbackPaletteIdx: 0
    property string monogram: ""
    property bool running: false
    property bool closing: false
    property bool selected: false
    property bool allApps: false
    property string pcName: ""
    property string statusHint: ""

    readonly property bool showingArt: !Theme.highContrast && !tile.allApps
                                       && tile.artUrl.length > 0
                                       && tileArtImage.status === Image.Ready

    implicitHeight: Tokens.appTileHeight
    padding: Tokens.s0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    Accessible.role: Accessible.Button
    Accessible.name: {
        if (tile.allApps)
            return tile.running ? qsTr("All apps, Running") : qsTr("All apps");
        const base = tile.pcName.length > 0
                     ? qsTr("Play %1 on %2").arg(tile.appName).arg(tile.pcName)
                     : tile.appName;
        if (tile.closing)
            return base + ", " + qsTr("Closing…");
        if (tile.running)
            return base + ", " + qsTr("Running");
        return base;
    }
    Accessible.description: tile.statusHint
    Accessible.checked: tile.selected

    readonly property color tileInk: !tile.enabled ? Theme.disabledFg
                                   : tile.showingArt ? Theme.artOnScrim
                                   : tile.selected ? Theme.onPrimaryFill
                                   : Theme.onSurface
    readonly property color glyphTint: !tile.enabled ? Theme.disabledFg
                                     : tile.selected ? Theme.onPrimaryFill
                                     : Theme.glyph

    background: Rectangle {
        radius: Tokens.radiusButton
        color: !tile.enabled ? Theme.disabledFill
             : tile.selected ? Theme.primaryFill
             : tile.down ? Theme.pressWash
             : tile.hovered ? Theme.hoverWash
             : Theme.surfaceDim
        border.width: (Theme.highContrast || tile.visualFocus) ? 1 : 0
        border.color: tile.visualFocus ? Theme.primary
                    : !tile.enabled ? Theme.disabledFg
                    : Theme.outlineStrong
        clip: true

        // Optional D-104 cached thumbnail cropped cleanly inside tile corners
        // behind artScrim for guaranteed contrast (artOnScrim text ink).
        Image {
            id: tileArtImage
            anchors.fill: parent
            source: (!Theme.highContrast && !tile.allApps) ? tile.artUrl : ""
            fillMode: tile.artAspect === "2:3" ? Image.PreserveAspectFit : Image.PreserveAspectCrop
            asynchronous: true
            cache: true
            opacity: tile.enabled ? 1.0 : Tokens.disabledOpacity
            visible: status === Image.Ready
        }

        Rectangle {
            visible: tile.showingArt
            anchors.fill: parent
            gradient: Gradient {
                GradientStop { position: 0.0; color: Theme.artTopScrim }
                GradientStop { position: 0.45; color: Theme.alpha(Theme.artScrim, 0.55) }
                GradientStop { position: 1.0; color: Theme.artScrim }
            }
        }

        // Running dot (8 px success) in top trailing corner.
        Rectangle {
            visible: tile.running
            width: 8
            height: 8
            radius: 4
            color: tile.enabled ? Theme.success : Theme.disabledFg
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.topMargin: Tokens.s2
            anchors.rightMargin: Tokens.s2
            Accessible.ignored: true
        }

        // Selected foot bar (16 x 3 rounded primary indicator, D-91 / app-tile.md).
        Rectangle {
            visible: tile.selected
            width: 16
            height: 3
            radius: 2
            color: tile.enabled ? Theme.primary : Theme.disabledFg
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 3
            Accessible.ignored: true
        }

        Rectangle {
            visible: tile.visualFocus
            anchors.fill: parent
            anchors.margins: -Tokens.s1
            radius: Tokens.radiusButton + Tokens.s1
            color: "transparent"
            border.width: 2
            border.color: Theme.focusRing
        }
    }

    contentItem: Item {
        BrandGlyph {
            id: icon
            visible: !tile.showingArt
            glyph: tile.glyphName
            tintColor: tile.glyphTint
            width: Tokens.glyphMd
            height: Tokens.glyphMd
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: Tokens.s3
        }

        Label {
            anchors.top: tile.showingArt ? undefined : icon.bottom
            anchors.topMargin: tile.showingArt ? 0 : Tokens.s1
            anchors.bottom: tile.showingArt ? parent.bottom : undefined
            anchors.bottomMargin: tile.showingArt ? Tokens.s2 : 0
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: Tokens.appTileSidePad
            anchors.rightMargin: Tokens.appTileSidePad
            text: tile.appName
            color: tile.tileInk
            font.pixelSize: Tokens.cardFontDetail
            font.weight: (tile.selected || tile.showingArt) ? Font.DemiBold : Font.Medium
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
            lineHeightMode: Text.FixedHeight
            lineHeight: Tokens.cardLineHeightDetail
            Accessible.ignored: true
        }
    }
}
