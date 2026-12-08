pragma Translator: "AnimeEffects.Tools"

import QtQuick
import QtQuick.Layouts
import Anie.UI as Anie

// ONE grid for every row in the Tools dock:
//
//   label 12..88 | content 90..width-16
//
// The same shape as the inspector's InspectorRow, at the tools dock's narrower width
// and without a key gutter (nothing here is a document channel). Keeping one grid is
// what lets a slider, a checkbox, a combo and a number field line up down the whole
// panel - the widget version laid each row out with its own arithmetic and the panels
// drifted from each other.
Item {
    id: root

    property string label: ""
    default property alias content: fields.data

    // The row's hover text, on the label. A field that needs a sentence "beside it"
    // gets it here: hover help costs the layout nothing, where the muted line under
    // the row made the dock busy (the same rule ToolSliderRow's `tip` follows). A
    // sentence in the CHROME is the defect this replaces - see tests/tooltip_copy.cpp.
    property string tip: ""

    // One 28px row with a 24px field: two pixels of breathing room above and below.
    implicitHeight: theme.toolFieldHeight + 4
    width: parent ? parent.width : 0

    AeTokens { id: tokensTable }

    Anie.Label {
        id: labelText
        x: 12
        width: 76
        anchors.verticalCenter: parent.verticalCenter
        tokens: tokensTable
        role: "body"
        tone: "primary"
        text: root.label
        elide: Text.ElideRight
        Accessible.name: root.label
        // Hover help a screen reader cannot reach is half a sentence: the label is
        // the node a reader lands on, so the tip rides its description.
        Accessible.description: root.tip
        HoverHandler { id: labelHover }
        AeToolTip {
            ownerItem: labelText
            text: root.tip
            shown: labelHover.hovered && root.tip !== ""
        }
    }

    RowLayout {
        id: fields
        anchors.left: parent.left
        anchors.leftMargin: 90
        anchors.right: parent.right
        anchors.rightMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        height: theme.toolFieldHeight
        spacing: 6
    }
}
