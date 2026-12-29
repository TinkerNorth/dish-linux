// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The app shell: a reactive collapsible 4-place left rail over a content column
// with a per-page header, multi-PC session pill, and StackView (D-63, D-65, D-69).
// Overlays are IN-SCENE — dialogs are popups over a scrim and transient errors
// land in the one toast host below, never an extra OS window.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Item {
    id: shell

    // Canonical 4-place desktop rail (D-63): Home, Controllers, Connections, Settings.
    // Support Dish lives LAST inside Settings > About and Support Dish.
    readonly property var destinations: [
        { key: "home",        label: qsTr("Home"),        glyph: "dish-logo", source: "pages/HomePage.qml" },
        { key: "controllers", label: qsTr("Controllers"), glyph: "pad",       source: "pages/ControllersPage.qml" },
        { key: "connections", label: qsTr("Connections"), glyph: "satellite", source: "pages/ConnectionsPage.qml" },
        { key: "settings",    label: qsTr("Settings"),    glyph: "gear",      source: "pages/SettingsPage.qml" }
    ]

    property int currentIndex: 0
    // Monotonic reactive rail collapse (D-80 Law 1, amending D-65): auto-collapses
    // to 48 px when window width or text scale leaves less than
    // max(2 * cardWidth(s) + cardGap, 640) px beside the expanded rail (>= 993 px
    // at 1.0x). Explicitly references Tokens.textScale so Interface scale changes
    // update the rail immediately.
    readonly property bool handheldMode: App.handheldMode
    readonly property bool autoCollapsed:
        Tokens.textScale > 0 && Tokens.shouldCollapseRail(Math.round(shell.width))
    readonly property bool collapsed: shell.autoCollapsed || App.railCollapsed
    readonly property real contentWidth: Math.max(0, shell.width - (shell.handheldMode ? 0 : rail.Layout.preferredWidth))
    readonly property bool compactHeader: shell.contentWidth < Tokens.windowMedium
                                          || Tokens.textScale >= 1.5

    // The header title fallback when the page declares no headerTitle.
    property string currentTitle: destinations[0].label

    // Cached session entries for the multi-PC header pill (S0-S9).
    property var sessionEntries: []

    readonly property bool pairingDialogOpen: shellPairDialog.visible || shellMoonlightPairDialog.visible
    readonly property bool modalDialogOpen: shellPairDialog.opened
                                            || shellMoonlightPairDialog.opened
                                            || deepLinkCustomDialog.opened
                                            || shellDestinationSheet.opened
                                            || shellMultiStreamJoin.opened
                                            || shellQuickSettingsDrawer.drawerOpen
    readonly property string activePairingServerId: shellPairDialog.visible
        ? shellPairDialog.serverId
        : (shellMoonlightPairDialog.visible ? shellMoonlightPairDialog.hostId : "")

    property var visitedTabs: ({ 0: true, 1: false, 2: false, 3: false })
    property var preferredPlayTargets: ({})
    property var _focusStack: []

    readonly property bool shellShortcutsEnabled: !App.play.playSurfaceOpen && !shell.modalDialogOpen

    signal pairingDialogClosed(string serverId, bool approved)

    function openPlayDestinationSheet(pcId, pcName, currentTarget, isMove) {
        if (!pcId || pcId.length === 0)
            return;
        const cur = currentTarget || shell.preferredDestinationTarget(pcId);
        shellDestinationSheet.openFor(String(pcId), String(pcName || ""), String(cur), Boolean(isMove));
    }

    function preferredDestinationLabel(pcId) {
        const entry = shell.preferredPlayTargets[String(pcId || "")];
        if (entry && entry.label && entry.label.length > 0)
            return String(entry.label);
        return qsTr("This device");
    }

    function preferredDestinationTarget(pcId) {
        const entry = shell.preferredPlayTargets[String(pcId || "")];
        if (entry && entry.target && entry.target.length > 0)
            return String(entry.target);
        return "this_device";
    }

    function openMultiStreamJoin(pcId, pcName, appId) {
        if (!pcId || pcId.length === 0)
            return;
        shellMultiStreamJoin.openFor(String(pcId), String(pcName || ""), String(appId || ""));
    }

    function openSatellitePairing(serverId, serverName) {
        if (!serverId || serverId.length === 0)
            return;
        shellPairDialog.openFor(serverId, serverName || serverId);
    }

    function openMoonlightPairing(hostId, hostName) {
        if (!hostId || hostId.length === 0)
            return;
        if (shellMoonlightPairDialog.visible && shellMoonlightPairDialog.hostId === hostId)
            return;
        shellMoonlightPairDialog.openFor(hostId, hostName || hostId);
    }

    function openAppLibrary(connectionId, pcName, isMoonlight) {
        if (!connectionId || connectionId.length === 0)
            return;
        shell.pushDetail("pages/AppLibraryPage.qml", qsTr("All apps"), {
            connectionId: String(connectionId),
            pcName: String(pcName || ""),
            isMoonlight: Boolean(isMoonlight)
        });
    }

    function openStreamQuickSettings() {
        shellQuickSettingsDrawer.open();
    }

    function openPcStreamSettings(connectionId, pcName) {
        if (!connectionId || connectionId.length === 0) {
            shellQuickSettingsDrawer.open();
            return;
        }
        shellQuickSettingsDrawer.openForPc(String(connectionId), String(pcName || ""));
    }

    function sessionEntriesEqual(a, b) {
        if (!a || !b || a.length !== b.length)
            return false;
        for (let i = 0; i < a.length; ++i) {
            if (a[i].connectionId !== b[i].connectionId
                    || a[i].kind !== b[i].kind
                    || a[i].label !== b[i].label
                    || a[i].linkState !== b[i].linkState
                    || a[i].live !== b[i].live
                    || a[i].sessionFailure !== b[i].sessionFailure
                    || a[i].yourSlots !== b[i].yourSlots) {
                return false;
            }
        }
        return true;
    }

    function refreshSessions() {
        const next = App.connections.liveSessionEntries();
        if (!shell.sessionEntriesEqual(shell.sessionEntries, next))
            shell.sessionEntries = next;
    }

    function ensureTabLoaded(index) {
        if (index === 1 && !tabControllersStack.loaded) {
            tabControllersStack.loaded = true;
            tabControllersStack.push(Qt.resolvedUrl(shell.destinations[1].source), {},
                                     StackView.Immediate);
        } else if (index === 2 && !tabConnectionsStack.loaded) {
            tabConnectionsStack.loaded = true;
            tabConnectionsStack.push(Qt.resolvedUrl(shell.destinations[2].source), {},
                                     StackView.Immediate);
        } else if (index === 3 && !tabSettingsStack.loaded) {
            tabSettingsStack.loaded = true;
            tabSettingsStack.push(Qt.resolvedUrl(shell.destinations[3].source), {},
                                  StackView.Immediate);
        }
    }

    function selectDestination(index) {
        if (index === shell.currentIndex && contentStack.depth <= 1)
            return;
        shell.ensureTabLoaded(index);
        shell.currentIndex = index;
        shell.currentTitle = shell.destinations[index].label;
        if (contentStack.depth > 1)
            contentStack.pop(null, StackView.Immediate);
    }

    function pushDetail(url, title, props) {
        const savedFocus = shell.Window ? shell.Window.activeFocusItem : null;
        shell._focusStack = shell._focusStack.concat([savedFocus]);
        shell.currentTitle = title;
        contentStack.push(Qt.resolvedUrl(url), props || {});
    }

    // NAV-LIN-9: push onto the active stack without switching tabs up front so
    // cancelling returns cleanly to Settings / Controllers / Connections.
    // Completing the wizard navigates to Home (SetupWizardPage.onApplyDone).
    function openSetupWizard(slotId) {
        shell.pushDetail("wizard/SetupWizardPage.qml", qsTr("Set up Dish"),
                         { seedSlotId: slotId || "" });
    }

    // Read optional page declarations through `_cur` (`var`) so qmllint's
    // missing-property gate stays clean.
    function requestNavigation(action) {
        const cur = shell._cur;
        if (cur && cur.blocksLeave === true && typeof cur.requestLeave === "function")
            cur.requestLeave(action);
        else
            action();
    }

    function navigateBack() {
        if (contentStack.depth > 1) {
            contentStack.pop();
            if (shell._focusStack.length > 0) {
                const nextStack = shell._focusStack.slice();
                const restoreItem = nextStack.pop();
                shell._focusStack = nextStack;
                if (restoreItem && restoreItem.visible && restoreItem.enabled)
                    Qt.callLater(function () { restoreItem.forceActiveFocus(Qt.BacktabFocusReason); });
            }
        }
    }

    function closeTopOverlayPopup() {
        if (sessionPopover.opened) {
            sessionPopover.close();
            return true;
        }
        if (shellDestinationSheet.opened) {
            shellDestinationSheet.close();
            return true;
        }
        if (shellMultiStreamJoin.opened) {
            shellMultiStreamJoin.close();
            return true;
        }
        if (shellPairDialog.opened) {
            shellPairDialog.close();
            return true;
        }
        if (shellMoonlightPairDialog.opened) {
            shellMoonlightPairDialog.close();
            return true;
        }
        if (deepLinkCustomDialog.opened) {
            deepLinkCustomDialog.close();
            return true;
        }
        if (shellQuickSettingsDrawer.drawerOpen) {
            shellQuickSettingsDrawer.close();
            return true;
        }
        return false;
    }

    function handleBack() {
        if (shell.closeTopOverlayPopup())
            return true;
        const cur = shell._cur;
        if (cur && typeof cur.handleGamepadBack === "function" && cur.handleGamepadBack())
            return true;
        if (shell.backVisible) {
            shell.requestNavigation(function () { shell.navigateBack(); });
            return true;
        }
        return false;
    }

    // Route dish:// URIs and .desktop quicklist actions (N-12) through
    // requestNavigation (N-14) so leave guards are never bypassed.
    function handleDeepLink(route) {
        if (!route || !route.target)
            return;
        const target = String(route.target);
        if (target.length === 0)
            return;
        shell.requestNavigation(function () {
            if (target === "home") {
                shell.selectDestination(0);
            } else if (target === "binding") {
                const bindId = String(route.id || "");
                const det = bindId.length > 0 ? App.controllers.slotDetail(bindId) : ({ exists: false });
                shell.selectDestination(0);
                if (det.exists === true && det.slotId) {
                    const label = det.bound === true ? qsTr("Edit binding") : qsTr("Add a binding");
                    shell.pushDetail("pages/EditBindingPage.qml", label,
                                     { slotId: String(det.slotId),
                                       slotName: String(det.name || "") });
                } else {
                    shell.toast(qsTr("That binding wasn’t found."), "warning");
                }
            } else if (target === "controllers") {
                shell.selectDestination(1);
            } else if (target === "controller") {
                const rawId = String(route.id || "");
                const det = rawId.length > 0 ? App.controllers.slotDetail(rawId) : ({ exists: false });
                shell.selectDestination(1);
                if (det.exists === true && det.slotId) {
                    const label = det.name && String(det.name).length > 0
                        ? String(det.name) : qsTr("Controller");
                    shell.pushDetail("pages/ControllerPage.qml", label,
                                     { slotId: String(det.slotId) });
                } else {
                    shell.toast(qsTr("That controller isn’t connected."), "warning");
                }
            } else if (target === "connections") {
                shell.selectDestination(2);
            } else if (target === "pc") {
                const pcId = String(route.id || "");
                const det = pcId.length > 0 ? App.connections.connectionDetail(pcId) : ({ exists: false });
                shell.selectDestination(2);
                if (det.exists === true && det.connectionId) {
                    const label = det.label && String(det.label).length > 0
                        ? String(det.label) : qsTr("PC");
                    shell.pushDetail("pages/PcDetailPage.qml", label,
                                     { connectionId: String(det.connectionId) });
                } else {
                    shell.toast(qsTr("That PC wasn’t found."), "warning");
                }
            } else if (target === "settings") {
                shell.selectDestination(3);
            } else if (target === "diagnostics") {
                shell.selectDestination(3);
                shell.pushDetail("pages/DiagnosticsPage.qml", qsTr("Diagnostics"));
            } else if (target === "setup") {
                shell.openSetupWizard(String(route.id || ""));
            } else if (target === "scan") {
                shell.selectDestination(2);
                App.connections.rescanAll();
            } else if (target === "customConnection" || target === "pairRelay") {
                shell.selectDestination(2);
                deepLinkCustomDialog.openPrefilled(String(route.address || ""),
                                                   String(route.transport || "auto"),
                                                   String(route.name || ""),
                                                   Number(route.udpPort || 0));
            }
        });
    }

    function toast(message, severity, actionLabel, actionCallback) {
        toastHost.show(message, severity, actionLabel, actionCallback);
    }

    readonly property var currentTabItem: {
        if (shell.currentIndex === 0)
            return tabHomeStack.currentItem;
        if (shell.currentIndex === 1)
            return tabControllersStack.currentItem;
        if (shell.currentIndex === 2)
            return tabConnectionsStack.currentItem;
        return tabSettingsStack.currentItem;
    }
    readonly property var _cur: contentStack.depth > 1
                                ? contentStack.currentItem
                                : shell.currentTabItem
    readonly property bool currentPageBlocksLeave: Boolean(shell._cur && shell._cur.blocksLeave === true)
    readonly property bool pageWantsTelemetry: Boolean(shell._cur && shell._cur.wantsTelemetry === true)
    onPageWantsTelemetryChanged: App.diagnostics.setTelemetryActive(shell.pageWantsTelemetry)
    readonly property bool pageWantsDiscovery: Boolean(shell._cur && shell._cur.wantsDiscovery === true)
    onPageWantsDiscoveryChanged: App.connections.setDiscoverySurfaceActive(shell.pageWantsDiscovery)
    Component.onCompleted: {
        App.diagnostics.setTelemetryActive(shell.pageWantsTelemetry);
        App.connections.setDiscoverySurfaceActive(shell.pageWantsDiscovery);
        shell.refreshSessions();
    }
    readonly property string headerTitle: _cur && _cur.headerTitle !== undefined
                                          ? _cur.headerTitle : currentTitle
    readonly property string headerSub: _cur && _cur.headerSub !== undefined ? _cur.headerSub : ""
    readonly property string headerProgress: _cur && _cur.headerProgress !== undefined
                                             ? _cur.headerProgress : ""
    readonly property string headerDot: _cur && _cur.headerDot !== undefined ? _cur.headerDot : ""

    readonly property int troubleSessionCount: {
        let count = 0;
        for (let i = 0; i < shell.sessionEntries.length; ++i) {
            const e = shell.sessionEntries[i];
            if ((e.sessionFailure && e.sessionFailure.length > 0)
                    || e.linkState === "stale" || e.linkState === "unstable")
                count += 1;
        }
        return count;
    }
    readonly property bool hasErrorSession: {
        for (let i = 0; i < shell.sessionEntries.length; ++i) {
            const e = shell.sessionEntries[i];
            if (e.linkState === "stale"
                    || (e.sessionFailure && e.sessionFailure.length > 0
                        && e.sessionFailure !== "busy"))
                return true;
        }
        return false;
    }
    readonly property bool hasSessions: shell.sessionEntries.length > 0
    property bool sessionCompact: false
    onHasSessionsChanged: if (!shell.hasSessions) shell.sessionCompact = false
    readonly property string sessionPillLabel: {
        if (!shell.hasSessions)
            return "";
        const n = shell.sessionEntries.length;
        const streaming = App.controllers.streamingSlotCount > 0;
        let base = "";
        if (n === 1) {
            const only = shell.sessionEntries[0];
            if (streaming && only.live)
                base = qsTr("Streaming to %1").arg(only.label);
            else if (only.live)
                base = qsTr("Connected to %1").arg(only.label);
            else if (only.linkState === "connecting")
                base = qsTr("Connecting to %1").arg(only.label);
            else
                base = qsTr("%1 · Attention").arg(only.label);
        } else if (n > 1) {
            base = streaming
                   ? qsTr("Streaming to %n PC(s)", "", n)
                   : qsTr("%n PC(s) active", "", n);
            if (shell.troubleSessionCount > 0)
                base = qsTr("%1 · %n need attention", "", shell.troubleSessionCount).arg(base);
        } else {
            base = qsTr("Streaming");
        }
        if (App.settings.keepAwakeLid)
            return qsTr("%1 · Awake (lid closed)").arg(base);
        if (App.settings.keepAwakeReach === "display")
            return qsTr("%1 · Display awake").arg(base);
        if (App.settings.keepAwakeReach === "system")
            return qsTr("%1 · Awake").arg(base);
        return base;
    }

    readonly property bool backVisible: contentStack.depth > 1
                                        && !(_cur && _cur.suppressBack === true)

    // Flatpak hides all update badges and popovers (D-79).
    readonly property bool updateBadgeVisible: !App.settings.runningInFlatpak
                                               && App.updates.updatePhase === "available"

    readonly property bool railFocused: railToggle.activeFocus || railHome.activeFocus
                                        || railControllers.activeFocus
                                        || railConnections.activeFocus || railAdd.activeFocus
                                        || railSettings.activeFocus
    readonly property bool headerFocused: backChevron.activeFocus || addBinding.activeFocus
                                          || sessionPill.activeFocus
                                          || sessionDisclosure.activeFocus
                                          || micChip.activeFocus || updatePill.activeFocus
    readonly property var activeFocusTarget: shell.Window.activeFocusItem
    readonly property bool textInputFocused: {
        const item = shell.activeFocusTarget;
        if (!item)
            return false;
        const kCursor = "cursorPosition";
        const kReadOnly = "readOnly";
        return item[kCursor] !== undefined && item[kReadOnly] !== true;
    }
    readonly property bool focusInShell: {
        const item = shell.activeFocusTarget;
        if (!item)
            return true;
        let cur = item;
        while (cur) {
            if (cur === shell)
                return true;
            cur = cur.parent;
        }
        return false;
    }

    function railFirstFocusTarget() {
        return railToggle.enabled ? railToggle : railHome;
    }

    function headerFirstFocusTarget() {
        if (backChevron.visible && backChevron.enabled)
            return backChevron;
        if (addBinding.visible && addBinding.enabled)
            return addBinding;
        if (sessionPill.visible && sessionPill.enabled)
            return sessionPill;
        if (sessionDisclosure.visible && sessionDisclosure.enabled)
            return sessionDisclosure;
        if (micChip.visible && micChip.enabled)
            return micChip;
        if (updatePill.visible && updatePill.enabled)
            return updatePill;
        return null;
    }

    function cyclePane(direction) {
        const panes = [];
        if (!shell.handheldMode)
            panes.push(shell.railFirstFocusTarget());
        const headerTarget = shell.headerFirstFocusTarget();
        const headerIdx = headerTarget ? panes.length : -1;
        if (headerTarget)
            panes.push(headerTarget);
        const contentTarget = shell._cur || contentStack.currentItem;
        const contentIdx = contentTarget ? panes.length : -1;
        if (contentTarget)
            panes.push(contentTarget);
        if (panes.length === 0)
            return;

        let curIdx = contentIdx >= 0 ? contentIdx : 0;
        if (!shell.handheldMode && shell.railFocused)
            curIdx = 0;
        else if (shell.headerFocused && headerIdx >= 0)
            curIdx = headerIdx;

        const nextIdx = (curIdx + direction + panes.length) % panes.length;
        panes[nextIdx].forceActiveFocus(Qt.TabFocusReason);
    }

    Connections {
        target: App
        function onStateChanged() {
            shell.refreshSessions();
            if (App.connections.pairingActive) {
                const name = App.connections.pairingServerName;
                const id = App.connections.pairingServerId;
                App.connections.clearPairingTarget();
                shell.openSatellitePairing(id, name);
            }
        }
        function onGamepadPrevTab() {
            if (!shell.handheldMode || App.play.playSurfaceOpen || shell.modalDialogOpen)
                return;
            const prev = (shell.currentIndex - 1 + shell.destinations.length) % shell.destinations.length;
            shell.requestNavigation(function () { shell.selectDestination(prev); });
        }
        function onGamepadNextTab() {
            if (!shell.handheldMode || App.play.playSurfaceOpen || shell.modalDialogOpen)
                return;
            const next = (shell.currentIndex + 1) % shell.destinations.length;
            shell.requestNavigation(function () { shell.selectDestination(next); });
        }
        function onGamepadBack() {
            if (!shell.handheldMode || App.play.playSurfaceOpen)
                return;
            shell.handleBack();
        }
    }
    Connections { target: App.connections; function onMoonlightChanged() { shell.refreshSessions(); } }
    Connections { target: App.connections.connectionModel; function onNonLatencyChanged() { shell.refreshSessions(); } }

    Shortcut {
        sequence: "F6"
        enabled: shell.shellShortcutsEnabled && shell.focusInShell
        onActivated: shell.cyclePane(1)
    }
    Shortcut {
        sequence: "Shift+F6"
        enabled: shell.shellShortcutsEnabled && shell.focusInShell
        onActivated: shell.cyclePane(-1)
    }
    Shortcut {
        sequence: "Ctrl+1"
        enabled: shell.shellShortcutsEnabled
        onActivated: shell.requestNavigation(function () { shell.selectDestination(0); })
    }
    Shortcut {
        sequence: "Ctrl+2"
        enabled: shell.shellShortcutsEnabled
        onActivated: shell.requestNavigation(function () { shell.selectDestination(1); })
    }
    Shortcut {
        sequence: "Ctrl+3"
        enabled: shell.shellShortcutsEnabled
        onActivated: shell.requestNavigation(function () { shell.selectDestination(2); })
    }
    Shortcut {
        sequence: "Ctrl+4"
        enabled: shell.shellShortcutsEnabled
        onActivated: shell.requestNavigation(function () { shell.selectDestination(3); })
    }
    Shortcut {
        sequence: "Ctrl+,"
        enabled: shell.shellShortcutsEnabled
        onActivated: shell.requestNavigation(function () { shell.selectDestination(3); })
    }
    Shortcut {
        sequence: "Ctrl+N"
        enabled: shell.shellShortcutsEnabled
        onActivated: shell.requestNavigation(function () { shell.openSetupWizard(""); })
    }
    Shortcut {
        sequence: "F5"
        enabled: shell.shellShortcutsEnabled && shell.focusInShell
        onActivated: App.connections.rescanAll()
    }
    Shortcut {
        sequence: "Ctrl+R"
        enabled: shell.shellShortcutsEnabled && shell.focusInShell
        onActivated: App.connections.rescanAll()
    }
    Shortcut {
        sequence: "Alt+Left"
        enabled: !App.play.playSurfaceOpen && shell.focusInShell
                 && (shell.backVisible || shell.modalDialogOpen)
        onActivated: shell.handleBack()
    }
    Shortcut {
        sequence: "Backspace"
        enabled: !App.play.playSurfaceOpen && !shell.textInputFocused && shell.focusInShell
                 && (shell.backVisible || shell.modalDialogOpen)
        onActivated: shell.handleBack()
    }

    RowLayout {
        anchors.fill: parent
        spacing: Tokens.s0

        // ---- Left navigation rail: 236px labeled / 48px compact icon strip. ----
        // Hidden in Handheld Mode (D-100), replaced by the 48 px top LB/RB tab bar.
        Rectangle {
            id: rail
            visible: !shell.handheldMode
            Layout.fillHeight: true
            Layout.preferredWidth: shell.handheldMode ? 0
                                 : (shell.collapsed ? Tokens.railCompact : Tokens.railExpanded)
            color: Theme.surface
            clip: true

            Behavior on Layout.preferredWidth {
                NumberAnimation {
                    duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                    easing.type: Easing.OutCubic
                }
            }

            Rectangle {
                anchors.right: parent.right
                width: 1
                height: parent.height
                color: Theme.outline
            }

            component RailItem: ItemDelegate {
                id: railItem
                required property int destIndex
                readonly property var dest: shell.destinations[destIndex]
                readonly property bool active: destIndex === shell.currentIndex

                implicitHeight: Math.max(Tokens.navItemHeight, Tokens.cardControlHeight)
                padding: Tokens.s0
                focusPolicy: Qt.StrongFocus

                Accessible.role: Accessible.Button
                Accessible.name: railItem.dest.label

                onClicked: shell.requestNavigation(function () {
                    shell.selectDestination(railItem.destIndex);
                })

                Kit.DishToolTip {
                    id: railTip
                    visible: (railItem.hovered || railItem.visualFocus) && shell.collapsed
                    delay: 500
                    text: railItem.dest.label
                    x: railItem.width + Tokens.s3
                    y: (railItem.height - railTip.implicitHeight) / 2
                }

                background: Rectangle {
                    radius: Tokens.radiusChip
                    color: railItem.active ? Theme.primaryFill
                         : railItem.hovered ? Theme.primaryHover
                         : "transparent"
                    border.width: railItem.visualFocus ? 1 : 0
                    border.color: Theme.primary

                    Rectangle {
                        visible: railItem.active
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: Tokens.glyphSm
                        radius: Tokens.radiusBar
                        color: Theme.primary
                    }

                    Rectangle {
                        visible: railItem.visualFocus
                        anchors.fill: parent
                        anchors.margins: -Tokens.s1
                        radius: Tokens.radiusChip + Tokens.s1
                        color: "transparent"
                        border.width: 2
                        border.color: Theme.focusRing
                    }
                }

                contentItem: Item {
                    Kit.BrandGlyph {
                        glyph: railItem.dest.glyph
                        width: Tokens.glyphSm
                        height: Tokens.glyphSm
                        anchors.verticalCenter: parent.verticalCenter
                        x: (Tokens.railCompact - Tokens.s4) / 2 - width / 2
                    }
                    Label {
                        text: railItem.dest.label
                        color: railItem.active ? Theme.onSurface : Theme.muted
                        font.pixelSize: Tokens.textBase
                        font.weight: railItem.active ? Font.DemiBold : Font.Normal
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: Tokens.railCompact - Tokens.s4
                        anchors.right: parent.right
                        anchors.rightMargin: Tokens.s3
                        elide: Text.ElideRight
                        opacity: shell.collapsed ? 0 : 1
                        visible: opacity > 0
                        Behavior on opacity {
                            NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
                        }
                    }
                    Rectangle {
                        visible: railItem.destIndex === 3 && shell.updateBadgeVisible
                        width: Tokens.s3
                        height: Tokens.s3
                        radius: width / 2
                        color: App.updates.updateRequired ? Theme.warning : Theme.primary
                        Accessible.ignored: true
                        x: (Tokens.railCompact - Tokens.s4) / 2 + Tokens.glyphSm / 2 - width / 2
                        y: (parent.height - Tokens.glyphSm) / 2 - height / 2
                    }
                }
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: Tokens.s2
                anchors.bottomMargin: Tokens.s4
                anchors.leftMargin: Tokens.s2
                anchors.rightMargin: Tokens.s2
                spacing: Tokens.s0

                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: Tokens.s1
                    Layout.rightMargin: Tokens.s1
                    Layout.bottomMargin: Tokens.s2
                    spacing: Tokens.s2

                    Kit.AppMark {
                        visible: !shell.collapsed
                        Layout.preferredWidth: Tokens.glyphSm
                        Layout.preferredHeight: Tokens.glyphSm
                        Layout.leftMargin: (Tokens.railCompact - Tokens.s4) / 2 - Tokens.glyphSm / 2
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: !shell.collapsed
                        text: qsTr("Dish")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textSummary
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }

                    AbstractButton {
                        id: railToggle
                        Layout.alignment: Qt.AlignHCenter
                        implicitWidth: Tokens.minTouch
                        implicitHeight: Tokens.minTouch
                        enabled: !shell.autoCollapsed
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus
                        opacity: railToggle.enabled ? 1.0 : Tokens.disabledOpacity

                        Accessible.role: Accessible.Button
                        Accessible.name: shell.autoCollapsed
                                         ? qsTr("Navigation collapsed to fit window width")
                                         : shell.collapsed
                                           ? qsTr("Expand navigation")
                                           : qsTr("Collapse navigation")

                        onClicked: App.setRailCollapsed(!App.railCollapsed)

                        background: Rectangle {
                            radius: Tokens.radiusChip
                            color: railToggle.hovered && railToggle.enabled ? Theme.primaryHover
                                                                            : "transparent"
                            border.width: railToggle.visualFocus ? 1 : 0
                            border.color: Theme.primary

                            Rectangle {
                                visible: railToggle.visualFocus
                                anchors.fill: parent
                                anchors.margins: -Tokens.s1
                                radius: Tokens.radiusChip + Tokens.s1
                                color: "transparent"
                                border.width: 2
                                border.color: Theme.focusRing
                            }
                        }
                        contentItem: Item {
                            Kit.BrandGlyph {
                                glyph: "rail"
                                width: Tokens.glyphSm
                                height: Tokens.glyphSm
                                anchors.verticalCenter: parent.verticalCenter
                                x: shell.collapsed
                                   ? (Tokens.railCompact - Tokens.s4) / 2 - width / 2 - Tokens.s1
                                   : (parent.width - width) / 2
                            }
                        }

                        Kit.DishToolTip {
                            visible: railToggle.hovered || railToggle.visualFocus
                            delay: 500
                            text: railToggle.Accessible.name
                            y: railToggle.height + Tokens.s2
                        }
                    }
                }

                RailItem { id: railHome;        destIndex: 0; Layout.fillWidth: true; Layout.margins: Tokens.s1 }
                RailItem { id: railControllers; destIndex: 1; Layout.fillWidth: true; Layout.margins: Tokens.s1 }
                RailItem { id: railConnections; destIndex: 2; Layout.fillWidth: true; Layout.margins: Tokens.s1 }

                Item { Layout.fillHeight: true }

                AbstractButton {
                    id: railAdd
                    Layout.fillWidth: true
                    Layout.leftMargin: Tokens.s3
                    Layout.rightMargin: Tokens.s3
                    Layout.topMargin: Tokens.s1
                    Layout.bottomMargin: Tokens.s4
                    implicitHeight: Math.max(36, Tokens.cardControlHeight)
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus

                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Add a controller")

                    onClicked: shell.requestNavigation(function () { shell.openSetupWizard(""); })

                    background: Rectangle {
                        radius: Tokens.radiusButton
                        color: railAdd.down ? Theme.accentWash24
                             : railAdd.hovered ? Theme.primaryPress
                             : Theme.primaryFill
                        border.width: 1
                        border.color: Theme.primary

                        Rectangle {
                            visible: railAdd.visualFocus
                            anchors.fill: parent
                            anchors.margins: -Tokens.s1
                            radius: Tokens.radiusButton + Tokens.s1
                            color: "transparent"
                            border.width: 2
                            border.color: Theme.focusRing
                        }
                    }
                    contentItem: Item {
                        Text {
                            text: "+"
                            color: Theme.primary
                            font.pixelSize: Tokens.textHeading
                            anchors.verticalCenter: parent.verticalCenter
                            x: (Tokens.railCompact - Tokens.s6) / 2 - width / 2
                        }
                        Label {
                            text: qsTr("Add a controller")
                            color: Theme.primary
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: Tokens.railCompact - Tokens.s6
                            anchors.right: parent.right
                            anchors.rightMargin: Tokens.s3
                            elide: Text.ElideRight
                            opacity: shell.collapsed ? 0 : 1
                            visible: opacity > 0
                            Behavior on opacity {
                                NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
                            }
                        }
                    }

                    Kit.DishToolTip {
                        id: railAddTip
                        visible: (railAdd.hovered || railAdd.visualFocus) && shell.collapsed
                        delay: 500
                        text: qsTr("Add a controller")
                        x: railAdd.width + Tokens.s3
                        y: (railAdd.height - railAddTip.implicitHeight) / 2
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: Tokens.s2
                    Layout.rightMargin: Tokens.s2
                    Layout.topMargin: Tokens.s2
                    Layout.bottomMargin: Tokens.s2
                    implicitHeight: 1
                    color: Theme.outline
                }

                RailItem { id: railSettings; destIndex: 3; Layout.fillWidth: true; Layout.margins: Tokens.s1 }

                Label {
                    text: qsTr("Dish %1").arg(App.appVersion)
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textCaption
                    color: Theme.muted
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.leftMargin: Tokens.s4
                    Layout.rightMargin: Tokens.s3
                    Layout.topMargin: Tokens.s3
                    Layout.bottomMargin: Tokens.s1
                    opacity: shell.collapsed ? 0 : 1
                    visible: opacity > 0
                    Behavior on opacity {
                        NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
                    }
                }
            }
        }

        // ---- Content column: optional Handheld 48 px nav + per-page header + StackView + PromptBar. ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Tokens.s0

            // D-100 SteamOS / Handheld 48 px top tab bar (LB | Tabs | RB)
            Rectangle {
                id: handheldTopNav
                objectName: "handheldTopNav"
                visible: shell.handheldMode
                Layout.fillWidth: true
                Layout.preferredHeight: Tokens.handheldNavBar
                color: Theme.surface

                Rectangle {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 1
                    color: Theme.outline
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Tokens.s6
                    anchors.rightMargin: Tokens.s6
                    spacing: Tokens.s4

                    Kit.AppMark {
                        Layout.preferredWidth: Tokens.glyphSm
                        Layout.preferredHeight: Tokens.glyphSm
                    }

                    Rectangle {
                        implicitWidth: lbBadge.implicitWidth + Tokens.s4
                        implicitHeight: Tokens.glyphMd
                        radius: Tokens.radiusChip
                        color: Theme.surfaceDim
                        border.width: 1
                        border.color: Theme.outlineStrong
                        Text {
                            id: lbBadge
                            anchors.centerIn: parent
                            text: App.controllers.activeGamepadFamily === "playstation" || App.controllers.activeGamepadFamily === "steamDeck"
                                  ? "L1" : (App.controllers.activeGamepadFamily === "nintendo" ? "L" : "LB")
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textCaption
                            font.weight: Font.DemiBold
                            color: Theme.muted
                        }
                    }

                    Repeater {
                        model: shell.destinations
                        delegate: AbstractButton {
                            id: navTab
                            required property var modelData
                            required property int index
                            readonly property bool active: navTab.index === shell.currentIndex

                            leftPadding: Tokens.s5
                            rightPadding: Tokens.s5
                            implicitHeight: Tokens.minTouch
                            hoverEnabled: true
                            focusPolicy: Qt.StrongFocus
                            Accessible.role: Accessible.PageTab
                            Accessible.name: navTab.modelData.label

                            onClicked: shell.requestNavigation(function () {
                                shell.selectDestination(navTab.index);
                            })

                            background: Rectangle {
                                radius: Tokens.radiusButton
                                color: navTab.active ? Theme.primaryFill
                                     : navTab.hovered ? Theme.primaryHover
                                     : "transparent"
                                border.width: navTab.visualFocus ? 2 : 0
                                border.color: Theme.focusRing
                            }

                            contentItem: Label {
                                text: navTab.modelData.label
                                color: navTab.active ? Theme.primary : Theme.muted
                                font.pixelSize: Tokens.textBase
                                font.weight: navTab.active ? Font.DemiBold : Font.Normal
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    Rectangle {
                        implicitWidth: rbBadge.implicitWidth + Tokens.s4
                        implicitHeight: Tokens.glyphMd
                        radius: Tokens.radiusChip
                        color: Theme.surfaceDim
                        border.width: 1
                        border.color: Theme.outlineStrong
                        Text {
                            id: rbBadge
                            anchors.centerIn: parent
                            text: App.controllers.activeGamepadFamily === "playstation" || App.controllers.activeGamepadFamily === "steamDeck"
                                  ? "R1" : (App.controllers.activeGamepadFamily === "nintendo" ? "R" : "RB")
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textCaption
                            font.weight: Font.DemiBold
                            color: Theme.muted
                        }
                    }

                    Item { Layout.fillWidth: true }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Tokens.pagePadding
                Layout.rightMargin: Tokens.pagePadding
                Layout.topMargin: Tokens.s5
                Layout.bottomMargin: Tokens.s2
                spacing: Tokens.s2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    AbstractButton {
                        id: backChevron
                        visible: shell.backVisible
                        Layout.alignment: Qt.AlignTop
                        implicitWidth: Math.max(Tokens.minTouch, Tokens.cardControlHeight)
                        implicitHeight: Math.max(Tokens.minTouch, Tokens.cardControlHeight)
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus

                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Back")

                        onClicked: shell.requestNavigation(function () { contentStack.pop(); })

                        background: Rectangle {
                            visible: backChevron.visualFocus
                            radius: Tokens.radiusChip
                            color: "transparent"
                            border.width: 1
                            border.color: Theme.primary

                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: -Tokens.s1
                                radius: Tokens.radiusChip + Tokens.s1
                                color: "transparent"
                                border.width: 2
                                border.color: Theme.focusRing
                            }
                        }
                        contentItem: Text {
                            text: "‹"
                            font.family: Tokens.sansFamily
                            font.pixelSize: Tokens.textTitle
                            color: backChevron.hovered ? Theme.primary : Theme.muted
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    GridLayout {
                        id: titleRow
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        readonly property bool stacked: shell.compactHeader
                        columns: (titleRow.stacked ? 1 : 2) + (addBinding.visible ? 1 : 0)
                        columnSpacing: Tokens.s4
                        rowSpacing: Tokens.s2

                        Label {
                            id: titleLabel
                            text: shell.headerTitle
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textTitle
                            font.bold: true
                            elide: Text.ElideRight
                            Layout.fillWidth: shell.compactHeader || !headerPillsFlow.visible
                            Layout.minimumWidth: addBinding.visible ? implicitWidth : 0
                            Layout.maximumWidth: (!shell.compactHeader && headerPillsFlow.visible)
                                                 ? Math.max(160, Math.round(shell.contentWidth * 0.45))
                                                 : shell.contentWidth
                            Layout.alignment: Qt.AlignVCenter
                        }

                        // Keep the Home action in the title row when sessions wrap below it.
                        Kit.OutlineButton {
                            id: addBinding
                            readonly property string label: shell._cur && shell._cur.headerAddBinding !== undefined
                                                            ? shell._cur.headerAddBinding : ""
                            readonly property bool plusOnly: titleRow.width < titleLabel.implicitWidth
                                + titleRow.columnSpacing + labelMetrics.advanceWidth + leftPadding + rightPadding
                            visible: label.length > 0
                            Layout.row: 0
                            Layout.column: titleRow.stacked || !shell.hasSessions ? 1 : 2
                            Layout.minimumWidth: Math.max(Tokens.minTouch, implicitWidth)
                            Layout.minimumHeight: Tokens.minTouch
                            size: Kit.DishButton.Small
                            text: addBinding.plusOnly ? "+" : addBinding.label
                            Accessible.name: addBinding.label
                            onClicked: shell.openSetupWizard("")

                            TextMetrics {
                                id: labelMetrics
                                font: addBinding.font
                                text: addBinding.label
                            }
                            Kit.DishToolTip {
                                visible: addBinding.plusOnly && (addBinding.hovered || addBinding.visualFocus)
                                text: addBinding.label
                            }
                        }

                        Flow {
                            id: headerPillsFlow
                            Layout.row: titleRow.stacked ? 1 : 0
                            Layout.column: titleRow.stacked ? 0 : 1
                            Layout.columnSpan: titleRow.stacked && addBinding.visible ? 2 : 1
                            visible: shell.hasSessions
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.alignment: Qt.AlignVCenter
                            spacing: Tokens.s3

                            Kit.SessionDisclosure {
                                id: sessionDisclosure
                                visible: shell.hasSessions
                                compactMode: shell.sessionCompact
                                summary: shell.sessionPillLabel
                                onClicked: {
                                    sessionPopover.close();
                                    shell.sessionCompact = !shell.sessionCompact;
                                }
                            }

                            // Multi-PC header session pill (S0-S9): opens SessionPopover.
                            AbstractButton {
                                id: sessionPill
                                visible: shell.hasSessions && !shell.sessionCompact
                                leftPadding: Tokens.s4
                                rightPadding: Tokens.s4
                                implicitWidth: pillRow.implicitWidth + sessionPill.leftPadding
                                               + sessionPill.rightPadding
                                implicitHeight: Math.max(Tokens.minTouch,
                                                         pillRow.implicitHeight + Tokens.s3)
                                width: headerPillsFlow.width > 0
                                       ? Math.min(sessionPill.implicitWidth, headerPillsFlow.width)
                                       : sessionPill.implicitWidth
                                hoverEnabled: true
                                focusPolicy: Qt.StrongFocus

                                Accessible.role: Accessible.Button
                                Accessible.name: shell.sessionPillLabel

                                onVisibleChanged: if (!sessionPill.visible) sessionPopover.close()
                                onClicked: sessionPopover.opened ? sessionPopover.close() : sessionPopover.open()

                                background: Rectangle {
                                    radius: Tokens.radiusPill
                                    color: shell.hasErrorSession ? Theme.errorFill
                                         : shell.troubleSessionCount > 0 ? Theme.warningFill
                                         : Theme.sessionPillFill
                                    border.width: sessionPill.visualFocus ? 2 : 1
                                    border.color: sessionPill.visualFocus ? Theme.focusRing
                                                : Theme.highContrast ? Theme.outlineStrong
                                                : Theme.outline

                                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                                }

                                contentItem: RowLayout {
                                    id: pillRow
                                    spacing: Tokens.s3

                                    Kit.StatusMark {
                                        Layout.alignment: Qt.AlignVCenter
                                        token: shell.hasErrorSession ? "error"
                                             : shell.troubleSessionCount > 0 ? "warning"
                                             : "success"
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        text: shell.sessionPillLabel
                                        font.pixelSize: Tokens.textDetail
                                        font.weight: Font.DemiBold
                                        color: shell.hasErrorSession ? Theme.error
                                             : shell.troubleSessionCount > 0 ? Theme.warning
                                             : Theme.sessionPillText
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        text: "▾"
                                        font.family: Tokens.sansFamily
                                        font.pixelSize: Tokens.textDetail
                                        color: shell.hasErrorSession ? Theme.error
                                             : shell.troubleSessionCount > 0 ? Theme.warning
                                             : Theme.sessionPillText
                                        Accessible.ignored: true
                                    }
                                }

                                SessionPopover {
                                    id: sessionPopover
                                    y: sessionPill.height + Tokens.s2
                                    x: 0
                                    onOpenPc: function (connectionId, label) {
                                        shell.requestNavigation(function () {
                                            shell.pushDetail("pages/PcDetailPage.qml", label,
                                                             { connectionId: connectionId });
                                        });
                                    }
                                    onOpenPowerSettings: {
                                        shell.requestNavigation(function () {
                                            shell.selectDestination(3);
                                        });
                                    }
                                }
                            }

                            // App-wide microphone chip (uses DishTokens.h micChipLive token).
                            AbstractButton {
                                id: micChip
                                readonly property bool live: App.controllers.micIndicator === "live"
                                visible: shell.hasSessions && App.controllers.micIndicator !== "hidden"
                                leftPadding: Tokens.s4
                                rightPadding: Tokens.s4
                                implicitWidth: shell.sessionCompact ? Tokens.minTouch : micChipText.implicitWidth + micChip.leftPadding
                                               + micChip.rightPadding
                                implicitHeight: Math.max(Tokens.minTouch,
                                                         micChipText.implicitHeight + Tokens.s3)
                                width: headerPillsFlow.width > 0
                                       ? Math.min(micChip.implicitWidth, headerPillsFlow.width)
                                       : micChip.implicitWidth
                                hoverEnabled: true
                                focusPolicy: Qt.StrongFocus

                                Accessible.role: Accessible.Button
                                Accessible.name: micChip.live
                                                 ? qsTr("Microphone is live. Click to mute it.")
                                                 : qsTr("Microphone muted. Click to unmute it.")

                                onClicked: App.controllers.toggleAllMics()

                                background: Rectangle {
                                    radius: Tokens.radiusPill
                                    color: micChip.live ? Theme.errorFill : Theme.surfaceDim
                                    border.width: micChip.visualFocus ? 2 : 1
                                    border.color: micChip.visualFocus ? Theme.focusRing : Theme.outline

                                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                                }
                                Accessible.checked: micChip.live
                                contentItem: Item {
                                    Text {
                                        anchors.fill: parent
                                        visible: !shell.sessionCompact
                                        id: micChipText
                                        text: micChip.live ? qsTr("Mic live") : qsTr("Mic muted")
                                        font.family: Tokens.monoFamily
                                        font.pixelSize: Tokens.textCaption
                                        font.letterSpacing: Tokens.sectionLetterSpacing
                                        font.capitalization: Font.AllUppercase
                                        color: micChip.live ? Theme.micChipLive : Theme.mutedStrong
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                        elide: Text.ElideRight
                                    }
                                    Kit.BrandGlyph {
                                        visible: shell.sessionCompact
                                        anchors.centerIn: parent
                                        width: Tokens.glyphSm
                                        height: Tokens.glyphSm
                                        glyph: "cap-mic"
                                        tintColor: micChip.live ? Theme.micChipLive : Theme.mutedStrong
                                    }
                                    Kit.DishToolTip {
                                        visible: shell.sessionCompact && (micChip.hovered || micChip.visualFocus)
                                        text: micChip.Accessible.name
                                    }
                                }
                            }
                        }
                    }

                    UpdatePill {
                        id: updatePill
                        Layout.preferredWidth: Tokens.minTouch
                        Layout.preferredHeight: Tokens.minTouch
                        Layout.alignment: Qt.AlignTop
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: shell.headerSub.length > 0 || shell.headerProgress.length > 0
                    spacing: Tokens.s4

                    // Page-wide discovery stays here as the inventory scrolls.
                    Label {
                        id: progressLabel
                        visible: shell.headerProgress.length > 0
                        text: shell.headerProgress
                        Accessible.ignored: true
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                        Layout.maximumWidth: Math.max(0, titleRow.width - Tokens.glyphXl - Tokens.s4)
                    }
                    Kit.DishProgressBar {
                        visible: progressLabel.visible
                        Layout.fillWidth: true
                        Layout.minimumWidth: Tokens.glyphXl
                        Layout.maximumWidth: Tokens.cardWidth
                        Accessible.role: Accessible.ProgressBar
                        Accessible.name: shell.headerProgress
                    }

                    Kit.StatusMark {
                        token: shell.headerDot
                        visible: shell.headerDot.length > 0 && shell.headerSub.length > 0
                    }
                    Label {
                        visible: shell.headerSub.length > 0
                        Layout.minimumWidth: 0
                        text: shell.headerSub
                        color: Theme.muted
                        font.pixelSize: Tokens.textSummary
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }

            StackView {
                id: contentStack
                Layout.fillWidth: true
                Layout.fillHeight: true
                background: null
                readonly property var shellApi: shell
                clip: true

                pushEnter: Transition {
                    NumberAnimation {
                        property: "opacity"
                        from: 0
                        to: 1
                        duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                        easing.type: Easing.OutCubic
                    }
                }
                pushExit: Transition {
                    NumberAnimation {
                        property: "opacity"
                        from: 1
                        to: 0
                        duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                        easing.type: Easing.OutCubic
                    }
                }
                popEnter: Transition {
                    NumberAnimation {
                        property: "opacity"
                        from: 0
                        to: 1
                        duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                        easing.type: Easing.OutCubic
                    }
                }
                popExit: Transition {
                    NumberAnimation {
                        property: "opacity"
                        from: 1
                        to: 0
                        duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                        easing.type: Easing.OutCubic
                    }
                }
                replaceEnter: Transition {
                    NumberAnimation {
                        property: "opacity"
                        from: 0
                        to: 1
                        duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                        easing.type: Easing.OutCubic
                    }
                }
                replaceExit: Transition {
                    NumberAnimation {
                        property: "opacity"
                        from: 1
                        to: 0
                        duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                        easing.type: Easing.OutCubic
                    }
                }

                onDepthChanged: {
                    if (contentStack.depth <= 1)
                        shell.currentTitle = shell.destinations[shell.currentIndex].label;
                }

                // Retained lazy per-tab StackViews live at depth 1 so switching
                // tabs preserves scroll/filter state while every root page keeps
                // a valid `StackView.view.shellApi`.
                initialItem: StackLayout {
                    id: rootTabs
                    currentIndex: shell.currentIndex

                    StackView {
                        id: tabHomeStack
                        readonly property var shellApi: shell
                        background: null
                        initialItem: Qt.resolvedUrl(shell.destinations[0].source)
                    }
                    StackView {
                        id: tabControllersStack
                        readonly property var shellApi: shell
                        property bool loaded: false
                        background: null
                    }
                    StackView {
                        id: tabConnectionsStack
                        readonly property var shellApi: shell
                        property bool loaded: false
                        background: null
                    }
                    StackView {
                        id: tabSettingsStack
                        readonly property var shellApi: shell
                        property bool loaded: false
                        background: null
                    }
                }
            }

            // D-100 Handheld 36 px bottom contextual Button Prompt Bar
            HandheldPromptBar {
                id: handheldPromptBar
                objectName: "handheldPromptBar"
                visible: shell.handheldMode
                Layout.fillWidth: true
                confirmLabel: (shell._cur && shell._cur.promptConfirmLabel !== undefined)
                              ? String(shell._cur.promptConfirmLabel)
                              : qsTr("Select")
                secondaryLabel: (shell._cur && shell._cur.promptSecondaryLabel !== undefined)
                                ? String(shell._cur.promptSecondaryLabel)
                                : ""
                tertiaryLabel: (shell._cur && shell._cur.promptTertiaryLabel !== undefined)
                               ? String(shell._cur.promptTertiaryLabel)
                               : ""
                backLabel: (shell._cur && shell._cur.promptBackLabel !== undefined)
                           ? String(shell._cur.promptBackLabel)
                           : (shell.backVisible ? qsTr("Back") : "")
                showTabSwitch: contentStack.depth <= 1
            }
        }
    }

    CustomConnectionDialog { id: deepLinkCustomDialog }
    PlayQuickSettingsDrawer {
        id: shellQuickSettingsDrawer
        anchors.fill: parent
    }

    // Single shell-owned pairing dialogs (D-96 pairing continuity): navigating
    // between Home, Connections, PcDetailPage, or the wizard never tears down
    // or cancels an active pairing code.
    PairingDialog {
        id: shellPairDialog
        objectName: "shellPairingDialog"
        onClosed: shell.pairingDialogClosed(
            shellPairDialog.serverId,
            shellPairDialog.pairedApproved || App.connections.reversePairing.phase === "approved")
    }
    MoonlightPairingDialog {
        id: shellMoonlightPairDialog
        objectName: "shellMoonlightPairingDialog"
    }
    PlayDestinationSheet {
        id: shellDestinationSheet
        objectName: "shellDestinationSheet"
        onDestinationChosen: function (pcId, target, label) {
            const next = Object.assign({}, shell.preferredPlayTargets);
            next[pcId] = { target: target, label: label };
            shell.preferredPlayTargets = next;
        }
    }
    MultiStreamJoinDialog {
        id: shellMultiStreamJoin
        objectName: "shellMultiStreamJoinDialog"
    }

    Kit.NotificationToastHost {
        id: toastHost
        anchors.fill: parent
        z: shell.modalDialogOpen ? 0 : 10
        extraBottomMargin: {
            const cur = shell._cur;
            const key = "footer";
            const f = cur && cur[key] ? cur[key] : null;
            const pageFooter = (f && f.visible) ? f.height : 0;
            const handheldInset = shell.handheldMode ? (Tokens.handheldPromptBar + Tokens.s3) : 0;
            return Math.max(pageFooter, handheldInset);
        }
    }
    Connections {
        target: App
        function onErrorMessage(message) { toastHost.show(message); }
        function onToastRequested(message, severity, actionLabel, actionToken) {
            if (actionLabel && actionLabel.length > 0 && actionToken && actionToken.length > 0) {
                toastHost.show(message, severity, actionLabel, function () {
                    App.triggerToastAction(actionToken);
                });
            } else {
                toastHost.show(message, severity);
            }
        }
    }

    Connections {
        target: App.updates
        function onUpdateNotice(token, version) {
            if (App.settings.runningInFlatpak)
                return;
            if (token === "available")
                toastHost.show(qsTr("Update available: Dish %1. See Settings for the release.")
                               .arg(version), "success");
            else if (token === "unsupported")
                toastHost.show(qsTr("This version of Dish is no longer supported. Please update."),
                               "warning");
        }
    }
}
