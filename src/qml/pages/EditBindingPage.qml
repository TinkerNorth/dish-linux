// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Dedicated Binding Editor (D-88, N-14):
// Strictly Draft + Bind / Apply / Unbind with unsaved-changes leave guard.
// Zero immediate-apply hardware toggles — those live exclusively on ControllerPage.qml.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page

    // Set by the pusher before load. Updated in place across twin swaps.
    property string slotId: ""
    property string slotName: ""
    // Optional pre-targeted destination (e.g. from PcDetailPage "+ Bind a controller").
    property string seedHostId: ""

    property var detail: ({ exists: false })
    property int liveGamepadHz: 0
    property int liveMotionHz: 0

    property bool seeded: false
    property bool userEditedDraft: false
    property string initialPath: "standard"
    property string initialHostId: ""
    property int initialType: -1
    property var types: []
    // Per-open-session guards: model update signals must never re-trigger
    // Moonlight probes/applist calls or Satellite catalog fetches for the same host.
    property string probedMoonlightHostId: ""
    property string fetchedCatalogHostId: ""

    property bool applyPendingFromHere: false
    property string applyErrorMessage: ""
    property var pendingLeaveAction: null

    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null
    readonly property bool wideBindingLayout: page.availableWidth >= Math.round(720 * Tokens.textScale)

    readonly property string headerTitle: page.detail.exists
                                        ? (page.detail.bound === true
                                           ? qsTr("Edit binding")
                                           : qsTr("Add a binding"))
                                        : (page.slotName.length > 0 ? page.slotName : qsTr("Binding"))
    readonly property string controllerSub: {
        if (!page.detail.exists)
            return qsTr("Controller disconnected");
        let parts = [page.detail.bluetooth ? qsTr("Bluetooth") : qsTr("USB")];
        parts.push(page.detail.usbDirect ? qsTr("Direct") : qsTr("Standard"));
        if (page.detail.verifiedModel)
            parts.push(qsTr("Verified model"));
        return parts.join(" · ");
    }
    readonly property string headerDot: !page.detail.exists ? "muted"
                                        : page.detail.bound ? (page.detail.streaming ? "success" : "warning")
                                        : "primary"

    readonly property bool hasRememberedType:
        bindingDraft.hostId.length > 0 && page.slotId.length > 0
        && App.setup.hasRememberedTypeForHost(bindingDraft.hostId, page.slotId)
    readonly property int selectedHostCapacity:
        bindingDraft.hostId.length > 0 ? App.setup.hostSlotCapacityFor(bindingDraft.hostId) : 4
    readonly property string displacedName:
        bindingDraft.hostId.length > 0 && bindingDraft.hostId !== (page.detail.boundConnectionId || "")
        ? App.setup.displacedSlotName(bindingDraft.hostId) : ""
    readonly property bool sessionBlocked:
        bindingDraft.hostIsMoonlight && bindingDraft.hasDestination && !destSection.sessionCanAdvance
    readonly property var canonicalRows:
        bindingDraft.revision >= 0 ? bindingDraft.canonicalCapabilityRows() : []

    readonly property bool dirty:
        page.detail.exists === true
        && page.detail.bindable === true
        && page.seeded
        && (bindingDraft.desiredPath !== page.initialPath
            || bindingDraft.hostId !== page.initialHostId
            || (!bindingDraft.hostIsBluetooth && bindingDraft.hostId.length > 0
                && bindingDraft.type !== page.initialType))

    // Only guard navigation when the user explicitly edited the draft (N-14),
    // so an untouched page opened with a smart default or seedHostId leaves cleanly.
    readonly property bool blocksLeave:
        page.userEditedDraft && page.dirty && !App.apply.applyInFlight

    title: page.headerTitle

    function requestLeave(action) {
        if (page.blocksLeave) {
            page.pendingLeaveAction = action;
            editDialogs.openLeaveConfirm();
        } else if (typeof action === "function") {
            action();
        }
    }

    BindingDraft {
        id: bindingDraft
        catalogFailed: App.setup.emulateError.length > 0
    }

    function syncDraftHardwareSnapshot() {
        if (!page.detail.exists)
            return;
        bindingDraft.motionOn = App.controllers.motionEnabledFor(page.slotId);
        bindingDraft.rumbleOn = App.controllers.rumbleEnabledFor(page.slotId);
        bindingDraft.micOn = App.controllers.micEnabledFor(page.slotId);
        bindingDraft.speakerOn = App.controllers.speakerEnabledFor(page.slotId);
        bindingDraft.steamTrackpads = App.controllers.steamTrackpadsFor(page.slotId);
    }

    function refreshLiveRates() {
        if (!page.detail.exists)
            return;
        const nextDetail = App.controllers.slotDetail(page.slotId);
        if (!nextDetail.exists)
            return;
        page.liveGamepadHz = nextDetail.gamepadHz || 0;
        page.liveMotionHz = nextDetail.motionHz || 0;
    }

    function refresh() {
        const nextDetail = App.controllers.slotDetail(page.slotId);
        page.detail = nextDetail;
        if (!nextDetail.exists)
            return;

        page.liveGamepadHz = nextDetail.gamepadHz || 0;
        page.liveMotionHz = nextDetail.motionHz || 0;

        if (nextDetail.slotId && nextDetail.slotId !== page.slotId) {
            page.slotId = nextDetail.slotId;
            bindingDraft.slotId = nextDetail.slotId;
        }

        page.syncDraftHardwareSnapshot();
        bindingDraft.padClaimable = nextDetail.pathSupported === true && !nextDetail.bluetooth;
        bindingDraft.padName = nextDetail.name || "";

        const moonHost = App.setup.moonlightBoundHost(page.slotId);
        const currentBoundId = moonHost.length > 0 ? moonHost : (nextDetail.boundConnectionId || "");
        const currentStartPath = nextDetail.desiredPath || "standard";
        const modelBindingMoved = currentBoundId !== page.initialHostId
                                  || currentStartPath !== page.initialPath;

        if (!page.seeded || (!page.dirty && !page.userEditedDraft && modelBindingMoved))
            page.seedDraftFromModel();
        else
            bindingDraft.sanitize();
    }

    function activateMoonlightHostOnce(hostId, force) {
        if (hostId.length === 0)
            return;
        if (!force && page.probedMoonlightHostId === hostId) {
            destSection.refreshSession();
            return;
        }
        page.probedMoonlightHostId = hostId;
        destSection.activateSession();
    }

    function seedDraftFromModel() {
        if (!page.detail.exists)
            return;
        page.seeded = true;
        const startPath = page.detail.desiredPath || "standard";
        bindingDraft.chooseInput(page.slotId,
                                 page.detail.name || "",
                                 startPath,
                                 page.detail.pathSupported === true && !page.detail.bluetooth);
        page.syncDraftHardwareSnapshot();

        const moonHost = App.setup.moonlightBoundHost(page.slotId);
        const boundId = moonHost.length > 0 ? moonHost : (page.detail.boundConnectionId || "");
        page.initialPath = startPath;
        page.initialHostId = boundId;

        if (page.seedHostId.length > 0 && page.seedHostId !== boundId) {
            const seedDet = App.connections.connectionDetail(page.seedHostId);
            if (seedDet.exists === true) {
                const seedKind = seedDet.kind === "moonlight" ? "moonlight" : "satellite";
                bindingDraft.chooseDestination(page.seedHostId, seedDet.label || page.seedHostId, seedKind);
                page.loadTypesForHost(page.seedHostId, seedKind, false);
                page.initialType = -1;
                if (seedKind === "moonlight")
                    page.activateMoonlightHostOnce(page.seedHostId, false);
                page.userEditedDraft = false;
                return;
            }
        }

        if (boundId.length > 0) {
            const det = App.connections.connectionDetail(boundId);
            const kind = det.kind === "moonlight" ? "moonlight" : "satellite";
            bindingDraft.chooseDestination(boundId, det.label || page.detail.boundLabel || boundId, kind);
            page.loadTypesForHost(boundId, kind, false);
            page.initialType = bindingDraft.type;
            if (kind === "moonlight")
                page.activateMoonlightHostOnce(boundId, false);
        } else {
            const smart = App.setup.smartBindingDefault(page.slotId);
            page.initialType = -1;
            if (smart.hasSelection === true && smart.hostId && smart.hostId.length > 0) {
                const smartDet = App.connections.connectionDetail(smart.hostId);
                const smartLabel = smartDet.label || smart.hostId;
                bindingDraft.chooseDestination(smart.hostId, smartLabel, smart.hostKind);
                page.loadTypesForHost(smart.hostId, smart.hostKind, false);
                if (smart.hostKind === "moonlight")
                    page.activateMoonlightHostOnce(smart.hostId, false);
            } else {
                bindingDraft.hostId = "";
                bindingDraft.hostName = "";
                bindingDraft.hostKind = "satellite";
                bindingDraft.type = -1;
                bindingDraft.typeName = "";
                page.types = [];
                bindingDraft.sanitize();
            }
        }
        page.userEditedDraft = false;
    }

    function loadTypesForHost(hostId, kind, forceFetch) {
        if (hostId.length === 0) {
            if (page.types.length > 0)
                page.types = [];
            return;
        }
        if (kind === "moonlight") {
            const moonTypes = emulateSection.moonlightTypeList();
            if (!emulateSection.typesEqual(page.types, moonTypes))
                page.types = moonTypes;
            const currentMoonType = App.setup.moonlightBindingType(hostId, page.slotId);
            bindingDraft.chooseType(currentMoonType, page.typeNameFor(currentMoonType));
            return;
        }
        if (forceFetch || page.fetchedCatalogHostId !== hostId) {
            page.fetchedCatalogHostId = hostId;
            App.setup.refreshEmulateForHost(hostId, forceFetch === true);
        }
        page.reloadSatelliteTypes(hostId);
    }

    function reloadSatelliteTypes(hostId) {
        if (hostId.length === 0 || bindingDraft.hostIsMoonlight)
            return;
        const nextTypes = App.setup.emulateTypesForHost(hostId);
        if (!emulateSection.typesEqual(page.types, nextTypes))
            page.types = nextTypes;
        if (page.userEditedDraft && bindingDraft.type >= 0) {
            const existingName = page.typeNameFor(bindingDraft.type);
            if (existingName.length > 0) {
                bindingDraft.typeName = existingName;
                bindingDraft.sanitize();
                return;
            }
        }
        let picked = App.setup.emulateCurrentTypeForHost(hostId, page.slotId);
        if (picked < 0 && page.types.length > 0)
            picked = page.types[0].type;
        if (picked >= 0) {
            bindingDraft.chooseType(picked, page.typeNameFor(picked));
            if (page.detail.bound === true && hostId === page.initialHostId
                    && page.initialType < 0) {
                page.initialType = picked;
            }
        } else {
            bindingDraft.sanitize();
        }
    }

    function typeNameFor(wireType) {
        for (let i = 0; i < page.types.length; ++i) {
            if (page.types[i].type === wireType)
                return page.types[i].name;
        }
        return "";
    }

    function commitBinding() {
        if (!bindingDraft.complete || page.sessionBlocked || App.apply.applyInFlight)
            return;
        page.applyErrorMessage = "";
        page.applyPendingFromHere = true;
        editDialogs.openApply();
        App.apply.applyBinding(page.slotId,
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
        return editDialogs.failureMessage(reasonToken);
    }

    function performUnbind(allowUndo) {
        const wasHostId = App.setup.moonlightBoundHost(page.slotId) || (page.detail.boundConnectionId || "");
        const wasHostLabel = page.detail.boundLabel || wasHostId;
        const snap = {
            slotId: page.slotId,
            hostId: wasHostId,
            type: bindingDraft.type >= 0 ? bindingDraft.type : page.initialType,
            desiredPath: page.detail.desiredPath || "standard",
            motionOn: bindingDraft.motionOn,
            rumbleOn: bindingDraft.rumbleOn,
            touchpadMode: bindingDraft.touchpadModeToApply(),
            micOn: bindingDraft.micOn,
            speakerOn: bindingDraft.speakerOn
        };
        App.controllers.unbindSlot(page.slotId);
        page.seedHostId = "";
        page.seeded = false;
        page.userEditedDraft = false;
        page.applyErrorMessage = "";
        page.refresh();
        if (page.shellApi) {
            if (allowUndo && snap.hostId.length > 0) {
                page.shellApi.toast(qsTr("Unbound from %1").arg(wasHostLabel),
                                    "success",
                                    qsTr("Undo"),
                                    function () {
                                        App.apply.applyBinding(snap.slotId,
                                                         snap.hostId,
                                                         snap.type,
                                                         snap.desiredPath,
                                                         snap.motionOn,
                                                         snap.rumbleOn,
                                                         snap.touchpadMode,
                                                         snap.micOn,
                                                         snap.speakerOn);
                                    });
            } else {
                page.shellApi.toast(qsTr("Binding removed"), "success");
            }
        }
    }

    function discardDraft() {
        page.applyErrorMessage = "";
        page.seedHostId = "";
        page.seeded = false;
        page.userEditedDraft = false;
        page.refresh();
    }

    function openControllerSettings() {
        page.requestLeave(function () {
            if (page.shellApi) {
                page.shellApi.pushDetail(Qt.resolvedUrl("ControllerPage.qml"),
                                         page.detail.name || page.slotName || qsTr("Controller"),
                                         { slotId: page.slotId,
                                           slotName: page.detail.name || page.slotName });
            }
        });
    }

    function openManageConnections() {
        page.requestLeave(function () {
            if (page.shellApi)
                page.shellApi.selectDestination(2);
        });
    }

    Component.onCompleted: page.refresh()
    StackView.onActivated: {
        page.syncDraftHardwareSnapshot();
        bindingDraft.sanitize();
    }

    Connections { target: App; function onStateChanged() { page.refresh(); } }
    Connections {
        target: App.controllers
        function onSlotRatesChanged() { page.refreshLiveRates(); }
        function onGlobalFeaturesChanged() { bindingDraft.sanitize(); }
        function onLightbarChanged() { bindingDraft.sanitize(); }
    }
    Connections { target: App.setup; function onEmulateStateChanged() { if (!bindingDraft.hostIsMoonlight && bindingDraft.hostId.length > 0) page.reloadSatelliteTypes(bindingDraft.hostId); } }
    Connections { target: App.connections; function onMoonlightChanged() { page.refresh(); if (bindingDraft.hostIsMoonlight) bindingDraft.revision += 1; } }
    Connections {
        target: App.apply
        function onApplyFinished(ok, reasonToken, directFellBack) {
            if (!page.applyPendingFromHere)
                return;
            page.applyPendingFromHere = false;
            editDialogs.closeApply();
            if (ok) {
                page.applyErrorMessage = "";
                page.seedHostId = "";
                page.userEditedDraft = false;
                page.seeded = false;
                page.refresh();
                if (page.shellApi) {
                    page.shellApi.toast(directFellBack
                                        ? qsTr("Binding applied (using Standard USB mode)")
                                        : qsTr("Binding applied"),
                                        "success");
                }
            } else {
                page.applyErrorMessage = page.failureMessage(reasonToken);
            }
        }
    }

    ColumnLayout {
        width: Math.min(parent ? parent.width : 0, Tokens.contentMaxReading)
        spacing: Tokens.sectionGap

        // Gone-object resilience when unplugged
        Kit.EmptyState {
            visible: !page.detail.exists
            Layout.fillWidth: true
            glyph: "dish-off"
            title: qsTr("Controller disconnected")
            body: qsTr("This controller was unplugged or turned off.")
            actionText: qsTr("Back")
            showAction: true
            onActionRequested: if (page.shellView) page.shellView.pop()
        }

        ColumnLayout {
            visible: page.detail.exists === true
            Layout.fillWidth: true
            spacing: Tokens.sectionGap

            // Persistent apply failure banner with Try again
            Kit.ErrorBanner {
                Layout.fillWidth: true
                text: page.applyErrorMessage || (page.detail.bindingFailure && !page.dirty
                      ? page.failureMessage(page.detail.bindingFailure) : "")
                retryText: qsTr("Try again")
                showRetry: true
                onRetryRequested: page.commitBinding()
            }

            EditBindingDestinationSection {
                id: destSection
                Layout.fillWidth: true
                detail: page.detail
                slotName: page.slotName
                headerDot: page.headerDot
                controllerSub: page.controllerSub
                liveGamepadHz: page.liveGamepadHz
                liveMotionHz: page.liveMotionHz
                seeded: page.seeded
                initialPath: page.initialPath
                draft: bindingDraft
                displacedName: page.displacedName
                selectedHostCapacity: page.selectedHostCapacity
                shellApi: page.shellApi
                onOpenPcRequested: {
                    page.requestLeave(function () {
                        if (page.shellApi && page.detail.boundConnectionId) {
                            page.shellApi.pushDetail(Qt.resolvedUrl("PcDetailPage.qml"),
                                                     page.detail.boundLabel,
                                                     { connectionId: page.detail.boundConnectionId });
                        }
                    });
                }
                onOpenControllerSettingsRequested: page.openControllerSettings()
                onRevertPathRequested: bindingDraft.choosePath(page.initialPath)
                onManageConnectionsRequested: page.openManageConnections()
                onCustomConnectionRequested: editDialogs.openCustomDialog()
                onSatelliteChosen: function (connectionId, label) {
                    page.userEditedDraft = true;
                    bindingDraft.chooseDestination(connectionId, label, "satellite");
                    page.loadTypesForHost(connectionId, "satellite", false);
                }
                onMoonlightChosen: function (uuid, hostLabel) {
                    page.userEditedDraft = true;
                    bindingDraft.chooseDestination(uuid, hostLabel, "moonlight");
                    page.loadTypesForHost(uuid, "moonlight", false);
                    page.activateMoonlightHostOnce(uuid, false);
                }
            }

            EditBindingEmulateSection {
                id: emulateSection
                Layout.fillWidth: true
                slotId: page.slotId
                bindable: page.detail.bindable === true
                wideBindingLayout: page.wideBindingLayout
                draft: bindingDraft
                hasRememberedType: page.hasRememberedType
                types: page.types
                canonicalRows: page.canonicalRows
                onTypeSelected: function (typeId, typeName) {
                    page.userEditedDraft = true;
                    bindingDraft.chooseType(typeId, typeName);
                }
                onDraftPathQuickFixed: function (desiredPath) {
                    page.userEditedDraft = true;
                    bindingDraft.choosePath(desiredPath);
                }
                onHardwareSnapshotDirty: page.syncDraftHardwareSnapshot()
            }
        }
    }

    // ── Pinned Draft Footer (Unbind · Discard · Bind / Apply) ────────────────
    footer: EditBindingFooter {
        visibleFooter: page.detail.exists === true && page.detail.bindable === true
        isBound: page.detail.bound === true
        isStreaming: page.detail.streaming === true
        dirty: page.dirty
        userEditedDraft: page.userEditedDraft
        hasBindingFailure: !!page.detail.bindingFailure
        draftComplete: bindingDraft.complete
        sessionBlocked: page.sessionBlocked
        onUnbindClicked: {
            if (page.detail.streaming === true)
                editDialogs.openUnbindConfirm();
            else
                page.performUnbind(true);
        }
        onDiscardClicked: page.discardDraft()
        onCommitClicked: page.commitBinding()
    }

    EditBindingDialogs {
        id: editDialogs
        desiredPath: bindingDraft.desiredPath
        hostName: bindingDraft.hostName
        detailName: page.detail.name || ""
        detailBoundLabel: page.detail.boundLabel || ""
        onUnbindConfirmed: page.performUnbind(false)
        onLeaveDiscardAccepted: {
            const action = page.pendingLeaveAction;
            page.pendingLeaveAction = null;
            page.discardDraft();
            if (typeof action === "function")
                action();
        }
        onLeaveDiscardRejected: page.pendingLeaveAction = null
    }
}
