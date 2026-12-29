// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MultiStreamRosterDrawer — Protocol v8 Viewers & Admin Roster drawer inside
// Play chrome. Displays every viewer on the current stream with input-policy
// badges ("Interactive" | "Gamepad only" | "View only"), Admin "Pause guest
// input" panic-mute toggle, and non-destructive "Leave stream" action.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: drawer

    property bool drawerOpen: false
    property string pcId: ""
    property int stateRevision: 0

    signal closed()

    readonly property var msState: {
        void drawer.stateRevision;
        return drawer.pcId.length > 0 ? App.play.multiStreamStateFor(drawer.pcId) : ({});
    }
    readonly property var streams: drawer.msState && drawer.msState.streams ? drawer.msState.streams : []
    readonly property var sessions: drawer.msState && drawer.msState.sessions ? drawer.msState.sessions : []
    readonly property int activeViewerCount: Number(drawer.msState && drawer.msState.activeViewerCount
                                                    ? drawer.msState.activeViewerCount : 0)
    readonly property bool isAdmin: Boolean(drawer.msState && drawer.msState.isAdmin)
    readonly property bool panicMuted: Boolean(
        drawer.msState && (drawer.msState.panicMutedGuests
                           || drawer.msState.panicMuted
                           || drawer.msState.panicMuteGuests))

    function openFor(pcId) {
        drawer.pcId = String(pcId || "");
        ++drawer.stateRevision;
        if (drawer.pcId.length > 0)
            App.play.refreshMultiStreamState(drawer.pcId);
        drawer.drawerOpen = true;
        closeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function close() {
        if (!drawer.drawerOpen)
            return;
        drawer.drawerOpen = false;
        drawer.closed();
    }

    function policyLabel(policy) {
        if (policy === "gamepad_only")
            return qsTr("Gamepad only");
        if (policy === "view_only")
            return qsTr("View only");
        return qsTr("Interactive");
    }

    function nextPolicy(policy) {
        if (policy === "interactive")
            return "gamepad_only";
        if (policy === "gamepad_only")
            return "view_only";
        return "interactive";
    }

    Connections {
        target: App.play
        function onScreenStateChanged() { ++drawer.stateRevision; }
    }

    opacity: drawer.drawerOpen ? 1.0 : 0.0
    visible: opacity > 0.0
    enabled: drawer.drawerOpen

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Keys.onEscapePressed: function (event) {
        drawer.close();
        event.accepted = true;
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        onClicked: drawer.close()
    }

    component PillBtn: AbstractButton {
        id: btn
        property bool activeState: false
        property bool dangerState: false

        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch,
                                 btnLbl.implicitHeight + btn.topPadding + btn.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.Button
        Accessible.name: btn.text

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: btn.dangerState ? Theme.playPillErrorFill
                     : btn.activeState ? Theme.playPillActiveFill
                     : btn.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: 1
                border.color: btn.dangerState ? Theme.playPillError
                            : btn.activeState ? Theme.playPillPrimary
                            : Theme.playPillBorder
            }
            Face.FocusFace {
                active: btn.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: Theme.playPillPrimary
            }
        }

        contentItem: Text {
            id: btnLbl
            text: btn.text
            font.pixelSize: Tokens.textDetail
            font.weight: btn.activeState || btn.dangerState ? Font.DemiBold : Font.Normal
            color: btn.dangerState ? Theme.playPillError
                 : btn.activeState ? Theme.playPillPrimary
                 : Theme.playPillText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    Rectangle {
        id: panel
        objectName: "multiStreamRosterPanel"
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: Math.min(Tokens.desktopInspectorWidth,
                        Math.max(Tokens.cardMinWidth, parent.width - Tokens.s8))
        color: Theme.playPillSurface
        border.width: 1
        border.color: Theme.playPillBorder

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Tokens.s6
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Text {
                    text: qsTr("Viewers")
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    color: Theme.playPillText
                    Layout.fillWidth: true
                }

                AbstractButton {
                    id: closeBtn
                    objectName: "multiStreamRosterCloseButton"
                    implicitWidth: Tokens.minTouch
                    implicitHeight: Tokens.minTouch
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Done")
                    onClicked: drawer.close()

                    background: Item {
                        Rectangle {
                            anchors.fill: parent
                            radius: Tokens.radiusButton
                            color: closeBtn.hovered ? Theme.playPillHover : "transparent"
                        }
                        Face.FocusFace {
                            active: closeBtn.visualFocus
                            cornerRadius: Tokens.radiusButton
                            ringColor: Theme.playPillPrimary
                        }
                    }

                    contentItem: Text {
                        text: "×"
                        font.pixelSize: Tokens.textHeading
                        color: Theme.playPillText
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            // Admin panic-mute control
            PillBtn {
                objectName: "multiStreamPanicMuteButton"
                visible: drawer.isAdmin
                Layout.fillWidth: true
                dangerState: drawer.panicMuted
                text: drawer.panicMuted
                      ? qsTr("Resume guest input")
                      : qsTr("Pause guest input")
                onClicked: App.play.setRosterPanicMute(drawer.pcId, !drawer.panicMuted)
            }

            Flickable {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: rosterCol.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: rosterCol
                    width: parent.width
                    spacing: Tokens.s3

                    Text {
                        visible: drawer.streams.length === 0
                        text: drawer.activeViewerCount > 1
                              ? qsTr("%n viewer(s) watching this PC right now.", "", drawer.activeViewerCount)
                              : qsTr("Only this device is viewing right now.")
                        font.pixelSize: Tokens.textDetail
                        color: Theme.playPillMuted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    Repeater {
                        model: drawer.streams
                        delegate: Rectangle {
                            id: streamBox
                            required property var modelData
                            readonly property string streamId: String(modelData.streamId || "")
                            readonly property var viewers: modelData.viewers || []

                            Layout.fillWidth: true
                            implicitHeight: streamCol.implicitHeight + Tokens.s6
                            radius: Tokens.radiusButton
                            color: Theme.playPillHover
                            border.width: 1
                            border.color: Theme.playPillBorder

                            ColumnLayout {
                                id: streamCol
                                anchors.fill: parent
                                anchors.margins: Tokens.s3
                                spacing: Tokens.s2

                                Text {
                                    text: streamBox.modelData.displayLabel
                                          ? String(streamBox.modelData.displayLabel)
                                          : qsTr("Stream %1").arg(streamBox.streamId)
                                    font.pixelSize: Tokens.textCaption
                                    font.weight: Font.DemiBold
                                    color: Theme.playPillMuted
                                    Layout.fillWidth: true
                                }

                                Repeater {
                                    model: streamBox.viewers
                                    delegate: RowLayout {
                                        id: viewerRow
                                        required property var modelData
                                        readonly property string devId: String(viewerRow.modelData.deviceId || "")
                                        readonly property string devName: String(viewerRow.modelData.deviceName || viewerRow.devId)
                                        readonly property string policy: String(viewerRow.modelData.inputPolicy || "interactive")
                                        readonly property bool isSelf: Boolean(viewerRow.modelData.isSelf)
                                        Layout.fillWidth: true
                                        spacing: Tokens.s2

                                        Text {
                                            text: viewerRow.isSelf ? qsTr("%1 (You)").arg(viewerRow.devName) : viewerRow.devName
                                            font.pixelSize: Tokens.textDetail
                                            color: Theme.playPillText
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }

                                        PillBtn {
                                            text: drawer.policyLabel(viewerRow.policy)
                                            enabled: drawer.isAdmin && !viewerRow.isSelf
                                            activeState: viewerRow.policy === "interactive"
                                            onClicked: App.play.setStreamInputPolicy(
                                                drawer.pcId, streamBox.streamId, viewerRow.devId,
                                                drawer.nextPolicy(viewerRow.policy))
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                PillBtn {
                    objectName: "multiStreamLeaveButton"
                    text: qsTr("Leave stream")
                    onClicked: {
                        App.play.leaveMultiStream(drawer.pcId, false);
                        drawer.close();
                    }
                }

                Item { Layout.fillWidth: true }

                PillBtn {
                    text: qsTr("Done")
                    activeState: true
                    onClicked: drawer.close()
                }
            }
        }
    }
}
