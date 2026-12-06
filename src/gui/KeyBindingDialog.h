#ifndef GUI_KEYBINDINGDIALOG_H
#define GUI_KEYBINDINGDIALOG_H

#include <QDialog>
#include <QHash>
#include <QVector>

#include "commandcore/chord.h"

class QQuickWidget;

namespace gui {

class CommandCatalogue;
class KeyBindingEditorModel;
class KeyCommandMap;
class QmlTheme;

// The key-bindings form, as a NATIVE framed dialog window hosting a Qt Quick scene
// (qml/KeyBindingDialog.qml).
//
// Framed and modal on purpose: the widget form this replaces was a QTabWidget of
// QFormLayouts inside an EasyDialog with a title bar and Ok/Cancel, reachable from
// the Preferences menu, and a frameless popup would lose the title, the system
// move/resize and the window-manager affordances for no gain here.
//
// THE FORM EDITS THE CATALOGUE (command-core migration, step A4). Rows, categories and
// every capture rule are commandcore::BindingEditorModel's, wrapped by
// gui::KeyBindingEditorModel for the three things only this application answers (the
// tab strip, the Shift-symbol fold a Qt key event needs, and the stored two-key entry
// the chord model cannot hold). The dialog is the TRANSACTION around it:
//
//   * open   - snapshot the registry's overrides, and tell the model which commands
//              hold a stored two-key entry (id -> its text) so those rows print the
//              binding the application actually fires instead of "Not set";
//   * accept - mirror the commands the user changed into KeyCommandMap and persist the
//              table as this application always has ("keybindings", int triples);
//   * reject - put the snapshot back, so a cancel discards an edit that already went
//              into the registry (the library writes an accepted capture immediately -
//              that is what makes a key work without a restart).
//
// A menu-only command (one the key table does not declare) is editable and its chord
// resolves in the same turn; it has no row to persist, which is step A5's job
// (BindingStore writes the registry's overrides keyed by id).
class KeyBindingDialog: public QDialog {
    Q_OBJECT
public:
    // The catalogue is the edit's subject and the map is this application's table (its
    // stored form, its listeners and the two-key sequences the delivery completes), so
    // both are handed in; the constructor order keeps the map last, where it was.
    KeyBindingDialog(CommandCatalogue& aCatalogue, KeyCommandMap& aMap, QWidget* aParent);
    ~KeyBindingDialog() override;

protected:
    void showEvent(QShowEvent* aEvent) override;
    // The ONE place the outcome is decided, so every route out of a modal dialog -
    // Ok, Cancel, Escape, the window's close button - takes the same one.
    void done(int aResult) override;

private:
    // Accept: mirror the edited commands into the table, then persist only the
    // differences from the shipped defaults.
    void commitToTable();
    // Reject: put the bindings the registry had when the form opened back.
    void restoreOverrides();
    // The two-key entries the table holds, as the model wants them (id -> the text the
    // chord column shows): the keys the chord model cannot hold are exactly what the row
    // must print instead of "Not set".
    QHash<QString, QString> sequencesInTable() const;

    CommandCatalogue& mCatalogue;
    KeyCommandMap& mKeyCommandMap;
    // registry->overrides() as it stood when the form opened: the unchanged test for a
    // mirror on accept, and the whole state a cancel restores.
    QHash<QString, QVector<commandcore::Chord>> mOverridesAtOpen;
    KeyBindingEditorModel* mModel = nullptr;
    QmlTheme* mTheme = nullptr;
    QQuickWidget* mQuick = nullptr;
};

} // namespace gui

#endif // GUI_KEYBINDINGDIALOG_H
