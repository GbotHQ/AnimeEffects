import QtQuick
import QtQuick.Controls

// A checkable menu command (the Panels toggles).
//
// Deliberately NOT a checkable QML Action. A checkable Action flips its own
// `checked` on trigger and assignment destroys any binding to the application's
// state; the header would then have two answers to "is this dock showing", and the
// one in the menu would go stale as soon as a dock was closed by its own header or a
// drag. The command is the only authority, so this Action stays a plain command and
// exposes the state as two ordinary properties; HeaderMenuItem.qml draws the check
// from them and reports the MenuItem's accessibility as checkable.
Action {
    id: action

    required property string commandId
    objectName: "action_" + commandId
    readonly property var command: (typeof mainMenu !== "undefined" && mainMenu !== null)
                                   ? mainMenu.command(commandId) : null

    // Read by HeaderMenuItem.qml through the delegate's `action` property. The flag is
    // the catalogue's (the spec's `checkable`), not this component's assumption.
    readonly property bool checkableState: command !== null && command !== undefined
                                           ? command.checkable : false
    // THE LOOKUP CAN BE NULL. `mainMenu.command(id)` is a live window lookup, and while
    // the header scene is torn down (or a menu is rebuilt) it answers null; an unguarded
    // `command.checked` then throws three TypeErrors per row into every probe log
    // (measured 2026-11-23). A null command is a disabled, empty, unchecked row.
    readonly property bool checkedState: command !== null && command !== undefined
                                         ? command.checked : false

    text: command ? command.text : ""
    enabled: command ? command.enabled : false
    // See HeaderAction.qml: the effective chord as text, never a QML Shortcut.
    readonly property string shortcutText: command ? command.shortcutText : ""
    // See HeaderAction.qml: the menu must close before a command that opens a
    // dialog can run.
    onTriggered: Qt.callLater(function() { if (command) command.trigger(); })
}
