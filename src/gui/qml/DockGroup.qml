pragma Translator: "AnimeEffects.Dialogs"

import QtQuick

// One dock group's title row. The group's rectangle comes from the model; only
// the 32px strip is painted (the content below is the native panel surface,
// which is not part of this scene at all).
Item {
    id: root

    property var dockGroupItem: null

    x: dockGroupItem ? dockGroupItem.x : 0
    y: dockGroupItem ? dockGroupItem.y : 0
    width: dockGroupItem ? dockGroupItem.width : 0
    height: dockGroupItem ? dockGroupItem.height : 0
    visible: dockGroupItem !== null && dockGroupItem.chrome && dockGroupItem.visible
             && width > 0 && height > 0

    Accessible.role: Accessible.Pane
    Accessible.name: dockGroupItem && dockGroupItem.activeId !== ""
                     ? dockGroupItem.activeId : ""
    Accessible.ignored: true

    Rectangle {
        id: strip
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: dockGroupItem ? Math.min(dockGroupItem.tabStripHeight, root.height) : 0
        color: theme.base
    }

    // The seam between the strip and the panel it names.
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: strip.bottom
        height: 1
        color: theme.hairline
    }

    Flickable {
        id: flick
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: strip.height
        clip: true
        contentWidth: row.width
        contentHeight: height
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentWidth > width
        // A tab strip scrolls sideways only when it really overflows; the
        // wheel over it reaches the fleet of tab buttons, not a scroll pane.
        flickableDirection: Flickable.HorizontalFlick

        Row {
            id: row
            height: flick.height

            Repeater {
                // The canvas is a group with no chrome and no tab: do not even
                // create a hidden tab object for it (an invisible QML item still
                // answers QAccessible).
                model: root.dockGroupItem && root.dockGroupItem.chrome
                       ? root.dockGroupItem.panels : []
                delegate: DockTab {
                    required property var modelData
                    panel: modelData
                    dockGroup: root.dockGroupItem
                }
            }
        }
    }
}
