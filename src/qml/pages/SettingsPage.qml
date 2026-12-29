// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Settings destination — Dish 1.0 canonical 9-section order (D-4, D-72, D-79):
//   1. This device          2. Appearance          3. Forwarded features (4 global switches)
//   4. Power and screen     5. Platform and input  6. Updates and controller database
//   7. Setup and help       8. Diagnostics and support   9. About and Support Dish (LAST)

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import "../shared" as Shared
import Dish.Chrome

Kit.Page {
    id: settingsPage
    title: qsTr("Settings")

    readonly property string headerTitle: qsTr("Settings")

    // Order matches App.settings.themeMode (0=Light, 1=Dark, 2=System).
    readonly property var themeOptions: [qsTr("Light"), qsTr("Dark"), qsTr("System")]
    readonly property var layoutOptions: [
        { token: "auto",     label: qsTr("Auto") },
        { token: "desktop",  label: qsTr("Desktop") },
        { token: "handheld", label: qsTr("Handheld") }
    ]
    readonly property string lightbarOn: qsTr("Follow game")
    readonly property string lightbarOff: qsTr("Off")
    // Order matches App.settings.keepAwakeMode (0=Never, 1=While playing, 2=While connected).
    readonly property var keepAwakeOptions: [qsTr("Never"), qsTr("While playing"), qsTr("While connected")]
    readonly property var scaleOptions: [
        { value: 0.0,  label: qsTr("System") },
        { value: 1.0,  label: qsTr("100%") },
        { value: 1.25, label: qsTr("125%") },
        { value: 1.5,  label: qsTr("150%") },
        { value: 1.75, label: qsTr("175%") },
        { value: 2.0,  label: qsTr("200%") },
        { value: 2.25, label: qsTr("225%") }
    ]

    readonly property string updateStatusText: {
        switch (App.updates.updatePhase) {
        case "disabled":
            return qsTr("Automatic update checks are off.");
        case "checking":
            return qsTr("Checking for updates…");
        case "available":
            return qsTr("Dish %1 is available.").arg(App.updates.updateVersion);
        case "failed":
            return settingsPage.updateFailureText;
        case "upToDate":
            return qsTr("You’re on the latest version.");
        default:
            return qsTr("No update information yet.");
        }
    }

    readonly property string updateFailureText: {
        switch (App.updates.updateErrorToken) {
        case "offline":
            return qsTr("You’re offline. Dish will retry automatically.");
        case "manifestInvalid":
            return qsTr("The release information didn’t parse. Dish will retry automatically.");
        default:
            return qsTr("The update check failed. Dish will retry automatically.");
        }
    }

    readonly property string lastCheckText: {
        const checked = App.updates.updateLastCheck;
        if (!checked || isNaN(checked.getTime()))
            return qsTr("never");
        return Qt.formatDateTime(checked, Locale.ShortFormat);
    }

    readonly property string controllerDbText: {
        const db = App.diagnostics.controllerDb;
        if (db.checking)
            return qsTr("Checking for controller updates…");
        if (db.lastCheckAtMs <= 0)
            return qsTr("Controller list v%1 · last checked %2").arg(db.activeVersion).arg(qsTr("never"));
        const checked = Qt.formatDateTime(new Date(db.lastCheckAtMs), Locale.ShortFormat);
        return qsTr("Controller list v%1 · last checked %2: %3").arg(db.activeVersion).arg(checked)
                                                                .arg(dbWords.resultText(db.lastCheckResult));
    }

    ControllerDbVocabulary { id: dbWords }

    readonly property var shellView: StackView.view
    readonly property var shellApi: settingsPage.shellView ? settingsPage.shellView.shellApi : null
    readonly property string udevInstallCommand: App.settings.runningInFlatpak
        ? "flatpak run --command=cat com.tinkernorth.Dish /app/share/dish/70-dish-hidraw.rules | sudo tee /etc/udev/rules.d/70-dish-hidraw.rules >/dev/null && sudo udevadm control --reload-rules && sudo udevadm trigger"
        : "sudo install -m 644 packaging/udev/70-dish-hidraw.rules /etc/udev/rules.d/ && sudo udevadm control --reload-rules && sudo udevadm trigger"

    Component.onCompleted: App.setup.refreshUdevRuleState()
    readonly property bool twoColumn:
        settingsPage.availableWidth >= Math.round(Tokens.windowDefaultWidth * Tokens.textScale)
    readonly property bool compactRows:
        settingsPage.availableWidth < Tokens.windowMedium || Tokens.textScale >= 1.5

    function pushDetail(file, title) {
        if (!settingsPage.shellView)
            return;
        if (settingsPage.shellApi)
            settingsPage.shellApi.pushDetail(Qt.resolvedUrl(file), title);
        else
            settingsPage.shellView.push(Qt.resolvedUrl(file));
    }

    function layoutLabels() {
        const out = [];
        for (let i = 0; i < settingsPage.layoutOptions.length; ++i)
            out.push(settingsPage.layoutOptions[i].label);
        return out;
    }

    function currentLayoutLabel() {
        for (let i = 0; i < settingsPage.layoutOptions.length; ++i) {
            if (settingsPage.layoutOptions[i].token === App.layoutMode)
                return settingsPage.layoutOptions[i].label;
        }
        return qsTr("Auto");
    }

    function layoutTokenFor(label) {
        for (let i = 0; i < settingsPage.layoutOptions.length; ++i) {
            if (settingsPage.layoutOptions[i].label === label)
                return settingsPage.layoutOptions[i].token;
        }
        return "auto";
    }

    function scaleLabels() {
        let out = [];
        for (let i = 0; i < settingsPage.scaleOptions.length; ++i)
            out.push(settingsPage.scaleOptions[i].label);
        return out;
    }

    function currentScaleLabel() {
        const cur = App.uiScale;
        if (cur <= 0.01)
            return settingsPage.scaleOptions[0].label;
        let best = settingsPage.scaleOptions[1];
        let bestDiff = Math.abs(cur - best.value);
        for (let i = 2; i < settingsPage.scaleOptions.length; ++i) {
            const diff = Math.abs(cur - settingsPage.scaleOptions[i].value);
            if (diff < bestDiff) {
                bestDiff = diff;
                best = settingsPage.scaleOptions[i];
            }
        }
        return best.label;
    }

    function scaleValueForLabel(label) {
        for (let i = 0; i < settingsPage.scaleOptions.length; ++i) {
            if (settingsPage.scaleOptions[i].label === label)
                return settingsPage.scaleOptions[i].value;
        }
        return 0.0;
    }

    GridLayout {
        width: Math.min(parent ? parent.width : 0,
                        settingsPage.twoColumn ? Tokens.contentMaxGrid : Tokens.contentMaxReading)
        columns: settingsPage.twoColumn ? 2 : 1
        columnSpacing: Tokens.sectionGap
        rowSpacing: Tokens.sectionGap

        // Left column (1-column order: 1..4)
        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop
            spacing: Tokens.sectionGap

            // ── 1. This device ───────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("This device") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s3

                        Label {
                            text: qsTr("Device name")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Shown to Satellite hosts when pairing and connecting. Leave blank to use your system hostname (%1).")
                                  .arg(App.settings.defaultDeviceName)
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: settingsPage.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s3

                            Kit.KitTextField {
                                id: deviceNameField
                                Layout.fillWidth: true
                                text: App.settings.deviceName
                                placeholderText: App.settings.defaultDeviceName
                                Accessible.name: qsTr("Device name")
                                onAccepted: App.settings.setDeviceName(deviceNameField.text)
                                onEditingFinished: {
                                    if (deviceNameField.text !== App.settings.deviceName)
                                        App.settings.setDeviceName(deviceNameField.text);
                                }
                            }

                            Flow {
                                Layout.fillWidth: settingsPage.compactRows
                                spacing: Tokens.s3

                                Kit.OutlineButton {
                                    text: qsTr("Save")
                                    enabled: deviceNameField.text.trim() !== App.settings.deviceName
                                    onClicked: App.settings.setDeviceName(deviceNameField.text)
                                }

                                Kit.OutlineButton {
                                    visible: App.settings.deviceName !== App.settings.defaultDeviceName
                                    text: qsTr("Reset")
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

            // ── 2. Appearance ────────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Appearance") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s5

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Label {
                                text: qsTr("Theme")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                text: Theme.highContrast
                                      ? qsTr("System high contrast is active. Dish steps borders and secondary text for legibility.")
                                      : qsTr("Choose how Dish looks. System matches your desktop’s light, dark, and contrast settings.")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                            Kit.SegmentedControl {
                                Layout.topMargin: Tokens.s2
                                options: settingsPage.themeOptions
                                value: settingsPage.themeOptions[App.settings.themeMode]
                                onPicked: function (option) {
                                    App.settings.setThemeMode(settingsPage.themeOptions.indexOf(option));
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.outlineSubtle
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: settingsPage.compactRows ? 1 : 2
                            columnSpacing: Tokens.s6
                            rowSpacing: Tokens.s3

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s1

                                Label {
                                    text: qsTr("Interface scale")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Follow your desktop text scale or pick an explicit scale up to 225%. Active: %1%.")
                                          .arg(Math.round(Tokens.textScale * 100))
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Kit.ComboButton {
                                Layout.alignment: settingsPage.compactRows ? Qt.AlignLeft
                                                                           : Qt.AlignVCenter
                                options: settingsPage.scaleLabels()
                                value: settingsPage.currentScaleLabel()
                                onPicked: function (option) {
                                    App.setUiScale(settingsPage.scaleValueForLabel(option));
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.outlineSubtle
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Label {
                                text: qsTr("Layout")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Auto switches to Handheld Mode in SteamOS Gaming Mode or on supported gaming handhelds.")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                            Kit.SegmentedControl {
                                Layout.topMargin: Tokens.s2
                                options: settingsPage.layoutLabels()
                                value: settingsPage.currentLayoutLabel()
                                onPicked: function (option) {
                                    App.setLayoutMode(settingsPage.layoutTokenFor(option));
                                }
                            }
                        }
                    }
                }
            }

            // ── 3. Forwarded features (D-4: exact 4 global switches) ─────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Forwarded features") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s5

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Motion")
                            description: qsTr("Allow gyro and accelerometer forwarding across controllers. Turning this off overrides individual controllers.")
                            checked: App.controllers.globalMotionEnabled
                            onToggled: function (checked) { App.controllers.setGlobalMotionEnabled(checked); }
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Rumble")
                            description: qsTr("Allow host rumble motors across controllers. Turning this off silences motors immediately.")
                            checked: App.controllers.globalRumbleEnabled
                            onToggled: function (checked) { App.controllers.setGlobalRumbleEnabled(checked); }
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Touchpad")
                            description: qsTr("Allow touchpad and trackpad forwarding (including mouse control) across controllers.")
                            checked: App.controllers.globalTouchpadEnabled
                            onToggled: function (checked) { App.controllers.setGlobalTouchpadEnabled(checked); }
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: settingsPage.compactRows ? 1 : 2
                            columnSpacing: Tokens.s6
                            rowSpacing: Tokens.s3

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s1

                                Label {
                                    text: qsTr("Light bar")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Follow game: the controller LED matches the host game. Off: leave the LED untouched.")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Kit.ComboButton {
                                Layout.alignment: settingsPage.compactRows ? Qt.AlignLeft
                                                                           : Qt.AlignVCenter
                                options: [settingsPage.lightbarOn, settingsPage.lightbarOff]
                                value: App.controllers.lightbarFollowGame ? settingsPage.lightbarOn
                                                              : settingsPage.lightbarOff
                                onPicked: function (option) {
                                    App.controllers.setLightbarFollowGame(option === settingsPage.lightbarOn);
                                }
                            }
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("These switches are global gates (a feature is forwarded only when enabled both here and on the controller). Microphone and speaker are configured per controller.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }
            }

            // ── 4. Power and screen ──────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Power and screen") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: GridLayout {
                        columns: settingsPage.compactRows ? 1 : 2
                        columnSpacing: Tokens.s6
                        rowSpacing: Tokens.s3

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            Label {
                                text: qsTr("Keep the computer awake")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("While playing: hold only while a bound controller is being used. While connected: hold for as long as a controller is streaming.")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }
                        Kit.ComboButton {
                            Layout.alignment: settingsPage.compactRows ? Qt.AlignLeft
                                                                       : Qt.AlignVCenter
                            options: settingsPage.keepAwakeOptions
                            value: settingsPage.keepAwakeOptions[App.settings.keepAwakeMode]
                            onPicked: function (option) {
                                App.settings.setKeepAwakeMode(settingsPage.keepAwakeOptions.indexOf(option));
                            }
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    visible: App.settings.keepAwakeMode === 1
                    contentItem: Kit.SliderRow {
                        id: keepAwakeTimeout
                        label: qsTr("Let go after this much stillness")
                        minValue: 1
                        maxValue: 180
                        value: App.settings.keepAwakeTimeoutMinutes
                        valueText: qsTr("%1 min").arg(keepAwakeTimeout.displayValue)
                        onCommitted: function (minutes) { App.settings.setKeepAwakeTimeoutMinutes(minutes); }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Keep the display awake too")
                        description: qsTr("Forwarding a controller needs the machine, not the screen, so leave this off unless a game is watched on this display.")
                        enabled: App.settings.keepAwakeMode !== 0
                        checked: App.settings.keepDisplayAwake
                        onToggled: function (checked) { App.settings.setKeepDisplayAwake(checked); }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    visible: App.settings.keepAwakeMode !== 0
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Keep streaming with the lid closed")
                        description: qsTr("Holds systemd handle-lid-switch while streaming. The laptop stays running with its lid shut and can warm up in a bag.")
                        checked: App.settings.keepAwakeWithLidClosed
                        onToggled: function (checked) { App.settings.setKeepAwakeWithLidClosed(checked); }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Keep running in the background")
                        description: App.settings.trayAvailable
                            ? qsTr("Closing the window keeps controllers streaming. Quit from the tray icon or with Ctrl+Q.")
                            : qsTr("This desktop has no tray, so closing the window quits Dish.")
                        enabled: App.settings.trayAvailable
                        checked: App.settings.runInBackground
                        onToggled: function (checked) { App.settings.setRunInBackground(checked); }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Start Dish at login")
                        description: App.settings.trayAvailable
                            ? qsTr("Launch Dish in the background when you sign in.")
                            : qsTr("Launch Dish automatically when you sign in.")
                        checked: App.settings.startAtLogin
                        onToggled: function (checked) { App.settings.setStartAtLogin(checked); }
                    }
                }
            }

            // ── Streaming (D-103 Tier 1 Global Stream Defaults) ──────────────
            ColumnLayout {
                objectName: "settingsStreamingSection"
                Layout.fillWidth: true
                spacing: Tokens.s4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s3

                    Kit.SectionHeader {
                        label: qsTr("Streaming")
                        Layout.fillWidth: true
                    }

                    Kit.OutlineButton {
                        objectName: "settingsStreamingResetButton"
                        visible: !Boolean(App.streamSettings.globalStreamSettings.isAuto)
                        size: Kit.DishButton.Small
                        text: qsTr("Reset to default")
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
                                text: qsTr("Stream defaults")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                            }
                            Label {
                                objectName: "settingsResolvedDisplaySummary"
                                Layout.fillWidth: true
                                text: qsTr("Active display: %1. Individual PCs and games inherit these defaults unless customized.")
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

        // Right column (1-column order: 5..9, Support Dish strictly LAST)
        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop
            spacing: Tokens.sectionGap

            // ── 5. Platform and input ────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Platform and input") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s3

                        GridLayout {
                            Layout.fillWidth: true
                            columns: settingsPage.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s2

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("USB Direct hidraw udev rule")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }

                            Kit.CapabilityChip {
                                text: App.settings.runningInFlatpak
                                      ? qsTr("Host system")
                                      : (App.setup.udevRuleInstalled ? qsTr("Installed") : qsTr("Not detected"))
                                tone: App.settings.runningInFlatpak
                                      ? Kit.CapabilityChip.Neutral
                                      : (App.setup.udevRuleInstalled ? Kit.CapabilityChip.Ok
                                                               : Kit.CapabilityChip.Warn)
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: App.settings.runningInFlatpak
                                  ? qsTr("Install udev rules on the host system to enable Direct raw-HID mode over USB. Flatpak apps cannot verify or write host rules from inside the sandbox.")
                                  : App.setup.udevRuleInstalled
                                    ? qsTr("70-dish-hidraw.rules is installed. Supported USB controllers can use Direct raw-HID mode.")
                                    : qsTr("Install 70-dish-hidraw.rules into /etc/udev/rules.d on your system and reload udev to enable Direct raw-HID mode over USB.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            visible: App.settings.runningInFlatpak || !App.setup.udevRuleInstalled
                            radius: Tokens.radiusButton
                            color: Theme.surfaceDim
                            border.width: 1
                            border.color: Theme.outline
                            implicitHeight: udevCommandText.implicitHeight + 2 * Tokens.s3

                            Label {
                                id: udevCommandText
                                anchors {
                                    left: parent.left
                                    right: parent.right
                                    verticalCenter: parent.verticalCenter
                                    margins: Tokens.s3
                                }
                                text: settingsPage.udevInstallCommand
                                color: Theme.onSurface
                                font.family: Tokens.monoFamily
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WrapAnywhere
                            }
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.OutlineButton {
                                visible: App.settings.runningInFlatpak || !App.setup.udevRuleInstalled
                                size: Kit.DishButton.Small
                                text: qsTr("Copy command")
                                onClicked: {
                                    App.copyToClipboard(settingsPage.udevInstallCommand);
                                    if (settingsPage.shellApi)
                                        settingsPage.shellApi.toast(qsTr("Command copied."), "success");
                                }
                            }

                            Kit.OutlineButton {
                                visible: !App.settings.runningInFlatpak
                                size: Kit.DishButton.Small
                                text: qsTr("Check again")
                                onClicked: App.setup.refreshUdevRuleState()
                            }
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Clipboard sync in Desktop Mode")
                        description: qsTr("Allow copying and pasting plain text between this device and the PC during Desktop Mode sessions.")
                        checked: App.settings.clipboardSyncEnabled
                        onToggled: function (checked) { App.settings.setClipboardSyncEnabled(checked); }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    visible: App.settings.steamInstalledLocally
                    contentItem: ColumnLayout {
                        spacing: Tokens.s3

                        Label {
                            text: qsTr("Steam Gaming Mode")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Add Dish as a non-Steam app with artwork and a gamepad input template so you can launch it directly from Steam Gaming Mode.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Add Dish to Steam Gaming Mode")
                            onClicked: {
                                const res = App.settings.installSteamShortcut();
                                if (settingsPage.shellApi) {
                                    if (res.ok) {
                                        settingsPage.shellApi.toast(
                                            res.alreadyPresent
                                            ? qsTr("Dish shortcut refreshed in Steam. Restart Steam to see updates.")
                                            : qsTr("Added Dish to Steam. Restart Steam to see it in Gaming Mode."),
                                            "success");
                                    } else {
                                        settingsPage.shellApi.toast(
                                            qsTr("Couldn’t add Dish to Steam: %1").arg(String(res.detail || "")),
                                            "warning");
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ── 6. Updates and controller database (D-79 Flatpak suppression)
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Updates and controller database") }

                // Flatpak: completely hide Dish update checker toggle and status; show store note only.
                Kit.Card {
                    Layout.fillWidth: true
                    visible: App.settings.runningInFlatpak
                    contentItem: ColumnLayout {
                        spacing: Tokens.s2

                        Label {
                            text: qsTr("App updates")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Updates for this Flatpak build are managed by Flathub / Flatpak.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    visible: !App.settings.runningInFlatpak
                    contentItem: ColumnLayout {
                        spacing: Tokens.s4

                        Label {
                            Layout.fillWidth: true
                            text: settingsPage.updateStatusText
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            wrapMode: Text.WordWrap
                        }

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Dish %1 · last checked %2").arg(App.appVersion)
                                  .arg(settingsPage.lastCheckText)
                            color: Theme.muted
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }

                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: App.updates.updateRequired
                            tone: Kit.Callout.Warning
                            text: qsTr("This version is no longer supported. Please update.")
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: qsTr("Check for updates")
                                enabled: App.updates.updateChecksEnabled && App.updates.updatePhase !== "checking"
                                onClicked: App.updates.checkForUpdatesNow()
                            }
                            Kit.LoadingSpinner {
                                visible: App.updates.updatePhase === "checking"
                                running: App.updates.updatePhase === "checking"
                            }
                            Kit.KitButton {
                                visible: App.updates.updatePhase === "available"
                                size: Kit.DishButton.Small
                                text: qsTr("Open release page")
                                onClicked: App.updates.openReleaseNotes()
                            }
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    visible: !App.settings.runningInFlatpak
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Check for updates automatically")
                        description: qsTr("Dish asks GitHub for the newest release at startup and every few hours. Only a standard web request is sent.")
                        checked: App.updates.updateChecksEnabled
                        onToggled: function (checked) { App.updates.setUpdateChecksEnabled(checked); }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s5

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            label: qsTr("Check for controller updates automatically")
                            description: qsTr("Dish periodically fetches a newer list of recognised controllers from dish.tinkernorth.com. No identifier is sent.")
                            checked: App.diagnostics.controllerDbChecksEnabled
                            onToggled: function (checked) { App.diagnostics.setControllerDbChecksEnabled(checked); }
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: settingsPage.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s3

                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: qsTr("Check now")
                                enabled: App.diagnostics.controllerDbChecksEnabled && !App.diagnostics.controllerDb.checking
                                onClicked: App.diagnostics.checkControllerDbNow()
                            }
                            Label {
                                Layout.fillWidth: true
                                text: settingsPage.controllerDbText
                                color: Theme.muted
                                font.family: Tokens.monoFamily
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }
            }

            // ── 7. Setup and help ────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Setup and help") }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Set up Dish")
                    subtitle: qsTr("Walk through controller, destination, and binding. Re-run any time.")
                    onClicked: if (settingsPage.shellApi) settingsPage.shellApi.openSetupWizard("")
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Help & FAQ")
                    subtitle: qsTr("Concepts, performance tips, and troubleshooting.")
                    onClicked: settingsPage.pushDetail("../onboarding/HelpScreen.qml",
                                                       qsTr("Help & FAQ"))
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s2

                        Label {
                            text: qsTr("Keyboard shortcuts")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Ctrl+1 Home · Ctrl+2 Controllers · Ctrl+3 Connections · Ctrl+4 or Ctrl+, Settings · Ctrl+N Set up · F5 or Ctrl+R Scan · Ctrl+Q Quit · Alt+Left or Backspace Back · F6 / Shift+F6 Switch pane")
                            color: Theme.muted
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }

            // ── 8. Diagnostics and support ───────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Diagnostics and support") }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Diagnostics")
                    subtitle: qsTr("Each host’s session, each controller down to the wire, and a log of what changed.")
                    onClicked: settingsPage.pushDetail("DiagnosticsPage.qml", qsTr("Diagnostics"))
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Report a problem")
                    subtitle: qsTr("Capture a redacted diagnostics bundle to attach to a bug report.")
                    onClicked: settingsPage.pushDetail("ReportProblemPage.qml", qsTr("Report a problem"))
                }

                // Pushed CrashReportPage (D-79): shown only when a crash report exists on disk.
                Kit.RowButton {
                    Layout.fillWidth: true
                    visible: App.settings.hasCrashReport
                    title: qsTr("Review last crash report")
                    subtitle: qsTr("Inspect the redacted local crash log, copy it, or open a GitHub issue.")
                    onClicked: settingsPage.pushDetail("CrashReportPage.qml",
                                                       qsTr("Last crash report"))
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Kit.LabeledSwitch {
                        label: qsTr("Share crash reports")
                        description: qsTr("Opt in to sharing anonymized crash logs and stack traces with TinkerNorth to help fix bugs. No gameplay or controller input is included.")
                        checked: App.settings.crashReportingEnabled
                        onToggled: function (checked) { App.settings.setCrashReportingEnabled(checked); }
                    }
                }
            }

            // ── 9. About and Support Dish (LAST!) ────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("About and Support Dish") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s1

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Dish %1 · Protocol v%2").arg(App.appVersion).arg(App.protocolVersion)
                            color: Theme.onSurface
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("TinkerNorth · LGPL-3.0-or-later")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Open source licenses")
                    subtitle: qsTr("Acknowledgements for the libraries Dish is built on.")
                    onClicked: settingsPage.pushDetail("LicensesPage.qml",
                                                       qsTr("Open source licenses"))
                }

                // Support Dish MUST stay LAST in Settings (D-63, D-72).
                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Support Dish")
                    subtitle: qsTr("Donate via GitHub Sponsors, Ko-fi, or Buy Me a Coffee.")
                    onClicked: settingsPage.pushDetail("DonatePage.qml", qsTr("Support Dish"))
                }
            }
        }
    }
}
