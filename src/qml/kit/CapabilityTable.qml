// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The four-layer capability matrix. Every layer cell shows its TRUE state: the
// "name only the first failing layer" rule is for the sentence, not the cells —
// a later failure drawn neutral reads as a pass and the user fixes the wrong
// thing. A Pending row dashes all four cells; a guessed "unsupported" is worse
// than no table.

// Bound: the row delegate reads the outer `table` id and nests a cell Repeater.
pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome

Item {
    id: table

    // [{ feature, inOk, linkOk, typeOk, hostOk, verdict, failingLayer,
    //    hasFailingLayer, name, why, actionText?, actionId? }]
    property var rows: []
    property bool showHeader: true
    property bool compact: false

    signal actionTriggered(string feature, string actionId)

    readonly property int layerColumnWidth: Math.round(40 * Tokens.textScale)
    readonly property int verdictColumnWidth: Math.round(66 * Tokens.textScale)
    // A narrow panel (or scaled 2.25x type) cannot carry the name, four layer
    // columns and the verdict on one line — stack the layers under the name.
    readonly property bool stacked: !table.compact
                                    || (table.width > 0
                                        && table.width < Math.round(60 * Tokens.textScale)
                                                         + 4 * table.layerColumnWidth
                                                         + table.verdictColumnWidth)

    implicitWidth: Math.round(60 * Tokens.textScale) + 4 * table.layerColumnWidth
                   + table.verdictColumnWidth
    implicitHeight: column.implicitHeight

    // "Off" means the user turned it off and nothing else — a pad with no gyro
    // reading "Off" sends them hunting for a switch.
    // "Supported" rather than "Available": the row says what the path can
    // carry, not what is happening right now, and it is the word dish-android
    // uses for the same row.
    function verdictText(v) {
        if (v === "available")
            return qsTr("Supported");
        if (v === "unavailable")
            return qsTr("Unavailable");
        if (v === "off")
            return qsTr("Off");
        return qsTr("Pending");
    }

    function verdictColor(v) {
        return v === "available" ? Theme.success : Theme.mutedStrong;
    }

    function cellStateText(ok, pending) {
        if (pending)
            return qsTr("unknown");
        return ok ? qsTr("yes") : qsTr("no");
    }

    function rowDescription(row) {
        if (!row)
            return "";
        const pending = row.verdict === "pending";
        const layers = [
            qsTr("In %1").arg(table.cellStateText(row.inOk === true, pending)),
            qsTr("Link %1").arg(table.cellStateText(row.linkOk === true, pending)),
            qsTr("Type %1").arg(table.cellStateText(row.typeOk === true, pending)),
            qsTr("Host %1").arg(table.cellStateText(row.hostOk === true, pending))
        ].join(", ");
        const why = row.why !== undefined && row.why.length > 0 ? " " + row.why : "";
        return qsTr("%1: %2.").arg(row.name !== undefined ? row.name : "")
                              .arg(table.verdictText(row.verdict)) + " " + layers + "." + why;
    }

    Column {
        id: column
        width: table.width
        spacing: 0

        Item {
            id: header
            visible: table.showHeader
            width: parent.width
            height: visible ? carries.implicitHeight + 2 * Tokens.s3 : 0

            Eyebrow {
                id: carries
                mutedTone: true
                text: qsTr("Carries")
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
            }

            Row {
                id: headerCells
                visible: !table.stacked
                anchors.right: parent.right
                anchors.rightMargin: table.verdictColumnWidth
                anchors.verticalCenter: parent.verticalCenter
                spacing: 0

                Eyebrow {
                    mutedTone: true
                    text: qsTr("In")
                    width: table.layerColumnWidth
                    horizontalAlignment: Text.AlignHCenter
                }
                Eyebrow {
                    mutedTone: true
                    text: qsTr("Link")
                    width: table.layerColumnWidth
                    horizontalAlignment: Text.AlignHCenter
                }
                Eyebrow {
                    mutedTone: true
                    text: qsTr("Type")
                    width: table.layerColumnWidth
                    horizontalAlignment: Text.AlignHCenter
                }
                Eyebrow {
                    mutedTone: true
                    text: qsTr("Host")
                    width: table.layerColumnWidth
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.outlineSubtle
            }
        }

        Repeater {
            model: table.rows

            delegate: Item {
                id: capRow

                required property var modelData

                readonly property string verdict: capRow.modelData.verdict !== undefined
                                                ? capRow.modelData.verdict : "pending"
                readonly property bool pending: capRow.verdict === "pending"
                readonly property string failing: capRow.modelData.hasFailingLayer === true
                                                  && capRow.modelData.failingLayer !== undefined
                                                ? capRow.modelData.failingLayer : ""
                readonly property string why: !table.compact
                                              && capRow.modelData.why !== undefined
                                            ? capRow.modelData.why : ""
                readonly property string featureToken: capRow.modelData.feature !== undefined
                                                     ? capRow.modelData.feature : ""
                readonly property string actionText: !table.compact
                                                     && capRow.modelData.actionText !== undefined
                                                   ? capRow.modelData.actionText : ""
                readonly property string actionId: capRow.modelData.actionId !== undefined
                                                 ? capRow.modelData.actionId : ""
                readonly property var layerCells: [
                    { "label": qsTr("In"), "ok": capRow.modelData.inOk === true,
                      "heavy": capRow.failing === "input" },
                    { "label": qsTr("Link"), "ok": capRow.modelData.linkOk === true,
                      "heavy": capRow.failing === "link" },
                    { "label": qsTr("Type"), "ok": capRow.modelData.typeOk === true,
                      "heavy": capRow.failing === "type" },
                    { "label": qsTr("Host"), "ok": capRow.modelData.hostOk === true,
                      "heavy": capRow.failing === "host" }
                ]

                function markText(ok) {
                    return capRow.pending ? "—" : ok ? "✓" : "✕";
                }

                function markColor(ok) {
                    if (capRow.pending)
                        return Theme.mutedStrong;
                    return ok ? Theme.success : Theme.error;
                }

                width: column.width
                height: content.implicitHeight + 2 * (table.compact ? Tokens.s3 : Tokens.s4)

                Accessible.role: Accessible.StaticText
                Accessible.name: qsTr("%1: %2")
                                 .arg(capRow.modelData.name !== undefined
                                      ? capRow.modelData.name : "")
                                 .arg(table.verdictText(capRow.verdict))
                Accessible.description: table.rowDescription(capRow.modelData)

                Column {
                    id: content
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Tokens.s1

                    Item {
                        id: topLine
                        width: parent.width
                        height: Math.max(nameText.implicitHeight, verdictLabel.implicitHeight,
                                         cellsLoader.active ? cellsLoader.implicitHeight : 0)

                        Text {
                            id: nameText
                            anchors.left: parent.left
                            anchors.right: table.stacked ? verdictLabel.left : cellsLoader.left
                            anchors.rightMargin: Tokens.s4
                            anchors.verticalCenter: parent.verticalCenter
                            text: capRow.modelData.name !== undefined ? capRow.modelData.name : ""
                            elide: Text.ElideRight
                            font.pixelSize: Tokens.textSummary
                            color: capRow.verdict === "available" ? Theme.onSurface
                                                                  : Theme.mutedStrong
                        }

                        Loader {
                            id: cellsLoader
                            active: !table.stacked
                            visible: cellsLoader.active
                            anchors.right: verdictLabel.left
                            anchors.verticalCenter: parent.verticalCenter
                            sourceComponent: inlineCellsComponent
                        }

                        Component {
                            id: inlineCellsComponent

                            Row {
                                spacing: 0

                                Repeater {
                                    model: capRow.layerCells

                                    delegate: Text {
                                        id: cell
                                        required property var modelData

                                        width: table.layerColumnWidth
                                        horizontalAlignment: Text.AlignHCenter
                                        font.pixelSize: Tokens.textDetail
                                        font.weight: cell.modelData.heavy && !capRow.pending
                                                   ? Font.DemiBold : Font.Normal
                                        text: capRow.markText(cell.modelData.ok)
                                        color: capRow.markColor(cell.modelData.ok)
                                    }
                                }
                            }
                        }

                        Text {
                            id: verdictLabel
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: table.verdictColumnWidth
                            horizontalAlignment: Text.AlignRight
                            elide: Text.ElideRight
                            text: table.verdictText(capRow.verdict)
                            color: table.verdictColor(capRow.verdict)
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textCaption
                        }
                    }

                    Loader {
                        id: stackedCellsLoader
                        active: table.stacked
                        visible: stackedCellsLoader.active
                        width: parent.width
                        sourceComponent: stackedCellsComponent
                    }

                    Component {
                        id: stackedCellsComponent

                        Flow {
                            spacing: Tokens.s5

                            Repeater {
                                model: capRow.layerCells

                                delegate: Row {
                                    id: layerChip
                                    required property var modelData

                                    spacing: Tokens.s2

                                    Text {
                                        text: layerChip.modelData.label
                                        font.family: Tokens.monoFamily
                                        font.pixelSize: Tokens.textCaption
                                        font.letterSpacing: Tokens.sectionLetterSpacing
                                        font.capitalization: Font.AllUppercase
                                        color: Theme.mutedStrong
                                    }
                                    Text {
                                        text: capRow.markText(layerChip.modelData.ok)
                                        font.pixelSize: Tokens.textCaption
                                        font.weight: layerChip.modelData.heavy && !capRow.pending
                                                   ? Font.DemiBold : Font.Normal
                                        color: capRow.markColor(layerChip.modelData.ok)
                                    }
                                }
                            }
                        }
                    }

                    Item {
                        visible: capRow.why.length > 0 || capRow.actionText.length > 0
                        width: parent.width
                        height: Math.max(whyText.visible ? whyText.implicitHeight : 0,
                                         quickFixBtn.visible ? quickFixBtn.implicitHeight : 0)

                        Text {
                            id: whyText
                            visible: capRow.why.length > 0
                            anchors.left: parent.left
                            anchors.right: quickFixBtn.visible ? quickFixBtn.left : parent.right
                            anchors.rightMargin: quickFixBtn.visible ? Tokens.s4 : 0
                            anchors.verticalCenter: parent.verticalCenter
                            text: capRow.why
                            wrapMode: Text.WordWrap
                            font.pixelSize: Tokens.textDetail
                            color: Theme.mutedStrong
                        }

                        DishButton {
                            id: quickFixBtn
                            visible: capRow.actionText.length > 0
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            variant: DishButton.Outline
                            size: DishButton.Small
                            text: capRow.actionText
                            Accessible.description: capRow.why
                            onClicked: table.actionTriggered(capRow.featureToken, capRow.actionId)
                        }
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: Theme.outlineSubtle
                }
            }
        }
    }
}
