// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

ColumnLayout {
    id: section

    required property bool hasBindings
    required property int featureRevision

    signal editBindingRequested(string slotId, string name)
    signal bindingContextMenuRequested(var targetItem, real menuX, real menuY, var data)

    visible: section.hasBindings
    spacing: Tokens.s4

    Kit.LiveStat { id: rateFormat; visible: false }

    Kit.SectionHeader {
        label: qsTranslate("HomePage", "Active bindings")
        Layout.fillWidth: true
    }

    Kit.CardGrid {
        id: bindingFlow
        Layout.fillWidth: true

        Repeater {
            model: App.controllers.bindingModel
            delegate: Item {
                id: bindCell
                readonly property bool sending: bindCell.live && !bindCell.waitingForController
                                                && bindCell.satChip !== "driverUnavailable"
                readonly property var directions: bindCell.sending && section.featureRevision >= 0
                                                 ? App.controllers.bindingFeatures(bindCell.slotId) : ({})
                required property string slotId
                required property string name
                required property bool bound
                required property string boundConnectionId
                required property string boundLabel
                required property bool live
                required property bool registering
                required property bool bluetooth
                required property string emulateName
                required property int batteryLevel
                required property int batteryStatus
                required property bool batteryKnown
                required property bool batteryLow
                required property int gamepadHz
                required property bool gamepadHzLive
                required property bool gamepadHzShown
                required property int motionHz
                required property bool motionHzShown
                required property int pollHz
                required property bool pollHzShown
                required property string pathPhase
                required property bool claimInProgress
                required property string directFailure
                required property bool waitingForController
                required property string satLinkState
                required property string satChip
                required property string satLatencyText
                required property int satLatencySamples
                required property bool verifiedModel
                required property bool isMoonlightBinding
                required property int bindingSlotOrdinal
                required property int bindingHostCapacity
                required property int satMaxControllers
                required property string satSessionFailure
                required property string bindingFailure

                readonly property var statusInfo: section.bindingStatus(bindCell)
                readonly property var slotInfo: section.bindingSlotInfo(bindCell)
                readonly property var ratesInfo: section.bindingRatesInfo(bindCell)

                width: bindingFlow.width > 0
                       ? Math.min(Tokens.cardWidth, bindingFlow.width) : Tokens.cardWidth
                height: bindCard.height

                Kit.BindingCard {
                    id: bindCard
                    width: parent.width
                    name: bindCell.name
                    routeDetail: qsTranslate("HomePage", "→ %1").arg(bindCell.boundLabel)
                    batteryText: bindCell.batteryKnown
                                 && !(bindCell.bluetooth && bindCell.batteryStatus === 4)
                                 ? section.shortBatteryText(bindCell.batteryLevel, bindCell.batteryStatus)
                                 : ""
                    batteryLow: bindCell.batteryLow
                    statusTone: bindCell.statusInfo.tone
                    statusText: bindCell.statusInfo.text
                    emulateAsText: bindCell.emulateName.length > 0
                                   ? bindCell.emulateName : qsTranslate("HomePage", "Default")
                    slotText: bindCell.slotInfo.text
                    slotMuted: bindCell.slotInfo.muted
                    rateLabel: bindCell.live && bindCell.motionHz > 0 && bindCell.directions.toPc
                               && bindCell.directions.toPc.includes("motion")
                               ? (bindCell.gamepadHz > 0 || bindCell.pollHzShown
                                  ? qsTranslate("HomePage", "Input / Motion")
                                  : qsTranslate("HomePage", "Motion"))
                               : qsTranslate("BindingCard", "Rates")
                    directions: bindCell.directions
                    ratesText: bindCell.ratesInfo.text
                    ratesPaused: bindCell.ratesInfo.paused

                    onCardActivated: section.editBindingRequested(bindCell.slotId, bindCell.name)
                    onEditClicked: section.editBindingRequested(bindCell.slotId, bindCell.name)
                    onContextMenuRequested: function (menuX, menuY) {
                        section.bindingContextMenuRequested(bindCard, menuX, menuY, {
                            slotId: bindCell.slotId,
                            name: bindCell.name,
                            fixText: bindCell.statusInfo.fix,
                            fixKind: bindCell.statusInfo.fixKind,
                            primaryText: bindCell.statusInfo.recovery,
                            recoveryKind: bindCell.statusInfo.recoveryKind,
                            boundConnectionId: bindCell.boundConnectionId,
                            boundLabel: bindCell.boundLabel,
                            isMoonlightBinding: bindCell.isMoonlightBinding
                        });
                    }
                }
            }
        }
    }

    function shortBatteryText(level, status) {
        if (status === 4)
            return qsTranslate("HomePage", "Wired");
        if (status === 2)
            return qsTranslate("HomePage", "%1% ↑").arg(level);
        if (status === 3)
            return qsTranslate("HomePage", "Full");
        return qsTranslate("HomePage", "%1%").arg(level);
    }

    function effectiveCapacity(row) {
        if (row.isMoonlightBinding)
            return 4;
        if (row.satMaxControllers > 0)
            return row.satMaxControllers;
        return row.bindingHostCapacity > 0 ? row.bindingHostCapacity : 16;
    }

    function bindingSlotInfo(row) {
        const cap = section.effectiveCapacity(row);
        if (row.satSessionFailure === "busy" || row.bindingFailure === "busy") {
            return {
                text: qsTranslate("HomePage", "PC full · %1 of %2").arg(cap).arg(cap),
                muted: false
            };
        }
        if (row.live && row.bindingSlotOrdinal > 0) {
            return {
                text: qsTranslate("HomePage", "%1 of %2").arg(row.bindingSlotOrdinal).arg(cap),
                muted: false
            };
        }
        return { text: qsTranslate("HomePage", "Waiting"), muted: true };
    }

    function bindingRatesInfo(row) {
        if (!row.sending)
            return { text: qsTranslate("HomePage", "Paused"), paused: true };
        let parts = [];
        if (row.pollHzShown && row.pollHz > 0 && row.pathPhase === "direct") {
            parts.push(qsTranslate("HomePage", "%1 Hz").arg(row.pollHz));
        } else if (row.gamepadHzShown) {
            const g = rateFormat.rateText(row.gamepadHz, row.gamepadHzLive);
            if (g.length > 0)
                parts.push(g);
        }
        if (row.motionHzShown && row.motionHz > 0 && row.directions.toPc
                && row.directions.toPc.includes("motion"))
            parts.push(rateFormat.rateText(row.motionHz, true));
        if (row.satLatencySamples > 0 && row.satLatencyText.length > 0)
            parts.push(row.satLatencyText);
        return {
            text: parts.length > 0 ? parts.join(" · ") : qsTranslate("HomePage", "Live"),
            paused: false
        };
    }

    function bindingStatus(row) {
        if (row.registering)
            return { tone: "primary", text: qsTranslate("HomePage", "Checking…"), fix: "", fixKind: "", recovery: "", recoveryFilled: false, recoveryKind: "" };
        if (row.claimInProgress)
            return { tone: "primary", text: qsTranslate("HomePage", "Switching to Direct…"), fix: "", fixKind: "", recovery: "", recoveryFilled: false, recoveryKind: "" };
        if (row.directFailure === "permissionDenied") {
            return {
                tone: "error",
                text: qsTranslate("HomePage", "Can’t read controller"),
                fix: qsTranslate("HomePage", "Allow"),
                fixKind: "openController",
                recovery: qsTranslate("HomePage", "Try again"),
                recoveryFilled: false,
                recoveryKind: "retryDirect"
            };
        }
        if (row.directFailure.length > 0) {
            return {
                tone: "error",
                text: qsTranslate("HomePage", "Can’t read controller"),
                fix: qsTranslate("HomePage", "See why"),
                fixKind: "openController",
                recovery: qsTranslate("HomePage", "Try again"),
                recoveryFilled: false,
                recoveryKind: "retryDirect"
            };
        }
        if (row.satChip === "needsPairing" || row.satSessionFailure === "authRejected") {
            return {
                tone: "error",
                text: qsTranslate("HomePage", "Needs pairing"),
                fix: qsTranslate("HomePage", "Pair"),
                fixKind: "pair",
                recovery: qsTranslate("HomePage", "Bind elsewhere"),
                recoveryFilled: false,
                recoveryKind: "editBinding"
            };
        }
        if (row.satSessionFailure === "busy" || row.bindingFailure === "busy") {
            return {
                tone: "error",
                text: qsTranslate("HomePage", "PC full"),
                fix: qsTranslate("HomePage", "See why"),
                fixKind: "openPc",
                recovery: qsTranslate("HomePage", "Bind elsewhere"),
                recoveryFilled: true,
                recoveryKind: "editBinding"
            };
        }
        if (row.satChip === "driverUnavailable") {
            return {
                tone: "error",
                text: qsTranslate("ConnectionsPage", "Driver unavailable"),
                fix: qsTranslate("HomePage", "See why"),
                fixKind: "openPc",
                recovery: qsTranslate("HomePage", "Try again"),
                recoveryFilled: false,
                recoveryKind: "retryBinding"
            };
        }
        if (row.satSessionFailure.length > 0) {
            return {
                tone: "error",
                text: qsTranslate("HomePage", "Failed"),
                fix: qsTranslate("HomePage", "See why"),
                fixKind: "openPc",
                recovery: qsTranslate("HomePage", "Try again"),
                recoveryFilled: false,
                recoveryKind: "reconnect"
            };
        }
        if (row.bindingFailure.length > 0) {
            return {
                tone: "error",
                text: qsTranslate("HomePage", "Failed"),
                fix: qsTranslate("HomePage", "See why"),
                fixKind: "editBinding",
                recovery: qsTranslate("HomePage", "Try again"),
                recoveryFilled: false,
                recoveryKind: "retryBinding"
            };
        }
        if (row.satLinkState === "unstable") {
            return {
                tone: "warning",
                text: qsTranslate("HomePage", "Stopped responding"),
                fix: qsTranslate("HomePage", "Reconnect"),
                fixKind: "reconnect",
                recovery: "",
                recoveryFilled: false,
                recoveryKind: ""
            };
        }
        if (row.waitingForController)
            return { tone: "muted", text: qsTranslate("HomePage", "Waiting for controller"), fix: "", fixKind: "", recovery: "", recoveryFilled: false, recoveryKind: "" };
        if (row.satLinkState === "connecting")
            return { tone: "muted", text: qsTranslate("HomePage", "Checking…"), fix: "", fixKind: "", recovery: "", recoveryFilled: false, recoveryKind: "" };
        if (!row.live) {
            return {
                tone: "muted",
                text: qsTranslate("HomePage", "Waiting for PC"),
                fix: row.isMoonlightBinding ? "" : qsTranslate("HomePage", "Reconnect"),
                fixKind: row.isMoonlightBinding ? "" : "reconnect",
                recovery: "",
                recoveryFilled: false,
                recoveryKind: ""
            };
        }
        if (row.pathPhase === "direct" && !row.verifiedModel) {
            return {
                tone: "warning",
                text: qsTranslate("HomePage", "Layout guessed"),
                fix: qsTranslate("HomePage", "See why"),
                fixKind: "openController",
                recovery: "",
                recoveryFilled: false,
                recoveryKind: ""
            };
        }
        return {
            tone: "success",
            text: qsTranslate("HomePage", "Streaming"),
            fix: "",
            fixKind: "",
            recovery: "",
            recoveryFilled: false,
            recoveryKind: ""
        };
    }
}
