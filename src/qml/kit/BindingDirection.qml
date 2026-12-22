// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome

RowLayout {
    id: line
    required property string caption
    required property int labelWidth
    required property int rowHeight
    required property bool paused
    property var features: []
    readonly property var glyphs: [...new Set(line.features.map(line.glyphFor))]
    readonly property int iconSize: Math.max(Tokens.glyphSm, line.rowHeight - Tokens.s3)
    readonly property string summary: line.features.length > 0
                                      ? line.features.map(line.featureName).join(", ")
                                      : line.paused ? qsTranslate("HomePage", "Paused") : qsTr("No feedback")
    readonly property string description: line.caption + " " + line.summary

    Layout.fillWidth: true
    Layout.preferredHeight: line.rowHeight
    spacing: Tokens.s6

    function glyphFor(key) {
        switch (key) {
        case "motion": return "cap-motion";
        case "touchpad": return "cap-touchpad";
        case "extendedButtons": return "tune";
        case "mic": return "cap-mic";
        case "triggerEffects": return "cap-trigger-effects";
        case "lightbar":
        case "micLed":
        case "playerLeds": return "cap-lightbar";
        case "speaker": return "cap-speaker";
        case "rumble":
        case "triggerRumble":
        case "hapticAudio": return "cap-rumble";
        default: return "pad";
        }
    }

    function featureName(feature) {
        switch (feature) {
        case "gamepad":
            return qsTranslate("BindingDraft", "Buttons & sticks");
        case "triggers":
            return qsTranslate("BindingDraft", "Analog triggers");
        case "motion":
            return qsTranslate("BindingDraft", "Motion");
        case "touchpad":
            return qsTranslate("BindingDraft", "Touchpad");
        case "mouse":
            return qsTranslate("BindingDraft", "Mouse");
        case "rumble":
            return qsTranslate("BindingDraft", "Rumble");
        case "triggerRumble":
            return qsTranslate("BindingDraft", "Trigger rumble");
        case "lightbar":
            return qsTranslate("BindingDraft", "Light bar");
        case "triggerEffects":
            return qsTranslate("BindingDraft", "Adaptive triggers");
        case "playerLeds":
            return qsTranslate("BindingDraft", "Player LEDs");
        case "extendedButtons":
            return qsTranslate("BindingDraft", "Extended buttons");
        case "micLed":
            return qsTranslate("BindingDraft", "Mic mute LED");
        case "mic":
            return qsTranslate("BindingDraft", "Microphone");
        case "speaker":
            return qsTranslate("BindingDraft", "Speaker");
        case "hapticAudio":
            return qsTranslate("BindingDraft", "Haptic audio");
        }
        return feature;
    }

    Text {
        Layout.preferredWidth: line.labelWidth
        text: line.caption
        color: Theme.muted
        font.pixelSize: Tokens.textDetail
        maximumLineCount: 1
        elide: Text.ElideRight
        Accessible.ignored: true
    }

    Item {
        id: strip
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredHeight: line.iconSize
        readonly property int capacity: Math.max(0, Math.floor((strip.width + Tokens.s3)
                                                        / (line.iconSize + Tokens.s3)))
        readonly property bool shortened: line.glyphs.length > strip.capacity
        readonly property int shown: strip.shortened ? Math.max(0, strip.capacity - 1) : line.glyphs.length
        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: Tokens.s3
            Repeater {
                model: strip.shown
                delegate: BrandGlyph {
                    id: icon
                    required property int index
                    width: line.iconSize
                    height: line.iconSize
                    glyph: line.glyphs[icon.index] || ""
                    tintColor: Theme.onSurface
                }
            }
            Text {
                visible: strip.shortened || line.glyphs.length === 0
                text: strip.shortened ? "…" : "–"
                font.pixelSize: Tokens.cardFontBody
                color: Theme.muted
                Accessible.ignored: true
            }
        }
        HoverHandler { id: hover }
        DishToolTip {
            text: line.description
            visible: hover.hovered
        }
    }
}
