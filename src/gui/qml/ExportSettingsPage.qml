// The settings page: the base view and Advanced.
//
// The base rows describe the DELIVERABLE - where it goes, what it is called, how
// big, quality / rate control (Quality and its resolved knob, or Target bitrate),
// image-writer quality, loop, byte limit and fit levers, transparency and sound
// - plus one plain-language summary sentence. Codec, container, pixel format and
// the encoder's tuning rows stay under Advanced; the summary names the artifact
// ("MP4 video") rather than the encoder (review D15/D16, product decisions §3).
//
// Validation is INLINE (D18): an error is a sentence under the field it is about,
// and the Export button states the first one instead of opening a modal wall.
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import Anie.UI as Anie

Item {
    id: page

    AeTokens { id: tokensTable }

    // The preview model is OPTIONAL: the export dialog always sets it, but a
    // scene host without GL (the layout gates) does not, and the strip must
    // simply not exist there rather than throw in every binding.
    readonly property var previewApi: (typeof preview !== "undefined") ? preview : null
    readonly property var previewFrames: previewApi !== null ? previewApi.frames : []
    readonly property bool previewShown: previewApi !== null && previewApi.available
                                         && previewApi.sampleCount > 0

    // The shell owns navigation and the platform dialogs; the page only asks.
    signal exportRequested()
    signal cancelled()
    signal changeDestinationRequested()
    signal browseOutputRequested()
    signal paletteRequested()
    // The save dialog lives in the shell (ExportDialog.qml), with the other
    // in-window questions; the page only asks for it.
    signal presetSaveRequested()
    signal presetImportRequested()
    signal presetExportRequested()
    signal presetDeleteRequested()

    // Focus/activation for the preset overflow menu (see the popup's rows).
    function focusPresetRow(index) {
        const rows = presetMenuColumn.children
        if (index < 0 || index >= rows.length) return
        const row = rows[index]
        if (!row || row.rowEnabled === false) return
        row.forceActiveFocus()
    }
    function triggerPresetRow(index) {
        const rows = presetMenuColumn.children
        if (index < 0 || index >= rows.length) return
        const row = rows[index]
        if (!row || row.rowEnabled === false) return
        presetMenu.close()
        if (row.modelData.action === 1) page.presetImportRequested()
        else page.presetExportRequested()
    }

    // The one place a field's error text is read, so a row cannot disagree with
    // the model about whether it carries an error.
    function issueText(field) {
        // The revision is the binding's dependency: the issues object is
        // CONSTANT and its lookup methods are C++ calls, neither of which wakes
        // a binding. Without this an inline error raised after the page was
        // built (the bitrate-mode requirement) never appeared.
        exportModel.issuesRevision
        return exportModel.issues.hasError(field) ? exportModel.issues.messageFor(field) : ""
    }
    function warningText(field) {
        exportModel.issuesRevision
        return exportModel.issues.warningFor(field)
    }

    Flickable {
        id: scroller
        objectName: "exportFormScroller"
        anchors.fill: parent
        // The bar's lane plus a breathing gap: with the margin at exactly the
        // lane width, every field's right edge touched the pill. The gutter is
        // content-to-lane, so the fields end 12px left of the pill and the pill
        // still sits in the window's own padding.
        anchors.rightMargin: settingsBar.width + 8
        clip: true
        // The form fits the viewport. A horizontal scroll range over the fields
        // is the defect this page had; a row that cannot shrink is a row to fix,
        // not a reason to scroll (the gate scans every control's right edge).
        contentWidth: width
        // The Advanced section is an overlay (see advancedOverlay): the page
        // column cannot grow for it (a layout does not re-run for a child that
        // was invisible when it was built), so the content height must include
        // the overlay's own extent or the section would be unreachable.
        contentHeight: Math.max(pageColumn.implicitHeight,
                                advancedOverlay.y + advancedOverlay.height)
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: settingsBar

        ColumnLayout {
            id: pageColumn
            objectName: "exportFormPage"
            // The VIEWPORT width, not the content width: binding the column to
            // contentWidth while contentWidth is max(width, implicitWidth)
            // feeds the layout's own width back into its implicit size, and a
            // 4px residue made the scroller think it had a horizontal range.
            width: scroller.width
            spacing: 8

            // ================================================== where it is going
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 44
                radius: 6
                color: destMouse.containsMouse ? theme.raisedHover : theme.raised
                border.width: 1
                border.color: destMouse.containsMouse ? theme.hover : theme.hairline
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Destination")
                Accessible.description: exportModel.destinationLabel
                Accessible.onPressAction: page.changeDestinationRequested()

                Image {
                    id: destIcon
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    width: 20
                    height: 20
                    visible: exportModel.destinationIconName !== ""
                    source: exportModel.destinationIconName === ""
                            ? "" : theme.iconUrl(exportModel.destinationIconName)
                    sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
                    sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
                    smooth: true
                    fillMode: Image.PreserveAspectFit
                }
                Text {
                    anchors.left: destIcon.visible ? destIcon.right : parent.left
                    anchors.leftMargin: destIcon.visible ? 10 : 12
                    anchors.right: changeHint.left
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    text: exportModel.destinationLabel
                    color: theme.text
                    font: theme.fontSection
                    elide: Text.ElideRight
                }
                Text {
                    id: changeHint
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Change")
                    color: theme.accent
                    font: theme.fontBody
                }
                MouseArea {
                    id: destMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.changeDestinationRequested()
                }
            }

            Item { Layout.preferredHeight: 4 }

            // One form grid for the base rows, the same (label, field) pair the
            // Advanced section and Project Settings use. The earlier base view put
            // each label ABOVE its field while Advanced put labels LEFT: two form
            // grammars in one page. The label component owns the 104px floor, so
            // both grids land on the same column.
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 12
                rowSpacing: 8

                // A preset is the deliverable's settings saved under a name for
                // this destination. The model owns the store; this row selects
                // one, saves the current rows, or deletes the selected one.
                AeFieldLabel { text: qsTr("Preset") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    AeComboBox {
                        objectName: qsTr("Preset")
                        Layout.fillWidth: true
                        overlay: page
                        options: {
                            const names = exportModel.presetNames
                            const out = [{ label: qsTr("Destination default"), value: 0 }]
                            for (let i = 0; i < names.length; ++i) {
                                // The marker lives in the combo's own value: a
                                // separate Text in this RowLayout was not laid out
                                // when it appeared (a layout does not re-run on a
                                // visibility change; measured live).
                                const modified = exportModel.presetModified
                                                 && names[i] === exportModel.presetName
                                out.push({ label: modified
                                                  ? names[i] + qsTr(" (Modified)")
                                                  : names[i], value: i + 1 })
                            }
                            return out
                        }
                        index: exportModel.presetName === ""
                               ? 0 : 1 + exportModel.presetNames.indexOf(exportModel.presetName)
                        onActivated: (index) => exportModel.applyPreset(
                                          index <= 0 ? "" : exportModel.presetNames[index - 1])
                    }
                    AeButton {
                        objectName: "exportPresetSaveButton"
                        text: qsTr("Save…")
                        kind: "secondary"
                        Layout.preferredHeight: theme.toolFieldHeight
                        onClicked: page.presetSaveRequested()
                        Accessible.name: qsTr("Save the current settings as a preset")
                    }
                    AeIconButton {
                        objectName: "exportPresetDeleteButton"
                        visible: exportModel.presetName !== ""
                        size: theme.toolFieldHeight
                        iconSize: 13
                        iconName: "trash"
                        // No tooltip: the tooltip contract keeps showTip for the
                        // Reset affordances only; the trash is conventional and
                        // the accessible label still names the preset it deletes.
                        label: qsTr("Delete the preset %1").arg(exportModel.presetName)
                        onClicked: page.presetDeleteRequested()
                    }
                    // The portable half of presets: AME's .epr and HandBrake's
                    // exported JSON have a file form, so this does too.
                    AeIconButton {
                        id: presetMenuButton
                        objectName: "exportPresetMenu"
                        size: theme.toolFieldHeight
                        iconSize: 13
                        iconName: "dots-three"
                        label: qsTr("More preset actions")
                        onClicked: {
                            const p = presetMenuButton.mapToItem(page, 0, 0)
                            presetMenu.x = p.x + presetMenuButton.width - presetMenu.width
                            presetMenu.y = p.y + presetMenuButton.height + 2
                            presetMenu.open()
                        }
                    }
                }

                // NO placeholder label. A hidden item takes no cell in a
                // GridLayout, so this Text must span the row itself: paired with
                // an always-visible empty label, the row kept only half a pair
                // when the error was absent and the flow shifted every following
                // row (the File/Size/Quality labels landed in the field column).
                Text {
                    objectName: "exportPresetError"
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: exportModel.presetError
                    color: theme.danger
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }

                AeFieldLabel { text: qsTr("File") }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 3
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 6
                        AeTextField {
                            id: nameField
                            objectName: "exportNameField"
                            Layout.fillWidth: true
                            // A preferred width keeps a long path from setting the
                            // whole form grid's implicit width; the field still
                            // fills the row (measured: the default 400px implicit
                            // made the grid 556 in a 540px viewport, a horizontal
                            // scroll range over the fields).
                            Layout.preferredWidth: 200
                            Layout.minimumWidth: 0
                            text: exportModel.outputName
                            placeholderText: qsTr("Name")
                            accessibleName: qsTr("File name")
                            onEdited: (text) => exportModel.outputName = text
                            Connections {
                                target: exportModel
                                function onOutputChanged() {
                                    if (nameField.text !== exportModel.outputName)
                                        nameField.text = exportModel.outputName
                                }
                            }
                        }
                        Text {
                            // For a video or a still the extension is the artifact's;
                            // for a sequence this states the first numbered frame,
                            // which is what the folder will contain.
                            text: exportModel.sequenceOptionsVisible
                                  ? exportModel.fileText
                                  : "." + exportModel.outputExtension
                            color: theme.textMuted
                            font: theme.fontBody
                            elide: Text.ElideRight
                            Layout.maximumWidth: 220
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            objectName: "exportFolderText"
                            Layout.fillWidth: true
                            Layout.preferredWidth: 200
                            Layout.minimumWidth: 0
                            text: exportModel.directoryText
                            color: theme.textMuted
                            font: theme.fontCaption
                            elide: Text.ElideMiddle
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("Folder: %1").arg(exportModel.directoryText)
                        }
                        AeButton {
                            objectName: "exportBrowseButton"
                            Layout.preferredHeight: theme.toolFieldHeight
                            text: qsTr("Browse…")
                            kind: "secondary"
                            onClicked: page.browseOutputRequested()
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: page.issueText("output.name") !== ""
                                 || page.issueText("output.folder") !== ""
                                 || page.warningText("output.name") !== ""
                        text: page.issueText("output.name") !== ""
                              ? page.issueText("output.name")
                              : (page.issueText("output.folder") !== ""
                                     ? page.issueText("output.folder")
                                     : page.warningText("output.name"))
                        color: (page.issueText("output.name") !== ""
                                || page.issueText("output.folder") !== "")
                                   ? theme.danger : theme.warning
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                }

                AeFieldLabel { text: qsTr("Size") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    AeComboBox {
                        objectName: qsTr("Size")
                        Layout.fillWidth: true
                        enabled: exportModel.sizeEditable
                        options: exportModel.sizeOptions
                        index: exportModel.sizeIndex
                        onActivated: (index) => exportModel.sizeIndex = index
                    }
                    Text {
                        objectName: "exportSizeText"
                        text: exportModel.sizeText
                        color: theme.textMuted
                        font: theme.fontBody
                    }
                }

                AeFieldLabel {
                    text: qsTr("Quality")
                    visible: exportModel.qualityVisible
                }
                AeComboBox {
                    objectName: qsTr("Quality")
                    Layout.fillWidth: true
                    visible: exportModel.qualityVisible
                    options: {
                        const labels = exportModel.qualityLabels
                        const out = []
                        for (let i = 0; i < labels.length; ++i)
                            out.push({ label: labels[i], value: i })
                        // The codec's own number is a fourth answer to the same
                        // question; the combo reads the state instead of claiming a
                        // bucket the user has overridden.
                        if (exportModel.qualityCustom)
                            out.push({ label: qsTr("Custom"), value: labels.length })
                        return out
                    }
                    index: exportModel.qualityCustom ? exportModel.qualityLabels.length
                                                     : exportModel.qualityIndex
                    onActivated: (index) => exportModel.qualityIndex = index
                }

                // ---- primary video rate control (Quality vs Target bitrate) ----
                AeFieldLabel {
                    text: qsTr("Rate control")
                    visible: exportModel.rateControlVisible
                }
                AeComboBox {
                    objectName: qsTr("Rate control")
                    Layout.fillWidth: true
                    Layout.maximumWidth: 280
                    visible: exportModel.rateControlVisible
                    overlay: page
                    options: exportModel.rateControlOptions
                    index: exportModel.rateControlIndex
                    onActivated: (index) => exportModel.rateControlIndex = index
                }

                // The codec's own quality number (CRF / WebP quality / GIF colours),
                // or the target bitrate field when that is the active rate control.
                AeFieldLabel {
                    text: exportModel.qualityOverrideLabel
                    visible: exportModel.qualityOverrideVisible
                }
                AeNumberField {
                    objectName: "qualityOverrideField"
                    Layout.fillWidth: true
                    Layout.maximumWidth: 280
                    visible: exportModel.qualityOverrideVisible
                    label: exportModel.qualityOverrideLabel
                    from: exportModel.qualityOverrideMinimum
                    to: exportModel.qualityOverrideMaximum
                    value: exportModel.qualityOverride
                    auto: exportModel.qualityOverrideAuto
                    placeholder: qsTr("Auto")
                    resetLabel: qsTr("Reset to auto")
                    onValueEdited: (value) => exportModel.qualityOverride = value
                    onResetRequested: exportModel.setQualityOverrideToAuto()
                }

                AeFieldLabel {
                    text: qsTr("Target bitrate (kbps)")
                    visible: exportModel.bitrateVisible
                }
                AeNumberField {
                    objectName: "bitrateField"
                    Layout.fillWidth: true
                    Layout.maximumWidth: 280
                    visible: exportModel.bitrateVisible
                    label: qsTr("Target bitrate (kbps)")
                    from: 0
                    to: 200000
                    value: exportModel.bitrateKbps
                    auto: exportModel.bitrateAuto
                    placeholder: qsTr("Auto")
                    resetLabel: qsTr("Reset to auto")
                    onValueEdited: (value) => exportModel.bitrateKbps = value
                    onResetRequested: exportModel.bitrateKbps = 0
                }
                Text {
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    visible: page.issueText("advanced.bitrate") !== ""
                    text: page.issueText("advanced.bitrate")
                    color: theme.danger
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    visible: page.warningText("advanced.bitrate") !== ""
                    text: page.warningText("advanced.bitrate")
                    color: theme.warning
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                }
                Text {
                    objectName: "exportQualityValue"
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    // In Target bitrate mode the kbps field above IS the active
                    // value; repeating it here contradicts "hide CRF/quality".
                    visible: text !== "" && !exportModel.imageQualityVisible
                             && !exportModel.bitrateVisible
                    text: exportModel.qualityValueText
                    color: theme.textMuted
                    font: theme.fontCaption
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Text {
                    objectName: "exportQualityNote"
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: exportModel.qualityNoteText
                    color: theme.textMuted
                    font: theme.fontCaption
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }

                // ---- still/sequence image writer quality ---------------------
                AeFieldLabel {
                    text: exportModel.imageQualityLabel
                    visible: exportModel.imageQualityVisible
                }
                AeNumberField {
                    objectName: "imageQualityField"
                    Layout.fillWidth: true
                    Layout.maximumWidth: 280
                    visible: exportModel.imageQualityVisible
                    label: exportModel.imageQualityLabel
                    from: 0
                    to: 100
                    value: exportModel.imageQuality < 0 ? 75 : exportModel.imageQuality
                    auto: exportModel.imageQualityAuto
                    placeholder: qsTr("Auto (75)")
                    resetLabel: qsTr("Reset to auto")
                    onValueEdited: (value) => exportModel.imageQuality = value
                    onResetRequested: exportModel.imageQuality = -1
                }

                // ---- resolution and frame rate are primary settings ----------
                AeFieldLabel {
                    text: qsTr("Width")
                    visible: exportModel.sizeEditable
                }
                AeNumberField {
                    objectName: "widthField"
                    Layout.fillWidth: true
                    Layout.maximumWidth: 280
                    visible: exportModel.sizeEditable
                    label: qsTr("Width")
                    from: 2
                    to: 16384
                    value: exportModel.width
                    onValueEdited: (value) => exportModel.width = value
                }
                AeFieldLabel {
                    text: qsTr("Height")
                    visible: exportModel.sizeEditable
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: exportModel.sizeEditable
                    spacing: 8
                    AeNumberField {
                        objectName: "heightField"
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        label: qsTr("Height")
                        from: 2
                        to: 16384
                        value: exportModel.height
                        onValueEdited: (value) => exportModel.height = value
                    }
                    Anie.CheckBox {
                        tokens: tokensTable
                        text: qsTr("Keep aspect ratio")
                        checked: exportModel.keepAspectRatio
                        onToggled: exportModel.keepAspectRatio = checked
                    }
                }
                AeFieldLabel { text: qsTr("Frame rate"); visible: exportModel.fpsVisible }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    visible: exportModel.fpsVisible
                    spacing: 3
                    AeNumberField {
                        objectName: "fpsField"
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        label: qsTr("Frame rate")
                        from: 1
                        to: 1000
                        value: exportModel.fps
                        resetLabel: qsTr("Reset to native")
                        onValueEdited: (value) => exportModel.fps = value
                        onResetRequested: exportModel.fps = exportModel.nativeFps
                    }
                    Text {
                        objectName: "exportFpsCap"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: exportModel.fpsCapText
                        color: theme.textMuted
                        font: theme.fontCaption
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                }

                // ---- loop contract for GIF/APNG/WebP -------------------------
                AeFieldLabel {
                    text: qsTr("Loop")
                    visible: exportModel.loopVisible
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    visible: exportModel.loopVisible
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Anie.CheckBox {
                            tokens: tokensTable
                            objectName: "loopEnabledField"
                            visible: !exportModel.loopLocked
                            text: qsTr("Loop")
                            checked: exportModel.loopEnabled
                            onToggled: exportModel.loopEnabled = checked
                        }
                        AeNumberField {
                            objectName: "loopCountField"
                            Layout.fillWidth: true
                            Layout.maximumWidth: 200
                            visible: exportModel.loopEnabled && exportModel.loopCountEditable
                            label: qsTr("Loop count")
                            from: exportModel.loopCountMinimum
                            to: exportModel.loopCountMaximum
                            value: exportModel.loopCount
                            onValueEdited: (value) => exportModel.loopCount = value
                        }
                    }
                    Text {
                        objectName: "exportLoopStatus"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: exportModel.loopStatusText
                        color: theme.textMuted
                        font: theme.fontCaption
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                }

                // ---- byte limit and explicit fit levers ----------------------
                AeFieldLabel {
                    text: qsTr("Size cap (MB)")
                    visible: exportModel.sizeCapVisible
                }
                AeNumberField {
                    objectName: "sizeCapField"
                    Layout.fillWidth: true
                    Layout.maximumWidth: 280
                    visible: exportModel.sizeCapVisible
                    label: qsTr("Size cap (MB)")
                    from: 0
                    to: 8192
                    decimals: 2
                    step: 0.1
                    value: exportModel.sizeCapMB
                    auto: exportModel.sizeCapAuto
                    placeholder: qsTr("Auto")
                    resetLabel: qsTr("Reset to auto")
                    onValueEdited: (value) => exportModel.sizeCapMB = value
                    onResetRequested: exportModel.sizeCapMB = 0
                }
                AeFieldLabel {
                    text: qsTr("Fitting")
                    visible: exportModel.fitVisible
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    visible: exportModel.fitVisible
                    spacing: 4
                    Anie.CheckBox {
                        tokens: tokensTable
                        objectName: "fitUnderLimitField"
                        text: qsTr("Fit under %1").arg(exportModel.fitLimitText)
                        checked: exportModel.fitUnderLimit
                        onToggled: exportModel.fitUnderLimit = checked
                    }
                    Anie.CheckBox {
                        tokens: tokensTable
                        objectName: "fitQualityField"
                        visible: exportModel.fitUnderLimit
                        enabled: exportModel.fitQualityAvailable
                        text: qsTr("Adjust quality / bitrate")
                        checked: exportModel.fitQualityAvailable && exportModel.fitQuality
                        onToggled: exportModel.fitQuality = checked
                    }
                    Anie.CheckBox {
                        tokens: tokensTable
                        objectName: "fitScaleField"
                        visible: exportModel.fitUnderLimit
                        text: qsTr("Reduce resolution")
                        checked: exportModel.fitScale
                        onToggled: exportModel.fitScale = checked
                    }
                    Anie.CheckBox {
                        tokens: tokensTable
                        objectName: "fitFramesField"
                        visible: exportModel.fitUnderLimit
                        text: qsTr("Drop frames / reduce fps")
                        checked: exportModel.fitFrames
                        onToggled: exportModel.fitFrames = checked
                    }
                    Text {
                        objectName: "exportFitConsequence"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: exportModel.fitConsequenceText
                        color: theme.textMuted
                        font: theme.fontCaption
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                }
            }

            // ======================================================== the background
            Anie.CheckBox {
                tokens: tokensTable
                Layout.fillWidth: true
                visible: exportModel.transparencyVisible
                enabled: !exportModel.transparencyLocked
                text: qsTr("Transparent background")
                checked: exportModel.transparency
                onToggled: exportModel.transparency = checked
            }

            // ============================================================= the sound
            Anie.CheckBox {
                tokens: tokensTable
                Layout.fillWidth: true
                visible: exportModel.soundVisible
                text: qsTr("Include sound")
                checked: exportModel.includeSound
                onToggled: exportModel.includeSound = checked
            }

            // ============================================================ the summary
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 4
                implicitHeight: summaryColumn.implicitHeight + 20
                radius: 6
                color: theme.recessed
                ColumnLayout {
                    id: summaryColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.margins: 10
                    spacing: 4
                    Text {
                        objectName: "exportSummaryLine"
                        Layout.fillWidth: true
                        text: exportModel.summaryLine
                        color: theme.text
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    Text {
                        objectName: "exportSummaryLimits"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: exportModel.summaryLimitsLine
                        color: theme.textMuted
                        font: theme.fontCaption
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    Text {
                        objectName: "exportSummaryEffective"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: exportModel.summaryEffectiveLine
                        color: theme.textMuted
                        font: theme.fontCaption
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    Text {
                        objectName: "exportSummaryCap"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: exportModel.summaryCapLine
                        color: exportModel.summaryWarnings.length > 0 ? theme.warning
                                                                     : theme.textMuted
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    // A collision is a fact about THIS name, not a warning about
                    // the destination: it sits beside the cap and states what the
                    // chosen policy will do before the user presses Export.
                    Text {
                        objectName: "exportOverwriteText"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: exportModel.overwriteText
                        color: exportModel.overwriteMode === "replace" ? theme.warning
                                                                       : theme.textMuted
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    // The destination's own explanation, on the BASE view: one
                    // disclosure, not Advanced → Details. A note can be several
                    // sentences, so it stays closed by default.
                    AeDisclosure {
                        id: aboutToggle
                        Layout.fillWidth: true
                        visible: exportModel.destinationNote !== ""
                        text: qsTr("About %1").arg(exportModel.destinationLabel)
                        open: aboutOpen
                        property bool aboutOpen: false
                        onToggled: aboutOpen = !aboutOpen
                    }
                    Text {
                        objectName: "exportDestinationNote"
                        Layout.fillWidth: true
                        visible: aboutToggle.aboutOpen
                        text: exportModel.destinationNote
                        color: theme.textMuted
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    Repeater {
                        model: exportModel.summaryWarnings
                        delegate: Text {
                            required property string modelData
                            Layout.fillWidth: true
                            // No bullet: the list is a paragraph stack, and the
                            // app's export UI does not use decorative marks.
                            text: modelData
                            color: theme.warning
                            font: theme.fontBody
                            wrapMode: Text.WordWrap
                            lineHeight: theme.lineHeight
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                        }
                    }
                    // Field-level warnings: the low bitrate and the double
                    // extension are warnings, not blockers, and a warning nobody
                    // can see is the same as no warning.
                    Repeater {
                        model: exportModel.validationWarnings
                        delegate: Text {
                            required property string modelData
                            Layout.fillWidth: true
                            // No bullet: the list is a paragraph stack, and the
                            // app's export UI does not use decorative marks.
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
            }

            // ========================================================== the preview
            //
            // The output itself, sampled. Same renderer, same plan, same fit and
            // padding as the file - not a thumbnail of the document, which would
            // agree with the settings page while lying about the artifact. The
            // strip is quiet ink: a recessed well per frame and a caption with
            // its project frame.
            Item {
                objectName: "exportPreview"
                Layout.fillWidth: true
                Layout.topMargin: 6
                visible: page.previewShown
                implicitHeight: previewColumn.implicitHeight

                ColumnLayout {
                    id: previewColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Text {
                            text: qsTr("Preview")
                            color: theme.textMuted
                            font: theme.fontHeading
                            Accessible.role: Accessible.Heading
                            Accessible.name: text
                        }
                        // The plan's own selected frames, after caps. The tiles
                        // name their project frame; this states the range they
                        // were sampled FROM, so a 0/100/200 strip can never be
                        // mistaken for a hardcoded one. One tile already names
                        // its frame in its own caption, so a single sample
                        // states it once.
                        Text {
                            objectName: "exportPreviewRange"
                            Layout.leftMargin: 2
                            visible: page.previewApi !== null && page.previewApi.sampleCount > 1
                            text: exportModel.previewRangeText
                            color: theme.textMutedDim
                            font: theme.fontCaption
                            elide: Text.ElideRight
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                        }
                        Text {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignRight
                            // Also while REPLACING old samples: the tiles still
                            // show the previous plan until the new render lands,
                            // and a silent stale frame would claim to be current.
                            text: page.previewApi !== null && page.previewApi.rendering
                                  ? qsTr("Rendering…") : ""
                            color: theme.textMutedDim
                            font: theme.fontCaption
                        }
                    }

                    // One height for every tile: the artifact's aspect gives the
                    // widths, and the row's width gives the height. A single tile
                    // may grow; a full strip stays a strip.
                    Item {
                        id: previewStrip
                        Layout.fillWidth: true
                        readonly property int sampleCount: page.previewApi !== null
                                                           ? page.previewApi.sampleCount : 0
                        readonly property int count: Math.max(page.previewFrames.length,
                                                             page.previewApi !== null
                                                             && page.previewApi.rendering
                                                             ? sampleCount : 0)
                        readonly property real aspect: page.previewApi !== null
                                                       && page.previewApi.aspect > 0
                                                       ? page.previewApi.aspect : 1.0
                        readonly property real gap: 8
                        readonly property real tileHeight: {
                            if (count <= 0) return 0;
                            const available = Math.max(1, width - gap * (count - 1));
                            // Widths are INTEGERS and tileWidth rounds; deriving
                            // the height from the exact share made three 174.7px
                            // shares become 175+175+175 + 16 = 541 in a 540px
                            // row - a horizontal range from the preview alone.
                            const fit = Math.floor(available / count) / aspect;
                            // A lone still may be a little larger than a strip
                            // tile, but not so large that the base view (the
                            // summary and Advanced) falls below the fold.
                            return Math.max(64, Math.min(count === 1 ? 180 : 150, fit));
                        }
                        readonly property real tileWidth: Math.round(tileHeight * aspect)
                        implicitHeight: count > 0 ? Math.round(tileHeight) + 22 : 0

                        Row {
                            anchors.horizontalCenter: parent.horizontalCenter
                            spacing: previewStrip.gap
                            Repeater {
                                model: previewStrip.count
                                delegate: Column {
                                    required property int index
                                    readonly property var frame: index < page.previewFrames.length
                                                                 ? page.previewFrames[index] : null
                                    readonly property bool hasFrame: frame !== null
                                                                     && frame !== undefined
                                    spacing: 3

                                    Rectangle {
                                        width: previewStrip.tileWidth
                                        height: Math.round(previewStrip.tileHeight)
                                        radius: 4
                                        color: theme.recessed
                                        border.width: 1
                                        border.color: theme.hairline
                                        clip: true

                                        Image {
                                            anchors.fill: parent
                                            visible: hasFrame
                                            source: hasFrame ? frame.url : ""
                                            asynchronous: true
                                            cache: false
                                            smooth: true
                                            fillMode: Image.PreserveAspectFit
                                            sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
                                            sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
                                            Accessible.role: Accessible.Graphic
                                            Accessible.name: hasFrame
                                                             ? qsTr("Export preview, %1")
                                                               .arg(frame.caption) : ""
                                        }
                                    }
                                    Text {
                                        width: previewStrip.tileWidth
                                        text: hasFrame ? frame.caption : ""
                                        color: theme.textMuted
                                        font: theme.fontCaption
                                        horizontalAlignment: Text.AlignHCenter
                                        elide: Text.ElideRight
                                        Accessible.ignored: true
                                    }
                                }
                            }
                        }
                    }

                    // A GIF's strip is palette-mapped (the render is not the
                    // file); say what the samples went through instead of
                    // letting a full-colour render imply the file's colours.
                    Text {
                        objectName: "exportPreviewPaletteNote"
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: exportModel.previewPaletteNote
                        color: theme.textMutedDim
                        font: theme.fontCaption
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: page.previewApi !== null ? page.previewApi.errorText : ""
                        color: theme.warning
                        font: theme.fontCaption
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                }
            }

            // ========================================================= the advanced
            AeDisclosure {
                id: advancedToggle
                Layout.fillWidth: true
                Layout.topMargin: 4
                text: qsTr("Advanced")
                open: exportModel.advancedOpen
                onToggled: exportModel.advancedOpen = !exportModel.advancedOpen
            }

            // The Advanced body is INSTANTIATED by the overlay below (it is not a
            // layout child here: a child that was invisible when the page was
            // built does not make the layout re-run when it becomes visible, so
            // the section stayed at y=0 with its content width and overlapped the
            // base rows). The Component is a declaration, not an item, so it costs
            // the layout nothing.
            Component {
                id: advancedComponent
                ColumnLayout {
                    width: advancedLoader.width
                    spacing: 8

                        GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 12
                    rowSpacing: 8

                    // Custom format's two technical rows.
                    AeFieldLabel { text: qsTr("Format"); visible: exportModel.formatVisible }
                    AeComboBox {
                        objectName: qsTr("Format")
                        Layout.fillWidth: true
                        visible: exportModel.formatVisible
                        overlay: page
                        options: exportModel.formatOptions
                        index: exportModel.formatIndex
                        onActivated: (index) => exportModel.formatIndex = index
                    }

                    AeFieldLabel { text: qsTr("Codec"); visible: exportModel.codecVisible }
                    AeComboBox {
                        objectName: qsTr("Codec")
                        Layout.fillWidth: true
                        visible: exportModel.codecVisible
                        overlay: page
                        options: exportModel.codecOptions
                        index: exportModel.codecIndex
                        onActivated: (index) => exportModel.codecIndex = index
                    }

                    // GIF only. One table for the animation (GIMP/FFmpeg
                    // palettegen) or a table per frame (Aseprite/ScreenToGif);
                    // Local trades size and a possible colour jump for each
                    // frame's own palette. Beside the palette size and the
                    // dither, because the three are the GIF encoder's own
                    // properties, not video rate control.
                    AeFieldLabel {
                        text: qsTr("Palette")
                        visible: exportModel.gifPaletteModeVisible
                    }
                    AeComboBox {
                        objectName: qsTr("Palette")
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.gifPaletteModeVisible
                        overlay: page
                        options: exportModel.gifPaletteModeOptions
                        index: exportModel.gifPaletteMode
                        onActivated: (index) => exportModel.gifPaletteMode = index
                    }

                    // GIF only. The palette is a hard 256-colour limit; the
                    // dither is how the encoder hides it. Diffusion is the
                    // Photoshop/FFmpeg default; Ordered keeps the same pattern on
                    // every frame (GIMP's positioned dithering for animations).
                    AeFieldLabel {
                        text: qsTr("Dithering")
                        visible: exportModel.gifDitherVisible
                    }
                    AeComboBox {
                        objectName: qsTr("Dithering")
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.gifDitherVisible
                        overlay: page
                        options: exportModel.gifDitherOptions
                        index: exportModel.gifDitherIndex
                        onActivated: (index) => exportModel.gifDitherIndex = index
                    }

                    Anie.CheckBox {
                        tokens: tokensTable
                        objectName: "twoPassField"
                        Layout.columnSpan: 2
                        visible: exportModel.twoPassVisible
                        text: qsTr("Two-pass encode")
                        checked: exportModel.twoPass
                        onToggled: exportModel.twoPass = checked
                    }

                    // A CEILING for a quality encode (VBV), the control Adobe
                    // calls Maximum Bitrate and Resolve "Restrict to". The target
                    // bitrate mode hides it: the rate is already named there.
                    AeFieldLabel {
                        text: qsTr("Maximum bitrate (kbps)")
                        visible: exportModel.maxBitrateVisible
                    }
                    AeNumberField {
                        objectName: "maxBitrateField"
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.maxBitrateVisible
                        label: qsTr("Maximum bitrate (kbps)")
                        from: 0
                        to: 200000
                        value: exportModel.maxBitrateKbps
                        auto: exportModel.maxBitrateKbps === 0
                        placeholder: qsTr("Auto")
                        resetLabel: qsTr("Reset to auto")
                        onValueEdited: (value) => exportModel.maxBitrateKbps = value
                        onResetRequested: exportModel.maxBitrateKbps = 0
                    }

                    // The codec's own compatibility knobs. Profile and level
                    // decide which decoders can play the file (Adobe and HandBrake
                    // both expose them for H.264/HEVC); the rows exist only where
                    // the encoder writes them.
                    AeFieldLabel {
                        text: qsTr("Profile")
                        visible: exportModel.videoProfileVisible
                    }
                    AeComboBox {
                        objectName: qsTr("Profile")
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.videoProfileVisible
                        overlay: page
                        options: exportModel.videoProfileOptions
                        index: {
                            const options = exportModel.videoProfileOptions
                            for (let i = 0; i < options.length; ++i) {
                                if (options[i].value === exportModel.videoProfile) return i
                            }
                            return 0
                        }
                        onActivated: (index) =>
                            exportModel.videoProfile = exportModel.videoProfileOptions[index].value
                    }
                    AeFieldLabel {
                        text: qsTr("Level")
                        visible: exportModel.videoLevelVisible
                    }
                    AeComboBox {
                        objectName: qsTr("Level")
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.videoLevelVisible
                        overlay: page
                        options: exportModel.videoLevelOptions
                        index: {
                            const options = exportModel.videoLevelOptions
                            for (let i = 0; i < options.length; ++i) {
                                if (options[i].value === exportModel.videoLevel) return i
                            }
                            return 0
                        }
                        onActivated: (index) =>
                            exportModel.videoLevel = exportModel.videoLevelOptions[index].value
                    }
                    Text {
                        Layout.columnSpan: 2
                        Layout.fillWidth: true
                        visible: page.issueText("advanced.profile") !== ""
                                 || page.issueText("advanced.level") !== ""
                        text: page.issueText("advanced.profile") !== ""
                              ? page.issueText("advanced.profile")
                              : page.issueText("advanced.level")
                        color: theme.danger
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                    AeFieldLabel {
                        text: qsTr("Keyframe interval (frames)")
                        visible: exportModel.keyframeVisible
                    }
                    AeNumberField {
                        objectName: "keyframeField"
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.keyframeVisible
                        label: qsTr("Keyframe interval (frames)")
                        from: 0
                        to: 10000
                        value: exportModel.keyframeInterval
                        auto: exportModel.keyframeInterval === 0
                        placeholder: qsTr("Auto")
                        resetLabel: qsTr("Reset to auto")
                        onValueEdited: (value) => exportModel.keyframeInterval = value
                        onResetRequested: exportModel.keyframeInterval = 0
                    }

                    // The colour description is written into the stream AND used
                    // for the RGB->YUV conversion, so the tag cannot disagree with
                    // the pixels. Auto keeps today's untagged output.
                    AeFieldLabel {
                        text: qsTr("Colour space")
                        visible: exportModel.colorDescriptionVisible
                    }
                    AeComboBox {
                        objectName: qsTr("Colour space")
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.colorDescriptionVisible
                        overlay: page
                        options: exportModel.colorSpaceOptions
                        index: exportModel.colorSpace
                        onActivated: (index) => exportModel.colorSpace = index
                    }
                    AeFieldLabel {
                        text: qsTr("Colour range")
                        visible: exportModel.colorDescriptionVisible
                    }
                    AeComboBox {
                        objectName: qsTr("Colour range")
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.colorDescriptionVisible
                        overlay: page
                        options: exportModel.colorRangeOptions
                        index: exportModel.colorRange
                        onActivated: (index) => exportModel.colorRange = index
                    }

                    // The audio layout: the destination pins one, and Advanced may
                    // override it. Auto names the resolved value, so "Auto" is
                    // never an opaque promise. A contradicting choice is a broken
                    // destination contract and the summary says so, the same way
                    // it does for a format override.
                    AeFieldLabel {
                        text: qsTr("Sample rate")
                        visible: exportModel.audioLayoutVisible
                    }
                    AeComboBox {
                        objectName: qsTr("Sample rate")
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.audioLayoutVisible
                        overlay: page
                        options: exportModel.audioSampleRateOptions
                        // Value-based, not positional: the list is filtered by
                        // the resolved audio codec, so a position means nothing
                        // across a format switch.
                        index: {
                            const options = exportModel.audioSampleRateOptions
                            for (let i = 0; i < options.length; ++i) {
                                if (options[i].value === exportModel.audioSampleRateOverride) return i
                            }
                            return 0
                        }
                        onActivated: (index) =>
                            exportModel.audioSampleRateOverride = exportModel.audioSampleRateOptions[index].value
                    }

                    AeFieldLabel {
                        text: qsTr("Channels")
                        visible: exportModel.audioLayoutVisible
                    }
                    AeComboBox {
                        objectName: qsTr("Channels")
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.audioLayoutVisible
                        overlay: page
                        options: exportModel.audioChannelOptions
                        index: {
                            const options = exportModel.audioChannelOptions
                            for (let i = 0; i < options.length; ++i) {
                                if (options[i].value === exportModel.audioChannelsOverride) return i
                            }
                            return 0
                        }
                        onActivated: (index) =>
                            exportModel.audioChannelsOverride = exportModel.audioChannelOptions[index].value
                    }
                    Text {
                        Layout.columnSpan: 2
                        Layout.fillWidth: true
                        visible: page.issueText("advanced.audioRate") !== ""
                                 || page.issueText("advanced.audioChannels") !== ""
                        text: page.issueText("advanced.audioRate") !== ""
                              ? page.issueText("advanced.audioRate")
                              : page.issueText("advanced.audioChannels")
                        color: theme.danger
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }

                    // The audio encoder's rate: a quality knob only. Changing it
                    // cannot change the file's layout, so it never needs a
                    // contract warning.
                    AeFieldLabel {
                        text: qsTr("Audio bitrate (kbps)")
                        visible: exportModel.audioBitrateVisible
                    }
                    AeNumberField {
                        objectName: "audioBitrateField"
                        Layout.fillWidth: true
                        Layout.maximumWidth: 280
                        visible: exportModel.audioBitrateVisible
                        label: qsTr("Audio bitrate (kbps)")
                        from: 0
                        to: 512
                        value: exportModel.audioBitrateKbps
                        auto: exportModel.audioBitrateKbps === 0
                        placeholder: qsTr("Auto")
                        resetLabel: qsTr("Reset to auto")
                        onValueEdited: (value) => exportModel.audioBitrateKbps = value
                        onResetRequested: exportModel.audioBitrateKbps = 0
                    }

                    // The engine has three collision policies; the base summary
                    // states the consequence of the chosen one. Advanced only asks
                    // the question, because most exports never meet it.
                    AeFieldLabel { text: qsTr("If the file exists") }
                    AeComboBox {
                        objectName: qsTr("If the file exists")
                        Layout.fillWidth: true
                        overlay: page
                        options: exportModel.overwriteOptions
                        index: {
                            const options = exportModel.overwriteOptions
                            for (let i = 0; i < options.length; ++i) {
                                if (options[i].value === exportModel.overwriteMode) return i
                            }
                            return -1
                        }
                        onActivated: (index) =>
                            exportModel.overwriteMode = exportModel.overwriteOptions[index].value
                    }

                    AeFieldLabel {
                        text: qsTr("Start number")
                        visible: exportModel.sequenceOptionsVisible
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: exportModel.sequenceOptionsVisible
                        spacing: 8
                        AeNumberField {
                            Layout.fillWidth: true
                            Layout.maximumWidth: 140
                            label: qsTr("Start number")
                            from: 1
                            to: 999999
                            value: exportModel.sequenceStart
                            onValueEdited: (value) => exportModel.sequenceStart = value
                        }
                        Text {
                            text: qsTr("Digits")
                            color: theme.textMuted
                            font: theme.fontBody
                        }
                        AeNumberField {
                            Layout.preferredWidth: 80
                            label: qsTr("Digits")
                            from: 1
                            to: 9
                            value: exportModel.sequenceDigits
                            onValueEdited: (value) => exportModel.sequenceDigits = value
                        }
                    }
                    Text {
                        Layout.columnSpan: 2
                        Layout.fillWidth: true
                        visible: page.issueText("advanced.sequence") !== ""
                        text: page.issueText("advanced.sequence")
                        color: theme.danger
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                        Accessible.role: Accessible.StaticText
                        Accessible.name: text
                    }
                }

                // ---- the frames ---------------------------------------------------
                Text {
                    Layout.fillWidth: true
                    visible: exportModel.rangeVisible
                    text: qsTr("Frames")
                    color: theme.textMuted
                    font: theme.fontHeading
                    Accessible.role: Accessible.Heading
                    Accessible.name: text
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: exportModel.rangeVisible
                    spacing: 4
                    Repeater {
                        model: exportModel.ranges
                        delegate: AeFrameRangeRow {
                            required property int index
                            required property int first
                            required property int last
                            required property string firstName
                            required property string lastName
                            required property bool canRemove

                            Layout.fillWidth: true
                            ordinal: index + 1
                            firstFrame: first
                            lastFrame: last
                            firstLabel: firstName
                            lastLabel: lastName
                            removable: canRemove
                            // Inside a delegate `model` is ambiguous (the role model
                            // vs. a context property); the row reaches the page's
                            // own functions, which reach the model by name.
                            onFirstEdited: (value) => exportModel.ranges.setRangeFirst(index, value)
                            onLastEdited: (value) => exportModel.ranges.setRangeLast(index, value)
                            onRemoveRequested: exportModel.ranges.removeRange(index)
                        }
                    }
                    AeButton {
                        Layout.preferredHeight: theme.toolFieldHeight
                        text: qsTr("Add range")
                        kind: "ghost"
                        iconName: "plus-bold"
                        onClicked: exportModel.ranges.addRange(exportModel.ranges.spanLast())
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: page.issueText("ranges") !== ""
                        text: page.issueText("ranges")
                        color: theme.danger
                        font: theme.fontBody
                        wrapMode: Text.WordWrap
                        lineHeight: theme.lineHeight
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: exportModel.paletteVisible
                    spacing: 8
                    Anie.CheckBox {
                        tokens: tokensTable
                        id: paletteBox
                        Layout.fillWidth: true
                        text: qsTr("Custom palette")
                        checked: exportModel.customPalette
                        onToggled: exportModel.customPalette = checked
                    }
                    AeButton {
                        Layout.preferredHeight: theme.toolFieldHeight
                        kind: "secondary"
                        enabled: paletteBox.checked
                        text: exportModel.palettePath === ""
                              ? qsTr("Choose…") : exportModel.palettePath.split("/").pop()
                        onClicked: page.paletteRequested()
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: page.issueText("advanced.palette") !== ""
                    text: page.issueText("advanced.palette")
                    color: theme.danger
                    font: theme.fontBody
                    wrapMode: Text.WordWrap
                    lineHeight: theme.lineHeight
                }

                // The plan's notes: the destination's own words, a dropped
                // capability, a palette trade. "Details", not "Destination
                // details": several notes are not the destination's (the local
                // palette trade among them). Behind a disclosure because a note
                // can be several lines.
                AeDisclosure {
                    id: detailsToggle
                    Layout.fillWidth: true
                    visible: exportModel.summaryNotes.length > 0
                    text: qsTr("Details")
                    open: detailsOpen
                    property bool detailsOpen: false
                    onToggled: detailsOpen = !detailsOpen
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    visible: detailsToggle.detailsOpen
                    spacing: 4
                    Repeater {
                        model: exportModel.summaryNotes
                        delegate: Text {
                            required property string modelData
                            Layout.fillWidth: true
                            // No bullet: the list is a paragraph stack, and the
                            // app's export UI does not use decorative marks.
                            text: modelData
                            color: theme.textMuted
                            font: theme.fontBody
                            wrapMode: Text.WordWrap
                            lineHeight: theme.lineHeight
                        }
                    }
                }
            }
                }

            Item { Layout.preferredHeight: 8 }
        }

        // The Advanced section, positioned from the disclosure's own geometry.
        // It is a sibling of the page column inside the same Flickable (so it
        // scrolls with the form), and the content height above includes it. The
        // Loader builds the body fresh at the right width when the disclosure
        // opens - the documented lazy-panel workaround; a plain layout child
        // stayed at y=0 because it was invisible when the page was built.
        Item {
            id: advancedOverlay
            objectName: "advancedSection"
            x: pageColumn.x
            y: pageColumn.y + advancedToggle.y + advancedToggle.height + 2
            width: pageColumn.width
            height: advancedLoader.active && advancedLoader.item
                    ? advancedLoader.item.implicitHeight : 0
            clip: true

            Loader {
                id: advancedLoader
                objectName: "advancedLoader"
                width: parent.width
                active: exportModel.advancedOpen
                sourceComponent: advancedComponent
            }
        }
    }

    // A focus change brings its control into view: keyboard travel is only
    // travel if the destination can be seen.
    Connections {
        target: page.Window ? page.Window : null
        function onActiveFocusItemChanged() {
            const item = page.Window ? page.Window.activeFocusItem : null;
            if (!item) return;
            const p = item.mapToItem(pageColumn, 0, 0);
            if (p.y < scroller.contentY) scroller.contentY = Math.max(0, p.y - 8);
            else if (p.y + item.height > scroller.contentY + scroller.height)
                scroller.contentY = Math.min(scroller.contentHeight - scroller.height,
                                             p.y + item.height - scroller.height + 8);
        }
    }

    Popup {
        id: presetMenu
        objectName: "exportPresetMenuPopup"
        parent: page
        modal: false
        dim: false
        focus: true
        padding: 4
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: 168
        height: presetMenuColumn.implicitHeight + 8
        onOpened: page.focusPresetRow(0)
        onClosed: presetMenuButton.forceActiveFocus()
        background: Rectangle {
            radius: 4
            color: theme.floaterBody
            border.width: 1
            border.color: theme.floaterEdge
        }
        contentItem: Column {
            id: presetMenuColumn
            spacing: 0
            Repeater {
                model: [
                    { label: qsTr("Import preset…"), action: 1, enabled: true },
                    { label: qsTr("Export preset…"), action: 2,
                      enabled: exportModel.presetName !== "" }
                ]
                delegate: Item {
                    id: presetMenuRow
                    required property int index
                    required property var modelData
                    readonly property bool rowEnabled: modelData.enabled !== false
                    objectName: index === 0 ? "exportPresetImportRow" : "exportPresetExportRow"
                    width: presetMenuColumn.width
                    height: 24
                    // Arrow keys move between rows; Return/Enter activates one and
                    // Escape closes the menu. The icon button that opens it is
                    // already keyboard-activated, so the menu must not be a
                    // pointer-only surface behind a keyboard-enabled control.
                    Keys.onDownPressed: page.focusPresetRow(index + 1)
                    Keys.onUpPressed: page.focusPresetRow(index - 1)
                    Keys.onReturnPressed: page.triggerPresetRow(index)
                    Keys.onEnterPressed: page.triggerPresetRow(index)
                    Keys.onEscapePressed: presetMenu.close()
                    Rectangle {
                        anchors.fill: parent
                        radius: 3
                        color: (presetMenuRowMouse.containsMouse || presetMenuRow.activeFocus)
                               && presetMenuRow.rowEnabled
                               ? theme.raisedHover : "transparent"
                    }
                    Text {
                        x: 8
                        width: parent.width - 16
                        anchors.verticalCenter: parent.verticalCenter
                        text: presetMenuRow.modelData.label
                        color: presetMenuRow.modelData.enabled === false
                               ? theme.textDisabled : theme.text
                        font: theme.fontBody
                        elide: Text.ElideRight
                    }
                    MouseArea {
                        id: presetMenuRowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: presetMenuRow.modelData.enabled !== false
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.triggerPresetRow(presetMenuRow.index)
                    }
                    Accessible.role: Accessible.Button
                    Accessible.name: presetMenuRow.modelData.label
                    Accessible.onPressAction: page.triggerPresetRow(presetMenuRow.index)
                }
            }
        }
    }

    AeScrollBar {
        id: settingsBar
        objectName: "exportSettingsBar"
        parent: page
        anchors.right: page.right
        anchors.top: scroller.top
        anchors.bottom: scroller.bottom
        orientation: Qt.Vertical
        width: 12
    }

    // See the destination page: only the visible page claims the caret.
    function claimFocus() {
        if (visible) nameField.forceActiveFocus()
    }
    Component.onCompleted: claimFocus()
    onVisibleChanged: claimFocus()
}
