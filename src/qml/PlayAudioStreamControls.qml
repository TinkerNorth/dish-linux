// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

ColumnLayout {
    id: ctrl

    required property string pcId
    required property bool isMoonlight
    required property bool hostSoundSupported
    required property bool audioReceiving
    required property bool userLocalSoundMuted
    required property bool soundElsewhere
    required property bool showCapturedMismatch
    required property bool soundStrategyLockedByHost
    required property string audioRoute
    required property int selectedAudioChannels
    required property string selectedSoundStrategy
    required property string capturedLayoutName
    required property string soundLayoutName
    required property string autoLayoutSummary
    required property string captureHelpText

    signal settingUpdated(var patch)

    spacing: Tokens.s4

    // OS-neutral capturedChannels mismatch notice
    Rectangle {
        objectName: "audioStreamCapturedMismatchBanner"
        visible: ctrl.showCapturedMismatch
        Layout.fillWidth: true
        implicitHeight: mismatchCol.implicitHeight + Tokens.s6
        radius: Tokens.radiusButton
        color: Theme.playPillHover
        border.width: 1
        border.color: Theme.playPillWarning

        ColumnLayout {
            id: mismatchCol
            anchors.fill: parent
            anchors.margins: Tokens.s3
            spacing: Tokens.s2

            Text {
                text: qsTranslate("PlayAudioStreamDrawer",
                                  "PC is capturing %1 from its current speakers. Switch to Virtual sound for %2.")
                    .arg(ctrl.capturedLayoutName)
                    .arg(ctrl.soundLayoutName)
                font.pixelSize: Tokens.textCaption
                color: Theme.playPillWarning
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            Kit.DarkCinemaButton {
                visible: !ctrl.soundStrategyLockedByHost
                text: qsTranslate("PlayAudioStreamDrawer", "Switch to Virtual sound")
                active: true
                onClicked: ctrl.settingUpdated({ soundStrategy: "virtual_sink" })
            }
        }
    }

    // 1. Where sound plays (Satellite 4-mode routing)
    ColumnLayout {
        visible: !ctrl.isMoonlight
        Layout.fillWidth: true
        spacing: Tokens.s2
        Text {
            text: qsTranslate("PlayAudioStreamDrawer", "Where sound plays")
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: Theme.playPillText
        }
        Kit.DarkCinemaButton {
            objectName: "audioStreamBringSoundHereButton"
            visible: ctrl.soundElsewhere
            text: qsTranslate("PlayAudioStreamDrawer", "Bring sound here")
            active: true
            onClicked: {
                if (ctrl.pcId.length > 0)
                    App.play.setScreenSoundRoute(ctrl.pcId, "with_stream");
            }
        }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Kit.DarkCinemaButton {
                objectName: "audioStreamRouteDeviceOnly"
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "This device only")
                enabled: ctrl.hostSoundSupported
                active: (ctrl.audioRoute === "with_stream"
                         || ctrl.audioRoute === "device_only"
                         || ctrl.audioRoute === "picture")
                        && ctrl.selectedSoundStrategy !== "loopback_shared"
                onClicked: {
                    if (ctrl.pcId.length > 0)
                        App.play.setScreenSoundRoute(ctrl.pcId, "with_stream");
                    if (!ctrl.soundStrategyLockedByHost
                        && ctrl.selectedSoundStrategy === "loopback_shared")
                        ctrl.settingUpdated({ soundStrategy: "virtual_sink" });
                }
            }
            Kit.DarkCinemaButton {
                objectName: "audioStreamRouteBoth"
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Here + PC speakers")
                enabled: ctrl.hostSoundSupported && !ctrl.soundStrategyLockedByHost
                active: ctrl.audioRoute === "both"
                        || ((ctrl.audioRoute === "with_stream"
                             || ctrl.audioRoute === "picture")
                            && ctrl.selectedSoundStrategy === "loopback_shared")
                onClicked: {
                    if (ctrl.pcId.length > 0)
                        App.play.setScreenSoundRoute(ctrl.pcId, "both");
                    if (!ctrl.soundStrategyLockedByHost)
                        ctrl.settingUpdated({ soundStrategy: "loopback_shared" });
                }
            }
            Kit.DarkCinemaButton {
                objectName: "audioStreamRoutePcOnly"
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "PC speakers only")
                enabled: ctrl.hostSoundSupported
                active: ctrl.audioRoute === "pc_only"
                onClicked: {
                    if (ctrl.pcId.length > 0)
                        App.play.setScreenSoundRoute(ctrl.pcId, "pc_only");
                }
            }
            Kit.DarkCinemaButton {
                objectName: "audioStreamRouteOff"
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Off")
                enabled: ctrl.hostSoundSupported
                active: ctrl.audioRoute === "off" || ctrl.audioRoute === "none"
                onClicked: {
                    if (ctrl.pcId.length > 0)
                        App.play.setScreenSoundRoute(ctrl.pcId, "off");
                }
            }
        }
    }

    // 2. Local device mute (Satellite + Moonlight)
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        Text {
            text: qsTranslate("PlayAudioStreamDrawer", "This device")
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: Theme.playPillText
        }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Kit.DarkCinemaButton {
                objectName: "audioStreamLocalActive"
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Active")
                enabled: ctrl.audioReceiving
                active: !ctrl.userLocalSoundMuted
                onClicked: {
                    if (ctrl.pcId.length > 0)
                        App.play.setScreenSoundLocalMuted(ctrl.pcId, false);
                }
            }
            Kit.DarkCinemaButton {
                objectName: "audioStreamLocalMuted"
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Muted locally")
                enabled: ctrl.audioReceiving
                active: ctrl.userLocalSoundMuted
                onClicked: {
                    if (ctrl.pcId.length > 0)
                        App.play.setScreenSoundLocalMuted(ctrl.pcId, true);
                }
            }
        }
        Text {
            text: qsTranslate("PlayAudioStreamDrawer",
                              "Silences sound on this device without changing PC speakers or stopping the audio stream.")
            font.pixelSize: Tokens.textCaption
            color: Theme.playPillMuted
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }

    // 3. Sound format (Satellite live 7.1 <-> 5.1 <-> 2.0 + Moonlight)
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        Text {
            text: qsTranslate("PlayAudioStreamDrawer", "Sound format")
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: Theme.playPillText
        }
        Text {
            objectName: "audioStreamAutoLayoutSummary"
            text: ctrl.autoLayoutSummary
            font.pixelSize: Tokens.textCaption
            color: Theme.playPillMuted
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Kit.DarkCinemaButton {
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Auto")
                enabled: ctrl.hostSoundSupported
                active: ctrl.selectedAudioChannels === 0
                onClicked: ctrl.settingUpdated({ audioChannels: 0 })
            }
            Kit.DarkCinemaButton {
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Stereo")
                enabled: ctrl.hostSoundSupported
                active: ctrl.selectedAudioChannels === 2
                onClicked: ctrl.settingUpdated({ audioChannels: 2 })
            }
            Kit.DarkCinemaButton {
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "5.1 surround")
                enabled: ctrl.hostSoundSupported
                active: ctrl.selectedAudioChannels === 6
                onClicked: ctrl.settingUpdated({ audioChannels: 6 })
            }
            Kit.DarkCinemaButton {
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "7.1 surround")
                enabled: ctrl.hostSoundSupported
                active: ctrl.selectedAudioChannels === 8
                onClicked: ctrl.settingUpdated({ audioChannels: 8 })
            }
        }
        Text {
            text: ctrl.isMoonlight
                  ? qsTranslate("PlayAudioStreamDrawer",
                                "Changes to surround format on Moonlight reconnect the session.")
                  : qsTranslate("PlayAudioStreamDrawer",
                                "Stereo uses 128 kbps, 5.1 uses 256 kbps, and 7.1 uses 320 kbps Opus. Channel switches apply live.")
            font.pixelSize: Tokens.textCaption
            color: Theme.playPillMuted
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }

    // 4. PC sound capture strategy (Satellite only)
    ColumnLayout {
        visible: !ctrl.isMoonlight
        Layout.fillWidth: true
        spacing: Tokens.s2
        Text {
            text: qsTranslate("PlayAudioStreamDrawer", "PC sound capture")
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: Theme.playPillText
        }
        Text {
            visible: ctrl.soundStrategyLockedByHost
            text: qsTranslate("PlayAudioStreamDrawer", "Set by Satellite on this PC.")
            font.pixelSize: Tokens.textCaption
            color: Theme.playPillWarning
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Kit.DarkCinemaButton {
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Auto")
                enabled: ctrl.hostSoundSupported && !ctrl.soundStrategyLockedByHost
                active: ctrl.selectedSoundStrategy === "auto"
                onClicked: ctrl.settingUpdated({ soundStrategy: "auto" })
            }
            Kit.DarkCinemaButton {
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Virtual")
                enabled: ctrl.hostSoundSupported && !ctrl.soundStrategyLockedByHost
                active: ctrl.selectedSoundStrategy === "virtual_sink"
                onClicked: ctrl.settingUpdated({ soundStrategy: "virtual_sink" })
            }
            Kit.DarkCinemaButton {
                radioRole: true
                text: qsTranslate("PlayAudioStreamDrawer", "Shared")
                enabled: ctrl.hostSoundSupported && !ctrl.soundStrategyLockedByHost
                active: ctrl.selectedSoundStrategy === "loopback_shared"
                onClicked: ctrl.settingUpdated({ soundStrategy: "loopback_shared" })
            }
        }
        Text {
            text: ctrl.captureHelpText
            font.pixelSize: Tokens.textCaption
            color: Theme.playPillMuted
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }
}
