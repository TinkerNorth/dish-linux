// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Binding Editor (D-70, M-2, N-14, D-5): drafts Destination (Satellite
// or Moonlight, dynamic up to 16 slots) and Emulate-as controller type (showing
// "Last used on <PC>" remembered picks), previews all 12 canonical Dish 1.0
// capabilities via CapabilitySolver, guards unsaved edits on leave, and commits
// through ApplyOverlay with persistent error recovery.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: qsTr("Configure binding")

    property string slotId: ""
    property var slotInfo: ({ exists: false })
    property var types: []
    property var openedWith: null
    property bool seeded: false
    property var pendingLeaveAction: null
    property string applyErrorMessage: ""
    property bool applyPendingFromHere: false

    readonly property string headerTitle: qsTr("Configure binding")
    readonly property string headerSub: page.slotInfo.exists
                                        ? page.slotInfo.name
                                        : qsTr("Controller disconnected")
    readonly property string headerDot: page.slotInfo.exists ? "primary" : "muted"

    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null
    // D-80 Law 5: activate 2-column side-by-side against pre-inset content pane width (>= 720 px at 1.0x)
    // so widening past the 993 px rail expansion stays monotonically 2-column.
    readonly property bool stacked: page.width < Math.round(720 * Tokens.textScale)

    // Dirty leave guard (N-14): AppShell reads blocksLeave + requestLeave.
    readonly property bool dirty: page.openedWith !== null
                                  && (bindingDraft.hostId !== page.openedWith.hostId
                                      || bindingDraft.type !== page.openedWith.type)
    readonly property bool blocksLeave: page.dirty || App.applyInFlight

    function requestLeave(action) {
        if (App.applyInFlight)
            return;
        if (!page.dirty) {
            action();
            return;
        }
        page.pendingLeaveAction = action;
        leaveConfirm.open();
    }

    readonly property bool hasRememberedType:
        bindingDraft.hostId.length > 0 && page.slotId.length > 0
        && App.hasRememberedTypeForHost(bindingDraft.hostId, page.slotId)

    readonly property int selectedHostCapacity:
        bindingDraft.hostId.length > 0 ? App.hostSlotCapacityFor(bindingDraft.hostId) : 4
    readonly property int selectedHostBound:
        bindingDraft.hostId.length > 0 ? App.hostBoundSlotCount(bindingDraft.hostId) : 0
    readonly property string displacedName:
        bindingDraft.hostId.length > 0 && bindingDraft.hostId !== (page.slotInfo.boundConnectionId || "")
        ? App.displacedSlotName(bindingDraft.hostId) : ""

    readonly property var canonicalRows:
        bindingDraft.revision >= 0
        ? bindingDraft.annotate(bindingDraft.canonicalCapabilityRows(), true)
        : []

    BindingDraft {
        id: bindingDraft
        slotId: page.slotId
        catalogFailed: App.emulateError.length > 0
    }

    function seedFromCurrent() {
        page.slotInfo = App.slotDetail(page.slotId);
        if (!page.slotInfo.exists || page.seeded)
            return;
        page.seeded = true;

        bindingDraft.chooseInput(page.slotId,
                                 page.slotInfo.name || "",
                                 page.slotInfo.desiredPath || "standard",
                                 page.slotInfo.pathSupported === true && !page.slotInfo.bluetooth);
        bindingDraft.motionOn = App.motionEnabledFor(page.slotId);
        bindingDraft.rumbleOn = App.rumbleEnabledFor(page.slotId);
        bindingDraft.micOn = App.micEnabledFor(page.slotId);
        bindingDraft.speakerOn = App.speakerEnabledFor(page.slotId);
        bindingDraft.steamTrackpads = App.steamTrackpadsFor(page.slotId);

        const moonHost = App.moonlightBoundHost(page.slotId);
        const boundId = moonHost.length > 0 ? moonHost : (page.slotInfo.boundConnectionId || "");
        if (boundId.length > 0) {
            const det = App.connectionDetail(boundId);
            const kind = det.kind === "moonlight" ? "moonlight" : "satellite";
            bindingDraft.chooseDestination(boundId, det.label || page.slotInfo.boundLabel || "", kind);
            page.loadTypesForHost(boundId, kind);
        }
        page.openedWith = {
            "hostId": bindingDraft.hostId,
            "type": bindingDraft.type
        };
    }

    function loadTypesForHost(hostId, kind) {
        if (hostId.length === 0) {
            page.types = [];
            return;
        }
        if (kind === "moonlight") {
            page.types = [
                { type: App.moonlightAutoType, name: qsTr("Auto (Match controller)"), description: qsTr("PlayStation if motion-capable, otherwise Xbox.") },
                { type: 1, name: qsTr("Xbox"), description: qsTr("Broadest Windows game compatibility.") },
                { type: 2, name: qsTr("PlayStation"), description: qsTr("Carries gyro and touchpad over Moonlight.") }
            ];
            const currentMoonType = App.moonlightBindingType(hostId, page.slotId);
            bindingDraft.chooseType(currentMoonType, page.typeNameFor(currentMoonType));
            return;
        }
        App.refreshEmulateForHost(hostId);
        page.reloadSatelliteTypes(hostId);
    }

    function reloadSatelliteTypes(hostId) {
        if (hostId.length === 0 || bindingDraft.hostIsMoonlight)
            return;
        page.types = App.emulateTypesForHost(hostId);
        let picked = App.emulateCurrentTypeForHost(hostId, page.slotId);
        if (picked < 0 && page.types.length > 0)
            picked = page.types[0].type;
        if (picked >= 0)
            bindingDraft.chooseType(picked, page.typeNameFor(picked));
        else
            bindingDraft.sanitize();
    }

    function typeNameFor(wireType) {
        for (let i = 0; i < page.types.length; ++i) {
            if (page.types[i].type === wireType)
                return page.types[i].name;
        }
        return "";
    }

    function commitBinding() {
        if (!bindingDraft.complete || App.applyInFlight)
            return;
        page.applyErrorMessage = "";
        page.applyPendingFromHere = true;
        applyOverlay.open();
        App.applyBinding(page.slotId,
                         bindingDraft.hostId,
                         bindingDraft.type,
                         bindingDraft.desiredPath,
                         bindingDraft.motionOn,
                         bindingDraft.rumbleOn,
                         bindingDraft.touchpadModeToApply(),
                         bindingDraft.micOn,
                         bindingDraft.speakerOn);
    }

    function failureMessage(reasonToken) {
        if (reasonToken === "backendUnavailable")
            return qsTr("The host’s virtual controller driver isn’t ready. Check Satellite on the PC and try again.");
        if (reasonToken === "replugFailed")
            return qsTr("Couldn’t switch the USB controller cleanly. Replug the controller and try again.");
        if (reasonToken === "busy")
            return qsTr("The PC is busy right now (all slots or capacity are in use). Try again in a moment.");
        if (reasonToken === "hostUnreachable")
            return qsTr("Couldn’t reach %1. Make sure it’s online and try again.").arg(bindingDraft.hostName);
        if (reasonToken === "bindRejected")
            return qsTr("%1 rejected the binding request. Try again or pick another controller type.").arg(bindingDraft.hostName);
        if (reasonToken === "slotGone")
            return qsTr("This controller was disconnected before the binding finished.");
        return qsTr("Couldn’t apply the binding. Try again.");
    }

    Component.onCompleted: page.seedFromCurrent()

    Connections {
        target: App
        function onStateChanged() {
            page.slotInfo = App.slotDetail(page.slotId);
            if (!page.seeded)
                page.seedFromCurrent();
            bindingDraft.sanitize();
        }
        function onEmulateStateChanged() {
            if (!bindingDraft.hostIsMoonlight && bindingDraft.hostId.length > 0)
                page.reloadSatelliteTypes(bindingDraft.hostId);
        }
        function onGlobalFeaturesChanged() { bindingDraft.sanitize(); }
        function onApplyFinished(ok, reasonToken, directFellBack) {
            if (!page.applyPendingFromHere)
                return;
            page.applyPendingFromHere = false;
            applyOverlay.close();
            if (ok) {
                page.openedWith = {
                    "hostId": bindingDraft.hostId,
                    "type": bindingDraft.type
                };
                if (page.shellApi) {
                    page.shellApi.toast(directFellBack
                                        ? qsTr("Binding applied (using Standard USB mode)")
                                        : qsTr("Binding applied"),
                                        "success");
                }
                if (page.shellView)
                    page.shellView.pop();
            } else {
                page.applyErrorMessage = page.failureMessage(reasonToken);
            }
        }
    }

    ColumnLayout {
        id: editorBody
        width: Math.min(parent ? parent.width : 0,
                        page.stacked ? Tokens.contentMaxReading : Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap

        Kit.EmptyState {
            visible: !page.slotInfo.exists
            Layout.fillWidth: true
            glyph: "dish-off"
            title: qsTr("Controller disconnected")
            body: qsTr("Reconnect the controller to configure its binding.")
            actionText: qsTr("Back")
            showAction: true
            onActionRequested: if (page.shellView) page.shellView.pop()
        }

        ColumnLayout {
            visible: page.slotInfo.exists
            Layout.fillWidth: true
            spacing: Tokens.sectionGap

            // Persistent apply failure banner with Try again
            Kit.ErrorBanner {
                Layout.fillWidth: true
                text: page.applyErrorMessage
                retryText: qsTr("Try again")
                showRetry: true
                onRetryRequested: page.commitBinding()
            }

            GridLayout {
                Layout.fillWidth: true
                columns: page.stacked ? 1 : 2
                columnSpacing: Tokens.sectionGap
                rowSpacing: Tokens.sectionGap

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    spacing: Tokens.sectionGap

                    // ── 1. Destination PC ────────────────────────────────────────────
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.SectionHeader { glyph: "satellite"; label: qsTr("Destination PC") }

                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: App.connectionCount === 0 && App.moonlightHosts.length === 0
                            tone: Kit.Callout.Info
                            text: qsTr("No PCs saved yet. Add a Satellite or Moonlight PC in Connections first.")
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Repeater {
                                model: App.connectionModel
                                delegate: Kit.OptionCard {
                                    id: satOpt
                                    required property string connectionId
                                    required property string label
                                    required property string ip
                                    required property bool liveLink
                                    required property int maxControllers
                                    required property int yourSlots
                                    required property int otherSlots

                                    Layout.fillWidth: true
                                    selected: bindingDraft.hostId === satOpt.connectionId
                                    title: satOpt.label
                                    body: {
                                        const cap = Math.max(1, satOpt.maxControllers);
                                        const used = satOpt.yourSlots + satOpt.otherSlots;
                                        const stateWord = satOpt.liveLink ? qsTr("Online") : qsTr("Offline");
                                        return qsTr("Satellite · %1 · %2 · %3 of %4 slots")
                                               .arg(satOpt.ip).arg(stateWord).arg(used).arg(cap);
                                    }
                                    onClicked: {
                                        bindingDraft.chooseDestination(satOpt.connectionId, satOpt.label, "satellite");
                                        page.loadTypesForHost(satOpt.connectionId, "satellite");
                                    }
                                }
                            }

                            Repeater {
                                model: App.moonlightHosts
                                delegate: Kit.OptionCard {
                                    id: moonOpt
                                    required property var modelData
                                    readonly property string hostLabel:
                                        moonOpt.modelData.name && moonOpt.modelData.name.length > 0
                                        ? moonOpt.modelData.name : moonOpt.modelData.address

                                    Layout.fillWidth: true
                                    selected: bindingDraft.hostId === moonOpt.modelData.uuid
                                    title: moonOpt.hostLabel
                                    body: qsTr("Moonlight · %1 · %2 of 4 slots")
                                          .arg(moonOpt.modelData.address || "")
                                          .arg(App.hostBoundSlotCount(moonOpt.modelData.uuid))
                                    onClicked: {
                                        bindingDraft.chooseDestination(moonOpt.modelData.uuid,
                                                                       moonOpt.hostLabel,
                                                                       "moonlight");
                                        page.loadTypesForHost(moonOpt.modelData.uuid, "moonlight");
                                    }
                                }
                            }
                        }

                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: page.displacedName.length > 0
                            tone: Kit.Callout.Warning
                            text: qsTr("%1 is at capacity (%2 slots). Applying will unbind %3.")
                                  .arg(bindingDraft.hostName)
                                  .arg(page.selectedHostCapacity)
                                  .arg(page.displacedName)
                        }
                    }

                    // ── 2. Emulate as ────────────────────────────────────────────────
                    ColumnLayout {
                        visible: bindingDraft.hasDestination
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Kit.SectionHeader { glyph: "pad"; label: qsTr("Emulate as") }
                            Kit.CapabilityChip {
                                visible: page.hasRememberedType
                                text: qsTr("Last used on %1").arg(bindingDraft.hostName)
                                tone: Kit.CapabilityChip.Present
                            }
                            Kit.OutlineButton {
                                visible: !bindingDraft.hostIsMoonlight && App.emulateError.length > 0
                                size: Kit.DishButton.Small
                                text: qsTr("Retry")
                                onClicked: App.refreshEmulateForHost(bindingDraft.hostId)
                            }
                        }

                        Kit.DishProgressBar {
                            visible: !bindingDraft.hostIsMoonlight && App.emulateLoading
                            indeterminate: true
                            Layout.fillWidth: true
                        }

                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: !bindingDraft.hostIsMoonlight && App.emulateError.length > 0
                            tone: Kit.Callout.Warning
                            text: App.emulateError
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Repeater {
                                model: page.types
                                delegate: Kit.OptionCard {
                                    id: typeOpt
                                    required property var modelData
                                    Layout.fillWidth: true
                                    selected: bindingDraft.type === typeOpt.modelData.type
                                    title: typeOpt.modelData.name
                                    body: typeOpt.modelData.description || ""
                                    onClicked: bindingDraft.chooseType(typeOpt.modelData.type,
                                                                       typeOpt.modelData.name)
                                }
                            }
                        }
                    }
                }

                // ── 3. 12 Canonical Dish 1.0 Capabilities ────────────────────────
                ColumnLayout {
                    Layout.fillWidth: page.stacked
                    Layout.minimumWidth: page.stacked ? 0 : Math.round(280 * Tokens.textScale)
                    Layout.preferredWidth: page.stacked ? -1 : Math.round(320 * Tokens.textScale)
                    Layout.alignment: Qt.AlignTop
                    spacing: Tokens.s4

                    Kit.SectionHeader { label: qsTr("What carries through") }

                    Kit.Card {
                        Layout.fillWidth: true
                        contentItem: Kit.CapabilityTable {
                            Layout.fillWidth: true
                            rows: page.canonicalRows
                        }
                    }
                }
            }

            // ── Action Bar ───────────────────────────────────────────────────
            Flow {
                Layout.alignment: Qt.AlignRight
                Layout.maximumWidth: editorBody.width
                spacing: Tokens.s4

                Kit.OutlineButton {
                    text: qsTr("Cancel")
                    onClicked: page.requestLeave(function () {
                        if (page.shellView)
                            page.shellView.pop();
                    })
                }

                Kit.KitButton {
                    text: qsTr("Apply binding")
                    enabled: bindingDraft.complete && !App.applyInFlight
                    onClicked: page.commitBinding()
                }
            }
        }
    }

    Kit.ApplyOverlay {
        id: applyOverlay
        cancellable: App.applyCancellable
        steps: [
            { label: qsTr("Controller connection"), meta: bindingDraft.desiredPath, state: App.applyConnectionState },
            { label: qsTr("Destination PC"), meta: bindingDraft.hostName, state: App.applyDestinationState }
        ]
        slowHint: App.applyElapsedMs >= 4000
                  ? qsTr("Still waiting for the kernel to hand over the controller…")
                  : ""
        onCancelRequested: App.cancelApply()
    }

    Kit.ConfirmDialog {
        id: leaveConfirm
        eyebrow: qsTr("Unsaved changes")
        heading: qsTr("Discard binding edits?")
        bodyText: qsTr("Your changes to Destination or Emulate as haven’t been applied yet.")
        acceptText: qsTr("Discard")
        rejectText: qsTr("Keep editing")
        destructiveAccept: true
        onAccepted: {
            leaveConfirm.close();
            const action = page.pendingLeaveAction;
            page.pendingLeaveAction = null;
            page.openedWith = null;
            if (typeof action === "function")
                action();
        }
        onRejected: {
            leaveConfirm.close();
            page.pendingLeaveAction = null;
        }
    }
}
