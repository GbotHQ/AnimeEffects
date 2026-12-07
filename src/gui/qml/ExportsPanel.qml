// The Exports dock: what this application has written.
//
// The record is gui::ExportHistoryModel (persisted JSON, capped at 50). This scene
// lists it newest first and offers the three actions a record is for: reveal the
// file in the desktop's file manager, repeat the export through the same engine,
// or forget the row. The model never deletes a file; "Remove" forgets the record
// and the row says the file is gone.
//
// THE HEADER IS THE DOCK'S VERB, NOT A COUNT. A record count is a number nobody
// acts on - and the record is maintenance anyway; what a panel called "Exports"
// needs is the way to make one. So the header carries the window's own export
// command (the same verb and the same presenter as File > Export project as) and
// the destructive "Clear" is behind the overflow, where a maintenance verb belongs.
//
// THE ROW'S HOVER BELONGS TO THE ROW, NOT TO A MOUSE AREA UNDER THE ACTIONS. A
// MouseArea only knows the pointer is over IT, so the moment the pointer entered
// one of the action buttons the row's `containsMouse` went false, the actions
// faded out from under the pointer and the row lost its fill ("the rows reveal
// buttons on hover, but as soon as any of the buttons are hovered, the row loses
// its hover"). A HoverHandler is attached to the row and receives hover over its
// CHILDREN too, so "the pointer is over this row" is one answer that no button can
// take away.
//
// "Open destination folder" reveals the FILE (org.freedesktop.FileManager1
// .ShowItems, see gui::FileManagerReveal); the parent folder is only the fallback.
// "Show export log" is a diagnostic, so it is the row's CONTEXT MENU - and the
// right click works anywhere over the row, its buttons included.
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
    // The host's file-manager call and its project state. Read in a handler (never
    // in a binding that must outlive teardown), because the host clears the context
    // property while the scene is still alive.
    readonly property bool revealReady: typeof reveal !== "undefined" && reveal !== null
    readonly property bool hasProject: typeof exportsPanel !== "undefined"
                                       && exportsPanel !== null && exportsPanel.hasProject

    signal exportAgainRequested(string destinationId)
    signal exportRequested()

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header: the dock's verb, then the maintenance verb behind the overflow.
        Item {
            objectName: "exportsHeader"
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 8
                spacing: 6
                AeButton {
                    objectName: "exportsExport"
                    // The window's own command, word for word: a panel does not
                    // invent a second name for a verb the File menu already has.
                    text: qsTr("Export project as")
                    kind: "secondary"
                    Layout.preferredHeight: 24
                    // Enabled where the menu's row is: with a project open.
                    enabled: root.hasProject
                    onClicked: root.exportRequested()
                }
                Item { Layout.fillWidth: true }
                ToolMenu {
                    id: overflow
                    objectName: "exportsMenu"
                    label: qsTr("More actions")
                    items: [{
                        label: qsTr("Clear"),
                        action: 0,
                        enabled: root.historyReady && exports.count > 0
                    }]
                    onTriggered: if (root.historyReady) exports.clear()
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
            objectName: "exportsList"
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
                required property string destinationId
                required property string destinationLabel
                required property string status
                required property string timeText
                required property string error
                required property string logPath

                objectName: "exportsRow"
                width: list.width
                height: 52

                // THE ROW'S HOVER, ONE ANSWER THAT THE ACTIONS CANNOT TAKE AWAY.
                // A HoverHandler sees the pointer over this item AND its children,
                // which is exactly the contract: the row is hovered while the
                // pointer is anywhere on it, including on a button.
                readonly property bool hovered: rowHover.hovered

                Rectangle {
                    objectName: "exportsRowHover"
                    anchors.fill: parent
                    anchors.leftMargin: 4
                    anchors.rightMargin: 12
                    anchors.bottomMargin: 2
                    radius: 4
                    color: row.hovered ? theme.raisedHover : "transparent"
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
                        // Only the states that carry information are ink. "Done" is
                        // the normal case, and a word on every successful row says
                        // nothing; a canceled or failed export is the exception the
                        // row exists to report. The accent is a selection, never a
                        // status, so the failure colour is the danger token.
                        Text {
                            objectName: "exportsRowStatus"
                            visible: row.status !== "ok"
                            text: row.status === "canceled" ? qsTr("Canceled")
                                  : row.status === "failed" ? qsTr("Failed") : ""
                            color: row.status === "canceled" ? theme.textMuted : theme.danger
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
                // The same fact the row shows: a successful export says NOTHING,
                // and the two exceptions say the same word on screen and aloud.
                Accessible.description: row.status === "canceled" ? qsTr("Canceled")
                                        : row.status === "failed" ? qsTr("Failed") : ""

                HoverHandler {
                    id: rowHover
                }

                // The row's context menu: a right click anywhere on the row, the
                // action buttons included. A TapHandler is the row's own, so a
                // child's MouseArea cannot swallow the press the way an overlay
                // MouseArea would swallow its left clicks (the buttons only claim
                // the LEFT button).
                TapHandler {
                    acceptedButtons: Qt.RightButton
                    // At the POINTER, not at the row's corner: a context menu that
                    // opens somewhere else has lost the row it belongs to.
                    onTapped: (tap) => {
                        if (row.logPath === "") return
                        rowMenu.popup(row, tap.position.x, tap.position.y)
                    }
                }

                // The row's actions, revealed on hover and when one of them has
                // KEYBOARD focus. (A record is an inspector row, not a list of
                // buttons: three verbs on every row would bury the names.) The
                // focus term is what makes Tab travel visible: the buttons stay
                // in the tab chain at opacity 0, so the first Tab into one
                // reveals the row instead of moving an invisible focus.
                RowLayout {
                    id: rowActions
                    objectName: "exportsRowActions"
                    anchors.right: parent.right
                    anchors.rightMargin: 14
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2
                    opacity: row.hovered || folderAction.activeFocus || againAction.activeFocus
                             || trashAction.activeFocus ? 1.0 : 0.0
                    AeIconButton {
                        id: folderAction
                        objectName: "exportsRowReveal"
                        iconName: "folder"
                        // The file, selected - the folder only when there is no file
                        // left to select (see gui::FileManagerReveal).
                        label: qsTr("Open destination folder")
                        showTip: true
                        enabled: row.path !== ""
                        onClicked: {
                            if (root.revealReady)
                                reveal.reveal(row.path)
                        }
                    }
                    AeIconButton {
                        id: againAction
                        objectName: "exportsRowAgain"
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
                        objectName: "exportsRowRemove"
                        iconName: "trash"
                        label: qsTr("Remove from the list")
                        showTip: true
                        onClicked: exports.removeAt(row.index)
                    }
                }

                // A diagnostic is not a row button: one row, on the right click,
                // and only when the record has a log.
                //
                // IT MUST BE ITS OWN WINDOW. This scene is a QQuickWidget inside
                // the dock, so an in-scene popup is painted into the same FBO and
                // clipped at the dock's edge (the same reason DockTab's context
                // menu and the header's menus are windows). The background is
                // SQUARE because this popup window has no platform shaping - a
                // rounded corner would be transparent pixels over the desktop,
                // black on X11 without a compositor.
                Menu {
                    id: rowMenu
                    objectName: "exportsRowMenu"
                    popupType: Popup.Window
                    modal: false
                    width: 168
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                    background: Rectangle {
                        implicitWidth: 168
                        color: theme.floaterBody
                        border.width: 1
                        border.color: theme.floaterEdge
                        radius: 0
                    }
                    MenuItem {
                        id: logItem
                        objectName: "exportsRowLog"
                        text: qsTr("Show export log")
                        height: 26
                        contentItem: Text {
                            text: logItem.text
                            color: theme.text
                            font: theme.fontBody
                            leftPadding: 10
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        background: Rectangle {
                            color: logItem.highlighted ? theme.raisedHover : "transparent"
                        }
                        onTriggered: exports.openLogAt(row.index)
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
