// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

ColumnLayout {
    id: section

    required property string slotId
    required property var detail
    required property bool compactRows
    required property string steamTrackpads
    required property var trackpadChoices
    required property string trackpadPick
    required property string hostTouchpadMode
    required property bool motionOn
    required property bool rumbleOn
    required property bool lightbarOn
    required property bool micOn
    required property bool speakerOn

    signal openSettingsForwarded()
    signal refreshRequested()
    signal refreshHardwareSwitchesRequested()

    visible: section.detail.hasMotion === true
             || section.detail.hasRumble === true
             || section.detail.hasLightbar === true
             || section.steamTrackpads !== "none"
             || (section.detail.hasTouchpad === true && section.detail.bound === true)
             || section.detail.hasMicRoute === true
             || section.detail.micArmed === true
             || section.detail.hasSpeakerRoute === true
             || section.detail.hasHapticRoute === true
    spacing: Tokens.s4

    function steamTrackpadLabels() {
        let out = [];
        for (let i = 0; i < section.trackpadChoices.length; ++i)
            out.push(section.trackpadLabelForToken(section.trackpadChoices[i]));
        return out;
    }

    function trackpadLabelForToken(token) {
        if (token === "stick")
            return qsTranslate("ControllerPage", "Right stick");
        if (token === "mouse")
            return qsTranslate("ControllerPage", "Mouse");
        if (token === "off")
            return qsTranslate("ControllerPage", "Off");
        return qsTranslate("ControllerPage", "Touchpad");
    }

    function trackpadTokenForLabel(label) {
        if (label === qsTranslate("ControllerPage", "Right stick"))
            return "stick";
        if (label === qsTranslate("ControllerPage", "Mouse"))
            return "mouse";
        if (label === qsTranslate("ControllerPage", "Off"))
            return "off";
        return "pad";
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader {
            label: qsTranslate("ControllerPage", "This controller")
            Layout.fillWidth: true
        }

        Kit.OutlineButton {
            visible: (section.detail.hasMotion === true && !App.controllers.globalMotionEnabled)
                     || (section.detail.hasRumble === true && !App.controllers.globalRumbleEnabled)
                     || (section.detail.hasLightbar === true && !App.controllers.lightbarFollowGame)
                     || ((section.detail.hasTouchpad === true || section.steamTrackpads !== "none")
                         && !App.controllers.globalTouchpadEnabled)
            size: Kit.DishButton.Small
            text: qsTranslate("ControllerPage", "Forwarded features")
            onClicked: section.openSettingsForwarded()
        }
    }

    Kit.Card {
        Layout.fillWidth: true
        contentItem: ColumnLayout {
            spacing: Tokens.s5

            // Steam Controller trackpads
            GridLayout {
                Layout.fillWidth: true
                visible: section.steamTrackpads !== "none"
                columns: section.compactRows ? 1 : 2
                columnSpacing: Tokens.s6
                rowSpacing: Tokens.s3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Label {
                        text: qsTranslate("ControllerPage", "Trackpads")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.fillWidth: true
                        text: App.controllers.globalTouchpadEnabled
                              ? qsTranslate("ControllerPage",
                                            "Choose how this Steam Controller’s trackpads are forwarded.")
                              : qsTranslate("ControllerPage",
                                            "Touchpad forwarding is currently turned off globally in Settings > Forwarded features.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }

                Kit.ComboButton {
                    options: section.steamTrackpadLabels()
                    value: section.trackpadLabelForToken(section.trackpadPick)
                    onPicked: function (label) {
                        App.controllers.setTrackpadPick(section.slotId, section.trackpadTokenForLabel(label));
                        section.refreshRequested();
                    }
                }
            }

            // PlayStation touchpad (when bound)
            GridLayout {
                Layout.fillWidth: true
                visible: section.steamTrackpads === "none" && section.detail.hasTouchpad === true
                         && section.detail.bound === true
                columns: section.compactRows ? 1 : 2
                columnSpacing: Tokens.s6
                rowSpacing: Tokens.s3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Label {
                        text: qsTranslate("ControllerPage", "Touchpad")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.fillWidth: true
                        text: App.controllers.globalTouchpadEnabled
                              ? qsTranslate("ControllerPage",
                                            "Forward as controller touchpad, PC mouse pointer, or turn off.")
                              : qsTranslate("ControllerPage",
                                            "Touchpad forwarding is currently turned off globally in Settings > Forwarded features.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }

                Kit.SegmentedControl {
                    options: [qsTranslate("ControllerPage", "Touchpad"),
                              qsTranslate("ControllerPage", "Mouse"),
                              qsTranslate("ControllerPage", "Off")]
                    value: section.hostTouchpadMode === "mouse" ? qsTranslate("ControllerPage", "Mouse")
                         : section.hostTouchpadMode === "off" ? qsTranslate("ControllerPage", "Off")
                         : qsTranslate("ControllerPage", "Touchpad")
                    onPicked: function (option) {
                        const token = option === qsTranslate("ControllerPage", "Mouse") ? "mouse"
                                    : option === qsTranslate("ControllerPage", "Off") ? "off" : "pad";
                        if (section.detail.boundConnectionId)
                            App.controllers.setTouchpadMode(section.detail.boundConnectionId, token);
                        section.refreshRequested();
                    }
                }
            }

            Kit.LabeledSwitch {
                Layout.fillWidth: true
                visible: section.detail.hasMotion === true
                label: qsTranslate("ControllerPage", "Motion")
                description: App.controllers.globalMotionEnabled
                             ? qsTranslate("ControllerPage",
                                           "Forward gyro and accelerometer data from this controller.")
                             : qsTranslate("ControllerPage",
                                           "Motion is currently turned off globally in Settings > Forwarded features.")
                checked: section.motionOn
                onToggled: function (on) {
                    App.controllers.setMotionEnabled(section.slotId, on);
                    section.refreshHardwareSwitchesRequested();
                }
            }

            Kit.LabeledSwitch {
                Layout.fillWidth: true
                visible: section.detail.hasRumble === true
                label: qsTranslate("ControllerPage", "Rumble")
                description: App.controllers.globalRumbleEnabled
                             ? qsTranslate("ControllerPage",
                                           "Forward rumble motors to this controller.")
                             : qsTranslate("ControllerPage",
                                           "Rumble is currently turned off globally in Settings > Forwarded features.")
                checked: section.rumbleOn
                onToggled: function (on) {
                    App.controllers.setRumbleEnabled(section.slotId, on);
                    section.refreshHardwareSwitchesRequested();
                }
            }

            // Per-controller Light bar (D-88): Follow game | Off
            GridLayout {
                Layout.fillWidth: true
                visible: section.detail.hasLightbar === true
                columns: section.compactRows ? 1 : 2
                columnSpacing: Tokens.s6
                rowSpacing: Tokens.s3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Label {
                        text: qsTranslate("ControllerPage", "Light bar")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.fillWidth: true
                        text: App.controllers.lightbarFollowGame
                              ? qsTranslate("ControllerPage",
                                            "Let games set this controller’s light bar colour, or keep it off.")
                              : qsTranslate("ControllerPage",
                                            "Light bar is currently turned off globally in Settings > Forwarded features.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }

                Kit.SegmentedControl {
                    options: [qsTranslate("ControllerPage", "Follow game"),
                              qsTranslate("ControllerPage", "Off")]
                    value: section.lightbarOn ? qsTranslate("ControllerPage", "Follow game")
                                              : qsTranslate("ControllerPage", "Off")
                    onPicked: function (option) {
                        App.controllers.setLightbarEnabled(section.slotId,
                                                           option === qsTranslate("ControllerPage", "Follow game"));
                        section.refreshHardwareSwitchesRequested();
                    }
                }
            }

            // Strictly per-controller audio (never global switches per D-4)
            Kit.LabeledSwitch {
                Layout.fillWidth: true
                visible: section.detail.hasMicRoute === true || section.detail.micArmed === true
                label: qsTranslate("ControllerPage", "Microphone")
                description: qsTranslate("ControllerPage",
                                         "Opt-in per controller. Streams this controller’s built-in microphone to the PC.")
                checked: section.micOn
                onToggled: function (on) {
                    App.controllers.setMicEnabled(section.slotId, on);
                    section.refreshHardwareSwitchesRequested();
                }
            }

            GridLayout {
                Layout.fillWidth: true
                visible: section.detail.micArmed === true
                columns: section.compactRows ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s3

                Label {
                    Layout.fillWidth: true
                    text: section.detail.micMuted
                          ? qsTranslate("ControllerPage", "Microphone is muted")
                          : qsTranslate("ControllerPage", "Microphone is live")
                    color: section.detail.micMuted ? Theme.muted : Theme.micChipLive
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                    wrapMode: Text.WordWrap
                }

                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: section.detail.micMuted
                          ? qsTranslate("ControllerPage", "Unmute mic")
                          : qsTranslate("ControllerPage", "Mute mic")
                    onClicked: App.controllers.toggleSlotMicMute(section.slotId)
                }
            }

            Kit.LabeledSwitch {
                Layout.fillWidth: true
                visible: section.detail.hasSpeakerRoute === true || section.detail.hasHapticRoute === true
                label: section.detail.hasHapticRoute === true
                       ? qsTranslate("ControllerPage", "Speaker & haptics")
                       : qsTranslate("ControllerPage", "Speaker")
                description: section.detail.hasHapticRoute === true
                             ? qsTranslate("ControllerPage",
                                           "Play game audio and haptic waveforms through this controller.")
                             : qsTranslate("ControllerPage",
                                           "Play game audio through this controller’s speaker.")
                checked: section.speakerOn
                onToggled: function (on) {
                    App.controllers.setSpeakerEnabled(section.slotId, on);
                    section.refreshHardwareSwitchesRequested();
                }
            }
        }
    }
}
