// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

ColumnLayout {
    id: padsSec

    required property bool compactRows
    required property int stateRevision
    required property int recordRevision
    required property Component factLineComponent

    signal inspectInputRequested(string slotId, string slotName)

    spacing: Tokens.s4

    readonly property int batteryCharging: 2
    readonly property int batteryFull: 3
    readonly property int batteryWired: 4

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

    function syncIssueModel(model, issues) {
        const list = issues || [];
        for (let i = 0; i < list.length; ++i) {
            const title = String(list[i].title || "");
            const body = String(list[i].body || "");
            const combined = body.length > 0 ? title + "\n" + body : title;
            if (i < model.count) {
                if (model.get(i).issueText !== combined)
                    model.setProperty(i, "issueText", combined);
            } else {
                model.append({ issueText: combined });
            }
        }
        while (model.count > list.length)
            model.remove(model.count - 1);
    }

    function typeNameOf(binding) {
        if (binding.hostKind !== "moonlight")
            return binding.typeName;
        return linkWords.moonlightTypeName(binding.solvedType, App.setup.moonlightAutoType);
    }

    function transportText(pad) {
        if (pad.usbDirect)
            return qsTranslate("DiagnosticsPage", "USB direct");
        return pad.bluetooth ? qsTranslate("DiagnosticsPage", "Bluetooth")
                             : qsTranslate("DiagnosticsPage", "USB standard");
    }

    function phaseText(token) {
        switch (token) {
        case "routed":
            return qsTranslate("DiagnosticsPage", "through the system driver");
        case "claiming":
            return qsTranslate("DiagnosticsPage", "claiming");
        case "direct":
            return qsTranslate("DiagnosticsPage", "claimed");
        case "awaitingFramework":
            return qsTranslate("DiagnosticsPage", "waiting for the system to hand it back");
        case "restoreStuck":
            return qsTranslate("DiagnosticsPage", "stuck returning to Standard");
        case "needsReplug":
            return qsTranslate("DiagnosticsPage", "needs a replug");
        }
        return "";
    }

    function failureText(token) {
        switch (token) {
        case "permissionDenied":
            return qsTranslate("DiagnosticsPage", "access denied");
        case "busy":
            return qsTranslate("DiagnosticsPage", "held by another app");
        case "initFailed":
            return qsTranslate("DiagnosticsPage", "sent nothing Dish could read");
        case "dropped":
            return qsTranslate("DiagnosticsPage", "dropped during the claim");
        }
        return "";
    }

    function pathText(pad) {
        const choice = pad.desiredPath === "direct"
            ? qsTranslate("DiagnosticsPage", "Direct")
            : qsTranslate("DiagnosticsPage", "Standard");
        if (!pad.pathSupported)
            return choice;
        return [choice, padsSec.phaseText(pad.pathPhase), padsSec.failureText(pad.directFailure)]
            .filter(part => part.length > 0).join(" · ");
    }

    function rateText(pad) {
        const parts = [];
        if (pad.gamepadHzShown)
            parts.push(formatter.rateText(pad.gamepadHz, pad.gamepadHzLive));
        if (pad.pollHzShown)
            parts.push(qsTranslate("DiagnosticsPage", "poll %1").arg(formatter.rateText(pad.pollHz, true)));
        if (pad.motionHzShown)
            parts.push(qsTranslate("DiagnosticsPage", "motion %1").arg(formatter.rateText(pad.motionHz, true)));
        return parts.length > 0 ? parts.join(" · ") : qsTranslate("DiagnosticsPage", "no reports yet");
    }

    function batteryText(pad) {
        switch (pad.batteryStatus) {
        case padsSec.batteryWired:
            return qsTranslate("DiagnosticsPage", "wired");
        case padsSec.batteryFull:
            return qsTranslate("DiagnosticsPage", "full");
        case padsSec.batteryCharging:
            return qsTranslate("DiagnosticsPage", "%1%, charging").arg(pad.batteryLevel);
        }
        return qsTranslate("DiagnosticsPage", "%1%").arg(pad.batteryLevel);
    }

    function hostKindText(kind) {
        return kind === "moonlight" ? qsTranslate("DiagnosticsPage", "Moonlight")
                                    : qsTranslate("DiagnosticsPage", "Satellite");
    }

    function streamingText(token) {
        switch (token) {
        case "yes":
            return qsTranslate("DiagnosticsPage", "yes");
        case "no":
            return qsTranslate("DiagnosticsPage", "no");
        }
        return qsTranslate("DiagnosticsPage", "waiting for the first heartbeat");
    }

    function advertisedText(tokens) {
        if (tokens.length === 0)
            return qsTranslate("DiagnosticsPage", "nothing");
        return tokens.map(token => featureWords.featureName(token)).join(" · ");
    }

    function touchpadText(token) {
        switch (token) {
        case "ds4":
            return qsTranslate("DiagnosticsPage", "pad");
        case "mouse":
            return qsTranslate("DiagnosticsPage", "mouse");
        }
        return qsTranslate("DiagnosticsPage", "off");
    }

    function padLines(pad) {
        const lines = [
            { "key": qsTranslate("DiagnosticsPage", "Connection"), "value": padsSec.transportText(pad) },
            { "key": qsTranslate("DiagnosticsPage", "Path"), "value": padsSec.pathText(pad) },
            { "key": qsTranslate("DiagnosticsPage", "Input rate"), "value": padsSec.rateText(pad) }
        ];
        if (pad.usbId && pad.usbId.length > 0)
            lines.splice(1, 0, { "key": qsTranslate("DiagnosticsPage", "USB ID"), "value": pad.usbId });
        if (pad.batteryKnown)
            lines.push({ "key": qsTranslate("DiagnosticsPage", "Battery"), "value": padsSec.batteryText(pad) });
        return lines.concat(padsSec.bindingLines(pad.binding));
    }

    function bindingLines(binding) {
        if (binding.bound !== true)
            return [{ "key": qsTranslate("DiagnosticsPage", "Binding"),
                      "value": qsTranslate("DiagnosticsPage", "Not bound") }];
        const lines = [{ "key": qsTranslate("DiagnosticsPage", "Binding"),
                         "value": binding.hostLabel + " · " + padsSec.hostKindText(binding.hostKind) }];
        if (binding.hostKind === "moonlight") {
            lines.push({ "key": qsTranslate("DiagnosticsPage", "On the wire"),
                         "value": qsTranslate("DiagnosticsPage",
                                              "A Moonlight host reports nothing back about its controllers") });
            return lines;
        }
        if (!binding.declared) {
            lines.push({ "key": qsTranslate("DiagnosticsPage", "On the wire"),
                         "value": qsTranslate("DiagnosticsPage", "Not declared to the host yet") });
            return lines;
        }
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Controller index"),
                     "value": String(binding.controllerIndex) });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Confirmed by host"),
                     "value": binding.confirmed ? qsTranslate("DiagnosticsPage", "yes")
                                                : qsTranslate("DiagnosticsPage", "no") });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Streaming"),
                     "value": padsSec.streamingText(binding.streaming) });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Advertised"),
                     "value": padsSec.advertisedText(binding.advertised) });
        lines.push({ "key": qsTranslate("DiagnosticsPage", "Touchpad on the wire"),
                     "value": padsSec.touchpadText(binding.touchpadMode) });
        return lines;
    }

    function chipText(token) {
        switch (token) {
        case "verified":
            return qsTranslate("DiagnosticsPage", "Verified");
        case "flagged":
            return qsTranslate("DiagnosticsPage", "Flagged");
        }
        return qsTranslate("DiagnosticsPage", "Layout guessed");
    }

    function chipTone(token) {
        switch (token) {
        case "verified":
            return Kit.CapabilityChip.Present;
        case "flagged":
            return Kit.CapabilityChip.Absent;
        }
        return Kit.CapabilityChip.Warn;
    }

    function clockText(atMs) {
        return Qt.formatTime(new Date(atMs), Locale.ShortFormat);
    }

    function recordText(record) {
        if (record.matched !== true)
            return qsTranslate("DiagnosticsPage", "No record for this controller");
        const name = record.name.length > 0 ? record.name + " · " + record.recordId : record.recordId;
        return record.inert
            ? qsTranslate("DiagnosticsPage", "%1 (name and notes only on this PC)").arg(name) : name;
    }

    function writeText(write) {
        if (write.route === undefined)
            return qsTranslate("DiagnosticsPage", "nothing written yet");
        if (write.ok)
            return qsTranslate("DiagnosticsPage", "sent · report %1 · %2")
                .arg(write.reportId).arg(padsSec.clockText(write.atMs));
        const reason = write.err.length > 0 ? write.err : qsTranslate("DiagnosticsPage", "no error code");
        return qsTranslate("DiagnosticsPage", "failed · report %1 · %2 · %3")
            .arg(write.reportId).arg(reason).arg(padsSec.clockText(write.atMs));
    }

    function testName(test) {
        switch (test) {
        case "rumble.weak": return qsTranslate("DiagnosticsPage", "weak rumble");
        case "rumble.strong": return qsTranslate("DiagnosticsPage", "strong rumble");
        case "rumble.both": return qsTranslate("DiagnosticsPage", "both motors");
        case "triggerRumble.left": return qsTranslate("DiagnosticsPage", "left trigger rumble");
        case "triggerRumble.right": return qsTranslate("DiagnosticsPage", "right trigger rumble");
        case "triggerRumble.both": return qsTranslate("DiagnosticsPage", "both trigger motors");
        case "lightbar.cycle": return qsTranslate("DiagnosticsPage", "light bar colours");
        case "playerLeds.cycle": return qsTranslate("DiagnosticsPage", "player LEDs");
        case "trigger.pulse": return qsTranslate("DiagnosticsPage", "adaptive triggers");
        case "lamp.on": return qsTranslate("DiagnosticsPage", "mic lamp on");
        case "lamp.pulse": return qsTranslate("DiagnosticsPage", "mic lamp pulsing");
        case "tone.play": return qsTranslate("DiagnosticsPage", "speaker tone");
        case "haptics.play": return qsTranslate("DiagnosticsPage", "HD haptics tone");
        case "mic.level": return qsTranslate("DiagnosticsPage", "microphone level");
        case "stick.drift": return qsTranslate("DiagnosticsPage", "stick drift");
        case "stick.range": return qsTranslate("DiagnosticsPage", "stick range");
        }
        return test;
    }

    function testText(outcome) {
        const result = outcome.result === "worked"
            ? qsTranslate("DiagnosticsPage", "worked")
            : qsTranslate("DiagnosticsPage", "did not work");
        return qsTranslate("DiagnosticsPage", "%1 · %2 · %3")
            .arg(padsSec.testName(outcome.test)).arg(result).arg(padsSec.clockText(outcome.atMs));
    }

    function recordLines(pad, record) {
        const lines = [{ "key": qsTranslate("DiagnosticsPage", "Record"), "value": padsSec.recordText(record) }];
        if (pad.usbDirect && record.matched === true) {
            const check = record.mismatches.length > 0 ? record.mismatches.join("\n")
                                                       : qsTranslate("DiagnosticsPage", "as the record expects");
            lines.push({ "key": qsTranslate("DiagnosticsPage", "Hardware check"), "value": check });
        }
        if (pad.usbDirect)
            lines.push({ "key": qsTranslate("DiagnosticsPage", "Last write"), "value": padsSec.writeText(record.lastWrite) });
        if (record.lastTest.test !== undefined)
            lines.push({ "key": qsTranslate("DiagnosticsPage", "Last test"), "value": padsSec.testText(record.lastTest) });
        return lines;
    }

    Kit.SectionHeader { label: qsTranslate("DiagnosticsPage", "Controllers") }

    Kit.Card {
        Layout.fillWidth: true
        visible: App.controllers.slotCount === 0
        contentItem: Label {
            text: qsTranslate("DiagnosticsPage", "No controllers connected.")
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            wrapMode: Text.WordWrap
        }
    }

    Repeater {
        model: App.controllers.slotModel

        delegate: Kit.Card {
            id: pad
            Layout.fillWidth: true

            required property string slotId
            required property string name
            required property bool usbDirect
            required property bool bluetooth
            required property int gamepadHz
            required property bool gamepadHzLive
            required property bool gamepadHzShown
            required property int motionHz
            required property bool motionHzShown
            required property int pollHz
            required property bool pollHzShown
            required property int batteryLevel
            required property int batteryStatus
            required property bool batteryKnown
            required property string pathPhase
            required property string desiredPath
            required property bool pathSupported
            required property string directFailure

            readonly property var binding: padsSec.stateRevision >= 0
                                           ? App.diagnostics.bindingDiagnostics(pad.slotId) : ({})
            readonly property var record: (padsSec.stateRevision + padsSec.recordRevision) >= 0
                                          ? App.diagnostics.controllerRecordFacts(pad.slotId) : ({})
            readonly property bool bound: pad.binding.bound === true
            readonly property var padFactsList: padsSec.padLines(pad)
            readonly property var recordFactsList: padsSec.recordLines(pad, pad.record)

            ListModel { id: padLinesModel }
            ListModel { id: recordLinesModel }
            ListModel { id: issuesModel }

            onPadFactsListChanged: padsSec.syncFactModel(padLinesModel, pad.padFactsList)
            onRecordFactsListChanged: padsSec.syncFactModel(recordLinesModel, pad.recordFactsList)
            onRecordChanged: padsSec.syncIssueModel(
                issuesModel, pad.record.matched === true ? pad.record.issues : [])
            Component.onCompleted: {
                padsSec.syncFactModel(padLinesModel, pad.padFactsList);
                padsSec.syncFactModel(recordLinesModel, pad.recordFactsList);
                padsSec.syncIssueModel(
                    issuesModel, pad.record.matched === true ? pad.record.issues : []);
            }

            BindingDraft {
                id: explainer
                slotId: pad.slotId
                hostId: pad.bound ? pad.binding.hostId : ""
                hostKind: pad.bound ? pad.binding.hostKind : "satellite"
                desiredPath: pad.desiredPath === "direct" ? "direct" : "standard"
                touchpadMode: pad.bound ? pad.binding.touchpadPick : 0
                padName: pad.name
                hostName: pad.bound ? pad.binding.hostLabel : ""
                typeName: pad.bound ? padsSec.typeNameOf(pad.binding) : ""
                padClaimable: pad.pathSupported && !pad.bluetooth
            }

            readonly property var capabilityRows: pad.bound
                ? explainer.annotate(pad.binding.capabilities, true) : []

            Accessible.role: Accessible.ListItem
            Accessible.name: pad.name

            contentItem: ColumnLayout {
                spacing: Tokens.s3

                GridLayout {
                    Layout.fillWidth: true
                    columns: padsSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s3

                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: pad.name
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Flow {
                        spacing: Tokens.s3
                        Layout.fillWidth: padsSec.compactRows
                        Layout.alignment: padsSec.compactRows ? Qt.AlignLeft : Qt.AlignRight

                        Kit.CapabilityChip {
                            visible: pad.record.matched === true
                            text: padsSec.chipText(pad.record.chip)
                            tone: padsSec.chipTone(pad.record.chip)
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTranslate("DiagnosticsPage", "Inspect input")
                            onClicked: padsSec.inspectInputRequested(pad.slotId, pad.name)
                        }
                    }
                }

                Repeater { model: padLinesModel; delegate: padsSec.factLineComponent }
                Repeater { model: recordLinesModel; delegate: padsSec.factLineComponent }

                Repeater {
                    model: issuesModel
                    delegate: Kit.Callout {
                        id: issueNote
                        required property string issueText
                        Layout.fillWidth: true
                        tone: Kit.Callout.Warning
                        text: issueNote.issueText
                    }
                }

                Kit.CapabilityTable {
                    Layout.fillWidth: true
                    Layout.topMargin: Tokens.s4
                    visible: pad.bound
                    rows: pad.capabilityRows
                }
            }
        }
    }
}
