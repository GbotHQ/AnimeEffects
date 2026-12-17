pragma Translator: "AnimeEffects.Dialogs"

import QtQuick
import QtQuick.Controls

// One dock tab. The model owns what a tab means; this item owns the ink, the
// close affordance and the drag gesture. A press that moves more than a few
// pixels starts DockLayout's tab drag; a press that does not is an activation.
Item {
    id: root

    property var panel: null
    property var dockGroup: null

    readonly property bool active: panel ? panel.active : false
    property bool hovered: false

    function updateHover() {
        // Ids resolve before their objects exist during construction and
        // teardown; undefined must read as "not hovered", not as a bool write.
        root.hovered = (mouse && mouse.containsMouse === true)
                || (closeArea && closeArea.containsMouse === true);
    }

    height: parent ? parent.height : 32
    implicitWidth: Math.min(210, label.implicitWidth + (panel && panel.closable ? 48 : 26))
    width: implicitWidth

    Accessible.role: Accessible.PageTab
    Accessible.name: panel ? panel.title : ""
    Accessible.selected: active
    Accessible.description: panel && panel.floating ? qsTr("Floating")
                                                    : (panel && panel.collapsed ? qsTr("Hidden") : "")
    Accessible.onPressAction: if (panel) dockLayout.activate(panel.id)
    activeFocusOnTab: panel !== null && panel.closable
    focus: false

    Keys.onLeftPressed: if (dockGroup) { dockLayout.activateNext(dockGroup.id, -1); event.accepted = true }
    Keys.onRightPressed: if (dockGroup) { dockLayout.activateNext(dockGroup.id, 1); event.accepted = true }
    Keys.onReturnPressed: if (panel) { dockLayout.focusPanel(panel.id); event.accepted = true }
    Keys.onEnterPressed: if (panel) { dockLayout.focusPanel(panel.id); event.accepted = true }
    Keys.onSpacePressed: if (panel) { dockLayout.focusPanel(panel.id); event.accepted = true }
    Keys.onDeletePressed: if (panel && panel.closable) {
        dockLayout.closePanel(panel.id);
        event.accepted = true;
    }
    Keys.onMenuPressed: if (panel) { menu.popup(); event.accepted = true }

    // The tab is the drag handle; the content under it is not.
    property point pressScene: Qt.point(0, 0)
    property bool dragging: false
    property bool suppressClick: false

    function scenePoint(x, y) {
        return mapToItem(null, x, y);
    }

    function reportGeometry() {
        if (!panel || typeof dockLayout === "undefined" || dockLayout === null)
            return;
        const p = scenePoint(0, 0);
        dockLayout.setTabGeometry(panel.id, Math.round(p.x), Math.round(width));
    }

    Component.onCompleted: Qt.callLater(reportGeometry)
    onXChanged: Qt.callLater(reportGeometry)
    onWidthChanged: Qt.callLater(reportGeometry)

    Rectangle {
        id: background
        anchors.fill: parent
        radius: 0
        color: root.active ? theme.base
                           : (mouse.containsMouse ? Qt.rgba(theme.accentBright.r,
                                                            theme.accentBright.g,
                                                            theme.accentBright.b, 0x1A / 255)
                                                  : "transparent")
    }

    // The active tab's rule is the boundary between the tab and the panel it
    // names (the widget dock's selected-tab border-bottom).
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: root.active ? 1 : 0
        color: theme.focus
    }

    Rectangle {
        anchors.fill: parent
        visible: root.activeFocus
        color: "transparent"
        border.width: 1
        border.color: theme.focus
        radius: 2
    }

    Text {
        id: label
        anchors.left: parent.left
        anchors.leftMargin: 10
        anchors.right: closeArea.visible ? closeArea.left : parent.right
        anchors.rightMargin: closeArea.visible ? 2 : 8
        anchors.verticalCenter: parent.verticalCenter
        text: root.panel ? root.panel.title : ""
        color: root.active ? theme.text : (mouse.containsMouse ? theme.text : theme.textMuted)
        font: root.active ? theme.fontLabel : theme.fontBody
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }

    // Close is shown for the active or hovered tab, so a strip of three tabs is
    // not three crosses; the action is always present in the context menu and
    // on Delete while the tab has focus, which is what a keyboard user needs.
    Item {
        id: closeArea
        objectName: "dockTabClose"
        // ABOVE the tab's own drag/activate area. That area fills the whole tab and
        // is declared LATER in this file, so by default it is on top of the cross:
        // a press on the cross was read as a press on the tab (activate, or start a
        // drag) and the panel never closed. Measured 2026-12-01 on the real app - the
        // cross was visible and clicking it just re-activated the panel; the
        // accessibility action (which bypasses scene stacking) was the only route
        // that closed it. dock_host_scene now clicks the cross itself.
        z: 2
        visible: root.panel !== null && root.panel.closable && (root.active || root.hovered)
        width: visible ? 20 : 0
        height: 20
        anchors.right: parent.right
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter

        Accessible.role: Accessible.Button
        Accessible.name: root.panel ? qsTr("Close %1").arg(root.panel.title) : ""
        Accessible.onPressAction: if (root.panel) dockLayout.closePanel(root.panel.id)
        activeFocusOnTab: false

        Image {
            anchors.centerIn: parent
            width: 12
            height: 12
            source: theme.closeIcon
            sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
            sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
            smooth: true
            opacity: closeArea.containsMouse ? 1.0 : 0.65
        }
        MouseArea {
            id: closeAreaMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onContainsMouseChanged: root.updateHover()
            onClicked: if (root.panel) dockLayout.closePanel(root.panel.id)
        }
    }

    MouseArea {
        id: mouse
        objectName: "dockTabDragArea"
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.PointingHandCursor
        onContainsMouseChanged: root.updateHover()

        onPressed: (mouseEvent) => {
            if (mouseEvent.button === Qt.RightButton) {
                if (root.panel)
                    menu.popup();
                return;
            }
            root.pressScene = root.scenePoint(mouseEvent.x, mouseEvent.y);
            root.dragging = false;
            root.suppressClick = false;
        }
        onPositionChanged: (mouseEvent) => {
            if (!pressed || (mouseEvent.buttons & Qt.LeftButton) === 0)
                return;
            const p = root.scenePoint(mouseEvent.x, mouseEvent.y);
            if (!root.dragging) {
                if (Math.abs(p.x - root.pressScene.x) + Math.abs(p.y - root.pressScene.y) < 8)
                    return;
                root.dragging = true;
                dockLayout.beginDrag(root.panel.id, Math.round(p.x), Math.round(p.y));
            } else {
                dockLayout.updateDrag(Math.round(p.x), Math.round(p.y));
            }
        }
        onReleased: (mouseEvent) => {
            if (!root.dragging)
                return;
            const p = root.scenePoint(mouseEvent.x, mouseEvent.y);
            root.dragging = false;
            root.suppressClick = true;
            dockLayout.endDrag(Math.round(p.x), Math.round(p.y));
            Qt.callLater(() => { root.suppressClick = false; });
        }
        onCanceled: {
            if (root.dragging) {
                root.dragging = false;
                dockLayout.cancelDrag();
            }
        }
        onClicked: (mouseEvent) => {
            if (mouseEvent.button !== Qt.LeftButton || root.suppressClick)
                return;
            if (root.panel)
                dockLayout.activate(root.panel.id);
        }
        onDoubleClicked: (mouseEvent) => {
            if (mouseEvent.button !== Qt.LeftButton || !root.panel)
                return;
            root.suppressClick = true;
            Qt.callLater(() => { root.suppressClick = false; });
            if (root.panel.floating)
                dockLayout.dockPanel(root.panel.id);
            else
                dockLayout.floatPanel(root.panel.id);
        }
    }

    Menu {
        id: menu
        width: 168
        modal: false
        // THE MENU MUST BE ITS OWN WINDOW. This scene is the dock chrome, a
        // QQuickWidget whose WIDGET MASK is only the tab strips and seams (see
        // DockHost::updateChromeMask): an in-scene popup is painted into the same
        // FBO and clipped away outside that mask, so it is invisible AND cannot
        // take a click - measured 2026-12-01, right-clicking a tab put "Float
        // panel"/"Close panel" in the accessibility tree at (1104,76) while the
        // screen showed nothing and a click at that point reached the Properties
        // panel underneath. Popup.Window is the documented type for a customized
        // menu whose host cannot show it; the header scene is the same shape of
        // host and sets it for the same reason (see HeaderMenu.qml).
        popupType: Popup.Window
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        background: Rectangle {
            implicitWidth: 168
            color: theme.floaterBody
            border.width: 1
            border.color: theme.floaterEdge
            // Square, unlike the header's 8px popup: this popup window has no
            // platform shaping (HeaderBar::configurePopupWindow is the header's),
            // and a rounded corner here would be transparent pixels over the
            // desktop - black on X11 without a compositor.
            radius: 0
        }

        MenuItem {
            id: floatItem
            text: root.panel && root.panel.floating ? qsTr("Dock panel") : qsTr("Float panel")
            enabled: root.panel !== null && root.panel.closable
            height: 26
            contentItem: Text {
                text: floatItem.text
                color: floatItem.enabled ? theme.text : theme.textDisabled
                font: theme.fontBody
                leftPadding: 10
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            background: Rectangle {
                color: floatItem.highlighted ? theme.raisedHover : "transparent"
            }
            onTriggered: if (root.panel) {
                if (root.panel.floating)
                    dockLayout.dockPanel(root.panel.id);
                else
                    dockLayout.floatPanel(root.panel.id);
            }
        }
        MenuItem {
            id: closeItem
            text: qsTr("Close panel")
            enabled: root.panel !== null && root.panel.closable
            height: 26
            contentItem: Text {
                text: closeItem.text
                color: closeItem.enabled ? theme.text : theme.textDisabled
                font: theme.fontBody
                leftPadding: 10
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: closeItem.highlighted ? theme.raisedHover : "transparent"
            }
            onTriggered: if (root.panel && root.panel.closable) dockLayout.closePanel(root.panel.id)
        }
    }
}
