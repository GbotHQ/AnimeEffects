// THE COMMAND CATALOGUE'S COMPLETENESS GATE (command-core migration, step A1).
//
// The application is about to stop owning its key table's *rules* and keep only its
// rows: command-core's catalogue replaces gui::KeyCommandMap as the source of truth
// for bindings in the steps after this one. The two tables have to agree perfectly
// before that happens, and the stored keybindings have to survive a rename of every
// id, or the first thing a user notices is that their keys are gone.
//
// So this file asks four questions, each of which a previous release answered "no"
// somewhere:
//
//   [1] the two tables name the same commands, walked in BOTH directions, with ids
//       that are kebab-case, unique and stable under a round trip;
//   [2] every default chord is one commandcore::Chord::fromString parses AND prints
//       back to the same text. A chord Qt cannot parse is a key that is advertised
//       and never fires - the defect this migration exists to remove (Qt parses
//       "Ctrl+PageUp" into Qt::Key_unknown and prints nothing). The negative control
//       below proves the check can fail;
//   [3] the library's own validation of the catalogue is clean: no unparseable
//       default, no chord owned by two commands, no unknown category;
//   [4] a synthetic OLD INI (group "keybindings", the int-triple format this
//       application has written since the format existed) travels through
//       BindingStore::LegacyImport and IdMigration with every entry accounted for:
//       applied under its new id, or reported in dropped() with the id it belonged
//       to and the reason. Nothing may be dropped quietly, and a save after the
//       migration may not lose what the load just carried across.
//
// harness: Qt Test (a QApplication for the widget the key table hangs from;
// initTestCase builds the one map/catalogue pair the five questions share), one
// slot per question. QTEST_MAIN constructs the application.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/command_catalogue
#include <QTest>

#include <QApplication>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QWidget>

#include <memory>

#include "commandcore/chord.h"
#include "commandcore/registry.h"
#include "commandcore/store.h"

#include "ctrl/KeyBinding.h"
#include "gui/CommandCatalogue.h"
#include "gui/KeyCommandMap.h"
#include "gui/KeyRow.h"

namespace {

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

void section(const QString& aTitle) {
    QTextStream(stdout) << "\n-- " << aTitle << "\n";
}

QStringList textsOf(const QVector<commandcore::Chord>& aChords) {
    QStringList texts;
    for (const commandcore::Chord& chord : aChords)
        texts.push_back(chord.text());
    return texts;
}

// [1] Both directions, because each one alone misses half the failure: a map key with
// no catalogue id is a binding that will be lost, and a catalogue id with no map row
// is a command whose chords nothing can maintain.
void testTablesAgree(const gui::KeyCommandMap& aMap, const gui::CommandCatalogue& aCatalogue) {
    section(QStringLiteral("[1] KeyCommandMap's table and the catalogue name the same commands"));

    const auto& commands = aMap.commands();
    const auto& specs = aCatalogue.specs();
    QTextStream(stdout) << "      commands in KeyCommandMap: " << commands.size()
                        << ", specs in the catalogue: " << specs.size()
                        << ", id rows: " << gui::CommandCatalogue::migrations().size() << "\n";

    check(commands.size() == specs.size(),
          QStringLiteral("the two tables hold the same number of commands (%1 vs %2)")
              .arg(commands.size())
              .arg(specs.size()));

    // Forward: every key the table ships is in the catalogue, with the map's own
    // title and group token (not a copy that can drift).
    int mappedForward = 0;
    for (const auto* command : commands) {
        const QString id = gui::CommandCatalogue::idForLegacyKey(command->key);
        if (id.isEmpty()) {
            check(false, QStringLiteral("'%1' has no catalogue id").arg(command->key));
            continue;
        }
        const commandcore::CommandSpec* spec = nullptr;
        for (const auto& candidate : specs) {
            if (candidate.id == id)
                spec = &candidate;
        }
        if (!spec) {
            check(false, QStringLiteral("'%1' maps to '%2', which the catalogue lacks").arg(command->key, id));
            continue;
        }
        ++mappedForward;
        check(spec->title == command->label,
              QStringLiteral("'%1': the title is the table's label ('%2')").arg(id, command->label));
        check(spec->category == command->groupKey,
              QStringLiteral("'%1': the category is the table's group token ('%2')").arg(id, command->groupKey));
    }
    check(mappedForward == commands.size(),
          QStringLiteral("every table key resolved to a catalogue command (%1 of %2)")
              .arg(mappedForward)
              .arg(commands.size()));

    // Backward: every catalogue id belongs to a shipped key, and the id table is a
    // bijection - no two commands share an id, and a round trip is the identity.
    int mappedBackward = 0;
    for (const auto& spec : specs) {
        const QString key = gui::CommandCatalogue::legacyKeyForId(spec.id);
        if (key.isEmpty()) {
            check(false, QStringLiteral("'%1' does not name a shipped key").arg(spec.id));
            continue;
        }
        const gui::KeyCommandMap::KeyCommand* command = aMap.get(key);
        if (!command) {
            check(false, QStringLiteral("'%1' names '%2', which the map does not ship").arg(spec.id, key));
            continue;
        }
        ++mappedBackward;
        check(gui::CommandCatalogue::idForLegacyKey(key) == spec.id,
              QStringLiteral("'%1' round-trips back to itself").arg(spec.id));
    }
    check(mappedBackward == specs.size(),
          QStringLiteral("every catalogue command resolved to a shipped key (%1 of %2)")
              .arg(mappedBackward)
              .arg(specs.size()));

    // The categories: one per group, ids untranslated, ids distinct.
    const auto& categories = aCatalogue.categories();
    QStringList categoryIds;
    for (const auto& category : categories) {
        categoryIds.push_back(category.id);
        check(!category.id.isEmpty() && !category.title.isEmpty(),
              QStringLiteral("category '%1' has an id and a title ('%2')").arg(category.id, category.title));
    }
    // Since step A3 the three commands a menu row shares with the key table group where
    // their MENU shows them (Edit, Edit, File) instead of a catch-all "General", and
    // Hide/Show docks - the only row that kept that group alive - is a View action.
    // The order is first appearance in the table, which is the order the key-bindings
    // form lists its tabs in.
    check(categoryIds == QStringList({QStringLiteral("edit"), QStringLiteral("file"),
                                      QStringLiteral("timeline"), QStringLiteral("view"),
                                      QStringLiteral("tools")}),
          QStringLiteral("the categories are the table's five groups, in first-appearance order: %1")
              .arg(categoryIds.join(QStringLiteral(", "))));
    check(!categoryIds.contains(QString()), QStringLiteral("no category id is empty"));

    // Ids are lower-case kebab: the one naming rule of the union model. A settings
    // key is case-insensitive on Windows, so a capital letter here is a bug waiting
    // for a Windows user.
    const QRegularExpression kebab(QStringLiteral("^[a-z0-9]+(-[a-z0-9]+)*$"));
    QStringList ids;
    for (const auto& spec : specs) {
        check(kebab.match(spec.id).hasMatch(), QStringLiteral("'%1' is kebab-case").arg(spec.id));
        check(!ids.contains(spec.id), QStringLiteral("'%1' is used once").arg(spec.id));
        ids.push_back(spec.id);
    }
    check(ids.size() == specs.size(), QStringLiteral("every command id is unique"));

    check(aCatalogue.unnamedRows().isEmpty(),
          QStringLiteral("no shipped key lacks an id row: %1").arg(aCatalogue.unnamedRows().join(QStringLiteral("; "))));
    check(aCatalogue.unrepresentableDefaults().isEmpty(),
          QStringLiteral("no shipped default lacks a chord form: %1")
              .arg(aCatalogue.unrepresentableDefaults().join(QStringLiteral("; "))));
}

// [2] The default chords, through the library's parser and back.
void testDefaultsParse(const gui::KeyCommandMap& aMap, const gui::CommandCatalogue& aCatalogue) {
    section(QStringLiteral("[2] every default chord parses through commandcore::Chord::fromString"));

    // The control first: if this ever becomes representable, the gate below stops
    // proving anything and this check says so.
    const bool unknownRefused = !commandcore::Chord::fromString(QStringLiteral("Ctrl+PageUp")).has_value();
    check(unknownRefused, QStringLiteral("control: a spelling Qt cannot parse is refused ('Ctrl+PageUp')"));
    const bool knownAccepted = commandcore::Chord::fromString(QStringLiteral("Ctrl+F10")).has_value();
    check(knownAccepted, QStringLiteral("control: a spelling Qt knows is accepted ('Ctrl+F10')"));

    int parsed = 0;
    for (const auto& spec : aCatalogue.specs()) {
        const QString key = gui::CommandCatalogue::legacyKeyForId(spec.id);
        const auto* command = aMap.get(key);
        if (!command || spec.defaultChords.isEmpty()) {
            check(false, QStringLiteral("'%1' has no default chord to parse").arg(spec.id));
            continue;
        }
        // One chord per key today: the table has no alternates and no bare
        // "unbound by default" row, so anything else is a change this gate must see.
        check(spec.defaultChords.size() == 1,
              QStringLiteral("'%1' ships exactly one default chord (%2)").arg(spec.id).arg(spec.defaultChords.size()));

        const QString text = spec.defaultChords.first();
        const auto chord = commandcore::Chord::fromString(text);
        if (!chord) {
            check(false, QStringLiteral("'%1': default '%2' names no key Qt can bind").arg(spec.id, text));
            continue;
        }
        // The settings file carries text(), so a chord must print back to the text it
        // was parsed from: a mismatch would survive a save but not a load.
        check(chord->text() == text,
              QStringLiteral("'%1': '%2' prints back as itself ('%3')").arg(spec.id, text, chord->text()));
        // And it is the SAME chord the application's own table ships, not merely a
        // parseable one.
        const auto expected = gui::CommandCatalogue::chordFor(command->defaultBinding);
        check(expected.has_value() && *expected == *chord,
              QStringLiteral("'%1': the default is the table's binding ('%2')")
                  .arg(spec.id, expected ? expected->text() : QStringLiteral("<none>")));
        ++parsed;
    }
    check(parsed == aCatalogue.specs().size(),
          QStringLiteral("every default chord parsed (%1 of %2)").arg(parsed).arg(aCatalogue.specs().size()));
}

// [3] The library's opinion of the whole catalogue.
void testCatalogueValidates(gui::CommandCatalogue& aCatalogue) {
    section(QStringLiteral("[3] the library validates the catalogue"));

    commandcore::Registry* registry = aCatalogue.registry();
    check(registry != nullptr, QStringLiteral("the catalogue holds a registry"));
    if (!registry)
        return;
    check(registry->count() == aCatalogue.specs().size(),
          QStringLiteral("every spec was accepted (%1 of %2)")
              .arg(registry->count())
              .arg(aCatalogue.specs().size()));

    const commandcore::ValidationReport report = registry->validate();
    check(report.badIds.isEmpty(), QStringLiteral("no bad or duplicate command id"));
    check(report.unknownCategories.isEmpty(),
          QStringLiteral("no unknown category: %1").arg(report.unknownCategories.join(QStringLiteral("; "))));
    check(report.unparseableDefaults.isEmpty(),
          QStringLiteral("no unparseable default: %1").arg(report.unparseableDefaults.join(QStringLiteral("; "))));
    check(report.defaultDuplicates.isEmpty(),
          QStringLiteral("no default chord owned twice: %1").arg(report.defaultDuplicates.join(QStringLiteral("; "))));
    check(report.ok(), QStringLiteral("validate() is clean"));
    check(registry->auditLines().isEmpty(),
          QStringLiteral("the effective map has no conflict: %1").arg(registry->auditLines().join(QStringLiteral("; "))));

    // The library's effective chords for a shipped command are its default: nothing
    // is unbound and nothing has an override before a store is loaded.
    check(!registry->isUnbound(QStringLiteral("save-project")),
          QStringLiteral("'save-project' ships bound"));
    check(!registry->hasOverride(QStringLiteral("save-project")),
          QStringLiteral("a fresh catalogue has no override for 'save-project'"));
    check(registry->chordTexts(QStringLiteral("save-project"))
              == QStringList({QStringLiteral("Ctrl+S")}),
          QStringLiteral("'save-project' is Ctrl+S: %1")
              .arg(registry->chordTexts(QStringLiteral("save-project")).join(QStringLiteral(", "))));
}

// The synthetic old INI: every shipped key with its shipped value, plus the four ways
// an entry can fail to travel. A user who never edited anything is the strongest
// oracle available, because the expected answer for all 32 entries is the default the
// table already states.
struct LegacyFixture {
    QTemporaryDir dir;
    QString path;
    int storedEntries = 0;
    QHash<QString, QString> expectedChordByNewId; // id -> portable text the user should keep
    QStringList expectDroppedKeys;                // old keys (or a key no command has)
};

std::unique_ptr<LegacyFixture> writeLegacyFixture(const gui::KeyCommandMap& aMap) {
    auto fixture = std::make_unique<LegacyFixture>();
    if (!fixture->dir.isValid()) {
        check(false, QStringLiteral("a temporary directory for the synthetic INI"));
        return {};
    }
    fixture->path = fixture->dir.filePath(QStringLiteral("AnimeEffects-test.ini"));
    QSettings settings(fixture->path, QSettings::IniFormat);
    settings.beginGroup(QStringLiteral("keybindings"));

    for (const auto* command : aMap.commands()) {
        const QString id = gui::CommandCatalogue::idForLegacyKey(command->key);
        const QString defaultText = gui::CommandCatalogue::chordFor(command->defaultBinding)
                                        ? gui::CommandCatalogue::chordFor(command->defaultBinding)->text()
                                        : QString();
        if (command->key == QLatin1String("SaveProject")) {
            // One genuine user edit: F2 instead of Ctrl+S. It has to arrive as F2, not
            // as the default with the rename looking successful.
            settings.setValue(command->key, ctrl::KeyBinding(Qt::Key_F2).serialValue());
            fixture->expectedChordByNewId.insert(id, commandcore::Chord(Qt::Key_F2, Qt::NoModifier).text());
        } else if (command->key == QLatin1String("ToggleDocks")) {
            // A two-key binding: "Ctrl+Q then P". The old format could express it; a
            // chord cannot, so it must be REPORTED, never silently reduced to Ctrl+Q.
            settings.setValue(
                command->key, ctrl::KeyBinding(Qt::Key_Q, Qt::ControlModifier, Qt::Key_P).serialValue()
            );
            fixture->expectDroppedKeys.push_back(command->key);
        } else if (command->key == QLatin1String("PlayPause")) {
            settings.setValue(command->key, QStringLiteral("nonsense,1,-1"));
            fixture->expectDroppedKeys.push_back(command->key);
        } else if (command->key == QLatin1String("InvertMask")) {
            settings.setValue(command->key, QString());
            fixture->expectDroppedKeys.push_back(command->key);
        } else {
            settings.setValue(command->key, command->defaultBinding.serialValue());
            fixture->expectedChordByNewId.insert(id, defaultText);
        }
        ++fixture->storedEntries;
    }
    // A key from a release that had a command this one does not.
    settings.setValue(QStringLiteral("QwertySurprise"), ctrl::KeyBinding(Qt::Key_F9).serialValue());
    fixture->expectDroppedKeys.push_back(QStringLiteral("QwertySurprise"));
    ++fixture->storedEntries;

    settings.endGroup();
    settings.sync();
    return fixture;
}

// [4] The rename, through the store's own LegacyImport seam.
void testLegacyStoreSurvives(const gui::KeyCommandMap& aMap, gui::CommandCatalogue& aCatalogue, const QVector<gui::KeyRow>& aRows) {
    section(QStringLiteral("[4] the stored [keybindings] group survives the rename"));

    auto fixture = writeLegacyFixture(aMap);
    if (!fixture)
        return;

    QSettings legacy(fixture->path, QSettings::IniFormat);
    legacy.beginGroup(QStringLiteral("keybindings"));
    const gui::LegacyBindings read = gui::LegacyBindings::read(legacy);
    legacy.endGroup();

    QTextStream(stdout) << "      stored entries: " << read.storedEntries() << ", migrated: "
                        << read.migrated().size() << ", dropped: " << read.dropped().size() << "\n";

    // Nothing vanished: every stored entry is in exactly one of the two lists.
    check(read.storedEntries() == fixture->storedEntries,
          QStringLiteral("the reader saw every stored entry (%1 of %2)")
              .arg(read.storedEntries())
              .arg(fixture->storedEntries));
    check(read.chords().size() + read.dropped().size() == read.storedEntries(),
          QStringLiteral("applied + dropped account for every entry (%1 + %2 = %3)")
              .arg(read.chords().size())
              .arg(read.dropped().size())
              .arg(read.storedEntries()));

    // Every shipped key is accounted for by name, in one list or the other.
    int accounted = 0;
    for (const auto* command : aMap.commands()) {
        const QString id = gui::CommandCatalogue::idForLegacyKey(command->key);
        const bool migrated = read.migrated().contains(command->key + QStringLiteral(" -> ") + id);
        bool dropped = false;
        for (const QString& line : read.dropped()) {
            if (line.startsWith(command->key + QLatin1Char(':'))
                || line.startsWith(command->key + QStringLiteral(" ("))) {
                dropped = true;
            }
        }
        if (migrated == dropped) {
            check(false, QStringLiteral("'%1' is in exactly one list (migrated=%2, dropped=%3)")
                             .arg(command->key, migrated ? QStringLiteral("yes") : QStringLiteral("no"),
                                  dropped ? QStringLiteral("yes") : QStringLiteral("no")));
            continue;
        }
        ++accounted;
    }
    check(accounted == aMap.commands().size(),
          QStringLiteral("every shipped key is accounted for (%1 of %2)").arg(accounted).arg(aMap.commands().size()));

    // Each dropped line names its id and its reason: a log line a user can act on.
    check(read.dropped().size() == fixture->expectDroppedKeys.size(),
          QStringLiteral("exactly the four unrepresentable entries were dropped (%1 of %2)")
              .arg(read.dropped().size())
              .arg(fixture->expectDroppedKeys.size()));
    bool twoKeyNamesId = false;
    bool twoKeyNamesReason = false;
    bool unknownNamesItself = false;
    for (const QString& line : read.dropped()) {
        if (line.startsWith(QStringLiteral("ToggleDocks (toggle-docks)"))) {
            twoKeyNamesId = true;
            twoKeyNamesReason = line.contains(QStringLiteral("two keys"));
        }
        if (line.startsWith(QStringLiteral("QwertySurprise")))
            unknownNamesItself = line.contains(QStringLiteral("QwertySurprise"));
    }
    check(twoKeyNamesId, QStringLiteral("a two-key binding is reported with its new id"));
    check(twoKeyNamesReason, QStringLiteral("a two-key binding is reported with its reason"));
    check(unknownNamesItself, QStringLiteral("a key no command holds is reported by name"));

    // The values themselves: the user's F2 and every untouched default.
    int valueChecks = 0;
    for (auto it = fixture->expectedChordByNewId.cbegin(); it != fixture->expectedChordByNewId.cend(); ++it) {
        const auto chords = read.chords().value(it.key());
        const QStringList texts = textsOf(chords);
        if (texts != QStringList({it.value()})) {
            check(false, QStringLiteral("'%1': expected '%2', read '%3'")
                             .arg(it.key(), it.value(), texts.join(QStringLiteral(", "))));
            continue;
        }
        ++valueChecks;
    }
    check(valueChecks == fixture->expectedChordByNewId.size(),
          QStringLiteral("every translated entry kept its binding (%1 of %2)")
              .arg(valueChecks)
              .arg(fixture->expectedChordByNewId.size()));
    check(read.chords().value(QStringLiteral("save-project")) == QVector<commandcore::Chord>{commandcore::Chord(Qt::Key_F2, Qt::NoModifier)},
          QStringLiteral("'save-project' arrives as the user's F2"));
    check(!read.chords().contains(QStringLiteral("toggle-docks")),
          QStringLiteral("'toggle-docks' was not reduced to the first key of its two-key binding"));

    // ---- through the store ----------------------------------------------------
    const QString storePath = fixture->dir.filePath(QStringLiteral("AnimeEffects-store.ini"));
    QSettings storeSettings(storePath, QSettings::IniFormat);
    commandcore::BindingStore bindingStore;
    bindingStore.setSettings(&storeSettings);
    bindingStore.setApplicationKey(QStringLiteral("AnimeEffects/test"));
    bindingStore.setIdMigrations(gui::CommandCatalogue::migrations());
    bindingStore.setLegacyImport(read.importFunction());

    commandcore::Registry* registry = aCatalogue.registry();
    const commandcore::LoadReport report = bindingStore.load(registry);
    QTextStream(stdout) << "      load report: unknown ids " << report.unknownCommandIds.size()
                        << ", unparseable " << report.unparseable.size() << ", conflicts "
                        << report.conflicts.size() << "\n";
    check(report.unknownCommandIds.isEmpty(),
          QStringLiteral("the store recognises every imported id: %1")
              .arg(report.unknownCommandIds.join(QStringLiteral(", "))));
    check(report.unparseable.isEmpty(),
          QStringLiteral("the store could parse every imported chord: %1")
              .arg(report.unparseable.join(QStringLiteral("; "))));
    check(report.conflicts.isEmpty(),
          QStringLiteral("the imported bindings do not collide: %1").arg(report.conflicts.join(QStringLiteral("; "))));
    check(report.ok(), QStringLiteral("the load report is clean"));

    // The EFFECTIVE binding is what the user sees, and it has to be the one the file
    // named. The store keeps only what differs from the shipped default (its own
    // rule, and the reason a default that moves in a later release still reaches a
    // user who never edited it), so of the 29 entries read here exactly one - the
    // user's F2 - must survive as an override and the other 28 resolve to the same
    // text through their defaults.
    int effective = 0;
    for (auto it = fixture->expectedChordByNewId.cbegin(); it != fixture->expectedChordByNewId.cend(); ++it) {
        if (registry->chordTexts(it.key()) != QStringList({it.value()})) {
            check(false, QStringLiteral("'%1': the registry holds '%2', expected '%3'")
                             .arg(it.key(), registry->chordTexts(it.key()).join(QStringLiteral(", ")), it.value()));
            continue;
        }
        ++effective;
    }
    check(effective == fixture->expectedChordByNewId.size(),
          QStringLiteral("the registry holds every translated binding (%1 of %2)")
              .arg(effective)
              .arg(fixture->expectedChordByNewId.size()));
    check(registry->hasOverride(QStringLiteral("save-project")),
          QStringLiteral("the one edited binding is an override"));
    check(!registry->hasOverride(QStringLiteral("toggle-docks")),
          QStringLiteral("a dropped binding did not leave a partial override"));

    // An entry equal to the shipped default is NOT kept as an override: it would pin
    // the current default forever, which is the opposite of what an overrides-only
    // store is for.
    check(!registry->hasOverride(QStringLiteral("undo")),
          QStringLiteral("a stored value equal to the default is not kept as an override"));

    // A save after the migration must not eat what the load carried: the whole
    // migration is pointless if the next edit rewrites the store from defaults.
    bindingStore.saveAll(*registry);
    storeSettings.sync();

    QSettings reread(storePath, QSettings::IniFormat);
    reread.beginGroup(QStringLiteral("commands"));
    check(reread.value(QStringLiteral("schema")).toInt() == 1, QStringLiteral("the store writes its schema"));
    reread.beginGroup(QStringLiteral("overrides"));
    const QStringList storedIds = reread.childKeys();
    QHash<QString, QString> storedTexts;
    for (const QString& id : storedIds)
        storedTexts.insert(id, reread.value(id).toString());
    reread.endGroup();
    reread.endGroup();

    check(storedIds == QStringList({QStringLiteral("save-project")}),
          QStringLiteral("the store writes only the difference: %1").arg(storedIds.join(QStringLiteral(", "))));
    QStringList oldStyleIds;
    for (auto it = storedTexts.cbegin(); it != storedTexts.cend(); ++it) {
        if (gui::CommandCatalogue::legacyKeyForId(it.key()).isEmpty())
            oldStyleIds.push_back(it.key());
    }
    check(oldStyleIds.isEmpty(),
          QStringLiteral("the store holds new ids only: %1").arg(oldStyleIds.join(QStringLiteral(", "))));
    check(storedTexts.value(QStringLiteral("save-project")) == QStringLiteral("F2"),
          QStringLiteral("the saved 'save-project' is F2, not the default: '%1'")
              .arg(storedTexts.value(QStringLiteral("save-project"))));

    // Reading the saved store back must land the same bindings - the round trip a
    // second launch performs.
    gui::CommandCatalogue second;
    second.setRows(aRows);
    QSettings secondSettings(storePath, QSettings::IniFormat);
    commandcore::BindingStore secondStore;
    secondStore.setSettings(&secondSettings);
    secondStore.setIdMigrations(gui::CommandCatalogue::migrations());
    const commandcore::LoadReport secondReport = secondStore.load(second.registry());
    check(secondReport.storeVersion == 1, QStringLiteral("the second load reads the new schema"));
    check(second.registry()->chordTexts(QStringLiteral("save-project")) == QStringList({QStringLiteral("F2")}),
          QStringLiteral("a reload finds F2 on 'save-project'"));
    int reloaded = 0;
    for (auto it = fixture->expectedChordByNewId.cbegin(); it != fixture->expectedChordByNewId.cend(); ++it) {
        if (second.registry()->chordTexts(it.key()) == QStringList({it.value()}))
            ++reloaded;
    }
    check(reloaded == fixture->expectedChordByNewId.size(),
          QStringLiteral("a reload finds every binding (%1 of %2)")
              .arg(reloaded)
              .arg(fixture->expectedChordByNewId.size()));

    // And the old group is still there: a downgrade to the previous release has to
    // find its own settings, which is why the migrating release never deletes it.
    QSettings legacyStill(fixture->path, QSettings::IniFormat);
    legacyStill.beginGroup(QStringLiteral("keybindings"));
    check(legacyStill.childKeys().size() == fixture->storedEntries,
          QStringLiteral("the legacy group still holds every entry for a downgrade (%1 of %2)")
              .arg(legacyStill.childKeys().size())
              .arg(fixture->storedEntries));
    legacyStill.endGroup();
}

// [5] The rename as the STORE sees it: a file that already has the new group, but
// with the old ids in it (what a first migration attempt, or a hand-written file,
// looks like). This is the path IdMigration exists for, and the store must account
// for ids it cannot resolve instead of dropping them.
void testStoreIdMigration(const QVector<gui::KeyRow>& aRows) {
    section(QStringLiteral("[5] IdMigration renames ids already stored under the new group"));

    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("preexisting.ini"));
    {
        QSettings settings(path, QSettings::IniFormat);
        settings.beginGroup(QStringLiteral("commands"));
        settings.setValue(QStringLiteral("schema"), 1);
        settings.beginGroup(QStringLiteral("overrides"));
        settings.setValue(QStringLiteral("SaveProject"), QStringLiteral("F2"));
        settings.setValue(QStringLiteral("MoveCanvas"), QStringLiteral("F3"));
        settings.setValue(QStringLiteral("QwertySurprise"), QStringLiteral("F4"));
        settings.endGroup();
        settings.endGroup();
        settings.sync();
    }

    gui::CommandCatalogue catalogue;
    catalogue.setRows(aRows);
    QSettings settings(path, QSettings::IniFormat);
    commandcore::BindingStore store;
    store.setSettings(&settings);
    store.setIdMigrations(gui::CommandCatalogue::migrations());
    const commandcore::LoadReport report = store.load(catalogue.registry());

    check(report.storeVersion == 1, QStringLiteral("the pre-existing store's schema is read"));
    check(report.migratedIds.contains(QStringLiteral("SaveProject -> save-project")),
          QStringLiteral("the store reports 'SaveProject -> save-project'"));
    check(report.migratedIds.contains(QStringLiteral("MoveCanvas -> move-canvas")),
          QStringLiteral("the store reports 'MoveCanvas -> move-canvas'"));
    check(catalogue.registry()->chordTexts(QStringLiteral("save-project")) == QStringList({QStringLiteral("F2")}),
          QStringLiteral("the renamed override lands on 'save-project'"));
    check(catalogue.registry()->chordTexts(QStringLiteral("move-canvas")) == QStringList({QStringLiteral("F3")}),
          QStringLiteral("the renamed override lands on 'move-canvas'"));
    check(report.unknownCommandIds == QStringList({QStringLiteral("QwertySurprise")}),
          QStringLiteral("an id no command has is reported, not dropped: %1")
              .arg(report.unknownCommandIds.join(QStringLiteral(", "))));
    check(store.storedIds().contains(QStringLiteral("QwertySurprise")),
          QStringLiteral("the orphan id stays stored, so a returning command keeps its key"));
}

} // namespace

class TestCommandCatalogue : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QWidget> mParent;
    std::unique_ptr<gui::KeyCommandMap> mMap;
    QVector<gui::KeyRow> mRows;
    std::unique_ptr<gui::CommandCatalogue> mCatalogue;

private slots:
    void initTestCase() {
        // KeyCommandMap's parent: the table is a QObject, and its ctor needs a
        // widget to hang from. Offscreen, this maps nothing.
        mParent = std::make_unique<QWidget>();
        mMap = std::make_unique<gui::KeyCommandMap>(*mParent);
        mRows = mMap->rows();
        mCatalogue = std::make_unique<gui::CommandCatalogue>();
        mCatalogue->setRows(mRows);
    }

    void tablesAgreeBothWays() { testTablesAgree(*mMap, *mCatalogue); }
    void defaultChordsParse() { testDefaultsParse(*mMap, *mCatalogue); }
    void catalogueValidates() { testCatalogueValidates(*mCatalogue); }
    void legacyStoreSurvives() { testLegacyStoreSurvives(*mMap, *mCatalogue, mRows); }
    void storeIdMigration() { testStoreIdMigration(mRows); }
};

QTEST_MAIN(TestCommandCatalogue)
#include "command_catalogue.moc"
