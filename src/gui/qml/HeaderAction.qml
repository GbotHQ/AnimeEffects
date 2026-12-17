import QtQuick
import QtQuick.Controls

// A menu command, bound to gui::MenuCommand. The QML Action is the menu's own
// action object (the Menu delegate receives it); the command is the window side
// that owns the words and the callback.
Action {
    id: action

    required property string commandId
    objectName: "action_" + commandId

    // The map itself dies before the scene finishes tearing down, and the row it
    // answers for can be null while a menu is rebuilt; an empty, disabled row is
    // the honest answer then (see HeaderCheckableAction.qml).
    readonly property var command: (typeof mainMenu !== "undefined" && mainMenu !== null)
                                   ? mainMenu.command(commandId) : null
    text: command ? command.text : ""
    enabled: command ? command.enabled : false
    // The menu's right column: the EFFECTIVE binding, from the catalogue's dispatcher.
    // This is text, never a QML Shortcut - a Shortcut here would take the key from the
    // window's dispatcher (the header takes no focus by design; see HeaderBar.h).
    readonly property string shortcutText: command ? command.shortcutText : ""
    // Defer the command one event-loop turn. A menu closes as part of processing
    // the triggered row; a command that opens a modal dialog synchronously (New
    // project, Export, Settings) would otherwise leave the popup underneath the
    // dialog, because the menu never gets its closing pass.
    onTriggered: Qt.callLater(function() { if (command) command.trigger(); })
}
