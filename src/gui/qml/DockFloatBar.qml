pragma Translator: "AnimeEffects.Dialogs"

import QtQuick

// The floating panel's title row. The window itself is a plain frameless QWidget
// (gui/DockFloatWindow); this scene carries the title, the move gesture and the
// two actions that leave the floating state.
Item {
    id: root

    Rectangle {
        anchors.fill: parent
        color: theme.base
    }
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: theme.hairline
    }

    // The title is also the window's move handle. startSystemMove is a
    // compositor request, shown only here where a press is known to be a
    // window drag and not a panel gesture.
    MouseArea {
        id: dragArea
        anchors.left: parent.left
        anchors.right: actions.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        cursorShape: Qt.ArrowCursor
        onPressed: floatWindow.startMove()
        onDoubleClicked: floatWindow.dockBack()
    }

    Text {
        anchors.left: parent.left
        anchors.leftMargin: 10
        anchors.right: actions.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: floatWindow.title
        color: theme.text
        font: theme.fontLabel
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
        Accessible.role: Accessible.StaticText
        Accessible.name: floatWindow.title
    }

    Row {
        id: actions
        anchors.right: parent.right
        anchors.rightMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        Item {
            id: dockButton
            width: 34
            height: 22

            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Dock %1").arg(floatWindow.title)
            Accessible.onPressAction: floatWindow.dockBack()
            activeFocusOnTab: true

            Rectangle {
                anchors.fill: parent
                radius: 3
                color: dockMouse.containsMouse ? theme.raisedHover : "transparent"
            }
            Text {
                anchors.centerIn: parent
                text: qsTr("Dock")
                color: dockMouse.containsMouse ? theme.text : theme.textMuted
                font: theme.fontCaption
            }
            MouseArea {
                id: dockMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: floatWindow.dockBack()
            }
        }

        Item {
            id: closeButton
            width: 22
            height: 22

            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Close %1").arg(floatWindow.title)
            Accessible.onPressAction: floatWindow.closePanel()
            activeFocusOnTab: true

            Rectangle {
                anchors.fill: parent
                radius: 3
                color: closeMouse.containsMouse ? theme.raisedHover : "transparent"
            }
            Image {
                anchors.centerIn: parent
                width: 12
                height: 12
                source: theme.closeIcon
                sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
                sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
                smooth: true
                opacity: closeMouse.containsMouse ? 1.0 : 0.7
            }
            MouseArea {
                id: closeMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: floatWindow.closePanel()
            }
        }
    }
}
