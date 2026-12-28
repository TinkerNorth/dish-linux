// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The pad -> host wire. `live` is the only state that claims a working link;
// `transmitting` keeps the dashes and crawls them toward the host, because the
// wire must NOT read live until the bind has actually succeeded.
//
// GPU SceneGraph rectangles with clipped horizontal translation replace software
// Canvas 2D repaints, eliminating 60-144 Hz CPU rasterization while paused when
// hidden or under reducedMotion.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import Dish.Chrome

Item {
    id: wire

    property bool live: false
    property string label: ""
    property bool showGlyph: true
    property bool transmitting: false

    // Distance (px) into the 8px dash pattern (4px dash + 4px gap), sliding
    // right toward the host. Declared WITHOUT an initialiser so the
    // NumberAnimation value source below does not trigger a duplicate-binding
    // warning.
    property real dashPhase

    readonly property color lineColor: (wire.live || wire.transmitting) ? Theme.primary
                                                                        : Theme.outline
    readonly property real centerGap: wire.showGlyph ? Tokens.glyphMd / 2 + Tokens.s4 : 0
    readonly property bool windowVisible: wire.Window.window ? wire.Window.window.visible : true
    readonly property bool animateCrawl: wire.transmitting && !wire.live && wire.visible
                                         && wire.windowVisible && Tokens.windowVisible
                                         && !Tokens.reducedMotion

    implicitWidth: 60
    implicitHeight: stack.implicitHeight

    component WireSegment: Item {
        id: seg
        height: 2
        clip: true

        Rectangle {
            visible: wire.live
            anchors.fill: parent
            color: wire.lineColor
        }

        Row {
            visible: !wire.live && seg.width > 0
            x: wire.dashPhase - 8
            height: 2
            spacing: 4

            Repeater {
                model: wire.live ? 0 : Math.max(0, Math.ceil((seg.width + 8) / 8) + 1)

                delegate: Rectangle {
                    required property int index
                    width: 4
                    height: 2
                    color: wire.lineColor
                }
            }
        }
    }

    Column {
        id: stack
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: Tokens.s2

        Text {
            id: caption
            visible: wire.label.length > 0
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: wire.label
            elide: Text.ElideRight
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textCaption
            color: (wire.live || wire.transmitting) ? Theme.primary : Theme.mutedStrong
        }

        Item {
            id: line
            width: parent.width
            height: wire.showGlyph ? Tokens.glyphMd : 2

            WireSegment {
                x: 0
                width: Math.max(0, line.width / 2 - wire.centerGap)
                anchors.verticalCenter: parent.verticalCenter
            }

            WireSegment {
                id: rightSeg
                x: Math.min(line.width, line.width / 2 + wire.centerGap)
                width: Math.max(0, line.width - rightSeg.x)
                anchors.verticalCenter: parent.verticalCenter
            }

            BrandGlyph {
                id: dish
                visible: wire.showGlyph
                anchors.centerIn: parent
                width: Tokens.glyphMd
                height: Tokens.glyphMd
                glyph: wire.live ? "dish-connected" : wire.transmitting ? "dish" : "dish-off"

                // The one sanctioned transient for a brand glyph: an opacity
                // pulse over the BASE asset, never a `*-animated` file (those
                // ship no <animate> and Qt runs no SMIL).
                SequentialAnimation on opacity {
                    running: wire.animateCrawl
                    loops: Animation.Infinite
                    alwaysRunToEnd: true
                    NumberAnimation { to: 0.45; duration: Tokens.durBusy / 2 }
                    NumberAnimation { to: 1.0; duration: Tokens.durBusy / 2 }
                }
            }
        }
    }

    NumberAnimation on dashPhase {
        running: wire.animateCrawl
        loops: Animation.Infinite
        from: 0
        to: 8
        duration: Tokens.durBusy
    }

    onTransmittingChanged: {
        // Park on a phase boundary so a stopped wire never freezes mid-crawl.
        if (!wire.transmitting)
            wire.dashPhase = 0;
    }
}
