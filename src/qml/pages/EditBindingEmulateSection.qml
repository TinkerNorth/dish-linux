// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

GridLayout {
    id: emulateRoot

    required property string slotId
    required property bool bindable
    required property bool wideBindingLayout
    required property BindingDraft draft
    required property bool hasRememberedType
    required property var types
    required property var canonicalRows

    signal typeSelected(int typeId, string typeName)
    signal draftPathQuickFixed(string desiredPath)
    signal hardwareSnapshotDirty()

    function typesEqual(a, b) {
        if (!a || !b || a.length !== b.length)
            return false;
        for (let i = 0; i < a.length; ++i) {
            if (a[i].type !== b[i].type || a[i].name !== b[i].name
                    || (a[i].description || "") !== (b[i].description || "")) {
                return false;
            }
        }
        return true;
    }

    function moonlightTypeList() {
        return [
            { type: App.setup.moonlightAutoType,
              name: qsTranslate("EditBindingPage", "Auto (Match controller)"),
              description: qsTranslate("EditBindingPage", "PlayStation if motion-capable, otherwise Xbox.") },
            { type: 1, name: qsTranslate("EditBindingPage", "Xbox"),
              description: qsTranslate("EditBindingPage", "Broadest Windows game compatibility.") },
            { type: 2, name: qsTranslate("EditBindingPage", "PlayStation"),
              description: qsTranslate("EditBindingPage", "Carries gyro and touchpad over Moonlight.") },
            { type: 3, name: qsTranslate("EditBindingPage", "Nintendo"),
              description: qsTranslate("EditBindingPage", "Nintendo Switch Pro layout.") }
        ];
    }

    function handleQuickFix(feature, actionId) {
        if (actionId === "switchDirect") {
            emulateRoot.draftPathQuickFixed("direct");
            return;
        }
        if (actionId === "switchStandard") {
            emulateRoot.draftPathQuickFixed("standard");
            return;
        }
        if (actionId.indexOf("allowGlobal:") === 0) {
            const key = actionId.substring("allowGlobal:".length);
            if (key === "motion") App.controllers.setGlobalMotionEnabled(true);
            else if (key === "rumble") App.controllers.setGlobalRumbleEnabled(true);
            else if (key === "touchpad") App.controllers.setGlobalTouchpadEnabled(true);
            else if (key === "lightbar") App.controllers.setLightbarFollowGame(true);
            emulateRoot.draft.sanitize();
            return;
        }
        if (actionId.indexOf("allowSlot:") === 0) {
            const slotKey = actionId.substring("allowSlot:".length);
            if (slotKey === "motion") {
                App.controllers.setMotionEnabled(emulateRoot.slotId, true);
                emulateRoot.draft.setMotion(true);
            } else if (slotKey === "rumble" || slotKey === "triggerRumble") {
                App.controllers.setRumbleEnabled(emulateRoot.slotId, true);
                emulateRoot.draft.setRumble(true);
            } else if (slotKey === "lightbar") {
                App.controllers.setLightbarEnabled(emulateRoot.slotId, true);
                emulateRoot.draft.sanitize();
            } else if (slotKey === "mic" || slotKey === "micLed") {
                App.controllers.setMicEnabled(emulateRoot.slotId, true);
                emulateRoot.draft.setMic(true);
            } else if (slotKey === "speaker" || slotKey === "hapticAudio") {
                App.controllers.setSpeakerEnabled(emulateRoot.slotId, true);
                emulateRoot.draft.setSpeaker(true);
            } else if (slotKey === "touchpad") {
                emulateRoot.draft.setTouchpad(1);
                if (emulateRoot.draft.hostId.length > 0)
                    App.controllers.setTouchpadMode(emulateRoot.draft.hostId, "pad");
            }
            emulateRoot.hardwareSnapshotDirty();
            emulateRoot.draft.sanitize();
        }
    }

    visible: emulateRoot.bindable && emulateRoot.draft.hasDestination
    columns: emulateRoot.wideBindingLayout && !emulateRoot.draft.hostIsBluetooth ? 2 : 1
    columnSpacing: Tokens.sectionGap
    rowSpacing: Tokens.sectionGap

    ColumnLayout {
        visible: !emulateRoot.draft.hostIsBluetooth
        Layout.fillWidth: true
        Layout.alignment: Qt.AlignTop
        spacing: Tokens.s4

        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { glyph: "pad"; label: qsTranslate("EditBindingPage", "Emulate as") }

            Kit.CapabilityChip {
                visible: emulateRoot.hasRememberedType
                text: qsTranslate("EditBindingPage", "Last used on %1").arg(emulateRoot.draft.hostName)
                tone: Kit.CapabilityChip.Present
            }

            Kit.OutlineButton {
                visible: !emulateRoot.draft.hostIsMoonlight && App.setup.emulateError.length > 0
                size: Kit.DishButton.Small
                text: qsTranslate("EditBindingPage", "Retry")
                onClicked: App.setup.refreshEmulateForHost(emulateRoot.draft.hostId, true)
            }
        }

        Kit.DishProgressBar {
            visible: !emulateRoot.draft.hostIsMoonlight && App.setup.emulateLoading
            indeterminate: true
            Layout.fillWidth: true
        }

        Kit.Callout {
            Layout.fillWidth: true
            visible: !emulateRoot.draft.hostIsMoonlight && App.setup.emulateError.length > 0
            tone: Kit.Callout.Warning
            text: App.setup.emulateError
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            Repeater {
                model: emulateRoot.types
                delegate: Kit.OptionCard {
                    id: typeOpt
                    required property var modelData
                    Layout.fillWidth: true
                    selected: emulateRoot.draft.type === typeOpt.modelData.type
                    title: typeOpt.modelData.name
                    body: typeOpt.modelData.description || ""
                    onClicked: emulateRoot.typeSelected(typeOpt.modelData.type, typeOpt.modelData.name)
                }
            }
        }
    }

    ColumnLayout {
        Layout.fillWidth: !emulateRoot.wideBindingLayout || emulateRoot.draft.hostIsBluetooth
        Layout.minimumWidth: emulateRoot.wideBindingLayout && !emulateRoot.draft.hostIsBluetooth
                             ? Math.round(280 * Tokens.textScale) : 0
        Layout.preferredWidth: emulateRoot.wideBindingLayout && !emulateRoot.draft.hostIsBluetooth
                               ? Math.round(330 * Tokens.textScale) : -1
        Layout.alignment: Qt.AlignTop
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("EditBindingPage", "What reaches your game") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: Kit.CapabilityTable {
                rows: emulateRoot.draft.annotate(emulateRoot.canonicalRows, true, true)
                onActionTriggered: function (feature, actionId) {
                    emulateRoot.handleQuickFix(feature, actionId);
                }
            }
        }
    }
}
