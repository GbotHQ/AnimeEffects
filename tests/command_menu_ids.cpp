// THE MENU'S ID SPACE (command-core migration, step A3).
//
// Until step A3 the header menu was a second command registry: camelCase ids
// ("newProject"), its own tr()'d titles, its own enabled flag, no shortcut column, and
// nothing joining it to the key table. The catalogue's kebab id was a third name for
// the same verb. This file gates the union, and it asks the two questions that would
// have caught the drift at any point in that history:
//
//   [1] EVERY QML `commandId:` LITERAL IS A CATALOGUE ID. The scene names commands by
//       id; an id the catalogue does not hold is a row that binds to nothing and shows
//       empty words. The scan is real source text, and it is proven able to fail (a
//       synthetic file with a bad literal must be refused).
//   [2] EVERY MENU ROW'S SHORTCUT TEXT IS THE DISPATCHER'S EFFECTIVE CHORD. Not the key
//       table's own text - that one cannot follow a rebind and spells a two-key binding
//       as if it were a chord. The control differs in exactly the thing under test: a
//       stored two-key binding has a non-empty KeyBinding::text() and no chord at all,
//       so a column that read the table would print it and this gate fails.
//
// It also pins what A3 made visible: the rows are declared once (gui/MenuCommandTable.h
// for the menu's own, the key table for the three a key shares - so `registry->count()`
// is the sum, with no duplicate spec), the three shared commands agree about their title
// and category with the key table, every menu's rows belong to that menu's category, and
// a menu row runs its command exactly once through the registry.
//
// harness: Qt Test (QApplication: gui::KeyCommandMap and MenuCommand are QWidget/QML
// objects), one slot: every section builds on the one catalogue+map+dispatcher, so the
// setup order is a real dependency. The section() headings keep the old report shape.
#include <QApplication>
#include <QTest>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStringList>
#include <QTextStream>
#include <QWidget>

#include <map>
#include <memory>

#include "commandcore/chord.h"
#include "commandcore/dispatcher.h"
#include "commandcore/registry.h"

#include "ctrl/KeyBinding.h"
#include "gui/CommandCatalogue.h"
#include "gui/KeyCommandMap.h"
#include "gui/MenuCommandTable.h"
#include "gui/qml/MenuCommand.h"

namespace {

QByteArray aeCheckMessage(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckMessage(what).constData(), __FILE__, __LINE__)

void section(const QString& aTitle) {
    QTextStream(stdout) << "\n-- " << aTitle << "\n";
}

QString readText(const QString& aPath) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(file.readAll());
}

// The ids a scene file names, in source order. Both spellings a scene uses: the
// `commandId:` property, and the window lookup through mainMenu (the Donate button has
// no Action row, so its id appears only in the lookup).
QStringList commandLiterals(const QString& aSource, QStringList* aLookups = nullptr) {
    QStringList ids;
    const QRegularExpression idLiteral(QStringLiteral("commandId:\\s*\"([^\"]+)\""));
    auto it = idLiteral.globalMatch(aSource);
    while (it.hasNext())
        ids.push_back(it.next().captured(1));
    if (aLookups) {
        const QRegularExpression lookup(
            QStringLiteral("mainMenu\\.(?:command|hasCommand)\\(\\s*\"([^\"]+)\"\\s*\\)")
        );
        auto found = lookup.globalMatch(aSource);
        while (found.hasNext())
            aLookups->push_back(found.next().captured(1));
    }
    return ids;
}

// The five menus and the catalogue category their rows must belong to.
struct MenuBlock {
    const char* objectName;
    const char* category;
};

const MenuBlock kMenus[] = {
    {"fileMenu", "file"},
    {"editMenu", "edit"},
    {"panelsMenu", "panels"},
    {"preferencesMenu", "preferences"},
    {"helpMenu", "help"},
};

// The text of the HeaderMenu block whose objectName is `aObjectName`, found by brace
// matching from its own `HeaderMenu {`. Nested menus (Open recent) keep their own text,
// so a row can never be attributed to the wrong menu.
QString menuBlock(const QString& aSource, const QString& aObjectName) {
    const int nameAt = aSource.indexOf(QStringLiteral("objectName: \"") + aObjectName + QLatin1Char('"'));
    if (nameAt < 0)
        return QString();
    const int start = aSource.lastIndexOf(QStringLiteral("HeaderMenu {"), nameAt);
    if (start < 0)
        return QString();
    int depth = 0;
    for (int i = start; i < aSource.size(); ++i) {
        if (aSource.at(i) == QLatin1Char('{'))
            ++depth;
        else if (aSource.at(i) == QLatin1Char('}')) {
            --depth;
            if (depth == 0)
                return aSource.mid(start, i - start + 1);
        }
    }
    return QString();
}

// The one-row check [1], over any text: answers the literals that name no command. The
// synthetic negative control below runs the same function, so the check cannot pass by
// scanning nothing.
QStringList unknownIds(const QStringList& aIds, const commandcore::Registry& aRegistry) {
    QStringList unknown;
    for (const QString& id : aIds) {
        if (!aRegistry.contains(id))
            unknown.push_back(id);
    }
    return unknown;
}

} // namespace

class TestCommandMenuIds : public QObject {
    Q_OBJECT

private slots:
    void menuIdsAreTheCatalogue() {

        QWidget parent;
        gui::KeyCommandMap map(parent);
        gui::CommandCatalogue catalogue;
        catalogue.setRows(map.rows());
        const QStringList problems = catalogue.setMenuCommands();
        check(problems.isEmpty(), QStringLiteral("the menu declaration is accepted: %1").arg(problems.join(QStringLiteral("; "))));

        commandcore::Registry* registry = catalogue.registry();
        commandcore::Dispatcher* dispatcher = catalogue.dispatcher();
        check(registry != nullptr && dispatcher != nullptr, QStringLiteral("the catalogue holds the resolver"));
        QVERIFY(registry != nullptr && dispatcher != nullptr);
        if (!registry || !dispatcher)
            return;
        catalogue.attach(map);

        // ---- [1a] one declaration per command -----------------------------------
        section(QStringLiteral("[1a] the menu's rows are catalogue commands, declared once"));

        int menuRows = 0;
        int sharedRows = 0;
        for (const gui::MenuCommandRow& row : gui::menuCommandRows()) {
            const QString id = QString::fromLatin1(row.id);
            check(registry->contains(id), QStringLiteral("'%1' is a catalogue id").arg(id));
            bool inMenuSpecs = false;
            for (const commandcore::CommandSpec& spec : catalogue.menuSpecs())
                inMenuSpecs = inMenuSpecs || spec.id == id;
            if (row.sharedWithKeyTable) {
                // Declared by the key table, adopted by the menu: no second spec, and a
                // real key row behind it.
                ++sharedRows;
                check(!inMenuSpecs, QStringLiteral("'%1' is not added a second time by the menu").arg(id));
                check(!gui::CommandCatalogue::legacyKeyForId(id).isEmpty(),
                      QStringLiteral("'%1' is declared shared with the key table, which has it").arg(id));
            } else {
                // A menu-only command: the menu table declares it, and no key row may
                // exist for the id (that would be the second declaration).
                ++menuRows;
                check(inMenuSpecs, QStringLiteral("'%1' is the menu table's own command").arg(id));
                check(gui::CommandCatalogue::legacyKeyForId(id).isEmpty(),
                      QStringLiteral("'%1' has no key table row").arg(id));
            }
        }
        check(sharedRows == 3, QStringLiteral("exactly three commands are shared with the key table (%1)").arg(sharedRows));
        check(menuRows == 19, QStringLiteral("the menu declares its own nineteen rows (%1)").arg(menuRows));
        check(registry->count() == catalogue.specs().size() + catalogue.menuSpecs().size(),
              QStringLiteral("the registry holds the key table's %1 and the menu's %2, and no duplicate")
                  .arg(catalogue.specs().size())
                  .arg(catalogue.menuSpecs().size()));

        // The id table's third column is still the record of which rows were joined; it and
        // the menu table must name the same three commands, or one of them is stale.
        int joinedBothWays = 0;
        for (const gui::KeyRow& row : map.rows()) {
            const QString id = gui::CommandCatalogue::idForLegacyKey(row.key);
            const QString oldMenuId = gui::CommandCatalogue::menuCommandForId(id);
            const gui::MenuCommandRow* menuRow = gui::menuCommandRow(id);
            const bool menuSaysShared = menuRow && menuRow->sharedWithKeyTable;
            if (oldMenuId.isEmpty() != !menuSaysShared) {
                check(false, QStringLiteral("'%1': the id table and the menu table disagree about its menu row").arg(id));
                continue;
            }
            if (!oldMenuId.isEmpty())
                ++joinedBothWays;
        }
        check(joinedBothWays == sharedRows,
              QStringLiteral("the id table and the menu table name the same shared rows (%1)").arg(joinedBothWays));

        // The three shared rows agree about their words and their category: the key table's
        // label/group come from the menu table, and the catalogue's spec from the key table.
        section(QStringLiteral("[1b] undo/redo/save-project say one thing in both surfaces"));
        for (const char* aId : {"undo", "redo", "save-project"}) {
            const QString id = QString::fromLatin1(aId);
            const QString legacyKey = gui::CommandCatalogue::legacyKeyForId(id);
            const gui::KeyCommandMap::KeyCommand* key = map.get(legacyKey);
            check(key != nullptr, QStringLiteral("'%1' has the key table's row").arg(id));
            if (!key)
                continue;
            const QVariantMap record = registry->info(id);
            check(record.value(QStringLiteral("title")).toString() == key->label,
                  QStringLiteral("'%1': the catalogue title is the key table's label ('%2')")
                      .arg(id, key->label));
            check(record.value(QStringLiteral("title")).toString() == gui::menuCommandTitle(id),
                  QStringLiteral("'%1': and it is the menu table's title ('%2')")
                      .arg(id, gui::menuCommandTitle(id)));
            check(record.value(QStringLiteral("category")).toString() == key->groupKey,
                  QStringLiteral("'%1': the catalogue category is the key table's group ('%2')")
                      .arg(id, key->groupKey));
            check(record.value(QStringLiteral("category")).toString() == gui::menuCommandCategory(id),
                  QStringLiteral("'%1': and it is the menu table's category ('%2')")
                      .arg(id, gui::menuCommandCategory(id)));
        }

        // ---- [2] every QML literal is a catalogue id ----------------------------
        section(QStringLiteral("[2] every QML commandId literal names a catalogue command"));
        const QString qmlDir = QStringLiteral(AE_QML_DIR);
        const QString headerSource = readText(qmlDir + QStringLiteral("/HeaderBar.qml"));
        check(!headerSource.isEmpty(), QStringLiteral("HeaderBar.qml is readable from %1").arg(qmlDir));

        // EVERY scene in the directory, not just the header: a second menu or a dock that
        // grows a commandId must be covered without anyone remembering this gate exists.
        const QStringList sceneFiles = QDir(qmlDir).entryList(QStringList{QStringLiteral("*.qml")}, QDir::Files, QDir::Name);
        check(!sceneFiles.isEmpty(), QStringLiteral("the scene directory holds QML files to scan (%1)").arg(qmlDir));
        int scannedLiterals = 0;
        int scannedFiles = 0;
        for (const QString& name : sceneFiles) {
            const QStringList found = commandLiterals(readText(qmlDir + QLatin1Char('/') + name));
            scannedLiterals += found.size();
            const QStringList unresolvable = unknownIds(found, *registry);
            if (!unresolvable.isEmpty()) {
                check(false, QStringLiteral("%1: commandId names no catalogue command: %2")
                                 .arg(name, unresolvable.join(QStringLiteral(", "))));
                continue;
            }
            ++scannedFiles;
        }
        check(scannedFiles == sceneFiles.size(),
              QStringLiteral("%1 literals across %2 scenes all resolve to catalogue commands")
                  .arg(scannedLiterals)
                  .arg(scannedFiles));

        QStringList lookups;
        const QStringList literals = commandLiterals(headerSource, &lookups);
        check(scannedLiterals >= literals.size(),
              QStringLiteral("the directory scan saw the header's literals (%1 of %2)").arg(scannedLiterals).arg(literals.size()));
        check(literals.size() == 21,
              QStringLiteral("the scene names 21 command rows (%1 found)").arg(literals.size()));
        // HeaderBar.qml reads the Donate button three times (visible, text, trigger); the
        // id it names is one.
        QStringList uniqueLookups = lookups;
        uniqueLookups.removeDuplicates();
        check(uniqueLookups == QStringList{QStringLiteral("donate")},
              QStringLiteral("and looks the one top-level button up by id: %1")
                  .arg(uniqueLookups.join(QStringLiteral(", "))));

        const QStringList unknown = unknownIds(literals, *registry);
        check(unknown.isEmpty(),
              QStringLiteral("no commandId literal is unknown to the catalogue: %1").arg(unknown.join(QStringLiteral(", "))));
        const QStringList unknownLookups = unknownIds(lookups, *registry);
        check(unknownLookups.isEmpty(),
              QStringLiteral("no mainMenu lookup is unknown to the catalogue: %1")
                  .arg(unknownLookups.join(QStringLiteral(", "))));

        // The other direction: a declared row the scene does not name is a command no user
        // can reach (and a row the QML asks for under a different spelling would show up
        // here as a gap).
        int named = 0;
        for (const gui::MenuCommandRow& row : gui::menuCommandRows()) {
            const QString id = QString::fromLatin1(row.id);
            if (literals.contains(id) || lookups.contains(id))
                ++named;
            else
                check(false, QStringLiteral("'%1' is declared but no scene names it").arg(id));
        }
        check(named == gui::menuCommandRows().size(),
              QStringLiteral("every declared menu row is named by the scene (%1 of %2)")
                  .arg(named)
                  .arg(gui::menuCommandRows().size()));

        // THE CHECK CAN FAIL. The same matcher over a synthetic file with one bad literal
        // must report exactly that literal: a scan that finds nothing is not a pass.
        {
            const QString broken = QStringLiteral(
                "HeaderMenu {\n    HeaderAction { commandId: \"new-project\" }\n"
                "    HeaderAction { commandId: \"newProject\" }\n}\n"
            );
            const QStringList brokenIds = commandLiterals(broken);
            const QStringList refused = unknownIds(brokenIds, *registry);
            check(brokenIds.size() == 2 && refused == QStringList{QStringLiteral("newProject")},
                  QStringLiteral("a camelCase literal (the old spelling) is refused: %1")
                      .arg(refused.join(QStringLiteral(", "))));
        }

        // ---- [3] a row belongs to the menu it sits in ---------------------------
        section(QStringLiteral("[3] every row's catalogue category is its menu's"));
        for (const MenuBlock& menu : kMenus) {
            const QString block = menuBlock(headerSource, QString::fromLatin1(menu.objectName));
            const QStringList ids = commandLiterals(block);
            check(!ids.isEmpty(), QStringLiteral("%1 has rows").arg(QString::fromLatin1(menu.objectName)));
            for (const QString& id : ids) {
                const QString category = registry->info(id).value(QStringLiteral("category")).toString();
                check(category == QLatin1String(menu.category),
                      QStringLiteral("%1: '%2' has category '%3'%4")
                          .arg(QString::fromLatin1(menu.objectName), id, category,
                               category == QLatin1String(menu.category)
                                   ? QString()
                                   : QStringLiteral(" (the menu is '%1')").arg(QLatin1String(menu.category))));
            }
        }

        // ---- [4] the shortcut column is the dispatcher's effective chord --------
        section(QStringLiteral("[4] the shortcut column follows the effective binding"));
        // std::map, not QHash: the adapters are owned, and QHash wants copyable values.
        std::map<QString, std::unique_ptr<gui::MenuCommand>> commands;
        for (const gui::MenuCommandRow& row : gui::menuCommandRows()) {
            const QString id = QString::fromLatin1(row.id);
            commands[id].reset(new gui::MenuCommand(*registry, *dispatcher, id));
        }
        for (const auto& entry : commands) {
            const QStringList texts = dispatcher->chordTexts(entry.first);
            check(entry.second->shortcutText() == texts.join(QStringLiteral(" / ")),
                  QStringLiteral("'%1': the column is the dispatcher's '%2'")
                      .arg(entry.first, texts.join(QStringLiteral(" / "))));
        }

        gui::MenuCommand& save = *commands.at(QStringLiteral("save-project"));
        gui::MenuCommand& fresh = *commands.at(QStringLiteral("new-project"));
        check(save.shortcutText() == QStringLiteral("Ctrl+S"),
              QStringLiteral("Save project shows its shipped chord ('%1')").arg(save.shortcutText()));
        check(fresh.shortcutText().isEmpty(),
              QStringLiteral("a menu-only command shows no chord ('%1')").arg(fresh.shortcutText()));

        // A REBIND. The dialog's capture writes the REGISTRY (the authority since step
        // A5); the menu must show the new chord without being rebuilt.
        {
            const gui::KeyCommandMap::KeyCommand* key = map.get(QStringLiteral("SaveProject"));
            check(key != nullptr, QStringLiteral("the key table has the Save project row"));
            const ctrl::KeyBinding shipped = key ? key->binding : ctrl::KeyBinding();
            QSignalSpy changed(&save, &gui::MenuCommand::shortcutTextChanged);
            registry->setChord(QStringLiteral("save-project"), 0,
                               commandcore::Chord(Qt::Key_K, Qt::ControlModifier));
            check(save.shortcutText() == QStringLiteral("Ctrl+K"),
                  QStringLiteral("a rebound key shows the new chord at once ('%1')").arg(save.shortcutText()));
            check(!changed.isEmpty(), QStringLiteral("and the row announces the change"));

            // THE DISCRIMINATOR: a two-key binding has no chord form. The key table's own
            // text still prints one; the column must be EMPTY, because that is the effective
            // binding the dispatcher can resolve (the application completes the sequence
            // itself, step A2). The table is a sequence's home, and the mirror publishes it
            // as explicitly unbound.
            ctrl::KeyBinding sequence(Qt::Key_Q, Qt::ControlModifier);
            sequence.setSubKeyCode(Qt::Key_P);
            const_cast<gui::KeyCommandMap::KeyCommand*>(key)->binding = sequence;
            catalogue.applyStoredBindings(map);
            check(!sequence.text().isEmpty(), QStringLiteral("the key table still prints the sequence: '%1'").arg(sequence.text()));
            check(save.shortcutText().isEmpty(),
                  QStringLiteral("but the column is empty: the dispatcher has no chord for it ('%1')")
                      .arg(save.shortcutText()));

            // Put the shipped binding back, so nothing below resolves a sequence.
            const_cast<gui::KeyCommandMap::KeyCommand*>(key)->binding = shipped;
            registry->resetBinding(QStringLiteral("save-project"));
            catalogue.applyStoredBindings(map);
            check(save.shortcutText() == QStringLiteral("Ctrl+S"),
                  QStringLiteral("and restoring the shipped binding restores the column"));
        }

        // ---- [5] a row runs its command once, through the registry --------------
        section(QStringLiteral("[5] a row activates the catalogue, once"));
        int exported = 0;
        gui::MenuCommand& exportAgain = *commands.at(QStringLiteral("export-again"));
        catalogue.setMenuRun(QStringLiteral("export-again"), [&exported]() { ++exported; });
        exportAgain.trigger();
        check(exported == 1, QStringLiteral("the row runs its body once (%1)").arg(exported));
        exportAgain.setEnabled(false);
        exportAgain.trigger();
        check(exported == 1, QStringLiteral("a disabled row runs nothing"));
        exportAgain.setEnabled(true);

        // A shared command has ONE body (its key listeners), so a menu click and the key run
        // the same code - not two copies of the verb.
        {
            int saved = 0;
            if (const gui::KeyCommandMap::KeyCommand* key = map.get(QStringLiteral("SaveProject")))
                const_cast<gui::KeyCommandMap::KeyCommand*>(key)->addListener([&saved]() { ++saved; });
            gui::MenuCommand& saveProject = *commands.at(QStringLiteral("save-project"));
            saveProject.trigger();
            check(saved == 1, QStringLiteral("the menu row runs the key listener once (%1)").arg(saved));
        }
    }
};

QTEST_MAIN(TestCommandMenuIds)
#include "command_menu_ids.moc"
