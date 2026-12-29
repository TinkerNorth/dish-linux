// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

ColumnLayout {
    id: telSec

    required property string connectionId
    required property var detail
    required property bool isMoonlight
    required property bool compactRows
    required property bool hasPcStreamOverrides
    required property var appsModel
    required property var shellApi

    spacing: Tokens.sectionGap

    function telemetryCountersText() {
        const parts = [];
        const active = telSec.detail.activeControllers !== undefined
                       ? Number(telSec.detail.activeControllers) : -1;
        if (active >= 0)
            parts.push(qsTranslate("PcDetailPage", "%n active", "", active));
        const missed = telSec.detail.missedAcks !== undefined
                       ? Number(telSec.detail.missedAcks) : 0;
        parts.push(qsTranslate("PcDetailPage", "%n missed ack(s)", "", missed));
        const applied = telSec.detail.appliedEpoch !== undefined
                        ? Number(telSec.detail.appliedEpoch) : -1;
        const hostEp = telSec.detail.hostEpoch !== undefined
                       ? Number(telSec.detail.hostEpoch) : -1;
        if (applied >= 0 && hostEp >= 0)
            parts.push(qsTranslate("PcDetailPage", "epoch %1/%2").arg(applied).arg(hostEp));
        return parts.join(" · ");
    }

    function mouseCapabilityText() {
        if (telSec.isMoonlight) return qsTranslate("PcDetailPage", "Not supported on Moonlight");
        if (telSec.detail.pointerRefused) return qsTranslate("PcDetailPage", "Paused (elevated window)");
        if (telSec.detail.mouseControlState === "granted") return qsTranslate("PcDetailPage", "Allowed on this PC");
        if (telSec.detail.mouseControlState === "disabledByHost") return qsTranslate("PcDetailPage", "Turned off on this PC");
        if (telSec.detail.mouseControlState === "notSupported") return qsTranslate("PcDetailPage", "Not supported by this Satellite");
        return qsTranslate("PcDetailPage", "Connect to check");
    }

    // ── Live Connection Telemetry ────────────────────────────────────────────
    ColumnLayout {
        visible: telSec.detail.live === true
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("PcDetailPage", "Live telemetry") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s3

                GridLayout {
                    visible: !telSec.isMoonlight
                    Layout.fillWidth: true
                    columns: telSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s1

                    Label { Layout.fillWidth: true; text: qsTranslate("PcDetailPage", "Latency"); color: Theme.onSurface; font.pixelSize: Tokens.textBase }
                    Label {
                        Layout.fillWidth: telSec.compactRows
                        text: telSec.detail.latencyText && String(telSec.detail.latencyText).length > 0
                              ? String(telSec.detail.latencyText) : qsTranslate("PcDetailPage", "Measuring…")
                        color: Theme.muted; font: Tokens.monoTabularFont
                    }
                }

                GridLayout {
                    visible: !telSec.isMoonlight
                    Layout.fillWidth: true
                    columns: telSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s1

                    Label { Layout.fillWidth: true; text: qsTranslate("PcDetailPage", "Protocol"); color: Theme.muted; font.pixelSize: Tokens.textBase }
                    Label {
                        Layout.fillWidth: telSec.compactRows
                        text: telSec.detail.settledProtocolVersion && Number(telSec.detail.settledProtocolVersion) > 0
                              ? qsTranslate("PcDetailPage", "v%1").arg(telSec.detail.settledProtocolVersion)
                              : qsTranslate("PcDetailPage", "Unknown")
                        color: Theme.onSurface; font.family: Tokens.monoFamily; font.pixelSize: Tokens.textDetail
                    }
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: telSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s1

                    Label { Layout.fillWidth: true; text: qsTranslate("PcDetailPage", "Backend"); color: Theme.muted; font.pixelSize: Tokens.textBase }
                    Label {
                        Layout.fillWidth: telSec.compactRows
                        text: {
                            const hasName = telSec.detail.backendId && String(telSec.detail.backendId).length > 0;
                            const name = hasName ? String(telSec.detail.backendId)
                                         : (telSec.isMoonlight
                                            ? App.connections.moonlightVendorLabel(telSec.connectionId)
                                            : qsTranslate("PcDetailPage", "Unknown"));
                            if (!telSec.isMoonlight && telSec.detail.backendAvailable !== undefined) {
                                if (Number(telSec.detail.backendAvailable) === 1)
                                    return hasName ? qsTranslate("PcDetailPage", "%1 · Ready").arg(name)
                                                   : qsTranslate("PcDetailPage", "Ready");
                                if (Number(telSec.detail.backendAvailable) === 0)
                                    return hasName ? qsTranslate("PcDetailPage", "%1 · Unavailable").arg(name)
                                                   : qsTranslate("PcDetailPage", "Unavailable");
                            }
                            return name;
                        }
                        color: Theme.onSurface; font.family: Tokens.monoFamily; font.pixelSize: Tokens.textDetail
                    }
                }

                GridLayout {
                    visible: !telSec.isMoonlight
                    Layout.fillWidth: true
                    columns: telSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s1

                    Label { Layout.fillWidth: true; text: qsTranslate("PcDetailPage", "Session counters"); color: Theme.muted; font.pixelSize: Tokens.textBase }
                    Label {
                        Layout.fillWidth: telSec.compactRows
                        text: telSec.telemetryCountersText()
                        color: Theme.onSurface; font: Tokens.monoTabularFont; wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }

    // ── Host Capabilities ────────────────────────────────────────────────────
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("PcDetailPage", "Host capabilities") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s3

                GridLayout {
                    Layout.fillWidth: true
                    columns: telSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s1
                    Label { Layout.fillWidth: true; text: qsTranslate("PcDetailPage", "Mouse control"); color: Theme.onSurface; font.pixelSize: Tokens.textBase; wrapMode: Text.WordWrap }
                    Label { Layout.fillWidth: telSec.compactRows; text: telSec.mouseCapabilityText(); color: Theme.muted; font.pixelSize: Tokens.textDetail; wrapMode: Text.WordWrap }
                }

                GridLayout {
                    visible: !telSec.isMoonlight
                    Layout.fillWidth: true
                    columns: telSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s1
                    Label { Layout.fillWidth: true; text: qsTranslate("PcDetailPage", "Controller audio (mic & speaker)"); color: Theme.onSurface; font.pixelSize: Tokens.textBase; wrapMode: Text.WordWrap }
                    Label {
                        Layout.fillWidth: telSec.compactRows
                        text: (telSec.detail.hostMicAvailable || telSec.detail.hostSpeakerAvailable)
                              ? qsTranslate("PcDetailPage", "Supported")
                              : qsTranslate("PcDetailPage", "Not advertised")
                        color: Theme.muted; font.pixelSize: Tokens.textDetail; wrapMode: Text.WordWrap
                    }
                }

                GridLayout {
                    visible: !telSec.isMoonlight
                    Layout.fillWidth: true
                    columns: telSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s1
                    Label { Layout.fillWidth: true; text: qsTranslate("PcDetailPage", "Haptic audio"); color: Theme.onSurface; font.pixelSize: Tokens.textBase; wrapMode: Text.WordWrap }
                    Label {
                        Layout.fillWidth: telSec.compactRows
                        text: telSec.detail.hapticAudioAvailable
                              ? qsTranslate("PcDetailPage", "Supported")
                              : qsTranslate("PcDetailPage", "Not advertised")
                        color: Theme.muted; font.pixelSize: Tokens.textDetail; wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }

    // ── Moonlight Apps ───────────────────────────────────────────────────────
    ColumnLayout {
        visible: telSec.isMoonlight && telSec.detail.paired
        Layout.fillWidth: true
        spacing: Tokens.s4

        GridLayout {
            Layout.fillWidth: true
            columns: telSec.compactRows ? 1 : 2
            columnSpacing: Tokens.s4; rowSpacing: Tokens.s3

            Kit.SectionHeader { label: qsTranslate("PcDetailPage", "Moonlight app"); Layout.fillWidth: true }
            Flow {
                spacing: Tokens.s3
                Layout.fillWidth: telSec.compactRows
                Layout.alignment: telSec.compactRows ? Qt.AlignLeft : Qt.AlignRight

                Kit.CapabilityChip {
                    visible: telSec.hasPcStreamOverrides
                    text: qsTranslate("PcDetailPage", "Custom")
                    tone: Kit.CapabilityChip.Ok
                }
                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: qsTranslate("PcDetailPage", "Stream quality")
                    onClicked: if (telSec.shellApi) telSec.shellApi.openPcStreamSettings(telSec.connectionId, telSec.detail.label)
                }
                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: qsTranslate("PcDetailPage", "All apps")
                    onClicked: if (telSec.shellApi) telSec.shellApi.openAppLibrary(telSec.connectionId, telSec.detail.label, true)
                }
                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: qsTranslate("PcDetailPage", "Refresh apps")
                    onClicked: App.connections.refreshMoonlightApps(telSec.connectionId)
                }
                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    visible: Boolean(telSec.detail.appName && telSec.detail.appName.length > 0)
                    text: qsTranslate("PcDetailPage", "Quit running app")
                    onClicked: App.connections.quitMoonlightApp(telSec.connectionId)
                }
            }
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s3

                Label {
                    Layout.fillWidth: true
                    text: telSec.detail.appName && telSec.detail.appName.length > 0
                          ? qsTranslate("PcDetailPage", "Selected app: %1").arg(telSec.detail.appName)
                          : qsTranslate("PcDetailPage", "No app selected yet.")
                    color: Theme.onSurface; font.pixelSize: Tokens.textBase
                }

                ListView {
                    id: appsList
                    visible: telSec.appsModel.count > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(appsList.contentHeight, Tokens.cardWidth)
                    clip: true; spacing: Tokens.s2
                    boundsBehavior: Flickable.StopAtBounds
                    model: telSec.appsModel
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    delegate: RowLayout {
                        id: appRow
                        required property string appId
                        required property string appTitle
                        width: appsList.width; spacing: Tokens.s2

                        Kit.RowButton {
                            Layout.fillWidth: true
                            title: appRow.appTitle
                            subtitle: appRow.appId === telSec.detail.appId
                                      ? qsTranslate("PcDetailPage", "Selected for next session") : ""
                            onClicked: App.connections.setMoonlightApp(telSec.connectionId, appRow.appId, appRow.appTitle)
                        }
                        Kit.KitButton {
                            size: Kit.DishButton.Small
                            text: qsTranslate("PcDetailPage", "Play")
                            onClicked: App.play.playMoonlightApp(telSec.connectionId, appRow.appId, appRow.appTitle)
                        }
                    }
                }
            }
        }
    }
}
