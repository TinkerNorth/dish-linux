// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayAudioStreamDrawer — Live mid-stream Satellite Audio stream drawer
// matching PlayQuickSettingsDrawer geometry and contrast tokens while
// surfacing live audio health (Opus format/bitrate, PC capture strategy,
// output buffer, audio backend, underruns) plus immediate controls for
// stream sound route, local mute, sound format, and PC sound capture strategy.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: drawer

    property bool drawerOpen: false
    property string pcId: ""
    property string appId: ""
    property var stateMap: ({})
    property int settingsRevision: 0
    property string promotedNotice: ""

    readonly property var settings: {
        void drawer.settingsRevision;
        return App.liveStreamSettings;
    }

    readonly property var telemetry: App.playTelemetryState || ({})
    readonly property bool hostSoundSupported: drawer.stateMap.hostSoundSupported === undefined
                                               ? true : Boolean(drawer.stateMap.hostSoundSupported)
    readonly property bool audioReceiving: Boolean(drawer.stateMap.audioReceiving)
    readonly property bool userLocalSoundMuted: Boolean(drawer.stateMap.userLocalSoundMuted)
    readonly property bool soundPlaying: drawer.telemetry.soundPlaying !== undefined
                                         ? Boolean(drawer.telemetry.soundPlaying)
                                         : Boolean(drawer.stateMap.soundPlaying)
    readonly property string soundBackend: String(drawer.telemetry.soundBackend
                                                  || drawer.stateMap.soundBackend || "")
    readonly property int soundChannels: Number(drawer.stateMap.soundChannels || 0)
    readonly property int soundBitrateKbps: Number(drawer.stateMap.soundBitrateKbps || 128)
    readonly property string soundStrategyActive: String(drawer.stateMap.soundStrategyActive || "")
    readonly property bool soundStrategyLockedByHost: Boolean(drawer.stateMap.soundStrategyLockedByHost)
    readonly property real hostSoundPeriodMs: Number(drawer.stateMap.hostSoundPeriodMs || 0)
    readonly property int soundWaitingFrames: drawer.telemetry.soundWaitingFrames !== undefined
                                              ? Number(drawer.telemetry.soundWaitingFrames)
                                              : Number(drawer.stateMap.soundWaitingFrames || 0)
    readonly property int soundWantedFrames: drawer.telemetry.soundWantedFrames !== undefined
                                             ? Number(drawer.telemetry.soundWantedFrames)
                                             : Number(drawer.stateMap.soundWantedFrames || 0)
    readonly property int soundUnderruns: drawer.telemetry.soundUnderruns !== undefined
                                          ? Number(drawer.telemetry.soundUnderruns)
                                          : Number(drawer.stateMap.soundUnderruns || 0)
    readonly property string audioPlace: String(drawer.stateMap.audioPlace || "")
    readonly property string audioCastName: String(drawer.stateMap.audioCastName || "")
    readonly property string audioRoute: String(drawer.stateMap.audioRoute || "picture")
    readonly property bool showLocalHealth: drawer.audioReceiving && !drawer.userLocalSoundMuted

    readonly property int selectedAudioChannels: Number(drawer.settings.audioChannels || 0)
    readonly property string selectedSoundStrategy: String(drawer.settings.soundStrategy || "auto")
    readonly property bool canSaveForGame: Boolean(drawer.settings.canSaveForGame)
    readonly property bool canSaveForPc: Boolean(drawer.settings.canSaveForPc)

    readonly property string statusText: {
        if (!drawer.hostSoundSupported)
            return qsTr("Not supported on this PC");
        if (drawer.audioReceiving && drawer.userLocalSoundMuted)
            return qsTr("Muted on this device");
        if (drawer.audioReceiving && drawer.soundPlaying)
            return qsTr("Playing here");
        if (drawer.audioReceiving)
            return qsTr("Connected, waiting for audio");
        if (drawer.audioPlace === "cast" && drawer.audioCastName.length > 0)
            return qsTr("Playing on %1").arg(drawer.audioCastName);
        if (drawer.audioPlace === "other")
            return qsTr("Playing on another device");
        return qsTr("Sound off");
    }

    readonly property color statusColor: {
        if (!drawer.hostSoundSupported)
            return Theme.playPillWarning;
        if (drawer.audioReceiving && drawer.userLocalSoundMuted)
            return Theme.playPillMuted;
        if (drawer.audioReceiving && drawer.soundPlaying)
            return Theme.success;
        if (drawer.audioReceiving)
            return Theme.playPillPrimary;
        return Theme.playPillMuted;
    }

    readonly property string formatText: {
        if (!drawer.audioReceiving && drawer.soundChannels <= 0)
            return qsTr("Inactive");
        const ch = drawer.soundChannels > 0 ? drawer.soundChannels : 2;
        const layout = ch >= 8 ? "7.1" : (ch >= 6 ? "5.1" : (ch === 1 ? "1.0" : "2.0"));
        return qsTr("Opus · 48 kHz · 5 ms · %1 · %2 kbps").arg(layout).arg(drawer.soundBitrateKbps);
    }

    readonly property string captureText: {
        let base = qsTr("Inactive");
        if (drawer.soundStrategyActive === "virtual_sink")
            base = qsTr("Virtual device (PC speakers quiet)");
        else if (drawer.soundStrategyActive === "loopback_shared")
            base = qsTr("Shared with PC speakers");
        if (drawer.hostSoundPeriodMs > 0 && drawer.soundStrategyActive.length > 0) {
            const rounded = Math.round(drawer.hostSoundPeriodMs * 10) / 10;
            return qsTr("%1 · %2 ms").arg(base).arg(rounded);
        }
        return base;
    }

    readonly property string bufferText: {
        if (!drawer.showLocalHealth || drawer.soundWantedFrames <= 0)
            return "";
        const waitingMs = Math.max(0, Math.round(drawer.soundWaitingFrames / 48));
        const targetMs = Math.max(0, Math.round(drawer.soundWantedFrames / 48));
        return qsTr("%1 ms (target %2 ms)").arg(waitingMs).arg(targetMs);
    }

    readonly property string backendText: {
        if (!drawer.showLocalHealth || drawer.soundBackend.length === 0)
            return "";
        if (drawer.soundBackend === "pipewire")
            return qsTr("PipeWire (5 ms)");
        if (drawer.soundBackend === "sdl2")
            return qsTr("SDL2 audio");
        return drawer.soundBackend;
    }

    readonly property string captureHelpText: {
        if (drawer.selectedSoundStrategy === "virtual_sink")
            return qsTr("Routes PC sound through a virtual audio device so your PC speakers stay quiet while streaming.");
        if (drawer.selectedSoundStrategy === "loopback_shared")
            return qsTr("Captures your PC speakers so sound plays on both the PC and this device.");
        return qsTr("Uses Satellite settings on this PC. Prefers a virtual audio device so PC speakers stay quiet.");
    }

    signal closed()

    function open() {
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
        App.setLiveStreamSettings(patch);
        ++drawer.settingsRevision;
    }

    Connections {
        target: App
        function onStreamQuickSettingsChanged() { ++drawer.settingsRevision; }
    }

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

    component FactRow: RowLayout {
        id: factRow
        property string labelText: ""
        property string valueText: ""
        property color valueColor: Theme.playPillText
        Layout.fillWidth: true
        spacing: Tokens.s3

        Text {
            text: factRow.labelText
            font.pixelSize: Tokens.textCaption
            color: Theme.playPillMuted
        }
        Text {
            text: factRow.valueText
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textMonoDetail
            color: factRow.valueColor
            horizontalAlignment: Text.AlignRight
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }

    Rectangle {
        id: panel
        objectName: "playAudioStreamPanel"
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: Math.min(Tokens.desktopInspectorWidth,
                        Math.max(Tokens.cardMinWidth, parent.width - Tokens.s8))
        color: Theme.playPillSurface
        border.width: 1
        border.color: Theme.playPillBorder

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Tokens.s6
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Text {
                    text: qsTr("Audio stream")
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.playPillText
                    Layout.fillWidth: true
                }

                AbstractButton {
                    id: closeBtn
                    objectName: "playAudioStreamCloseButton"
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

                    // Live audio state card
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: stateCol.implicitHeight + Tokens.s8
                        radius: Tokens.radiusButton
                        color: Theme.playPillHover
                        border.width: 1
                        border.color: Theme.playPillBorder

                        ColumnLayout {
                            id: stateCol
                            anchors.fill: parent
                            anchors.margins: Tokens.s4
                            spacing: Tokens.s2

                            Text {
                                text: qsTr("Live audio")
                                font.pixelSize: Tokens.textCaption
                                font.weight: Font.DemiBold
                                color: Theme.playPillMuted
                            }

                            FactRow {
                                labelText: qsTr("Status")
                                valueText: drawer.statusText
                                valueColor: drawer.statusColor
                            }

                            FactRow {
                                labelText: qsTr("Format")
                                valueText: drawer.formatText
                            }

                            FactRow {
                                labelText: qsTr("PC capture")
                                valueText: drawer.captureText
                            }

                            FactRow {
                                visible: drawer.bufferText.length > 0
                                labelText: qsTr("Output buffer")
                                valueText: drawer.bufferText
                            }

                            FactRow {
                                visible: drawer.backendText.length > 0
                                labelText: qsTr("Audio output")
                                valueText: drawer.backendText
                            }

                            FactRow {
                                visible: drawer.showLocalHealth && drawer.soundPlaying
                                labelText: qsTr("Underruns")
                                valueText: String(drawer.soundUnderruns)
                                valueColor: drawer.soundUnderruns > 0
                                            ? Theme.playPillWarning : Theme.playPillText
                            }
                        }
                    }

                    // 1. Stream sound route
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        Text {
                            text: qsTr("Stream sound")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            PillChoice {
                                objectName: "audioStreamRouteWithScreen"
                                text: qsTr("With the screen")
                                enabled: drawer.hostSoundSupported
                                activeState: drawer.audioRoute !== "none"
                                onClicked: {
                                    if (drawer.pcId.length > 0)
                                        App.setScreenSoundRoute(drawer.pcId, "picture");
                                }
                            }
                            PillChoice {
                                objectName: "audioStreamRouteOff"
                                text: qsTr("Off")
                                enabled: drawer.hostSoundSupported
                                activeState: drawer.audioRoute === "none"
                                onClicked: {
                                    if (drawer.pcId.length > 0)
                                        App.setScreenSoundRoute(drawer.pcId, "none");
                                }
                            }
                        }
                        Text {
                            text: qsTr("With the screen plays PC sound here while watching. Off stops sending sound from the PC.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    // 2. Local device mute
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        Text {
                            text: qsTr("This device")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            PillChoice {
                                objectName: "audioStreamLocalActive"
                                text: qsTr("Active")
                                enabled: drawer.audioReceiving
                                activeState: !drawer.userLocalSoundMuted
                                onClicked: {
                                    if (drawer.pcId.length > 0)
                                        App.setScreenSoundLocalMuted(drawer.pcId, false);
                                }
                            }
                            PillChoice {
                                objectName: "audioStreamLocalMuted"
                                text: qsTr("Muted locally")
                                enabled: drawer.audioReceiving
                                activeState: drawer.userLocalSoundMuted
                                onClicked: {
                                    if (drawer.pcId.length > 0)
                                        App.setScreenSoundLocalMuted(drawer.pcId, true);
                                }
                            }
                        }
                        Text {
                            text: qsTr("Silences sound on this device without changing PC speakers or stopping the audio stream.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    // 3. Sound format
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        Text {
                            text: qsTr("Sound format")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            PillChoice {
                                text: qsTr("Auto")
                                enabled: drawer.hostSoundSupported
                                activeState: drawer.selectedAudioChannels === 0
                                onClicked: drawer.updateSetting({ audioChannels: 0 })
                            }
                            PillChoice {
                                text: qsTr("Stereo")
                                enabled: drawer.hostSoundSupported
                                activeState: drawer.selectedAudioChannels === 2
                                onClicked: drawer.updateSetting({ audioChannels: 2 })
                            }
                            PillChoice {
                                text: qsTr("5.1 surround")
                                enabled: drawer.hostSoundSupported
                                activeState: drawer.selectedAudioChannels === 6
                                onClicked: drawer.updateSetting({ audioChannels: 6 })
                            }
                            PillChoice {
                                text: qsTr("7.1 surround")
                                enabled: drawer.hostSoundSupported
                                activeState: drawer.selectedAudioChannels === 8
                                onClicked: drawer.updateSetting({ audioChannels: 8 })
                            }
                        }
                        Text {
                            text: qsTr("Stereo uses 128 kbps, 5.1 uses 256 kbps, and 7.1 uses 320 kbps Opus. Changing channel layout briefly reconnects.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }

                    // 4. PC sound capture strategy
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2
                        Text {
                            text: qsTr("PC sound capture")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Text {
                            visible: drawer.soundStrategyLockedByHost
                            text: qsTr("Set by Satellite on this PC.")
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillWarning
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            PillChoice {
                                text: qsTr("Auto")
                                enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                                activeState: drawer.selectedSoundStrategy === "auto"
                                onClicked: drawer.updateSetting({ soundStrategy: "auto" })
                            }
                            PillChoice {
                                text: qsTr("Virtual")
                                enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                                activeState: drawer.selectedSoundStrategy === "virtual_sink"
                                onClicked: drawer.updateSetting({ soundStrategy: "virtual_sink" })
                            }
                            PillChoice {
                                text: qsTr("Shared")
                                enabled: drawer.hostSoundSupported && !drawer.soundStrategyLockedByHost
                                activeState: drawer.selectedSoundStrategy === "loopback_shared"
                                onClicked: drawer.updateSetting({ soundStrategy: "loopback_shared" })
                            }
                        }
                        Text {
                            text: drawer.captureHelpText
                            font.pixelSize: Tokens.textCaption
                            color: Theme.playPillMuted
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Theme.playPillBorder
                }

                Text {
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
                        visible: drawer.canSaveForGame
                        text: qsTr("Save for this game")
                        onClicked: {
                            if (drawer.pcId.length > 0 && drawer.appId.length > 0) {
                                App.setGameStreamSettings(drawer.pcId, drawer.appId, {
                                    audioChannels: drawer.selectedAudioChannels,
                                    soundStrategy: drawer.selectedSoundStrategy
                                });
                                drawer.promotedNotice = qsTr("Saved audio settings for this game.");
                                ++drawer.settingsRevision;
                            }
                        }
                    }

                    PillChoice {
                        visible: drawer.canSaveForPc
                        text: qsTr("Save for this PC")
                        onClicked: {
                            if (drawer.pcId.length > 0) {
                                App.setPcStreamSettings(drawer.pcId, {
                                    audioChannels: drawer.selectedAudioChannels,
                                    soundStrategy: drawer.selectedSoundStrategy
                                });
                                drawer.promotedNotice = qsTr("Saved audio settings for this PC.");
                                ++drawer.settingsRevision;
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                PillChoice {
                    text: qsTr("Reset to default")
                    onClicked: drawer.updateSetting({ audioChannels: 0, soundStrategy: "auto" })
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
