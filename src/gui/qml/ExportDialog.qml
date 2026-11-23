// The export window: one surface, four states.
//
//   destination  — where is this going? (search, the Most used block, Custom)
//   settings     — the base rows, the summary, Advanced (collapsed)
//   progress     — stage, frames, ETA, Cancel
//   result       — what was written, and what can be done with it
//
// This file is the shell: it owns the page state, the header and the footer, and
// forwards the two things a Qt Quick scene cannot do itself (a file/folder
// chooser and a palette chooser) to the C++ dialog that hosts it. Every decision
// about what the export IS lives in gui::ExportFormModel; every decision about
// the destination list lives in gui::DestinationListModel; the job's stage and
// result live in gui::ExportJobController.
//
// Context properties (set by gui::ExportDialog):
//   exportModel   gui::ExportFormModel
//   destinations  gui::DestinationListModel
//   job           gui::ExportJobController
//   preview       gui::ExportPreview (the settings page's filmstrip)
//   exportStartPage / exportAutoStart   the page to open on, and whether to run
//                                       immediately (quick export / export again)
import QtQuick
import QtQuick.Layouts
import QtQuick.Effects

Item {
    id: root
    objectName: "exportShell"

    implicitWidth: 640
    implicitHeight: 520

    // The window is transparent around a floating card. The host adds the same
    // margin to its minimum and remembered size (ExportDialog.cpp's kCardInset),
    // so the saved size is the card's, not the shadow's.
    readonly property int cardInset: 24
    // The app's floater grammar: an 8px body (PopupWindow, the confirm card).
    readonly property int cardRadius: 8

    // What the host should do on a close request (it owns the QDialog).
    signal closeRequested()
    signal presetImportRequested()
    signal presetExportRequested()
    signal browseOutputRequested()
    signal paletteRequested()
    // The card's height follows the page's CONTENT on the pages that are a
    // statement (progress, result, queue) and the user's own size on the pages
    // they work in (destination, settings). See ExportDialog's slots.
    signal pageBodyHeightRequested(int pixels)
    signal workingHeightRequested()

    property string page: "destination"
    // The Ask policy met a taken name. The confirmation is part of THIS window
    // (not a modal on a modal): the same sentence the summary showed, and the
    // three answers the engine's transaction would otherwise decide alone.
    property bool overwriteConfirmOpen: false
    // The Save-preset question (the settings page asks for it).
    property bool presetSaveOpen: false
    // Deleting a preset is permanent; it asks like the other destructive steps.
    property bool presetDeleteOpen: false
    // The confirmation question was asked by "Add to queue", not "Export": the
    // same question, a different action when it is answered.
    property bool queueAfterConfirm: false

    function beginExport() {
        root.overwriteConfirmOpen = false
        root.queueAfterConfirm = false
        root.page = "progress"
        job.start()
    }

    function addToQueue() {
        root.overwriteConfirmOpen = false
        root.queueAfterConfirm = false
        if (job.enqueueCurrent()) root.page = "queue"
    }

    function requestExport() {
        if (!exportModel.canExport || root.overwriteConfirmOpen) return
        if (exportModel.needsOverwriteConfirmation) {
            root.queueAfterConfirm = false
            root.overwriteConfirmOpen = true
            return
        }
        beginExport()
    }

    function requestQueue() {
        if (!exportModel.canExport || root.overwriteConfirmOpen) return
        if (exportModel.needsOverwriteConfirmation) {
            root.queueAfterConfirm = true
            root.overwriteConfirmOpen = true
            return
        }
        addToQueue()
    }

    function answerOverwrite() {
        if (root.queueAfterConfirm) root.addToQueue()
        else root.beginExport()
    }

    // A frameless window has no WM-provided resize border; the strips at the
    // end of this file call this for the edge the pointer grabbed.
    function applyPageHeight() {
        // The request is the height of everything BELOW the header hairline:
        // the page's own content, the body's 18px margins, and the footer when
        // that page shows one (result and progress do not).
        const hasFooter = root.page !== "result" && root.page !== "progress"
        const page = root.page === "result" ? resultPage
                   : root.page === "progress" ? progressPage
                   : root.page === "queue" ? queuePage : null
        if (page === null) {
            root.workingHeightRequested()
            return
        }
        root.pageBodyHeightRequested(page.naturalHeight + 36 + (hasFooter ? 60 : 0))
    }
    // The page's own content can settle a frame after the switch (wrapped text
    // needs its width, the queue grows a row): a natural-height change re-asks.
    // The host's request is idempotent, so repeated asks are free.
    function reaskHeight(pageName) {
        if (root.page === pageName) Qt.callLater(root.applyPageHeight)
    }

    function startResize(edges) {
        if (root.Window.window) root.Window.window.startSystemResize(edges)
    }

    function openPresetSave() {
        exportModel.clearPresetError()
        root.presetSaveOpen = true
        Qt.callLater(function() {
            presetNameField.forceActiveFocus()
            if (presetNameField.selectAll) presetNameField.selectAll()
        })
    }

    function savePreset() {
        if (exportModel.savePreset(presetNameField.text)) root.presetSaveOpen = false
    }

    function startQuickExport() {
        if (!exportModel.canExport) return
        if (exportModel.needsOverwriteConfirmation) {
            // A shortcut may not answer a question the user has not seen. Open
            // the page that states the name, with the confirmation on top.
            root.page = "settings"
            root.overwriteConfirmOpen = true
            return
        }
        beginExport()
    }

    Shortcut {
        sequence: "Escape"
        onActivated: {
            if (root.overwriteConfirmOpen) root.overwriteConfirmOpen = false
            else if (root.presetSaveOpen) root.presetSaveOpen = false
            else if (root.presetDeleteOpen) root.presetDeleteOpen = false
            else if (exportDialog.closeConfirmVisible) exportDialog.cancelClose()
            else if (root.page === "progress") job.cancel()
            else if (root.page === "destination" || root.page === "settings"
                     || root.page === "result" || root.page === "queue") root.closeRequested()
        }
    }
    Shortcut {
        sequence: "Ctrl+Return"
        onActivated: {
            if (root.overwriteConfirmOpen || root.presetSaveOpen
                || root.presetDeleteOpen || exportDialog.closeConfirmVisible) return
            if (root.page === "destination") destinations.activateCurrent()
            else if (root.page === "settings") root.requestExport()
            // The result page's primary action is Done: a repeat of "the same
            // keys that exported" must not leave the window open on a result the
            // user has read.
            else if (root.page === "result") root.closeRequested()
        }
    }

    onPageChanged: Qt.callLater(root.applyPageHeight)
    Connections {
        target: destinations
        function onActivated() {
            if (root.page === "destination") root.page = "settings"
        }
    }
    Connections {
        target: resultPage
        function onNaturalHeightChanged() { root.reaskHeight("result") }
    }
    Connections {
        target: progressPage
        function onNaturalHeightChanged() { root.reaskHeight("progress") }
    }
    Connections {
        target: queuePage
        function onNaturalHeightChanged() { root.reaskHeight("queue") }
    }
    Connections {
        target: job
        function onFinished() {
            if (root.page === "progress") root.page = "result"
        }
        function onAgainRequested() {
            root.page = "settings"
        }
    }

    // The shadow is a second, identical rounded surface BEHIND the card:
    // DropShadow takes the source's alpha and draws the blur outside it, and the
    // card covers the interior. A window without a compositor has no
    // transparency either way, so the card is then simply the rectangle the old
    // shell was - it never looks broken, only unshadowed.
    Rectangle {
        id: cardSilhouette
        anchors.fill: parent
        anchors.margins: root.cardInset
        radius: root.cardRadius
        color: theme.base
    }
    MultiEffect {
        anchors.fill: cardSilhouette
        source: cardSilhouette
        shadowEnabled: true
        shadowColor: "#000000"
        shadowOpacity: 0.55
        shadowBlur: 0.85
        shadowVerticalOffset: 8
    }

    Rectangle {
        id: card
        anchors.fill: parent
        anchors.margins: root.cardInset
        radius: root.cardRadius
        color: theme.base
        border.width: 1
        border.color: theme.floaterEdge

        ColumnLayout {
            anchors.fill: parent
            spacing: 0
            // The confirmation is modal: the page behind it leaves the focus
            // chain and the pointer targets too, so Tab/Enter cannot reach
            // Export/Cancel while a question is open.
            enabled: !root.overwriteConfirmOpen && !root.presetSaveOpen
                     && !root.presetDeleteOpen && !exportDialog.closeConfirmVisible

            // ============================================================ header
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                // The title bar is also the window's drag handle: a frameless
                // card has no native title bar to move it with. Declared before
                // the row so the close button (drawn later) still takes its own
                // clicks.
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    onPressed: {
                        if (root.Window.window) root.Window.window.startSystemMove()
                    }
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 12
                    spacing: 10
                    Text {
                        objectName: "exportTitle"
                        // A heading, not a control: without this the page title
                        // "Export" is the first widget a by-name query finds, and a
                        // probe pressing "Export" hits the heading instead of the
                        // button.
                        Accessible.ignored: true
                        Layout.fillWidth: true
                        text: root.page === "destination" ? qsTr("Export")
                              : root.page === "progress" ? qsTr("Exporting…")
                                                         : qsTr("Export")
                        color: theme.text
                        font: theme.fontTitle
                        elide: Text.ElideRight
                    }
                    AeButton {
                        objectName: "exportQueueButton"
                        visible: root.page !== "destination" && root.page !== "queue"
                                 && exportQueue.count > 0
                        kind: "ghost"
                        text: qsTr("Queue (%1)").arg(exportQueue.count)
                        onClicked: root.page = "queue"
                    }
                    Text {
                        visible: root.page !== "destination" && root.page !== "queue"
                        text: exportModel.destinationLabel
                        color: theme.textMuted
                        font: theme.fontBody
                        elide: Text.ElideRight
                    }
                    AeIconButton {
                        objectName: "exportCloseButton"
                        Layout.alignment: Qt.AlignVCenter
                        size: 26
                        iconSize: 14
                        iconName: "x"
                        label: qsTr("Close")
                        onClicked: root.closeRequested()
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: theme.hairline
            }

            // ============================================================== body
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 18

                ExportDestinationPage {
                    id: destinationPage
                    anchors.fill: parent
                    visible: root.page === "destination"
                    onContinueRequested: destinations.activateCurrent()
                    onCancelled: root.closeRequested()
                }

                ExportSettingsPage {
                    id: settingsPage
                    anchors.fill: parent
                    visible: root.page === "settings"
                    onExportRequested: root.requestExport()
                    onCancelled: root.closeRequested()
                    onChangeDestinationRequested: root.page = "destination"
                    onBrowseOutputRequested: root.browseOutputRequested()
                    onPaletteRequested: root.paletteRequested()
                    onPresetSaveRequested: root.openPresetSave()
                    onPresetImportRequested: root.presetImportRequested()
                    onPresetExportRequested: root.presetExportRequested()
                    onPresetDeleteRequested: root.presetDeleteOpen = true
                }

                ExportProgressPage {
                    id: progressPage
                    anchors.fill: parent
                    visible: root.page === "progress"
                    onCancelRequested: job.cancel()
                }

                ExportResultPage {
                    id: resultPage
                    anchors.fill: parent
                    visible: root.page === "result"
                    onDoneRequested: root.closeRequested()
                    onAgainRequested: job.exportAgain()
                    onShowInFolderRequested: job.showInFolder()
                    onPlayRequested: job.play()
                }

                ExportQueuePage {
                    id: queuePage
                    anchors.fill: parent
                    visible: root.page === "queue"
                }
            }

            // ============================================================ footer
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 60
                visible: root.page === "destination" || root.page === "settings"
                         || root.page === "queue"

                Rectangle {
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 1
                    color: theme.hairline
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    spacing: 8

                    // The first issue, beside the action it blocks (D18). The
                    // field itself carries the same sentence; this is the one-line
                    // reason the button is disabled.
                    // One filler: this text. It is empty (and so invisible) when
                    // there is nothing to say, and it keeps the action row pinned to
                    // the right on every page - a second filler beside it split the
                    // spare width in half and left the buttons mid-window.
                    Text {
                        objectName: "exportFirstIssue"
                        Layout.fillWidth: true
                        text: (root.page === "settings" && !exportModel.canExport)
                              ? exportModel.firstIssueText : ""
                        color: (root.page === "settings" && !exportModel.canExport)
                               ? theme.danger : theme.textMuted
                        font: theme.fontBody
                        elide: Text.ElideRight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }

                    // The queue is where a second export waits instead of
                    // replacing the first: the shared queue runs them in order.
                    AeButton {
                        objectName: "exportQueueAddButton"
                        visible: root.page === "settings"
                        kind: "secondary"
                        text: qsTr("Add to queue")
                        enabled: exportModel.canExport
                        onClicked: root.requestQueue()
                    }
                    // A queue that cannot be held is a queue that starts work the
                    // moment it is added. Pause keeps the running job running and
                    // starts nothing new; per-row Cancel is the stop.
                    AeButton {
                        objectName: "exportQueuePauseButton"
                        // Visible while paused even with no rows, so a pause that
                        // outlived its jobs can always be cleared from the page.
                        visible: root.page === "queue"
                                 && (exportQueue.count > 0 || exportQueue.paused)
                        // A queue of finished rows can still be paused: the
                        // pause holds the next job added from the settings
                        // page, which is how a person stages work.
                        kind: "secondary"
                        text: exportQueue.paused ? qsTr("Resume") : qsTr("Pause")
                        onClicked: exportQueue.paused = !exportQueue.paused
                    }
                    AeButton {
                        objectName: "exportSettingsButton"
                        visible: root.page === "queue"
                        kind: "secondary"
                        text: qsTr("Settings")
                        onClicked: root.page = "settings"
                    }
                    AeButton {
                        visible: root.page !== "queue"
                        text: qsTr("Cancel")
                        kind: "secondary"
                        onClicked: root.closeRequested()
                    }
                    AeButton {
                        objectName: "exportPrimaryButton"
                        text: root.page === "destination" ? qsTr("Continue")
                              : root.page === "queue" ? qsTr("Close")
                                                      : qsTr("Export")
                        kind: "primary"
                        // The button stays clickable on the queue page so a
                        // close with unfinished queue work can raise the STOP
                        // question (ExportDialog::reject) instead of silently
                        // cancelling the jobs.
                        enabled: root.page === "destination"
                                 ? destinations.currentRow >= 0
                                 : root.page === "queue" ? true
                                                         : exportModel.canExport
                        onClicked: {
                            if (root.page === "destination") destinations.activateCurrent()
                            else if (root.page === "queue") root.closeRequested()
                            else root.requestExport()
                        }
                    }
                }
            }
        }
    }

    // The Ask policy's question. It covers the whole window because the answer
    // blocks the export, and it names the exact file or folder the sentence in
    // the summary named - the same model property, so the two cannot drift.
    Rectangle {
        id: overwriteScrim
        objectName: "exportOverwriteConfirm"
        anchors.fill: card
        radius: root.cardRadius
        visible: root.overwriteConfirmOpen
        z: 100
        color: Qt.rgba(0, 0, 0, 0.45)
        // The safe answer is focused: Enter keeps the existing file and writes a
        // numbered one. A replacement must be the deliberate click.
        onVisibleChanged: if (visible) overwriteKeepBothButton.forceActiveFocus()
        // The scrim is MODAL: a click outside the card must not reach the page
        // behind it (the footer's Export/Cancel are still there, and a second
        // start while this question is open is exactly the wrong answer).
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width - 64, 440)
            implicitHeight: confirmColumn.implicitHeight + 32
            radius: 8
            color: theme.floaterBody
            border.width: 1
            border.color: theme.floaterEdge

            ColumnLayout {
                id: confirmColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 16
                spacing: 14

                Text {
                    objectName: "exportOverwriteTitle"
                    Layout.fillWidth: true
                    text: qsTr("Replace the existing export?")
                    color: theme.text
                    font: theme.fontSection
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    objectName: "exportOverwriteQuestion"
                    Layout.fillWidth: true
                    text: exportModel.overwriteQuestion
                    color: theme.textMuted
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Item { Layout.fillWidth: true }
                    AeButton {
                        objectName: "exportOverwriteCancel"
                        text: qsTr("Cancel")
                        kind: "secondary"
                        onClicked: root.overwriteConfirmOpen = false
                    }
                    AeButton {
                        id: overwriteKeepBothButton
                        objectName: "exportOverwriteKeepBoth"
                        text: qsTr("Keep both")
                        // The safe answer carries the accent: Replace destroys a
                        // file and must be the deliberate click, not the painted
                        // default.
                        kind: "primary"
                        onClicked: {
                            exportModel.overwriteMode = "keepBoth"
                            root.answerOverwrite()
                        }
                    }
                    AeButton {
                        id: overwriteReplaceButton
                        objectName: "exportOverwriteReplace"
                        text: qsTr("Replace")
                        kind: "secondary"
                        onClicked: {
                            exportModel.overwriteMode = "replace"
                            root.answerOverwrite()
                        }
                    }
                }
            }
        }
    }

    // ==================================================== the preset question
    // Saving the rows as a preset. It is a question in the window, like the
    // overwrite and close ones, and it says what a preset is not: the file
    // name, the folder and the range belong to this export/project.
    Rectangle {
        id: presetScrim
        objectName: "exportPresetSave"
        anchors.fill: card
        radius: root.cardRadius
        visible: root.presetSaveOpen
        z: 100
        color: Qt.rgba(0, 0, 0, 0.45)
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width - 64, 440)
            implicitHeight: presetColumn.implicitHeight + 32
            radius: 8
            color: theme.floaterBody
            border.width: 1
            border.color: theme.floaterEdge

            ColumnLayout {
                id: presetColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 16
                spacing: 12

                Text {
                    objectName: "exportPresetTitle"
                    Layout.fillWidth: true
                    text: qsTr("Save preset")
                    color: theme.text
                    font: theme.fontSection
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    objectName: "exportPresetHint"
                    Layout.fillWidth: true
                    text: qsTr("Saves the settings above for %1. The file name, folder and frame range are not part of a preset.")
                          .arg(exportModel.destinationLabel)
                          + (exportModel.presetName !== ""
                             ? " " + qsTr("Saving under %1 updates that preset.")
                                       .arg(exportModel.presetName)
                             : "")
                    color: theme.textMuted
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                AeTextField {
                    id: presetNameField
                    objectName: "exportPresetName"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Preset name")
                    accessibleName: qsTr("Preset name")
                    onAccepted: root.savePreset()
                }
                Text {
                    objectName: "exportPresetSaveError"
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: exportModel.presetError
                    color: theme.danger
                    font: theme.fontCaption
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Item { Layout.fillWidth: true }
                    AeButton {
                        text: qsTr("Cancel")
                        kind: "secondary"
                        onClicked: root.presetSaveOpen = false
                    }
                    AeButton {
                        objectName: "exportPresetSaveConfirm"
                        text: qsTr("Save")
                        kind: "primary"
                        onClicked: root.savePreset()
                    }
                }
            }
        }
    }

    // =================================================== the delete question
    Rectangle {
        id: presetDeleteScrim
        objectName: "exportPresetDelete"
        anchors.fill: card
        radius: root.cardRadius
        visible: root.presetDeleteOpen
        z: 100
        color: Qt.rgba(0, 0, 0, 0.45)
        onVisibleChanged: if (visible) presetDeleteCancelButton.forceActiveFocus()
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
        }
        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width - 64, 440)
            implicitHeight: presetDeleteColumn.implicitHeight + 32
            radius: 8
            color: theme.floaterBody
            border.width: 1
            border.color: theme.floaterEdge
            ColumnLayout {
                id: presetDeleteColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 16
                spacing: 14
                Text {
                    objectName: "exportPresetDeleteTitle"
                    Layout.fillWidth: true
                    text: qsTr("Delete preset?")
                    color: theme.text
                    font: theme.fontSection
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    objectName: "exportPresetDeleteQuestion"
                    Layout.fillWidth: true
                    text: qsTr("The preset %1 will be removed. This cannot be undone.")
                          .arg(exportModel.presetName)
                    color: theme.textMuted
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Item { Layout.fillWidth: true }
                    AeButton {
                        id: presetDeleteCancelButton
                        objectName: "exportPresetDeleteCancel"
                        text: qsTr("Cancel")
                        // The safe answer carries the accent: a deletion must be
                        // the deliberate click.
                        kind: "primary"
                        onClicked: root.presetDeleteOpen = false
                    }
                    AeButton {
                        objectName: "exportPresetDeleteConfirm"
                        text: qsTr("Delete")
                        kind: "secondary"
                        onClicked: {
                            exportModel.deletePreset(exportModel.presetName)
                            root.presetDeleteOpen = false
                        }
                    }
                }
            }
        }
    }

    // ================================================= the close question
    // Closing the window STOPS unfinished queue work (a queued job holds the
    // live document, which becomes editable on close), so it is a question, not
    // a side effect. The safe answer keeps the window and the queue; the accent
    // is on it, like the overwrite card's Keep both.
    Rectangle {
        id: closeScrim
        objectName: "exportCloseConfirm"
        anchors.fill: card
        radius: root.cardRadius
        visible: exportDialog.closeConfirmVisible
        z: 100
        color: Qt.rgba(0, 0, 0, 0.45)
        onVisibleChanged: if (visible) closeKeepButton.forceActiveFocus()
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width - 64, 440)
            implicitHeight: closeColumn.implicitHeight + 32
            radius: 8
            color: theme.floaterBody
            border.width: 1
            border.color: theme.floaterEdge

            ColumnLayout {
                id: closeColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 16
                spacing: 14

                Text {
                    objectName: "exportCloseTitle"
                    Layout.fillWidth: true
                    text: qsTr("Stop exporting?")
                    color: theme.text
                    font: theme.fontSection
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    objectName: "exportCloseQuestion"
                    Layout.fillWidth: true
                    text: exportDialog.closeStopping
                          ? qsTr("Stopping the export…")
                          : exportQueue.unfinishedCount === 1
                            ? qsTr("An export has not finished. Closing this window stops it.")
                            : qsTr("%1 exports have not finished. Closing this window stops them.")
                                  .arg(exportQueue.unfinishedCount)
                    color: theme.textMuted
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Item { Layout.fillWidth: true }
                    AeButton {
                        id: closeKeepButton
                        objectName: "exportCloseKeep"
                        text: qsTr("Keep exporting")
                        kind: "primary"
                        // Stopping is a short wait for the worker's report (the
                        // window still holds the viewport's write lock); the
                        // answers are disabled until the queue says it is idle.
                        enabled: !exportDialog.closeStopping
                        onClicked: exportDialog.cancelClose()
                    }
                    AeButton {
                        objectName: "exportCloseStop"
                        text: qsTr("Stop and close")
                        kind: "secondary"
                        enabled: !exportDialog.closeStopping
                        onClicked: exportDialog.confirmClose()
                    }
                }
            }
        }
    }

    // ---- the window's resize border, in the shadow margin ----------------------
    // Outside the card, so no control is ever covered. Corners come last: they
    // overlap the edge strips and must win.
    MouseArea {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 7
        cursorShape: Qt.SizeHorCursor
        onPressed: root.startResize(Qt.LeftEdge)
    }
    MouseArea {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 7
        cursorShape: Qt.SizeHorCursor
        onPressed: root.startResize(Qt.RightEdge)
    }
    MouseArea {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 7
        cursorShape: Qt.SizeVerCursor
        onPressed: root.startResize(Qt.TopEdge)
    }
    MouseArea {
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 7
        cursorShape: Qt.SizeVerCursor
        onPressed: root.startResize(Qt.BottomEdge)
    }
    MouseArea {
        anchors.left: parent.left
        anchors.top: parent.top
        width: 14
        height: 14
        cursorShape: Qt.SizeFDiagCursor
        onPressed: root.startResize(Qt.LeftEdge | Qt.TopEdge)
    }
    MouseArea {
        anchors.right: parent.right
        anchors.top: parent.top
        width: 14
        height: 14
        cursorShape: Qt.SizeBDiagCursor
        onPressed: root.startResize(Qt.RightEdge | Qt.TopEdge)
    }
    MouseArea {
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        width: 14
        height: 14
        cursorShape: Qt.SizeBDiagCursor
        onPressed: root.startResize(Qt.LeftEdge | Qt.BottomEdge)
    }
    MouseArea {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        width: 14
        height: 14
        cursorShape: Qt.SizeFDiagCursor
        onPressed: root.startResize(Qt.RightEdge | Qt.BottomEdge)
    }

    Component.onCompleted: {
        if (typeof exportStartPage !== "undefined" && exportStartPage !== "")
            root.page = exportStartPage
        if (typeof exportAutoStart !== "undefined" && exportAutoStart)
            root.startQuickExport()
    }
}
