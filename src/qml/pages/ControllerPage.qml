// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Hardware Controller Detail (D-88):
// 100% immediate-apply hardware configuration (Input path, per-controller features
// including per-controller Light bar, hardware capabilities summary, and tuning
// tools). Binding draft & Apply live exclusively on EditBindingPage.qml.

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
    property bool lightbarOn: true
    property bool micOn: false
    property bool speakerOn: true
    property string steamTrackpads: "none"
    property string trackpadPick: "pad"
    property var trackpadChoices: []
    property string hostTouchpadMode: "pad"

    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null
    readonly property bool compactRows: page.availableWidth < Tokens.windowMedium
                                        || Tokens.textScale >= 1.5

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
    readonly property string bindingDot: !page.detail.exists ? "muted"
                                         : page.detail.bound
                                           ? (page.detail.streaming ? "success" : "muted")
                                           : "primary"
    readonly property var capabilityLabels: {
        if (!page.detail.exists)
            return [];
        const items = [];
        if (page.detail.hasMotion === true)
            items.push(qsTr("Motion"));
        if (page.detail.hasTouchpad === true || page.steamTrackpads !== "none")
            items.push(qsTr("Touchpad"));
        if (page.detail.hasRumble === true)
            items.push(qsTr("Rumble"));
        if (page.detail.hasTriggerRumble === true)
            items.push(qsTr("Trigger rumble"));
        if (page.detail.hasTriggerEffects === true)
            items.push(qsTr("Adaptive triggers"));
        if (page.detail.hasLightbar === true)
            items.push(qsTr("Light bar"));
        if (page.detail.hasExtendedButtons === true)
            items.push(qsTr("Extended buttons"));
        if (page.detail.hasMicRoute === true)
            items.push(qsTr("Microphone"));
        if (page.detail.hasSpeakerRoute === true)
            items.push(qsTr("Speaker"));
        if (page.detail.hasHapticRoute === true)
            items.push(qsTr("Haptic audio"));
        return items;
    }

    title: page.headerTitle

    Kit.LiveStat { id: rateFormatter; visible: false }

    function refreshHardwareSwitches() {
        if (!page.detail.exists)
            return;
        page.motionOn = App.controllers.motionEnabledFor(page.slotId);
        page.rumbleOn = App.controllers.rumbleEnabledFor(page.slotId);
        page.lightbarOn = App.controllers.lightbarEnabledFor(page.slotId);
        page.micOn = App.controllers.micEnabledFor(page.slotId);
        page.speakerOn = App.controllers.speakerEnabledFor(page.slotId);
        page.steamTrackpads = App.controllers.steamTrackpadsFor(page.slotId);
        page.trackpadPick = App.controllers.trackpadPickFor(page.slotId);
        page.trackpadChoices = App.controllers.trackpadPickChoicesFor(page.slotId);
        page.hostTouchpadMode = page.detail.boundConnectionId
                                ? App.controllers.touchpadModeFor(page.detail.boundConnectionId)
                                : "pad";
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
        if (nextDetail.slotId && nextDetail.slotId !== page.slotId)
            page.slotId = nextDetail.slotId;
        page.refreshHardwareSwitches();
    }

    function openBindingEditor() {
        if (!page.shellApi || !page.detail.exists)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("EditBindingPage.qml"),
                                 page.detail.bound === true ? qsTr("Edit binding") : qsTr("Add a binding"),
                                 { slotId: page.slotId, slotName: page.detail.name || page.slotName });
    }

    function openSettingsForwarded() {
        if (page.shellApi)
            page.shellApi.selectDestination(3);
    }

    Component.onCompleted: page.refresh()
    StackView.onActivated: page.refresh()

    Connections { target: App; function onStateChanged() { page.refresh(); } }
    Connections {
        target: App.controllers
        function onSlotRatesChanged() { page.refreshLiveRates(); }
        function onLightbarChanged() { page.refreshHardwareSwitches(); }
        function onGlobalFeaturesChanged() { page.refreshHardwareSwitches(); }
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

            // ── Top Binding card/row (navigates to EditBindingPage) ──────────
            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s4

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.StatusDot { token: page.bindingDot }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: page.detail.bound === true
                                      ? (page.detail.streaming === true
                                         ? qsTr("Streaming · %1").arg(page.detail.boundLabel || "")
                                         : qsTr("Waiting · %1").arg(page.detail.boundLabel || ""))
                                      : qsTr("Not bound")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }
                            Label {
                                Layout.fillWidth: true
                                text: page.detail.bound === true && page.detail.emulateName
                                      ? qsTr("%1 · Emulate as %2").arg(page.headerSub).arg(page.detail.emulateName)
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

                        Kit.DishButton {
                            visible: page.detail.bindable === true
                            variant: page.detail.bound === true
                                     ? Kit.DishButton.Outline
                                     : Kit.DishButton.Primary
                            size: Kit.DishButton.Small
                            text: page.detail.bound === true ? qsTr("Open binding ›") : qsTr("Bind")
                            onClicked: page.openBindingEditor()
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

            // ── 1. Input path (immediate apply) ──────────────────────────────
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
                                                 && page.detail.usbDirect === true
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
                                value: page.detail.desiredPath === "direct"
                                       ? qsTr("Direct") : qsTr("Standard")
                                onPicked: function (option) {
                                    const pickedToken = option === qsTr("Direct") ? "direct" : "standard";
                                    App.controllers.setSlotPath(page.slotId, pickedToken);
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

            // ── 2. Per-controller features (100% immediate apply) ────────────
            ColumnLayout {
                visible: page.detail.hasMotion === true
                         || page.detail.hasRumble === true
                         || page.detail.hasLightbar === true
                         || page.steamTrackpads !== "none"
                         || (page.detail.hasTouchpad === true && page.detail.bound === true)
                         || page.detail.hasMicRoute === true
                         || page.detail.micArmed === true
                         || page.detail.hasSpeakerRoute === true
                         || page.detail.hasHapticRoute === true
                Layout.fillWidth: true
                spacing: Tokens.s4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.SectionHeader {
                        label: qsTr("This controller")
                        Layout.fillWidth: true
                    }

                    Kit.OutlineButton {
                        visible: (page.detail.hasMotion === true && !App.controllers.globalMotionEnabled)
                                 || (page.detail.hasRumble === true && !App.controllers.globalRumbleEnabled)
                                 || (page.detail.hasLightbar === true && !App.controllers.lightbarFollowGame)
                                 || ((page.detail.hasTouchpad === true || page.steamTrackpads !== "none")
                                     && !App.controllers.globalTouchpadEnabled)
                        size: Kit.DishButton.Small
                        text: qsTr("Forwarded features")
                        onClicked: page.openSettingsForwarded()
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s5

                        // Steam Controller trackpads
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
                                    text: App.controllers.globalTouchpadEnabled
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
                                    App.controllers.setTrackpadPick(page.slotId, page.trackpadTokenForLabel(label));
                                    page.refresh();
                                }
                            }
                        }

                        // PlayStation touchpad (when bound)
                        GridLayout {
                            Layout.fillWidth: true
                            visible: page.steamTrackpads === "none" && page.detail.hasTouchpad === true
                                     && page.detail.bound === true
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
                                    text: App.controllers.globalTouchpadEnabled
                                          ? qsTr("Forward as controller touchpad, PC mouse pointer, or turn off.")
                                          : qsTr("Touchpad forwarding is currently turned off globally in Settings > Forwarded features.")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Kit.SegmentedControl {
                                options: [qsTr("Touchpad"), qsTr("Mouse"), qsTr("Off")]
                                value: page.hostTouchpadMode === "mouse" ? qsTr("Mouse")
                                     : page.hostTouchpadMode === "off" ? qsTr("Off")
                                     : qsTr("Touchpad")
                                onPicked: function (option) {
                                    const token = option === qsTr("Mouse") ? "mouse"
                                                : option === qsTr("Off") ? "off" : "pad";
                                    if (page.detail.boundConnectionId)
                                        App.controllers.setTouchpadMode(page.detail.boundConnectionId, token);
                                    page.refresh();
                                }
                            }
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            visible: page.detail.hasMotion === true
                            label: qsTr("Motion")
                            description: App.controllers.globalMotionEnabled
                                         ? qsTr("Forward gyro and accelerometer data from this controller.")
                                         : qsTr("Motion is currently turned off globally in Settings > Forwarded features.")
                            checked: page.motionOn
                            onToggled: function (on) {
                                App.controllers.setMotionEnabled(page.slotId, on);
                                page.refreshHardwareSwitches();
                            }
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            visible: page.detail.hasRumble === true
                            label: qsTr("Rumble")
                            description: App.controllers.globalRumbleEnabled
                                         ? qsTr("Forward rumble motors to this controller.")
                                         : qsTr("Rumble is currently turned off globally in Settings > Forwarded features.")
                            checked: page.rumbleOn
                            onToggled: function (on) {
                                App.controllers.setRumbleEnabled(page.slotId, on);
                                page.refreshHardwareSwitches();
                            }
                        }

                        // Per-controller Light bar (D-88): Follow game | Off
                        GridLayout {
                            Layout.fillWidth: true
                            visible: page.detail.hasLightbar === true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s6
                            rowSpacing: Tokens.s3

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s1

                                Label {
                                    text: qsTr("Light bar")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: App.controllers.lightbarFollowGame
                                          ? qsTr("Let games set this controller’s light bar colour, or keep it off.")
                                          : qsTr("Light bar is currently turned off globally in Settings > Forwarded features.")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Kit.SegmentedControl {
                                options: [qsTr("Follow game"), qsTr("Off")]
                                value: page.lightbarOn ? qsTr("Follow game") : qsTr("Off")
                                onPicked: function (option) {
                                    App.controllers.setLightbarEnabled(page.slotId, option === qsTr("Follow game"));
                                    page.refreshHardwareSwitches();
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
                                App.controllers.setMicEnabled(page.slotId, on);
                                page.refreshHardwareSwitches();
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
                                onClicked: App.controllers.toggleSlotMicMute(page.slotId)
                            }
                        }

                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            visible: page.detail.hasSpeakerRoute === true || page.detail.hasHapticRoute === true
                            label: page.detail.hasHapticRoute === true
                                   ? qsTr("Speaker & haptics")
                                   : qsTr("Speaker")
                            description: page.detail.hasHapticRoute === true
                                         ? qsTr("Play game audio and haptic waveforms through this controller.")
                                         : qsTr("Play game audio through this controller’s speaker.")
                            checked: page.speakerOn
                            onToggled: function (on) {
                                App.controllers.setSpeakerEnabled(page.slotId, on);
                                page.refreshHardwareSwitches();
                            }
                        }
                    }
                }
            }

            // ── 3. Hardware capabilities summary ─────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Hardware capabilities") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: Flow {
                        spacing: Tokens.s3

                        Repeater {
                            model: page.capabilityLabels
                            delegate: Kit.CapabilityChip {
                                id: capChip
                                required property string modelData
                                text: capChip.modelData
                                tone: Kit.CapabilityChip.Present
                            }
                        }

                        Kit.CapabilityChip {
                            visible: page.capabilityLabels.length === 0
                            text: qsTr("Sticks & buttons")
                            tone: Kit.CapabilityChip.Neutral
                        }
                    }
                }
            }

            // ── 4. Tuning & hardware tools ───────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Tuning & hardware tools") }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Dead zones")
                    subtitle: qsTr("Adjust stick and trigger dead zones.")
                    onClicked: {
                        if (page.shellApi) {
                            page.shellApi.pushDetail(Qt.resolvedUrl("DeadzoneSettingsPage.qml"),
                                                     qsTr("Dead zones"), {});
                        }
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    visible: page.detail.remappable === true
                    title: qsTr("Configure controls")
                    subtitle: qsTr("Remap raw axes and buttons for this controller.")
                    onClicked: {
                        if (page.shellApi) {
                            page.shellApi.pushDetail(Qt.resolvedUrl("ControlsRemapPage.qml"),
                                                     qsTr("Configure controls"),
                                                     { slotId: page.slotId,
                                                       slotName: page.detail.name });
                        }
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Check buttons & sticks")
                    subtitle: qsTr("Inspect live axes, triggers, buttons, and test hardware feedback.")
                    onClicked: {
                        if (page.shellApi) {
                            page.shellApi.pushDetail(Qt.resolvedUrl("InputInspectorPage.qml"),
                                                     qsTr("Controller inspector"),
                                                     { slotId: page.slotId,
                                                       slotName: page.detail.name });
                        }
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Diagnostics & input test")
                    subtitle: qsTr("Inspect live axes, buttons, motion rates, and session telemetry.")
                    onClicked: {
                        if (page.shellApi) {
                            page.shellApi.pushDetail(Qt.resolvedUrl("DiagnosticsPage.qml"),
                                                     qsTr("Diagnostics"), {});
                        }
                    }
                }
            }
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
            return App.settings.runningInFlatpak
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
}
