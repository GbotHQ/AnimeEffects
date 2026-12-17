// All qsTr() strings in this module live under one stable, module-scoped translation
// context (AnimeEffects.Dialogs) rather than the default filename context, so the
// entries are rename-safe and never collide with the C++ context of the shell class
// (gui::KeyBindingDialog). The .qm are embedded at :/i18n.
pragma Translator: "AnimeEffects.Dialogs"

import QtQuick
import QtQuick.Layouts
// For ScrollBar only (the list's attached bar, the export form's pattern): the
// controls in this form are the Ae* family; the bar is stock, styled below.
import QtQuick.Controls

// The key-bindings form, rendered as a full-bleed Qt Quick scene inside the
// KeyBindingDialog QDialog shell.
//
// THE SHAPE, top to bottom:
//
//   [Edit] [File] [Timeline] [View] [Tools] [Panels] [Preferences] [Help]  [ Reset keybinds ]
//   -------------------------------------------------------------------------
//   Undo                    [ Ctrl + Z ]     Also used by Timeline/Redo ...
//   Redo                    [ Ctrl + Shift + Z ]
//   ...                                                          (scrolls)
//   -------------------------------------------------------------------------
//   [ Cancel ]  [ Ok ]
//
// Everything it decides lives in the "keyBindingModel" context property
// (gui::KeyBindingEditorModel, which IS commandcore::BindingEditorModel plus the tab
// strip, the Shift-symbol fold and this application's stored two-key entries). Three
// rules the form states and this scene keeps:
//
//   * ONE LIST, TABS BY CATEGORY. There is a single ListView over the whole model and a
//     delegate whose height collapses to 0 when its category is not the current tab, so
//     the row index the field reports to the model IS the model row - no per-tab offset
//     arithmetic, and switching tabs is one string comparison per delegate. The tab
//     switches on the category ID, which is what a language switch cannot move.
//   * THE FIELD IS NOT A TEXT EDITOR. A chord field must CAPTURE every key, and a
//     TextInput would consume the characters, arrows and Backspace it is supposed to
//     record (AeTextField's own Keys filter deliberately forwards cursor keys to the
//     caret). So the field is a focusable Rectangle with its own Keys.onPressed and the
//     same raised/rounded/focus-border chrome as AeTextField - the design's visual
//     language, without the editor underneath it.
//   * THE ROW'S SECOND COLUMN IS ITS STATE, never an explanation. "Also used by X" is the
//     library's conflict sentence; a refused capture prints the same kind of sentence
//     while the capture is open. Both are facts about the binding, not help text.
//
// The model is addressed as `keyBindingModel`, NOT `model`: a ListView carries a
// `model` property of its own, and in THIS scene the delegate's `model.category` reading
// the tab's model is exactly the case the name is fixed for.
Item {
    id: root

    implicitWidth: 880
    // The scene HUGS its content: the top margin + the tab row + the gap + the tallest
    // category's rows + the footer. The shell reads this and sizes the window to it.
    // SizeRootObjectToView sets width/height but not implicitHeight, so this stays
    // readable; the ListView still scrolls for a shorter screen or a shorter tab.
    readonly property int rowHeight: 34
    implicitHeight: 16 + 28 + 12 + keyBindingModel.maxCategoryRows * rowHeight + 8 + 52

    // The tab the list shows, BY CATEGORY ID. The first category is the opening tab; the
    // binding keeps it live if the model's rows are ever re-seeded.
    property string currentCategory: keyBindingModel.categories.length > 0 ? keyBindingModel.categories[0] : ""

    // PUT THE KEYBOARD BACK AFTER AN EDIT. An accepted capture changes a binding, and
    // command-core's model answers a binding change by resetting itself (it re-reads the
    // joined chord text from the registry) - and a Qt Quick view destroys its delegates on
    // a model reset. Without this the field the user was typing in is gone after each key:
    // no focus ring, and Tab no longer walks the commands. The retry is because the view
    // rebuilds its items during its own layout pass, not inside the reset call, so the row
    // may not exist on the first attempt.
    property string pendingFocusId: ""
    function focusCommand(aId) {
        const row = keyBindingModel.rowForId(aId);
        if (row < 0)
            return true; // the command is gone: nothing to focus, stop retrying
        const item = list.itemAtIndex(row);
        if (!item)
            return false;
        if (!item.visible)
            return true; // another category's row: focus nothing rather than an unseen item
        item.chordField.forceActiveFocus();
        return true;
    }
    Timer {
        id: focusRetry
        // One millisecond, not zero: a zero-interval Timer was measured never to fire in
        // this scene (the retry loop simply never ran), and one millisecond is still the
        // next event-loop turn as far as the user is concerned.
        interval: 1
        repeat: true
        property int attempts: 0
        onTriggered: {
            attempts += 1;
            if (root.focusCommand(root.pendingFocusId) || attempts > 4) {
                root.pendingFocusId = "";
                attempts = 0;
                stop();
            }
        }
    }
    Connections {
        target: keyBindingModel
        function onCaptureFinished(accepted) {
            if (!accepted || keyBindingModel.lastCapturedId === "")
                return;
            root.pendingFocusId = keyBindingModel.lastCapturedId;
            focusRetry.attempts = 0;
            focusRetry.start();
        }
    }

    // Escape leaves the dialog - but NOT while a chord field is capturing, because there
    // Escape cancels the capture (the library's rule: it changes nothing and closes the
    // capture). A Shortcut is delivered before the key reaches the focused item, so it
    // has to stand down while the capture is open or the dialog would close instead.
    Shortcut {
        sequence: "Escape"
        enabled: !keyBindingModel.capturing
        onActivated: keyBindingModel.requestCancel()
    }

    Rectangle {
        id: shell
        anchors.fill: parent
        color: theme.base

        // A click on the shell's own margins (outside the list and the tab row) drops
        // focus from whatever chord field is being edited, which also cancels its capture
        // (the field reports both when it loses focus).
        MouseArea {
            anchors.fill: parent
            onPressed: {
                const fi = root.Window ? root.Window.activeFocusItem : null;
                if (fi)
                    fi.focus = false;
            }
        }

        // ============================================================== the tabs
        // The category selector. AeButton is the design's button, and "selected" is the
        // raised secondary fill against the ghost of the others - the tab is a choice
        // among peers, so neither is the surface's one primary (that is Ok, below).
        RowLayout {
            id: tabRow
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.topMargin: 16
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            spacing: 6

            Repeater {
                // The category IDs; the title is asked for by id, so a tab's words follow
                // the catalogue and its place in the row follows the catalogue's order.
                model: keyBindingModel.categories
                AeButton {
                    text: keyBindingModel.categoryTitle(modelData)
                    kind: root.currentCategory === modelData ? "secondary" : "ghost"
                    onClicked: root.currentCategory = modelData
                }
            }

            Item { Layout.fillWidth: true }

            AeButton {
                text: qsTr("Reset keybinds")
                kind: "ghost"
                iconName: "arrow-clockwise"
                // Asks, does not act: the confirmation is a QMessageBox the shell owns,
                // and the shell resets only on "Yes".
                onClicked: keyBindingModel.requestReset()
            }
        }

        // ============================================================== the rows
        ListView {
            id: list
            objectName: "keyBindingList"
            anchors.top: tabRow.bottom
            anchors.topMargin: 12
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: footer.top
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: keyBindingModel

            delegate: RowLayout {
                id: row
                // The row's chord field, readable from outside: focusing a row after the
                // model reset has to go through the view (there is no findChild in QML).
                // Assigned on completion, because a property BOUND to a child is
                // initialised before that child exists and would stay null.
                property Item chordField: null
                Component.onCompleted: chordField = keyField
                width: list.width
                // A row of another category takes no space AND is not drawn. The height
                // alone is not enough: a zero-height RowLayout still paints its children
                // (they overflow their parent), so every other category's labels and
                // fields would be drawn on top of the visible tab's rows. `visible` is
                // what removes them from the paint; the height keeps them out of the
                // layout, and `index` still IS the model row the capture verbs take.
                visible: model.category === root.currentCategory
                height: visible ? root.rowHeight : 0
                spacing: 8

                // The command's own title, the same words its menu row and its palette row
                // use. It is the row's identity, so it is real text in the accessibility
                // tree (the export form's fixed 104px label lane is for short field
                // labels; a command title runs to ~34 characters).
                Text {
                    id: rowTitle
                    Layout.preferredWidth: 220
                    Layout.alignment: Qt.AlignVCenter
                    text: model.title
                    color: theme.text
                    font: theme.fontBody
                    elide: Text.ElideRight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }

                Rectangle {
                    id: keyField
                    objectName: "keyBindingField"
                    // Readable by a probe (the accessibility name is an ATTACHED property
                    // and is not a plain property a test can read back).
                    property string accessibleName: model.title
                    // The capture this field owns: the library keeps ONE open capture, and
                    // it is this row's while captureRow says so.
                    readonly property bool capturing: keyBindingModel.capturing && keyBindingModel.captureRow === index

                    Layout.preferredWidth: 200
                    Layout.preferredHeight: 28
                    Layout.alignment: Qt.AlignVCenter
                    radius: 4
                    color: capturing ? theme.recessed
                         : fieldHover.hovered ? theme.raisedHover : theme.raised
                    border.width: 1
                    border.color: capturing ? theme.focus
                                : fieldHover.hovered ? theme.hover : theme.raised

                    // A focusable field the keyboard can Tab to, and one a screen reader
                    // can address by the command it edits.
                    activeFocusOnTab: true
                    Accessible.role: Accessible.EditableText
                    Accessible.name: keyField.accessibleName
                    Accessible.description: model.chordText !== "" ? model.chordText : qsTr("Not set")
                    Accessible.onPressAction: keyField.forceActiveFocus()

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 9
                        anchors.rightMargin: 9
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        // The chord as the model holds it: the library's chord text, or -
                        // for a stored two-key entry, which has no chord - the binding the
                        // application fires. Empty means this command has no key.
                        text: model.chordText !== "" ? model.chordText : qsTr("Not set")
                        color: model.chordText !== "" ? theme.text : theme.textMutedDim
                        font: theme.fontBody
                    }

                    HoverHandler { id: fieldHover; enabled: keyField.enabled; cursorShape: Qt.IBeamCursor }
                    TapHandler { onTapped: keyField.forceActiveFocus() }

                    // THE CAPTURE. Every key is taken from the (absent) editor and handed
                    // to the model, which owns the whole rule: a chord replaces, Delete or
                    // Backspace with no modifier clears, Escape cancels, an auto-repeat is
                    // ignored, a chord another command holds is refused with a sentence and
                    // the capture stays open. Nothing here decides what a key means, and
                    // Escape is consumed like the rest - the Shortcut above stands down
                    // while the capture is open, so this handler is what receives it.
                    Keys.onPressed: (event) => {
                        if (!keyField.capturing)
                            keyBindingModel.startCapture(index);
                        keyBindingModel.captureKeyEvent(event.key, event.modifiers, event.isAutoRepeat);
                        event.accepted = true;
                    }
                    // Taking focus starts the capture and leaving it ends the capture
                    // without a change, so a key pressed after the user has moved elsewhere
                    // cannot land on a row they have left.
                    onActiveFocusChanged: {
                        if (activeFocus)
                            keyBindingModel.startCapture(index);
                        else if (keyField.capturing)
                            keyBindingModel.cancelCapture();
                    }
                }

                // The row's state, in its second column: the chord is also held by another
                // command, or the key just pressed was refused. Both sentences come from
                // the model, so this form and Sunder's cannot word them differently.
                Text {
                    id: rowState
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    readonly property string refusal: keyField.capturing ? keyBindingModel.captureError : ""
                    visible: refusal !== "" || model.conflict !== ""
                    text: refusal !== "" ? refusal : model.conflict
                    color: theme.danger
                    font: theme.fontBody
                    elide: Text.ElideRight
                    // Meaning-bearing text (the command that owns the same chord, or why
                    // the key was refused) exists in the tree rather than only in pixels.
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
            }

            // The scroll bar is the export form's own pattern: attached to the ListView so
            // position, size and the press/drag/paging come from its visibleArea instead of
            // arithmetic, parented OUTSIDE the clip (the shell) so the clip cannot cut it,
            // and shown only when the content overflows the tab's rows.
            ScrollBar.vertical: AeScrollBar {
                id: vbar
                parent: shell
                anchors.right: list.right
                anchors.top: list.top
                anchors.bottom: list.bottom
                orientation: Qt.Vertical
                width: 12
            }
        }

        // ============================================================== FOOTER
        // Pinned to the shell (NOT the list), so the action row does not scroll with the
        // form. Cancel is the secondary action, Ok is the ONE primary here; Ok mirrors the
        // edited rows into the table and persists, Cancel discards.
        Rectangle {
            id: footer
            objectName: "formFooter"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 52
            color: theme.base
            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: theme.hairline
            }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                Item { Layout.fillWidth: true }
                AeButton {
                    text: qsTr("Cancel")
                    kind: "secondary"
                    onClicked: keyBindingModel.requestCancel()
                }
                AeButton {
                    text: qsTr("Ok")
                    kind: "primary"
                    onClicked: keyBindingModel.requestAccept()
                }
            }
        }
    }
}
