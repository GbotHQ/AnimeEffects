// The result page: what was written, or why nothing was.
//
// The four facts a person needs - the file, its size, its duration, and whether
// anything wants their attention - plus the actions that make the result usable:
// Show in folder, Play, Export again, Done. A failed or cancelled export is a
// state here, not a modal: the previous file is still on disk and the page says
// so.
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls

Item {
    id: page

    signal doneRequested()
    signal againRequested()
    signal showInFolderRequested()
    signal playRequested()

    // What the page needs, for the window's per-page height (ExportDialog's
    // requestPageBodyHeight adds the card's chrome). The centered column is
    // measured, not guessed: a warning or the opened log grows the page.
    readonly property int naturalHeight: Math.ceil(content.implicitHeight + 32)

    // The page is sized to its content, but a screen too short to hold it (or a
    // long warning list) must SCROLL, not clip. The column is top-margined 16
    // and the page asks for content + 32, so a fitted window shows the same
    // 16px above and below the content as before.
    Flickable {
        id: scroller
        objectName: "exportResultScroller"
        anchors.fill: parent
        // The bar's lane, so a long warning list never runs under the pill.
        anchors.rightMargin: resultBar.width + 8
        contentWidth: width
        contentHeight: content.implicitHeight + 32
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: resultBar

        ColumnLayout {
            id: content
            x: Math.max(0, (scroller.width - width) / 2)
            y: 16
            width: Math.min(scroller.width - 48, 520)
            spacing: 12

            Text {
                objectName: "exportResultStatus"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: job.resultStatus === "ok" ? qsTr("Export complete")
                      : job.resultStatus === "canceled" ? qsTr("Export canceled")
                                                        : qsTr("Export failed")
                color: job.resultStatus === "ok" ? theme.text
                       : job.resultStatus === "canceled" ? theme.textMuted : theme.danger
                font: theme.fontTitle
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }

            Text {
                objectName: "exportResultSummary"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                // The sentence states the outcome when the title alone cannot:
                // a failure or cancellation, or a sequence ("Exported 120
                // files"). A single file is named by the block below it, so
                // repeating name and size here made the page say everything
                // twice. An "ok" result with no file (defensive; the engine
                // verifies its transaction) still states its sentence rather
                // than leaving a bare page.
                visible: job.resultStatus !== "ok" || job.resultIsSequence
                         || !job.resultHasFile
                text: job.resultSummary
                color: theme.text
                font: theme.fontBody
                wrapMode: Text.WordWrap
                lineHeight: theme.lineHeight
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }

            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                visible: text !== ""
                text: job.resultError
                color: theme.danger
                font: theme.fontBody
                wrapMode: Text.WordWrap
                lineHeight: theme.lineHeight
            }
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                visible: text !== ""
                text: job.resultDetail
                color: theme.textMuted
                font: theme.fontBody
                wrapMode: Text.WordWrap
                lineHeight: theme.lineHeight
            }

            // The file's own numbers, when there is a file.
            ColumnLayout {
                Layout.fillWidth: true
                visible: job.resultHasFile
                spacing: 3
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    visible: !job.resultIsSequence
                    text: job.resultName
                    color: theme.text
                    // The file is the subject of this page; its numbers are the
                    // metadata under it. One step up the scale, not a second size.
                    font: theme.fontHeading
                    elide: Text.ElideMiddle
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    visible: !job.resultIsSequence
                    text: {
                        const parts = []
                        if (job.resultBytesText !== "") parts.push(job.resultBytesText)
                        if (job.resultDurationText !== "") parts.push(job.resultDurationText)
                        return parts.join(", ")
                    }
                    color: theme.textMuted
                    font: theme.fontBody
                }
                // Where the file went, not just what it is called: the one fact
                // "Show in folder" would reveal anyway. A sequence states its
                // folder here; its own files are counted by the summary.
                Text {
                    objectName: "exportResultFolder"
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    visible: text !== ""
                    text: job.resultFolder
                    color: theme.textMutedDim
                    font: theme.fontCaption
                    elide: Text.ElideMiddle
                    Accessible.role: Accessible.StaticText
                    Accessible.name: qsTr("Folder: %1").arg(text)
                }
                // The delivered bytes against the limit that applied: the user's cap
                // when one was set, otherwise the destination's published ceiling.
                // Silence here was the old tool's largest unanswered question.
                Text {
                    objectName: "exportResultCap"
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    visible: job.resultHasCap
                    text: job.resultCapText
                    color: job.resultOverCap ? theme.warning : theme.textMuted
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    objectName: "exportResultFit"
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    visible: text !== ""
                    text: job.resultFitText
                    color: theme.textMutedDim
                    font: theme.fontBody
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
            }

            // Anything that needs a reader's attention: a dropped capability, an
            // UNVERIFIED destination, a fitted file.
            ColumnLayout {
                Layout.fillWidth: true
                visible: job.resultWarnings.length > 0
                spacing: 3
                Repeater {
                    model: job.resultWarnings
                    delegate: Text {
                        required property string modelData
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: modelData
                        color: theme.warning
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                }
            }

            RowLayout {
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 6
                spacing: 8
                AeButton {
                    text: qsTr("Show in folder")
                    kind: "secondary"
                    visible: job.resultHasFile
                    onClicked: page.showInFolderRequested()
                }
                AeButton {
                    text: qsTr("Play")
                    kind: "secondary"
                    visible: job.resultHasFile && !job.resultIsSequence
                    onClicked: page.playRequested()
                }
                AeButton {
                    text: qsTr("Export again")
                    kind: "secondary"
                    onClicked: page.againRequested()
                }
                AeButton {
                    text: qsTr("Done")
                    kind: "primary"
                    onClicked: page.doneRequested()
                }
            }

            // The technical log: behind a disclosure, because it is for a bug report
            // rather than for the decision.
            AeDisclosure {
                id: logToggle
                Layout.fillWidth: true
                Layout.topMargin: 4
                visible: job.resultLog !== "" || job.resultLogPath !== ""
                text: qsTr("Show details")
                open: logOpen
                property bool logOpen: false
                onToggled: logOpen = !logOpen
            }
            ColumnLayout {
                Layout.fillWidth: true
                visible: logToggle.logOpen
                spacing: 4
                ScrollView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 160
                    clip: true
                    TextArea {
                        objectName: "exportResultLog"
                        readOnly: true
                        selectByMouse: true
                        text: job.resultLog
                        color: theme.textMuted
                        font: theme.fontCaption
                        Accessible.role: Accessible.StaticText
                        Accessible.name: qsTr("Export log")
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: job.resultLogPath
                    color: theme.textMutedDim
                    font: theme.fontCaption
                    elide: Text.ElideMiddle
                    visible: text !== ""
                }
            }
        }
    }

    AeScrollBar {
        id: resultBar
        objectName: "exportResultBar"
        parent: page
        anchors.right: page.right
        anchors.top: scroller.top
        anchors.bottom: scroller.bottom
        orientation: Qt.Vertical
        width: 12
    }
}
