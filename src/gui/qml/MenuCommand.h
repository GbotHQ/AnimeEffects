#ifndef GUI_QML_MENUCOMMAND_H
#define GUI_QML_MENUCOMMAND_H

#include <QObject>
#include <QPointer>
#include <QString>

#include "commandcore/dispatcher.h"
#include "commandcore/registry.h"

namespace gui {

// ONE HEADER MENU COMMAND, AS THE QML SCENE SEES IT (command-core migration, step A3).
//
// This is a thin adapter over a CATALOGUE ID. It draws nothing: QML's own `Action`
// type is the menu's action object (HeaderAction.qml / HeaderCheckableAction.qml bind
// its properties to this one), and this class is the application-side half.
//
// It used to be a registry of its own - a QHash in gui::MainMenuBar keyed by camelCase
// ids, each command carrying its own tr()'d text, its own enabled flag and its own
// callback. That is the second id space step A3 removes. What a row IS now comes from
// the command catalogue:
//
//   * `text` is the catalogue's title (for the three commands a key shares, the same
//     string the key-bindings list shows, because gui/KeyCommandMap.cpp reads it from
//     the same declaration - gui/MenuCommandTable.h);
//   * `enabled` / `checked` are the registry's CommandState. The window pushes the
//     truth (MainWindow::setProject, updateLayoutButtons) and the adapter only mirrors
//     it; the registry is the one authority, so a menu row and a palette row read the
//     same answer;
//   * `shortcutText` is the EFFECTIVE binding, `Dispatcher::chordTexts(id)`. A stored
//     rebinding shows in the menu as soon as the registry announces it (a capture writes
//     it immediately; step A5's store applies it at startup), which the key table's own
//     text could not do without a menu rebuild;
//   * `trigger()` is `Registry::execute(id)`, the same activation a key press reaches.
//     The body is the catalogue's subscriber: the key listeners for a command that has
//     a key, the menu's own body otherwise (CommandCatalogue::setMenuRun).
//
// CHECKABLE COMMANDS ARE THE WINDOW'S. The library's execute() flips a checkable
// command's `checked` before running the body, because a QML Action does; this
// application's rule is the opposite one (a dock's visibility is the dock's state, not
// a flag a menu row owns). The window re-pushes the truth in the same activation
// (updateLayoutButtons reads the dock back), and the registry coalesces state
// notifications to one per event-loop turn, so the scene never sees the transient
// value. tests/command_menu_ids.cpp pins the correction, not the library's optimism.
class MenuCommand: public QObject {
    Q_OBJECT
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QString text READ text CONSTANT)
    Q_PROPERTY(bool enabled READ isEnabled NOTIFY enabledChanged)
    Q_PROPERTY(bool checkable READ isCheckable CONSTANT)
    Q_PROPERTY(bool checked READ isChecked NOTIFY checkedChanged)
    // The right column of the menu row: "Ctrl+S", or empty for a command with no key.
    Q_PROPERTY(QString shortcutText READ shortcutText NOTIFY shortcutTextChanged)
public:
    // `aRegistry`/`aDispatcher` are the catalogue's own pair (they must be the objects
    // the rest of the application resolves through). Both are QObjects, and the
    // adapter holds them weakly: the header scene outlives the catalogue on shutdown
    // (MainWindow's members die before its QObject children), and a row read during
    // that teardown must answer empty rather than follow a dangling pointer.
    MenuCommand(commandcore::Registry& aRegistry,
                commandcore::Dispatcher& aDispatcher,
                const QString& aId,
                QObject* aParent = nullptr);

    QString id() const { return mId; }
    QString text() const { return mTitle; }
    bool isEnabled() const { return mEnabled; }
    bool isCheckable() const { return mCheckable; }
    bool isChecked() const { return mChecked; }
    QString shortcutText() const { return mShortcutText; }

    // The window's half: the state it derives from the project/docks, pushed to the
    // registry (which notifies this adapter and every other reader of the id).
    void setEnabled(bool aEnabled);
    void setChecked(bool aChecked);

    // The one route a command runs by. An accessibility press, a menu row click and
    // the QML Action's own trigger all end here, so no route can bypass the enabled
    // check the registry applies.
    Q_INVOKABLE void trigger();

signals:
    void enabledChanged();
    void checkedChanged();
    void shortcutTextChanged();

private:
    void refresh();               // structure (title/checkable) never changes at runtime
    void refreshState();          // enabled/checked from the registry
    void refreshShortcutText();   // the effective chord, from the dispatcher
    // The registry's current value of the field a setter is NOT writing.
    bool mEnabledFromRegistry(bool aFallback) const;
    bool mCheckedFromRegistry(bool aFallback) const;

    QString mId;
    QString mTitle;
    QString mShortcutText;
    bool mCheckable = false;
    bool mEnabled = true;
    bool mChecked = false;
    QPointer<commandcore::Registry> mRegistry;
    QPointer<commandcore::Dispatcher> mDispatcher;
};

} // namespace gui

#endif // GUI_QML_MENUCOMMAND_H
