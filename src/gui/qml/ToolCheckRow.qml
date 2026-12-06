pragma Translator: "AnimeEffects.Tools"

import QtQuick
import QtQuick.Controls

// A dock-wide toggle row: the application's check box (AeCheckBox) with its words, at
// the dock's own face, spanning the FULL width rather than starting in the field
// column.
//
// Full width is the decision, not an oversight: a toggle has no separate label - the box
// and its words are one control - and the label column is 76px, which "Always key
// Rotation" does not fit. The deleted widget panel stacked its toggles
// the same way, and the one that DID overflow ("Adjust centroid position", ~130px) is the
// reason the row is measured against the whole width instead of the field column.
Item {
    id: root

    property string text: ""
    property string tip: ""
    property bool value: false
    signal toggled(bool checked)

    // The same 28px row as ToolRow/ToolSliderRow; the box keeps its own 22px
    // control height and centres in it.
    implicitHeight: 28
    width: parent ? parent.width : 0

    AeCheckBox {
        id: box
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.right: parent.right
        anchors.rightMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        height: 22
        text: root.text
        textFont: theme.fontBody
        checked: root.value
        // The row's hover text is also the box's description: a pointer user reads it
        // on hover, and a screen reader lands on the box, so it must hear the same
        // words. `tip === text` is the restating case and is dropped (a label is not
        // an explanation).
        description: root.tip !== root.text ? root.tip : ""
        onToggled: root.toggled(checked)
        // the tooltip is the CHECK BOX's, which spans the row, so hovering anywhere along
        // it explains the toggle (the widget put the tooltip on the box alone, which left
        // a wide dead strip beside it)
        AeToolTip {
            ownerItem: box
            text: root.tip
            shown: box.hovered && root.tip !== ""
        }
    }
}
