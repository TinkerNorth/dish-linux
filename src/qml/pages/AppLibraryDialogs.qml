// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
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

    Kit.DishContextMenu {
        id: cardContextMenu
        property var appData: ({})

        itemsProvider: function () {
            const d = cardContextMenu.appData || ({});
            const list = [
                { id: "play", label: qsTranslate("AppLibraryPage", "Play"), group: 0, destructive: false },
                { id: "settings", label: qsTranslate("AppLibraryPage", "Game settings"), group: 1, destructive: false },
                {
                    id: "favorite",
                    label: Boolean(d.favorite)
                           ? qsTranslate("AppLibraryPage", "Remove favorite")
                           : qsTranslate("AppLibraryPage", "Add to favorites"),
                    group: 1,
                    destructive: false
                }
            ];
            if (Boolean(d.running) && Boolean(d.closable)) {
                list.push({ id: "close", label: qsTranslate("AppLibraryPage", "Close app"), group: 2, destructive: false });
                list.push({ id: "forceClose", label: qsTranslate("AppLibraryPage", "Force close"), group: 2, destructive: true });
            }
            return list;
        }

        onActionTriggered: function (actionId) {
            const d = cardContextMenu.appData || ({});
            const aid = String(d.appId || "");
            const name = String(d.name || "");
            if (actionId === "play")
                dialogs.launchRequested(aid, name);
            else if (actionId === "settings")
                dialogs.detailRequested(aid);
            else if (actionId === "favorite")
                dialogs.favoriteToggled(aid);
            else if (actionId === "close")
                dialogs.closeConfirmRequested(aid, name);
            else if (actionId === "forceClose")
                dialogs.forceCloseConfirmRequested(aid, name);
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
