pragma Translator: "AnimeEffects.Tools"

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Anie.UI as Anie

// The Tools dock, now a Qt Quick scene. The scene owns layout and ink; every tool
// decision lives in gui::ToolViewModel, which holds the same ctrl param structs the
// widget panels held as members.
//
// THE ORDER IS THE HIERARCHY, top to bottom:
//   1. the TOOLBOX - the dock's primary control, directly under the dock's own title.
//      It carries no heading, because the QDockWidget already says "Tools" (the widget
//      version's "Toolbox" group title was a QGroupBox artifact);
//   2. the ACTIVE TOOL's panel: its heading names the tool and the trailing word names
//      the mode, then the mode row, the tool's own rows, and the shared brush.
//
// The view settings that used to sit between those two blocks are WINDOW state, not
// tool state: Show mesh, the cut-outside-frame mask, the canvas rotations and Flip
// canvas describe the viewport, not the tool in hand. They live in the window header
// now (qml/HeaderBar.qml), so they are reachable without opening the Tools dock and
// cannot move when the tool changes. The dock is the TOOL.
//
// The whole content is a ScrollView: the mask tool's panel (target, channel, value,
// four brush rows, two switches, Clear) is taller than a dock on a small window, and the
// widget version simply clipped it - there was no scrollbar anywhere in this dock.
Rectangle {
    id: root

    AeTokens { id: tokensTable }

    color: theme.base

    // THE PANEL IS STRUCTURAL, THE VALUES ARE NOT. A row appearing/disappearing
    // needs a fresh subtree because a Column/Flow does not re-layout a child that
    // was invisible when it was built. Read the row VISIBILITY flags into one key
    // (never a value: a slider drag must not rebuild the panel), and rebuild the
    // Loader when it moves.
    property string panelKey: [
        toolModel.panelVisible, toolModel.tool, toolModel.modeIndex,
        toolModel.brushVisible, toolModel.opacityVisible, toolModel.blurVisible,
        toolModel.weightVisible, toolModel.weightHeatmapVisible,
        toolModel.boneIkVisible, toolModel.boneIkTargetVisible, toolModel.boneIkPoleVisible,
        toolModel.boneRestVisible, toolModel.boneEnvelopeVisible,
        toolModel.srtCreateVisible, toolModel.srtCentroidVisible,
        toolModel.srtGroupMode,
        toolModel.weightsStateVisible, toolModel.weightsActionsVisible,
        toolModel.weightsBakeVisible, toolModel.weightsRebakeVisible,
        toolModel.rigVariantsVisible, toolModel.rigVariantEditing,
        toolModel.posePresetsVisible, toolModel.onionSkinVisible, toolModel.onionSkin,
        toolModel.maskPickersVisible, toolModel.maskFields.length,
        toolModel.maskPaintable,
        toolModel.ffdEditPointsVisible, toolModel.ffdReady, toolModel.ffdFalloff,
        toolModel.ffdSpacingVisible, toolModel.ffdCustomMeshVisible
    ].join("|")
    onPanelKeyChanged: reloadPanel()
    function reloadPanel() {
        if (!toolPanelLoader.active)
            return;
        toolPanelLoader.active = false;
        Qt.callLater(function() { toolPanelLoader.active = toolModel.panelVisible; });
    }

    // The IK two-click rule, as HOVER HELP. It used to be a muted sentence under the
    // Target row; a panel carries labels, and a gesture belongs on the control it acts
    // on. The words are the old sentence VERBATIM: it is already translated in every
    // catalog, and hover help is where it belonged. One string, two carriers - the row's
    // tooltip and the combo's description.
    readonly property string ikTargetTip:
        qsTr("Choose an IK target, or click the bone to drive and then its target. Right-click a bone to clear its IK.")

    ScrollView {
        id: scroll
        anchors.fill: parent
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical: AeScrollBar { width: 12 }
        contentWidth: width

        Column {
            id: content
            width: scroll.width
            topPadding: 6
            spacing: 0

            // ---- 1. the toolbox ---------------------------------------------
            Flow {
                id: toolFlow
                x: 12
                width: parent.width - 24
                spacing: 2
                Repeater {
                    model: toolModel.tools
                    delegate: ToolIconButton {
                        iconName: modelData.icon
                        label: modelData.tip
                        checkable: true
                        // the accent is the application's MODE and belongs to the one
                        // button that says which tool is in the artist's hand
                        accent: true
                        enabled: toolModel.driverActive
                        checked: toolModel.tool === modelData.type
                        onClicked: toolModel.activate(modelData.type)
                    }
                }
            }

            Item { width: 1; height: 10 }

            // THE PANEL IS CREATED WHEN A TOOL IS PICKED, not hidden and shown:
            // a Column does not re-run its layout when an invisible child appears,
            // so a panel built with no tool kept every row at y=0. The Loader's
            // sentinel height keeps it in the outer Column's layout while inactive;
            // its content is then built with the real mode row already populated.
            Loader {
                id: toolPanelLoader
                width: parent.width
                height: active && item ? item.implicitHeight : 0.001
                active: toolModel.panelVisible
                sourceComponent: Component {
                    Column {
                        width: toolPanelLoader.width
                    // ---- 2. the active tool's panel ---------------------------------
                    ToolHeading {
                        visible: toolModel.panelVisible
                        title: toolModel.title
                        detail: toolModel.modeName

                        // Clear lives here in both states, so it never moves.
                        ToolTextAction {
                            visible: toolModel.maskPickersVisible
                            enabled: toolModel.maskPaintable
                            text: qsTr("Clear")
                            tip: qsTr("Clear the field being painted (one undo step)")
                            onClicked: toolModel.requestClearMask()
                        }
                    }
                    Column {
                        id: panel
                        width: parent.width
                        visible: toolModel.panelVisible

                        ToolModeRow {
                            visible: toolModel.modes.length > 0
                            modes: toolModel.modes
                            current: toolModel.modeIndex
                            onChosen: (index) => toolModel.setMode(index)
                        }

                        // ---- named rest variants ---------------------------------
                        Item {
                            id: rigVariantSection
                            width: parent.width
                            visible: toolModel.rigVariantsVisible
                            height: visible ? rigVariantColumn.height + 8 : 0

                            Column {
                                id: rigVariantColumn
                                width: parent.width
                                Anie.SectionLabel {
                                    x: 12
                                    width: parent.width - 28
                                    height: 18
                                    tokens: tokensTable
                                    text: qsTr("Rig variants")
                                    verticalAlignment: Text.AlignVCenter
                                }
                                ToolRow {
                                    label: toolModel.rigVariantEditing
                                        ? qsTr("Edit variant") : qsTr("Variant")
                                    AeComboBox {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: theme.toolFieldHeight
                                        textFont: theme.fontBody
                                        options: toolModel.rigVariantNames
                                        index: toolModel.rigVariantIndex
                                        Accessible.name: toolModel.rigVariantEditing
                                            ? qsTr("Edit rig variant") : qsTr("Rig variant")
                                        onActivated: (index) => toolModel.rigVariantIndex = index
                                    }
                                }
                                RowLayout {
                                    x: 12
                                    width: parent.width - 28
                                    height: 28
                                    spacing: 6
                                    AeButton {
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Duplicate")
                                        visible: toolModel.rigVariantEditing
                                        onClicked: toolModel.duplicateRigVariant()
                                    }
                                    AeButton {
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Remove")
                                        visible: toolModel.rigVariantEditing
                                        enabled: toolModel.rigVariantIndex > 0
                                        onClicked: toolModel.removeRigVariant()
                                    }
                                    AeButton {
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Key variant")
                                        visible: !toolModel.rigVariantEditing
                                        enabled: toolModel.rigVariantIndex >= 0
                                        onClicked: toolModel.keyRigVariant()
                                    }
                                }
                                ToolRow {
                                    visible: toolModel.rigVariantEditing
                                    height: visible ? implicitHeight : 0
                                    label: qsTr("Name")
                                    AeTextField {
                                        id: rigVariantNameField
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: theme.toolFieldHeight
                                        textFont: theme.fontBody
                                        accessibleName: qsTr("Rig variant name")
                                        placeholderText: qsTr("Rig variant name")
                                        text: toolModel.rigVariantName
                                        onEditingFinished: toolModel.commitRigVariantName(text)
                                        Connections {
                                            target: toolModel
                                            function onRigVariantsChanged() {
                                                rigVariantNameField.text = toolModel.rigVariantName
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // ---- the rig's named pose library ----------------------
                        Item {
                            id: posePresetSection
                            width: parent.width
                            visible: toolModel.posePresetsVisible
                            height: visible ? posePresetColumn.height + 8 : 0

                            Column {
                                id: posePresetColumn
                                width: parent.width
                                Anie.SectionLabel {
                                    x: 12
                                    width: parent.width - 28
                                    height: 18
                                    tokens: tokensTable
                                    text: qsTr("Pose presets")
                                    verticalAlignment: Text.AlignVCenter
                                }
                                ToolRow {
                                    label: qsTr("Pose")
                                    AeComboBox {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: theme.toolFieldHeight
                                        textFont: theme.fontBody
                                        options: toolModel.posePresetNames
                                        index: toolModel.posePresetIndex
                                        Accessible.name: qsTr("Pose preset")
                                        onActivated: (index) => toolModel.posePresetIndex = index
                                    }
                                }
                                RowLayout {
                                    x: 12
                                    width: parent.width - 28
                                    height: 28
                                    spacing: 6
                                    AeButton {
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Apply")
                                        enabled: toolModel.posePresetIndex >= 0
                                        onClicked: toolModel.applyPosePreset()
                                    }
                                    ToolMenu {
                                        // The primary verb is Apply; replacing and deleting
                                        // a named pose are maintenance verbs.
                                        visible: toolModel.posePresetIndex >= 0
                                        label: qsTr("More pose actions")
                                        items: [
                                            { label: qsTr("Update from current pose"), action: 0, enabled: true },
                                            { label: qsTr("Delete"), action: 1, enabled: true }
                                        ]
                                        onTriggered: (action) => {
                                            if (action === 0) {
                                                toolModel.updatePosePreset()
                                            } else {
                                                toolModel.deletePosePreset()
                                            }
                                        }
                                    }
                                }
                                RowLayout {
                                    x: 12
                                    width: parent.width - 28
                                    height: 28
                                    spacing: 6
                                    AeButton {
                                        id: keyWholePoseButton
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Key whole pose")
                                        onClicked: toolModel.keyWholePose()
                                        HoverHandler { id: keyWholeHover }
                                    }
                                    AeToolTip {
                                        ownerItem: keyWholePoseButton
                                        shown: keyWholeHover.hovered
                                        text: qsTr("Write a key at the playhead for every animated bone channel")
                                    }
                                    AeButton {
                                        id: resetPoseButton
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Reset pose")
                                        onClicked: toolModel.resetPose()
                                        HoverHandler { id: resetHover }
                                    }
                                    AeToolTip {
                                        ownerItem: resetPoseButton
                                        shown: resetHover.hovered
                                        text: qsTr("Write the rest value of every animated channel at the playhead")
                                    }
                                }
                                RowLayout {
                                    x: 12
                                    width: parent.width - 28
                                    height: 28
                                    spacing: 6
                                    AeButton {
                                        id: copyPoseButton
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Copy pose")
                                        enabled: toolModel.canCopyPose
                                        onClicked: toolModel.copyPose()
                                        HoverHandler { id: copyPoseHover }
                                    }
                                    AeToolTip {
                                        ownerItem: copyPoseButton
                                        shown: copyPoseHover.hovered
                                        text: qsTr("Copy selected editable bones, or the whole pose when nothing is selected")
                                    }
                                    AeButton {
                                        id: pastePoseButton
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Paste pose")
                                        enabled: toolModel.canPastePose
                                        onClicked: toolModel.pastePose()
                                        HoverHandler { id: pastePoseHover }
                                    }
                                    AeToolTip {
                                        ownerItem: pastePoseButton
                                        shown: pastePoseHover.hovered
                                        text: qsTr("Paste onto selected editable bones, or every matching bone when nothing is selected")
                                    }
                                }
                                RowLayout {
                                    x: 12
                                    width: parent.width - 28
                                    height: 28
                                    spacing: 6
                                    AeTextField {
                                        id: poseNameField
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: theme.toolFieldHeight
                                        textFont: theme.fontBody
                                        placeholderText: qsTr("New pose name")
                                        accessibleName: qsTr("New pose name")
                                        onEditingFinished: {
                                            if (text.length > 0) {
                                                toolModel.savePosePreset(text)
                                            }
                                        }
                                    }
                                    AeButton {
                                        Layout.preferredWidth: 72
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Save")
                                        enabled: poseNameField.text.length > 0
                                        onClicked: toolModel.savePosePreset(poseNameField.text)
                                    }
                                }
                            }
                        }

                        // ---- the rig outliner ---------------------------------
                        // The bone list IS the rig's identity: click a row to select
                        // the bone (the canvas highlight follows), type its name below.
                        // A fixed-height section with an explicit height, because a
                        // hidden child of a Column is not re-positioned when it
                        // reappears (Qt Quick positions on height, not visibility).
                        Item {
                            id: rigSection
                            width: parent.width
                            visible: toolModel.boneListVisible
                            height: visible ? (rigHeader.height + rigSeparator.height
                                              + rigList.height + poseSelectionHint.height
                                              + rigNameRow.height
                                              + (toolModel.boneRestVisible ? 3 * theme.listRowHeight : 0)
                                              + (toolModel.boneEnvelopeVisible ? 4 * theme.listRowHeight : 0)
                                              + 10) : 0

                            Anie.SectionLabel {
                                id: rigHeader
                                x: 12
                                width: parent.width - 28
                                height: 18
                                tokens: tokensTable
                                text: qsTr("Rig")
                                verticalAlignment: Text.AlignVCenter
                            }

                            Row {
                                anchors.right: parent.right
                                anchors.rightMargin: 8
                                y: 0
                                height: 18
                                spacing: 2
                                ToolIconButton {
                                    width: 18
                                    height: 18
                                    iconSize: 12
                                    iconName: "eye-close"
                                    label: qsTr("Hide unselected")
                                    visible: toolModel.canHideUnselected
                                    onClicked: toolModel.requestHideUnselectedBones()
                                }
                                ToolIconButton {
                                    width: 18
                                    height: 18
                                    iconSize: 12
                                    iconName: "eye-open"
                                    label: qsTr("Show all bones")
                                    visible: toolModel.hasHiddenBones
                                    onClicked: toolModel.requestShowAllBones()
                                }
                                ToolIconButton {
                                    width: 18
                                    height: 18
                                    iconSize: 12
                                    iconName: "lock-open"
                                    label: qsTr("Unlock all bones")
                                    visible: toolModel.hasLockedBones
                                    onClicked: toolModel.requestUnlockAllBones()
                                }
                            }

                            Item {
                                id: rigSeparator
                                y: rigHeader.height
                                width: 1
                                height: 2
                            }

                            ListView {
                                id: rigList
                                objectName: "rigList"
                                x: 8
                                y: rigHeader.height + rigSeparator.height
                                width: parent.width - 16
                                height: Math.min(contentHeight, 150)
                                clip: true
                                boundsBehavior: Flickable.StopAtBounds
                                focus: true
                                activeFocusOnTab: true
                                model: toolModel.boneList
                                Accessible.role: Accessible.List
                                Accessible.name: qsTr("Rig bones")
                                Accessible.description: qsTr(
                                    "Use arrow keys to move, Enter or Space to select, Ctrl to toggle, Shift for a range")

                                function moveCurrent(delta) {
                                    const next = Math.max(0, Math.min(count - 1, currentIndex + delta))
                                    if (next !== currentIndex) {
                                        currentIndex = next
                                        positionViewAtIndex(currentIndex, ListView.Contain)
                                    }
                                }
                                function jumpCurrent(target) {
                                    if (count > 0) {
                                        currentIndex = Math.max(0, Math.min(count - 1, target))
                                        positionViewAtIndex(currentIndex, ListView.Contain)
                                    }
                                }
                                function activateCurrent(isRange, isAdditive) {
                                    if (!currentItem)
                                        return
                                    if (isRange)
                                        toolModel.selectBoneRange(currentItem.boneId, isAdditive)
                                    else
                                        toolModel.selectBone(currentItem.boneId, isAdditive)
                                }
                                Keys.onUpPressed: {
                                    moveCurrent(-1)
                                    event.accepted = true
                                }
                                Keys.onDownPressed: {
                                    moveCurrent(1)
                                    event.accepted = true
                                }
                                Keys.onPressed: (event) => {
                                    if (event.key === Qt.Key_Home) {
                                        jumpCurrent(0)
                                        event.accepted = true
                                    } else if (event.key === Qt.Key_End) {
                                        jumpCurrent(count - 1)
                                        event.accepted = true
                                    }
                                }
                                Keys.onReturnPressed: {
                                    activateCurrent(Boolean(event.modifiers & Qt.ShiftModifier),
                                                    Boolean(event.modifiers & Qt.ControlModifier))
                                    event.accepted = true
                                }
                                Keys.onSpacePressed: {
                                    activateCurrent(Boolean(event.modifiers & Qt.ShiftModifier),
                                                    Boolean(event.modifiers & Qt.ControlModifier))
                                    event.accepted = true
                                }

                                delegate: Rectangle {
                                    required property int index
                                    required property int boneId
                                    required property string name
                                    required property int depth
                                    required property bool selected
                                    required property bool ikDriven
                                    required property bool ikUnreachable
                                    required property string ikText
                                    required property bool hidden
                                    required property bool hiddenByAncestor
                                    required property bool locked
                                    required property bool displayEditable
                                    readonly property bool effectiveHidden: hidden || hiddenByAncestor

                                    width: ListView.view ? ListView.view.width : 0
                                    height: 22
                                    radius: 3
                                    opacity: effectiveHidden ? 0.55 : 1.0
                                    color: selected
                                        ? Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.06)
                                        : "transparent"

                                    Rectangle {
                                        anchors.fill: parent
                                        radius: 3
                                        color: "transparent"
                                        border.width: 1
                                        border.color: theme.focus
                                        visible: rigList.activeFocus
                                                 && rigList.currentIndex === index
                                    }

                                    Rectangle {
                                        visible: selected
                                        x: 0
                                        y: 2
                                        width: 2
                                        height: parent.height - 4
                                        radius: 1
                                        color: theme.accent
                                    }

                                    Text {
                                        x: 10 + depth * 12
                                        width: parent.width - x - (ikChip.visible ? ikChip.width + 60 : 48)
                                        height: parent.height
                                        text: name
                                        color: locked ? theme.textMuted : theme.text
                                        font: theme.fontBody
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                        Accessible.role: Accessible.ListItem
                                        Accessible.name: text
                                        Accessible.selected: selected
                                        Accessible.description: qsTr(
                                            "Ctrl-click toggles, Shift-click selects a range")
                                        Accessible.onPressAction: {
                                            rigList.currentIndex = index
                                            toolModel.selectBone(boneId, false)
                                        }
                                    }

                                    Text {
                                        id: ikChip
                                        visible: ikDriven
                                        anchors.right: parent.right
                                        anchors.rightMargin: 52
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: ikUnreachable ? qsTr("IK!")
                                                            : (ikText.length > 0 ? ikText : qsTr("IK"))
                                        color: ikUnreachable ? theme.warning : theme.textMuted
                                        font: theme.fontCaption
                                        Accessible.role: Accessible.StaticText
                                        Accessible.name: ikUnreachable ? qsTr("IK target unreachable")
                                                                        : qsTr("Driven by IK")
                                    }

                                    ToolIconButton {
                                        id: boneVisibilityButton
                                        z: 3
                                        x: parent.width - 46
                                        y: 0
                                        width: 20
                                        height: 22
                                        iconSize: 14
                                        iconName: effectiveHidden ? "eye-close" : "eye-open"
                                        label: effectiveHidden ? qsTr("Show %1").arg(name)
                                                               : qsTr("Hide %1").arg(name)
                                        tipText: hiddenByAncestor
                                            ? qsTr("Unhide the parent bone first")
                                            : label
                                        enabled: displayEditable && !hiddenByAncestor
                                        checkable: true
                                        checked: effectiveHidden
                                        onClicked: toolModel.requestBoneHidden(boneId, !hidden)
                                    }

                                    ToolIconButton {
                                        id: boneLockButton
                                        z: 3
                                        x: parent.width - 24
                                        y: 0
                                        width: 20
                                        height: 22
                                        iconSize: 14
                                        iconName: locked ? "lock" : "lock-open"
                                        label: locked ? qsTr("Unlock %1").arg(name)
                                                      : qsTr("Lock %1").arg(name)
                                        enabled: displayEditable
                                        checkable: true
                                        checked: locked
                                        onClicked: toolModel.requestBoneLocked(boneId, !locked)
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        acceptedButtons: Qt.LeftButton
                                        onClicked: (mouse) => {
                                            rigList.currentIndex = index
                                            const additive = Boolean(mouse.modifiers & Qt.ControlModifier)
                                            if (mouse.modifiers & Qt.ShiftModifier)
                                                toolModel.selectBoneRange(boneId, additive)
                                            else
                                                toolModel.selectBone(boneId, additive)
                                        }
                                    }
                                }
                            }

                            Text {
                                id: poseSelectionHint
                                objectName: "poseSelectionHint"
                                x: 12
                                y: rigHeader.height + rigSeparator.height + rigList.height
                                width: parent.width - 24
                                visible: toolModel.poseSelectionText.length > 0
                                height: visible ? 42 : 0
                                text: toolModel.poseSelectionText
                                color: theme.textMuted
                                font: theme.fontCaption
                                wrapMode: Text.WordWrap
                                lineHeight: theme.lineHeight
                                Accessible.role: Accessible.StaticText
                                Accessible.name: text
                            }

                            ToolRow {
                                id: rigNameRow
                                y: poseSelectionHint.y + poseSelectionHint.height
                                visible: toolModel.boneNameEditable
                                height: visible ? implicitHeight : 0
                                label: qsTr("Name")
                                AeTextField {
                                    id: boneNameField
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: theme.toolFieldHeight
                                    textFont: theme.fontBody
                                    accessibleName: qsTr("Bone name")
                                    placeholderText: qsTr("Bone name")
                                    text: toolModel.boneName
                                    onEditingFinished: toolModel.commitBoneName(text)
                                    Connections {
                                        target: toolModel
                                        function onBoneListChanged() {
                                            boneNameField.text = toolModel.boneName
                                        }
                                    }
                                }
                            }
                            ToolSliderRow {
                                id: boneRestXRow
                                y: rigNameRow.y + rigNameRow.height
                                visible: toolModel.boneRestVisible
                                enabled: toolModel.boneEditingEnabled
                                gaugeVisible: false
                                label: qsTr("Position X")
                                from: toolModel.boneRestPositionMin
                                to: toolModel.boneRestPositionMax
                                step: 1
                                decimals: 2
                                value: toolModel.boneRestX
                                onValueEdited: (value) => toolModel.boneRestX = value
                            }
                            ToolSliderRow {
                                id: boneRestYRow
                                y: boneRestXRow.y + boneRestXRow.height
                                visible: toolModel.boneRestVisible
                                enabled: toolModel.boneEditingEnabled
                                gaugeVisible: false
                                label: qsTr("Position Y")
                                from: toolModel.boneRestPositionMin
                                to: toolModel.boneRestPositionMax
                                step: 1
                                decimals: 2
                                value: toolModel.boneRestY
                                onValueEdited: (value) => toolModel.boneRestY = value
                            }
                            ToolSliderRow {
                                id: boneRestRotationRow
                                y: boneRestYRow.y + boneRestYRow.height
                                visible: toolModel.boneRestVisible
                                enabled: toolModel.boneEditingEnabled
                                gaugeVisible: false
                                label: qsTr("Rotation")
                                from: toolModel.boneRestRotationMin
                                to: toolModel.boneRestRotationMax
                                step: 1
                                decimals: 1
                                suffix: qsTr("°")
                                value: toolModel.boneRestRotation
                                onValueEdited: (value) => toolModel.boneRestRotation = value
                            }
                            ToolSliderRow {
                                id: boneEnvelopeStartXRow
                                y: boneRestRotationRow.y + boneRestRotationRow.height
                                visible: toolModel.boneEnvelopeVisible
                                enabled: toolModel.boneEditingEnabled
                                gaugeVisible: false
                                label: qsTr("Start width")
                                from: toolModel.boneEnvelopeMin
                                to: toolModel.boneEnvelopeMax
                                step: 1
                                decimals: 2
                                value: toolModel.boneEnvelopeStartX
                                onValueEdited: (value) => toolModel.boneEnvelopeStartX = value
                            }
                            ToolSliderRow {
                                id: boneEnvelopeStartYRow
                                y: boneEnvelopeStartXRow.y + boneEnvelopeStartXRow.height
                                visible: toolModel.boneEnvelopeVisible
                                enabled: toolModel.boneEditingEnabled
                                gaugeVisible: false
                                label: qsTr("Start height")
                                from: toolModel.boneEnvelopeMin
                                to: toolModel.boneEnvelopeMax
                                step: 1
                                decimals: 2
                                value: toolModel.boneEnvelopeStartY
                                onValueEdited: (value) => toolModel.boneEnvelopeStartY = value
                            }
                            ToolSliderRow {
                                id: boneEnvelopeEndXRow
                                y: boneEnvelopeStartYRow.y + boneEnvelopeStartYRow.height
                                visible: toolModel.boneEnvelopeVisible
                                enabled: toolModel.boneEditingEnabled
                                gaugeVisible: false
                                label: qsTr("End width")
                                from: toolModel.boneEnvelopeMin
                                to: toolModel.boneEnvelopeMax
                                step: 1
                                decimals: 2
                                value: toolModel.boneEnvelopeEndX
                                onValueEdited: (value) => toolModel.boneEnvelopeEndX = value
                            }
                            ToolSliderRow {
                                id: boneEnvelopeEndYRow
                                y: boneEnvelopeEndXRow.y + boneEnvelopeEndXRow.height
                                visible: toolModel.boneEnvelopeVisible
                                enabled: toolModel.boneEditingEnabled
                                gaugeVisible: false
                                label: qsTr("End height")
                                from: toolModel.boneEnvelopeMin
                                to: toolModel.boneEnvelopeMax
                                step: 1
                                decimals: 2
                                value: toolModel.boneEnvelopeEndY
                                onValueEdited: (value) => toolModel.boneEnvelopeEndY = value
                            }
                        }

                        // ---- constraint overlay ----------------------------------
                        Anie.ToggleRow {
                            id: constraintsRow
                            visible: toolModel.constraintsToggleVisible
                            x: 12
                            width: parent ? parent.width - 28 : 0
                            tokens: tokensTable
                            boxOnRight: false
                            text: qsTr("Show constraints")
                            description: qsTr("Draw IK targets, poles, follow links and rotation limits on the rig")
                            checked: toolModel.showConstraints
                            onToggled: toolModel.showConstraints = checked
                            AeToolTip {
                                ownerItem: constraintsRow
                                text: constraintsRow.description
                                shown: constraintsRow.hovered && constraintsRow.description !== ""
                            }
                        }
                        Anie.ToggleRow {
                            id: onionSkinRow
                            visible: toolModel.onionSkinVisible
                            x: 12
                            width: parent ? parent.width - 28 : 0
                            tokens: tokensTable
                            boxOnRight: false
                            text: qsTr("Onion skin")
                            description: qsTr("Show nearby evaluated poses as muted rig ghosts")
                            checked: toolModel.onionSkin
                            onToggled: toolModel.onionSkin = checked
                            AeToolTip {
                                ownerItem: onionSkinRow
                                text: onionSkinRow.description
                                shown: onionSkinRow.hovered && onionSkinRow.description !== ""
                            }
                        }
                        ToolSliderRow {
                            visible: toolModel.onionSkinVisible && toolModel.onionSkin
                            gaugeVisible: false
                            label: qsTr("Previous")
                            tip: qsTr("Number of earlier frames shown as ghosts")
                            from: 0
                            to: 5
                            step: 1
                            decimals: 0
                            value: toolModel.onionSkinBefore
                            onValueEdited: (value) => toolModel.onionSkinBefore = value
                        }
                        ToolSliderRow {
                            visible: toolModel.onionSkinVisible && toolModel.onionSkin
                            gaugeVisible: false
                            label: qsTr("Next")
                            tip: qsTr("Number of later frames shown as ghosts")
                            from: 0
                            to: 5
                            step: 1
                            decimals: 0
                            value: toolModel.onionSkinAfter
                            onValueEdited: (value) => toolModel.onionSkinAfter = value
                        }

                        // ---- precise selected-bone pose channels ------------
                        // The outliner chooses identity; these fields author exact
                        // absolute channel values without a canvas gesture. IK-driven
                        // bones stay readable but disabled, because the solve owns them.
                        Item {
                            id: poseChannelSection
                            width: parent.width
                            visible: toolModel.poseBoneFieldsVisible
                            height: visible ? (poseChannelColumn.implicitHeight + 30) : 0
                            Accessible.role: Accessible.Grouping
                            Accessible.name: qsTr("Selected bone pose channels")

                            Anie.SectionLabel {
                                id: poseChannelHeader
                                x: 12
                                y: 4
                                width: parent.width - 24
                                height: 18
                                tokens: tokensTable
                                text: qsTr("Selected bone")
                                verticalAlignment: Text.AlignVCenter
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.rightMargin: 16
                                anchors.top: poseChannelHeader.top
                                width: parent.width * 0.45
                                text: toolModel.poseBoneName
                                color: theme.text
                                font: theme.fontBody
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignRight
                                verticalAlignment: Text.AlignVCenter
                                Accessible.role: Accessible.StaticText
                                Accessible.name: text
                            }

                            Column {
                                id: poseChannelColumn
                                x: 0
                                y: 24
                                width: parent.width
                                spacing: 0

                                ToolSliderRow {
                                    gaugeVisible: false
                                    label: qsTr("Rotation")
                                    tip: toolModel.poseBoneFieldsTip
                                    enabled: toolModel.poseBoneFieldsEnabled
                                    from: toolModel.poseRotateMin
                                    to: toolModel.poseRotateMax
                                    step: 1
                                    decimals: 1
                                    suffix: qsTr("°")
                                    value: toolModel.poseRotate
                                    onValueEdited: (value) => toolModel.poseRotate = value
                                }
                                ToolSliderRow {
                                    gaugeVisible: false
                                    visible: toolModel.poseIkWeightVisible
                                    height: visible ? implicitHeight : 0
                                    label: qsTr("IK Weight")
                                    tip: qsTr("0 is exact FK, 1 is full IK; values between blend the solved rotation")
                                    enabled: toolModel.boneEditingEnabled
                                    from: 0
                                    to: 100
                                    step: 1
                                    decimals: 0
                                    suffix: "%"
                                    value: toolModel.poseIkWeight * 100
                                    onValueEdited: (value) => toolModel.poseIkWeight = value / 100
                                }
                                ToolSliderRow {
                                    gaugeVisible: false
                                    label: qsTr("Position X")
                                    enabled: toolModel.poseTransformEnabled
                                    from: toolModel.poseTranslateMin
                                    to: toolModel.poseTranslateMax
                                    step: 1
                                    decimals: 2
                                    value: toolModel.posePositionX
                                    onValueEdited: (value) => toolModel.posePositionX = value
                                }
                                ToolSliderRow {
                                    gaugeVisible: false
                                    label: qsTr("Position Y")
                                    enabled: toolModel.poseTransformEnabled
                                    from: toolModel.poseTranslateMin
                                    to: toolModel.poseTranslateMax
                                    step: 1
                                    decimals: 2
                                    value: toolModel.posePositionY
                                    onValueEdited: (value) => toolModel.posePositionY = value
                                }
                                ToolSliderRow {
                                    gaugeVisible: false
                                    label: qsTr("Scale X")
                                    enabled: toolModel.poseTransformEnabled
                                    from: toolModel.poseScaleMin
                                    to: toolModel.poseScaleMax
                                    step: 0.01
                                    decimals: 3
                                    value: toolModel.poseScaleX
                                    onValueEdited: (value) => toolModel.poseScaleX = value
                                }
                                ToolSliderRow {
                                    gaugeVisible: false
                                    label: qsTr("Scale Y")
                                    enabled: toolModel.poseTransformEnabled
                                    from: toolModel.poseScaleMin
                                    to: toolModel.poseScaleMax
                                    step: 0.01
                                    decimals: 3
                                    value: toolModel.poseScaleY
                                    onValueEdited: (value) => toolModel.poseScaleY = value
                                }
                            }
                        }

                        // ---- rig health --------------------------------------
                        // Validation is document state, not a modal: a compact status
                        // stays visible and the issue list can select the bone it names.
                        Item {
                            id: rigHealthSection
                            width: parent.width
                            visible: toolModel.rigHealthVisible
                            height: visible ? (26 + Math.min(rigIssueList.contentHeight, 96) + 8) : 0

                            Rectangle {
                                x: 8
                                width: parent.width - 16
                                height: parent.height
                                radius: 4
                                color: theme.recessed
                                border.width: 1
                                border.color: theme.hairline
                            }

                            Row {
                                x: 16
                                y: 5
                                width: parent.width - 32
                                height: 18
                                spacing: 6

                                Rectangle {
                                    width: 7
                                    height: 7
                                    radius: 3.5
                                    anchors.verticalCenter: parent.verticalCenter
                                    color: toolModel.rigHealthValid ? theme.textMuted
                                         : toolModel.rigHealthHasError ? theme.danger
                                                                       : theme.warning
                                }
                                Text {
                                    width: parent.width - 13
                                    text: toolModel.rigHealthValid ? qsTr("Rig valid")
                                        : toolModel.rigIssueCount === 1 ? qsTr("1 issue")
                                        : qsTr("%1 issues").arg(toolModel.rigIssueCount)
                                    color: toolModel.rigHealthValid ? theme.text
                                         : toolModel.rigHealthHasError ? theme.danger
                                                                       : theme.warning
                                    font: theme.fontLabel
                                    verticalAlignment: Text.AlignVCenter
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                            }

                            ListView {
                                id: rigIssueList
                                x: 12
                                y: 26
                                width: parent.width - 24
                                height: Math.min(contentHeight, 96)
                                clip: true
                                interactive: true
                                boundsBehavior: Flickable.StopAtBounds
                                model: toolModel.rigIssues
                                Accessible.role: Accessible.List
                                Accessible.name: qsTr("Rig issues")

                                delegate: Item {
                                    width: ListView.view ? ListView.view.width : 0
                                    height: Math.max(22, issueText.implicitHeight + 6)

                                    Rectangle {
                                        width: 3
                                        height: parent.height - 6
                                        y: 3
                                        radius: 1.5
                                        color: modelData.severity === "error" ? theme.danger
                                             : modelData.severity === "warning" ? theme.warning
                                                                               : theme.textMuted
                                    }
                                    Text {
                                        id: issueText
                                        x: 9
                                        width: parent.width - 9
                                        text: modelData.message
                                        color: theme.text
                                        font: theme.fontCaption
                                        wrapMode: Text.WordWrap
                                        lineHeight: theme.lineHeight
                                        Accessible.role: modelData.boneId > 0 ? Accessible.Button : Accessible.ListItem
                                        Accessible.name: text
                                        Accessible.onPressAction: {
                                            if (modelData.boneId > 0)
                                                toolModel.selectRigIssue(modelData.boneId)
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        enabled: modelData.boneId > 0
                                        onClicked: toolModel.selectRigIssue(modelData.boneId)
                                    }
                                }
                            }
                        }

                        // ---- legacy multi-pose guidance ---------------------
                        Item {
                            id: legacyRigSection
                            width: parent.width
                            visible: toolModel.legacyRigVisible
                            height: visible ? 50 : 0

                            Rectangle {
                                x: 8
                                width: parent.width - 16
                                height: parent.height - 4
                                radius: 4
                                color: theme.recessed
                                border.width: 1
                                border.color: theme.warning
                            }
                            Column {
                                x: 16
                                y: 6
                                width: parent.width - 32
                                spacing: 1
                                Text {
                                    text: qsTr("Legacy multi-pose rig")
                                    color: theme.warning
                                    font: theme.fontLabel
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                                Text {
                                    width: parent.width
                                    text: toolModel.legacyRigCount === 1
                                          ? qsTr("1 BoneKey, legacy renderer")
                                          : qsTr("%1 BoneKeys, legacy renderer").arg(toolModel.legacyRigCount)
                                    color: theme.textMuted
                                    font: theme.fontCaption
                                    elide: Text.ElideRight
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                            }
                            HoverHandler { id: legacyRigHover }
                            AeToolTip {
                                ownerItem: legacyRigSection
                                shown: legacyRigHover.hovered
                                text: qsTr("This layer keeps its independent legacy pose streams. New rest-rig, variant and constraint tools stay unavailable until those streams are baked or given per-variant channels.")
                            }
                        }

                        // ---- the selected bone's hard rotation limit --------
                        // A fixed-height block (the Column positions on height, not
                        // visibility): the toggle plus one range in degrees. The
                        // fields stay in place when the toggle is off, disabled.
                        Item {
                            id: limitSection
                            width: parent.width
                            visible: toolModel.boneLimitVisible
                            enabled: toolModel.boneEditingEnabled
                            height: visible ? limitColumn.height + 6 : 0

                            Column {
                                id: limitColumn
                                width: parent.width
                                Anie.ToggleRow {
                                    id: rotateLimitRow
                                    x: 12
                                    width: parent ? parent.width - 28 : 0
                                    tokens: tokensTable
                                    boxOnRight: false
                                    text: qsTr("Rotate limit")
                                    description: qsTr("Clamp this bone's local rotation, after the pose and after IK")
                                    checked: toolModel.boneLimitEnabled
                                    onToggled: toolModel.boneLimitEnabled = checked
                                    AeToolTip {
                                        ownerItem: rotateLimitRow
                                        text: rotateLimitRow.description
                                        shown: rotateLimitRow.hovered && rotateLimitRow.description !== ""
                                    }
                                }
                                ToolSliderRow {
                                    label: qsTr("Min")
                                    enabled: toolModel.boneLimitEnabled
                                    from: -toolModel.boneLimitRange
                                    to: toolModel.boneLimitRange
                                    step: 1
                                    decimals: 0
                                    suffix: qsTr("°")
                                    value: toolModel.boneLimitMin
                                    onValueEdited: (value) => toolModel.boneLimitMin = value
                                }
                                ToolSliderRow {
                                    label: qsTr("Max")
                                    enabled: toolModel.boneLimitEnabled
                                    from: -toolModel.boneLimitRange
                                    to: toolModel.boneLimitRange
                                    step: 1
                                    decimals: 0
                                    suffix: qsTr("°")
                                    value: toolModel.boneLimitMax
                                    onValueEdited: (value) => toolModel.boneLimitMax = value
                                }
                            }
                        }

                        // ---- the selected bone's copy rotation ("follow") ---
                        Item {
                            id: followSection
                            width: parent.width
                            visible: toolModel.boneFollowVisible
                            enabled: toolModel.boneEditingEnabled
                            height: visible ? followColumn.height + 6 : 0

                            Column {
                                id: followColumn
                                width: parent.width
                                ToolRow {
                                    label: qsTr("Follow")
                                    AeComboBox {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: theme.toolFieldHeight
                                        textFont: theme.fontBody
                                        options: toolModel.boneFollowOptions
                                        index: toolModel.boneFollowIndex
                                        Accessible.name: qsTr("Follow target")
                                        onActivated: (index) => toolModel.boneFollowIndex = index
                                    }
                                }
                                ToolSliderRow {
                                    label: qsTr("Weight")
                                    from: 0
                                    to: 100
                                    step: 1
                                    decimals: 0
                                    suffix: "%"
                                    value: toolModel.boneFollowWeight * 100
                                    onValueEdited: (value) => toolModel.boneFollowWeight = value / 100
                                }
                                ToolSliderRow {
                                    label: qsTr("Offset")
                                    from: -toolModel.boneLimitRange
                                    to: toolModel.boneLimitRange
                                    step: 1
                                    decimals: 0
                                    suffix: qsTr("°")
                                    value: toolModel.boneFollowOffset
                                    onValueEdited: (value) => toolModel.boneFollowOffset = value
                                }
                            }
                        }

                        // ---- the selected bone's rest parent ------------------
                        Item {
                            id: parentSection
                            width: parent.width
                            visible: toolModel.boneParentVisible
                            enabled: toolModel.boneEditingEnabled
                            height: visible ? parentRow.height + 6 : 0
                            ToolRow {
                                id: parentRow
                                label: qsTr("Parent")
                                AeComboBox {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: theme.toolFieldHeight
                                    textFont: theme.fontBody
                                    // The rig's bone list, with "None" = top level; the
                                    // same list the Follow chooser uses.
                                    options: toolModel.boneFollowOptions
                                    index: toolModel.boneParentIndex
                                    Accessible.name: qsTr("Parent bone")
                                    onActivated: (index) => toolModel.boneParentIndex = index
                                }
                            }
                        }

                        // ---- duplicate the selected rest bone ------------------
                        Item {
                            id: duplicateSection
                            width: parent.width
                            visible: toolModel.boneDuplicateVisible
                            enabled: toolModel.boneEditingEnabled
                            height: visible ? 28 : 0
                            AeButton {
                                id: duplicateBoneButton
                                x: 12
                                width: parent.width - 28
                                height: 22
                                textFont: theme.fontBody
                                text: qsTr("Duplicate bone")
                                onClicked: toolModel.duplicateBone()
                                HoverHandler { id: duplicateHover }
                            }
                            AeToolTip {
                                ownerItem: duplicateBoneButton
                                shown: duplicateHover.hovered
                                text: qsTr("Copy this bone and its children under the same parent")
                            }
                        }

                        // ---- the cross-rig socket ----------------------------
                        // The selected bone drives the OBJECT TREE's selection:
                        // binds happen through the rig's cache, so a sibling prop
                        // follows the hand.
                        Item {
                            id: socketSection
                            width: parent.width
                            visible: toolModel.boneSocketVisible
                            enabled: toolModel.boneEditingEnabled
                            height: visible ? 28 : 0
                            AeButton {
                                id: socketButton
                                x: 12
                                width: parent.width - 28
                                height: 22
                                textFont: theme.fontBody
                                text: qsTr("Socket selection")
                                onClicked: toolModel.socketSelection()
                                HoverHandler { id: socketHover }
                            }
                            AeToolTip {
                                ownerItem: socketButton
                                shown: socketHover.hovered
                                text: qsTr("Bind the selected layers or folders to the selected bone; they follow it, even from outside the rig")
                            }
                        }

                        // ---- IK: precise target, chain length, two-click rule ----
                        // The two-click rule is HOVER HELP, not a line under the rows: a
                        // panel is not a manual, and the same sentence is the combo's
                        // description so a screen reader hears it too.
                        ToolRow {
                            visible: toolModel.boneIkTargetVisible
                            enabled: toolModel.boneEditingEnabled
                            label: qsTr("Target")
                            tip: root.ikTargetTip
                            AeComboBox {
                                Layout.fillWidth: true
                                Layout.preferredHeight: theme.toolFieldHeight
                                textFont: theme.fontBody
                                options: toolModel.boneIkTargetOptions
                                index: toolModel.boneIkTargetIndex
                                Accessible.name: qsTr("IK target")
                                Accessible.description: root.ikTargetTip
                                onActivated: (index) => toolModel.boneIkTargetIndex = index
                            }
                        }
                        ToolSliderRow {
                            visible: toolModel.boneIkVisible
                            label: qsTr("Chain")
                            tip: qsTr("1 turns the bone's own segment toward the target; N also bends the N-1 nearest ancestors")
                            from: toolModel.boneIkChainMin
                            to: toolModel.boneIkChainMax
                            step: 1
                            decimals: 0
                            value: toolModel.boneIkChain
                            onValueEdited: (value) => toolModel.boneIkChain = value
                        }

                        ToolRow {
                            visible: toolModel.boneIkPoleVisible
                            enabled: toolModel.boneEditingEnabled
                            height: visible ? implicitHeight : 0
                            label: qsTr("Pole target")
                            AeComboBox {
                                Layout.fillWidth: true
                                Layout.preferredHeight: theme.toolFieldHeight
                                textFont: theme.fontBody
                                options: toolModel.boneIkPoleOptions
                                index: toolModel.boneIkPoleIndex
                                Accessible.name: qsTr("IK pole target")
                                onActivated: (index) => toolModel.boneIkPoleIndex = index
                            }
                        }

                        // ---- paint weights: the authored field's state and actions ----
                        // A conventional stat row: the label on the dock's grid, the state beside
                        // it, and the count on a muted second line. The verbs are a real primary
                        // button plus the overflow menu; the explanations are tooltips, not
                        // paragraphs (a dock is not a manual).
                        Item {
                            id: weightsPanel
                            visible: toolModel.weightsStateVisible
                            width: parent.width
                            // A plain Item does not follow its implicitHeight, and the Column
                            // below decides the block's height.
                            height: weightsStateColumn.implicitHeight + 10
                            // The explanation is a tooltip for a pointer user and the
                            // group's description for a screen reader; it also says whether
                            // the numbers describe the selected layers or the whole rig.
                            Accessible.role: Accessible.Grouping
                            Accessible.name: qsTr("Weights")
                            Accessible.description: toolModel.weightsStateTip

                            Text {
                                id: weightsLabel
                                x: 12
                                anchors.top: parent.top
                                anchors.topMargin: 7
                                text: qsTr("Weights")
                                color: theme.text
                                font: theme.fontBody
                                Accessible.role: Accessible.StaticText
                                Accessible.name: text
                            }

                            Column {
                                id: weightsStateColumn
                                x: 90
                                width: parent.width - 90 - 16
                                anchors.top: parent.top
                                anchors.topMargin: 5
                                spacing: 1

                                Text {
                                    id: weightsStateValue
                                    width: parent.width
                                    text: toolModel.weightsStateText
                                    color: toolModel.weightsStateRole === "mixed"
                                         || toolModel.weightsStateRole === "outside" ? theme.warning
                                         : (toolModel.weightsStateRole === "baked"
                                            || toolModel.weightsStateRole === "envelope") ? theme.text
                                         : theme.textMuted
                                    font: theme.fontBody
                                    elide: Text.ElideRight
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                                Text {
                                    id: weightsMeshWarning
                                    width: parent.width
                                    visible: toolModel.weightsMeshWarningVisible
                                    text: qsTr("Mesh changed since bake")
                                    color: theme.warning
                                    font: theme.fontCaption
                                    wrapMode: Text.WordWrap
                                    lineHeight: theme.lineHeight
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                                Text {
                                    id: weightsErrorText
                                    width: parent.width
                                    visible: text !== ""
                                    text: toolModel.weightsError
                                    color: theme.warning
                                    font: theme.fontCaption
                                    wrapMode: Text.WordWrap
                                    lineHeight: theme.lineHeight
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                            }

                            HoverHandler { id: weightsHover }
                            AeToolTip {
                                ownerItem: weightsPanel
                                text: toolModel.weightsStateTip
                                shown: weightsHover.hovered && toolModel.weightsStateTip !== ""
                            }
                        }

                        // ONE primary verb and the maintenance verbs behind the ellipsis. The
                        // button is the inspector's action shape (height 22, full width) so the
                        // dock has one action look; a row of bare words was not a control.
                        RowLayout {
                            id: weightsActions
                            visible: toolModel.weightsActionsVisible
                            x: 12
                            width: parent.width - 28
                            height: 28
                            spacing: 6

                            AeButton {
                                id: weightsPrimary
                                Layout.fillWidth: true
                                height: 22
                                textFont: theme.fontBody
                                // Envelope/Mixed: Bake fills the live nodes. Baked: Rebake is the
                                // primary verb. Mixed also offers Rebake in the menu.
                                text: toolModel.weightsBakeVisible ? qsTr("Bake") : qsTr("Rebake")
                                enabled: toolModel.weightsBakeVisible ? toolModel.weightsBakeEnabled
                                                                     : toolModel.weightsRebakeEnabled
                                onClicked: toolModel.requestWeightsAction(toolModel.weightsBakeVisible ? 0 : 1)

                                property bool rowHovered: hovered
                                AeToolTip {
                                    ownerItem: weightsPrimary
                                    shown: weightsPrimary.rowHovered
                                    text: toolModel.weightsBakeVisible
                                          ? qsTr("Evaluate the selected bone's live envelope once, so the brush can paint it")
                                          : qsTr("Replace the selected bone's authored field with the current envelope (one undo step)")
                                }
                            }

                            ToolMenu {
                                // The maintenance verbs live here, not on a row of bare words.
                                // The menu is visible while the selected bone is baked OR the
                                // owner still carries authored data somewhere: the cleanup is
                                // owner-wide, so an Envelope bone must not hide it.
                                visible: toolModel.weightsRebakeVisible || toolModel.weightsPruneVisible
                                // The menu mirrors the actions that are NOT the primary verb: on
                                // Mixed the primary is Bake, so Rebake lives here; on Baked Rebake
                                // is the primary and only the maintenance verbs remain.
                                items: {
                                    let rows = [];
                                    if (toolModel.weightsRebakeVisible) {
                                        if (toolModel.weightsBakeVisible) {
                                            rows.push({ label: qsTr("Rebake All"), action: 1,
                                                        enabled: toolModel.weightsRebakeEnabled });
                                        }
                                        rows.push({ label: qsTr("Revert to Envelope"), action: 2,
                                                    enabled: toolModel.weightsRevertEnabled });
                                        rows.push({ label: qsTr("Clear Weights"), action: 3,
                                                    enabled: toolModel.weightsClearEnabled });
                                    }
                                    if (toolModel.weightsPruneVisible) {
                                        rows.push({ label: qsTr("Remove Unused Weights"), action: 4,
                                                    enabled: toolModel.weightsPruneEnabled });
                                    }
                                    return rows;
                                }
                                label: qsTr("More weight actions")
                                onTriggered: (action) => toolModel.requestWeightsAction(action)
                            }
                        }

                        // WHAT a stamp does to the value it covers. The brush's own Size and
                        // Hardness are below; the envelope brush's target Value sits with the
                        // brush rows, and the weight brush has three deposit rules.
                        ToolRow {
                            visible: toolModel.weightsStateVisible
                            label: qsTr("Paint")
                            AeComboBox {
                                Layout.fillWidth: true
                                Layout.preferredHeight: theme.toolFieldHeight
                                textFont: theme.fontBody
                                options: toolModel.weightModes
                                index: toolModel.weightPaintMode
                                // A stable name for a reader/probe: the combo's own name is the
                                // current VALUE ("Add"), which changes as the mode does.
                                Accessible.name: qsTr("Paint mode")
                                onActivated: (index) => toolModel.weightPaintMode = index
                            }
                        }

                        // ---- SR transform: the key-creation toggles -----------------
                        Text {
                            id: srtGroupStatusText
                            visible: toolModel.srtGroupMode && toolModel.srtCreateVisible
                            x: 12
                            width: parent ? parent.width - 28 : 0
                            height: visible ? 18 : 0
                            text: toolModel.srtGroupStatus
                            color: theme.textMuted
                            font: theme.fontCaption
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                        }
                        Repeater {
                            model: toolModel.srtChecks
                            delegate: Anie.ToggleRow {
                                id: srtCheckRow
                                required property var modelData
                                required property int index
                                visible: modelData.key === "centroid" ? toolModel.srtCentroidVisible
                                                                     : toolModel.srtCreateVisible
                                x: 12
                                width: parent ? parent.width - 28 : 0
                                tokens: tokensTable
                                boxOnRight: false
                                text: modelData.label
                                // A tip that copies the label is an echo, not an explanation.
                                description: modelData.tip !== modelData.label ? modelData.tip : ""
                                checked: toolModel.srtCheckValues[index]
                                onToggled: toolModel.setSrtCheck(index, checked)
                                AeToolTip {
                                    ownerItem: srtCheckRow
                                    text: srtCheckRow.description
                                    shown: srtCheckRow.hovered && srtCheckRow.description !== ""
                                }
                            }
                        }

                        // ---- pose: the drawing weight ------------------------------
                        ToolSliderRow {
                            visible: toolModel.weightVisible
                            label: toolModel.weightLabel
                            from: 0
                            to: toolModel.percentMax
                            step: 1
                            decimals: 0
                            suffix: "%"
                            value: toolModel.weight * 100
                            onValueEdited: (value) => toolModel.weight = value / 100
                        }

                        // ---- FFD Edit points ---------------------------------------
                        Item {
                            id: ffdEditPointsSection
                            width: parent.width
                            visible: toolModel.ffdEditPointsVisible
                            height: visible ? ffdEditPointsColumn.height + 4 : 0

                            Column {
                                id: ffdEditPointsColumn
                                width: parent.width
                                spacing: 0

                                Text {
                                    id: ffdTargetStatus
                                    visible: toolModel.ffdTargetText !== ""
                                    x: 12
                                    width: parent.width - 24
                                    text: toolModel.ffdTargetText
                                    color: theme.text
                                    font: theme.fontBody
                                    wrapMode: Text.WordWrap
                                    lineHeight: theme.lineHeight
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                                Text {
                                    id: ffdEmptyState
                                    visible: toolModel.ffdEmptyText !== ""
                                    x: 12
                                    width: parent.width - 24
                                    height: visible ? implicitHeight + 4 : 0
                                    text: toolModel.ffdEmptyText
                                    color: theme.textMuted
                                    font: theme.fontBody
                                    wrapMode: Text.WordWrap
                                    lineHeight: theme.lineHeight
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                                Text {
                                    id: ffdKeyStatus
                                    visible: toolModel.ffdKeyText !== ""
                                    x: 12
                                    width: parent.width - 24
                                    height: visible ? implicitHeight + 2 : 0
                                    text: toolModel.ffdKeyText
                                    color: theme.textMuted
                                    font: theme.fontCaption
                                    wrapMode: Text.WordWrap
                                    lineHeight: theme.lineHeight
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                    Accessible.description: toolModel.ffdKeyTip
                                    HoverHandler { id: ffdKeyStatusHover }
                                    AeToolTip {
                                        ownerItem: ffdKeyStatus
                                        text: toolModel.ffdKeyTip
                                        shown: ffdKeyStatusHover.hovered && toolModel.ffdKeyTip !== ""
                                    }
                                }
                                Text {
                                    id: ffdSelectionStatus
                                    visible: toolModel.ffdReady
                                    x: 12
                                    width: parent.width - 24
                                    height: visible ? implicitHeight + 4 : 0
                                    text: toolModel.ffdSelectionText
                                    color: toolModel.ffdSelectionCount === 0 ? theme.textMuted : theme.text
                                    font: toolModel.ffdSelectionCount === 0 ? theme.fontCaption : theme.fontBody
                                    wrapMode: Text.WordWrap
                                    lineHeight: theme.lineHeight
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                    Accessible.description: qsTr("Click a point to select it. Drag on empty canvas to select several.")
                                    HoverHandler { id: ffdSelectionStatusHover }
                                    AeToolTip {
                                        ownerItem: ffdSelectionStatus
                                        text: ffdSelectionStatus.Accessible.description
                                        shown: ffdSelectionStatusHover.hovered && toolModel.ffdSelectionCount === 0
                                    }
                                }
                                RowLayout {
                                    visible: toolModel.ffdReady
                                    height: visible ? 22 : 0
                                    x: 12
                                    width: parent.width - 28
                                    spacing: 12
                                    ToolTextAction {
                                        text: qsTr("Select all")
                                        enabled: toolModel.ffdReady
                                        onClicked: toolModel.requestFFDSelectAll()
                                    }
                                    ToolTextAction {
                                        text: qsTr("Clear")
                                        enabled: toolModel.ffdHasSelection
                                        onClicked: toolModel.requestFFDClearSelection()
                                    }
                                }
                                ToolRow {
                                    visible: toolModel.ffdReady
                                    height: visible ? implicitHeight : 0
                                    label: qsTr("Shape")
                                    AeComboBox {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: theme.toolFieldHeight
                                        textFont: theme.fontBody
                                        options: toolModel.ffdSelectionShapes
                                        index: toolModel.ffdSelectionShape
                                        Accessible.name: qsTr("Selection shape")
                                        onActivated: (index) => toolModel.ffdSelectionShape = index
                                    }
                                }
                                Anie.ToggleRow {
                                    id: ffdFalloffRow
                                    visible: toolModel.ffdReady
                                    height: visible ? implicitHeight : 0
                                    x: 12
                                    width: parent ? parent.width - 28 : 0
                                    tokens: tokensTable
                                    boxOnRight: false
                                    text: qsTr("Falloff")
                                    description: qsTr("Shape the surrounding area around moved points. Off moves only the selected points.")
                                    checked: toolModel.ffdFalloff
                                    onToggled: toolModel.ffdFalloff = checked
                                    AeToolTip {
                                        ownerItem: ffdFalloffRow
                                        text: ffdFalloffRow.description
                                        shown: ffdFalloffRow.hovered && ffdFalloffRow.description !== ""
                                    }
                                }
                                ToolSliderRow {
                                    visible: toolModel.ffdReady && toolModel.ffdFalloff
                                    height: visible ? implicitHeight : 0
                                    label: qsTr("Radius")
                                    suffix: qsTr("px")
                                    from: toolModel.ffdFalloffRadiusMin
                                    to: toolModel.ffdFalloffRadiusMax
                                    step: 1
                                    decimals: 0
                                    value: toolModel.ffdFalloffRadius
                                    onValueEdited: (value) => toolModel.ffdFalloffRadius = value
                                }
                                ToolSliderRow {
                                    visible: toolModel.ffdReady && toolModel.ffdFalloff
                                    height: visible ? implicitHeight : 0
                                    label: qsTr("Hardness")
                                    suffix: qsTr("%")
                                    from: 0
                                    to: toolModel.percentMax
                                    step: 1
                                    decimals: 0
                                    value: toolModel.ffdFalloffHardness * 100
                                    onValueEdited: (value) => toolModel.ffdFalloffHardness = value / 100
                                }
                                ToolSliderRow {
                                    visible: toolModel.ffdReady && toolModel.ffdSpacingVisible
                                    height: visible ? implicitHeight : 0
                                    gaugeVisible: false
                                    label: qsTr("Spacing")
                                    suffix: qsTr("px")
                                    tip: qsTr("Distance between control points. Smaller spacing gives sharper local control; larger spacing is easier to view and pick.")
                                    from: toolModel.ffdSpacingMin
                                    to: toolModel.ffdSpacingMax
                                    step: 1
                                    decimals: 0
                                    value: toolModel.ffdSpacing
                                    onValueEdited: (value) => toolModel.requestFFDSpacing(Math.round(value))
                                }
                                Text {
                                    id: ffdCustomMesh
                                    visible: toolModel.ffdReady && toolModel.ffdCustomMeshVisible
                                    x: 12
                                    width: parent.width - 24
                                    height: visible ? implicitHeight + 2 : 0
                                    text: toolModel.ffdCustomMeshText
                                    color: theme.textMuted
                                    font: theme.fontCaption
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: text
                                }
                                RowLayout {
                                    visible: toolModel.ffdReady
                                    height: visible ? 28 : 0
                                    x: 12
                                    width: parent.width - 28
                                    spacing: 6
                                    AeButton {
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Reset selected points")
                                        enabled: toolModel.ffdCanResetSelected
                                        onClicked: toolModel.requestFFDResetSelected()
                                    }
                                }
                                RowLayout {
                                    visible: toolModel.ffdReady
                                    height: visible ? 28 : 0
                                    x: 12
                                    width: parent.width - 28
                                    spacing: 6
                                    AeButton {
                                        Layout.fillWidth: true
                                        height: 22
                                        textFont: theme.fontBody
                                        text: qsTr("Reset deformation")
                                        enabled: toolModel.ffdCanResetDeformation
                                        onClicked: toolModel.requestFFDResetDeformation()
                                    }
                                }
                            }
                        }

                        // ---- FFD: the pencil's smoothing ---------------------------
                        ToolSliderRow {
                            visible: toolModel.blurVisible
                            label: toolModel.blurLabel
                            from: 0
                            to: toolModel.percentMax
                            step: 1
                            decimals: 0
                            suffix: "%"
                            value: toolModel.blur * 100
                            onValueEdited: (value) => toolModel.blur = value / 100
                        }

                        // ---- mask: WHICH field --------------------------------------
                        // ONE conventional Target row. The options are DERIVED from this node
                        // and frame, not a catalog: a lane the layer does not have, a disabled
                        // filter, a time-offset field no filter consumes, or a matte between
                        // keys is never offered. When nothing is paintable the explanation below
                        // replaces the Value/brush rows, so a stroke can never silently no-op.
                        ToolRow {
                            visible: toolModel.maskPickersVisible && toolModel.maskFields.length > 0
                            label: qsTr("Target")
                            AeComboBox {
                                objectName: "maskTargetCombo"
                                Layout.fillWidth: true
                                // Use the row's own 24px field height. In a Layout,
                                // `height` does not size the item: the combo kept its
                                // 28px dialog implicit height and stood 5px taller than
                                // the fields under it.
                                Layout.preferredHeight: theme.toolFieldHeight
                                textFont: theme.fontBody
                                options: toolModel.maskFields
                                index: toolModel.maskFieldIndex
                                Accessible.name: qsTr("Mask target")
                                onActivated: (index) => toolModel.setMaskField(index)
                            }
                        }
                        Text {
                            visible: toolModel.maskPickersVisible && !toolModel.maskPaintable
                            x: 12
                            width: parent.width - 28
                            text: toolModel.maskEmptyText
                            color: theme.textMuted
                            font: theme.fontBody
                            wrapMode: Text.WordWrap
                            lineHeight: theme.lineHeight
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                        }

                        // WHAT the brush paints toward. The eyedropper (Alt + click on the
                        // canvas) samples it, and the swap key flips it between the two ends -
                        // both in the row's tooltip, because a keyboard or mouse gesture spelled
                        // out on its own line is what made this panel busy.
                        ToolSliderRow {
                            visible: toolModel.maskPickersVisible && toolModel.maskPaintable
                            label: qsTr("Value")
                            tip: toolModel.maskValueHint
                            from: 0
                            to: toolModel.percentMax
                            step: 1
                            decimals: 0
                            suffix: "%"
                            value: toolModel.maskValue * 100
                            onValueEdited: (value) => toolModel.maskValue = value / 100
                        }

                        Item { width: 1; height: toolModel.brushVisible ? 2 : 0 }

                        ToolBrushSection {
                            visible: toolModel.brushVisible
                                && (!toolModel.maskPickersVisible || toolModel.maskPaintable)
                            // Shown and ENABLED on a live bone: the first stroke bakes the
                            // envelope (the behavior Blender and 3ds Max show), so the
                            // state panel explains what will happen rather than gating it.
                            enabled: toolModel.brushEnabled
                        }

                        // The influence modes' second readout: the envelope polygons show
                        // WHERE a bone reaches, this shows how strongly (and only the
                        // influence modes have a bone to read).
                        Anie.ToggleRow {
                            id: weightHeatmapRow
                            visible: toolModel.weightHeatmapVisible
                            x: 12
                            width: parent ? parent.width - 28 : 0
                            tokens: tokensTable
                            boxOnRight: false
                            text: qsTr("Show weights")
                            description: qsTr("Colour the layers this bone deforms by its influence weight")
                            checked: toolModel.weightHeatmap
                            onToggled: toolModel.weightHeatmap = checked
                            AeToolTip {
                                ownerItem: weightHeatmapRow
                                text: weightHeatmapRow.description
                                shown: weightHeatmapRow.hovered && weightHeatmapRow.description !== ""
                            }
                        }

                    }
                    }
                }
            }

            Item { width: 1; height: 12 }
        }
    }
}
