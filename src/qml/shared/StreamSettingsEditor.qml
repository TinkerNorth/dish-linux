// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared 3-tier stream settings editor used by SettingsPage (Global defaults)
// and PlayQuickSettingsDrawer (Live, Per-PC, Per-Game). Exposes the canonical
// D-105 11-stop bitrate ladder, collapsible bitrate guide, soundStrategy knob,
// and per-field provenance / reset controls with zero hard-coded literals.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

ColumnLayout {
    id: editor

    // "global" | "pc" | "game" | "live"
    property string scope: "global"
    property var settings: ({})
    property bool darkOverlay: false
    property bool showAudioSection: editor.scope !== "live"
    property bool showProvenance: editor.scope === "pc" || editor.scope === "game"
    property bool bitrateGuideExpanded: false

    signal settingChanged(var patch)
    signal fieldReset(string fieldKey)

    readonly property var customFields: editor.settings && editor.settings.customFields
                                        ? editor.settings.customFields : ({})
    readonly property bool isMoonlight: Boolean(editor.settings && editor.settings.isMoonlight)
    readonly property bool pyrowaveSupported: Boolean(App.streamSettings.displayCapabilities.pyrowaveSupported)

    readonly property color headingColor: editor.darkOverlay ? Theme.playPillText : Theme.onSurface
    readonly property color mutedColor: editor.darkOverlay ? Theme.playPillMuted : Theme.muted
    readonly property color primaryColor: editor.darkOverlay ? Theme.playPillPrimary : Theme.primary
    readonly property color activeFillColor: editor.darkOverlay ? Theme.playPillActiveFill : Theme.primaryFill
    readonly property color hoverFillColor: editor.darkOverlay ? Theme.playPillHover : Theme.primaryHover
    readonly property color borderColor: editor.darkOverlay ? Theme.playPillBorder : Theme.outline
    readonly property color disabledTextColor: editor.darkOverlay ? Theme.playPillDisabled : Theme.disabledFg
    readonly property color guideBgColor: editor.darkOverlay ? Theme.playPillHover : Theme.surfaceDim

    function fieldIsCustom(key) {
        return Boolean(editor.customFields && editor.customFields[key]);
    }

    function optionAllowed(group, key) {
        const opts = editor.settings ? editor.settings.allowedOptions : null;
        if (!opts)
            return true;
        const bucket = opts[group];
        return !bucket || bucket[String(key)] !== false;
    }

    readonly property var resolutionOptions: [
        { label: qsTr("Auto"),   value: "auto" },
        { label: qsTr("720p"),   value: "720p" },
        { label: qsTr("1080p"),  value: "1080p" },
        { label: qsTr("1440p"),  value: "1440p" },
        { label: qsTr("4K"),     value: "4k" },
        { label: qsTr("Native"), value: "native" }
    ]

    readonly property var refreshOptions: [
        { label: qsTr("Auto"),   fps: 0 },
        { label: qsTr("30 Hz"),  fps: 30 },
        { label: qsTr("40 Hz"),  fps: 40 },
        { label: qsTr("45 Hz"),  fps: 45 },
        { label: qsTr("48 Hz"),  fps: 48 },
        { label: qsTr("60 Hz"),  fps: 60 },
        { label: qsTr("90 Hz"),  fps: 90 },
        { label: qsTr("120 Hz"), fps: 120 },
        { label: qsTr("144 Hz"), fps: 144 },
        { label: qsTr("165 Hz"), fps: 165 },
        { label: qsTr("240 Hz"), fps: 240 }
    ]

    readonly property var hdrOptions: [
        { label: qsTr("Auto"),       value: "auto" },
        { label: qsTr("On (HDR10)"), value: "hdr10" },
        { label: qsTr("Off (SDR)"),  value: "sdr" }
    ]

    // Canonical D-105 11-stop bitrate ladder (kbps).
    readonly property var bitrateOptions: [
        { label: qsTr("Auto"),     kbps: 0 },
        { label: qsTr("5 Mbps"),   kbps: 5000 },
        { label: qsTr("10 Mbps"),  kbps: 10000 },
        { label: qsTr("20 Mbps"),  kbps: 20000 },
        { label: qsTr("35 Mbps"),  kbps: 35000 },
        { label: qsTr("50 Mbps"),  kbps: 50000 },
        { label: qsTr("80 Mbps"),  kbps: 80000 },
        { label: qsTr("100 Mbps"), kbps: 100000 },
        { label: qsTr("150 Mbps"), kbps: 150000 },
        { label: qsTr("200 Mbps"), kbps: 200000 },
        { label: qsTr("250 Mbps"), kbps: 250000 }
    ]

    readonly property var displayedBitrateOptions: {
        const cur = Number(editor.settings.maxBitrateKbps || 0);
        if (cur <= 0)
            return editor.bitrateOptions;
        for (let i = 0; i < editor.bitrateOptions.length; ++i) {
            if (editor.bitrateOptions[i].kbps === cur)
                return editor.bitrateOptions;
        }
        const out = editor.bitrateOptions.slice();
        out.push({ label: qsTr("%1 Mbps (Saved)").arg(Math.round(cur / 1000)), kbps: cur });
        return out;
    }

    readonly property var pacingOptions: [
        { label: qsTr("Lowest latency"), value: "lowest_latency" },
        { label: qsTr("Balanced"),       value: "balanced" },
        { label: qsTr("Smooth"),         value: "smooth" }
    ]

    readonly property var codecOptions: {
        const list = [
            { label: qsTr("Auto"),  value: "auto" },
            { label: qsTr("AV1"),   value: "av1" },
            { label: qsTr("HEVC"),  value: "hevc" },
            { label: qsTr("H.264"), value: "h264" }
        ];
        if (editor.pyrowaveSupported)
            list.push({ label: qsTr("PyroWave"), value: "pyrowave" });
        return list;
    }

    readonly property var chromaOptions: [
        { label: qsTr("4:2:0"), value: "420" },
        { label: qsTr("4:4:4"), value: "444" }
    ]

    readonly property var soundFormatOptions: [
        { label: qsTr("Auto"),         ch: 0 },
        { label: qsTr("Stereo"),       ch: 2 },
        { label: qsTr("5.1 surround"), ch: 6 },
        { label: qsTr("7.1 surround"), ch: 8 }
    ]

    readonly property var soundStrategyOptions: [
        { label: qsTr("Auto"),            value: "auto" },
        { label: qsTr("Virtual audio"),   value: "virtual_sink" },
        { label: qsTr("Shared speakers"), value: "loopback_shared" }
    ]

    readonly property var displayStrategyOptions: [
        { label: qsTr("Auto"),             value: "auto" },
        { label: qsTr("Virtual display"),  value: "virtual" },
        { label: qsTr("Physical monitor"), value: "physical" }
    ]

    readonly property var sessionModeOptions: [
        { label: qsTr("Auto"),    value: "auto" },
        { label: qsTr("Game"),    value: "game" },
        { label: qsTr("Desktop"), value: "desktop" }
    ]

    readonly property string bitrateExplanationText: {
        const kbps = Number(editor.settings && editor.settings.maxBitrateKbps ? editor.settings.maxBitrateKbps : 0);
        if (kbps <= 0) {
            if (Boolean(editor.settings && editor.settings.isMoonlight))
                return qsTr("Auto picks a fixed target bitrate for your resolution, frame rate, HDR, and codec. Changes apply on reconnect.");
            const ceil = Number(editor.settings && editor.settings.autoBitrateCeilingMbps ? editor.settings.autoBitrateCeilingMbps : 150);
            const start = Number(editor.settings && editor.settings.autoBitrateStartMbps ? editor.settings.autoBitrateStartMbps : 15);
            const w = Number(editor.settings && editor.settings.resolvedWidth ? editor.settings.resolvedWidth : 1920);
            const h = Number(editor.settings && editor.settings.resolvedHeight ? editor.settings.resolvedHeight : 1080);
            const fps = Number(editor.settings && editor.settings.resolvedFps ? editor.settings.resolvedFps : 60);
            return qsTr("Auto adapts between 2 and %1 Mbps (starting near %2 Mbps for %3x%4 at %5 Hz). It lowers during congestion and caps at 150 Mbps.")
                .arg(ceil).arg(start).arg(w).arg(h).arg(fps);
        }
        if (kbps <= 5000)
            return qsTr("5 Mbps upper cap. Best for congested mobile or cellular links at 720p.");
        if (kbps <= 10000)
            return qsTr("10 Mbps upper cap. Fits 720p at 60 Hz over weak Wi-Fi or cellular.");
        if (kbps <= 20000)
            return qsTr("20 Mbps upper cap. Fits 1080p at 60 Hz on busy Wi-Fi.");
        if (kbps <= 35000)
            return qsTr("35 Mbps upper cap. Fits crisp 1080p at 60 to 90 Hz on everyday Wi-Fi.");
        if (kbps <= 50000)
            return qsTr("50 Mbps upper cap. Fits 1080p at 120 Hz or 1440p at 60 Hz on strong Wi-Fi.");
        if (kbps <= 80000)
            return qsTr("80 Mbps upper cap. Fits 1440p at 120 Hz on fast Wi-Fi 6 or Ethernet.");
        if (kbps <= 100000)
            return qsTr("100 Mbps upper cap. Fits 1440p at 144 Hz or 4K at 60 Hz over fast Wi-Fi or Ethernet.");
        if (kbps <= 150000)
            return qsTr("150 Mbps upper cap. Matches Auto's maximum ceiling for 4K at 120 Hz or HDR over Gigabit Ethernet.");
        if (kbps <= 200000)
            return qsTr("200 Mbps upper cap. High-detail ceiling for 4K HDR at 120 Hz or 4:4:4 over wired LAN.");
        return qsTr("250 Mbps upper cap. Raises the ceiling above Auto's 150 Mbps limit for 4K at 120 to 240 Hz, HDR, or 4:4:4 over wired LAN.");
    }

    spacing: Tokens.s4

    component PillChoice: AbstractButton {
        id: pill
        property bool activeState: false

        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch,
                                 pillText.implicitHeight + pill.topPadding + pill.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        opacity: pill.enabled ? 1.0 : Tokens.disabledOpacity

        Accessible.role: Accessible.RadioButton
        Accessible.name: pill.text
        Accessible.checkable: true
        Accessible.checked: pill.activeState

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: pill.activeState ? editor.activeFillColor
                     : pill.hovered ? editor.hoverFillColor
                     : "transparent"
                border.width: 1
                border.color: pill.activeState ? editor.primaryColor : editor.borderColor
            }
            Face.FocusFace {
                active: pill.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: editor.primaryColor
            }
        }

        contentItem: Text {
            id: pillText
            text: pill.text
            font.pixelSize: Tokens.textDetail
            font.weight: pill.activeState ? Font.DemiBold : Font.Normal
            color: !pill.enabled ? editor.disabledTextColor
                 : pill.activeState ? editor.primaryColor
                 : editor.headingColor
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component KnobHeading: RowLayout {
        id: kh
        required property string label
        required property string fieldKey
        readonly property bool isCustom: editor.fieldIsCustom(kh.fieldKey)
        Layout.fillWidth: true
        spacing: Tokens.s2

        Text {
            text: kh.label
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: editor.headingColor
            Layout.fillWidth: true
        }

        Text {
            visible: editor.showProvenance
            text: kh.isCustom ? qsTr("Custom") : qsTr("Default")
            font.pixelSize: Tokens.textCaption
            font.weight: kh.isCustom ? Font.DemiBold : Font.Normal
            color: kh.isCustom ? editor.primaryColor : editor.mutedColor
        }

        AbstractButton {
            visible: editor.showProvenance && kh.isCustom
            implicitHeight: Tokens.glyphMd
            leftPadding: Tokens.s2
            rightPadding: Tokens.s2
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Reset to default")
            onClicked: editor.fieldReset(kh.fieldKey)

            contentItem: Text {
                text: qsTr("Reset")
                font.pixelSize: Tokens.textCaption
                color: editor.mutedColor
                verticalAlignment: Text.AlignVCenter
            }
        }
    }

    // Video section heading (persistent editors that show both Video & Audio)
    Text {
        visible: editor.showAudioSection
        text: qsTr("Video")
        font.pixelSize: Tokens.textCaption
        font.weight: Font.DemiBold
        color: editor.mutedColor
        Layout.fillWidth: true
    }

    // 1. Resolution
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Resolution"); fieldKey: "resolution" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.resolutionOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    enabled: editor.optionAllowed("resolution", modelData.value)
                    activeState: String(editor.settings.resolution || "auto") === modelData.value
                    onClicked: editor.settingChanged({ resolution: modelData.value })
                }
            }
        }
    }

    // 2. Refresh rate
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Refresh rate"); fieldKey: "maxFps" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.refreshOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    enabled: editor.optionAllowed("refresh", modelData.fps)
                    activeState: Number(editor.settings.maxFps || 0) === modelData.fps
                    onClicked: editor.settingChanged({ maxFps: modelData.fps })
                }
            }
        }
    }

    // 3. HDR
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("HDR"); fieldKey: "hdr" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.hdrOptions
                delegate: PillChoice {
                    required property var modelData
                    readonly property string curHdr: {
                        const raw = String(editor.settings.hdr || "auto");
                        if (raw === "on")
                            return "hdr10";
                        if (raw === "off")
                            return "sdr";
                        return raw;
                    }
                    text: modelData.label
                    enabled: editor.optionAllowed("hdr", modelData.value)
                    activeState: curHdr === modelData.value
                    onClicked: editor.settingChanged({ hdr: modelData.value })
                }
            }
        }
    }

    // 4. Bitrate (canonical 11-stop ladder + collapsible guide)
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Bitrate"); fieldKey: "maxBitrateKbps" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.displayedBitrateOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    activeState: Number(editor.settings.maxBitrateKbps || 0) === modelData.kbps
                    onClicked: editor.settingChanged({ maxBitrateKbps: modelData.kbps })
                }
            }
        }
        Text {
            text: editor.bitrateExplanationText
            font.pixelSize: Tokens.textCaption
            color: editor.mutedColor
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        PillChoice {
            objectName: "playQuickSettingsBitrateGuideToggle"
            text: editor.bitrateGuideExpanded
                  ? qsTr("Hide bitrate guide")
                  : qsTr("What each bitrate means")
            activeState: editor.bitrateGuideExpanded
            onClicked: editor.bitrateGuideExpanded = !editor.bitrateGuideExpanded
        }
        Rectangle {
            visible: editor.bitrateGuideExpanded
            Layout.fillWidth: true
            implicitHeight: guideCol.implicitHeight + Tokens.s6
            radius: Tokens.radiusButton
            color: editor.guideBgColor
            border.width: 1
            border.color: editor.borderColor

            ColumnLayout {
                id: guideCol
                anchors.fill: parent
                anchors.margins: Tokens.s3
                spacing: Tokens.s1

                Text {
                    text: qsTr("Auto: Adapts live from 2 to 150 Mbps based on resolution, frame rate, codec, and network headroom (Moonlight picks a fixed target).")
                    font.pixelSize: Tokens.textCaption
                    color: editor.headingColor
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text {
                    text: qsTr("5 to 20 Mbps: Weak or busy Wi-Fi and cellular links (720p to 1080p at 60 Hz).")
                    font.pixelSize: Tokens.textCaption
                    color: editor.mutedColor
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text {
                    text: qsTr("35 to 80 Mbps: Everyday to fast Wi-Fi 6 (1080p at 120 Hz or 1440p at 60 to 120 Hz).")
                    font.pixelSize: Tokens.textCaption
                    color: editor.mutedColor
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text {
                    text: qsTr("100 to 150 Mbps: Fast Wi-Fi or Gigabit Ethernet (1440p at 144 Hz or 4K at 60 to 120 Hz HDR).")
                    font.pixelSize: Tokens.textCaption
                    color: editor.mutedColor
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text {
                    text: qsTr("200 to 250 Mbps: Wired LAN headroom above Auto's 150 Mbps cap for 4K at 120 to 240 Hz, HDR, or 4:4:4.")
                    font.pixelSize: Tokens.textCaption
                    color: editor.mutedColor
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }
    }

    // 5. Frame pacing
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Frame pacing"); fieldKey: "pacing" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.pacingOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    enabled: editor.optionAllowed("pacing", modelData.value)
                    activeState: String(editor.settings.pacing || "balanced") === modelData.value
                    onClicked: editor.settingChanged({ pacing: modelData.value })
                }
            }
        }
    }

    // 6. Codec
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Codec"); fieldKey: "codec" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.codecOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    enabled: editor.optionAllowed("codec", modelData.value)
                    activeState: String(editor.settings.codec || "auto") === modelData.value
                    onClicked: editor.settingChanged({ codec: modelData.value })
                }
            }
        }
    }

    // 7. Color (4:2:0 / 4:4:4)
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Color"); fieldKey: "chroma" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.chromaOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    enabled: editor.optionAllowed("chroma", modelData.value)
                    activeState: String(editor.settings.chroma || "420") === modelData.value
                    onClicked: editor.settingChanged({ chroma: modelData.value })
                }
            }
        }
    }

    // 8. Display strategy
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Display strategy"); fieldKey: "displayStrategy" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.displayStrategyOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    activeState: String(editor.settings.displayStrategy || "auto") === modelData.value
                    onClicked: editor.settingChanged({ displayStrategy: modelData.value })
                }
            }
        }
    }

    // 9. Session mode (Satellite only)
    ColumnLayout {
        visible: !editor.isMoonlight
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Session mode"); fieldKey: "sessionMode" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.sessionModeOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    activeState: String(editor.settings.sessionMode || "auto") === modelData.value
                    onClicked: editor.settingChanged({ sessionMode: modelData.value })
                }
            }
        }
    }

    // Audio section (persistent Global / PC / Game editors only; live sessions use PlayAudioStreamDrawer)
    Rectangle {
        visible: editor.showAudioSection
        Layout.fillWidth: true
        implicitHeight: 1
        color: editor.borderColor
    }

    Text {
        visible: editor.showAudioSection
        text: qsTr("Audio")
        font.pixelSize: Tokens.textCaption
        font.weight: Font.DemiBold
        color: editor.mutedColor
        Layout.fillWidth: true
    }

    // 10. Sound format
    ColumnLayout {
        visible: editor.showAudioSection
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("Sound format"); fieldKey: "audioChannels" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.soundFormatOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    activeState: Number(editor.settings.audioChannels || 0) === modelData.ch
                    onClicked: editor.settingChanged({ audioChannels: modelData.ch })
                }
            }
        }
    }

    // 11. PC sound capture strategy (Satellite only)
    ColumnLayout {
        visible: editor.showAudioSection && !editor.isMoonlight
        Layout.fillWidth: true
        spacing: Tokens.s2
        KnobHeading { label: qsTr("PC sound capture"); fieldKey: "soundStrategy" }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: editor.soundStrategyOptions
                delegate: PillChoice {
                    required property var modelData
                    text: modelData.label
                    activeState: String(editor.settings.soundStrategy || "auto") === modelData.value
                    onClicked: editor.settingChanged({ soundStrategy: modelData.value })
                }
            }
        }
    }
}
