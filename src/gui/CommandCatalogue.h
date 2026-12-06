#ifndef GUI_COMMANDCATALOGUE_H
#define GUI_COMMANDCATALOGUE_H

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>
#include <optional>

#include "commandcore/command.h"
#include "commandcore/registry.h"
#include "commandcore/store.h"

#include "ctrl/KeyBinding.h"
#include "gui/KeyRow.h"

class QSettings;

namespace gui {

// ANIMEEFFECTS' COMMAND CATALOGUE, as command-core reads it.
//
// KeyCommandMap still owns the table and still dispatches; this class is its SECOND
// READER (step A1 of docs/design/command-core-migration.md). It turns every row of
// that table into one commandcore::CommandSpec and publishes the rename the stored
// keybindings need, so nothing below has to invent an id:
//
//   * the id is kebab-case ("SaveProject" -> "save-project"). Lower-case ids cannot
//     drift into `pureArt`/`pureart`, which matters because an id is a settings key,
//     and settings keys are case-insensitive on Windows;
//   * the category is the map's group TOKEN ("general"), with the translated title
//     beside it in the Category list, so switching the UI language cannot move a
//     command into another group;
//   * the default chord is the shipped KeyBinding, spelled as the library spells it.
//     A binding with no chord form is never silently dropped: it lands in
//     unrepresentableDefaults() and the caller must log it.
//
// The rename lives in ONE table (kIds below) holding, per command, the old key, the
// new id and the menu command that is the same verb. Two id spaces still exist in
// this application - the key table's `SaveProject` and the menu's `saveProject` -
// and they are joined by a tag rather than by a third name: `menu:saveProject`. Step
// A3 turns that tag into the menu adapter, so the join has one owner and no second
// rename.
class CommandCatalogue {
public:
    CommandCatalogue();
    ~CommandCatalogue();

    CommandCatalogue(const CommandCatalogue&) = delete;
    CommandCatalogue& operator=(const CommandCatalogue&) = delete;

    // The table, in table order. Rebuilds the registry: categories in order of first
    // appearance (the order the key-bindings form lists its tabs in), then one
    // command per row.
    void setRows(const QVector<KeyRow>& aRows);
    const QVector<KeyRow>& rows() const { return mRows; }

    const QVector<commandcore::CommandSpec>& specs() const { return mSpecs; }
    const QVector<commandcore::Category>& categories() const { return mCategories; }

    // The catalogue as the library holds it: defaults, categories, conflicts and
    // validation. Nothing is subscribed and nothing dispatches in step A1 - the
    // dispatcher arrives in A2.
    commandcore::Registry* registry() const { return mRegistry.get(); }

    // ---- the rename ------------------------------------------------------
    // "SaveProject" -> "save-project"; empty for a key this build does not have.
    static QString idForLegacyKey(const QString& aKey);
    static QString legacyKeyForId(const QString& aId);
    // The menu command id that performs the same verb ("saveProject"), or empty.
    // Recorded as the `menu:` tag so step A3 can join the two id spaces.
    static QString menuCommandForId(const QString& aId);
    // The whole table, for commandcore::BindingStore::setIdMigrations.
    static const QVector<commandcore::IdMigration>& migrations();

    // A KeyBinding as a Chord. The modifier flags travel as stored (a keypad
    // modifier is dropped by Chord itself: decision 3 says it names the input device,
    // not the chord), and a binding on Shift+] stays on the UNSHIFTED key code,
    // which is how Qt delivers it after ctrl::unshiftedKeyForShift.
    // Empty plus a phrase in aRefusal when the binding has no chord form.
    static std::optional<commandcore::Chord> chordFor(const ctrl::KeyBinding& aBinding, QString* aRefusal = nullptr);

    // Rows whose binding has no chord form: "<key> (<id>): <reason>". A default in
    // here is a key that would ship dead, which is the defect this step removes, so
    // both the unit test and the application's startup treat a non-empty list as a
    // problem to report - never as a row to skip.
    const QStringList& unrepresentableDefaults() const { return mUnrepresentableDefaults; }
    // Rows the id table does not name. Empty while the table is complete; a new key
    // added without its row is reported here instead of vanishing from the catalogue.
    const QStringList& unnamedRows() const { return mUnnamedRows; }

    // The library's own answers, for a shadow catalogue that only logs.
    QStringList auditLines() const;
    QStringList validationLines() const;

private:
    QVector<KeyRow> mRows;
    QVector<commandcore::CommandSpec> mSpecs;
    QVector<commandcore::Category> mCategories;
    QStringList mUnrepresentableDefaults;
    QStringList mUnnamedRows;
    std::unique_ptr<commandcore::Registry> mRegistry;
};

// THE STORED KEYBINDINGS, AS THE APPLICATION WROTE THEM UNTIL STEP A5.
//
// QSettings, group "keybindings", overrides only, one INT TRIPLE per key:
// "90,1,-1" = key code 90 ("Z"), modifier mask 1 (Ctrl), no sub-key. Each entry is
// keyed by the OLD key id, which is the whole risk of the rename: reading the group
// without the id table loses every binding in it.
//
// Every stored entry therefore ends in exactly one of two lists: chords() under its
// new id, or dropped() with the id it would have belonged to and the reason. Nothing
// is skipped quietly, and storedEntries() lets a caller check that it saw them all.
class LegacyBindings {
public:
    // `aKeybindingsGroup` is a QSettings ALREADY scoped with
    // beginGroup("keybindings"): the same object MainWindow has used since the
    // format was introduced.
    static LegacyBindings read(const QSettings& aKeybindingsGroup);

    // New id -> the binding the user had. An absent id means "no entry there", which
    // is what the store treats as "the shipped default applies".
    QHash<QString, QVector<commandcore::Chord>> chords() const { return mChords; }
    // "SaveProject -> save-project", one line per translated entry.
    const QStringList& migrated() const { return mMigrated; }
    // "SaveProject (save-project): <reason>, stored '<raw>'" - and, for a key no
    // command has any more, "<key>: <reason>, stored '<raw>'".
    const QStringList& dropped() const { return mDropped; }
    int storedEntries() const { return mStoredEntries; }

    // The store's own seam: one lookup per catalogue id, answering "no entry" for
    // every id the file did not name. Copied by value, so the store may outlive this.
    commandcore::BindingStore::LegacyImport importFunction() const;

private:
    QHash<QString, QVector<commandcore::Chord>> mChords;
    QStringList mMigrated;
    QStringList mDropped;
    int mStoredEntries = 0;
};

} // namespace gui

#endif // GUI_COMMANDCATALOGUE_H
