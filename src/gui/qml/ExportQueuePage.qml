// The export queue, inside the window.
//
// The rows are the SHARED ExportQueue (gui::ExportQueueModel), the same list the
// Exports dock reads, so "waiting" here and "waiting" there cannot disagree. One
// job runs at a time by construction; this page is where a person sees the rest
// of them and can cancel, remove or retry a single job.
//
// The rows use icon buttons, not a row of text verbs: three 72px buttons would
// crowd the file name out of a 560px card. Each icon carries its label as the
// accessible name AND the tooltip, so the action is never guesswork.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: page
    objectName: "exportQueuePage"

    // The page grows with the rows, up to six of them; beyond that the list
    // scrolls. A fixed card left one queued job in a mostly empty window.
    readonly property int naturalHeight:
        Math.max(200, Math.min(520,
            Math.ceil(heading.implicitHeight + 4 + summary.implicitHeight + 32
                      + (exportQueue.count > 0
                         ? 16 + Math.min(list.contentHeight, 6 * 64)
                         : 28 + emptyText.implicitHeight))))

    Text {
        id: heading
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        text: qsTr("Queue")
        color: theme.text
        font: theme.fontSection
        Accessible.role: Accessible.Heading
        Accessible.name: text
    }
    Text {
        id: summary
        anchors.top: heading.bottom
        anchors.topMargin: 4
        anchors.left: parent.left
        anchors.right: parent.right
        text: exportQueue.summary
        color: theme.textMuted
        font: theme.fontBody
        elide: Text.ElideRight
        Accessible.role: Accessible.StaticText
        Accessible.name: text
    }

    // The empty state is a sentence, not a blank panel: a queue page that is
    // empty because the export finished must not look broken.
    Text {
        id: emptyText
        objectName: "exportQueueEmpty"
        anchors.top: summary.bottom
        anchors.topMargin: 28
        anchors.left: parent.left
        anchors.right: parent.right
        visible: exportQueue.count === 0
        text: qsTr("Nothing is queued. Add an export from the settings page and it waits here.")
        color: theme.textMuted
        font: theme.fontBody
        wrapMode: Text.WordWrap
        lineHeight: theme.lineHeight
        Accessible.role: Accessible.StaticText
        Accessible.name: text
    }

    ListView {
        id: list
        objectName: "exportQueueList"
        anchors.top: summary.bottom
        anchors.topMargin: 16
        anchors.left: parent.left
        anchors.right: parent.right
        // The bar is the page's child (see below), so its lane is not part of
        // the list: rows would otherwise put their trailing actions under it.
        anchors.rightMargin: queueBar.width + 8
        anchors.bottom: parent.bottom
        visible: exportQueue.count > 0
        clip: true
        spacing: 8
        model: exportQueue
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: queueBar

        delegate: Rectangle {
            id: jobRow
            required property int index
            required property string label
            required property string status
            required property string statusText
            required property string detail
            required property real progress
            required property bool canCancel
            required property bool canRemove
            required property bool canRetry
            required property bool canReveal
            required property bool canMoveUp
            required property bool canMoveDown

            width: list.width
            implicitHeight: rowColumn.implicitHeight + 20
            radius: 6
            color: status === "running" ? theme.recessed : theme.raised
            border.width: 1
            border.color: theme.hairline

            // A drag handle for WAITING rows: the up/down buttons stay for
            // keyboard and precise moves, and this is the pointer's direct path
            // (Media Encoder/Resolve reorder by drag). Accessible actions stay
            // on the buttons; a drag has no press action to announce.
            Item {
                id: dragHandle
                visible: canMoveUp || canMoveDown
                anchors.left: parent.left
                anchors.leftMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                width: 14
                height: 28
                Accessible.ignored: true
                Column {
                    anchors.centerIn: parent
                    spacing: 3
                    Repeater {
                        model: 3
                        Rectangle {
                            width: 8
                            height: 1
                            radius: 0.5
                            color: theme.textMutedDim
                        }
                    }
                }
                MouseArea {
                    id: dragHandleMouse
                    anchors.fill: parent
                    cursorShape: Qt.SizeVerCursor
                    drag.target: jobRow
                    drag.axis: Drag.YAxis
                    property real pressY: 0
                    onPressed: pressY = jobRow.y
                    onReleased: {
                        const step = jobRow.height + list.spacing
                        const steps = Math.round((jobRow.y - pressY) / step)
                        jobRow.y = pressY
                        if (steps !== 0) {
                            const target = Math.max(0, Math.min(exportQueue.count - 1,
                                                             index + steps))
                            exportQueue.moveTo(index, target)
                        }
                    }
                }
            }

            ColumnLayout {
                id: rowColumn
                anchors.left: dragHandle.visible ? dragHandle.right : parent.left
                anchors.right: actions.left
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: dragHandle.visible ? 6 : 12
                anchors.rightMargin: 12
                spacing: 3

                Text {
                    Layout.fillWidth: true
                    text: label
                    color: theme.text
                    font: theme.fontBody
                    elide: Text.ElideMiddle
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        text: statusText
                        color: status === "failed" ? theme.danger
                               : status === "done" ? theme.textMuted
                                                   : theme.text
                        font: theme.fontBody
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    Text {
                        Layout.fillWidth: true
                        text: detail
                        color: theme.textMutedDim
                        font: theme.fontBody
                        elide: Text.ElideRight
                    }
                }
                // Determinate only while running; a waiting or finished row has
                // no bar to lie with.
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 2
                    visible: status === "running" && progress >= 0
                    color: theme.recessed
                    Rectangle {
                        width: parent.width * Math.max(0, Math.min(1, progress))
                        height: parent.height
                        color: theme.accent
                    }
                }
            }

            RowLayout {
                id: actions
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                AeIconButton {
                    objectName: "exportQueueMoveUp"
                    visible: canMoveUp
                    size: 24
                    iconSize: 13
                    iconName: "up_arrow"
                    showTip: true
                    label: qsTr("Move job %1 earlier: %2").arg(index + 1).arg(jobRow.label)
                    onClicked: exportQueue.moveUpAt(index)
                }
                AeIconButton {
                    objectName: "exportQueueMoveDown"
                    visible: canMoveDown
                    size: 24
                    iconSize: 13
                    iconName: "down_arrow"
                    showTip: true
                    label: qsTr("Move job %1 later: %2").arg(index + 1).arg(jobRow.label)
                    onClicked: exportQueue.moveDownAt(index)
                }
                AeIconButton {
                    objectName: "exportQueueCancel"
                    visible: canCancel
                    size: 24
                    iconSize: 13
                    iconName: "close"
                    showTip: true
                    label: qsTr("Cancel job %1: %2").arg(index + 1).arg(jobRow.label)
                    onClicked: exportQueue.cancelAt(index)
                }
                AeIconButton {
                    objectName: "exportQueueRemove"
                    visible: canRemove
                    size: 24
                    iconSize: 13
                    iconName: "dialog_discard"
                    showTip: true
                    label: qsTr("Remove job %1 from the queue: %2").arg(index + 1).arg(jobRow.label)
                    onClicked: exportQueue.removeAt(index)
                }
                AeIconButton {
                    objectName: "exportQueueReveal"
                    visible: canReveal
                    size: 24
                    iconSize: 13
                    iconName: "dialog_open"
                    showTip: true
                    label: qsTr("Show the output of job %1: %2").arg(index + 1).arg(jobRow.label)
                    onClicked: exportQueue.revealAt(index)
                }
                AeIconButton {
                    objectName: "exportQueueRetry"
                    visible: canRetry
                    size: 24
                    iconSize: 13
                    iconName: "dialog_reset"
                    showTip: true
                    label: qsTr("Retry job %1: %2").arg(index + 1).arg(jobRow.label)
                    onClicked: exportQueue.retryAt(index)
                }
            }
        }
    }

    // The bar lives OUTSIDE the list (a child of the page), like the settings
    // and destination pages: parented to the view it would be stacked into the
    // scrolling content and clipped.
    AeScrollBar {
        id: queueBar
        objectName: "exportQueueBar"
        parent: page
        anchors.right: page.right
        anchors.top: list.top
        anchors.bottom: list.bottom
        orientation: Qt.Vertical
        width: 12
    }
}
