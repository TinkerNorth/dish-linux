// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayQuickSettingsDrawer: D-103 trailing 340 px Stream Settings drawer.
// Supports all 3 interactive scopes:
//   - "live": mid-stream overlay (10 knobs, ephemeral "This session" live apply
//     + one-tap "Save for this game" and "Save for this PC" promotion buttons)
//   - "pc":   Tier 2 Per-PC sparse overrides (Connection Detail > Stream quality)
//   - "game": Tier 3 Per-Game sparse overrides (Game settings)
// Everything defaults to Auto with live resolved display summary.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: drawer

    property bool drawerOpen: false
    // "live" | "pc" | "game"
    property string scope: "live"
    property string targetPcId: ""
    property string targetPcName: ""
    property string targetAppId: ""
    property string targetAppName: ""
    property int settingsRevision: 0
    property string promotedNotice: ""
    property bool bitrateGuideExpanded: false

    readonly property var settings: {
        void drawer.settingsRevision;
        if (drawer.scope === "pc" && drawer.targetPcId.length > 0)
            return App.pcStreamSettings(drawer.targetPcId);
        if (drawer.scope === "game" && drawer.targetPcId.length > 0 && drawer.targetAppId.length > 0)
            return App.gameStreamSettings(drawer.targetPcId, drawer.targetAppId);
        return App.liveStreamSettings;
    }

    readonly property string bitrateExplanationText: {
        const kbps = Number(drawer.settings.maxBitrateKbps || 0);
        if (kbps <= 0) {
            if (Boolean(drawer.settings.isMoonlight))
                return qsTr("Auto picks a fixed target bitrate for your resolution, frame rate, HDR, and codec. Changes apply on reconnect.");
            const ceil = Number(drawer.settings.autoBitrateCeilingMbps || 150);
            const start = Number(drawer.settings.autoBitrateStartMbps || 15);
            const w = Number(drawer.settings.resolvedWidth || 1920);
            const h = Number(drawer.settings.resolvedHeight || 1080);
            const fps = Number(drawer.settings.resolvedFps || 60);
            return qsTr("Auto adapts between 2 and %1 Mbps (starting near %2 Mbps for %3x%4 at %5 Hz). It lowers during congestion and caps at 150 Mbps.")
                .arg(ceil).arg(start).arg(w).arg(h).arg(fps);
        }
        if (kbps <= 10000)
            return qsTr("10 Mbps upper cap. Best for weak Wi-Fi or cellular links. Still adapts down to 2 Mbps during congestion.");
        if (kbps <= 25000)
            return qsTr("25 Mbps upper cap. Fits 720p to 1080p at 60 Hz on busy Wi-Fi. Still adapts down to 2 Mbps during congestion.");
        if (kbps <= 50000)
            return qsTr("50 Mbps upper cap. Fits 1080p at 120 Hz or 1440p at 60 Hz on strong Wi-Fi. Still adapts down to 2 Mbps during congestion.");
        if (kbps <= 100000)
            return qsTr("100 Mbps upper cap. Fits 1440p at 120 to 144 Hz or 4K at 60 Hz over fast Wi-Fi or Ethernet. Still adapts down to 2 Mbps during congestion.");
        if (kbps <= 150000)
            return qsTr("150 Mbps upper cap. Matches Auto's maximum ceiling for 4K at 120 Hz or HDR over Gigabit Ethernet. Still adapts down to 2 Mbps during congestion.");
        return qsTr("250 Mbps upper cap. Raises the ceiling above Auto's 150 Mbps limit for 4K at 120 to 240 Hz, HDR, or 4:4:4 over wired LAN. Still adapts down to 2 Mbps during congestion.");
    }

    readonly property var customFields: drawer.settings.customFields || ({})
    readonly property bool pyrowaveSupported: Boolean(App.displayCapabilities.pyrowaveSupported)
    readonly property bool isAuto: Boolean(drawer.settings.isAuto)
    readonly property bool hasOverrides: drawer.scope === "live"
        ? Boolean(drawer.settings.hasLiveOverrides) || !drawer.isAuto
        : Boolean(drawer.settings.hasOverrides)
    readonly property bool canSaveForGame: drawer.scope === "live"
                                           && Boolean(drawer.settings.canSaveForGame)
    readonly property bool canSaveForPc: drawer.scope === "live"
                                         && Boolean(drawer.settings.canSaveForPc)

    readonly property string drawerTitle: {
        if (drawer.scope === "game")
            return qsTr("Game settings");
        if (drawer.scope === "pc")
            return qsTr("Stream quality");
        return qsTr("Stream quality");
    }

    readonly property string drawerSubtitle: {
        if (drawer.scope === "game") {
            const base = drawer.targetAppName.length > 0 ? drawer.targetAppName : qsTr("Game");
            return drawer.hasOverrides
                ? qsTr("%1 · Custom overrides active").arg(base)
                : qsTr("%1 · Inheriting defaults").arg(base);
        }
        if (drawer.scope === "pc") {
            const pc = drawer.targetPcName.length > 0 ? drawer.targetPcName : qsTr("PC");
            return drawer.hasOverrides
                ? qsTr("%1 · Custom overrides active").arg(pc)
                : qsTr("%1 · Inheriting global defaults").arg(pc);
        }
        return App.resolvedAutoDisplaySummary;
    }

    signal closed()

    function open() {
        drawer.scope = "live";
        drawer.targetPcId = "";
        drawer.targetPcName = "";
        drawer.targetAppId = "";
        drawer.targetAppName = "";
        drawer.promotedNotice = "";
        ++drawer.settingsRevision;
        drawer.drawerOpen = true;
        closeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function openForPc(pcId, pcName) {
        drawer.scope = "pc";
        drawer.targetPcId = String(pcId || "");
        drawer.targetPcName = String(pcName || "");
        drawer.targetAppId = "";
        drawer.targetAppName = "";
        drawer.promotedNotice = "";
        ++drawer.settingsRevision;
        drawer.drawerOpen = true;
        closeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function openForGame(pcId, appId, appName) {
        drawer.scope = "game";
        drawer.targetPcId = String(pcId || "");
        drawer.targetPcName = "";
        drawer.targetAppId = String(appId || "");
        drawer.targetAppName = String(appName || "");
        drawer.promotedNotice = "";
        ++drawer.settingsRevision;
        drawer.drawerOpen = true;
        closeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function close() {
        if (!drawer.drawerOpen)
            return;
        drawer.drawerOpen = false;
        drawer.promotedNotice = "";
        drawer.closed();
    }

    function updateSetting(patch) {
        drawer.promotedNotice = "";
        if (drawer.scope === "pc" && drawer.targetPcId.length > 0)
            App.setPcStreamSettings(drawer.targetPcId, patch);
        else if (drawer.scope === "game" && drawer.targetPcId.length > 0 && drawer.targetAppId.length > 0)
            App.setGameStreamSettings(drawer.targetPcId, drawer.targetAppId, patch);
        else
            App.setLiveStreamSettings(patch);
        ++drawer.settingsRevision;
    }

    function resetAll() {
        drawer.promotedNotice = "";
        if (drawer.scope === "pc" && drawer.targetPcId.length > 0)
            App.resetPcStreamSettings(drawer.targetPcId);
        else if (drawer.scope === "game" && drawer.targetPcId.length > 0 && drawer.targetAppId.length > 0)
            App.resetGameStreamSettings(drawer.targetPcId, drawer.targetAppId);
        else
            App.resetLiveStreamSettings();
        ++drawer.settingsRevision;
    }

    function fieldIsCustom(key) {
        return Boolean(drawer.customFields && drawer.customFields[key]);
    }

    function resetSingleField(key) {
        if (drawer.scope === "live")
            return;
        const patch = {};
        patch[key] = "__inherit__";
        drawer.updateSetting(patch);
    }

    Connections {
        target: App
        function onStreamQuickSettingsChanged() { ++drawer.settingsRevision; }
        function onDisplayCapabilitiesChanged() { ++drawer.settingsRevision; }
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
        { label: qsTr("60 Hz"),  fps: 60 },
        { label: qsTr("90 Hz"),  fps: 90 },
        { label: qsTr("120 Hz"), fps: 120 },
        { label: qsTr("144 Hz"), fps: 144 },
        { label: qsTr("165 Hz"), fps: 165 },
        { label: qsTr("240 Hz"), fps: 240 }
    ]

    readonly property var hdrOptions: [
        { label: qsTr("Auto"),       value: "auto" },
        { label: qsTr("On (HDR10)"), value: "on" },
        { label: qsTr("Off (SDR)"),  value: "off" }
    ]

    readonly property var bitrateOptions: [
        { label: qsTr("Auto"),     kbps: 0 },
        { label: qsTr("10 Mbps"),  kbps: 10000 },
        { label: qsTr("25 Mbps"),  kbps: 25000 },
        { label: qsTr("50 Mbps"),  kbps: 50000 },
        { label: qsTr("100 Mbps"), kbps: 100000 },
        { label: qsTr("150 Mbps"), kbps: 150000 },
        { label: qsTr("250 Mbps"), kbps: 250000 }
    ]

    readonly property var pacingOptions: [
        { label: qsTr("Lowest latency"), value: "lowest_latency" },
        { label: qsTr("Balanced"),       value: "balanced" },
        { label: qsTr("Smooth"),         value: "smooth" }
    ]

    function optionAllowed(group, key) {
        const opts = drawer.settings ? drawer.settings.allowedOptions : null;
        if (!opts)
            return true;
        const bucket = opts[group];
        return !bucket || bucket[String(key)] !== false;
    }

    readonly property var codecOptions: {
        const list = [
            { label: qsTr("Auto"),  value: "auto" },
            { label: qsTr("AV1"),   value: "av1" },
            { label: qsTr("HEVC"),  value: "hevc" },
            { label: qsTr("H.264"), value: "h264" }
        ];
        if (drawer.pyrowaveSupported)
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

    opacity: drawer.drawerOpen ? 1.0 : 0.0
    visible: opacity > 0.0
    enabled: drawer.drawerOpen

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Keys.onEscapePressed: function (event) {
        drawer.close();
        event.accepted = true;
    }

    // Scrim click closes drawer
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        onClicked: drawer.close()
    }

    component PillChoice: AbstractButton {
        id: pill
        property bool activeState: false

        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch - Tokens.s2,
                                 pillText.implicitHeight + pill.topPadding + pill.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        opacity: pill.enabled ? 1.0 : Tokens.disabledOpacity

        Accessible.role: Accessible.Button
        Accessible.name: pill.text
        Accessible.checkable: true
        Accessible.checked: pill.activeState

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: pill.activeState ? Theme.playPillActiveFill
                     : pill.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: 1
                border.color: pill.activeState ? Theme.playPillPrimary : Theme.playPillBorder
            }
            Face.FocusFace {
                active: pill.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: Theme.playPillPrimary
            }
        }

        contentItem: Text {
            id: pillText
            text: pill.text
            font.pixelSize: Tokens.textDetail
            font.weight: pill.activeState ? Font.DemiBold : Font.Normal
            color: !pill.enabled ? Theme.playPillDisabled
                 : pill.activeState ? Theme.playPillPrimary
                 : Theme.playPillText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component KnobHeading: RowLayout {
        id: kh
        required property string label
        required property string fieldKey
        readonly property bool isCustom: drawer.fieldIsCustom(kh.fieldKey)
        Layout.fillWidth: true
        spacing: Tokens.s2

        Text {
            text: kh.label
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: Theme.playPillText
            Layout.fillWidth: true
        }

        Text {
            visible: drawer.scope !== "live"
            text: kh.isCustom ? qsTr("Custom") : qsTr("Default")
            font.pixelSize: Tokens.textCaption
            font.weight: kh.isCustom ? Font.DemiBold : Font.Normal
            color: kh.isCustom ? Theme.playPillPrimary : Theme.playPillMuted
        }

        AbstractButton {
            visible: drawer.scope !== "live" && kh.isCustom
            implicitHeight: Tokens.glyphMd
            leftPadding: Tokens.s2
            rightPadding: Tokens.s2
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Reset to default")
            onClicked: drawer.resetSingleField(kh.fieldKey)

            contentItem: Text {
                text: qsTr("Reset")
                font.pixelSize: Tokens.textCaption
                color: Theme.playPillMuted
                verticalAlignment: Text.AlignVCenter
            }
        }
    }

    Rectangle {
        id: panel
        objectName: "playQuickSettingsPanel"
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: Math.min(Tokens.desktopInspectorWidth,
                        Math.max(Tokens.cardMinWidth, parent.width - Tokens.s8))
        color: Theme.playPillSurface
        border.width: 1
        border.color: Theme.playPillBorder

        // Eat clicks inside panel
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Tokens.s6
            spacing: Tokens.s4

            // Header
            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Text {
                        text: drawer.drawerTitle
                        font.pixelSize: Tokens.textHeading
                        font.weight: Font.DemiBold
                        color: Theme.playPillText
                    }
                    Text {
                        objectName: "playQuickSettingsSubtitle"
                        text: drawer.drawerSubtitle
                        font.pixelSize: Tokens.textDetail
                        color: Theme.playPillMuted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }

                AbstractButton {
                    id: closeBtn
                    objectName: "playQuickSettingsCloseButton"
                    implicitWidth: Tokens.minTouch
                    implicitHeight: Tokens.minTouch
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Done")
                    onClicked: drawer.close()

                    background: Item {
                        Rectangle {
                            anchors.fill: parent
                            radius: Tokens.radiusButton
                            color: closeBtn.hovered ? Theme.playPillHover : "transparent"
                        }
                        Face.FocusFace {
                            active: closeBtn.visualFocus
                            cornerRadius: Tokens.radiusButton
                            ringColor: Theme.playPillPrimary
                        }
                    }

                    contentItem: Text {
                        text: "×"
                        font.pixelSize: Tokens.textHeading
                        color: Theme.playPillText
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            Flickable {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: controlsCol.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: controlsCol
                    width: parent.width
                    spacing: Tokens.s4

                    // 1. Resolution
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        KnobHeading { label: qsTr("Resolution"); fieldKey: "resolution" }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.resolutionOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    enabled: drawer.optionAllowed("resolution", modelData.value)
                                    activeState: String(drawer.settings.resolution || "auto") === modelData.value
                                    onClicked: drawer.updateSetting({ resolution: modelData.value })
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
                                model: drawer.refreshOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    enabled: drawer.optionAllowed("refresh", modelData.fps)
                                    activeState: Number(drawer.settings.maxFps || 0) === modelData.fps
                                    onClicked: drawer.updateSetting({ maxFps: modelData.fps })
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
                                model: drawer.hdrOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    enabled: drawer.optionAllowed("hdr", modelData.value)
                                    activeState: String(drawer.settings.hdr || "auto") === modelData.value
                                    onClicked: drawer.updateSetting({ hdr: modelData.value })
                                }
                            }
                        }
                    }

                    // 4. Bitrate
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        KnobHeading { label: qsTr("Bitrate"); fieldKey: "maxBitrateKbps" }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.bitrateOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: Number(drawer.settings.maxBitrateKbps || 0) === modelData.kbps
                                    onClicked: drawer.updateSetting({ maxBitrateKbps: modelData.kbps })
                                }
                            }
                        }
                        Text {
                            text: drawer.bitrateExplanationText
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        PillChoice {
                            objectName: "playQuickSettingsBitrateGuideToggle"
                            text: drawer.bitrateGuideExpanded
                                  ? qsTr("Hide bitrate guide")
                                  : qsTr("What each bitrate means")
                            activeState: drawer.bitrateGuideExpanded
                            onClicked: drawer.bitrateGuideExpanded = !drawer.bitrateGuideExpanded
                        }
                        Rectangle {
                            visible: drawer.bitrateGuideExpanded
                            Layout.fillWidth: true
                            implicitHeight: guideCol.implicitHeight + Tokens.s6
                            radius: Tokens.radiusButton
                            color: Theme.playPillHover
                            border.width: 1
                            border.color: Theme.playPillBorder

                            ColumnLayout {
                                id: guideCol
                                anchors.fill: parent
                                anchors.margins: Tokens.s3
                                spacing: Tokens.s1

                                Text {
                                    text: qsTr("Auto: Adapts live from 2 to 150 Mbps based on resolution, frame rate, codec, and network headroom (Moonlight picks a fixed target).")
                                    font.pixelSize: Tokens.textCaption
                                    color: Theme.playPillText
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: qsTr("10 Mbps: Weak Wi-Fi or cellular cap.")
                                    font.pixelSize: Tokens.textCaption
                                    color: Theme.playPillMuted
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: qsTr("25 Mbps: Busy Wi-Fi cap for 720p to 1080p at 60 Hz.")
                                    font.pixelSize: Tokens.textCaption
                                    color: Theme.playPillMuted
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: qsTr("50 Mbps: Strong Wi-Fi cap for 1080p at 120 Hz or 1440p at 60 Hz.")
                                    font.pixelSize: Tokens.textCaption
                                    color: Theme.playPillMuted
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: qsTr("100 Mbps: Fast Wi-Fi or Ethernet cap for 1440p at 120 to 144 Hz or 4K at 60 Hz.")
                                    font.pixelSize: Tokens.textCaption
                                    color: Theme.playPillMuted
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: qsTr("150 Mbps: Matches Auto's upper ceiling for 4K at 120 Hz or HDR on Gigabit Ethernet.")
                                    font.pixelSize: Tokens.textCaption
                                    color: Theme.playPillMuted
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: qsTr("250 Mbps: Raises the cap above Auto's 150 Mbps ceiling for 4K at 120 to 240 Hz, HDR, or 4:4:4 over wired LAN.")
                                    font.pixelSize: Tokens.textCaption
                                    color: Theme.playPillMuted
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
                                model: drawer.pacingOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    enabled: drawer.optionAllowed("pacing", modelData.value)
                                    activeState: String(drawer.settings.pacing || "balanced") === modelData.value
                                    onClicked: drawer.updateSetting({ pacing: modelData.value })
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
                                model: drawer.codecOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    enabled: drawer.optionAllowed("codec", modelData.value)
                                    activeState: String(drawer.settings.codec || "auto") === modelData.value
                                    onClicked: drawer.updateSetting({ codec: modelData.value })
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
                                model: drawer.chromaOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    enabled: drawer.optionAllowed("chroma", modelData.value)
                                    activeState: String(drawer.settings.chroma || "420") === modelData.value
                                    onClicked: drawer.updateSetting({ chroma: modelData.value })
                                }
                            }
                        }
                    }

                    // 8. Sound format
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        KnobHeading { label: qsTr("Sound format"); fieldKey: "audioChannels" }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.soundFormatOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: Number(drawer.settings.audioChannels || 0) === modelData.ch
                                    onClicked: drawer.updateSetting({ audioChannels: modelData.ch })
                                }
                            }
                        }
                    }

                    // 9. Display strategy
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        KnobHeading { label: qsTr("Display strategy"); fieldKey: "displayStrategy" }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.displayStrategyOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: String(drawer.settings.displayStrategy || "auto") === modelData.value
                                    onClicked: drawer.updateSetting({ displayStrategy: modelData.value })
                                }
                            }
                        }
                    }

                    // 10. Session mode
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        KnobHeading { label: qsTr("Session mode"); fieldKey: "sessionMode" }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.sessionModeOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: String(drawer.settings.sessionMode || "auto") === modelData.value
                                    onClicked: drawer.updateSetting({ sessionMode: modelData.value })
                                }
                            }
                        }
                    }
                }
            }

            // Scope promotion row (live session only: "This session" + promote actions)
            ColumnLayout {
                visible: drawer.scope === "live"
                Layout.fillWidth: true
                spacing: Tokens.s2

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Theme.playPillBorder
                }

                Text {
                    objectName: "playQuickSettingsScopeNote"
                    text: drawer.promotedNotice.length > 0
                          ? drawer.promotedNotice
                          : qsTr("This session · changes apply live")
                    font.pixelSize: Tokens.textCaption
                    color: drawer.promotedNotice.length > 0
                           ? Theme.playPillPrimary
                           : Theme.playPillMuted
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    PillChoice {
                        objectName: "playQuickSettingsSaveGameButton"
                        visible: drawer.canSaveForGame
                        text: qsTr("Save for this game")
                        onClicked: {
                            if (App.saveLiveSettingsForGame())
                                drawer.promotedNotice = qsTr("Saved for this game.");
                            ++drawer.settingsRevision;
                        }
                    }

                    PillChoice {
                        objectName: "playQuickSettingsSavePcButton"
                        visible: drawer.canSaveForPc
                        text: qsTr("Save for this PC")
                        onClicked: {
                            if (App.saveLiveSettingsForPc())
                                drawer.promotedNotice = qsTr("Saved for this PC.");
                            ++drawer.settingsRevision;
                        }
                    }
                }
            }

            // Footer: Reset to default + Done
            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                PillChoice {
                    objectName: "playQuickSettingsResetButton"
                    text: qsTr("Reset to default")
                    enabled: drawer.hasOverrides
                    onClicked: drawer.resetAll()
                }

                Item { Layout.fillWidth: true }

                PillChoice {
                    text: qsTr("Done")
                    activeState: true
                    onClicked: drawer.close()
                }
            }
        }
    }
}
