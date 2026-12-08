// THE BINDING STORE'S GATE (command-core migration, step A5).
//
// Until this step the application persisted keybindings in its own format: QSettings
// group "keybindings", one int triple per key, keyed by the pre-kebab id. The binding
// editor could set a key on any command (step A4), but the table it wrote only had rows
// for the 32 key commands, so a key set on a MENU-ONLY command fired for the session and
// vanished on the next start. That is the user-visible defect this step removes.
//
// Persistence is now commandcore::BindingStore: portable chord text under group
// "commands", keyed by the catalogue id, differences from the shipped default only. The
// store reads the old group exactly once through LegacyBindings, then writes the new one;
// the old group stays in the file for one release so a downgrade still finds its keys.
//
// The four cases below ask what a user would notice if any of it broke:
//
//   [1] a rebind on an ordinary key command survives a restart;
//   [2] a rebind on a MENU-ONLY command survives a restart (the case that was red before
//       this step - the old table had no row to write);
//   [3] the legacy group is imported ONCE: after the store exists, unbinding the command
//       must stay unbound instead of resurrecting the old chord;
//   [4] an engaged EMPTY binding ("no key", which the editor writes on Delete) survives a
//       restart as unbound, not as "the shipped default applies".
//
// A fifth case, aRebindSurvivesAnEdit, is deliberately absent: the dialog cannot express
// an ALTERNATE chord. commandcore::BindingEditorModel v0.1 edits one slot per command
// (`setChord(id, 0, chord)`), so a capture replaces the primary and keeps an alternate
// the registry already had, but nothing in this application can ADD one. The store does
// round-trip an alternate list (command-core's own tst_store pins that), so this is an
// editor gap, not a persistence one; a case that poked the registry directly would test
// the library, not this application's route.
//
// harness: Qt Test (QApplication; offscreen, no GL, no QML). Four cases, each with its own
// scratch settings file, so a case cannot inherit another's store.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/binding_store
#include <QApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QWidget>

#include <memory>

#include "commandcore/chord.h"
#include "commandcore/registry.h"
#include "commandcore/store.h"

#include "ctrl/KeyBinding.h"
#include "gui/CommandCatalogue.h"
#include "gui/KeyCommandDelivery.h"
#include "gui/KeyCommandMap.h"
#include "gui/qml/KeyBindingEditorModel.h"

namespace {

// Non-fatal: a case reports every failed contract it finds.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

void note(const QString& aText) { QTextStream(stdout) << "      " << aText << "\n"; }

// One application start, in the window's order: the legacy group is read into the table
// first (the table is the only home a two-key sequence has), the catalogue is declared
// complete, the store loads and the registry's overrides come from it, and delivery
// attaches last. The same object is rebuilt against the same path to model a restart.
struct Session {
    QWidget parent;
    gui::KeyCommandMap map{parent};
    QSettings settings;
    gui::CommandCatalogue catalogue;
    std::unique_ptr<gui::KeyCommandDelivery> delivery;
    commandcore::LoadReport load;

    explicit Session(const QString& aPath): settings(aPath, QSettings::IniFormat) {
        settings.beginGroup(QStringLiteral("keybindings"));
        map.readFrom(settings);
        settings.endGroup();
        catalogue.setRows(map.rows());
        catalogue.setMenuCommands();
        load = catalogue.loadBindings(settings, map);
        delivery.reset(new gui::KeyCommandDelivery(catalogue, map));
    }

    commandcore::Registry* registry() const { return catalogue.registry(); }
    QStringList chordsOf(const QString& aId) const { return registry() ? registry()->chordTexts(aId) : QStringList(); }
    bool dispatch(int aKey, Qt::KeyboardModifiers aModifiers) const {
        return delivery && delivery->dispatcher()
               && delivery->dispatcher()->dispatch(commandcore::Chord(aKey, aModifiers));
    }
};

// THE DIALOG'S ACCEPT, minus its QML shell: the editor model captures (the same
// commandcore::BindingEditorModel KeyBindingDialog hosts), then the two calls
// KeyBindingDialog::done(Accepted) makes - mirror the changed rows into the table, write
// the changed overrides through the store, and bring the table in line with what is
// stored. Returns false when the command has no editor row.
bool editThroughTheDialog(
    Session& aSession, const QString& aId, int aKey, Qt::KeyboardModifiers aModifiers
) {
    const QHash<QString, QVector<commandcore::Chord>> before = aSession.registry()->overrides();
    gui::KeyBindingEditorModel model(aSession.registry());
    const int row = model.rowForId(aId);
    if (row < 0)
        return false;
    model.startCapture(row);
    model.captureKeyEvent(aKey, int(aModifiers), false);
    aSession.catalogue.applyEditedBindings(before, aSession.map);
    aSession.catalogue.saveEditedBindings(before);
    aSession.catalogue.applyStoredBindings(aSession.map);
    return true;
}

QString storedValue(const QSettings& aSettings, const QString& aId) {
    return aSettings.value(QStringLiteral("commands/overrides/") + aId).toString();
}

} // namespace

class TestBindingStore: public QObject {
    Q_OBJECT

private slots:
    // [1] The ordinary case: a key command's rebind is in force after a restart.
    void aRebindSurvivesARestart() {
        QTemporaryDir dir;
        check(dir.isValid(), QStringLiteral("a scratch directory for the settings file"));
        const QString path = dir.filePath(QStringLiteral("AnimeEffects.ini"));

        {
            Session session(path);
            check(editThroughTheDialog(session, QStringLiteral("undo"), Qt::Key_U, Qt::ControlModifier),
                  QStringLiteral("the editor has a row for undo"));
            check(session.chordsOf(QStringLiteral("undo")) == QStringList({QStringLiteral("Ctrl+U")}),
                  QStringLiteral("the capture is in force in the same turn"));
            check(storedValue(session.settings, QStringLiteral("undo")) == QStringLiteral("Ctrl+U"),
                  QStringLiteral("the store wrote the portable chord ('%1')")
                      .arg(storedValue(session.settings, QStringLiteral("undo"))));
        }
        {
            Session session(path);
            check(session.load.storeVersion > 0,
                  QStringLiteral("the second start reads the store, not the legacy group"));
            check(session.chordsOf(QStringLiteral("undo")) == QStringList({QStringLiteral("Ctrl+U")}),
                  QStringLiteral("the rebind is in force after the restart ('%1')")
                      .arg(session.chordsOf(QStringLiteral("undo")).join(QStringLiteral(", "))));
            check(session.map.get(QStringLiteral("Undo"))->binding.matchesExactlyWith(
                      ctrl::KeyBinding(Qt::Key_U, Qt::ControlModifier)),
                  QStringLiteral("and the table mirrors it, for the header's key hints"));
            check(session.dispatch(Qt::Key_U, Qt::ControlModifier),
                  QStringLiteral("the new chord resolves"));
            check(!session.dispatch(Qt::Key_Z, Qt::ControlModifier),
                  QStringLiteral("and the shipped chord it replaced is nobody's"));
        }
    }

    // [2] THE CASE THIS STEP EXISTS FOR: an id with no row in the legacy table.
    void aMenuOnlyCommandRebindSurvives() {
        QTemporaryDir dir;
        check(dir.isValid(), QStringLiteral("a scratch directory for the settings file"));
        const QString path = dir.filePath(QStringLiteral("AnimeEffects.ini"));
        const QString id = QStringLiteral("new-project");
        check(gui::CommandCatalogue::legacyKeyForId(id).isEmpty(),
              QStringLiteral("'new-project' is a catalogue id with no row in KeyCommandMap"));

        {
            Session session(path);
            int runs = 0;
            session.catalogue.setMenuRun(id, [&runs]() { ++runs; });
            check(editThroughTheDialog(session, id, Qt::Key_F9, Qt::ControlModifier | Qt::ShiftModifier),
                  QStringLiteral("the editor offers a menu-only command a row"));
            check(session.chordsOf(id) == QStringList({QStringLiteral("Ctrl+Shift+F9")}),
                  QStringLiteral("the capture is in force in the same turn"));
            check(storedValue(session.settings, id) == QStringLiteral("Ctrl+Shift+F9"),
                  QStringLiteral("the store keyed it by catalogue id ('%1')")
                      .arg(storedValue(session.settings, id)));
            runs = 0;
            check(session.dispatch(Qt::Key_F9, Qt::ControlModifier | Qt::ShiftModifier) && runs == 1,
                  QStringLiteral("and it runs the command"));
        }

        // CONTROL: the old route cannot carry this key. The table has no row for the id,
        // so the [keybindings] group has nothing to write, and a launch that reads only
        // that file resolves no chord at all - the red shape this gate was written on.
        {
            const QString legacyPath = dir.filePath(QStringLiteral("legacy-only.ini"));
            Session source(path);
            QSettings legacy(legacyPath, QSettings::IniFormat);
            legacy.beginGroup(QStringLiteral("keybindings"));
            source.map.writeTo(legacy);
            legacy.endGroup();
            legacy.sync();
            legacy.beginGroup(QStringLiteral("keybindings"));
            check(legacy.childKeys().isEmpty(),
                  QStringLiteral("the old table writes no entry for a menu-only command"));
            legacy.endGroup();

            QWidget parent;
            gui::KeyCommandMap map(parent);
            QSettings settings(legacyPath, QSettings::IniFormat);
            settings.beginGroup(QStringLiteral("keybindings"));
            map.readFrom(settings);
            settings.endGroup();
            gui::CommandCatalogue catalogue;
            catalogue.setRows(map.rows());
            catalogue.setMenuCommands();
            catalogue.loadBindings(settings, map);
            check(catalogue.registry()->chordTexts(id).isEmpty(),
                  QStringLiteral("a [keybindings]-only start has no chord for it (the old loss)"));
        }

        {
            Session session(path);
            check(session.chordsOf(id) == QStringList({QStringLiteral("Ctrl+Shift+F9")}),
                  QStringLiteral("the menu-only rebind is in force after the restart ('%1')")
                      .arg(session.chordsOf(id).join(QStringLiteral(", "))));
            check(session.dispatch(Qt::Key_F9, Qt::ControlModifier | Qt::ShiftModifier),
                  QStringLiteral("and it resolves"));
        }
    }

    // [3] The migration runs once. The failure it prevents: an empty overrides group
    // being mistaken for a first launch, which resurrects the bindings the user just
    // cleared.
    void theLegacyFileIsImportedOnce() {
        QTemporaryDir dir;
        check(dir.isValid(), QStringLiteral("a scratch directory for the settings file"));
        const QString path = dir.filePath(QStringLiteral("AnimeEffects.ini"));
        {
            QSettings legacy(path, QSettings::IniFormat);
            legacy.beginGroup(QStringLiteral("keybindings"));
            legacy.setValue(QStringLiteral("Undo"),
                            ctrl::KeyBinding(Qt::Key_U, Qt::ControlModifier | Qt::AltModifier).serialValue());
            // A two-key entry has no chord form: the store reports it, and the table (not
            // the store) stays its home. The refusal seam is what names it. Written as an
            // UNQUOTED comma list - the shape QSettings reads back as a QStringList and a
            // toString()-only reader sees as empty - so both legacy readers are covered.
            legacy.setValue(QStringLiteral("SaveProject"),
                            QVariant(QStringList{QStringLiteral("81"), QStringLiteral("1"),
                                                 QStringLiteral("80")}));
            legacy.endGroup();
            legacy.sync();
        }

        {
            Session session(path);
            check(session.load.storeVersion == 0,
                  QStringLiteral("the first start is before the store exists"));
            check(session.chordsOf(QStringLiteral("undo")) == QStringList({QStringLiteral("Ctrl+Alt+U")}),
                  QStringLiteral("the legacy chord is in force after the first start ('%1')")
                      .arg(session.chordsOf(QStringLiteral("undo")).join(QStringLiteral(", "))));
            note(QStringLiteral("legacy refusals: %1").arg(session.load.legacyRefused.join(QStringLiteral("; "))));
            check(session.load.legacyRefused.size() == 1
                      && session.load.legacyRefused.constFirst().startsWith(QStringLiteral("save-project: ")),
                  QStringLiteral("the two-key entry is reported with its id and reason"));
            check(session.registry()->isUnbound(QStringLiteral("save-project")),
                  QStringLiteral("and published as explicitly unbound, so its first key falls through"));
            check(session.map.get(QStringLiteral("SaveProject"))->binding.hasSubKeyCode(),
                  QStringLiteral("the table still holds the sequence the application completes"));
            check(session.settings.value(QStringLiteral("commands/schema")).toInt() == 1,
                  QStringLiteral("the first start writes the store's schema key"));
            check(session.settings.value(QStringLiteral("commands/catalogueVersion")).toInt() == 1,
                  QStringLiteral("and the catalogue generation a stored edit belongs to"));

            // "Write [commands], e.g. by unbinding that id": the user clears Undo.
            check(editThroughTheDialog(session, QStringLiteral("undo"), Qt::Key_Delete, Qt::NoModifier),
                  QStringLiteral("Delete clears the row"));
            check(session.registry()->isUnbound(QStringLiteral("undo")),
                  QStringLiteral("the unbind is stored"));
            check(session.settings.value(QStringLiteral("commands/overrides/undo")).isValid(),
                  QStringLiteral("as an ENGAGED empty entry, not an absence"));
        }

        {
            // The legacy group is still in the file (a downgrade needs it). A second
            // start must not import it again: the schema key says the migration ran.
            QSettings legacy(path, QSettings::IniFormat);
            legacy.beginGroup(QStringLiteral("keybindings"));
            check(legacy.contains(QStringLiteral("Undo")),
                  QStringLiteral("the legacy group stays in the file for a downgrade"));
            legacy.endGroup();

            Session session(path);
            check(session.load.storeVersion > 0,
                  QStringLiteral("the second start reads the store"));
            check(session.registry()->isUnbound(QStringLiteral("undo")),
                  QStringLiteral("the cleared binding stays cleared (the legacy chord was NOT re-imported)"));
            check(session.chordsOf(QStringLiteral("undo")).isEmpty(),
                  QStringLiteral("so no chord resolves for it ('%1')")
                      .arg(session.chordsOf(QStringLiteral("undo")).join(QStringLiteral(", "))));
            check(!session.dispatch(Qt::Key_U, Qt::ControlModifier | Qt::AltModifier),
                  QStringLiteral("and the old legacy chord does not fire"));
            check(session.registry()->isUnbound(QStringLiteral("save-project"))
                      && session.map.get(QStringLiteral("SaveProject"))->binding.hasSubKeyCode(),
                  QStringLiteral("the table-only sequence keeps working across the restart"));
        }
    }

    // [4] Delete's "no key" is data. An absent entry means "the shipped default applies";
    // an engaged empty one means the user chose no key, and that must survive.
    void anEngagedEmptyBindingStaysUnbound() {
        QTemporaryDir dir;
        check(dir.isValid(), QStringLiteral("a scratch directory for the settings file"));
        const QString path = dir.filePath(QStringLiteral("AnimeEffects.ini"));

        {
            Session session(path);
            check(session.dispatch(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier),
                  QStringLiteral("Redo ships on Ctrl+Shift+Z"));
            check(editThroughTheDialog(session, QStringLiteral("redo"), Qt::Key_Delete, Qt::NoModifier),
                  QStringLiteral("Delete clears Redo's row"));
            check(session.registry()->isUnbound(QStringLiteral("redo")),
                  QStringLiteral("the registry holds the engaged-empty binding"));
            check(session.catalogue.bindingStore()
                      && session.catalogue.bindingStore()->isUnbound(QStringLiteral("redo")),
                  QStringLiteral("and the store keeps it as data"));
            check(!session.dispatch(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier),
                  QStringLiteral("so the shipped chord no longer fires"));
        }
        {
            Session session(path);
            check(session.registry()->isUnbound(QStringLiteral("redo")),
                  QStringLiteral("the unbound state survives the restart"));
            check(session.chordsOf(QStringLiteral("redo")).isEmpty(),
                  QStringLiteral("with no chord ('%1')")
                      .arg(session.chordsOf(QStringLiteral("redo")).join(QStringLiteral(", "))));
            check(!session.map.get(QStringLiteral("Redo"))->binding.isValidBinding(),
                  QStringLiteral("and the table mirrors the engaged empty entry"));
            check(!session.dispatch(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier),
                  QStringLiteral("the shipped chord stays cleared"));
        }
    }
};

QTEST_MAIN(TestBindingStore)

#include "binding_store.moc"
