#ifndef GUI_COMMANDCATALOGUE_H
#define GUI_COMMANDCATALOGUE_H

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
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
struct MenuCommandRow;

// ANIMEEFFECTS' COMMAND CATALOGUE, as command-core reads it.
//
// KeyCommandMap owns the table's ROWS (labels, listeners, the shipped defaults and the
// two-key sequences); this class is the library's view of it, and since step A2 it is
// also THE RESOLVER: it holds the registry and the dispatcher, and it subscribes one
// handler per command so a resolved chord really runs. Since step A5 it also owns the
// PERSISTED BINDINGS (commandcore::BindingStore): the store's overrides are what the
// registry resolves, and the table is a mirror of them. It turns every row of the table
// into one commandcore::CommandSpec and publishes the rename the stored keybindings
// need, so nothing below has to invent an id:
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
// new id and the menu command that was the same verb's name in the menu's own
// space. Step A3 removed that second space: the header menu's rows name the
// catalogue id (gui/MenuCommandTable.h), so `SaveProject`/`saveProject`/`save-project`
// are one string (`save-project`) wherever a user or the settings file sees it. The
// third column stays as the record of which rows were joined, and the A3 gate checks
// it against the menu table in both directions.
// A1's "key table -> catalogue" is still the direction the key rows are read in, but
// since step A3 the catalogue is the ONE id space the header menu also lives in: a
// menu row names a catalogue id, so the two surfaces cannot name one command twice.
// The menu's own commands (the ones the key table does not have) are declared in
// gui/MenuCommandTable.h and added by setMenuCommands; the three a key and a menu row
// SHARE (undo, redo, save-project) are added once, by setRows, and MainMenuBar only
// adopts them.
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

    // DECLARE THE HEADER MENU'S COMMANDS (step A3): the categories the menus group by,
    // and one command per gui/MenuCommandTable.h row the key table does not already
    // declare. Call it once, after the last setRows; setRows re-applies it, so the two
    // calls may also be made in either order.
    //
    // The returned lines are problems the caller must report, never skip: a row whose
    // id collides with a command the key table declares (and is not marked shared), or
    // a shared row the key table forgot. Empty is the only good answer.
    QStringList setMenuCommands();
    // The menu's own commands, in table order (the key table's are in specs()).
    const QVector<commandcore::CommandSpec>& menuSpecs() const { return mMenuSpecs; }

    // THE MENU'S BODY FOR A COMMAND, registered with the same subscriber the key path
    // uses: a menu row triggers registry->execute(id), and the handler runs the key
    // listeners AND the menu body. Exactly one of the two exists per command - a menu
    // row a key also binds runs that key's listeners (MainMenuBar passes no body for
    // it), so one activation can never run two verbs.
    void setMenuRun(const QString& aId, std::function<void()> aRun);

    // THE ONE RESOLVER FOR KEY DELIVERY (step A2). It lives with the registry because
    // a dispatcher without a registry is not a resolver, and `Install::Manual` because
    // this application keeps the event: MainWindow::keyPressEvent reaches it through
    // gui::KeyCommandDelivery, and no event filter is installed on any widgets window
    // (Qt's focus walk already decides which widget a key belongs to).
    commandcore::Dispatcher* dispatcher() const;

    // ATTACH THE TABLE, once: subscribe one handler per command. Call it after every
    // panel has registered its listeners and after the LAST setRows (which rebuilds the
    // registry, and with it every subscription): the listeners are added through
    // KeyCommandMap, which is why the map is a parameter.
    //
    // Every command is subscribed, not only the ones that have a listener yet: the
    // subscriber reads the LIVE list, so a listener added after this call still runs
    // (which is exactly the invoker's rule). The alternative - skipping the commands
    // that have none at attach time - cannot work, because the library consumes a
    // BOUND chord whether or not anything is subscribed.
    //
    // It does NOT publish bindings any more: since step A5 the store is the authority
    // (loadBindings), and a table-derived publish here would silently undo a menu-only
    // command's key on the next start.
    void attach(KeyCommandMap& aMap);

    // THE PERSISTED BINDINGS (step A5): command-core's overrides-only store, in the
    // same IniFormat settings file the legacy [keybindings] group lives in. One store
    // per catalogue, created by loadBindings().
    commandcore::BindingStore* bindingStore() const { return mBindingStore.get(); }

    // Read the stored bindings: call once at startup, AFTER the last setRows() and
    // setMenuCommands() (the legacy import walks the catalogue, and a rebuilt registry
    // loses the overrides the store just applied). The store imports [keybindings] the
    // first time only, writes [commands] from then on, and its overrides become the
    // registry's. Then KeyCommandMap is brought in line with the bindings in force, so
    // the two-key path and the header's key hints read what the dispatcher resolves.
    //
    // The first launch on the store also writes [commands] (schema included), which is
    // what makes the legacy import run exactly once: resetting the last override leaves
    // an empty group, and "no overrides" must not mean "import the old file again".
    commandcore::LoadReport loadBindings(QSettings& aSettings, KeyCommandMap& aMap);

    // THE BINDING EDITOR'S ACCEPT (step A5): persist the commands whose override moved
    // since `aBefore` (registry->overrides() when the form opened). An id that is gone
    // from the map is written as an engaged EMPTY list - "no key" is a decision, not an
    // absence - and one that moved back to its default loses its entry, so a default
    // that changes in a later release still reaches a user who reset it.
    // Returns the number of ids written.
    int saveEditedBindings(const QHash<QString, QVector<commandcore::Chord>>& aBefore);

    // THE BINDING EDITOR'S MIRROR (steps A4/A5): write the commands whose binding the
    // user changed back into KeyCommandMap, in this application's own binding form.
    //
    // `aBefore` is registry->overrides() as it stood when the editor opened. The
    // unchanged test is the OVERRIDE MAP, not the chord: the library stores only
    // differences from the shipped default, so an absent entry and a shipped chord are
    // the same statement to it, and "no entry" versus "an engaged empty list" is exactly
    // the difference a stored two-key entry has. A row nobody edited is left alone.
    //
    // The table is a MIRROR since A5, not the authority: a menu-only command has no
    // row, and the store/registry is what resolves. Returns the number of rows rewritten.
    int applyEditedBindings(const QHash<QString, QVector<commandcore::Chord>>& aBefore, KeyCommandMap& aMap);

    // BRING THE TABLE IN LINE WITH THE BINDINGS IN FORCE. Every key row is set to what
    // the registry resolves (an engaged-empty override clears it), EXCEPT a table two-key
    // entry the store has no entry for: command-core models one chord per binding, so the
    // table is that entry's only home and its first key is published as explicitly
    // unbound. Ids the store has an entry for are the store's; it never derives one from
    // the table.
    void applyStoredBindings(KeyCommandMap& aMap);

    // ---- the rename ------------------------------------------------------
    // "SaveProject" -> "save-project"; empty for a key this build does not have.
    static QString idForLegacyKey(const QString& aKey);
    static QString legacyKeyForId(const QString& aId);
    // The OLD menu command id of the row that performs the same verb ("saveProject"),
    // or empty. Historical: since step A3 the menu row names the catalogue id, so this
    // is the id table's record of which rows were joined, not a name anything calls a
    // command by. tests/command_menu_ids.cpp checks it against the menu table.
    static QString menuCommandForId(const QString& aId);
    // The whole table, for commandcore::BindingStore::setIdMigrations.
    static const QVector<commandcore::IdMigration>& migrations();

    // A KeyBinding as a Chord. The modifier flags travel as stored (a keypad
    // modifier is dropped by Chord itself: decision 3 says it names the input device,
    // not the chord), and a binding on Shift+] stays on the UNSHIFTED key code,
    // which is how Qt delivers it after ctrl::unshiftedKeyForShift.
    // Empty plus a phrase in aRefusal when the binding has no chord form.
    static std::optional<commandcore::Chord> chordFor(const ctrl::KeyBinding& aBinding, QString* aRefusal = nullptr);
    // The other direction, for a chord the user just captured: the binding this
    // application stores (key + modifier flags). One conversion pair, so a captured
    // chord and a stored entry can never disagree about what a key is.
    static ctrl::KeyBinding bindingFor(const commandcore::Chord& aChord);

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
    // The category list the registry holds: the key table's groups in table order, then
    // the menu's categories that are not already there (file/edit are both).
    void publishCategories();
    // One spec per menu row the key table does not declare; also re-publishes the menu
    // runs, because setRows' rebuild dropped every subscription.
    void applyMenuCommands();
    // One activation: the key listeners the invoker used to run (read at DISPATCH time,
    // so a listener added after attach still runs), then the menu body if there is one.
    void runById(const QString& aId);
    void releaseById(const QString& aId);

    QVector<KeyRow> mRows;
    QVector<commandcore::CommandSpec> mSpecs;
    QVector<commandcore::CommandSpec> mMenuSpecs;
    QVector<commandcore::Category> mKeyCategories;
    QVector<commandcore::Category> mCategories;
    QStringList mUnrepresentableDefaults;
    QStringList mUnnamedRows;
    // What the menu declaration could not do (a colliding id, a shared row the key
    // table forgot). Reported by setMenuCommands; never silently skipped.
    QStringList mMenuProblems;
    // A menu command's body, by id. Kept here (not in the registry) so setRows' rebuild
    // can re-subscribe it.
    QHash<QString, std::function<void()>> mMenuRuns;
    const KeyCommandMap* mMap = nullptr;
    bool mMenuDeclared = false;
    std::unique_ptr<commandcore::Registry> mRegistry;
    std::unique_ptr<commandcore::Dispatcher> mDispatcher;
    // The store the window reads and writes its keys through since A5. Created by
    // loadBindings(); its settings object is the caller's and must outlive it.
    std::unique_ptr<commandcore::BindingStore> mBindingStore;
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
    // The companion seam: the reason an id the file DID name could not be imported
    // (a two-key sequence, an empty value, a key this build cannot bind). Empty when
    // the file had no entry for the id, which is what makes it optional.
    commandcore::BindingStore::LegacyRefusal refusalFunction() const;

private:
    QHash<QString, QVector<commandcore::Chord>> mChords;
    // New id -> why its stored entry was refused. Only ids that had an entry.
    QHash<QString, QString> mRefused;
    QStringList mMigrated;
    QStringList mDropped;
    int mStoredEntries = 0;
};

} // namespace gui

#endif // GUI_COMMANDCATALOGUE_H
