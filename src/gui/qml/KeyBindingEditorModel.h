#ifndef GUI_QML_KEYBINDINGEDITORMODEL_H
#define GUI_QML_KEYBINDINGEDITORMODEL_H

#include <QHash>
#include <QString>
#include <QStringList>

#include "commandcore/bindingeditor.h"

namespace commandcore {
class Registry;
}

namespace gui {

// The key-bindings form's model: command-core's BindingEditorModel plus exactly what
// only this application can answer.
//
// THE EDITING RULES ARE THE LIBRARY'S, NOT A COPY. Which rows exist, what a captured
// key does (replace the chord, clear it on Delete/Backspace, refuse a chord another
// command already holds, ignore an auto-repeat, Escape cancels), what "unbound" means
// and the "write an engaged empty list to unbind" rule are
// commandcore::BindingEditorModel's. Sunder's binding editor and this one may not answer
// the same keystroke differently, and a second implementation is how they start to
// (step A4 of docs/design/command-core-migration.md; the form this replaces had its own
// copy, including a two-key extension command-core does not model).
//
// The three additions, and why none of them can be the library's:
//
//   * THE CATEGORY TABS. The library's model is a filtered LIST; a tab strip needs the
//     distinct categories in catalogue order and the tallest one's row count (the
//     window hugs the scene), so both are plain properties here, recomputed whenever
//     the base rebuilds itself.
//   * THE KEY EVENT. A Qt key event has to fold Shift's symbol back onto its key before
//     it can be a chord (Qt delivers BraceRight for Shift+], and this application spells
//     that binding on BracketRight - ctrl::unshiftedKeyForShift, the same fold the key
//     path applies). command-core 0.1 has no Chord::fromKeyEvent (its known-item list),
//     so this is the seam, in ONE place.
//   * THE TWO-KEY FORM THE STORED TABLE STILL HOLDS. command-core models one combination
//     per binding (its PROJECT.md decision 4), so a stored two-key entry has no chord
//     and the registry publishes it as explicitly unbound - a row reading "Not set" for
//     a binding the user HAS set, which is a lie. The shell names those commands and the
//     row prints the entry the application fires. That is state, not an explanation: the
//     chord column holds what the key does.
//
// Widget-free, like the model it extends: it must not include gui/KeyCommandMap.h (a
// QShortcut and a QWidget) or the class stops being linkable into a headless gate.
class KeyBindingEditorModel: public commandcore::BindingEditorModel {
    Q_OBJECT
    // The category ids, in catalogue order. The scene's tab strip is a Repeater over
    // this and switches by ID: the id is what survives a language switch.
    Q_PROPERTY(QStringList categories READ categories NOTIFY categoriesChanged)
    // The largest category's row count: the scene hugs its content and the shell sizes
    // the window to the scene's implicitHeight, so "how tall is the tallest tab" has one
    // source rather than a guess in the QML.
    Q_PROPERTY(int maxCategoryRows READ maxCategoryRows NOTIFY categoriesChanged)
    // The command the last FINISHED capture belonged to. The library clears its own
    // capture before it reports the finish and has already reset the model by then (a
    // binding change re-reads the joined chord text), so the scene needs the ID to put the
    // keyboard back on the row the reset rebuilt - without it every edit drops the focus
    // and Tab no longer walks the commands.
    Q_PROPERTY(QString lastCapturedId READ lastCapturedId NOTIFY lastCapturedIdChanged)

public:
    enum ExtraRole {
        // This command's stored binding is the application's two-key form, so it has no
        // chord. The column shows the entry; nothing in the editor can produce another
        // one (the library takes one combination per binding).
        SequenceRole = commandcore::BindingEditorModel::UnboundRole + 1,
    };
    Q_ENUM(ExtraRole)

    explicit KeyBindingEditorModel(commandcore::Registry* aRegistry, QObject* aParent = nullptr);

    QVariant data(const QModelIndex& aIndex, int aRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QStringList categories() const { return mCategories; }
    // A category's title for its tab. The scene calls this from the tab Repeater, which
    // is rebuilt when `categories` changes - a language switch at startup, not a live
    // retranslation, so a called getter is enough (and QML cannot read a parallel
    // title list without an index property that would shadow the Repeater's own).
    Q_INVOKABLE QString categoryTitle(const QString& aCategory) const;
    int maxCategoryRows() const { return mMaxCategoryRows; }
    QString lastCapturedId() const { return mLastCapturedId; }

    // The commands whose stored binding is the two-key form, id -> the text the column
    // shows (the app's own ctrl::KeyBinding::text(), e.g. "Ctrl + Q, P"). Set once by
    // the shell before the scene is built, and set AGAIN if the dialog is cancelled,
    // because a rejected edit is undone in the registry and the row must go back to
    // showing the sequence it really has.
    void setLegacySequences(const QHash<QString, QString>& aTextById);

    // The scene's one capture verb: the command is remembered by ID, not by row, so a
    // filter or a rebuild between the click and the key cannot move the capture onto
    // another command (the library's own reason for remembering the id).
    Q_INVOKABLE void startCapture(int aRow);
    // A Qt key event, folded and handed to the library's rule. Nothing here decides
    // what the key means.
    Q_INVOKABLE void captureKeyEvent(int aKey, int aModifiers, bool aAutoRepeat);

    // Reset every command to its shipped chord. Replaces the library's resetAll() on the
    // scene's side so the two-key entries go with it: a reset discards the user's
    // bindings, and a sequence is one of them.
    Q_INVOKABLE void resetAllBindings();

    // The footer. The scene does not know about QDialog, so it asks; the shell turns the
    // request into the dialog's result (accept persists and mirrors, reject restores).
    Q_INVOKABLE void requestReset();
    Q_INVOKABLE void requestAccept();
    Q_INVOKABLE void requestCancel();

signals:
    void categoriesChanged();
    // lastCapturedId() moved. Emitted after every finished capture (the accepted ones are
    // the ones that carry an id), because the scene re-focuses that row from it.
    void lastCapturedIdChanged();
    void resetRequested();
    void acceptRequested();
    void cancelRequested();

private:
    // The sequence text for a command, or empty when it has none (or has been superseded
    // by an accepted capture in this dialog).
    QString sequenceText(const QString& aId) const;
    void recomputeCategories();

    commandcore::Registry* mRegistry = nullptr;
    QHash<QString, QString> mSequences;
    // The id the open capture was started on. The library clears its own capture before
    // it reports the finish, so the id has to be kept here (and remembered past the finish
    // for lastCapturedId()).
    QString mCapturingId;
    QString mLastCapturedId;
    QStringList mCategories;
    QHash<QString, QString> mCategoryTitles;
    int mMaxCategoryRows = 0;
};

} // namespace gui

#endif // GUI_QML_KEYBINDINGEDITORMODEL_H
