// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

ColumnLayout {
    id: hostsSec

    required property int keyColumn
    required property bool compactRows
    required property int hostRevision
    required property int stateRevision
    required property Component factLineComponent

    spacing: Tokens.s4

    LinkVocabulary { id: linkWords }
    BindingDraft { id: featureWords }
    Kit.LiveStat { id: formatter; visible: false }

    function syncFactModel(model, lines) {
        for (let i = 0; i < lines.length; ++i) {
            const key = lines[i].key;
            const value = lines[i].value;
            if (i < model.count) {
                const cur = model.get(i);
                if (cur.factKey !== key)
                    model.set(i, { factKey: key, factValue: value });
                else if (cur.factValue !== value)
                    model.setProperty(i, "factValue", value);
            } else {
                model.append({ factKey: key, factValue: value });
            }
        }
        while (model.count > lines.length)
            model.remove(model.count - 1);
    }

    function agreementText(token) {
        switch (token) {
        case "inStep":
            return qsTranslate("DiagnosticsPage", "in step");
        case "diverged":
            return qsTranslate("DiagnosticsPage", "out of step");
        }
        return qsTranslate("DiagnosticsPage", "waiting for the first heartbeat");
    }

    function indexList(indices) {
        return indices.length > 0 ? indices.join(", ") : qsTranslate("DiagnosticsPage", "none");
    }

    function protocolText(host) {
        const settled = qsTranslate("DiagnosticsPage", "v%1").arg(host.settledProtocol);
        const version = host.offeredProtocol === host.settledProtocol
            ? settled
            : qsTranslate("DiagnosticsPage", "%1 (offered v%2)").arg(settled).arg(host.offeredProtocol);
        const standing = linkWords.compatText(host.compat);
        return standing.length > 0 ? version + " · " + standing : version;
    }

    function epochText(host) {
        const epochs = host.epoch === "unknown"
            ? qsTranslate("DiagnosticsPage", "applied: %1").arg(host.appliedEpoch)
            : qsTranslate("DiagnosticsPage", "on the host: %1 · applied: %2")
                  .arg(host.hostEpoch).arg(host.appliedEpoch);
        return epochs + " · " + hostsSec.agreementText(host.epoch);
    }

    function controllersText(host) {
        const lists = host.controllers === "unknown"
            ? qsTranslate("DiagnosticsPage", "confirmed: %1")
                  .arg(hostsSec.indexList(host.confirmedControllers))
            : qsTranslate("DiagnosticsPage", "on the host: %1 · confirmed: %2")
                  .arg(hostsSec.indexList(host.hostControllers))
                  .arg(hostsSec.indexList(host.confirmedControllers));
        return lists + " · " + hostsSec.agreementText(host.controllers);
    }

    function backendText(host) {
        const word = host.backend === "available" ? qsTranslate("DiagnosticsPage", "available")
                   : host.backend === "idle" ? qsTranslate("DiagnosticsPage", "idle")
                   : host.backend === "unavailable" ? qsTranslate("DiagnosticsPage", "unavailable")
                   : qsTranslate("DiagnosticsPage", "unknown");
        return host.activeControllers >= 0
            ? word + " · " + qsTranslate("DiagnosticsPage", "%n in use", "", host.activeControllers)
            : word;
    }

    function roundTripText(host) {
        if (host.rttSamples <= 0)
            return qsTranslate("DiagnosticsPage", "no samples yet");
        const figures = qsTranslate("DiagnosticsPage", "%1 p50 · %2 p99 · %3 one way")
            .arg(formatter.roundTripText(host.rttP50Ms, host.rttSamples))
            .arg(formatter.roundTripText(host.rttP99Ms, host.rttSamples))
            .arg(formatter.latencyText(host.oneWayMs, host.rttSamples));
        return figures + " · " + qsTranslate("DiagnosticsPage", "%1 of %n pings", "", host.rttCapacity)
            .arg(host.rttSamples);
    }

    function hostLines(host) {
        const lines = [{ "key": qsTranslate("DiagnosticsPage", "Address"),
                         "value": qsTranslate("DiagnosticsPage", "%1 • UDP %2").arg(host.ip).arg(host.udpPort) }];
        if (host.compat !== "unknown")
            lines.push({ "key": qsTranslate("DiagnosticsPage", "Protocol"), "value": hostsSec.protocolText(host) });
        if (!host.live) {
            lines.push({ "key": qsTranslate("DiagnosticsPage", "Session"),
                         "value": qsTranslate("DiagnosticsPage", "No session right now") });
            return lines;
        }
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Epoch"), "value": hostsSec.epochText(host) });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Controllers"), "value": hostsSec.controllersText(host) });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Virtual controllers"), "value": hostsSec.backendText(host) });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Round trip"), "value": hostsSec.roundTripText(host) });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Missed heartbeats"), "value": String(host.missedAcks) });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Mouse control"),
                     "value": host.mouseControl ? qsTranslate("DiagnosticsPage", "granted")
                                                : qsTranslate("DiagnosticsPage", "not granted") });
        return lines;
    }

    Kit.SectionHeader { label: qsTranslate("DiagnosticsPage", "Hosts") }

    Kit.Card {
        Layout.fillWidth: true
        visible: App.connections.connectionCount === 0
        contentItem: Label {
            text: qsTranslate("DiagnosticsPage",
                              "No satellites yet. Pair one on the Connections page and its session shows here.")
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            wrapMode: Text.WordWrap
        }
    }

    Repeater {
        model: App.connections.connectionModel

        delegate: Kit.Card {
            id: hostCard
            required property string connectionId
            Layout.fillWidth: true

            readonly property var host: (hostsSec.hostRevision + hostsSec.stateRevision) >= 0
                                        ? App.diagnostics.diagnosticsHost(hostCard.connectionId) : ({})
            readonly property var hostLinesList: hostCard.host.id !== undefined
                                                 ? hostsSec.hostLines(hostCard.host) : []
            ListModel { id: hostLinesModel }

            onHostLinesListChanged: hostsSec.syncFactModel(hostLinesModel, hostCard.hostLinesList)
            Component.onCompleted: hostsSec.syncFactModel(hostLinesModel, hostCard.hostLinesList)

            contentItem: ColumnLayout {
                spacing: Tokens.s3

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.StatusDot { token: hostCard.host.dotColor || "muted" }
                    Label {
                        Layout.fillWidth: true
                        text: hostCard.host.label || ""
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Kit.CapabilityChip {
                        text: linkWords.chipText(hostCard.host.chip || "offline")
                        tone: linkWords.chipTone(hostCard.host.chip || "offline")
                    }
                }

                Repeater {
                    model: hostLinesModel
                    delegate: hostsSec.factLineComponent
                }

                GridLayout {
                    Layout.fillWidth: true
                    visible: hostCard.host.live === true
                    columns: hostsSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s6
                    rowSpacing: Tokens.s2

                    Label {
                        Layout.preferredWidth: hostsSec.compactRows ? -1 : hostsSec.keyColumn
                        Layout.fillWidth: hostsSec.compactRows
                        text: qsTranslate("DiagnosticsPage", "Controller audio")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                    Flow {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Kit.CapabilityChip {
                            text: featureWords.featureName("mic")
                            tone: hostCard.host.hostMic ? Kit.CapabilityChip.Present
                                                        : Kit.CapabilityChip.Absent
                        }
                        Kit.CapabilityChip {
                            text: featureWords.featureName("speaker")
                            tone: hostCard.host.hostSpeaker ? Kit.CapabilityChip.Present
                                                            : Kit.CapabilityChip.Absent
                        }
                        Kit.CapabilityChip {
                            text: featureWords.featureName("hapticAudio")
                            tone: hostCard.host.hostHaptics ? Kit.CapabilityChip.Present
                                                            : Kit.CapabilityChip.Absent
                        }
                    }
                }
            }
        }
    }
}
