// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Item {
    id: footerRoot

    required property bool visibleFooter
    required property bool isBound
    required property bool isStreaming
    required property bool dirty
    required property bool userEditedDraft
    required property bool hasBindingFailure
    required property bool draftComplete
    required property bool sessionBlocked

    signal unbindClicked()
    signal discardClicked()
    signal commitClicked()

    visible: footerRoot.visibleFooter
    implicitHeight: visible ? footerColumn.implicitHeight : 0

    ColumnLayout {
        id: footerColumn
        anchors.fill: parent
        spacing: Tokens.s0

        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.outlineSubtle }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.pagePadding
            Layout.rightMargin: Tokens.pagePadding
            Layout.topMargin: Tokens.s4
            Layout.bottomMargin: Tokens.s4
            spacing: Tokens.s4

            Kit.DishButton {
                visible: footerRoot.isBound
                variant: Kit.DishButton.Destructive
                text: qsTranslate("EditBindingPage", "Unbind")
                enabled: !App.apply.applyInFlight
                onClicked: footerRoot.unbindClicked()
            }

            Kit.OutlineButton {
                visible: footerRoot.dirty && footerRoot.userEditedDraft
                text: qsTranslate("EditBindingPage", "Discard")
                enabled: !App.apply.applyInFlight
                onClicked: footerRoot.discardClicked()
            }

            Item { Layout.fillWidth: true }

            Kit.KitButton {
                text: footerRoot.isBound
                      ? qsTranslate("EditBindingPage", "Apply")
                      : qsTranslate("EditBindingPage", "Bind")
                enabled: (footerRoot.isBound
                          ? (footerRoot.dirty || footerRoot.hasBindingFailure)
                          : footerRoot.draftComplete)
                         && !footerRoot.sessionBlocked
                         && !App.apply.applyInFlight
                onClicked: footerRoot.commitClicked()
            }
        }
    }
}
