// The Exports dock: what this application has written.
//
// The record is gui::ExportHistoryModel (persisted JSON, capped at 50). This
// scene lists it newest first and offers the three actions a record is for:
// reveal the file, repeat the export through the same engine, or forget the row.
// The model never deletes a file; "Remove" forgets the record and says so.
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls

Item {
    id: root

    // Both models are context properties, and Qt clears them while this scene is
    // still tearing down; every direct read then threw once (measured 2026-11-23,
    // 20 x running/count + 12 x runningProgress of null in one probe run). A panel
    // with no model says nothing and is empty instead.
    readonly property bool historyReady: typeof exports !== "undefined" && exports !== null
    readonly property bool queueReady: typeof queue !== "undefined" && queue !== null


    signal exportAgainRequested(string destinationId)

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header: the count and the one destructive verb ("Clear"), behind the
        // same 28px row the Tools dock uses.
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 8
                spacing: 6
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Exports")
                    color: theme.textMuted
                    font: theme.fontOverline
                }
                Text {
                    objectName: "exportsCount"
                    text: root.historyReady ? exports.count : 0
                    color: theme.textMutedDim
                    font: theme.fontCaption
                    visible: root.historyReady && exports.count > 0
                }
                AeButton {
                    objectName: "exportsClear"
                    text: qsTr("Clear")
                    kind: "ghost"
                    visible: root.historyReady && exports.count > 0
                    onClicked: if (root.historyReady) exports.clear()
                }
            }
        }

        // The live job, as the shared queue states it. The modal export window
        // owns Cancel; this line exists so the panel is not silent while the
        // same application is writing a file.
        RowLayout {
            objectName: "exportsRunningRow"
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 12
            Layout.preferredHeight: root.queueReady && queue.running ? 22 : 0
            visible: root.queueReady && queue.running
            spacing: 6
            Text {
                objectName: "exportsRunningText"
                Layout.fillWidth: true
                text: root.queueReady ? qsTr("Exporting %1…").arg(queue.runningLabel) : ""
                color: theme.text
                font: theme.fontCaption
                elide: Text.ElideMiddle
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }
            Text {
                visible: root.queueReady && queue.runningProgress >= 0
                text: root.queueReady ? Math.round(queue.runningProgress * 100) + "%" : ""
                color: theme.textMuted
                font: theme.fontCaption
            }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 12
            Layout.preferredHeight: root.queueReady && queue.running ? 2 : 0
            visible: root.queueReady && queue.running
            color: theme.recessed
            Rectangle {
                height: parent.height
                width: root.queueReady && queue.runningProgress >= 0
                       ? Math.max(2, parent.width * queue.runningProgress)
                       : parent.width * 0.35
                color: theme.accent
                opacity: root.queueReady && queue.runningProgress >= 0 ? 1.0 : 0.4
            }
        }

        // Empty state: one sentence, not a blank panel. A running first export
        // is not "no exports yet".
        Text {
            visible: root.historyReady && exports.count === 0 && !(root.queueReady && queue.running)
            Layout.fillWidth: true
            Layout.topMargin: 16
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("No exports yet.")
            color: theme.textMutedDim
            font: theme.fontBody
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.historyReady && exports.count > 0
            clip: true
            model: root.historyReady ? exports : null
            boundsBehavior: Flickable.StopAtBounds
            spacing: 0

            ScrollBar.vertical: exportsBar

            delegate: Item {
                id: row
                required property int index
                required property string path
                required property string name
                required property string bytesText
                required property string durationText
                required property string destinationLabel
                required property string status
                required property string timeText
                required property string error
                required property bool exists

                width: list.width
                height: 52

                Rectangle {
                    anchors.fill: parent
                    anchors.leftMargin: 4
                    anchors.rightMargin: 12
                    anchors.bottomMargin: 2
                    radius: 4
                    color: rowMouse.containsMouse ? theme.raisedHover : "transparent"
                }

                ColumnLayout {
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.right: parent.right
                    anchors.rightMargin: 18
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            Layout.fillWidth: true
                            text: row.name
                            color: theme.text
                                    font: theme.fontBody
                            elide: Text.ElideMiddle
                        }
                        Text {
                            text: row.status === "ok" ? qsTr("Done")
                                  : row.status === "canceled" ? qsTr("Canceled")
                                                              : qsTr("Failed")
                            color: row.status === "ok" ? theme.accent
                                   : row.status === "canceled" ? theme.textMuted : theme.danger
                            font: theme.fontCaption
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: {
                            const parts = []
                            if (row.bytesText !== "") parts.push(row.bytesText)
                            if (row.durationText !== "") parts.push(row.durationText)
                            if (row.destinationLabel !== "") parts.push(row.destinationLabel)
                            if (row.timeText !== "") parts.push(row.timeText)
                            return parts.join(", ")
                        }
                        color: theme.textMuted
                        font: theme.fontCaption
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: row.status === "failed" && row.error !== ""
                        text: row.error
                        color: theme.danger
                        font: theme.fontCaption
                        elide: Text.ElideRight
                    }
                }

                Accessible.role: Accessible.ListItem
                Accessible.name: row.name
                Accessible.description: row.status
                MouseArea {
                    id: rowMouse
                    anchors.fill: parent
                    anchors.rightMargin: 16
                    hoverEnabled: true
                    acceptedButtons: Qt.NoButton
                }

                // The row's actions, revealed on hover and when one of them has
                // KEYBOARD focus. (A record is an inspector row, not a list of
                // buttons: four verbs on every row would bury the names.) The
                // focus term is what makes Tab travel visible: the buttons stay
                // in the tab chain at opacity 0, so the first Tab into one
                // reveals the row instead of moving an invisible focus.
                RowLayout {
                    id: rowActions
                    anchors.right: parent.right
                    anchors.rightMargin: 14
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2
                    opacity: rowMouse.containsMouse || folderAction.activeFocus
                             || logAction.activeFocus || againAction.activeFocus
                             || trashAction.activeFocus ? 1.0 : 0.0
                    AeIconButton {
                        id: folderAction
                        iconName: "folder"
                        label: qsTr("Show in folder")
                        showTip: true
                        enabled: row.exists
                        visible: row.exists
                        onClicked: {
                            const folder = row.path.substring(0, row.path.lastIndexOf("/"))
                            Qt.openUrlExternally("file://" + folder)
                        }
                    }
                    AeIconButton {
                        id: logAction
                        objectName: "exportsRowLog"
                        iconName: "dialog_open"
                        label: qsTr("Show export log")
                        showTip: true
                        visible: row.logPath !== ""
                        onClicked: exports.openLogAt(row.index)
                    }
                    AeIconButton {
                        id: againAction
                        iconName: "arrow-clockwise"
                        // A row carries its destination, not its whole spec: the
                        // action opens the export window at that destination with
                        // the remembered settings visible, rather than silently
                        // repeating whatever the last export used.
                        label: qsTr("Export again with this destination…")
                        showTip: true
                        enabled: row.destinationId !== ""
                        onClicked: root.exportAgainRequested(row.destinationId)
                    }
                    AeIconButton {
                        id: trashAction
                        iconName: "trash"
                        label: qsTr("Remove from the list")
                        showTip: true
                        onClicked: exports.removeAt(row.index)
                    }
                }
            }
        }
    }

    AeScrollBar {
        id: exportsBar
        parent: root
        anchors.right: root.right
        anchors.top: root.top
        anchors.topMargin: 30
        anchors.bottom: root.bottom
        orientation: Qt.Vertical
        width: 12
    }
}
