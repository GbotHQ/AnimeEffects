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
        toolModel.srtCreateVisible, toolModel.srtCentroidVisible,
        toolModel.srtGroupMode,
        toolModel.weightsStateVisible, toolModel.weightsActionsVisible,
        toolModel.weightsBakeVisible, toolModel.weightsRebakeVisible,
        toolModel.onionSkinVisible, toolModel.onionSkin,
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
