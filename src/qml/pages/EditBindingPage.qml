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
        bindingDraft.hostIsMoonlight && bindingDraft.hasDestination && !sessionSection.canAdvance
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
            leaveConfirm.open();
        } else if (typeof action === "function") {
            action();
        }
    }

    BindingDraft {
        id: bindingDraft
        catalogFailed: App.setup.emulateError.length > 0
    }

    LinkVocabulary { id: linkWords }
    Kit.LiveStat { id: rateFormatter; visible: false }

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
            sessionSection.refresh();
            return;
        }
        page.probedMoonlightHostId = hostId;
        sessionSection.activated();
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

    function typesEqual(a, b) {
        if (!a || !b || a.length !== b.length)
            return false;
        for (let i = 0; i < a.length; ++i) {
            if (a[i].type !== b[i].type || a[i].name !== b[i].name
                    || (a[i].description || "") !== (b[i].description || "")) {
                return false;
            }
        }
        return true;
    }

    function loadTypesForHost(hostId, kind, forceFetch) {
        if (hostId.length === 0) {
            if (page.types.length > 0)
                page.types = [];
            return;
        }
        if (kind === "moonlight") {
            const moonTypes = [
                { type: App.setup.moonlightAutoType, name: qsTr("Auto (Match controller)"), description: qsTr("PlayStation if motion-capable, otherwise Xbox.") },
                { type: 1, name: qsTr("Xbox"), description: qsTr("Broadest Windows game compatibility.") },
                { type: 2, name: qsTr("PlayStation"), description: qsTr("Carries gyro and touchpad over Moonlight.") },
                { type: 3, name: qsTr("Nintendo"), description: qsTr("Nintendo Switch Pro layout.") }
            ];
            if (!page.typesEqual(page.types, moonTypes))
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
        if (!page.typesEqual(page.types, nextTypes))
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

    function handleCapabilityQuickFix(feature, actionId) {
        if (actionId === "switchDirect") {
            page.userEditedDraft = true;
            bindingDraft.choosePath("direct");
            return;
        }
        if (actionId === "switchStandard") {
            page.userEditedDraft = true;
            bindingDraft.choosePath("standard");
            return;
        }
        if (actionId.indexOf("allowGlobal:") === 0) {
            const key = actionId.substring("allowGlobal:".length);
            if (key === "motion")
                App.controllers.setGlobalMotionEnabled(true);
            else if (key === "rumble")
                App.controllers.setGlobalRumbleEnabled(true);
            else if (key === "touchpad")
                App.controllers.setGlobalTouchpadEnabled(true);
            else if (key === "lightbar")
                App.controllers.setLightbarFollowGame(true);
            bindingDraft.sanitize();
            return;
        }
        if (actionId.indexOf("allowSlot:") === 0) {
            const slotKey = actionId.substring("allowSlot:".length);
            if (slotKey === "motion") {
                App.controllers.setMotionEnabled(page.slotId, true);
                bindingDraft.setMotion(true);
            } else if (slotKey === "rumble" || slotKey === "triggerRumble") {
                App.controllers.setRumbleEnabled(page.slotId, true);
                bindingDraft.setRumble(true);
            } else if (slotKey === "lightbar") {
                App.controllers.setLightbarEnabled(page.slotId, true);
                bindingDraft.sanitize();
            } else if (slotKey === "mic" || slotKey === "micLed") {
                App.controllers.setMicEnabled(page.slotId, true);
                bindingDraft.setMic(true);
            } else if (slotKey === "speaker" || slotKey === "hapticAudio") {
                App.controllers.setSpeakerEnabled(page.slotId, true);
                bindingDraft.setSpeaker(true);
            } else if (slotKey === "touchpad") {
                bindingDraft.setTouchpad(1);
                if (bindingDraft.hostId.length > 0)
                    App.controllers.setTouchpadMode(bindingDraft.hostId, "pad");
            }
            page.syncDraftHardwareSnapshot();
            bindingDraft.sanitize();
        }
    }

    function commitBinding() {
        if (!bindingDraft.complete || page.sessionBlocked || App.apply.applyInFlight)
            return;
        page.applyErrorMessage = "";
        page.applyPendingFromHere = true;
        applyOverlay.open();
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
        if (reasonToken === "cancelled")
            return "";
        if (reasonToken === "backendUnavailable")
            return qsTr("The host’s virtual controller driver isn’t ready. Check Satellite on the PC and try again.");
        if (reasonToken === "replugFailed")
            return qsTr("The PC couldn’t switch controller types. The previous type is still active.");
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
            applyOverlay.close();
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

            // ── Controller identity header + Controller settings link ────────
            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s4

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.BrandGlyph {
                            Layout.preferredWidth: Tokens.glyphLg
                            Layout.preferredHeight: Tokens.glyphLg
                            glyph: "pad"
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: Tokens.s1

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s3

                                Kit.StatusDot { token: page.headerDot }

                                Label {
                                    Layout.fillWidth: true
                                    text: page.detail.name || page.slotName || qsTr("Controller")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                text: page.detail.bound === true
                                      ? qsTr("%1 · Sending to %2").arg(page.controllerSub).arg(page.detail.boundLabel || "")
                                      : page.controllerSub
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }

                        Kit.OutlineButton {
                            visible: page.detail.bound === true && (page.detail.boundConnectionId || "").length > 0
                            size: Kit.DishButton.Small
                            text: qsTr("Open PC")
                            onClicked: {
                                page.requestLeave(function () {
                                    if (page.shellApi && page.detail.boundConnectionId) {
                                        page.shellApi.pushDetail(Qt.resolvedUrl("PcDetailPage.qml"),
                                                                 page.detail.boundLabel,
                                                                 { connectionId: page.detail.boundConnectionId });
                                    }
                                });
                            }
                        }

                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Controller settings ›")
                            onClicked: page.openControllerSettings()
                        }
                    }

                    Flow {
                        visible: page.liveGamepadHz > 0 || page.liveMotionHz > 0
                                 || (page.detail.batteryLevel !== undefined && page.detail.batteryLevel !== 255)
                        Layout.fillWidth: true
                        spacing: Tokens.s5

                        Kit.LiveStat {
                            visible: page.liveGamepadHz > 0
                            text: rateFormatter.rateText(page.liveGamepadHz, page.detail.usbDirect === true)
                        }
                        Kit.LiveStat {
                            visible: page.liveMotionHz > 0
                            text: qsTr("motion %1").arg(rateFormatter.rateText(page.liveMotionHz, true))
                        }
                        Kit.LiveStat {
                            visible: page.detail.batteryLevel !== undefined && page.detail.batteryLevel !== 255
                            text: page.batteryText(page.detail.batteryLevel || 0, page.detail.batteryStatus || 0)
                        }
                    }
                }
            }

            // Calm notice when an inline quick-fix queued a USB path switch in this draft
            Kit.Callout {
                Layout.fillWidth: true
                visible: page.seeded && bindingDraft.desiredPath !== page.initialPath
                tone: Kit.Callout.Info
                text: bindingDraft.desiredPath === "direct"
                      ? qsTr("Switching USB access mode to Direct when you apply.")
                      : qsTr("Switching USB access mode to Standard when you apply.")

                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: qsTr("Revert")
                    onClicked: bindingDraft.choosePath(page.initialPath)
                }
            }

            // ── 1. Destination PC ────────────────────────────────────────────
            ColumnLayout {
                visible: page.detail.bindable === true
                Layout.fillWidth: true
                spacing: Tokens.s4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.SectionHeader {
                        glyph: "satellite"
                        label: qsTr("Destination")
                        Layout.fillWidth: true
                    }

                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTr("Manage connections")
                        onClicked: page.openManageConnections()
                    }
                }

                Kit.Callout {
                    Layout.fillWidth: true
                    visible: App.connections.connectionCount === 0 && App.connections.moonlightHosts.length === 0
                    tone: Kit.Callout.Info
                    text: qsTr("No PCs saved yet. Add a Satellite or Moonlight PC to start binding.")

                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTr("Custom connection")
                        onClicked: customDialog.open()
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s3

                    Repeater {
                        model: App.connections.connectionModel
                        delegate: Kit.OptionCard {
                            id: satOpt
                            required property string connectionId
                            required property string label
                            required property string ip
                            required property bool liveLink
                            required property string dotColor
                            required property string chip
                            required property string latencyText
                            required property int maxControllers
                            required property int yourSlots
                            required property int otherSlots

                            Layout.fillWidth: true
                            dotToken: satOpt.dotColor
                            selected: bindingDraft.hostId === satOpt.connectionId
                            title: satOpt.label
                            badgeText: satOpt.chip === "driverUnavailable" ? linkWords.chipText(satOpt.chip)
                                       : satOpt.liveLink ? qsTr("Online") : qsTr("Offline")
                            badgeTone: satOpt.liveLink && satOpt.chip !== "driverUnavailable"
                                       ? Kit.CapabilityChip.Present : Kit.CapabilityChip.Warn
                            body: {
                                const cap = Math.max(1, satOpt.maxControllers);
                                const used = satOpt.yourSlots + satOpt.otherSlots;
                                const linkDetail = satOpt.latencyText.length > 0
                                                   ? satOpt.ip + " · " + satOpt.latencyText
                                                   : satOpt.ip;
                                return qsTr("Satellite · %1 · %2 of %3 slots")
                                       .arg(linkDetail).arg(used).arg(cap);
                            }
                            onClicked: {
                                page.userEditedDraft = true;
                                bindingDraft.chooseDestination(satOpt.connectionId, satOpt.label, "satellite");
                                page.loadTypesForHost(satOpt.connectionId, "satellite", false);
                            }
                        }
                    }

                    Repeater {
                        model: App.connections.moonlightHosts
                        delegate: Kit.OptionCard {
                            id: moonOpt
                            required property var modelData
                            readonly property string hostLabel:
                                moonOpt.modelData.name && moonOpt.modelData.name.length > 0
                                ? moonOpt.modelData.name : (moonOpt.modelData.address || "")
                            readonly property bool hostReady:
                                moonOpt.modelData.paired === true && moonOpt.modelData.discovered === true

                            Layout.fillWidth: true
                            dotToken: moonOpt.modelData.link === "live" ? "success"
                                    : moonOpt.hostReady ? "warning"
                                    : "muted"
                            selected: bindingDraft.hostId === moonOpt.modelData.uuid
                            title: moonOpt.hostLabel
                            badgeText: moonOpt.modelData.paired === true
                                       ? (moonOpt.modelData.discovered === true ? qsTr("Ready") : qsTr("Offline"))
                                       : qsTr("Pair needed")
                            badgeTone: moonOpt.hostReady ? Kit.CapabilityChip.Present
                                                         : Kit.CapabilityChip.Warn
                            body: qsTr("Moonlight · %1 · %2 of 4 slots")
                                  .arg(moonOpt.modelData.address || "")
                                  .arg(App.setup.hostBoundSlotCount(moonOpt.modelData.uuid))
                            onClicked: {
                                page.userEditedDraft = true;
                                bindingDraft.chooseDestination(moonOpt.modelData.uuid,
                                                               moonOpt.hostLabel,
                                                               "moonlight");
                                page.loadTypesForHost(moonOpt.modelData.uuid, "moonlight", false);
                                page.activateMoonlightHostOnce(moonOpt.modelData.uuid, false);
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

                // Inline Moonlight app picker & session controls
                WizardSessionPage {
                    id: sessionSection
                    visible: bindingDraft.hostIsMoonlight && bindingDraft.hasDestination
                    draft: bindingDraft
                    shellApi: page.shellApi
                    Layout.fillWidth: true
                }
            }

            // ── 2. Emulate as + What reaches your game (with inline quick-fixes) ──
            GridLayout {
                visible: page.detail.bindable === true && bindingDraft.hasDestination
                Layout.fillWidth: true
                columns: page.wideBindingLayout && !bindingDraft.hostIsBluetooth ? 2 : 1
                columnSpacing: Tokens.sectionGap
                rowSpacing: Tokens.sectionGap

                ColumnLayout {
                    visible: !bindingDraft.hostIsBluetooth
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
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
                            visible: !bindingDraft.hostIsMoonlight && App.setup.emulateError.length > 0
                            size: Kit.DishButton.Small
                            text: qsTr("Retry")
                            onClicked: App.setup.refreshEmulateForHost(bindingDraft.hostId, true)
                        }
                    }

                    Kit.DishProgressBar {
                        visible: !bindingDraft.hostIsMoonlight && App.setup.emulateLoading
                        indeterminate: true
                        Layout.fillWidth: true
                    }

                    Kit.Callout {
                        Layout.fillWidth: true
                        visible: !bindingDraft.hostIsMoonlight && App.setup.emulateError.length > 0
                        tone: Kit.Callout.Warning
                        text: App.setup.emulateError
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
                                onClicked: {
                                    page.userEditedDraft = true;
                                    bindingDraft.chooseType(typeOpt.modelData.type,
                                                            typeOpt.modelData.name);
                                }
                            }
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: !page.wideBindingLayout || bindingDraft.hostIsBluetooth
                    Layout.minimumWidth: page.wideBindingLayout && !bindingDraft.hostIsBluetooth
                                         ? Math.round(280 * Tokens.textScale) : 0
                    Layout.preferredWidth: page.wideBindingLayout && !bindingDraft.hostIsBluetooth
                                           ? Math.round(330 * Tokens.textScale) : -1
                    Layout.alignment: Qt.AlignTop
                    spacing: Tokens.s4

                    Kit.SectionHeader { label: qsTr("What reaches your game") }

                    Kit.Card {
                        Layout.fillWidth: true
                        contentItem: Kit.CapabilityTable {
                            rows: bindingDraft.annotate(page.canonicalRows, true, true)
                            onActionTriggered: function (feature, actionId) {
                                page.handleCapabilityQuickFix(feature, actionId);
                            }
                        }
                    }
                }
            }
        }
    }

    // ── Pinned Draft Footer (Unbind · Discard · Bind / Apply) ────────────────
    footer: Item {
        visible: page.detail.exists === true && page.detail.bindable === true
        implicitHeight: visible ? footerColumn.implicitHeight : 0

        ColumnLayout {
            id: footerColumn
            anchors.fill: parent
            spacing: Tokens.s0

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.outlineSubtle
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Tokens.pagePadding
                Layout.rightMargin: Tokens.pagePadding
                Layout.topMargin: Tokens.s4
                Layout.bottomMargin: Tokens.s4
                spacing: Tokens.s4

                Kit.DishButton {
                    visible: page.detail.bound === true
                    variant: Kit.DishButton.Destructive
                    text: qsTr("Unbind")
                    enabled: !App.apply.applyInFlight
                    onClicked: {
                        if (page.detail.streaming === true)
                            unbindConfirm.open();
                        else
                            page.performUnbind(true);
                    }
                }

                Kit.OutlineButton {
                    visible: page.dirty && page.userEditedDraft
                    text: qsTr("Discard")
                    enabled: !App.apply.applyInFlight
                    onClicked: page.discardDraft()
                }

                Item { Layout.fillWidth: true }

                Kit.KitButton {
                    text: page.detail.bound === true ? qsTr("Apply") : qsTr("Bind")
                    enabled: (page.detail.bound === true
                              ? (page.dirty || !!page.detail.bindingFailure) : bindingDraft.complete)
                             && !page.sessionBlocked
                             && !App.apply.applyInFlight
                    onClicked: page.commitBinding()
                }
            }
        }
    }

    Kit.ApplyOverlay {
        id: applyOverlay
        cancellable: App.apply.applyCancellable
        steps: [
            { label: qsTr("Controller connection"), meta: bindingDraft.desiredPath, state: App.apply.applyConnectionState },
            { label: qsTr("Destination PC"), meta: bindingDraft.hostName, state: App.apply.applyDestinationState }
        ]
        slowHint: App.apply.applyElapsedMs >= 4000
                  ? qsTr("Still waiting for the kernel to hand over the controller…")
                  : ""
        onCancelRequested: App.apply.cancelApply()
    }

    Kit.ConfirmDialog {
        id: unbindConfirm
        eyebrow: qsTr("Unbind")
        heading: qsTr("Unbind %1?").arg(page.detail.name || "")
        bodyText: qsTr("Streaming from this controller to %1 will stop immediately.")
                  .arg(page.detail.boundLabel || qsTr("its PC"))
        acceptText: qsTr("Unbind")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            unbindConfirm.close();
            page.performUnbind(false);
        }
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
            page.discardDraft();
            if (typeof action === "function")
                action();
        }
        onRejected: {
            leaveConfirm.close();
            page.pendingLeaveAction = null;
        }
    }

    function batteryText(level, status) {
        if (status === 4)
            return qsTr("Battery: wired");
        if (status === 3)
            return qsTr("Battery: full");
        if (status === 2)
            return qsTr("Battery: %1%, charging").arg(level);
        return qsTr("Battery: %1%").arg(level);
    }

    CustomConnectionDialog { id: customDialog }
}
