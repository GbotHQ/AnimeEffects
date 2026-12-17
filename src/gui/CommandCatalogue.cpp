#include "gui/CommandCatalogue.h"

#include <QDebug>
#include <QSettings>
#include <QVariant>

#include <algorithm>

#include "gui/KeyCommandMap.h"
#include "gui/MenuCommandTable.h"

namespace gui {
namespace {

// THE RENAME: one row per command of KeyCommandMap's table, in that table's order.
//
// The old key is the id this application has stored in QSettings since the format
// was introduced; the new id is what command-core sees; the third column is the menu
// command that performs the same verb ("" when the key has no menu row); the fourth
// is the auto-repeat policy.
//
// This is DATA rather than a transformation of the old name on purpose. Kebab-casing
// algorithmically would turn "ResetCanvasAngle" into a guess, make "SelectSRT" the
// hook every future rename hangs on, and re-derive a different id the day the
// camelCase spelling changes. The rename is a migration and a migration is a table.
//
// tests/command_catalogue.cpp walks this table and KeyCommandMap's table in BOTH
// directions, so a key added without its row, or a row left behind, fails a gate
// instead of shipping an unmapped binding.
struct IdRow {
    const char* legacyKey;
    const char* id;
    const char* menuCommand;
    // CommandSpec::repeats. A command that MOVES or SAVES on every platform repeat
    // declares false: dragging the canvas once per repeat, or saving the project once
    // per repeat, is not what holding the key means. These three rows are the list
    // MainWindow used to hard-code in a `disallowedRepeats` global (step A2), moved to
    // where the library reads it - the command's own spec.
    bool repeats = true;
};

const IdRow kIds[] = {
    {"Undo", "undo", "undo"},
    {"Redo", "redo", "redo"},
    {"Copy", "copy", ""},
    {"Paste", "paste", ""},
    {"Delete", "delete", ""},
    {"SaveProject", "save-project", "saveProject", false},
    {"ToggleDocks", "toggle-docks", ""},
    {"MoveRight", "move-right", ""},
    {"MoveLeft", "move-left", ""},
    {"MoveToInit", "move-to-init", ""},
    {"MoveToLast", "move-to-last", ""},
    {"ToggleRepeat", "toggle-repeat", ""},
    {"PlayPause", "play-pause", ""},
    {"MoveCanvas", "move-canvas", "", false},
    {"RotateCanvas", "rotate-canvas", "", false},
    {"RotateCanvas15Clockwise", "rotate-canvas-15-clockwise", ""},
    {"RotateCanvas15AntiClockwise", "rotate-canvas-15-anticlockwise", ""},
    {"ResetCanvasAngle", "reset-canvas-angle", ""},
    {"SelectCursor", "select-cursor", ""},
    {"SelectSRT", "select-srt", ""},
    {"SelectBone", "select-bone", ""},
    {"SelectPose", "select-pose", ""},
    {"SelectMesh", "select-mesh", ""},
    {"SelectFFD", "select-ffd", ""},
    {"BrushSizeIncrease", "brush-size-increase", ""},
    {"BrushSizeDecrease", "brush-size-decrease", ""},
    {"BrushHardnessIncrease", "brush-hardness-increase", ""},
    {"BrushHardnessDecrease", "brush-hardness-decrease", ""},
    {"SwapMaskValue", "swap-mask-value", ""},
    {"InvertMask", "invert-mask", ""},
    {"MoveFrameLeft", "move-frame-left", ""},
    {"MoveFrameRight", "move-frame-right", ""},
};

const IdRow* rowForLegacyKey(const QString& aKey) {
    for (const IdRow& row : kIds) {
        if (aKey == QLatin1String(row.legacyKey))
            return &row;
    }
    return nullptr;
}

const IdRow* rowForId(const QString& aId) {
    for (const IdRow& row : kIds) {
        if (aId == QLatin1String(row.id))
            return &row;
    }
    return nullptr;
}

} // namespace

//-------------------------------------------------------------------------------------------------
CommandCatalogue::CommandCatalogue() { createRegistry(); }

CommandCatalogue::~CommandCatalogue() = default;

commandcore::Dispatcher* CommandCatalogue::dispatcher() const { return mDispatcher.get(); }

void CommandCatalogue::createRegistry() {
    mRegistry.reset(new commandcore::Registry);
    // The catalogue generation the binding store records beside the overrides: 1 is
    // "the ids and shipped chords this release declares". Bump it when a default chord
    // moves or a command is renamed, so a later release can tell which catalogue a
    // stored edit was made against (BindingStore's own rule).
    mRegistry->setCatalogueVersion(1);
    // Manual: this application keeps the event. The dispatcher exists as the RESOLVER
    // (and as the repeat policy's owner), not as a key filter.
    mDispatcher.reset(new commandcore::Dispatcher(mRegistry.get()));
    mDispatcher->setInstall(commandcore::Dispatcher::Install::Manual);
}

QString CommandCatalogue::idForLegacyKey(const QString& aKey) {
    const IdRow* row = rowForLegacyKey(aKey);
    return row ? QString::fromLatin1(row->id) : QString();
}

QString CommandCatalogue::legacyKeyForId(const QString& aId) {
    const IdRow* row = rowForId(aId);
    return row ? QString::fromLatin1(row->legacyKey) : QString();
}

QString CommandCatalogue::menuCommandForId(const QString& aId) {
    const IdRow* row = rowForId(aId);
    return row && *row->menuCommand ? QString::fromLatin1(row->menuCommand) : QString();
}

const QVector<commandcore::IdMigration>& CommandCatalogue::migrations() {
    static const QVector<commandcore::IdMigration> table = [] {
        QVector<commandcore::IdMigration> rows;
        for (const IdRow& row : kIds) {
            commandcore::IdMigration migration;
            migration.from = QString::fromLatin1(row.legacyKey);
            migration.to = QString::fromLatin1(row.id);
            rows.push_back(migration);
        }
        return rows;
    }();
    return table;
}

std::optional<commandcore::Chord> CommandCatalogue::chordFor(
    const ctrl::KeyBinding& aBinding, QString* aRefusal
) {
    const auto refuse = [aRefusal](const QString& aWhy) -> std::optional<commandcore::Chord> {
        if (aRefusal)
            *aRefusal = aWhy;
        return std::nullopt;
    };

    // ctrl::KeyBinding only accepts a key this application can deliver, so this also
    // refuses a hand-edited settings value that names a key Qt never sends.
    if (!aBinding.isValidBinding())
        return refuse(QStringLiteral("not a key this application can bind"));
    if (aBinding.hasSubKeyCode())
        return refuse(QStringLiteral(
            "two keys in sequence, and a chord is one combination (command-core, not in v0.1)"
        ));

    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    if (aBinding.hasControlModifier())
        modifiers |= Qt::ControlModifier;
    if (aBinding.hasShiftModifier())
        modifiers |= Qt::ShiftModifier;
    if (aBinding.hasAltModifier())
        modifiers |= Qt::AltModifier;
    if (aBinding.hasMetaModifier())
        modifiers |= Qt::MetaModifier;

    const commandcore::Chord chord(aBinding.keyCode(), modifiers);
    if (!chord.isValid())
        return refuse(QStringLiteral("the key has no chord form"));
    return chord;
}

ctrl::KeyBinding CommandCatalogue::bindingFor(const commandcore::Chord& aChord) {
    // ctrl::KeyBinding masks the modifier flags to the ones it stores, so this is the
    // exact inverse of chordFor for every chord that came through it.
    return ctrl::KeyBinding(aChord.key(), aChord.modifiers());
}

void CommandCatalogue::setRows(const QVector<KeyRow>& aRows) {
    mRows = aRows;
    mSpecs.clear();
    mMenuSpecs.clear();
    mKeyCategories.clear();
    mCategories.clear();
    mUnrepresentableDefaults.clear();
    mUnnamedRows.clear();
    createRegistry();

    // Categories in order of first appearance: that is the order the key-bindings
    // form already lists its groups in, so the catalogue cannot reorder a surface the
    // user knows.
    QVector<KeyRow> groups;
    for (const KeyRow& row : mRows) {
        const bool known = std::any_of(groups.cbegin(), groups.cend(), [&row](const KeyRow& aGroup) {
            return aGroup.groupKey == row.groupKey;
        });
        if (!known)
            groups.push_back(row);
    }
    for (const KeyRow& group : groups) {
        commandcore::Category category;
        category.id = group.groupKey;
        category.title = group.group;
        mKeyCategories.push_back(category);
    }
    publishCategories();

    for (const KeyRow& row : mRows) {
        commandcore::CommandSpec spec;
        spec.id = idForLegacyKey(row.key);
        if (spec.id.isEmpty()) {
            // The key exists and the id table does not name it. Keep the row (so the
            // count still matches the table) and report it: an invented id here would
            // be a second, silent naming scheme.
            spec.id = row.key;
            mUnnamedRows.push_back(
                QStringLiteral("%1: the id table has no row for this key").arg(row.key)
            );
        }
        spec.title = row.label;
        spec.category = row.groupKey;
        // The hold keys: the three that must not run once per platform repeat (the list
        // MainWindow used to hard-code in `disallowedRepeats`). The policy is DATA on the
        // id row, beside the id and the menu command, so one row says everything about a
        // command and nothing re-derives it.
        if (const IdRow* named = rowForLegacyKey(row.key))
            spec.repeats = named->repeats;
        // No scopes: this application gates keys with one "an ImGui overlay has the
        // keyboard" test, which is a typing context (step A2), not a context stack.
        spec.scope = QString();
        // NO menu TAG any more. Until step A3 the key table's "SaveProject" and the
        // menu's "saveProject" were two id spaces, and `menu:saveProject` was how the
        // catalogue published the join. The menu row now names the catalogue id
        // itself (gui/MenuCommandTable.h), so the tag would be a third spelling of a
        // command that has one; the id table's third column stays as the record the
        // A3 gate cross-checks against that table.

        QString refusal;
        if (const auto chord = chordFor(row.defaultBinding, &refusal)) {
            spec.defaultChords.push_back(chord->text());
        } else {
            mUnrepresentableDefaults.push_back(
                QStringLiteral("%1 (%2): %3").arg(row.key, spec.id, refusal)
            );
        }
        mSpecs.push_back(spec);
        if (!mRegistry->addCommand(spec)) {
            // The registry refuses a blank or duplicate id. Report it here as well:
            // a spec the library did not take is a command the catalogue only looks
            // like it has.
            mUnnamedRows.push_back(
                QStringLiteral("%1: the registry refused the command (id '%2')").arg(row.key, spec.id)
            );
        }
    }

    // A rebuild drops every subscription and every menu-only spec: put the menu
    // commands back, so a caller may declare the menu before OR after its rows.
    if (mMenuDeclared)
        applyMenuCommands();
}

void CommandCatalogue::publishCategories() {
    mCategories = mKeyCategories;
    if (mMenuDeclared) {
        // The menu's categories the key table does not already name. file/edit are
        // both: the three shared commands carry them, so the same title wins twice and
        // there is exactly one entry per id.
        for (const MenuCategoryRow& row : menuCategories()) {
            const QString id = QString::fromLatin1(row.id);
            const bool known = std::any_of(
                mCategories.cbegin(), mCategories.cend(),
                [&id](const commandcore::Category& aCategory) { return aCategory.id == id; }
            );
            if (known)
                continue;
            commandcore::Category category;
            category.id = id;
            category.title = menuCategoryTitle(id);
            mCategories.push_back(category);
        }
    }
    if (mRegistry)
        mRegistry->setCategories(mCategories);
}

QStringList CommandCatalogue::setMenuCommands() {
    mMenuDeclared = true;
    publishCategories();
    applyMenuCommands();
    return mMenuProblems;
}

void CommandCatalogue::applyMenuCommands() {
    mMenuProblems.clear();
    mMenuSpecs.clear();
    if (!mRegistry)
        return;
    for (const MenuCommandRow& row : menuCommandRows()) {
        const QString id = QString::fromLatin1(row.id);
        const QString title = menuCommandTitle(id);
        if (row.sharedWithKeyTable) {
            // The key table declares this command (chords, repeats) and reads its
            // words from the same row: adding a second spec here would be the second
            // naming the migration exists to remove.
            if (!mRegistry->contains(id)) {
                mMenuProblems.push_back(
                    QStringLiteral("%1: the key table does not declare this shared command").arg(id)
                );
            }
            continue;
        }
        if (mRegistry->contains(id)) {
            mMenuProblems.push_back(
                QStringLiteral("%1: two declarations for one id (menu row and key table?)").arg(id)
            );
            continue;
        }
        commandcore::CommandSpec spec;
        spec.id = id;
        spec.title = title;
        spec.category = QString::fromLatin1(row.category);
        spec.checkable = row.checkable;
        // No key: a menu command with no chord is UNBOUND by default, which is a state
        // the library models (an empty default list), not a defect. The binding editor
        // (step A4) is what will offer it a key.
        spec.scope = QString();
        spec.repeats = true;
        mMenuSpecs.push_back(spec);
        if (!mRegistry->addCommand(spec)) {
            mMenuProblems.push_back(
                QStringLiteral("%1: the registry refused the menu command").arg(id)
            );
        }
    }
    // A rebuilt registry lost its subscribers; the menu bodies live here, so they are
    // re-installed with the same handler the key path uses.
    for (auto it = mMenuRuns.cbegin(); it != mMenuRuns.cend(); ++it) {
        const QString id = it.key();
        mRegistry->subscribe(id, [this, id]() { runById(id); });
    }
}

void CommandCatalogue::setMenuRun(const QString& aId, std::function<void()> aRun) {
    if (!mRegistry || !mRegistry->contains(aId)) {
        Q_ASSERT_X(false, "CommandCatalogue::setMenuRun", "the catalogue has no such command");
        return;
    }
    // A command the key table declares runs its key listeners; a second body here
    // would run two verbs on one activation.
    Q_ASSERT_X(legacyKeyForId(aId).isEmpty(),
               "CommandCatalogue::setMenuRun",
               "a shared command runs its key listeners");
    if (!legacyKeyForId(aId).isEmpty())
        return;
    mMenuRuns.insert(aId, std::move(aRun));
    mRegistry->subscribe(aId, [this, aId]() { runById(aId); });
}

void CommandCatalogue::runById(const QString& aId) {
    // The listeners the invoker ran - all of them, in registration order (several
    // widgets legitimately react to one key) - and then the menu's own body. Read at
    // DISPATCH time, so a listener registered after attach still runs, and so a
    // rebuilt registry does not leave a stale capture behind. A menu-only command has no
    // key row (an empty legacy key), so it reaches only its own body.
    const QString legacyKey = legacyKeyForId(aId);
    if (mMap && !legacyKey.isEmpty()) {
        if (const KeyCommandMap::KeyCommand* command = mMap->get(legacyKey)) {
            for (const auto& invoker : command->invokers)
                invoker();
        }
    }
    const auto menuRun = mMenuRuns.constFind(aId);
    if (menuRun != mMenuRuns.cend())
        menuRun.value()();
}

void CommandCatalogue::releaseById(const QString& aId) {
    const QString legacyKey = legacyKeyForId(aId);
    if (!mMap || legacyKey.isEmpty())
        return;
    if (const KeyCommandMap::KeyCommand* command = mMap->get(legacyKey)) {
        for (const auto& releaser : command->releasers)
            releaser();
    }
}

QStringList CommandCatalogue::auditLines() const {
    return mRegistry ? mRegistry->auditLines() : QStringList();
}

void CommandCatalogue::attach(KeyCommandMap& aMap) {
    mMap = &aMap;
    if (!mRegistry)
        return;
    for (const KeyRow& row : mRows) {
        const QString id = idForLegacyKey(row.key);
        if (id.isEmpty())
            continue;
        if (!aMap.get(row.key))
            continue;
        // One subscriber per command, running the listeners the invoker ran (see
        // runById). releaseById keeps the held-key releasers attached to the key that
        // armed them.
        mRegistry->subscribe(id, [this, id]() { runById(id); }, [this, id]() { releaseById(id); });
    }
    // A menu body registered before attach was subscribed by setMenuRun; attach must
    // not drop it, and setMenuRun must not drop a key release. Both handlers are the
    // same runById, and a menu-only id has no key row, so nobody is double-bound.
    for (auto it = mMenuRuns.cbegin(); it != mMenuRuns.cend(); ++it) {
        const QString id = it.key();
        mRegistry->subscribe(id, [this, id]() { runById(id); });
    }
    // NO binding publish here (step A5): the store is the authority, loadBindings has
    // already applied it, and re-deriving overrides from a table the application no
    // longer writes would revert a menu-only command's key on the next start.
}

commandcore::LoadReport CommandCatalogue::loadBindings(QSettings& aSettings, KeyCommandMap& aMap) {
    if (!mRegistry)
        return {};
    if (!mBindingStore)
        mBindingStore.reset(new commandcore::BindingStore);
    // The SAME file [keybindings] has always lived in (IniFormat, not the NativeFormat
    // .conf every other setting uses): the migration reads one file, so the new group
    // must be written there. The group is the library's default; naming it makes the
    // schema obvious in the file.
    mBindingStore->setSettings(&aSettings);
    mBindingStore->setGroup(QStringLiteral("commands"));
    mBindingStore->setApplicationKey(QStringLiteral("AnimeEffects"));
    mBindingStore->setIdMigrations(migrations());

    // The one-time legacy reader, built from the same settings file. Its refusal
    // companion is what lets the store report a two-key entry with its id and reason
    // instead of dropping it silently - a sequence has no chord form, and step A4
    // established that the table, not this store, is where such an entry lives.
    aSettings.beginGroup(QStringLiteral("keybindings"));
    const LegacyBindings legacy = LegacyBindings::read(aSettings);
    aSettings.endGroup();
    mBindingStore->setLegacyImport(legacy.importFunction(), legacy.refusalFunction());

    const commandcore::LoadReport report = mBindingStore->load(mRegistry.get());

    // The migration's losses and the load's own reports, once, where a user's log can
    // find them. A dropped binding is never silent (the LegacyBindings rule) - but this
    // is the FIRST launch's report: after the store exists the old group is not read as
    // bindings any more (the table still reads it for a two-key sequence), so repeating
    // its refusals on every start would describe a migration that is not happening.
    if (report.storeVersion == 0) {
        for (const QString& line : legacy.dropped())
            qWarning().noquote() << "keybindings:" << line;
    }
    for (const QString& line : report.migratedIds)
        qInfo().noquote() << "command bindings: id renamed:" << line;
    for (const QString& line : report.unparseable)
        qWarning().noquote() << "command bindings: not a chord:" << line;
    for (const QString& id : report.unknownCommandIds)
        qWarning().noquote() << "command bindings: no such command:" << id;
    for (const QString& line : report.conflicts)
        qWarning().noquote() << "command bindings:" << line;

    // First launch on the store: write back what was just imported, so [commands]
    // exists from now on. That schema key - not the presence of the overrides group -
    // is what makes the legacy import run exactly once: a user who resets their last
    // rebind leaves the group empty, and a second import would resurrect the old keys.
    if (report.storeVersion == 0)
        mBindingStore->saveAll(*mRegistry);

    applyStoredBindings(aMap);
    return report;
}

int CommandCatalogue::saveEditedBindings(const QHash<QString, QVector<commandcore::Chord>>& aBefore) {
    if (!mBindingStore || !mRegistry)
        return 0;
    const QHash<QString, QVector<commandcore::Chord>> now = mRegistry->overrides();
    int saved = 0;
    for (auto it = now.cbegin(); it != now.cend(); ++it) {
        if (aBefore.contains(it.key()) && aBefore.value(it.key()) == it.value())
            continue;
        mBindingStore->save(it.key(), *mRegistry);
        ++saved;
    }
    for (auto it = aBefore.cbegin(); it != aBefore.cend(); ++it) {
        if (now.contains(it.key()))
            continue;
        // Back to the shipped default: the entry has to go, or a default that moves in
        // a later release could never reach this command again.
        mBindingStore->save(it.key(), *mRegistry);
        ++saved;
    }
    return saved;
}

void CommandCatalogue::applyStoredBindings(KeyCommandMap& aMap) {
    if (!mRegistry)
        return;
    const QStringList stored = mBindingStore ? mBindingStore->storedIds() : QStringList();
    QHash<QString, QVector<commandcore::Chord>> overrides = mRegistry->overrides();
    bool addedSequence = false;
    for (auto* command : aMap.commands()) {
        const QString id = idForLegacyKey(command->key);
        if (id.isEmpty())
            continue;
        // A two-key entry has no chord form, so the store cannot hold it: the table is
        // its home. Publish the id as explicitly unbound (the first key falls through)
        // unless the store has an entry, in which case the store is authoritative.
        if (!stored.contains(id) && command->binding.hasSubKeyCode()) {
            if (!overrides.contains(id) || !overrides.value(id).isEmpty()) {
                overrides.insert(id, QVector<commandcore::Chord>());
                addedSequence = true;
            }
            continue;
        }
        const QVector<commandcore::Binding> inForce = mRegistry->bindings(id);
        command->binding = inForce.isEmpty() ? ctrl::KeyBinding()
                                             : bindingFor(inForce.constFirst().chord);
    }
    if (addedSequence)
        mRegistry->setOverrides(overrides);
    aMap.refreshSubKeyCommands();
}

int CommandCatalogue::applyEditedBindings(
    const QHash<QString, QVector<commandcore::Chord>>& aBefore, KeyCommandMap& aMap
) {
    if (!mRegistry)
        return 0;
    const QHash<QString, QVector<commandcore::Chord>> now = mRegistry->overrides();
    int rewritten = 0;
    for (const KeyRow& row : mRows) {
        const QString id = idForLegacyKey(row.key);
        if (id.isEmpty())
            continue;
        KeyCommandMap::KeyCommand* command = aMap.get(row.key);
        if (!command)
            continue;
        // UNCHANGED: `contains` on both sides, because an absent entry (the shipped
        // chord applies) and an engaged EMPTY list (explicitly unbound, which is how a
        // two-key entry is published) are different statements with the same value.
        if (aBefore.contains(id) == now.contains(id) && aBefore.value(id) == now.value(id))
            continue;

        const QVector<commandcore::Binding> inForce = mRegistry->bindings(id);
        if (inForce.isEmpty()) {
            command->binding = ctrl::KeyBinding();
        } else {
            command->binding = bindingFor(inForce.constFirst().chord);
        }
        ++rewritten;
    }
    return rewritten;
}

QStringList CommandCatalogue::validationLines() const {
    return mRegistry ? mRegistry->validationLines() : QStringList();
}

//-------------------------------------------------------------------------------------------------
LegacyBindings LegacyBindings::read(const QSettings& aKeybindingsGroup) {
    LegacyBindings read;

    const QStringList keys = aKeybindingsGroup.childKeys();
    for (const QString& legacyKey : keys) {
        ++read.mStoredEntries;
        const QString id = CommandCatalogue::idForLegacyKey(legacyKey);
        // The same QSettings round trip the table's reader handles: a quoted string is a
        // QString, an unquoted comma value is a QStringList whose toString() is empty.
        // Both are the int triple this format stores, so both travel.
        const QVariant stored = aKeybindingsGroup.value(legacyKey);
        const QString raw = stored.typeId() == QMetaType::QStringList
                                ? stored.toStringList().join(QLatin1Char(','))
                                : stored.toString();
        const QString named = id.isEmpty()
            ? legacyKey
            : legacyKey + QStringLiteral(" (") + id + QStringLiteral(")");

        if (id.isEmpty()) {
            // A key from a release that had commands this one does not. Nothing can
            // carry it forward, and inventing a command for it would be worse than
            // saying so.
            read.mDropped.push_back(
                named + QStringLiteral(": no command holds this key, stored '") + raw
                + QStringLiteral("'")
            );
            continue;
        }
        if (raw.trimmed().isEmpty()) {
            // The application has always treated an entry it cannot read as "the
            // shipped default applies", so this is a report, not a loss.
            read.mRefused.insert(id, QStringLiteral("empty value, so the shipped default applies"));
            read.mDropped.push_back(
                named + QStringLiteral(": empty value, so the shipped default applies")
            );
            continue;
        }

        ctrl::KeyBinding binding;
        binding.setSerialValue(raw);
        QString refusal;
        const auto chord = CommandCatalogue::chordFor(binding, &refusal);
        if (!chord) {
            read.mRefused.insert(id, refusal);
            read.mDropped.push_back(named + QStringLiteral(": ") + refusal + QStringLiteral(", stored '")
                                    + raw + QStringLiteral("'"));
            continue;
        }
        read.mChords.insert(id, QVector<commandcore::Chord>{*chord});
        read.mMigrated.push_back(legacyKey + QStringLiteral(" -> ") + id);
    }
    return read;
}

commandcore::BindingStore::LegacyImport LegacyBindings::importFunction() const {
    // By value: BindingStore keeps the function, not this object.
    const QHash<QString, QVector<commandcore::Chord>> chords = mChords;
    return [chords](const QString& aId) -> std::optional<QVector<commandcore::Chord>> {
        const auto found = chords.constFind(aId);
        if (found == chords.cend())
            return std::nullopt;
        return found.value();
    };
}

commandcore::BindingStore::LegacyRefusal LegacyBindings::refusalFunction() const {
    // By value for the same reason as the import. An id with no refusal answers empty,
    // which the store reads as "the old file had no entry here".
    const QHash<QString, QString> refused = mRefused;
    return [refused](const QString& aId) { return refused.value(aId); };
}

} // namespace gui
