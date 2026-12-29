// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

ColumnLayout {
    id: col

    required property bool compactRows
    required property var shellApi

    signal pushDetailRequested(string file, string title)

    ControllerDbVocabulary { id: dbWords }

    readonly property string udevInstallCommand: App.settings.runningInFlatpak
        ? "flatpak run --command=cat com.tinkernorth.Dish /app/share/dish/70-dish-hidraw.rules | sudo tee /etc/udev/rules.d/70-dish-hidraw.rules >/dev/null && sudo udevadm control --reload-rules && sudo udevadm trigger"
        : "sudo install -m 644 packaging/udev/70-dish-hidraw.rules /etc/udev/rules.d/ && sudo udevadm control --reload-rules && sudo udevadm trigger"

    readonly property string updateStatusText: {
        switch (App.updates.updatePhase) {
        case "disabled":
            return qsTranslate("SettingsPage", "Automatic update checks are off.");
        case "checking":
            return qsTranslate("SettingsPage", "Checking for updates…");
        case "available":
            return qsTranslate("SettingsPage", "Dish %1 is available.").arg(App.updates.updateVersion);
        case "failed":
            return col.updateFailureText;
        case "upToDate":
            return qsTranslate("SettingsPage", "You’re on the latest version.");
        default:
            return qsTranslate("SettingsPage", "No update information yet.");
        }
    }

    readonly property string updateFailureText: {
        switch (App.updates.updateErrorToken) {
        case "offline":
            return qsTranslate("SettingsPage", "You’re offline. Dish will retry automatically.");
        case "manifestInvalid":
            return qsTranslate("SettingsPage", "The release information didn’t parse. Dish will retry automatically.");
        default:
            return qsTranslate("SettingsPage", "The update check failed. Dish will retry automatically.");
        }
    }

    readonly property string lastCheckText: {
        const checked = App.updates.updateLastCheck;
        if (!checked || isNaN(checked.getTime()))
            return qsTranslate("SettingsPage", "never");
        return Qt.formatDateTime(checked, Locale.ShortFormat);
    }

    readonly property string controllerDbText: {
        const db = App.diagnostics.controllerDb;
        if (db.checking)
            return qsTranslate("SettingsPage", "Checking for controller updates…");
        if (db.lastCheckAtMs <= 0) {
            return qsTranslate("SettingsPage", "Controller list v%1 · last checked %2")
                .arg(db.activeVersion).arg(qsTranslate("SettingsPage", "never"));
        }
        const checked = Qt.formatDateTime(new Date(db.lastCheckAtMs), Locale.ShortFormat);
        return qsTranslate("SettingsPage", "Controller list v%1 · last checked %2: %3")
            .arg(db.activeVersion).arg(checked).arg(dbWords.resultText(db.lastCheckResult));
    }

    spacing: Tokens.sectionGap

    // ── 5. Platform and input ────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "Platform and input") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s3

                GridLayout {
                    Layout.fillWidth: true
                    columns: col.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s2

                    Label {
                        Layout.fillWidth: true
                        text: qsTranslate("SettingsPage", "USB Direct hidraw udev rule")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                        wrapMode: Text.WordWrap
                    }

                    Kit.CapabilityChip {
                        text: App.settings.runningInFlatpak
                              ? qsTranslate("SettingsPage", "Host system")
                              : (App.setup.udevRuleInstalled
                                 ? qsTranslate("SettingsPage", "Installed")
                                 : qsTranslate("SettingsPage", "Not detected"))
                        tone: App.settings.runningInFlatpak
                              ? Kit.CapabilityChip.Neutral
                              : (App.setup.udevRuleInstalled ? Kit.CapabilityChip.Ok
                                                             : Kit.CapabilityChip.Warn)
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: App.settings.runningInFlatpak
                          ? qsTranslate("SettingsPage",
                                        "Install udev rules on the host system to enable Direct raw-HID mode over USB. Flatpak apps cannot verify or write host rules from inside the sandbox.")
                          : App.setup.udevRuleInstalled
                            ? qsTranslate("SettingsPage",
                                          "70-dish-hidraw.rules is installed. Supported USB controllers can use Direct raw-HID mode.")
                            : qsTranslate("SettingsPage",
                                          "Install 70-dish-hidraw.rules into /etc/udev/rules.d on your system and reload udev to enable Direct raw-HID mode over USB.")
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
                        text: col.udevInstallCommand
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
                        text: qsTranslate("SettingsPage", "Copy command")
                        onClicked: {
                            App.copyToClipboard(col.udevInstallCommand);
                            if (col.shellApi)
                                col.shellApi.toast(qsTranslate("SettingsPage", "Command copied."), "success");
                        }
                    }

                    Kit.OutlineButton {
                        visible: !App.settings.runningInFlatpak
                        size: Kit.DishButton.Small
                        text: qsTranslate("SettingsPage", "Check again")
                        onClicked: App.setup.refreshUdevRuleState()
                    }
                }
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: Kit.LabeledSwitch {
                label: qsTranslate("SettingsPage", "Clipboard sync in Desktop Mode")
                description: qsTranslate("SettingsPage",
                                         "Allow copying and pasting plain text between this device and the PC during Desktop Mode sessions.")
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
                    text: qsTranslate("SettingsPage", "Steam Gaming Mode")
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textBase
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("SettingsPage",
                                      "Add Dish as a non-Steam app with artwork and a gamepad input template so you can launch it directly from Steam Gaming Mode.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }
                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: qsTranslate("SettingsPage", "Add Dish to Steam Gaming Mode")
                    onClicked: {
                        const res = App.settings.installSteamShortcut();
                        if (col.shellApi) {
                            if (res.ok) {
                                col.shellApi.toast(
                                    res.alreadyPresent
                                    ? qsTranslate("SettingsPage", "Dish shortcut refreshed in Steam. Restart Steam to see updates.")
                                    : qsTranslate("SettingsPage", "Added Dish to Steam. Restart Steam to see it in Gaming Mode."),
                                    "success");
                            } else {
                                col.shellApi.toast(
                                    qsTranslate("SettingsPage", "Couldn’t add Dish to Steam: %1").arg(String(res.detail || "")),
                                    "warning");
                            }
                        }
                    }
                }
            }
        }
    }

    // ── 6. Updates and controller database (D-79 Flatpak suppression) ────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "Updates and controller database") }

        Kit.Card {
            Layout.fillWidth: true
            visible: App.settings.runningInFlatpak
            contentItem: ColumnLayout {
                spacing: Tokens.s2

                Label {
                    text: qsTranslate("SettingsPage", "App updates")
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textBase
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("SettingsPage", "Updates for this Flatpak build are managed by Flathub / Flatpak.")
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
                    text: col.updateStatusText
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textBase
                    wrapMode: Text.WordWrap
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("SettingsPage", "Dish %1 · last checked %2")
                          .arg(App.appVersion).arg(col.lastCheckText)
                    color: Theme.muted
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Kit.Callout {
                    Layout.fillWidth: true
                    visible: App.updates.updateRequired
                    tone: Kit.Callout.Warning
                    text: qsTranslate("SettingsPage", "This version is no longer supported. Please update.")
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("SettingsPage", "Check for updates")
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
                        text: qsTranslate("SettingsPage", "Open release page")
                        onClicked: App.updates.openReleaseNotes()
                    }
                }
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            visible: !App.settings.runningInFlatpak
            contentItem: Kit.LabeledSwitch {
                label: qsTranslate("SettingsPage", "Check for updates automatically")
                description: qsTranslate("SettingsPage",
                                         "Dish asks GitHub for the newest release at startup and every few hours. Only a standard web request is sent.")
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
                    label: qsTranslate("SettingsPage", "Check for controller updates automatically")
                    description: qsTranslate("SettingsPage",
                                             "Dish periodically fetches a newer list of recognised controllers from dish.tinkernorth.com. No identifier is sent.")
                    checked: App.diagnostics.controllerDbChecksEnabled
                    onToggled: function (checked) { App.diagnostics.setControllerDbChecksEnabled(checked); }
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: col.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s3

                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("SettingsPage", "Check now")
                        enabled: App.diagnostics.controllerDbChecksEnabled && !App.diagnostics.controllerDb.checking
                        onClicked: App.diagnostics.checkControllerDbNow()
                    }
                    Label {
                        Layout.fillWidth: true
                        text: col.controllerDbText
                        color: Theme.muted
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }

    // ── 7. Setup and help ────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "Setup and help") }

        Kit.RowButton {
            Layout.fillWidth: true
            title: qsTranslate("SettingsPage", "Set up Dish")
            subtitle: qsTranslate("SettingsPage", "Walk through controller, destination, and binding. Re-run any time.")
            onClicked: if (col.shellApi) col.shellApi.openSetupWizard("")
        }

        Kit.RowButton {
            Layout.fillWidth: true
            title: qsTranslate("SettingsPage", "Help & FAQ")
            subtitle: qsTranslate("SettingsPage", "Concepts, performance tips, and troubleshooting.")
            onClicked: col.pushDetailRequested("../onboarding/HelpScreen.qml",
                                               qsTranslate("SettingsPage", "Help & FAQ"))
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s2

                Label {
                    text: qsTranslate("SettingsPage", "Keyboard shortcuts")
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textBase
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("SettingsPage",
                                      "Ctrl+1 Home · Ctrl+2 Controllers · Ctrl+3 Connections · Ctrl+4 or Ctrl+, Settings · Ctrl+N Set up · F5 or Ctrl+R Scan · Ctrl+Q Quit · Alt+Left or Backspace Back · F6 / Shift+F6 Switch pane")
                    color: Theme.muted
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    // ── 8. Diagnostics and support ───────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "Diagnostics and support") }

        Kit.RowButton {
            Layout.fillWidth: true
            title: qsTranslate("SettingsPage", "Diagnostics")
            subtitle: qsTranslate("SettingsPage",
                                  "Each host’s session, each controller down to the wire, and a log of what changed.")
            onClicked: col.pushDetailRequested("DiagnosticsPage.qml", qsTranslate("SettingsPage", "Diagnostics"))
        }

        Kit.RowButton {
            Layout.fillWidth: true
            title: qsTranslate("SettingsPage", "Report a problem")
            subtitle: qsTranslate("SettingsPage", "Capture a redacted diagnostics bundle to attach to a bug report.")
            onClicked: col.pushDetailRequested("ReportProblemPage.qml", qsTranslate("SettingsPage", "Report a problem"))
        }

        Kit.RowButton {
            Layout.fillWidth: true
            visible: App.settings.hasCrashReport
            title: qsTranslate("SettingsPage", "Review last crash report")
            subtitle: qsTranslate("SettingsPage", "Inspect the redacted local crash log, copy it, or open a GitHub issue.")
            onClicked: col.pushDetailRequested("CrashReportPage.qml",
                                               qsTranslate("SettingsPage", "Last crash report"))
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: Kit.LabeledSwitch {
                label: qsTranslate("SettingsPage", "Share crash reports")
                description: qsTranslate("SettingsPage",
                                         "Opt in to sharing anonymized crash logs and stack traces with TinkerNorth to help fix bugs. No gameplay or controller input is included.")
                checked: App.settings.crashReportingEnabled
                onToggled: function (checked) { App.settings.setCrashReportingEnabled(checked); }
            }
        }
    }

    // ── 9. About and Support Dish (LAST!) ────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("SettingsPage", "About and Support Dish") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s1

                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("SettingsPage", "Dish %1 · Protocol v%2")
                          .arg(App.appVersion).arg(App.protocolVersion)
                    color: Theme.onSurface
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textBase
                    font.weight: Font.DemiBold
                    wrapMode: Text.WordWrap
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("SettingsPage", "TinkerNorth · LGPL-3.0-or-later")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }
            }
        }

        Kit.RowButton {
            Layout.fillWidth: true
            title: qsTranslate("SettingsPage", "Open source licenses")
            subtitle: qsTranslate("SettingsPage", "Acknowledgements for the libraries Dish is built on.")
            onClicked: col.pushDetailRequested("LicensesPage.qml",
                                               qsTranslate("SettingsPage", "Open source licenses"))
        }

        // Support Dish MUST stay LAST in Settings (D-63, D-72).
        Kit.RowButton {
            Layout.fillWidth: true
            title: qsTranslate("SettingsPage", "Support Dish")
            subtitle: qsTranslate("SettingsPage", "Donate via GitHub Sponsors, Ko-fi, or Buy Me a Coffee.")
            onClicked: col.pushDetailRequested("DonatePage.qml", qsTranslate("SettingsPage", "Support Dish"))
        }
    }
}
