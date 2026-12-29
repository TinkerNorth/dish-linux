// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Item {
    id: dialogs

    required property string connectionId
    required property var detail
    required property var screenSection
    required property bool isMoonlight
    required property string pendingCloseAppId
    required property string pendingCloseAppName
    required property bool pendingCloseAppCurrent
    required property string pendingForceCloseAppId
    required property string pendingForceCloseAppName

    signal pcForgotten()

    function openCloseApp() { closeAppConfirm.open(); }
    function openForceCloseApp() { forceCloseAppConfirm.open(); }
    function openForget(padNames) {
        forgetConfirm.pads = padNames;
        forgetConfirm.open();
    }
    function closeEditAddress() { editAddressDialog.close(); }

    function openEditAddress() {
        App.connections.clearEditConnectionAddressState();
        const hostBase = (dialogs.detail.hostname && String(dialogs.detail.hostname).length > 0)
                         ? String(dialogs.detail.hostname)
                         : String(dialogs.detail.address || "");
        const defaultPort = dialogs.isMoonlight ? 47989 : 9443;
        const portVal = Number(dialogs.detail.httpPort || defaultPort);
        const formattedHost = (portVal > 0 && portVal !== defaultPort)
                              ? (hostBase.indexOf(":") >= 0 && hostBase.indexOf("[") < 0
                                 ? "[" + hostBase + "]:" + portVal
                                 : hostBase + ":" + portVal)
                              : hostBase;
        editAddressField.text = formattedHost;
        editNameField.text = String(dialogs.detail.label || "");
        editUdpPortField.text = dialogs.detail.udpPort && Number(dialogs.detail.udpPort) > 0
                                ? String(dialogs.detail.udpPort) : "9876";
        editAddressDialog.open();
        editAddressField.forceActiveFocus();
    }

    function submitEditAddress() {
        if (App.connections.editAddressBusy)
            return;
        let udpVal = 0;
        if (!dialogs.isMoonlight) {
            const rawUdp = editUdpPortField.text.trim();
            if (rawUdp.length > 0) {
                if (!/^[0-9]+$/.test(rawUdp)) {
                    App.connections.editConnectionAddress(dialogs.connectionId, editAddressField.text.trim(),
                                                          -1, editNameField.text.trim());
                    return;
                }
                udpVal = parseInt(rawUdp, 10);
                if (udpVal <= 0 || udpVal > 65535) {
                    App.connections.editConnectionAddress(dialogs.connectionId, editAddressField.text.trim(),
                                                          -1, editNameField.text.trim());
                    return;
                }
            }
        }
        App.connections.editConnectionAddress(dialogs.connectionId,
                                              editAddressField.text.trim(),
                                              udpVal,
                                              editNameField.text.trim());
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        eyebrow: qsTranslate("PcDetailPage", "Screen and sound")
        heading: qsTranslate("PcDetailPage", "Close %1?").arg(dialogs.pendingCloseAppName)
        bodyText: {
            const ms = dialogs.screenSection.multiStream || {};
            const vc = Number(ms.activeViewerCount || 0);
            if (vc > 1) {
                return qsTranslate("PcDetailPage",
                                   "Closes %1 for all %n viewers. Unsaved progress may be lost.", "", vc)
                    .arg(dialogs.pendingCloseAppName);
            }
            return qsTranslate("PcDetailPage",
                               "The PC asks the app to close. Anything not saved in the app may be lost.")
                   + (dialogs.pendingCloseAppCurrent
                      ? "\n" + qsTranslate("PcDetailPage",
                                           "The picture stops on every device when it has closed.")
                      : "");
        }
        acceptText: qsTranslate("PcDetailPage", "Close app")
        rejectText: qsTranslate("PcDetailPage", "Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (dialogs.pendingCloseAppId.length > 0)
                App.play.closeScreenApp(dialogs.connectionId, dialogs.pendingCloseAppId);
        }
    }

    Kit.ConfirmDialog {
        id: forceCloseAppConfirm
        eyebrow: qsTranslate("PcDetailPage", "Force close")
        heading: qsTranslate("PcDetailPage", "Force close %1?").arg(dialogs.pendingForceCloseAppName)
        bodyText: qsTranslate("PcDetailPage", "Unsaved progress in %1 will be lost.")
            .arg(dialogs.pendingForceCloseAppName)
        acceptText: qsTranslate("PcDetailPage", "Force close")
        rejectText: qsTranslate("PcDetailPage", "Cancel")
        destructiveAccept: true
        onAccepted: {
            forceCloseAppConfirm.close();
            if (dialogs.pendingForceCloseAppId.length > 0)
                App.play.forceCloseScreenApp(dialogs.connectionId, dialogs.pendingForceCloseAppId);
        }
    }

    Kit.ConfirmDialog {
        id: forgetConfirm
        property var pads: []
        eyebrow: qsTranslate("PcDetailPage", "Forget PC")
        heading: qsTranslate("PcDetailPage", "Forget %1?").arg(dialogs.detail.label || "")
        bodyText: qsTranslate("PcDetailPage", "Its pairing key is deleted. You’ll need to pair again.")
                  + (!dialogs.isMoonlight && dialogs.screenSection.castSentBySelf === true
                     && String(dialogs.screenSection.castName || "").length > 0
                     ? "\n" + qsTranslate("PcDetailPage", "Also stops the screen on %1.")
                              .arg(String(dialogs.screenSection.castName || ""))
                     : "")
                  + (forgetConfirm.pads.length > 0
                     ? "\n" + qsTranslate("PcDetailPage",
                                          "%n binding(s) ride on this PC and will be removed:",
                                          "", forgetConfirm.pads.length)
                     : "")
        bulletLines: forgetConfirm.pads
        acceptText: qsTranslate("PcDetailPage", "Forget")
        rejectText: qsTranslate("PcDetailPage", "Cancel")
        destructiveAccept: true
        onAccepted: {
            forgetConfirm.close();
            if (dialogs.isMoonlight)
                App.connections.forgetMoonlight(dialogs.connectionId);
            else
                App.connections.forgetConnection(dialogs.connectionId);
            dialogs.pcForgotten();
        }
    }

    Kit.ContentDialog {
        id: editAddressDialog
        eyebrow: qsTranslate("PcDetailPage", "Connection")
        heading: qsTranslate("PcDetailPage", "Edit address")
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: App.connections.cancelEditConnectionAddress()

        ColumnLayout {
            width: parent ? parent.width : 0
            spacing: Tokens.s4

            Kit.ErrorBanner {
                Layout.fillWidth: true
                text: App.connections.editAddressError
                showRetry: false
            }

            ColumnLayout {
                Layout.fillWidth: true; spacing: Tokens.s2
                Label {
                    text: qsTranslate("PcDetailPage", "Address or hostname")
                    color: Theme.onSurface; font.pixelSize: Tokens.textDetail; font.weight: Font.DemiBold
                }
                Kit.KitTextField {
                    id: editAddressField
                    Layout.fillWidth: true
                    placeholderText: dialogs.isMoonlight
                                     ? qsTranslate("PcDetailPage", "e.g. 192.168.1.40 or desktop.local")
                                     : qsTranslate("PcDetailPage", "e.g. 192.168.1.40 or gaming-pc.ts.net")
                    enabled: !App.connections.editAddressBusy
                    onAccepted: dialogs.submitEditAddress()
                }
            }

            ColumnLayout {
                Layout.fillWidth: true; spacing: Tokens.s2
                Label {
                    text: qsTranslate("PcDetailPage", "Display name")
                    color: Theme.onSurface; font.pixelSize: Tokens.textDetail; font.weight: Font.DemiBold
                }
                Kit.KitTextField {
                    id: editNameField
                    Layout.fillWidth: true
                    placeholderText: qsTranslate("PcDetailPage", "Optional")
                    enabled: !App.connections.editAddressBusy
                    onAccepted: dialogs.submitEditAddress()
                }
            }

            ColumnLayout {
                visible: !dialogs.isMoonlight
                Layout.fillWidth: true; spacing: Tokens.s2
                Label {
                    text: qsTranslate("PcDetailPage", "UDP port")
                    color: Theme.onSurface; font.pixelSize: Tokens.textDetail; font.weight: Font.DemiBold
                }
                Kit.KitTextField {
                    id: editUdpPortField
                    Layout.fillWidth: true
                    placeholderText: qsTranslate("PcDetailPage", "9876")
                    enabled: !App.connections.editAddressBusy
                    onAccepted: dialogs.submitEditAddress()
                }
            }

            Kit.DishProgressBar {
                visible: App.connections.editAddressBusy
                indeterminate: true
                Layout.fillWidth: true
            }

            RowLayout {
                Layout.fillWidth: true; spacing: Tokens.s3
                Item { Layout.fillWidth: true }
                Kit.OutlineButton {
                    text: qsTranslate("PcDetailPage", "Cancel")
                    onClicked: editAddressDialog.close()
                }
                Kit.KitButton {
                    text: App.connections.editAddressBusy
                          ? qsTranslate("PcDetailPage", "Saving…")
                          : qsTranslate("PcDetailPage", "Save")
                    enabled: !App.connections.editAddressBusy && editAddressField.text.trim().length > 0
                    onClicked: dialogs.submitEditAddress()
                }
            }
        }
    }
}
