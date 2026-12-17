pragma Translator: "AnimeEffects.Dialogs"

import QtQuick

// One resizable seam. The 12px band is the grab area and the 1px line is the
// ink; both come from the model, which also holds the baseline sizes a drag
// starts from. The seam is a QML drag: DockSashItem::beginDrag/dragTo/endDrag
// are the only writes, so the model and the scene cannot disagree about which
// pane owns the pixels.
Item {
    id: root

    property var sashItem: null

    x: sashItem ? sashItem.x : 0
    y: sashItem ? sashItem.y : 0
    width: sashItem ? sashItem.width : 0
    height: sashItem ? sashItem.height : 0
    visible: sashItem !== null && width > 0 && height > 0

    Accessible.ignored: true

    Rectangle {
        id: line
        x: sashItem ? sashItem.lineX - sashItem.x : 0
        y: sashItem ? sashItem.lineY - sashItem.y : 0
        width: sashItem ? Math.max(1, sashItem.lineWidth) : 1
        height: sashItem ? Math.max(1, sashItem.lineHeight) : 1
        color: mouse.pressed ? theme.hover : (mouse.containsMouse ? theme.hairlineHover
                                                                  : theme.hairline)
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        cursorShape: root.sashItem && root.sashItem.vertical ? Qt.SplitHCursor
                                                             : Qt.SplitVCursor

        function position() {
            const p = mapToItem(null, mouse.x, mouse.y);
            return root.sashItem && root.sashItem.vertical ? Math.round(p.x)
                                                           : Math.round(p.y);
        }

        onPressed: if (root.sashItem) root.sashItem.beginDrag(position())
        onPositionChanged: if (pressed && root.sashItem) root.sashItem.dragTo(position())
        onReleased: if (root.sashItem) root.sashItem.endDrag()
        onCanceled: if (root.sashItem) root.sashItem.endDrag()
    }
}
