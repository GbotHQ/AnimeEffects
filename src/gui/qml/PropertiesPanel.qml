pragma Translator: "AnimeEffects.Properties"

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Anie.UI as Anie

// The Properties dock, now a Qt Quick scene. The scene owns layout and ink; every
// document decision lives in gui::InspectorViewModel, which is the same
// KeyAccessor/TimeLineUtil path the widget inspector used.
Rectangle {
    id: root

    AeTokens { id: tokensTable }

    color: theme.base

    // THE MESH SPACING PREVIEW. Hover arms the overlay after the same delay as
    // the field's tooltip; a scrub or a text edit shows it immediately. It hides
    // immediately when none of hover/edit/scrub holds: this is a live view of the
    // control, not a message, so it must not inherit the tooltip's 10 s timeout.
    property bool meshPreviewArmed: false
    function refreshMeshPreview() {
        const field = meshSpacingField;
        const active = inspector.image.visible && field.enabled
                    && (field.editing || field.scrubbing
                        || (root.meshPreviewArmed && field.hovered));
        inspector.setMeshPreviewActive(active);
    }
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
            topPadding: 5
            spacing: 0
            visible: inspector.hasTarget

            // Multi-selection summary. The fields stay live below; this states
            // how many selected nodes the values describe.
            Rectangle {
                objectName: "inspectorSelectionSummary"
                visible: inspector.targetCount > 1
                width: parent.width
                height: visible ? 24 : 0
                color: "transparent"
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 36
                    anchors.verticalCenter: parent.verticalCenter
                    text: inspector.selectionSummary
                    color: theme.textMuted
                    font: theme.fontCaption
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
            }

            // ---- constants -------------------------------------------------
            InspectorRow {
                visible: inspector.blendVisible
                label: inspector.blendLabel
                keyState: ""
                scopeNote: inspector.blendScopeNote
                enabled: !inspector.playbackActive
                AeComboBox {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 23
                    options: inspector.blendOptions
                    index: inspector.blendIndex
                    mixed: inspector.blendMixed
                    textFont: theme.fontBody
                                enabled: inspector.blendEnabled
                    onActivated: (index) => inspector.setBlendIndex(index)
                }
            }
            InspectorRow {
                visible: inspector.clippedVisible
                label: inspector.clippedLabel
                keyState: ""
                scopeNote: inspector.clippedScopeNote
                enabled: !inspector.playbackActive
                Anie.CheckBox {
                    tokens: tokensTable
                    Layout.fillWidth: true
                    Layout.preferredHeight: 23
                    tristate: true
                    checkState: inspector.clippedMixed ? Qt.PartiallyChecked
                              : (inspector.clipped ? Qt.Checked : Qt.Unchecked)
                                enabled: inspector.clippedEnabled
                    accessibleName: inspector.clippedLabel
                    description: inspector.clippedMixed ? qsTr("Multiple values (mixed)") : ""
                    onToggled: (checked) => inspector.setClipped(
                        inspector.clippedMixed ? true : !inspector.clipped
                    )
                }
            }
            Item { width: 1; height: inspector.blendVisible || inspector.clippedVisible ? 4 : 0 }

            // ---- transform -------------------------------------------------
            InspectorRow {
                visible: inspector.move.visible
                enabled: inspector.move.enabled
                label: inspector.move.label
                keyState: inspector.move.keyState
                keyColor: inspector.move.keyColor
                keyEnabled: inspector.move.keyEnabled
                keyStateDetails: inspector.move.keyStateCountsText
                scopeNote: inspector.move.scopeNote
                onToggleKey: inspector.move.toggleKey()
                InspectorNumberField {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 84
                    row: inspector.move
                    channel: 0
                    value: inspector.move.x
                    mixed: inspector.move.xMixed
                    from: inspector.translateMin
                    to: inspector.translateMax
                    step: 1
                    label: qsTr("Position X")
                    prefix: "X"
                    onValueEdited: (value) => inspector.move.setX(value)
                }
                InspectorNumberField {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 84
                    row: inspector.move
                    channel: 1
                    value: inspector.move.y
                    mixed: inspector.move.yMixed
                    from: inspector.translateMin
                    to: inspector.translateMax
                    step: 1
                    label: qsTr("Position Y")
                    prefix: "Y"
                    onValueEdited: (value) => inspector.move.setY(value)
                }
            }
            InspectorRow {
                visible: inspector.move.visible
                enabled: inspector.move.enabled
                label: inspector.centroidLabel
                keyState: ""
                InspectorNumberField {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 84
                    row: inspector.move
                    channel: 2
                    value: inspector.move.centroidX
                    mixed: inspector.move.centroidXMixed
                    from: inspector.translateMin
                    to: inspector.translateMax
                    step: 1
                    label: inspector.centroidLabel + " X"
                    prefix: "X"
                    onValueEdited: (value) => inspector.move.setCentroidX(value)
                }
                InspectorNumberField {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 84
                    row: inspector.move
                    channel: 3
                    value: inspector.move.centroidY
                    mixed: inspector.move.centroidYMixed
                    from: inspector.translateMin
                    to: inspector.translateMax
                    step: 1
                    label: inspector.centroidLabel + " Y"
                    prefix: "Y"
                    onValueEdited: (value) => inspector.move.setCentroidY(value)
                }
            }
            InspectorRow {
                visible: inspector.move.visible
                enabled: inspector.move.enabled
                label: inspector.pathLabel
                keyState: ""
                Anie.CheckBox {
                    tokens: tokensTable
                    id: smoothPath
                    Layout.fillWidth: true
                    Layout.preferredHeight: 23
                    text: inspector.smoothLabel
                    tristate: true
                    checkState: inspector.move.smoothMixed ? Qt.PartiallyChecked
                              : (inspector.move.smooth ? Qt.Checked : Qt.Unchecked)
                    // The hover text is the box's description too: the same words reach a
                    // screen reader, which never hovers.
                    description: inspector.move.smoothMixed
                                 ? qsTr("Multiple values (mixed). ") + inspector.smoothTooltip
                                 : inspector.smoothTooltip
                    onToggled: (checked) => inspector.move.setSmooth(
                        inspector.move.smoothMixed ? true : !inspector.move.smooth
                    )
                    AeToolTip {
                        ownerItem: smoothPath
                        text: inspector.smoothTooltip
                        shown: smoothPath.hovered
                    }
                }
            }
            Item { width: 1; height: inspector.move.visible ? 4 : 0 }

            InspectorRow {
                visible: inspector.rotate.visible
                enabled: inspector.rotate.enabled
                label: inspector.rotate.label
                keyState: inspector.rotate.keyState
                keyColor: inspector.rotate.keyColor
                keyEnabled: inspector.rotate.keyEnabled
                keyStateDetails: inspector.rotate.keyStateCountsText
                scopeNote: inspector.rotate.scopeNote
                onToggleKey: inspector.rotate.toggleKey()
                InspectorNumberField {
                    Layout.fillWidth: true
                    row: inspector.rotate
                    channel: 0
                    value: inspector.rotate.angle
                    mixed: inspector.rotate.angleMixed
                    from: inspector.rotateMin
                    to: inspector.rotateMax
                    step: 1
                    label: inspector.rotate.label
                    prefixIcon: "angle"
                    suffix: "°"
                    onValueEdited: (value) => inspector.rotate.setAngle(value)
                }
            }
            Item { width: 1; height: inspector.rotate.visible ? 4 : 0 }
            InspectorRow {
                visible: inspector.scale.visible
                enabled: inspector.scale.enabled
                label: inspector.scale.label
                keyState: inspector.scale.keyState
                keyColor: inspector.scale.keyColor
                keyEnabled: inspector.scale.keyEnabled
                keyStateDetails: inspector.scale.keyStateCountsText
                scopeNote: inspector.scale.scopeNote
                onToggleKey: inspector.scale.toggleKey()
                InspectorNumberField {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 84
                    row: inspector.scale
                    channel: 0
                    value: inspector.scale.scaleX
                    mixed: inspector.scale.scaleXMixed
                    from: inspector.scaleMin
                    to: inspector.scaleMax
                    step: 0.1
                    label: qsTr("Scale X")
                    prefixIcon: "arrows-horizontal"
                    onValueEdited: (value) => inspector.scale.setScaleX(value)
                }
                InspectorNumberField {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 84
                    row: inspector.scale
                    channel: 1
                    value: inspector.scale.scaleY
                    mixed: inspector.scale.scaleYMixed
                    from: inspector.scaleMin
                    to: inspector.scaleMax
                    step: 0.1
                    label: qsTr("Scale Y")
                    prefixIcon: "arrows-vertical"
                    onValueEdited: (value) => inspector.scale.setScaleY(value)
                }
            }
            Item { width: 1; height: inspector.scale.visible ? 4 : 0 }
            InspectorRow {
                visible: inspector.shear.visible
                enabled: inspector.shear.enabled
                label: inspector.shear.label
                keyState: inspector.shear.keyState
                keyColor: inspector.shear.keyColor
                keyEnabled: inspector.shear.keyEnabled
                keyStateDetails: inspector.shear.keyStateCountsText
                scopeNote: inspector.shear.scopeNote
                onToggleKey: inspector.shear.toggleKey()
                InspectorNumberField {
                    id: shearField
                    Layout.fillWidth: true
                    row: inspector.shear
                    channel: 0
                    value: inspector.shear.shear
                    mixed: inspector.shear.shearMixed
                    from: inspector.shearMin
                    to: inspector.shearMax
                    step: 0.1
                    decimals: 3
                    label: qsTr("Shear")
                    prefix: "k"
                    description: inspector.shearTooltip
                    AeToolTip {
                        ownerItem: shearField
                        text: inspector.shearTooltip
                        shown: shearField.hovered
                    }
                    onValueEdited: (value) => inspector.shear.setShear(value)
                }
            }
            Item { width: 1; height: inspector.shear.visible ? 4 : 0 }
            InspectorRow {
                visible: inspector.depth.visible
                enabled: inspector.depth.enabled
                label: inspector.depth.label
                keyState: inspector.depth.keyState
                keyColor: inspector.depth.keyColor
                keyEnabled: inspector.depth.keyEnabled
                keyStateDetails: inspector.depth.keyStateCountsText
                scopeNote: inspector.depth.scopeNote
                onToggleKey: inspector.depth.toggleKey()
                InspectorNumberField {
                    Layout.fillWidth: true
                    row: inspector.depth
                    channel: 0
                    value: inspector.depth.depth
                    mixed: inspector.depth.depthMixed
                    from: inspector.translateMin
                    to: inspector.translateMax
                    step: 1
                    label: inspector.depth.label
                    prefixIcon: "stack"
                    onValueEdited: (value) => inspector.depth.setDepth(value)
                }
            }
            Item { width: 1; height: inspector.depth.visible ? 4 : 0 }
            InspectorRow {
                visible: inspector.opacity.visible
                enabled: inspector.opacity.enabled
                label: inspector.opacity.label
                keyState: inspector.opacity.keyState
                keyColor: inspector.opacity.keyColor
                keyEnabled: inspector.opacity.keyEnabled
                keyStateDetails: inspector.opacity.keyStateCountsText
                scopeNote: inspector.opacity.scopeNote
                onToggleKey: inspector.opacity.toggleKey()
                InspectorNumberField {
                    Layout.fillWidth: true
                    row: inspector.opacity
                    channel: 0
                    value: inspector.opacity.opacity
                    mixed: inspector.opacity.opacityMixed
                    from: 0
                    to: 1
                    step: 0.05
                    decimals: 3
                    label: inspector.opacity.label
                    prefixIcon: "circle-half"
                    onValueEdited: (value) => inspector.opacity.setOpacity(value)
                }
            }
            Item { width: 1; height: inspector.opacity.visible ? 4 : 0 }

            // ---- image -----------------------------------------------------
            InspectorRow {
                visible: inspector.image.visible
                enabled: inspector.image.enabled
                label: inspector.image.label
                keyState: inspector.image.keyState
                keyColor: inspector.image.keyColor
                keyEnabled: inspector.image.keyEnabled
                keyStateDetails: inspector.image.keyStateCountsText
                scopeNote: inspector.image.scopeNote
                onToggleKey: inspector.image.toggleKey()
                InspectorAssetField {
                    Layout.fillWidth: true
                    name: inspector.image.assetName
                    mixed: inspector.image.assetNameMixed
                    onClicked: inspector.browseImageAsset()
                }
            }
            InspectorRow {
                visible: inspector.image.visible
                enabled: inspector.image.enabled
                label: inspector.centerLabel
                keyState: ""
                // Live like everything above it: the offset's two stores (the
                // ImageKey payload and its property channels) move together in
                // one command (KeyAccessor::previewImageOffset).
                InspectorNumberField {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 84
                    mixed: inspector.image.centerXMixed
                    value: inspector.image.centerX
                    from: inspector.translateMin
                    to: inspector.translateMax
                    step: 1
                    label: qsTr("Image center X")
                    prefix: "X"
                    row: inspector.image
                    channel: 0
                    onValueEdited: (value) => inspector.image.setCenterX(value)
                }
                InspectorNumberField {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 84
                    mixed: inspector.image.centerYMixed
                    value: inspector.image.centerY
                    from: inspector.translateMin
                    to: inspector.translateMax
                    step: 1
                    label: qsTr("Image center Y")
                    prefix: "Y"
                    row: inspector.image
                    channel: 1
                    onValueEdited: (value) => inspector.image.setCenterY(value)
                }
            }
            InspectorRow {
                visible: inspector.image.visible
                enabled: inspector.image.enabled
                label: inspector.meshCellLabel
                keyState: ""
                // The ONE field in this panel that is NOT live, and the reason
                // is its WRITE rather than its frame: one step REBUILDS the
                // image's grid mesh (and the influence field over it). MEASURED
                // 2026-12-08, Debug: 150 ms for cell 8 and 670 ms for cell 2 on
                // a 1024^2 image (19,296 -> 304,505 vertices) - 40 frames of a
                // 16.7 ms budget, so a scrub cannot preview it. The field commits
                // once on release; the mesh overlay above is its live view.
                // Every other numeric field (a filter's included) previews while
                // the drag moves; those measurements are on
                // FilterRowModel::previewValue's declaration.
                InspectorNumberField {
                    id: meshSpacingField
                    Layout.fillWidth: true
                    mixed: inspector.image.cellSizeMixed
                    value: inspector.image.cellSize
                    from: inspector.imageCellMin
                    to: inspector.imageCellMax
                    step: 1
                    decimals: 0
                    label: inspector.meshCellLabel
                    prefixIcon: "grid-four"
                    description: inspector.meshCellTooltip
                    AeToolTip {
                        ownerItem: meshSpacingField
                        text: inspector.meshCellTooltip
                        shown: meshSpacingField.hovered
                    }
                    onValueEdited: (value) => inspector.image.setCellSize(Math.round(value))
                }
            }
            Item { width: 1; height: inspector.image.visible ? 4 : 0 }

            // ---- structural / optional ------------------------------------
            InspectorRow {
                visible: inspector.pose.visible
                enabled: inspector.pose.enabled
                label: inspector.pose.label
                keyState: inspector.pose.keyState
                keyColor: inspector.pose.keyColor
                keyEnabled: inspector.pose.keyEnabled
                keyStateDetails: inspector.pose.keyStateCountsText
                scopeNote: inspector.pose.scopeNote
                onToggleKey: inspector.pose.toggleKey()
            }
            Item { width: 1; height: inspector.pose.visible ? 4 : 0 }
            InspectorRow {
                visible: inspector.ffd.visible
                enabled: inspector.ffd.enabled
                label: inspector.ffd.label
                keyState: inspector.ffd.keyState
                keyColor: inspector.ffd.keyColor
                keyEnabled: inspector.ffd.keyEnabled
                keyStateDetails: inspector.ffd.keyStateCountsText
                scopeNote: inspector.ffd.scopeNote
                onToggleKey: inspector.ffd.toggleKey()
            }
            Item { width: 1; height: inspector.ffd.visible ? 4 : 0 }

            // ---- effects --------------------------------------------------
            InspectorFilterStack {
                id: filterStack
                visible: inspector.hasTarget
                enabled: !inspector.playbackActive
                width: parent.width
            }

            InspectorMaskCard {
                id: maskCard
                visible: inspector.hasTarget
                enabled: !inspector.playbackActive
                width: parent.width
            }

            Item { width: 1; height: 12 }
        }
    }

    Timer {
        id: meshPreviewTimer
        interval: theme.toolTipDelay
        repeat: false
        onTriggered: {
            root.meshPreviewArmed = true;
            root.refreshMeshPreview();
        }
    }
    Connections {
        target: meshSpacingField
        function onHoveredChanged() {
            if (meshSpacingField.hovered) {
                if (meshSpacingField.editing || meshSpacingField.scrubbing) {
                    root.meshPreviewArmed = true;
                    root.refreshMeshPreview();
                } else {
                    meshPreviewTimer.restart();
                }
            } else {
                meshPreviewTimer.stop();
                root.meshPreviewArmed = false;
                root.refreshMeshPreview();
            }
        }
        function onScrubbingChanged() {
            if (meshSpacingField.scrubbing) {
                root.meshPreviewArmed = true;
                meshPreviewTimer.stop();
            }
            root.refreshMeshPreview();
        }
        function onEditingChanged() {
            if (meshSpacingField.editing) {
                root.meshPreviewArmed = true;
                meshPreviewTimer.stop();
            }
            root.refreshMeshPreview();
        }
    }
    Connections {
        // A target change is the inspector's `changed`; the field itself can stay
        // alive across nodes, so the preview must follow the row's visibility.
        target: inspector
        function onChanged() {
            if (!inspector.image.visible) {
                meshPreviewTimer.stop();
                root.meshPreviewArmed = false;
            }
            root.refreshMeshPreview();
        }
    }
    Component.onDestruction: inspector.setMeshPreviewActive(false)

}
