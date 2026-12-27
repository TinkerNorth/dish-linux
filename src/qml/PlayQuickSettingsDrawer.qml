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

    readonly property var settings: {
        void drawer.settingsRevision;
        if (drawer.scope === "pc" && drawer.targetPcId.length > 0)
            return App.pcStreamSettings(drawer.targetPcId);
        if (drawer.scope === "game" && drawer.targetPcId.length > 0 && drawer.targetAppId.length > 0)
            return App.gameStreamSettings(drawer.targetPcId, drawer.targetAppId);
        return App.liveStreamSettings;
    }

    readonly property var customFields: drawer.settings.customFields || ({})
    readonly property var hostCaps: drawer.settings.hostCapabilities || ({})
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

    function resolutionAllowed(value) {
        if (value === "auto" || value === "native")
            return true;
        const hc = drawer.hostCaps;
        if (!hc || !Boolean(hc.known))
            return true;
        const strat = String(drawer.settings.displayStrategy || "auto");
        const vMaxW = Number(hc.virtualDisplayMaxWidth || 0);
        const vMaxH = Number(hc.virtualDisplayMaxHeight || 0);
        const eMaxW = Number(hc.maxEncoderWidth || 0);
        const eMaxH = Number(hc.maxEncoderHeight || 0);
        let maxW = eMaxW;
        let maxH = eMaxH;
        if (strat !== "physical" && vMaxW > 0 && vMaxH > 0) {
            maxW = maxW > 0 ? Math.min(maxW, vMaxW) : vMaxW;
            maxH = maxH > 0 ? Math.min(maxH, vMaxH) : vMaxH;
        }
        if (maxW <= 0 || maxH <= 0)
            return true;
        let w = 0;
        let h = 0;
        if (value === "720p") { w = 1280; h = 720; }
        else if (value === "1080p") { w = 1920; h = 1080; }
        else if (value === "1440p") { w = 2560; h = 1440; }
        else if (value === "4k") { w = 3840; h = 2160; }
        return w <= maxW && h <= maxH;
    }

    function refreshAllowed(fps) {
        if (fps <= 0)
            return true;
        const hc = drawer.hostCaps;
        if (!hc || !Boolean(hc.known))
            return true;
        const strat = String(drawer.settings.displayStrategy || "auto");
        const vHz = Number(hc.virtualDisplayMaxRefreshHz || 0);
        const pHz = Number(hc.physicalMaxRefreshHz || 0);
        let maxHz = 0;
        if (strat === "virtual")
            maxHz = vHz;
        else if (strat === "physical")
            maxHz = pHz;
        else
            maxHz = Math.max(vHz, pHz);
        return maxHz <= 0 || fps <= maxHz;
    }

    function hdrAllowed(value) {
        if (value !== "on")
            return true;
        const hc = drawer.hostCaps;
        if (hc && Boolean(hc.known) && hc.hdr10Supported === false)
            return false;
        return true;
    }

    function pacingAllowed(value) {
        const hc = drawer.hostCaps;
        if (!hc || !Boolean(hc.known) || !hc.pacingModes || hc.pacingModes.length === 0)
            return true;
        return hc.pacingModes.indexOf(value) >= 0;
    }

    function codecAllowed(value) {
        if (value === "auto")
            return true;
        const caps = App.displayCapabilities || ({});
        if (value === "pyrowave") {
            const hc = drawer.hostCaps;
            return Boolean(caps.pyrowaveSupported)
                   && (!hc || !Boolean(hc.known) || Boolean(hc.pyrowave));
        }
        if (value === "av1" && caps.av1Supported === false)
            return false;
        if (value === "hevc" && caps.hevcSupported === false)
            return false;
        const hc = drawer.hostCaps;
        if (hc && Boolean(hc.known) && hc.codecs && hc.codecs.length > 0)
            return hc.codecs.indexOf(value) >= 0;
        return true;
    }

    function chromaAllowed(value) {
        if (value !== "444")
            return true;
        const caps = App.displayCapabilities || ({});
        if (!Boolean(caps.chroma444Supported))
            return false;
        const hc = drawer.hostCaps;
        if (hc && Boolean(hc.known) && !Boolean(hc.chroma444))
            return false;
        return true;
    }

    readonly property var codecOptions: {
        const list = [
            { label: qsTr("Auto"),  value: "auto" },
            { label: qsTr("AV1"),   value: "av1" },
            { label: qsTr("HEVC"),  value: "hevc" },
            { label: qsTr("H.264"), value: "h264" }
        ];
        if (Boolean((App.displayCapabilities || ({})).pyrowaveSupported))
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
                                    enabled: drawer.resolutionAllowed(modelData.value)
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
                                    enabled: drawer.refreshAllowed(modelData.fps)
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
                                    enabled: drawer.hdrAllowed(modelData.value)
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
                                    enabled: drawer.pacingAllowed(modelData.value)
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
                                    enabled: drawer.codecAllowed(modelData.value)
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
                                    enabled: drawer.chromaAllowed(modelData.value)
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
