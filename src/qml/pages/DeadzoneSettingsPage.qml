// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dead zones & motion detail, one card per device.
//
// The sliders PRESENT percentages of full axis travel while the persisted values
// stay in the raw units the input processor consumes (stick flat 0..32767,
// trigger flat 0..255) — the mapping lives here so neither the store schema nor
// the hot path changes.
//
// A drag must not hammer the repository: `moved` keeps the tuning live but
// rate-limited to one push per Tokens.durNormal; `committed` (release) is the
// authoritative write.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: deadzonePage

    readonly property string headerTitle: qsTr("Dead zones & motion")
    readonly property string headerSub: qsTr("Per-device tuning, applied live")

    readonly property real stickRange: 32767
    readonly property real triggerRange: 255
    readonly property int percentMax: 30

    function toPercent(raw, range) { return Math.round(raw / range * 100); }
    function fromPercent(pct, range) { return Math.round(pct / 100 * range); }

    // Keyed by deviceId and updated in place so dragging a slider never
    // destroys its delegate or drops focus when live updates echo back.
    ListModel { id: devicesModel }

    // The gesture in flight. Only one slider can be dragged at a time, so one
    // pending triple is enough.
    property string pendingDeviceId: ""
    property int pendingStick: 0
    property int pendingTrigger: 0

    Timer {
        id: livePush
        interval: Tokens.durNormal
        repeat: false
        onTriggered: deadzonePage.flush()
    }

    function pushLive(deviceId, stickPct, triggerPct) {
        deadzonePage.pendingDeviceId = deviceId;
        deadzonePage.pendingStick = stickPct;
        deadzonePage.pendingTrigger = triggerPct;
        if (!livePush.running) {
            livePush.start();
        }
    }

    // Supersedes any pending live push so the gesture ends on exactly one value.
    function commit(deviceId, stickPct, triggerPct) {
        livePush.stop();
        deadzonePage.pendingDeviceId = deviceId;
        deadzonePage.pendingStick = stickPct;
        deadzonePage.pendingTrigger = triggerPct;
        deadzonePage.flush();
    }

    function flush() {
        if (deadzonePage.pendingDeviceId.length === 0) {
            return;
        }
        App.controllers.setDeadzones(deadzonePage.pendingDeviceId,
                         deadzonePage.fromPercent(deadzonePage.pendingStick,
                                                  deadzonePage.stickRange),
                         deadzonePage.fromPercent(deadzonePage.pendingTrigger,
                                                  deadzonePage.triggerRange));
    }

    function syncDevices() {
        const rows = App.controllers.deadzoneDevices();
        const wantIds = {};
        for (let i = 0; i < rows.length; ++i)
            wantIds[rows[i].id] = true;
        for (let i = devicesModel.count - 1; i >= 0; --i) {
            if (!wantIds[devicesModel.get(i).deviceId])
                devicesModel.remove(i);
        }
        for (let i = 0; i < rows.length; ++i) {
            const r = rows[i];
            const entry = {
                deviceId: r.id,
                name: r.name || "",
                hasGyro: r.hasGyro === true,
                stickPct: deadzonePage.toPercent(r.stickFlat, deadzonePage.stickRange),
                triggerPct: deadzonePage.toPercent(r.triggerFlat, deadzonePage.triggerRange),
                forwardMotion: r.forwardMotion === true
            };
            let idx = -1;
            for (let j = 0; j < devicesModel.count; ++j) {
                if (devicesModel.get(j).deviceId === r.id) {
                    idx = j;
                    break;
                }
            }
            if (idx < 0) {
                devicesModel.insert(i, entry);
            } else {
                if (idx !== i)
                    devicesModel.move(idx, i, 1);
                const cur = devicesModel.get(i);
                if (cur.name !== entry.name)
                    devicesModel.setProperty(i, "name", entry.name);
                if (cur.hasGyro !== entry.hasGyro)
                    devicesModel.setProperty(i, "hasGyro", entry.hasGyro);
                if (cur.stickPct !== entry.stickPct)
                    devicesModel.setProperty(i, "stickPct", entry.stickPct);
                if (cur.triggerPct !== entry.triggerPct)
                    devicesModel.setProperty(i, "triggerPct", entry.triggerPct);
                if (cur.forwardMotion !== entry.forwardMotion)
                    devicesModel.setProperty(i, "forwardMotion", entry.forwardMotion);
            }
        }
    }

    Component.onCompleted: deadzonePage.syncDevices()

    Connections {
        target: App.controllers
        function onDeadzonesChanged() { deadzonePage.syncDevices(); }
    }

    ColumnLayout {
        id: bodyRoot
        width: Math.min(Tokens.contentMaxReading, parent ? parent.width : 0)
        spacing: Tokens.s6

        Kit.EmptyState {
            visible: devicesModel.count === 0
            Layout.fillWidth: true
            glyph: "dish-off"
            title: qsTr("No controllers connected")
            body: qsTr("Connect a controller to adjust its dead zones.")
        }

        Repeater {
            model: devicesModel

            delegate: Kit.Card {
                id: deviceCard
                required property string deviceId
                required property string name
                required property bool hasGyro
                required property int stickPct
                required property int triggerPct
                required property bool forwardMotion

                Layout.fillWidth: true

                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    GridLayout {
                        Layout.fillWidth: true
                        columns: bodyRoot.width < Tokens.windowMedium || Tokens.textScale >= 1.5
                                 ? 1 : 2
                        columnSpacing: Tokens.s5
                        rowSpacing: Tokens.s3

                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: deviceCard.name.length > 0
                                  ? deviceCard.name : deviceCard.deviceId
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }

                        Flow {
                            Layout.fillWidth: bodyRoot.width < Tokens.windowMedium
                                              || Tokens.textScale >= 1.5
                            spacing: Tokens.s4

                            Kit.CapabilityChip {
                                tone: deviceCard.hasGyro ? Kit.CapabilityChip.Present
                                                         : Kit.CapabilityChip.Absent
                                text: deviceCard.hasGyro ? qsTr("Gyro") : qsTr("No gyro")
                            }
                            // The repository's own default is a zero flat on both axes.
                            Kit.DishButton {
                                size: Kit.DishButton.Small
                                text: qsTr("Reset")
                                Accessible.name: qsTr("Reset dead zones for %1")
                                                 .arg(deviceCard.name)
                                onClicked: deadzonePage.commit(deviceCard.deviceId, 0, 0)
                            }
                        }
                    }

                    GridLayout {
                        id: tuningGrid
                        readonly property bool twoCol: bodyRoot.width >= Tokens.windowMedium
                                                       && Tokens.textScale < 1.5
                        Layout.fillWidth: true
                        Layout.topMargin: Tokens.s3
                        columns: tuningGrid.twoCol ? 2 : 1
                        columnSpacing: Tokens.s10
                        rowSpacing: Tokens.s5

                        Kit.SliderRow {
                            id: stickSlider
                            Layout.fillWidth: true
                            Layout.preferredWidth: tuningGrid.twoCol ? 1 : -1
                            label: qsTr("Stick dead zone")
                            maxValue: deadzonePage.percentMax
                            value: deviceCard.stickPct
                            onMoved: pct => deadzonePage.pushLive(deviceCard.deviceId, pct,
                                                                  triggerSlider.displayValue)
                            onCommitted: pct => deadzonePage.commit(deviceCard.deviceId, pct,
                                                                    triggerSlider.displayValue)
                        }
                        Kit.SliderRow {
                            id: triggerSlider
                            Layout.fillWidth: true
                            Layout.preferredWidth: tuningGrid.twoCol ? 1 : -1
                            label: qsTr("Trigger dead zone")
                            maxValue: deadzonePage.percentMax
                            value: deviceCard.triggerPct
                            onMoved: pct => deadzonePage.pushLive(deviceCard.deviceId,
                                                                  stickSlider.displayValue, pct)
                            onCommitted: pct => deadzonePage.commit(deviceCard.deviceId,
                                                                    stickSlider.displayValue, pct)
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.topMargin: Tokens.s3
                        implicitHeight: 1
                        color: Theme.outline
                    }

                    Kit.LabeledSwitch {
                        Layout.fillWidth: true
                        visible: deviceCard.hasGyro
                        label: qsTr("Forward motion (gyro)")
                        description: qsTr("Send gyroscope and accelerometer readings to the PC.")
                        checked: deviceCard.forwardMotion
                        onToggled: checked => App.controllers.setMotionEnabled(deviceCard.deviceId, checked)
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.topMargin: Tokens.s2
                        Layout.bottomMargin: Tokens.s2
                        visible: !deviceCard.hasGyro
                        text: qsTr("Motion forwarding unavailable. This device has no gyroscope.")
                        color: Theme.mutedStrong
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            text: qsTr("Overrides are stored per device and take effect immediately.")
            color: Theme.muted
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
        }
    }
}
