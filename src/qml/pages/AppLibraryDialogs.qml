// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import "../kit" as Kit
import Dish.Chrome

Item {
    id: dialogs

    required property string connectionId
    required property string pendingCloseAppId
    required property string pendingCloseAppName
    required property int activeViewerCount

    signal launchRequested(string appId, string appName)
    signal detailRequested(string appId)
    signal favoriteToggled(string appId)
    signal closeConfirmRequested(string appId, string appName)
    signal forceCloseConfirmRequested(string appId, string appName)

    function openContextMenu(targetItem, menuX, menuY, data) {
        cardContextMenu.appData = data || ({});
        cardContextMenu.popupAt(targetItem, menuX, menuY);
    }
    function openCloseConfirm() { closeAppConfirm.open(); }
    function openForceCloseConfirm() { forceCloseAppConfirm.open(); }

    function closeOpenDialog() {
        if (closeAppConfirm.opened) {
            closeAppConfirm.close();
            return true;
        }
        if (forceCloseAppConfirm.opened) {
            forceCloseAppConfirm.close();
            return true;
        }
        return false;
    }

    Kit.ContextMenu {
        id: cardContextMenu
        property var appData: ({})

        MenuItem {
            text: qsTranslate("AppLibraryPage", "Play")
            onTriggered: dialogs.launchRequested(String(cardContextMenu.appData.appId || ""),
                                                 String(cardContextMenu.appData.name || ""))
        }
        MenuItem {
            text: qsTranslate("AppLibraryPage", "Game settings")
            onTriggered: dialogs.detailRequested(String(cardContextMenu.appData.appId || ""))
        }
        MenuItem {
            text: Boolean(cardContextMenu.appData.favorite)
                  ? qsTranslate("AppLibraryPage", "Remove favorite")
                  : qsTranslate("AppLibraryPage", "Add to favorites")
            onTriggered: dialogs.favoriteToggled(String(cardContextMenu.appData.appId || ""))
        }
        MenuItem {
            visible: Boolean(cardContextMenu.appData.running)
                     && Boolean(cardContextMenu.appData.closable)
            height: visible ? implicitHeight : 0
            text: qsTranslate("AppLibraryPage", "Close app")
            onTriggered: dialogs.closeConfirmRequested(
                String(cardContextMenu.appData.appId || ""),
                String(cardContextMenu.appData.name || ""))
        }
        MenuItem {
            visible: Boolean(cardContextMenu.appData.running)
                     && Boolean(cardContextMenu.appData.closable)
            height: visible ? implicitHeight : 0
            text: qsTranslate("AppLibraryPage", "Force close")
            onTriggered: dialogs.forceCloseConfirmRequested(
                String(cardContextMenu.appData.appId || ""),
                String(cardContextMenu.appData.name || ""))
        }
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        objectName: "appLibraryCloseConfirm"
        eyebrow: qsTranslate("AppLibraryPage", "Close app")
        heading: qsTranslate("AppLibraryPage", "Close %1?").arg(dialogs.pendingCloseAppName)
        bodyText: dialogs.activeViewerCount > 1
            ? qsTranslate("AppLibraryPage",
                          "Closes %1 for all %n viewers. Unsaved progress may be lost.",
                          "", dialogs.activeViewerCount).arg(dialogs.pendingCloseAppName)
            : qsTranslate("AppLibraryPage",
                          "The PC asks the app to close. Anything not saved in the app may be lost.")
        acceptText: qsTranslate("AppLibraryPage", "Close app")
        rejectText: qsTranslate("AppLibraryPage", "Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (dialogs.connectionId.length > 0 && dialogs.pendingCloseAppId.length > 0)
                App.play.closeScreenApp(dialogs.connectionId, dialogs.pendingCloseAppId);
        }
    }

    Kit.ConfirmDialog {
        id: forceCloseAppConfirm
        objectName: "appLibraryForceCloseConfirm"
        eyebrow: qsTranslate("AppLibraryPage", "Force close")
        heading: qsTranslate("AppLibraryPage", "Force close %1?").arg(dialogs.pendingCloseAppName)
        bodyText: qsTranslate("AppLibraryPage", "Unsaved progress in %1 will be lost.")
            .arg(dialogs.pendingCloseAppName)
        acceptText: qsTranslate("AppLibraryPage", "Force close")
        rejectText: qsTranslate("AppLibraryPage", "Cancel")
        destructiveAccept: true
        onAccepted: {
            forceCloseAppConfirm.close();
            if (dialogs.connectionId.length > 0 && dialogs.pendingCloseAppId.length > 0)
                App.play.forceCloseScreenApp(dialogs.connectionId, dialogs.pendingCloseAppId);
        }
    }
}
