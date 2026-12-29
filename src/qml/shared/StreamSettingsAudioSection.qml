// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

ColumnLayout {
    id: audioSec

    required property bool showAudioSection
    required property bool isMoonlight
    required property bool showProvenance
    required property var settings
    required property var customFields
    required property var soundFormatOptions
    required property var soundStrategyOptions
    required property color headingColor
    required property color mutedColor
    required property color primaryColor
    required property color activeFillColor
    required property color hoverFillColor
    required property color borderColor
    required property color disabledTextColor

    signal settingChanged(var patch)
    signal fieldReset(string fieldKey)

    visible: audioSec.showAudioSection
    spacing: Tokens.s4

    function fieldIsCustom(key) {
        return Boolean(audioSec.customFields && audioSec.customFields[key]);
    }

    component AudioPill: AbstractButton {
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
                color: pill.activeState ? audioSec.activeFillColor
                     : pill.hovered ? audioSec.hoverFillColor
                     : "transparent"
                border.width: 1
                border.color: pill.activeState ? audioSec.primaryColor : audioSec.borderColor
            }
            Face.FocusFace {
                active: pill.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: audioSec.primaryColor
            }
        }

        contentItem: Text {
            id: pillText
            text: pill.text
            font.pixelSize: Tokens.textDetail
            font.weight: pill.activeState ? Font.DemiBold : Font.Normal
            color: !pill.enabled ? audioSec.disabledTextColor
                 : pill.activeState ? audioSec.primaryColor
                 : audioSec.headingColor
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    component AudioHeading: RowLayout {
        id: kh
        required property string label
        required property string fieldKey
        readonly property bool isCustom: audioSec.fieldIsCustom(kh.fieldKey)
        Layout.fillWidth: true
        spacing: Tokens.s2

        Text {
            text: kh.label
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: audioSec.headingColor
            Layout.fillWidth: true
        }

        Text {
            visible: audioSec.showProvenance
            text: kh.isCustom ? qsTranslate("StreamSettingsEditor", "Custom")
                              : qsTranslate("StreamSettingsEditor", "Default")
            font.pixelSize: Tokens.textCaption
            font.weight: kh.isCustom ? Font.DemiBold : Font.Normal
            color: kh.isCustom ? audioSec.primaryColor : audioSec.mutedColor
        }

        AbstractButton {
            visible: audioSec.showProvenance && kh.isCustom
            implicitHeight: Tokens.glyphMd
            leftPadding: Tokens.s2
            rightPadding: Tokens.s2
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTranslate("StreamSettingsEditor", "Reset to default")
            onClicked: audioSec.fieldReset(kh.fieldKey)

            contentItem: Text {
                text: qsTranslate("StreamSettingsEditor", "Reset")
                font.pixelSize: Tokens.textCaption
                color: audioSec.mutedColor
                verticalAlignment: Text.AlignVCenter
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: audioSec.borderColor
    }

    Text {
        text: qsTranslate("StreamSettingsEditor", "Audio")
        font.pixelSize: Tokens.textCaption
        font.weight: Font.DemiBold
        color: audioSec.mutedColor
        Layout.fillWidth: true
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s2
        AudioHeading {
            label: qsTranslate("StreamSettingsEditor", "Sound format")
            fieldKey: "audioChannels"
        }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: audioSec.soundFormatOptions
                delegate: AudioPill {
                    required property var modelData
                    text: modelData.label
                    activeState: Number(audioSec.settings.audioChannels || 0) === modelData.ch
                    onClicked: audioSec.settingChanged({ audioChannels: modelData.ch })
                }
            }
        }
    }

    ColumnLayout {
        visible: !audioSec.isMoonlight
        Layout.fillWidth: true
        spacing: Tokens.s2
        AudioHeading {
            label: qsTranslate("StreamSettingsEditor", "PC sound capture")
            fieldKey: "soundStrategy"
        }
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2
            Repeater {
                model: audioSec.soundStrategyOptions
                delegate: AudioPill {
                    required property var modelData
                    text: modelData.label
                    activeState: String(audioSec.settings.soundStrategy || "auto") === modelData.value
                    onClicked: audioSec.settingChanged({ soundStrategy: modelData.value })
                }
            }
        }
    }
}
