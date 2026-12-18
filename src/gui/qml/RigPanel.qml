pragma Translator: "AnimeEffects.Tools"

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Anie.UI as Anie

// The Rig dock: rest-rig identity, outliner and constraints live here so the
// Tools dock stays about the active tool's gesture. Every property and request
// is the shared ToolViewModel; the host is gui::RigWidget.
Rectangle {
    id: root
    AeTokens { id: tokensTable }
    color: theme.base

    readonly property string ikTargetTip:
        qsTr("Choose an IK target, or click the bone to drive and then its target. Right-click a bone to clear its IK.")

    property string panelKey: [
        toolModel.tool, toolModel.boneListVisible,
        toolModel.rigVariantsVisible, toolModel.rigVariantEditing,
        toolModel.posePresetsVisible, toolModel.poseBoneFieldsVisible,
        toolModel.poseIkWeightVisible, toolModel.rigHealthVisible,
        toolModel.rigIssues.length, toolModel.legacyRigVisible,
        toolModel.boneRestVisible, toolModel.boneEnvelopeVisible,
        toolModel.boneLimitVisible, toolModel.boneFollowVisible,
        toolModel.boneParentVisible, toolModel.boneDuplicateVisible,
        toolModel.boneSocketVisible, toolModel.boneIkVisible,
        toolModel.boneIkTargetVisible, toolModel.boneIkPoleVisible,
        toolModel.hasHiddenBones, toolModel.hasLockedBones,
        toolModel.canHideUnselected
    ].join("|")
    onPanelKeyChanged: reloadPanel()
    function reloadPanel() {
        if (!rigLoader.active)
            return;
        rigLoader.active = false;
        Qt.callLater(function() { rigLoader.active = toolModel.boneListVisible; });
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical: AeScrollBar { width: 12 }
        contentWidth: width

        Column {
            width: scroll.width
            topPadding: 6
            spacing: 0

            Text {
                visible: !toolModel.boneListVisible
                x: 12
                width: parent.width - 24
                height: visible ? 44 : 0
                text: qsTr("Select the Bone or Pose tool, and a rigged layer, to edit its rig.")
                color: theme.textMuted
                font: theme.fontCaption
                wrapMode: Text.WordWrap
                lineHeight: theme.lineHeight
            }

            Loader {
                id: rigLoader
                width: parent.width
                height: active && item ? item.implicitHeight : 0.001
                active: toolModel.boneListVisible
                sourceComponent: Component {
                    Column {
                        width: rigLoader.width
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
                                Keys.onUpPressed: (event) => {
                                    moveCurrent(-1)
                                    event.accepted = true
                                }
                                Keys.onDownPressed: (event) => {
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
                                Keys.onReturnPressed: (event) => {
                                    activateCurrent(Boolean(event.modifiers & Qt.ShiftModifier),
                                                    Boolean(event.modifiers & Qt.ControlModifier))
                                    event.accepted = true
                                }
                                Keys.onSpacePressed: (event) => {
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
                    }
                }
            }
        }
    }
}
