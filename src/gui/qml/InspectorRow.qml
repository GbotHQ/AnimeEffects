pragma Translator: "AnimeEffects.Properties"

import QtQuick
import QtQuick.Layouts
import Anie.UI as Anie

// ONE geometry for every property row, keyable or not:
//   gutter 13..33 | label 36..108 | field column 124..right-16
// The empty gutter is deliberate on Constant rows: it is what keeps their
// labels and fields on the same grid as Position and Opacity. The Filters
// header uses the same 20px prefix slot from x=13, so its text starts at 36.
Item {
    id: root

    property string label: ""
    property string keyState: ""
    property color keyColor: "transparent"
    property string keyLabel: label
    property string keyStateDetails: ""
    property string scopeNote: ""
    property bool keyEnabled: true
    signal toggleKey()

    default property alias content: fields.data

    implicitHeight: 27
    height: 27
    width: parent ? parent.width : 0
    Accessible.ignored: !root.visible

    Item {
        id: gutter
        x: 13
        width: 20
        height: 27
        InspectorKeyDot {
            anchors.centerIn: parent
            visible: root.keyState !== ""
            enabled: root.keyEnabled
            state: root.keyState
            ink: root.keyColor
            label: root.keyLabel
            stateDetails: root.keyStateDetails
            onClicked: root.toggleKey()
        }
    }

    AeTokens { id: tokensTable }

    Anie.Label {
        objectName: "inspectorRowLabel"
        x: 36
        width: 72
        anchors.verticalCenter: parent.verticalCenter
        tokens: tokensTable
        role: "body"
        tone: "primary"
        text: root.label
        elide: Text.ElideRight
        Accessible.name: root.label
        Accessible.description: root.scopeNote !== "" ? root.scopeNote : ""
    }

    Text {
        objectName: "inspectorRowScopeNote"
        visible: root.scopeNote !== "" && root.visible
        x: 36
        y: 15
        width: 84
        height: 11
        text: root.scopeNote
        color: theme.textMuted
        font: theme.fontCaption
        elide: Text.ElideRight
        Accessible.role: Accessible.StaticText
        Accessible.name: root.scopeNote
    }

    RowLayout {
        id: fields
        anchors.left: parent.left
        anchors.leftMargin: 124
        anchors.right: parent.right
        anchors.rightMargin: 16
        height: 23
        anchors.verticalCenter: parent.verticalCenter
        spacing: 6
    }
}
