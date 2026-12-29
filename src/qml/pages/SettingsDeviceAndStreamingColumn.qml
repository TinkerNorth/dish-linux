// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import "../shared" as Shared
import Dish.Chrome

ColumnLayout {
    id: col

    required property bool compactRows

    // Order matches App.settings.themeMode (0=Light, 1=Dark, 2=System).
    readonly property var themeOptions: [
        qsTranslate("SettingsPage", "Light"),
        qsTranslate("SettingsPage", "Dark"),
        qsTranslate("SettingsPage", "System")
    ]
    readonly property var layoutOptions: [
        { token: "auto",     label: qsTranslate("SettingsPage", "Auto") },
        { token: "desktop",  label: qsTranslate("SettingsPage", "Desktop") },
        { token: "handheld", label: qsTranslate("SettingsPage", "Handheld") }
    ]
    readonly property string lightbarOn: qsTranslate("SettingsPage", "Follow game")
    readonly property string lightbarOff: qsTranslate("SettingsPage", "Off")
    // Order matches App.settings.keepAwakeMode (0=Never, 1=While playing, 2=While connected).
    readonly property var keepAwakeOptions: [
        qsTranslate("SettingsPage", "Never"),
        qsTranslate("SettingsPage", "While playing"),
        qsTranslate("SettingsPage", "While connected")
    ]
    readonly property var scaleOptions: [
        { value: 0.0,  label: qsTranslate("SettingsPage", "System") },
        { value: 1.0,  label: qsTranslate("SettingsPage", "100%") },
        { value: 1.25, label: qsTranslate("SettingsPage", "125%") },
        { value: 1.5,  label: qsTranslate("SettingsPage", "150%") },
        { value: 1.75, label: qsTranslate("SettingsPage", "175%") },
        { value: 2.0,  label: qsTranslate("SettingsPage", "200%") },
        { value: 2.25, label: qsTranslate("SettingsPage", "225%") }
    ]

    function layoutLabels() {
        const out = [];
        for (let i = 0; i < col.layoutOptions.length; ++i)
            out.push(col.layoutOptions[i].label);
        return out;
    }
    function currentLayoutLabel() {
        for (let i = 0; i < col.layoutOptions.length; ++i) {
            if (col.layoutOptions[i].token === App.layoutMode)
                return col.layoutOptions[i].label;
        }
        return qsTranslate("SettingsPage", "Auto");
    }
    function layoutTokenFor(label) {
        for (let i = 0; i < col.layoutOptions.length; ++i) {
            if (col.layoutOptions[i].label === label)
                return col.layoutOptions[i].token;
        }
        return "auto";
    }
    function scaleLabels() {
        const out = [];
        for (let i = 0; i < col.scaleOptions.length; ++i)
            out.push(col.scaleOptions[i].label);
        return out;
    }
    function currentScaleLabel() {
        const cur = App.uiScale;
        if (cur <= 0.01)
            return col.scaleOptions[0].label;
        let best = col.scaleOptions[1];
        let bestDiff = Math.abs(cur - best.value);
        for (let i = 2; i < col.scaleOptions.length; ++i) {
            const diff = Math.abs(cur - col.scaleOptions[i].value);
            if (diff < bestDiff) {
                bestDiff = diff;
                best = col.scaleOptions[i];
            }
        }
        return best.label;
    }
    function scaleValueForLabel(label) {
        for (let i = 0; i < col.scaleOptions.length; ++i) {
            if (col.scaleOptions[i].label === label)
                return col.scaleOptions[i].value;
        }
        return 0.0;
    }

    spacing: Tokens.sectionGap

    // ── 1. This device ───────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "This device") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s3

                Label {
                    text: qsTranslate("SettingsPage", "Device name")
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textBase
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("SettingsPage",
                                      "Shown to Satellite hosts when pairing and connecting. Leave blank to use your system hostname (%1).")
                          .arg(App.settings.defaultDeviceName)
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: col.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s3

                    Kit.KitTextField {
                        id: deviceNameField
                        Layout.fillWidth: true
                        text: App.settings.deviceName
                        placeholderText: App.settings.defaultDeviceName
                        Accessible.name: qsTranslate("SettingsPage", "Device name")
                        onAccepted: App.settings.setDeviceName(deviceNameField.text)
                        onEditingFinished: {
                            if (deviceNameField.text !== App.settings.deviceName)
                                App.settings.setDeviceName(deviceNameField.text);
                        }
                    }

                    Flow {
                        Layout.fillWidth: col.compactRows
                        spacing: Tokens.s3

                        Kit.OutlineButton {
                            text: qsTranslate("SettingsPage", "Save")
                            enabled: deviceNameField.text.trim() !== App.settings.deviceName
                            onClicked: App.settings.setDeviceName(deviceNameField.text)
                        }

                        Kit.OutlineButton {
                            visible: App.settings.deviceName !== App.settings.defaultDeviceName
                            text: qsTranslate("SettingsPage", "Reset")
                            onClicked: {
                                App.settings.setDeviceName("");
                                deviceNameField.text = App.settings.deviceName;
                            }
                        }
                    }
                }
            }
        }
    }

    // ── 2. Appearance ────────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "Appearance") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s5

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    Label {
                        text: qsTranslate("SettingsPage", "Theme")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.fillWidth: true
                        text: Theme.highContrast
                              ? qsTranslate("SettingsPage",
                                            "System high contrast is active. Dish steps borders and secondary text for legibility.")
                              : qsTranslate("SettingsPage",
                                            "Choose how Dish looks. System matches your desktop’s light, dark, and contrast settings.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                    Kit.SegmentedControl {
                        Layout.topMargin: Tokens.s2
                        options: col.themeOptions
                        value: col.themeOptions[App.settings.themeMode]
                        onPicked: function (option) {
                            App.settings.setThemeMode(col.themeOptions.indexOf(option));
                        }
                    }
                }

                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.outlineSubtle }

                GridLayout {
                    Layout.fillWidth: true
                    columns: col.compactRows ? 1 : 2
                    columnSpacing: Tokens.s6
                    rowSpacing: Tokens.s3

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s1

                        Label {
                            text: qsTranslate("SettingsPage", "Interface scale")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTranslate("SettingsPage",
                                              "Follow your desktop text scale or pick an explicit scale up to 225%. Active: %1%.")
                                  .arg(Math.round(Tokens.textScale * 100))
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }

                    Kit.ComboButton {
                        Layout.alignment: col.compactRows ? Qt.AlignLeft : Qt.AlignVCenter
                        options: col.scaleLabels()
                        value: col.currentScaleLabel()
                        onPicked: function (option) { App.setUiScale(col.scaleValueForLabel(option)); }
                    }
                }

                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.outlineSubtle }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    Label {
                        text: qsTranslate("SettingsPage", "Layout")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTranslate("SettingsPage",
                                          "Auto switches to Handheld Mode in SteamOS Gaming Mode or on supported gaming handhelds.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                    Kit.SegmentedControl {
                        Layout.topMargin: Tokens.s2
                        options: col.layoutLabels()
                        value: col.currentLayoutLabel()
                        onPicked: function (option) { App.setLayoutMode(col.layoutTokenFor(option)); }
                    }
                }
            }
        }
    }

    // ── 3. Forwarded features (D-4: exact 4 global switches) ─────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "Forwarded features") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s5

                Kit.LabeledSwitch {
                    Layout.fillWidth: true
                    label: qsTranslate("SettingsPage", "Motion")
                    description: qsTranslate("SettingsPage",
                                             "Allow gyro and accelerometer forwarding across controllers. Turning this off overrides individual controllers.")
                    checked: App.controllers.globalMotionEnabled
                    onToggled: function (checked) { App.controllers.setGlobalMotionEnabled(checked); }
                }

                Kit.LabeledSwitch {
                    Layout.fillWidth: true
                    label: qsTranslate("SettingsPage", "Rumble")
                    description: qsTranslate("SettingsPage",
                                             "Allow host rumble motors across controllers. Turning this off silences motors immediately.")
                    checked: App.controllers.globalRumbleEnabled
                    onToggled: function (checked) { App.controllers.setGlobalRumbleEnabled(checked); }
                }

                Kit.LabeledSwitch {
                    Layout.fillWidth: true
                    label: qsTranslate("SettingsPage", "Touchpad")
                    description: qsTranslate("SettingsPage",
                                             "Allow touchpad and trackpad forwarding (including mouse control) across controllers.")
                    checked: App.controllers.globalTouchpadEnabled
                    onToggled: function (checked) { App.controllers.setGlobalTouchpadEnabled(checked); }
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: col.compactRows ? 1 : 2
                    columnSpacing: Tokens.s6
                    rowSpacing: Tokens.s3

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s1

                        Label {
                            text: qsTranslate("SettingsPage", "Light bar")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTranslate("SettingsPage",
                                              "Follow game: the controller LED matches the host game. Off: leave the LED untouched.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }

                    Kit.ComboButton {
                        Layout.alignment: col.compactRows ? Qt.AlignLeft : Qt.AlignVCenter
                        options: [col.lightbarOn, col.lightbarOff]
                        value: App.controllers.lightbarFollowGame ? col.lightbarOn : col.lightbarOff
                        onPicked: function (option) {
                            App.controllers.setLightbarFollowGame(option === col.lightbarOn);
                        }
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            text: qsTranslate("SettingsPage",
                              "These switches are global gates (a feature is forwarded only when enabled both here and on the controller). Microphone and speaker are configured per controller.")
            color: Theme.muted
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
        }
    }

    // ── 4. Power and screen ──────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "Power and screen") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: GridLayout {
                columns: col.compactRows ? 1 : 2
                columnSpacing: Tokens.s6
                rowSpacing: Tokens.s3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Label {
                        text: qsTranslate("SettingsPage", "Keep the computer awake")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTranslate("SettingsPage",
                                          "While playing: hold only while a bound controller is being used. While connected: hold for as long as a controller is streaming.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }
                Kit.ComboButton {
                    Layout.alignment: col.compactRows ? Qt.AlignLeft : Qt.AlignVCenter
                    options: col.keepAwakeOptions
                    value: col.keepAwakeOptions[App.settings.keepAwakeMode]
                    onPicked: function (option) {
                        App.settings.setKeepAwakeMode(col.keepAwakeOptions.indexOf(option));
                    }
                }
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            visible: App.settings.keepAwakeMode === 1
            contentItem: Kit.SliderRow {
                id: keepAwakeTimeout
                label: qsTranslate("SettingsPage", "Let go after this much stillness")
                minValue: 1; maxValue: 180
                value: App.settings.keepAwakeTimeoutMinutes
                valueText: qsTranslate("SettingsPage", "%1 min").arg(keepAwakeTimeout.displayValue)
                onCommitted: function (minutes) { App.settings.setKeepAwakeTimeoutMinutes(minutes); }
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: Kit.LabeledSwitch {
                label: qsTranslate("SettingsPage", "Keep the display awake too")
                description: qsTranslate("SettingsPage",
                                         "Forwarding a controller needs the machine, not the screen, so leave this off unless a game is watched on this display.")
                enabled: App.settings.keepAwakeMode !== 0
                checked: App.settings.keepDisplayAwake
                onToggled: function (checked) { App.settings.setKeepDisplayAwake(checked); }
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            visible: App.settings.keepAwakeMode !== 0
            contentItem: Kit.LabeledSwitch {
                label: qsTranslate("SettingsPage", "Keep streaming with the lid closed")
                description: qsTranslate("SettingsPage",
                                         "Holds systemd handle-lid-switch while streaming. The laptop stays running with its lid shut and can warm up in a bag.")
                checked: App.settings.keepAwakeWithLidClosed
                onToggled: function (checked) { App.settings.setKeepAwakeWithLidClosed(checked); }
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: Kit.LabeledSwitch {
                label: qsTranslate("SettingsPage", "Keep running in the background")
                description: App.settings.trayAvailable
                    ? qsTranslate("SettingsPage",
                                  "Closing the window keeps controllers streaming. Quit from the tray icon or with Ctrl+Q.")
                    : qsTranslate("SettingsPage",
                                  "This desktop has no tray, so closing the window quits Dish.")
                enabled: App.settings.trayAvailable
                checked: App.settings.runInBackground
                onToggled: function (checked) { App.settings.setRunInBackground(checked); }
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: Kit.LabeledSwitch {
                label: qsTranslate("SettingsPage", "Start Dish at login")
                description: App.settings.trayAvailable
                    ? qsTranslate("SettingsPage", "Launch Dish in the background when you sign in.")
                    : qsTranslate("SettingsPage", "Launch Dish automatically when you sign in.")
                checked: App.settings.startAtLogin
                onToggled: function (checked) { App.settings.setStartAtLogin(checked); }
            }
        }
    }

    // ── Streaming (D-103 Tier 1 Global Stream Defaults) ──────────────────────
    ColumnLayout {
        objectName: "settingsStreamingSection"
        Layout.fillWidth: true
        spacing: Tokens.s4

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            Kit.SectionHeader {
                label: qsTranslate("SettingsPage", "Streaming")
                Layout.fillWidth: true
            }

            Kit.OutlineButton {
                objectName: "settingsStreamingResetButton"
                visible: !Boolean(App.streamSettings.globalStreamSettings.isAuto)
                size: Kit.DishButton.Small
                text: qsTranslate("SettingsPage", "Reset to default")
                onClicked: App.streamSettings.resetGlobalStreamSettings()
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s4

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Label {
                        text: qsTranslate("SettingsPage", "Stream defaults")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                    }
                    Label {
                        objectName: "settingsResolvedDisplaySummary"
                        Layout.fillWidth: true
                        text: qsTranslate("SettingsPage",
                                          "Active display: %1. Individual PCs and games inherit these defaults unless customized.")
                              .arg(App.streamSettings.resolvedAutoDisplaySummary)
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }

                Shared.StreamSettingsEditor {
                    Layout.fillWidth: true
                    scope: "global"
                    settings: App.streamSettings.globalStreamSettings
                    darkOverlay: false
                    onSettingChanged: function (patch) { App.streamSettings.setGlobalStreamSettings(patch); }
                }
            }
        }
    }
}
