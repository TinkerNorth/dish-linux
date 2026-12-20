// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Unified Controller & Binding screen (D-82, D-70, M-2, N-14):
// combines Connection path (Standard | Direct), Destination PC (Satellite +
// Moonlight + inline session controls), Emulate as, live 12-feature
// CapabilityTable preview, immediate hardware switches (THIS CONTROLLER), tuning
// links, pinned Draft/Apply/Unbind footer, and Twin-Identity Preservation.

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

    property var detail: ({ exists: false })
    property int liveGamepadHz: 0
    property int liveMotionHz: 0
    property bool motionOn: true
    property bool rumbleOn: true
    property bool micOn: false
    property bool speakerOn: true
    property string steamTrackpads: "none"
    property string trackpadPick: "pad"
    property var trackpadChoices: []
    property string hostTouchpadMode: "pad"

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
    readonly property bool compactRows: page.availableWidth < Tokens.windowMedium
                                        || Tokens.textScale >= 1.5
    readonly property bool wideBindingLayout: page.availableWidth >= Math.round(720 * Tokens.textScale)

    readonly property string headerTitle: page.detail.exists
                                        ? page.detail.name
                                        : (page.slotName.length > 0 ? page.slotName : qsTr("Controller"))
    readonly property string headerSub: {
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
        && App.hasRememberedTypeForHost(bindingDraft.hostId, page.slotId)
    readonly property int selectedHostCapacity:
        bindingDraft.hostId.length > 0 ? App.hostSlotCapacityFor(bindingDraft.hostId) : 4
    readonly property string displacedName:
        bindingDraft.hostId.length > 0 && bindingDraft.hostId !== (page.detail.boundConnectionId || "")
        ? App.displacedSlotName(bindingDraft.hostId) : ""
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

    // Unbound controllers with a smart pre-selection let the user tap Back
    // freely without a confirmation prompt unless they explicitly edited the
    // draft; bound edits always guard unsaved changes (N-14).
    readonly property bool blocksLeave:
        (page.detail.bound === true ? page.dirty : (page.userEditedDraft && page.dirty))
        && !App.applyInFlight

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
        catalogFailed: App.emulateError.length > 0
    }

    LinkVocabulary { id: linkWords }
    Kit.LiveStat { id: rateFormatter; visible: false }

    function refreshHardwareSwitches() {
        if (!page.detail.exists)
            return;
        page.motionOn = App.motionEnabledFor(page.slotId);
        page.rumbleOn = App.rumbleEnabledFor(page.slotId);
        page.micOn = App.micEnabledFor(page.slotId);
        page.speakerOn = App.speakerEnabledFor(page.slotId);
        page.steamTrackpads = App.steamTrackpadsFor(page.slotId);
        page.trackpadPick = App.trackpadPickFor(page.slotId);
        page.trackpadChoices = App.trackpadPickChoicesFor(page.slotId);
        page.hostTouchpadMode = page.detail.boundConnectionId
                                ? App.touchpadModeFor(page.detail.boundConnectionId)
                                : "pad";

        bindingDraft.motionOn = page.motionOn;
        bindingDraft.rumbleOn = page.rumbleOn;
        bindingDraft.micOn = page.micOn;
        bindingDraft.speakerOn = page.speakerOn;
        bindingDraft.steamTrackpads = page.steamTrackpads;
    }

    function refreshLiveRates() {
        if (!page.detail.exists)
            return;
        const nextDetail = App.slotDetail(page.slotId);
        if (!nextDetail.exists)
            return;
        page.liveGamepadHz = nextDetail.gamepadHz || 0;
        page.liveMotionHz = nextDetail.motionHz || 0;
    }

    function refresh() {
        const nextDetail = App.slotDetail(page.slotId);
        page.detail = nextDetail;
        if (!nextDetail.exists)
            return;

        page.liveGamepadHz = nextDetail.gamepadHz || 0;
        page.liveMotionHz = nextDetail.motionHz || 0;

        if (nextDetail.slotId && nextDetail.slotId !== page.slotId) {
            page.slotId = nextDetail.slotId;
            bindingDraft.slotId = nextDetail.slotId;
        }

        page.refreshHardwareSwitches();
        bindingDraft.padClaimable = nextDetail.pathSupported === true && !nextDetail.bluetooth;
        bindingDraft.padName = nextDetail.name || "";

        const moonHost = App.moonlightBoundHost(page.slotId);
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
        bindingDraft.motionOn = page.motionOn;
        bindingDraft.rumbleOn = page.rumbleOn;
        bindingDraft.micOn = page.micOn;
        bindingDraft.speakerOn = page.speakerOn;
        bindingDraft.steamTrackpads = page.steamTrackpads;

        const moonHost = App.moonlightBoundHost(page.slotId);
        const boundId = moonHost.length > 0 ? moonHost : (page.detail.boundConnectionId || "");
        if (boundId.length > 0) {
            const det = App.connectionDetail(boundId);
            const kind = det.kind === "moonlight" ? "moonlight" : "satellite";
            bindingDraft.chooseDestination(boundId, det.label || page.detail.boundLabel || boundId, kind);
            page.loadTypesForHost(boundId, kind, false);
            page.initialPath = startPath;
            page.initialHostId = boundId;
            page.initialType = bindingDraft.type;
            if (kind === "moonlight")
                page.activateMoonlightHostOnce(boundId, false);
        } else {
            const smart = App.smartBindingDefault(page.slotId);
            page.initialPath = startPath;
            page.initialHostId = "";
            page.initialType = -1;
            if (smart.hasSelection === true && smart.hostId && smart.hostId.length > 0) {
                const smartDet = App.connectionDetail(smart.hostId);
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
                { type: App.moonlightAutoType, name: qsTr("Auto (Match controller)"), description: qsTr("PlayStation if motion-capable, otherwise Xbox.") },
                { type: 1, name: qsTr("Xbox"), description: qsTr("Broadest Windows game compatibility.") },
                { type: 2, name: qsTr("PlayStation"), description: qsTr("Carries gyro and touchpad over Moonlight.") },
                { type: 3, name: qsTr("Nintendo"), description: qsTr("Nintendo Switch Pro layout.") }
            ];
            if (!page.typesEqual(page.types, moonTypes))
                page.types = moonTypes;
            const currentMoonType = App.moonlightBindingType(hostId, page.slotId);
            bindingDraft.chooseType(currentMoonType, page.typeNameFor(currentMoonType));
            return;
        }
        if (forceFetch || page.fetchedCatalogHostId !== hostId) {
            page.fetchedCatalogHostId = hostId;
            App.refreshEmulateForHost(hostId, forceFetch === true);
        }
        page.reloadSatelliteTypes(hostId);
    }

    function reloadSatelliteTypes(hostId) {
        if (hostId.length === 0 || bindingDraft.hostIsMoonlight)
            return;
        const nextTypes = App.emulateTypesForHost(hostId);
        if (!page.typesEqual(page.types, nextTypes))
            page.types = nextTypes;
        let picked = App.emulateCurrentTypeForHost(hostId, page.slotId);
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
        if (!bindingDraft.complete || page.sessionBlocked || App.applyInFlight)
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
        if (reasonToken === "cancelled")
            return "";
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

    function performUnbind(allowUndo) {
        const wasHostId = App.moonlightBoundHost(page.slotId) || (page.detail.boundConnectionId || "");
        const wasHostLabel = page.detail.boundLabel || wasHostId;
        const snap = {
            slotId: page.slotId,
            hostId: wasHostId,
            type: bindingDraft.type >= 0 ? bindingDraft.type : page.initialType,
            desiredPath: page.detail.desiredPath || "standard",
            motionOn: page.motionOn,
            rumbleOn: page.rumbleOn,
            touchpadMode: bindingDraft.touchpadModeToApply(),
            micOn: page.micOn,
            speakerOn: page.speakerOn
        };
        App.unbindSlot(page.slotId);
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
                                        App.applyBinding(snap.slotId,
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
        page.seeded = false;
        page.userEditedDraft = false;
        page.refresh();
    }

    function openManageConnections() {
        page.requestLeave(function () {
            if (page.shellApi)
                page.shellApi.selectDestination(2);
        });
    }

    function openSettingsForwarded() {
        page.requestLeave(function () {
            if (page.shellApi)
                page.shellApi.selectDestination(3);
        });
    }

    Component.onCompleted: page.refresh()
    StackView.onActivated: page.refreshHardwareSwitches()

    Connections {
        target: App
        function onStateChanged() {
            page.refresh();
            if (page.visible && App.pairingActive && !pairDialog.visible) {
                const name = App.pairingServerName;
                const id = App.pairingServerId;
                App.clearPairingTarget();
                pairDialog.openFor(id, name);
            }
        }
        function onSlotRatesChanged() { page.refreshLiveRates(); }
        function onGlobalFeaturesChanged() { bindingDraft.sanitize(); }
        function onEmulateStateChanged() {
            if (!bindingDraft.hostIsMoonlight && bindingDraft.hostId.length > 0)
                page.reloadSatelliteTypes(bindingDraft.hostId);
        }
        function onMoonlightChanged() {
            page.refresh();
            if (bindingDraft.hostIsMoonlight)
                bindingDraft.revision += 1;
        }
        function onApplyFinished(ok, reasonToken, directFellBack) {
            if (!page.applyPendingFromHere)
                return;
            page.applyPendingFromHere = false;
            applyOverlay.close();
            if (ok) {
                page.applyErrorMessage = "";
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
                text: page.applyErrorMessage
                retryText: qsTr("Try again")
                showRetry: true
                onRetryRequested: page.commitBinding()
            }

            // ── Hero Controller Summary ─────────────────────────────────────
            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s4

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.StatusDot { token: page.headerDot }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: page.detail.bound
                                      ? qsTr("Sending to %1").arg(page.detail.boundLabel)
                                      : qsTr("Ready to bind")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }
                            Label {
                                Layout.fillWidth: true
                                text: page.detail.bound && page.detail.emulateName
                                      ? qsTr("Emulate as %1").arg(page.detail.emulateName)
                                      : page.headerSub
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }

                        Kit.CapabilityChip {
                            visible: page.detail.verifiedModel === true
                            text: qsTr("Verified model")
                            tone: Kit.CapabilityChip.Present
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
                    }

                    Flow {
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
                            visible: (page.detail.batteryLevel !== undefined && page.detail.batteryLevel !== 255)
                            text: page.batteryText(page.detail.batteryLevel || 0, page.detail.batteryStatus || 0)
                        }
                    }
                }
            }

            // ── 1. USB access mode (inline at top, drafted live) ────────────
            ColumnLayout {
                visible: page.detail.pathSupported === true && page.detail.bluetooth !== true
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { glyph: "pad"; label: qsTr("Input path") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s4

                        GridLayout {
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s6
                            rowSpacing: Tokens.s3

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s1

                                Flow {
                                    Layout.fillWidth: true
                                    spacing: Tokens.s3

                                    Label {
                                        text: qsTr("USB access mode")
                                        color: Theme.onSurface
                                        font.pixelSize: Tokens.textBase
                                        font.weight: Font.DemiBold
                                    }

                                    Kit.CapabilityChip {
                                        visible: page.detail.verifiedModel !== true
                                                 && (page.detail.bindable === true
                                                     ? bindingDraft.desiredPath === "direct"
                                                     : page.detail.usbDirect === true)
                                        text: qsTr("Layout guessed")
                                        tone: Kit.CapabilityChip.Warn
                                    }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Direct uses raw HID over USB for native polling, touchpad, gyro, and adaptive features. Standard uses SDL.")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Kit.SegmentedControl {
                                options: [qsTr("Standard"), qsTr("Direct")]
                                value: (page.detail.bindable ? bindingDraft.desiredPath : page.detail.desiredPath) === "direct"
                                       ? qsTr("Direct") : qsTr("Standard")
                                onPicked: function (option) {
                                    const pickedToken = option === qsTr("Direct") ? "direct" : "standard";
                                    if (page.detail.bindable === true) {
                                        page.userEditedDraft = true;
                                        bindingDraft.choosePath(pickedToken);
                                    } else {
                                        App.setSlotPath(page.slotId, pickedToken);
                                    }
                                }
                            }
                        }

                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: page.detail.directFailure && page.detail.directFailure.length > 0
                            tone: Kit.Callout.Warning
                            text: page.directFailureMessage(page.detail.directFailure || "")
                        }
                    }
                }
            }

            // ── 2. Sends to (Destination PC) ─────────────────────────────────
            ColumnLayout {
                visible: page.detail.bindable === true
                Layout.fillWidth: true
                spacing: Tokens.s4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.SectionHeader {
                        glyph: "satellite"
                        label: qsTr("Sends to")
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
                    visible: App.connectionCount === 0 && App.moonlightHosts.length === 0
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
                        model: App.connectionModel
                        delegate: Kit.OptionCard {
                            id: satOpt
                            required property string connectionId
                            required property string label
                            required property string ip
                            required property bool liveLink
                            required property string dotColor
                            required property string latencyText
                            required property int maxControllers
                            required property int yourSlots
                            required property int otherSlots

                            Layout.fillWidth: true
                            dotToken: satOpt.dotColor
                            selected: bindingDraft.hostId === satOpt.connectionId
                            title: satOpt.label
                            badgeText: satOpt.liveLink ? qsTr("Online") : qsTr("Offline")
                            badgeTone: satOpt.liveLink ? Kit.CapabilityChip.Present
                                                       : Kit.CapabilityChip.Warn
                            body: {
                                const cap = Math.max(1, satOpt.maxControllers);
                                const used = Math.max(satOpt.yourSlots + satOpt.otherSlots,
                                                      App.hostBoundSlotCount(satOpt.connectionId));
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
                        model: App.moonlightHosts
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
                                  .arg(App.hostBoundSlotCount(moonOpt.modelData.uuid))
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

                // Inline Moonlight app picker & session controls (D-82 §1.3)
                WizardSessionPage {
                    id: sessionSection
                    visible: bindingDraft.hostIsMoonlight && bindingDraft.hasDestination
                    draft: bindingDraft
                    shellApi: page.shellApi
                    Layout.fillWidth: true
                }
            }

            // ── 3. Emulate as + Live 12-feature CapabilityTable ──────────────
            GridLayout {
                visible: page.detail.bindable === true
                         && (bindingDraft.hasDestination || (page.detail.pathSupported === true && page.detail.bluetooth !== true))
                Layout.fillWidth: true
                columns: page.wideBindingLayout && bindingDraft.hasDestination && !bindingDraft.hostIsBluetooth ? 2 : 1
                columnSpacing: Tokens.sectionGap
                rowSpacing: Tokens.sectionGap

                ColumnLayout {
                    visible: bindingDraft.hasDestination && !bindingDraft.hostIsBluetooth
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
                            visible: !bindingDraft.hostIsMoonlight && App.emulateError.length > 0
                            size: Kit.DishButton.Small
                            text: qsTr("Retry")
                            onClicked: App.refreshEmulateForHost(bindingDraft.hostId, true)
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
                    Layout.fillWidth: !page.wideBindingLayout || !bindingDraft.hasDestination || bindingDraft.hostIsBluetooth
                    Layout.minimumWidth: page.wideBindingLayout && bindingDraft.hasDestination && !bindingDraft.hostIsBluetooth
                                         ? Math.round(280 * Tokens.textScale) : 0
                    Layout.preferredWidth: page.wideBindingLayout && bindingDraft.hasDestination && !bindingDraft.hostIsBluetooth
                                           ? Math.round(330 * Tokens.textScale) : -1
                    Layout.alignment: Qt.AlignTop
                    spacing: Tokens.s4

                    Kit.SectionHeader { label: qsTr("What reaches your game") }

                    Kit.Card {
                        Layout.fillWidth: true
                        contentItem: Kit.CapabilityTable {
                            rows: bindingDraft.annotate(page.canonicalRows, true)
                        }
                    }
                }
            }

            // ── 4. THIS CONTROLLER (immediate hardware switches + tuning) ───
            ColumnLayout {
                Layout.fillWidth: true
                Layout.topMargin: Tokens.s2
                spacing: Tokens.s4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.SectionHeader {
                        label: qsTr("This controller")
                        Layout.fillWidth: true
                    }

                    Kit.OutlineButton {
                        visible: (page.detail.hasMotion === true && !App.globalMotionEnabled)
                                 || (page.detail.hasRumble === true && !App.globalRumbleEnabled)
                                 || ((page.detail.hasTouchpad === true || page.steamTrackpads !== "none")
                                     && !App.globalTouchpadEnabled)
                        size: Kit.DishButton.Small
                        text: qsTr("Forwarded features")
                        onClicked: page.openSettingsForwarded()
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    visible: page.detail.hasMotion === true
                             || page.detail.hasRumble === true
                             || page.steamTrackpads !== "none"
                             || (page.detail.hasTouchpad === true && (page.detail.bound === true || bindingDraft.hasDestination))
                             || page.detail.hasMicRoute === true
                             || page.detail.micArmed === true
                             || page.detail.hasSpeakerRoute === true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s5

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            visible: page.detail.hasMotion === true
                            label: qsTr("Motion")
                            description: App.globalMotionEnabled
                                         ? qsTr("Forward gyro and accelerometer data from this controller.")
                                         : qsTr("Motion is currently turned off globally in Settings > Forwarded features.")
                            checked: page.motionOn
                            onToggled: function (on) {
                                App.setMotionEnabled(page.slotId, on);
                                bindingDraft.setMotion(on);
                                page.refresh();
                            }
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            visible: page.detail.hasRumble === true
                            label: qsTr("Rumble")
                            description: App.globalRumbleEnabled
                                         ? qsTr("Forward rumble motors to this controller.")
                                         : qsTr("Rumble is currently turned off globally in Settings > Forwarded features.")
                            checked: page.rumbleOn
                            onToggled: function (on) {
                                App.setRumbleEnabled(page.slotId, on);
                                bindingDraft.setRumble(on);
                                page.refresh();
                            }
                        }

                        // Steam Controller family-accurate trackpad picker
                        GridLayout {
                            Layout.fillWidth: true
                            visible: page.steamTrackpads !== "none"
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s6
                            rowSpacing: Tokens.s3

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s1

                                Label {
                                    text: qsTr("Trackpads")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: App.globalTouchpadEnabled
                                          ? qsTr("Choose how this Steam Controller’s trackpads are forwarded.")
                                          : qsTr("Touchpad forwarding is currently turned off globally in Settings > Forwarded features.")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Kit.ComboButton {
                                options: page.steamTrackpadLabels()
                                value: page.trackpadLabelForToken(page.trackpadPick)
                                onPicked: function (label) {
                                    App.setTrackpadPick(page.slotId, page.trackpadTokenForLabel(label));
                                    page.refresh();
                                }
                            }
                        }

                        // Standard touchpad picker (DualSense / DualShock 4)
                        GridLayout {
                            Layout.fillWidth: true
                            visible: page.steamTrackpads === "none" && page.detail.hasTouchpad === true
                                     && (page.detail.bound === true || bindingDraft.hasDestination)
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s6
                            rowSpacing: Tokens.s3

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s1

                                Label {
                                    text: qsTr("Touchpad")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: App.globalTouchpadEnabled
                                          ? qsTr("Forward as controller touchpad, PC mouse pointer, or turn off.")
                                          : qsTr("Touchpad forwarding is currently turned off globally in Settings > Forwarded features.")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Kit.SegmentedControl {
                                options: [qsTr("Touchpad"), qsTr("Mouse"), qsTr("Off")]
                                value: {
                                    if (page.detail.bound === true && (page.detail.boundConnectionId || "").length > 0) {
                                        return page.hostTouchpadMode === "mouse" ? qsTr("Mouse")
                                             : page.hostTouchpadMode === "off" ? qsTr("Off")
                                             : qsTr("Touchpad");
                                    }
                                    return bindingDraft.touchpadMode === 2 ? qsTr("Mouse")
                                         : bindingDraft.touchpadMode === 0 ? qsTr("Off")
                                         : qsTr("Touchpad");
                                }
                                onPicked: function (option) {
                                    const token = option === qsTr("Mouse") ? "mouse"
                                                : option === qsTr("Off") ? "off" : "pad";
                                    const modeNum = option === qsTr("Mouse") ? 2
                                                  : option === qsTr("Off") ? 0 : 1;
                                    bindingDraft.setTouchpad(modeNum);
                                    if (page.detail.bound === true && (page.detail.boundConnectionId || "").length > 0)
                                        App.setTouchpadMode(page.detail.boundConnectionId, token);
                                    page.refresh();
                                }
                            }
                        }

                        // Strictly per-controller audio (never global switches per D-4)
                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            visible: page.detail.hasMicRoute === true || page.detail.micArmed === true
                            label: qsTr("Microphone")
                            description: qsTr("Opt-in per controller. Streams this controller’s built-in microphone to the PC.")
                            checked: page.micOn
                            onToggled: function (on) {
                                App.setMicEnabled(page.slotId, on);
                                bindingDraft.setMic(on);
                                page.refresh();
                            }
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            visible: page.detail.micArmed === true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s3

                            Label {
                                Layout.fillWidth: true
                                text: page.detail.micMuted
                                      ? qsTr("Microphone is muted")
                                      : qsTr("Microphone is live")
                                color: page.detail.micMuted ? Theme.muted : Theme.micChipLive
                                font.pixelSize: Tokens.textDetail
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }

                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: page.detail.micMuted ? qsTr("Unmute mic") : qsTr("Mute mic")
                                onClicked: App.toggleSlotMicMute(page.slotId)
                            }
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            visible: page.detail.hasSpeakerRoute === true
                            label: qsTr("Speaker")
                            description: qsTr("Play game audio through this controller’s speaker.")
                            checked: page.speakerOn
                            onToggled: function (on) {
                                App.setSpeakerEnabled(page.slotId, on);
                                bindingDraft.setSpeaker(on);
                                page.refresh();
                            }
                        }
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Dead zones & motion")
                    subtitle: qsTr("Adjust stick and trigger dead zones.")
                    onClicked: {
                        page.requestLeave(function () {
                            if (page.shellApi)
                                page.shellApi.pushDetail(Qt.resolvedUrl("DeadzoneSettingsPage.qml"),
                                                         qsTr("Dead zones & motion"), {});
                        });
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    visible: page.detail.remappable === true
                    title: qsTr("Configure controls")
                    subtitle: qsTr("Remap raw axes and buttons for this controller.")
                    onClicked: {
                        page.requestLeave(function () {
                            if (page.shellApi) {
                                page.shellApi.pushDetail(Qt.resolvedUrl("ControlsRemapPage.qml"),
                                                         qsTr("Configure controls"),
                                                         { slotId: page.slotId,
                                                           slotName: page.detail.name });
                            }
                        });
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Check buttons & sticks")
                    subtitle: qsTr("Inspect live axes, triggers, and buttons on this controller.")
                    onClicked: {
                        page.requestLeave(function () {
                            if (page.shellApi) {
                                page.shellApi.pushDetail(Qt.resolvedUrl("InputInspectorPage.qml"),
                                                         qsTr("Controller inspector"),
                                                         { slotId: page.slotId,
                                                           slotName: page.detail.name });
                            }
                        });
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Diagnostics & input test")
                    subtitle: qsTr("Inspect live axes, buttons, motion rates, and session telemetry.")
                    onClicked: {
                        page.requestLeave(function () {
                            if (page.shellApi)
                                page.shellApi.pushDetail(Qt.resolvedUrl("DiagnosticsPage.qml"),
                                                         qsTr("Diagnostics"), {});
                        });
                    }
                }
            }
        }
    }

    // ── Pinned Footer (Unbind · Discard · Bind / Apply) ──────────────────────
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
                    enabled: !App.applyInFlight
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
                    enabled: !App.applyInFlight
                    onClicked: page.discardDraft()
                }

                Item { Layout.fillWidth: true }

                Kit.KitButton {
                    text: page.detail.bound === true ? qsTr("Apply") : qsTr("Bind")
                    enabled: (page.detail.bound === true ? page.dirty : bindingDraft.complete)
                             && !page.sessionBlocked
                             && !App.applyInFlight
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
        bodyText: qsTr("Your changes to USB access mode, Destination, or Emulate as haven’t been applied yet.")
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

    function steamTrackpadLabels() {
        let out = [];
        for (let i = 0; i < page.trackpadChoices.length; ++i)
            out.push(page.trackpadLabelForToken(page.trackpadChoices[i]));
        return out;
    }

    function trackpadLabelForToken(token) {
        if (token === "stick")
            return qsTr("Right stick");
        if (token === "mouse")
            return qsTr("Mouse");
        if (token === "off")
            return qsTr("Off");
        return qsTr("Touchpad");
    }

    function trackpadTokenForLabel(label) {
        if (label === qsTr("Right stick"))
            return "stick";
        if (label === qsTr("Mouse"))
            return "mouse";
        if (label === qsTr("Off"))
            return "off";
        return "pad";
    }

    function directFailureMessage(failure) {
        if (failure === "permissionDenied") {
            return App.runningInFlatpak
                   ? qsTr("Direct access denied: copy /app/share/dish/70-dish-hidraw.rules to /etc/udev/rules.d on the host, run udevadm control --reload-rules && udevadm trigger, then replug.")
                   : qsTr("Direct access denied: install packaging/udev/70-dish-hidraw.rules into /etc/udev/rules.d, run udevadm control --reload-rules && udevadm trigger, then replug.");
        }
        if (failure === "busy")
            return qsTr("Direct claim is busy. Another application holds the USB interface.");
        if (failure === "initFailed")
            return qsTr("Direct couldn’t read usable reports from this controller, so it stayed on Standard.");
        if (failure === "dropped")
            return qsTr("The controller disconnected during the Direct claim. Replug to retry.");
        return "";
    }

    CustomConnectionDialog { id: customDialog }
    PairingDialog { id: pairDialog }
}
