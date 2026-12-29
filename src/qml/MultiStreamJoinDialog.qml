// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MultiStreamJoinDialog — Protocol v8 Join choice dialog shown when another
// viewer is already streaming from a v8 Satellite PC (D-112, MS-LIN-04):
//   1. "Join stream" (enabled for BOTH Admin & Guest via activeDisplayId / hasOtherViewer!)
//   2. Idle physical monitor choices ("Start on <Monitor>") when available
//   3. "Start new screen" (virtual display) with honest snake_case separateScreenReason copy
//   4. Admin-only "Take over"

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Kit.ContentDialog {
    id: dlg

    property string pcId: ""
    property string pcName: ""
    property string appId: ""
    property int stateRevision: 0

    readonly property var msState: {
        void dlg.stateRevision;
        return dlg.pcId.length > 0 ? App.play.multiStreamStateFor(dlg.pcId) : ({});
    }
    readonly property var streams: dlg.msState && dlg.msState.streams ? dlg.msState.streams : []
    readonly property var unusedPhysicalDisplays: dlg.msState && dlg.msState.unusedPhysicalDisplays
                                                  ? dlg.msState.unusedPhysicalDisplays : []
    readonly property var primaryStream: dlg.streams.length > 0 ? dlg.streams[0] : ({})
    readonly property string primaryStreamId: String(dlg.primaryStream.streamId || "")
    readonly property string activeDisplayId: String(dlg.msState && dlg.msState.activeDisplayId
                                                     ? dlg.msState.activeDisplayId : "")
    readonly property bool canJoinStream: Boolean(dlg.msState && dlg.msState.canJoinActiveStream)
                                          || dlg.activeDisplayId.length > 0
                                          || dlg.primaryStreamId.length > 0
                                          || Boolean(dlg.msState && dlg.msState.hasOtherViewer)
    readonly property bool virtualAvailable: Boolean(dlg.msState && dlg.msState.canCreateVirtualDisplay)
                                             || Boolean(dlg.msState && dlg.msState.virtualDisplayAvailable)
    readonly property string separateScreenReason: String(
        dlg.msState && dlg.msState.separateScreenReason
        ? dlg.msState.separateScreenReason
        : (dlg.msState && dlg.msState.virtualDisplayUnavailableReason
           ? dlg.msState.virtualDisplayUnavailableReason : ""))
    readonly property bool isAdmin: Boolean(dlg.msState && dlg.msState.isAdmin)

    readonly property string virtualUnavailableSubtitle: {
        if (dlg.separateScreenReason === "driver_not_installed")
            return qsTr("Install the virtual display driver in Satellite on this PC to start a separate screen.");
        if (dlg.separateScreenReason === "driver_outdated")
            return qsTr("Update the virtual display driver in Satellite on this PC to start a separate screen.");
        if (dlg.separateScreenReason === "driver_unhealthy")
            return qsTr("The virtual display driver on this PC needs attention in Satellite.");
        if (dlg.separateScreenReason === "limit_reached")
            return qsTr("All virtual screens on this PC are already in use.");
        if (dlg.separateScreenReason === "os_unsupported"
            || dlg.separateScreenReason === "single_display_only")
            return qsTr("Separate virtual screens are not supported on this PC.");
        return qsTr("Virtual displays are not available on this PC right now.");
    }

    eyebrow: dlg.pcName
    heading: qsTr("Already streaming on %1").arg(dlg.pcName.length > 0 ? dlg.pcName : qsTr("this PC"))
    acceptText: ""
    rejectText: qsTr("Cancel")

    function openFor(pcId, pcName, appId) {
        dlg.pcId = String(pcId || "");
        dlg.pcName = String(pcName || "");
        dlg.appId = String(appId || "");
        ++dlg.stateRevision;
        if (dlg.pcId.length > 0)
            App.play.refreshMultiStreamState(dlg.pcId);
        dlg.open();
    }

    Connections {
        target: App.play
        function onScreenStateChanged() { ++dlg.stateRevision; }
    }

    body: [
        Label {
            text: qsTr("Choose whether to join the active stream or start your own separate screen.")
            color: Theme.muted
            font.pixelSize: Tokens.textBase
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },

        Kit.ActionCard {
            objectName: "multiStreamJoinTogetherCard"
            Layout.fillWidth: true
            title: qsTr("Join stream")
            subtitle: qsTr("Watch or play together on the active stream.")
            enabled: dlg.canJoinStream
            onClicked: {
                const target = dlg.primaryStreamId.length > 0
                               ? dlg.primaryStreamId : dlg.activeDisplayId;
                App.play.joinExistingStream(dlg.pcId, target);
                dlg.close();
            }
        },

        Repeater {
            model: dlg.unusedPhysicalDisplays
            delegate: Kit.ActionCard {
                id: physCard
                required property var modelData
                readonly property string dispId: String(physCard.modelData.id || "")
                readonly property string dispLabel: String(physCard.modelData.label || qsTr("Monitor"))
                Layout.fillWidth: true
                title: qsTr("Start on %1").arg(physCard.dispLabel)
                subtitle: qsTr("Use this unused physical monitor without interrupting other viewers.")
                onClicked: {
                    App.play.createStreamOnPhysicalDisplay(dlg.pcId, physCard.dispId, dlg.appId);
                    dlg.close();
                }
            }
        },

        Kit.ActionCard {
            objectName: "multiStreamVirtualScreenCard"
            Layout.fillWidth: true
            title: qsTr("Start new screen")
            subtitle: dlg.virtualAvailable
                      ? qsTr("Start an independent virtual display stream without interrupting other viewers.")
                      : dlg.virtualUnavailableSubtitle
            enabled: dlg.virtualAvailable
            onClicked: {
                App.play.createVirtualStream(dlg.pcId, dlg.appId);
                dlg.close();
            }
        },

        Kit.DishButton {
            objectName: "multiStreamTakeOverButton"
            visible: dlg.isAdmin && dlg.primaryStreamId.length > 0
            variant: Kit.DishButton.Destructive
            text: qsTr("Take over")
            Layout.fillWidth: true
            onClicked: {
                App.play.takeOverStream(dlg.pcId, dlg.primaryStreamId, dlg.appId);
                dlg.close();
            }
        }
    ]
}
