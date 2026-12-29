// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// MultiStreamJoinDialog — Protocol v8 Join choice dialog shown when another
// viewer is already streaming from a v8 Satellite PC:
//   1. "Watch or play together" -> joins the active stream
//   2. "My own virtual screen"  -> spawns an independent virtual display stream
//      (disabled with explanation when virtualDisplayAvailable == false)
//   3. Admin-only "Take over"   -> takes over the existing stream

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
        return dlg.pcId.length > 0 ? App.multiStreamStateFor(dlg.pcId) : ({});
    }
    readonly property var streams: dlg.msState && dlg.msState.streams ? dlg.msState.streams : []
    readonly property var primaryStream: dlg.streams.length > 0 ? dlg.streams[0] : ({})
    readonly property string primaryStreamId: String(dlg.primaryStream.streamId || "")
    readonly property bool virtualAvailable: Boolean(dlg.msState && dlg.msState.virtualDisplayAvailable)
    readonly property bool isAdmin: Boolean(dlg.msState && dlg.msState.isAdmin)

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
            App.refreshMultiStreamState(dlg.pcId);
        dlg.open();
    }

    Connections {
        target: App
        function onScreenStateChanged() { ++dlg.stateRevision; }
    }

    body: [
        Label {
            text: qsTr("Choose whether to join the active session or open your own virtual screen.")
            color: Theme.muted
            font.pixelSize: Tokens.textBase
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },

        Kit.ActionCard {
            objectName: "multiStreamJoinTogetherCard"
            Layout.fillWidth: true
            title: qsTr("Watch or play together")
            subtitle: qsTr("Join the active stream with shared video and sound.")
            enabled: dlg.primaryStreamId.length > 0
            onClicked: {
                App.joinExistingStream(dlg.pcId, dlg.primaryStreamId);
                dlg.close();
            }
        },

        Kit.ActionCard {
            objectName: "multiStreamVirtualScreenCard"
            Layout.fillWidth: true
            title: qsTr("My own virtual screen")
            subtitle: dlg.virtualAvailable
                      ? qsTr("Start an independent virtual display stream without interrupting other viewers.")
                      : qsTr("Virtual displays are not available on this PC right now.")
            enabled: dlg.virtualAvailable
            onClicked: {
                App.createVirtualStream(dlg.pcId, dlg.appId);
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
                App.takeOverStream(dlg.pcId, dlg.primaryStreamId, dlg.appId);
                dlg.close();
            }
        }
    ]
}
