#ifndef GUI_COMMANDCATALOGUE_H
#define GUI_COMMANDCATALOGUE_H

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>
#include <optional>

#include "commandcore/command.h"
#include "commandcore/dispatcher.h"
#include "commandcore/registry.h"
#include "commandcore/store.h"

#include "ctrl/KeyBinding.h"
#include "gui/KeyRow.h"

class QSettings;

namespace gui {

class KeyCommandMap;

// ANIMEEFFECTS' COMMAND CATALOGUE, as command-core reads it.
//
// KeyCommandMap owns the table; this class is the library's view of it, and since
// step A2 it is also THE RESOLVER: it holds the registry and the dispatcher, and it
// subscribes one handler per command so a resolved chord really runs. It turns every
// row of the table into one commandcore::CommandSpec and publishes the rename the
// stored keybindings need, so nothing below has to invent an id:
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
    // validation.
    commandcore::Registry* registry() const { return mRegistry.get(); }

    // THE ONE RESOLVER FOR KEY DELIVERY (step A2). It lives with the registry because
    // a dispatcher without a registry is not a resolver, and `Install::Manual` because
    // this application keeps the event: MainWindow::keyPressEvent reaches it through
    // gui::KeyCommandDelivery, and no event filter is installed on any widgets window
    // (Qt's focus walk already decides which widget a key belongs to).
    commandcore::Dispatcher* dispatcher() const;

    // ATTACH THE TABLE, once: subscribe one handler per command and publish the
    // bindings IN FORCE. Call it after every panel has registered its listeners and
    // after the LAST setRows (which rebuilds the registry, and with it every
    // subscription): the listeners are added through KeyCommandMap, which is why the
    // map is a parameter.
    //
    // Every command is subscribed, not only the ones that have a listener yet: the
    // subscriber reads the LIVE list, so a listener added after this call still runs
    // (which is exactly the invoker's rule). The alternative - skipping the commands
    // that have none at attach time - cannot work, because the library consumes a
    // BOUND chord whether or not anything is subscribed.
    void attach(KeyCommandMap& aMap);

    // Publish the map's EFFECTIVE bindings as the registry's overrides: the shipped
    // default where the user never edited it, the user's entry where they did, and an
    // explicitly unbound id where that entry has no chord form (the two-key sequence,
    // which the application completes itself).
    //
    // The library resolves from ITS copy of the bindings, so this is what makes a
    // rebind real: KeyBindingDialog writes the accepted rows back into KeyCommandMap
    // and the owner calls this afterwards (step A5 replaces the source with the
    // library's own store, and then this method goes).
    void syncBindings(KeyCommandMap& aMap);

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
    // The registry and its dispatcher, built together: setRows replaces BOTH, so a
    // repeat delay set on the old dispatcher does not survive a second setRows and the
    // subscribers must be re-attached.
    void createRegistry();

    QVector<KeyRow> mRows;
    QVector<commandcore::CommandSpec> mSpecs;
    QVector<commandcore::Category> mCategories;
    QStringList mUnrepresentableDefaults;
    QStringList mUnnamedRows;
    std::unique_ptr<commandcore::Registry> mRegistry;
    std::unique_ptr<commandcore::Dispatcher> mDispatcher;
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
