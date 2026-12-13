// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Controller detail page (D-70, M-2): immediate per-controller
// switches (Motion, Rumble, Touchpad/Trackpad, Microphone, Speaker) with zero
// Save button and zero leave guard, plus Input path (Standard/Direct), binding
// hand-off to BindingEditorPage, and tuning/diagnostics links.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: page.detail.exists ? page.detail.name : qsTr("Controller")

    property string slotId: ""
    property var detail: ({ exists: false })
    property bool motionOn: true
    property bool rumbleOn: true
    property bool micOn: false
    property bool speakerOn: true
    property string steamTrackpads: "none"
    property string trackpadPick: "pad"
    property var trackpadChoices: []
    property string hostTouchpadMode: "pad"

    readonly property string headerTitle: page.detail.exists ? page.detail.name : qsTr("Controller")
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
                                        : page.detail.bound ? "success" : "primary"

    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null
    readonly property bool compactRows: page.availableWidth < Tokens.windowMedium
                                        || Tokens.textScale >= 1.5

    function refresh() {
        page.detail = App.slotDetail(page.slotId);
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
    }

    Component.onCompleted: page.refresh()

    Connections {
        target: App
        function onStateChanged() { page.refresh(); }
        function onGlobalFeaturesChanged() { page.refresh(); }
        function onDeadzonesChanged() { page.refresh(); }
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
            visible: page.detail.exists
            Layout.fillWidth: true
            spacing: Tokens.sectionGap

            // ── Binding summary ──────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { glyph: "satellite"; label: qsTr("Binding") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s4

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: page.detail.bound
                                      ? qsTr("Sending to %1").arg(page.detail.boundLabel)
                                      : qsTr("Not bound to any PC")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }
                            Label {
                                Layout.fillWidth: true
                                text: page.detail.bound && page.detail.emulateName
                                      ? qsTr("Emulate as %1").arg(page.detail.emulateName)
                                      : qsTr("Choose a PC and controller type to start streaming.")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Kit.KitButton {
                                visible: page.detail.bound || page.detail.bindable
                                text: page.detail.bound ? qsTr("Configure binding") : qsTr("Bind")
                                onClicked: page.openBindingEditor()
                            }

                            Kit.OutlineButton {
                                visible: page.detail.bound
                                text: qsTr("Open PC")
                                onClicked: {
                                    if (page.shellApi && page.detail.boundConnectionId)
                                        page.shellApi.pushDetail(Qt.resolvedUrl("PcDetailPage.qml"),
                                                                 page.detail.boundLabel,
                                                                 { connectionId: page.detail.boundConnectionId });
                                }
                            }

                            Kit.DishButton {
                                visible: page.detail.bound
                                variant: Kit.DishButton.Destructive
                                text: qsTr("Unbind")
                                onClicked: {
                                    if (App.streamingSlotCount > 0)
                                        unbindConfirm.open();
                                    else
                                        page.performUnbind();
                                }
                            }
                        }
                    }
                }
            }

            // ── Input path (Standard / Direct) ───────────────────────────────
            ColumnLayout {
                visible: page.detail.pathSupported === true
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

                                Label {
                                    text: qsTr("USB access mode")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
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
                                    App.setSlotPath(page.slotId,
                                                    option === qsTr("Direct") ? "direct" : "standard");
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

            // ── Immediate per-controller features (M-2) ──────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Features") }

                Kit.Card {
                    Layout.fillWidth: true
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
                                page.refresh();
                            }
                        }

                        // Steam Controller family-accurate trackpad picker ("Touchpad", never "Pad")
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

                        // Standard touchpad picker (DualSense / DualShock 4): "Touchpad", "Mouse", "Off"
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
                                value: page.hostTouchpadMode === "mouse" ? qsTr("Mouse")
                                     : page.hostTouchpadMode === "off" ? qsTr("Off")
                                     : qsTr("Touchpad")
                                onPicked: function (option) {
                                    const token = option === qsTr("Mouse") ? "mouse"
                                                : option === qsTr("Off") ? "off" : "pad";
                                    App.setTouchpadMode(page.detail.boundConnectionId, token);
                                    page.refresh();
                                }
                            }
                        }

                        // Strictly per-controller audio (NEVER global switches per D-4)
                        Kit.LabeledSwitch {
                            Layout.fillWidth: true
                            visible: page.detail.hasMicRoute === true || page.detail.micArmed === true
                            label: qsTr("Microphone")
                            description: qsTr("Opt-in per controller. Streams this controller’s built-in microphone to the PC.")
                            checked: page.micOn
                            onToggled: function (on) {
                                App.setMicEnabled(page.slotId, on);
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
                                page.refresh();
                            }
                        }
                    }
                }
            }

            // ── Tuning & Diagnostics ─────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Tuning & diagnostics") }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Dead zones & motion")
                    subtitle: qsTr("Adjust stick and trigger dead zones.")
                    onClicked: {
                        if (page.shellApi)
                            page.shellApi.pushDetail(Qt.resolvedUrl("DeadzoneSettingsPage.qml"),
                                                     qsTr("Dead zones & motion"), {});
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    visible: page.detail.remappable === true
                    title: qsTr("Configure controls")
                    subtitle: qsTr("Remap raw axes and buttons for this controller.")
                    onClicked: {
                        if (page.shellApi)
                            page.shellApi.pushDetail(Qt.resolvedUrl("ControlsRemapPage.qml"),
                                                     qsTr("Configure controls"),
                                                     { slotId: page.slotId,
                                                       slotName: page.detail.name });
                    }
                }

                Kit.RowButton {
                    Layout.fillWidth: true
                    title: qsTr("Diagnostics & input test")
                    subtitle: qsTr("Inspect live axes, buttons, motion rates, and session telemetry.")
                    onClicked: {
                        if (page.shellApi)
                            page.shellApi.pushDetail(Qt.resolvedUrl("DiagnosticsPage.qml"),
                                                     qsTr("Diagnostics"), {});
                    }
                }
            }
        }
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
            page.performUnbind();
        }
    }

    function openBindingEditor() {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("BindingEditorPage.qml"),
                                 qsTr("Configure binding"),
                                 { slotId: page.slotId });
    }

    function performUnbind() {
        App.unbindSlot(page.slotId);
        if (page.shellApi)
            page.shellApi.toast(qsTr("Binding removed"), "success");
        page.refresh();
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
            return qsTr("Direct claim is busy — another application holds the USB interface.");
        if (failure === "initFailed")
            return qsTr("Direct couldn’t read usable reports from this controller, so it stayed on Standard.");
        if (failure === "dropped")
            return qsTr("The controller disconnected during the Direct claim — replug to retry.");
        return "";
    }
}
