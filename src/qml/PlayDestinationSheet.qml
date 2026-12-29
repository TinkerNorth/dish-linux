// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayDestinationSheet — Unified destination picker ("This device" + live TVs)
// used from Home PlayCard ("Play on: …"), PcDetailPage, and PlayCommandOverlay
// ("Move screen to…"). Automatically polls GET /api/screen/targets every 2 s
// strictly while visible (retiring manual "Look for TVs" and continuous
// background polling) and prefers "Dish on TV (Recommended)" over Chromecast
// when a TV runs native Dish.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit
import Dish.Kit.Face as Face

Kit.ContentDialog {
    id: sheet

    property string pcId: ""
    property string pcName: ""
    property string selectedTarget: "this_device"
    property bool moveMode: false
    property int stateRevision: 0

    signal destinationChosen(string pcId, string target, string label)

    readonly property var section: {
        void sheet.stateRevision;
        return sheet.pcId.length > 0 ? App.play.screenSectionFor(sheet.pcId) : ({});
    }
    readonly property var targets: sheet.section && sheet.section.targets
                                   ? sheet.section.targets : []
    readonly property string activeCastTarget: {
        const cur = sheet.section && sheet.section.currentShowOn
                    ? String(sheet.section.currentShowOn) : "";
        return cur.startsWith("cast:") ? cur : "";
    }

    eyebrow: sheet.pcName
    heading: sheet.moveMode ? qsTr("Move screen to") : qsTr("Play on")
    acceptText: ""
    rejectText: qsTr("Close")

    function openFor(pcId, pcName, currentTarget, isMove) {
        sheet.pcId = String(pcId || "");
        sheet.pcName = String(pcName || "");
        sheet.selectedTarget = String(currentTarget || "this_device");
        sheet.moveMode = Boolean(isMove);
        ++sheet.stateRevision;
        if (sheet.pcId.length > 0)
            App.play.refreshScreenTargets(sheet.pcId);
        sheet.open();
    }

    onOpened: thisDeviceRow.forceActiveFocus(Qt.TabFocusReason)

    Connections {
        target: App.play
        function onScreenStateChanged() { ++sheet.stateRevision; }
    }

    // Automatic 2 s Cast target discovery strictly while this sheet is open.
    Timer {
        id: pollTimer
        interval: 2000
        repeat: true
        running: sheet.opened && sheet.pcId.length > 0
        onTriggered: App.play.refreshScreenTargets(sheet.pcId)
    }

    component TargetRow: AbstractButton {
        id: rowBtn
        property string titleText: ""
        property string subtitleText: ""
        property string badgeText: ""
        property bool activeState: false

        Layout.fillWidth: true
        implicitHeight: Math.max(Tokens.minTouch, rowLayout.implicitHeight + Tokens.s4)
        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.Button
        Accessible.name: rowBtn.titleText

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: rowBtn.activeState ? Theme.primaryFill
                     : rowBtn.hovered ? Theme.primaryHover
                     : Theme.surfaceDim
                border.width: 1
                border.color: rowBtn.activeState ? Theme.primary : Theme.outline
            }
            Face.FocusFace {
                active: rowBtn.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: Theme.focusRing
            }
        }

        contentItem: RowLayout {
            id: rowLayout
            spacing: Tokens.s3

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    Label {
                        text: rowBtn.titleText
                        color: rowBtn.activeState ? Theme.primary : Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    Rectangle {
                        visible: rowBtn.badgeText.length > 0
                        radius: Tokens.radiusPill
                        color: Theme.primaryFill
                        implicitWidth: badgeLbl.implicitWidth + Tokens.s4
                        implicitHeight: badgeLbl.implicitHeight + Tokens.s2

                        Label {
                            id: badgeLbl
                            anchors.centerIn: parent
                            text: rowBtn.badgeText
                            color: Theme.primary
                            font.pixelSize: Tokens.textCaption
                            font.weight: Font.DemiBold
                        }
                    }
                }

                Label {
                    visible: rowBtn.subtitleText.length > 0
                    text: rowBtn.subtitleText
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }
    }

    body: [
        TargetRow {
            id: thisDeviceRow
            objectName: "playDestinationThisDevice"
            titleText: qsTr("This device")
            subtitleText: sheet.moveMode
                          ? qsTr("Pull the screen onto this device.")
                          : qsTr("Watch and play directly on this screen.")
            activeState: sheet.selectedTarget === "this_device" && sheet.activeCastTarget.length === 0
            onClicked: {
                if (sheet.moveMode && sheet.pcId.length > 0)
                    App.play.showScreenHere(sheet.pcId);
                sheet.destinationChosen(sheet.pcId, "this_device", qsTr("This device"));
                sheet.close();
            }
        },

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2

                Kit.Eyebrow {
                    text: qsTr("TVs on your network")
                    Layout.fillWidth: true
                }

                Label {
                    text: qsTr("Scanning")
                    color: Theme.muted
                    font.pixelSize: Tokens.textCaption
                }
            }

            Label {
                visible: sheet.targets.length === 0
                text: qsTr("Looking for Dish on TV and Chromecast devices on the same network as %1.")
                      .arg(sheet.pcName.length > 0 ? sheet.pcName : qsTr("this PC"))
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            Repeater {
                model: sheet.targets
                delegate: TargetRow {
                    id: targetRow
                    required property var modelData
                    readonly property string targetId: String(targetRow.modelData.id || "")
                    readonly property bool hasNativeDish: Boolean(targetRow.modelData.hasNativeDish)
                                                          && Boolean(targetRow.modelData.nativeDishOnline)
                    readonly property bool audioOnly: Boolean(targetRow.modelData.audioOnly)
                    titleText: String(targetRow.modelData.name || targetRow.targetId)
                    badgeText: targetRow.hasNativeDish
                               ? qsTr("Dish on TV (Recommended)")
                               : (targetRow.audioOnly ? qsTr("Speaker") : qsTr("Chromecast"))
                    subtitleText: targetRow.hasNativeDish
                                  ? qsTr("Dish on TV is available on this TV; selects Chromecast here.")
                                  : (targetRow.audioOnly
                                     ? qsTr("Sound output only.")
                                     : qsTr("Cast screen over local network."))
                    activeState: sheet.activeCastTarget === targetRow.targetId
                                 || sheet.selectedTarget === targetRow.targetId
                    onClicked: {
                        if (sheet.pcId.length > 0 && targetRow.targetId.length > 0)
                            App.play.showScreenOn(sheet.pcId, targetRow.targetId);
                        sheet.destinationChosen(sheet.pcId, targetRow.targetId, targetRow.titleText);
                        sheet.close();
                    }
                }
            }
        }
    ]
}
