// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayTelemetryHud — D-96/D-101 opt-in 2 Hz live stream telemetry capsule
// anchored top-left over the Play surface. Supports Off | Compact | Full modes.
// Strictly pointer-passthrough, non-focusable, and non-interactive; shifts
// below the top title bar whenever the command overlay is visible.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: hud

    property bool hudEnabled: false
    property string hudMode: "" // "" falls back to hudEnabled ("full" | "off"), or "off"|"compact"|"full"
    property bool overlayVisible: false
    property var stateMap: ({})

    property string displayLine1: ""
    property string displayLine2: ""
    property string displayLine3: ""
    property string displayLine4: ""
    property string displayAudioChain: ""

    readonly property string effectiveMode: {
        if (hud.hudMode === "off" || hud.hudMode === "compact" || hud.hudMode === "full")
            return hud.hudMode;
        return hud.hudEnabled ? "full" : "off";
    }
    readonly property bool active: hud.effectiveMode !== "off"
    readonly property bool fullMode: hud.effectiveMode === "full"

    readonly property bool hasContent: hud.displayLine1.length > 0
                                       || hud.displayLine4.length > 0
                                       || (hud.fullMode && (hud.displayLine2.length > 0
                                                            || hud.displayLine3.length > 0
                                                            || hud.displayAudioChain.length > 0))

    function sampleNow() {
        const s = hud.stateMap || ({});
        let l1 = String(s.line1 || s.telemetryLine1 || "");
        if (Boolean(s.hdrActive) && l1.length > 0 && l1.indexOf("HDR") < 0)
            l1 = l1 + " · HDR10";
        hud.displayLine1 = l1;
        hud.displayLine2 = String(s.line2 || s.telemetryLine2 || "");
        hud.displayLine3 = String(s.line3 || s.telemetryLine3 || "");
        hud.displayLine4 = String(s.line4 || s.telemetryLine4 || "");
        hud.displayAudioChain = String(s.audioChain || "");
    }

    // D-96: strictly non-interactive, pointer-passthrough, and non-focusable.
    enabled: false
    focus: false
    activeFocusOnTab: false
    Accessible.ignored: true

    visible: hud.active && hud.hasContent
    implicitWidth: capsule.implicitWidth
    implicitHeight: capsule.implicitHeight

    onActiveChanged: {
        if (hud.active)
            hud.sampleNow();
    }
    onStateMapChanged: {
        if (hud.active)
            hud.sampleNow();
    }
    Component.onCompleted: {
        if (hud.active)
            hud.sampleNow();
    }

    // 2 Hz (500 ms) tabular telemetry sampling per D-96 contract.
    Timer {
        id: refreshTimer
        interval: 500
        repeat: true
        running: hud.active && Tokens.windowVisible
        onTriggered: hud.sampleNow()
    }

    Rectangle {
        id: capsule
        implicitWidth: linesCol.implicitWidth + Tokens.s5 * 2
        implicitHeight: linesCol.implicitHeight + Tokens.s4 * 2
        radius: Tokens.radiusTile
        color: Theme.telemetryHudScrim
        border.width: 1
        border.color: Theme.telemetryHudBorder

        ColumnLayout {
            id: linesCol
            anchors.centerIn: parent
            spacing: Tokens.s1

            Text {
                objectName: "playTelemetryLine1"
                visible: hud.displayLine1.length > 0
                text: hud.displayLine1
                font: Tokens.monoTabularFont
                color: Theme.telemetryHudText
            }

            Text {
                objectName: "playTelemetryLine2"
                visible: hud.fullMode && hud.displayLine2.length > 0
                text: hud.displayLine2
                font: Tokens.monoTabularFont
                color: Theme.telemetryHudMuted
            }

            Text {
                objectName: "playTelemetryLine3"
                visible: hud.fullMode && hud.displayLine3.length > 0
                text: hud.displayLine3
                font: Tokens.monoTabularFont
                color: Theme.telemetryHudText
            }

            Text {
                objectName: "playTelemetryLine4"
                visible: hud.displayLine4.length > 0
                text: hud.displayLine4
                font: Tokens.monoTabularFont
                color: Theme.telemetryHudMuted
            }

            Text {
                objectName: "playTelemetryAudioChain"
                visible: hud.fullMode && hud.displayAudioChain.length > 0
                text: hud.displayAudioChain
                font: Tokens.monoTabularFont
                color: Theme.telemetryHudMuted
            }
        }
    }
}
