// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

ColumnLayout {
    id: connSec

    required property string connectionId
    required property var detail
    required property var screenSection
    required property bool isMoonlight
    required property bool compactRows
    required property string headerDot
    required property bool isUnpairedSatellite
    required property bool satelliteReversePairingActive
    required property string reversePairingCountdownText
    required property bool moonlightPairingForThisHost
    required property var shellApi

    signal editAddressRequested()

    readonly property bool pcOfflineForWake: connSec.isMoonlight
                                             ? (!Boolean(connSec.detail.live) && !Boolean(connSec.detail.discovered))
                                             : !Boolean(connSec.detail.live)
    readonly property bool wakingPc: connSec.pcOfflineForWake
                                     && (connSec.detail.waking === true
                                         || App.connections.isWakingPc(connSec.connectionId))
    readonly property bool wakeStillWaiting: connSec.wakingPc
                                             && connSec.detail.wakeStillWaiting === true
    readonly property bool wakeTimedOut: connSec.pcOfflineForWake
                                         && !connSec.wakingPc
                                         && connSec.detail.wakeTimedOut === true

    spacing: Tokens.s4

    function statusSummary() {
        if (connSec.wakingPc) {
            return connSec.wakeStillWaiting
                   ? qsTranslate("dish::qml::PlayViewModel", "Still waiting for the PC")
                   : qsTranslate("PcDetailPage", "Waking…");
        }
        if (connSec.isMoonlight) {
            if (connSec.detail.live) return qsTranslate("PcDetailPage", "Streaming via Moonlight");
            if (connSec.detail.linkState === "connecting") return qsTranslate("PcDetailPage", "Starting Moonlight session…");
            if (connSec.moonlightPairingForThisHost) return qsTranslate("PcDetailPage", "Pairing in progress");
            if (!connSec.detail.paired) return qsTranslate("PcDetailPage", "Not paired");
            return qsTranslate("PcDetailPage", "Paired and ready");
        }
        if (connSec.satelliteReversePairingActive) return qsTranslate("PcDetailPage", "Pairing in progress");
        if (connSec.detail.sessionFailure === "busy") return qsTranslate("PcDetailPage", "PC is busy");
        if (connSec.detail.sessionFailure === "identityChanged") return qsTranslate("PcDetailPage", "Host identity changed");
        if (connSec.detail.sessionFailure === "versionMismatch") return qsTranslate("PcDetailPage", "Satellite update required");
        if (connSec.isUnpairedSatellite) {
            return connSec.detail.discovered === false
                   ? qsTranslate("PcDetailPage", "Offline")
                   : qsTranslate("PcDetailPage", "Found on network · Not paired");
        }
        if (connSec.detail.trust === "refused" || connSec.detail.chip === "needsPairing"
                || connSec.detail.sessionFailure === "authRejected" || connSec.detail.linkState === "stale")
            return qsTranslate("PcDetailPage", "Pairing required");
        if (connSec.detail.chip === "driverUnavailable")
            return qsTranslate("ConnectionsPage", "Driver unavailable");
        if (connSec.detail.live) {
            return connSec.detail.latencyText && String(connSec.detail.latencyText).length > 0
                   ? qsTranslate("PcDetailPage", "Connected · %1").arg(connSec.detail.latencyText)
                   : qsTranslate("PcDetailPage", "Connected");
        }
        if (connSec.detail.linkState === "connecting") return qsTranslate("PcDetailPage", "Connecting…");
        if (connSec.detail.linkState === "ready") return qsTranslate("LinkVocabulary", "Ready");
        return qsTranslate("PcDetailPage", "Offline");
    }

    function identityMetaLine() {
        const parts = [];
        if (connSec.detail.address)
            parts.push(connSec.detail.address);
        if (connSec.detail.serverVersion && connSec.detail.serverVersion.length > 0)
            parts.push(qsTranslate("PcDetailPage", "Satellite %1").arg(connSec.detail.serverVersion));
        if (connSec.detail.settledProtocolVersion && connSec.detail.settledProtocolVersion > 0)
            parts.push(qsTranslate("PcDetailPage", "Protocol v%1").arg(connSec.detail.settledProtocolVersion));
        if (connSec.detail.backendId && connSec.detail.backendId.length > 0)
            parts.push(connSec.detail.backendId);
        return parts.join(" · ");
    }

    Kit.SectionHeader { glyph: "satellite"; label: qsTranslate("PcDetailPage", "Connection") }

    Kit.Card {
        Layout.fillWidth: true
        contentItem: ColumnLayout {
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: connSec.compactRows ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s3

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.StatusMark { token: connSec.headerDot }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: Tokens.s1

                        Label {
                            Layout.fillWidth: true
                            text: connSec.statusSummary()
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: text.length > 0
                            text: connSec.identityMetaLine()
                            color: Theme.muted
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textDetail
                            elide: Text.ElideMiddle
                        }
                    }
                }

                Flow {
                    spacing: Tokens.s3
                    Layout.fillWidth: connSec.compactRows
                    Layout.alignment: connSec.compactRows ? Qt.AlignLeft : Qt.AlignRight

                    Kit.KitButton {
                        visible: !connSec.isMoonlight
                                 && (connSec.isUnpairedSatellite
                                     || connSec.satelliteReversePairingActive
                                     || connSec.detail.trust === "refused"
                                     || connSec.detail.chip === "needsPairing"
                                     || connSec.detail.sessionFailure === "authRejected"
                                     || connSec.detail.linkState === "stale")
                        text: connSec.satelliteReversePairingActive
                              ? qsTranslate("PcDetailPage", "Show pairing")
                              : qsTranslate("PcDetailPage", "Pair")
                        onClicked: {
                            if (connSec.shellApi)
                                connSec.shellApi.openSatellitePairing(connSec.connectionId, connSec.detail.label);
                        }
                    }
                    Kit.KitButton {
                        visible: connSec.isMoonlight && !connSec.detail.paired
                        text: connSec.moonlightPairingForThisHost
                              ? qsTranslate("PcDetailPage", "Show pairing")
                              : qsTranslate("PcDetailPage", "Pair")
                        onClicked: {
                            if (connSec.shellApi)
                                connSec.shellApi.openMoonlightPairing(connSec.connectionId, connSec.detail.label);
                        }
                    }
                    Kit.OutlineButton {
                        visible: (connSec.detail.address || "").length > 0
                        text: qsTranslate("PcDetailPage", "Copy address")
                        onClicked: {
                            const addr = String(connSec.detail.address || "");
                            const port = Number(connSec.detail.httpPort || 0);
                            const defPort = connSec.isMoonlight ? 47989 : 9879;
                            const copyText = (port > 0 && port !== defPort) ? (addr + ":" + port) : addr;
                            App.copyToClipboard(copyText);
                            if (connSec.shellApi)
                                connSec.shellApi.toast(qsTranslate("PcDetailPage", "Address copied."), "success");
                        }
                    }
                    Kit.OutlineButton {
                        visible: connSec.detail.canEditAddress === true
                        text: qsTranslate("PcDetailPage", "Edit address")
                        onClicked: connSec.editAddressRequested()
                    }
                    Kit.OutlineButton {
                        visible: !connSec.isMoonlight && connSec.detail.live
                        text: qsTranslate("PcDetailPage", "Disconnect")
                        onClicked: App.connections.disconnectConnection(connSec.connectionId)
                    }
                    Kit.OutlineButton {
                        visible: !connSec.isMoonlight && connSec.detail.live
                                 && Boolean(connSec.detail.hostSleepAllowed)
                        text: qsTranslate("PcDetailPage", "Put PC to sleep")
                        onClicked: App.connections.putPcToSleep(connSec.connectionId)
                    }
                    Kit.KitButton {
                        visible: connSec.pcOfflineForWake && !connSec.wakingPc
                                 && App.connections.canWakePc(connSec.connectionId)
                        text: connSec.wakeTimedOut
                              ? qsTranslate("PcDetailPage", "Try again")
                              : qsTranslate("PcDetailPage", "Wake PC")
                        onClicked: App.connections.wakePc(connSec.connectionId, "")
                    }
                    Kit.KitButton {
                        visible: connSec.wakingPc
                        text: qsTranslate("PcDetailPage", "Cancel")
                        onClicked: App.connections.cancelWakePc(connSec.connectionId)
                    }
                    Label {
                        visible: !connSec.isMoonlight && connSec.detail.live
                                 && String(connSec.screenSection.castName || "").length > 0
                        text: qsTranslate("PcDetailPage", "The screen stays on %1.")
                              .arg(String(connSec.screenSection.castName || ""))
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        Layout.alignment: Qt.AlignVCenter
                    }
                    Kit.OutlineButton {
                        visible: connSec.detail.linkState === "connecting"
                        text: qsTranslate("PcDetailPage", "Cancel")
                        onClicked: App.connections.disconnectConnection(connSec.connectionId)
                    }
                    Kit.OutlineButton {
                        visible: !connSec.isMoonlight && !connSec.detail.live
                                 && !connSec.isUnpairedSatellite
                                 && !connSec.satelliteReversePairingActive
                                 && connSec.detail.trust !== "refused"
                                 && connSec.detail.linkState !== "connecting"
                                 && connSec.detail.linkState !== "stale"
                                 && connSec.detail.chip !== "needsPairing"
                                 && connSec.detail.sessionFailure !== "authRejected"
                        text: connSec.detail.sessionFailure === "busy"
                              ? qsTranslate("PcDetailPage", "Try again")
                              : qsTranslate("PcDetailPage", "Connect")
                        onClicked: App.connections.reconnectConnection(connSec.connectionId)
                    }
                }
            }

            Kit.Callout {
                id: activePairingBanner
                objectName: "pcDetailActivePairingBanner"
                Layout.fillWidth: true
                visible: connSec.satelliteReversePairingActive
                tone: Kit.Callout.Info
                text: qsTranslate("PcDetailPage", "Pairing in progress · Code %1 · %2")
                      .arg(App.connections.reversePairing.pin)
                      .arg(connSec.reversePairingCountdownText)

                Kit.OutlineButton {
                    objectName: "pcDetailShowPairingButton"
                    size: Kit.DishButton.Small
                    text: qsTranslate("PcDetailPage", "Show pairing")
                    onClicked: {
                        if (connSec.shellApi)
                            connSec.shellApi.openSatellitePairing(connSec.connectionId, connSec.detail.label);
                    }
                }
            }

            Kit.Callout {
                id: activeMoonlightPairingBanner
                objectName: "pcDetailMoonlightPairingBanner"
                Layout.fillWidth: true
                visible: connSec.moonlightPairingForThisHost
                         && !(connSec.shellApi && connSec.shellApi.pairingDialogOpen)
                tone: Kit.Callout.Info
                text: qsTranslate("PcDetailPage", "Enter PIN %1 on your Moonlight host")
                      .arg(App.connections.moonlightPairing.pin)

                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: qsTranslate("PcDetailPage", "Show pairing")
                    onClicked: {
                        if (connSec.shellApi)
                            connSec.shellApi.openMoonlightPairing(connSec.connectionId, connSec.detail.label);
                    }
                }
            }

            Kit.Callout {
                Layout.fillWidth: true
                visible: connSec.wakeTimedOut
                tone: Kit.Callout.Warning
                text: qsTranslate("dish::qml::PlayViewModel",
                                  "%1 didn't wake up. Check Wake-on-LAN in BIOS or Windows network settings.")
                      .arg(String(connSec.detail.label || ""))
            }

            Kit.Callout {
                Layout.fillWidth: true
                visible: connSec.detail.sessionFailure === "busy"
                tone: Kit.Callout.Warning
                text: qsTranslate("PcDetailPage",
                                  "This PC is busy right now (all slots or session capacity are in use). Wait a moment and try again.")
            }

            Kit.Callout {
                Layout.fillWidth: true
                visible: connSec.detail.sessionFailure === "versionMismatch"
                         || connSec.detail.compat === "tooOld"
                         || connSec.detail.compat === "tooNew"
                tone: Kit.Callout.Error
                text: qsTranslate("PcDetailPage",
                                  "This PC’s Satellite protocol doesn’t match Dish (protocol v%1). Update Satellite on the PC and Dish here, then reconnect.")
                      .arg(App.protocolVersion)
            }

            Kit.Callout {
                Layout.fillWidth: true
                visible: connSec.detail.sessionFailure === "identityChanged"
                tone: Kit.Callout.Error
                text: qsTranslate("PcDetailPage",
                                  "This PC’s security identity changed. If Satellite was reinstalled, forget this PC below and pair again.")
            }

            Kit.Callout {
                Layout.fillWidth: true
                visible: connSec.detail.pointerRefused === true
                tone: Kit.Callout.Warning
                text: qsTranslate("PcDetailPage",
                                  "Mouse control is paused while an elevated (administrator) window has focus on this PC.")
            }
        }
    }
}
