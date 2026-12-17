pragma Translator: "AnimeEffects.Dialogs"

import QtQuick

// The dock's QML layer: every tab strip, every seam and the whole drag gesture.
//
// This scene is NOT the panels. The native panel surfaces live in DockHost,
// below this widget; the widget's mask is exactly the chrome rectangles below
// (plus the ghost/preview while a drag is in flight), so the scene is drawn
// only where no panel needs the pixels. That is why there is no full-window
// background here: the canvas is transparent, and a QQuickWidget's clear color
// supplies the base under the strips.
Item {
    id: root

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Panel layout")
    Accessible.ignored: true

    // ESC cancels a tab drag, exactly as it cancels Qt's own drag. The
    // shortcut lives on the scene's window, so it works while the tab's mouse
    // grab is in flight and no item has focus.
    Shortcut {
        sequence: "Escape"
        enabled: dockLayout.dragActive
        onActivated: dockLayout.cancelDrag()
    }

    Repeater {
        model: dockLayout.groups
        delegate: DockGroup {
            required property var modelData
            dockGroupItem: modelData
            z: 1
        }
    }

    Repeater {
        model: dockLayout.sashes
        delegate: DockSash {
            required property var modelData
            sashItem: modelData
            z: 5
        }
    }

    // The drop preview: the exact rectangle the release would give the panel.
    // It is exposed by the host's mask, so it paints over the native panel
    // surfaces even though this scene sits below them otherwise.
    Rectangle {
        id: preview
        objectName: "dockDropPreview"
        visible: dockLayout.dragActive && dockLayout.dropValid
                 && dockLayout.dropKind !== 3 // outside: the ghost says "Float"
        x: dockLayout.dropX
        y: dockLayout.dropY
        width: dockLayout.dropWidth
        height: dockLayout.dropHeight
        color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.20)
        border.width: 2
        border.color: theme.accent
        radius: 2
        z: 20
        Accessible.ignored: true
    }

    // The tab being carried, as a pill under the pointer. Its geometry is
    // mirrored in DockHost::updateChromeMask (the mask must include it or it
    // would not paint over a panel).
    Rectangle {
        id: ghost
        objectName: "dockDragGhost"
        visible: dockLayout.dragActive
        x: Math.min(dockLayout.dragX + 10, root.width - width - 2)
        y: Math.min(dockLayout.dragY + 10, root.height - height - 2)
        width: 170
        height: 28
        radius: 4
        color: theme.floaterBody
        border.width: 1
        border.color: dockLayout.dropKind === 3 ? theme.accent : theme.floaterEdge
        opacity: 0.94
        z: 30
        Accessible.ignored: true

        Text {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            verticalAlignment: Text.AlignVCenter
            text: dockLayout.dragTitle
            color: theme.text
            font: theme.fontLabel
            elide: Text.ElideRight
        }
        Text {
            anchors.right: parent.right
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            visible: dockLayout.dropKind === 3
            text: qsTr("Float")
            color: theme.textMuted
            font: theme.fontCaption
        }
    }
}
