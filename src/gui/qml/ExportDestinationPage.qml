// The destination page: the search field and the list, as the first page of the
// one-window exporter.
//
// The model (gui::DestinationListModel) owns every decision - grouping, the
// "Most used" block, the fuzzy search, what may be selected, what may be opened.
// This scene owns the ink and the pointer, and forwards the two keys the search
// field must not keep: Up/Down (and PageUp/PageDown) move the list's selection,
// Return is the answer. Escape cancels.
//
// The custom-format row at the bottom is the escape hatch, always present. It is
// part of the model's row list, not a second control this file draws: the list
// must scroll it into view like any other row, and the keyboard must step onto
// it.
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls

Item {
    id: page

    // "Continue" (or a double click / Enter on an answer) and "Cancel".
    signal continueRequested()
    signal cancelled()

    function selectRow(index) {
        destinations.select(index)
        list.positionViewAtIndex(index, ListView.Contain)
    }
    function activateRow(index) {
        destinations.select(index)
        destinations.activate(index)
    }

    // The search field is the page's keyboard. It forwards navigation to the list
    // rather than keeping it: a typed query is how this list is used, and the keys
    // that move a list must work while the caret is in the field.
    AeTextField {
        id: search
        objectName: "destinationSearch"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 28
        leadingIcon: "magnifying-glass"
        clearButton: true
        text: destinations.query
        placeholderText: destinations.searchPlaceholder
        accessibleName: destinations.searchAccessibleName
        onEdited: (text) => destinations.setQuery(text)
        Connections {
            target: destinations
            function onQueryChanged() {
                if (search.text !== destinations.query) search.text = destinations.query
            }
        }
        Keys.onPressed: (event) => {
            if (event.key === Qt.Key_Down) {
                destinations.step(1)
                list.positionViewAtIndex(destinations.currentRow, ListView.Contain)
                event.accepted = true
            } else if (event.key === Qt.Key_Up) {
                destinations.step(-1)
                list.positionViewAtIndex(destinations.currentRow, ListView.Contain)
                event.accepted = true
            } else if (event.key === Qt.Key_PageDown) {
                destinations.step(8)
                list.positionViewAtIndex(destinations.currentRow, ListView.Contain)
                event.accepted = true
            } else if (event.key === Qt.Key_PageUp) {
                destinations.step(-8)
                list.positionViewAtIndex(destinations.currentRow, ListView.Contain)
                event.accepted = true
            } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                destinations.activateCurrent()
                event.accepted = true
            } else if (event.key === Qt.Key_Escape) {
                page.cancelled()
                event.accepted = true
            }
        }
    }

    ListView {
        id: list
        objectName: "destinationList"
        anchors.left: parent.left
        // The trailing gutter keeps the artifact label off the scroll bar's
        // lane: the list and the bar had the same right edge, so "WEBM"/"MKV"
        // ended where the pill begins (the reported "bar on top of the rows").
        anchors.right: parent.right
        anchors.rightMargin: destinationBar.width + 8
        anchors.top: search.bottom
        anchors.topMargin: 10
        anchors.bottom: parent.bottom
        clip: true
        model: destinations
        boundsBehavior: Flickable.StopAtBounds
        spacing: 0

        // The bar is declared as the PAGE's child (see the object below) and attached
        // here: created inside the view it would be anchored before it is a sibling,
        // which Qt reports as "cannot anchor to an item that isn't a parent or
        // sibling", and a bar parented to a Flickable is stacked into its content and
        // clipped by it.
        ScrollBar.vertical: destinationBar

        delegate: Item {
            id: row
            required property int index
            required property string label
            required property string iconName
            required property bool isSection
            required property bool isSeparator
            required property bool isCaption
            required property bool isCustom
            required property bool expanded
            required property bool onScreen
            required property int childCount
            required property int level
            required property bool selected
            required property string tooltip
            required property string note
            required property string detail

            width: list.width
            // A row that is not on screen collapses to zero height; the model keeps
            // it in the list so row indices stay stable (and a query never rebuilds
            // the list under a delegate).
            height: onScreen ? (isSeparator ? 9 : (isCaption ? 28 : theme.listRowHeight)) : 0
            visible: onScreen

            readonly property bool isAnswer: !isSection && !isSeparator && !isCaption

            Rectangle {
                anchors.fill: parent
                // The same SELECTION as the object tree: a 6% accent wash and a
                // 2px accent rail, not the 40% brand fill. The fill belongs to
                // text selection and the playhead; a list row that used it read
                // as a button. (TreeRow.rowBackground is the reference.)
                color: row.selected && row.isAnswer
                       ? Qt.rgba(theme.base.r * 0.94 + theme.accentBright.r * 0.06,
                                 theme.base.g * 0.94 + theme.accentBright.g * 0.06,
                                 theme.base.b * 0.94 + theme.accentBright.b * 0.06)
                       : (mouse.containsMouse && row.isAnswer
                              // Hover is one step quieter than selection, the same
                              // 4% text tint the object tree uses; a raised-card
                              // fill made hover read louder than the selected row.
                              ? Qt.rgba(theme.base.r * 0.96 + theme.text.r * 0.04,
                                        theme.base.g * 0.96 + theme.text.g * 0.04,
                                        theme.base.b * 0.96 + theme.text.b * 0.04)
                              : "transparent")
            }
            Rectangle {
                width: 2
                height: parent.height
                color: theme.accentBright
                visible: row.selected && row.isAnswer
            }

            // A rule between blocks: one hairline, inset, with no pointer of its own.
            Rectangle {
                visible: row.isSeparator
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: theme.hairline
            }

            // A chapter heading ("Most used", "All destinations").
            Text {
                visible: row.isCaption
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 4
                text: row.label.toUpperCase()
                color: theme.textMuted
                font: theme.fontOverline
                // A heading is still a thing the accessibility tree should state:
                // without a name of its own the delegate's item is reported with the
                // text but no accessible state, and a probe (or a screen reader)
                // cannot tell it is on screen.
                Accessible.role: Accessible.StaticText
                Accessible.name: row.label
            }

            // A platform's own row: a caret and the platform's name. A section is
            // not an answer; clicking it opens or closes its children.
            Item {
                visible: row.isSection
                anchors.fill: parent
                Image {
                    id: caret
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 2
                    width: 12
                    height: 12
                    rotation: row.expanded ? 90 : 0
                    smooth: true
                    source: theme.iconUrl("caret-right")
                    sourceSize.width: 24
                    sourceSize.height: 24
                }
                Image {
                    id: sectionIcon
                    anchors.left: caret.right
                    anchors.leftMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    width: 18
                    height: 18
                    visible: row.iconName !== ""
                    source: row.iconName === "" ? "" : theme.iconUrl(row.iconName)
                    sourceSize.width: 36
                    sourceSize.height: 36
                    smooth: true
                    fillMode: Image.PreserveAspectFit
                }
                Text {
                    anchors.left: sectionIcon.visible ? sectionIcon.right : caret.right
                    anchors.leftMargin: 8
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: row.label
                    color: theme.text
                    font: theme.fontHeading
                    elide: Text.ElideRight
                }
                Accessible.role: Accessible.ListItem
                Accessible.name: row.label
                Accessible.selectable: false
                Accessible.onPressAction: page.selectRow(row.index)
                MouseArea {
                    id: sectionMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        destinations.select(row.index)
                        destinations.toggleSection(row.index)
                    }
                }
            }

            // A destination, and the custom-format row (same shape; the custom row
            // carries no brand icon and is the last thing in the list).
            Item {
                visible: row.isAnswer
                anchors.fill: parent
                anchors.leftMargin: 8 + row.level * 20
                anchors.rightMargin: 4
                Image {
                    id: rowIcon
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    width: 18
                    height: 18
                    visible: row.iconName !== ""
                    source: row.iconName === "" ? "" : theme.iconUrl(row.iconName)
                    sourceSize.width: 36
                    sourceSize.height: 36
                    smooth: true
                    fillMode: Image.PreserveAspectFit
                }
                // The artifact, at the row's trailing edge: the one fact that
                // separates "Video" from "Animated image" from "Image sequence"
                // before the row is chosen. Quiet metadata, not a second label.
                Text {
                    id: rowDetail
                    anchors.right: parent.right
                    anchors.rightMargin: 2
                    anchors.verticalCenter: parent.verticalCenter
                    visible: row.detail !== ""
                    text: row.detail
                    color: theme.textMutedDim
                    font: theme.fontCaption
                    elide: Text.ElideRight
                }
                Text {
                    anchors.left: rowIcon.visible ? rowIcon.right : parent.left
                    anchors.leftMargin: rowIcon.visible ? 8 : 0
                    anchors.right: rowDetail.visible ? rowDetail.left : parent.right
                    anchors.rightMargin: rowDetail.visible ? 8 : 0
                    anchors.verticalCenter: parent.verticalCenter
                    text: row.label
                    color: row.isCustom ? theme.accent : theme.text
                    font: row.isCustom ? theme.fontHeading : theme.fontBody
                    elide: Text.ElideRight
                }
                Accessible.role: Accessible.ListItem
                Accessible.name: row.label
                // The preset's own explanation is part of what it IS (Adobe's
                // preset Comments): a screen reader hears it with the row, while
                // the visible tooltip stays the short title + id.
                Accessible.description: {
                    const parts = [row.tooltip]
                    if (row.detail !== "") parts.push(row.detail)
                    if (row.note !== "") parts.push(row.note)
                    return parts.join("\n")
                }
                Accessible.selectable: true
                Accessible.selected: row.selected
                Accessible.onPressAction: page.activateRow(row.index)
                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.selectRow(row.index)
                    onDoubleClicked: page.activateRow(row.index)
                }
            }

            // A tooltip for the row's kind of handover / its id. Only over an
            // answer; a heading has nothing to explain.
            AeToolTip {
                ownerItem: row.isAnswer ? mouse : null
                text: row.tooltip
            }
        }

        // The current row is always on screen, whether it moved by a key, a query
        // or a remembered destination.
        Connections {
            target: destinations
            function onCurrentRowChanged() {
                if (destinations.currentRow >= 0)
                    list.positionViewAtIndex(destinations.currentRow, ListView.Contain)
            }
        }
    }


    AeScrollBar {
        id: destinationBar
        objectName: "exportDestinationBar"
        parent: page
        anchors.right: page.right
        anchors.top: list.top
        anchors.bottom: list.bottom
        orientation: Qt.Vertical
        width: 12
    }

    // The page asks for its field only while it IS the visible page: every page of
    // the window is constructed at once, so a Component.onCompleted focus would let
    // the hidden settings page steal the caret from this one and a typed query
    // would land in the hidden name field.
    function claimFocus() {
        if (visible) search.forceActiveFocus()
    }
    Component.onCompleted: claimFocus()
    onVisibleChanged: claimFocus()
}
