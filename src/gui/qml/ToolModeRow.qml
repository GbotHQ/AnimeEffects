pragma Translator: "AnimeEffects.Tools"

import QtQuick

// The tool's MODE row: one icon button per mode, the current one filled.
//
// ONE ROW at the dock's width. The bone editor has EIGHT modes again (the IK
// constraint joined the seven), so the buttons are 24px: 8*24 + 7*2 = 206 inside
// the 212px content. The old four-column grid made room for an eighth by leaving
// an empty cell; this keeps the single row instead. A Flow wraps only if the dock
// is made narrower. The order groups the modes: four rig modes, Adjust envelope,
// Envelope brush, Paint weights, IK constraint. The heading's trailing text names
// the highlighted mode.
Item {
    id: root

    // [{label, icon}] from gui::ToolViewModel
    property var modes: []
    property int current: -1
    signal chosen(int index)

    implicitHeight: flow.implicitHeight + 4
    width: parent ? parent.width : 0

    Flow {
        id: flow
        x: 12
        y: 2
        width: parent.width - 24
        spacing: 2
        Repeater {
            model: root.modes
            delegate: ToolIconButton {
                // One row of eight: the row is 212px of content and the default
                // 26px button would wrap the eighth to a second line alone.
                width: 24
                height: 24
                iconName: modelData.icon
                label: modelData.label
                // A mode whose gesture the label cannot name (the envelope brush's
                // right-click target) carries it as hover help; the rest keep the label.
                tipText: modelData.tip !== undefined ? modelData.tip : ""
                checkable: true
                checked: index === root.current
                onClicked: root.chosen(index)
            }
        }
    }
}
