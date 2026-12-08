// THE BINDING EDITOR'S GATE (command-core migration, step A4).
//
// The key-bindings form stopped being its own editor. Its rows, its rules and its
// writes are commandcore::BindingEditorModel's - the same model Sunder's dialog binds
// to - wrapped by gui::KeyBindingEditorModel for the three answers only this application
// has (the category tabs, the Shift-symbol fold a Qt key event needs, and the stored
// two-key entry command-core's one-combination chord cannot hold). gui::KeyBindingDialog
// is the transaction around it: snapshot on open, mirror + persist on accept, restore on
// reject.
//
// What is asked here, through the REAL objects the window uses (KeyCommandMap ->
// CommandCatalogue -> registry + dispatcher -> KeyBindingEditorModel -> the real
// KeyBindingDialog.qml):
//
//   [1] EVERY catalogue command has a row - the 32 key commands AND the menu's own, which
//       the old form did not list at all, so binding one was impossible rather than hard;
//   [2] the tab strip is the catalogue's categories, in catalogue order, and the window's
//       height is the tallest of them;
//   [3] the capture rules are the library's, one per assertion: replace, refuse a chord
//       another command holds, ignore an auto-repeat, Escape cancels, Delete/Backspace
//       clears;
//   [4] a captured chord FIRES IN THE SAME TURN - the defect command-core's own risk list
//       names from Sunder, where a rebind showed in the form and waited for a restart;
//   [5] a captured Shift+] is the same chord the key path resolves (Qt delivers
//       BraceRight, this application spells the binding on BracketRight);
//   [6] the accept mirrors only the commands the user CHANGED into the table, in the
//       table's own format, so the settings file still records them - and a stored
//       two-key entry nobody touched survives, because it has no chord to mirror;
//   [7] a menu-only command's captured key survives the post-dialog resync (the table
//       has no row to derive it from), which is what step A5's store makes durable;
//   [8] a stored two-key entry is shown as the binding it is, never as "Not set";
//   [9] the real scene: the tab strip switches the rows, and a key pressed in a chord
//       field reaches the model (the field's Keys handler is the wiring, so poking the
//       model would prove nothing).
//
// harness: Qt Test (QApplication + the real QML dialog). ONE sequential case: every
// section mutates the one catalogue/registry/model the next section reads, so naming
// them as separate cases would invent an order contract.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/binding_editor
#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHash>
#include <QKeyEvent>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <functional>
#include <QTextStream>
#include <QThread>
#include <QUrl>
#include <QVariantMap>
#include <QWidget>

#include "commandcore/chord.h"
#include "commandcore/dispatcher.h"
#include "commandcore/registry.h"

#include "ctrl/KeyBinding.h"
#include "gui/CommandCatalogue.h"
#include "gui/KeyCommandMap.h"
#include "gui/qml/KeyBindingEditorModel.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {

#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

void section(const QString& aTitle) { QTextStream(stdout) << "\n-- " << aTitle << "\n"; }

void note(const QString& aText) { QTextStream(stdout) << "      " << aText << "\n"; }

// A key straight at the item. Returns whether it was accepted, which the scene asserts
// (its chord field consumes everything); the model's own claim is never the evidence.
bool sendKey(QObject* aItem, int aKey, Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    QKeyEvent event(QEvent::KeyPress, aKey, aModifiers);
    QCoreApplication::sendEvent(aItem, &event);
    return event.isAccepted();
}

// Pump the event loop until the scene has done the thing the caller is about to assert.
// The old form was "spin for 250 ms"; a deadline that does not fail was a sleep with a
// stopwatch in front of it (R3). A false return is a test failure at the call site, so
// the wait itself can fail instead of quietly measuring a half-built scene.
bool pumpUntil(const std::function<bool()>& aReady, int aMs = 2000) {
    return QTest::qWaitFor([&] { return aReady(); }, aMs);
}

// A row's chord field. The library rebuilds its whole model on a binding change (it asks
// the registry for the joined chord text), so the view recreates every delegate: the
// pointer from before a capture is stale afterwards, and this is how the test re-addresses
// the row - the same thing the scene has to do, and the reason it does not keep an item
// pointer either.
QQuickItem* fieldAt(QQuickItem* aList, int aRow) {
    QQuickItem* row = nullptr;
    pumpUntil([&] {
        QMetaObject::invokeMethod(aList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, row), Q_ARG(int, aRow));
        return row != nullptr;
    });
    return row ? row->findChild<QQuickItem*>(QStringLiteral("keyBindingField")) : nullptr;
}

// The list's delegates for the current category exist and are laid out.
bool rowsAreLaidOut(QQuickItem* aList, int aRow = 0) {
    if (!aList)
        return false;
    QQuickItem* item = nullptr;
    QMetaObject::invokeMethod(aList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, item), Q_ARG(int, aRow));
    return item != nullptr && item->width() > 0;
}

using EditorModel = gui::KeyBindingEditorModel;

QString chordText(const EditorModel& aModel, const QString& aId) {
    const int row = aModel.rowForId(aId);
    return row < 0 ? QString() : aModel.index(row).data(EditorModel::ChordTextRole).toString();
}

QVariant role(const EditorModel& aModel, const QString& aId, int aRole) {
    const int row = aModel.rowForId(aId);
    return row < 0 ? QVariant() : aModel.index(row).data(aRole);
}

// The single chord a command resolves to, or nothing.
QVector<commandcore::Chord> chordsOf(commandcore::Registry* aRegistry, const QString& aId) {
    QVector<commandcore::Chord> chords;
    if (!aRegistry)
        return chords;
    for (const commandcore::Binding& binding : aRegistry->bindings(aId))
        chords.push_back(binding.chord);
    return chords;
}

} // namespace

class TestBindingEditor : public QObject {
    Q_OBJECT

private slots:
    // One sequential scene; see the file header.
    void bindingEditorContract() {
        

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // =============================================================== the real catalogue
    QWidget parent;
    gui::KeyCommandMap map(parent);
    gui::CommandCatalogue catalogue;
    catalogue.setRows(map.rows());
    const QStringList menuProblems = catalogue.setMenuCommands();
    for (const QString& problem : menuProblems)
        note(QStringLiteral("menu declaration: ") + problem);
    check(menuProblems.isEmpty(), QStringLiteral("the menu's commands join the catalogue with no problem"));
    check(catalogue.unnamedRows().isEmpty() && catalogue.unrepresentableDefaults().isEmpty(),
          QStringLiteral("every shipped key has an id and a chord form"));
    commandcore::Registry* registry = catalogue.registry();
    commandcore::Dispatcher* dispatcher = catalogue.dispatcher();
    check(registry != nullptr && dispatcher != nullptr, QStringLiteral("the catalogue holds a registry and a resolver"));

    // The command-core artifact. `attach` is the window's startup call: one subscriber per
    // command (the listeners the invoker used to run) and the table's bindings published.
    int undoRuns = 0;
    int redoRuns = 0;
    int newProjectRuns = 0;
    map.get(QStringLiteral("Undo"))->addListener([&undoRuns]() { ++undoRuns; });
    map.get(QStringLiteral("Redo"))->addListener([&redoRuns]() { ++redoRuns; });
    catalogue.setMenuRun(QStringLiteral("new-project"), [&newProjectRuns]() { ++newProjectRuns; });
    catalogue.attach(map);

    EditorModel model(registry);
    check(model.rowCount() == registry->count() && registry->count() > 40,
          QStringLiteral("one row per catalogue command (%1)").arg(registry->count()));

    // ================================ [1] every command can hold a key
    section(QStringLiteral("[1] every catalogue command has a row"));
    {
        const QVariantList all = registry->allCommands();
        check(all.size() == registry->count(), QStringLiteral("allCommands() lists the whole catalogue"));
        int missing = 0;
        int mismatched = 0;
        for (const QVariant& value : all) {
            const QVariantMap info = value.toMap();
            const QString id = info.value(QStringLiteral("id")).toString();
            const int row = model.rowForId(id);
            if (row < 0) {
                ++missing;
                note(QStringLiteral("no row for ") + id);
                continue;
            }
            if (model.index(row).data(EditorModel::TitleRole).toString() != info.value(QStringLiteral("title")).toString()
                || model.index(row).data(EditorModel::CategoryRole).toString()
                       != info.value(QStringLiteral("category")).toString()) {
                ++mismatched;
                note(QStringLiteral("row disagrees with the catalogue: ") + id);
            }
        }
        check(missing == 0, QStringLiteral("no catalogue command is missing a row"));
        check(mismatched == 0, QStringLiteral("every row's title and category are the catalogue's"));

        // The rows the OLD form could not show: a menu command has no key of its own, so
        // the key table never declared it and the editor listed only key commands.
        check(model.rowForId(QStringLiteral("new-project")) >= 0,
              QStringLiteral("the menu's own command has a row"));
        check(model.rowForId(QStringLiteral("about")) >= 0, QStringLiteral("so does a Help menu command"));
        check(chordText(model, QStringLiteral("new-project")).isEmpty(),
              QStringLiteral("with no key yet: an empty default is unbound, not a defect"));
        check(chordText(model, QStringLiteral("save-project")) == QStringLiteral("Ctrl+S"),
              QStringLiteral("a shared command shows its shipped chord (%1)")
                  .arg(chordText(model, QStringLiteral("save-project"))));
        // Every row is editable: nothing is filtered out of the Editor surface. The one
        // decision this step makes - no command is exempt - is asserted rather than left
        // to a missing row nobody notices.
        check(registry->commandsWithSurface(int(commandcore::Surface::Editor)).size() == registry->count(),
              QStringLiteral("every command declares the Editor surface, so no row is silently hidden"));
    }

    // ================================ [2] the tab strip is the catalogue's categories
    section(QStringLiteral("[2] the tab strip is the catalogue's categories"));
    {
        const QStringList expected{
            QStringLiteral("edit"), QStringLiteral("file"), QStringLiteral("timeline"), QStringLiteral("view"),
            QStringLiteral("tools"), QStringLiteral("panels"), QStringLiteral("preferences"), QStringLiteral("help")
        };
        check(model.categories() == expected,
              QStringLiteral("categories in catalogue order (%1)").arg(model.categories().join(QLatin1Char(','))));
        for (const QString& category : model.categories()) {
            check(!model.categoryTitle(category).isEmpty(),
                  QStringLiteral("'%1' is titled '%2'").arg(category, model.categoryTitle(category)));
        }
        // The tallest tab sizes the window, so it has to be the real maximum.
        QHash<QString, int> counts;
        for (int row = 0; row < model.rowCount(); ++row) {
            const QString category = model.index(row).data(EditorModel::CategoryRole).toString();
            counts.insert(category, counts.value(category) + 1);
        }
        int tallest = 0;
        for (int count : counts)
            tallest = qMax(tallest, count);
        check(model.maxCategoryRows() == tallest,
              QStringLiteral("the tallest category has %1 rows (the window sizes to it)").arg(tallest));
    }

    // ================================ [3] the library's capture rules
    section(QStringLiteral("[3] the capture rules are the library's"));
    {
        const int undoRow = model.rowForId(QStringLiteral("undo"));
        check(undoRow >= 0, QStringLiteral("undo has a row"));

        // REPLACE: any accepted chord is written straight through and the capture closes.
        model.startCapture(undoRow);
        check(model.isCapturing() && model.captureRow() == undoRow,
              QStringLiteral("startCapture opens the capture on that row"));
        model.captureKeyEvent(Qt::Key_U, Qt::ControlModifier, false);
        check(!model.isCapturing(), QStringLiteral("an accepted chord closes the capture"));
        check(chordText(model, QStringLiteral("undo")) == QStringLiteral("Ctrl+U"),
              QStringLiteral("the row shows the chord (%1)").arg(chordText(model, QStringLiteral("undo"))));
        check(chordsOf(registry, QStringLiteral("undo")).size() == 1
                  && chordsOf(registry, QStringLiteral("undo")).constFirst()
                         == commandcore::Chord(Qt::Key_U, Qt::ControlModifier),
              QStringLiteral("and the registry holds it (the one source of truth)"));

        // A REFUSAL: a chord another command already holds changes nothing and keeps the
        // capture open, with the sentence in captureError. The old form allowed the
        // duplicate and labelled both rows; a chord two commands hold never runs (the
        // registry reports it as ambiguous), so refusing it is the rule that costs nobody
        // a working key.
        model.startCapture(undoRow);
        model.captureKeyEvent(Qt::Key_S, Qt::ControlModifier, false);
        check(model.isCapturing(), QStringLiteral("a refused chord keeps the capture open"));
        check(!model.captureError().isEmpty() && model.captureError().contains(QStringLiteral("Save project")),
              QStringLiteral("and names the command that holds it ('%1')").arg(model.captureError()));
        check(chordText(model, QStringLiteral("undo")) == QStringLiteral("Ctrl+U"),
              QStringLiteral("the row keeps the chord it had"));
        // AUTO-REPEAT: holding a key must not walk the binding.
        model.captureKeyEvent(Qt::Key_X, Qt::ControlModifier, true);
        check(chordText(model, QStringLiteral("undo")) == QStringLiteral("Ctrl+U") && model.isCapturing(),
              QStringLiteral("an auto-repeating key is ignored"));

        // A bare modifier is not a chord (and does not end the capture either).
        model.captureKeyEvent(Qt::Key_Shift, Qt::NoModifier, false);
        check(model.isCapturing() && chordText(model, QStringLiteral("undo")) == QStringLiteral("Ctrl+U"),
              QStringLiteral("a bare modifier is not a chord"));

        // ESCAPE cancels: nothing changes, the capture closes.
        model.captureKeyEvent(Qt::Key_Escape, Qt::NoModifier, false);
        check(!model.isCapturing(), QStringLiteral("Escape closes the capture"));
        check(model.captureError().isEmpty(), QStringLiteral("and clears the refusal it was showing"));
        check(chordText(model, QStringLiteral("undo")) == QStringLiteral("Ctrl+U"),
              QStringLiteral("Escape changed nothing (the row still reads Ctrl+U)"));

        // DELETE/BACKSPACE with no modifier clears the binding: the library's "no key",
        // an engaged empty list, which is NOT the same as "the shipped default applies".
        model.startCapture(undoRow);
        model.captureKeyEvent(Qt::Key_Delete, Qt::NoModifier, false);
        check(!model.isCapturing() && chordText(model, QStringLiteral("undo")).isEmpty(),
              QStringLiteral("Delete clears the chord"));
        check(registry->isUnbound(QStringLiteral("undo")),
              QStringLiteral("and it is stored as explicitly unbound, not as 'use the default'"));

        model.startCapture(undoRow);
        model.captureKeyEvent(Qt::Key_Backspace, Qt::NoModifier, false);
        check(chordText(model, QStringLiteral("undo")).isEmpty(), QStringLiteral("Backspace clears it too"));
    }

    // ================================ [4] a captured chord fires in the same turn
    section(QStringLiteral("[4] a captured chord fires in the same turn"));
    {
        // Put Undo back to its shipped chord first, from the table, so this section starts
        // where the application does.
        map.get(QStringLiteral("Undo"))->binding = map.get(QStringLiteral("Undo"))->defaultBinding;
        catalogue.syncBindings(map);
        check(chordText(model, QStringLiteral("undo")) == QStringLiteral("Ctrl+Z"),
              QStringLiteral("the shipped chord is back in the row"));

        undoRuns = 0;
        check(dispatcher->dispatch(commandcore::Chord(Qt::Key_Z, Qt::ControlModifier)) && undoRuns == 1,
              QStringLiteral("the shipped chord runs the command once"));

        // THE EDIT, with nothing between it and the next key: no accept, no settings
        // write, no syncBindings, no restart. This is the whole point of the form
        // editing the catalogue instead of a private table.
        model.startCapture(model.rowForId(QStringLiteral("undo")));
        model.captureKeyEvent(Qt::Key_U, Qt::ControlModifier, false);
        undoRuns = 0;
        check(dispatcher->dispatch(commandcore::Chord(Qt::Key_U, Qt::ControlModifier)) && undoRuns == 1,
              QStringLiteral("the chord just captured runs on the next dispatch"));
        check(!dispatcher->dispatch(commandcore::Chord(Qt::Key_Z, Qt::ControlModifier)),
              QStringLiteral("and the chord it replaced is nobody's any more"));

        // THE CONTROL, and the shape the editor had before this step: write the TABLE
        // only. The resolver reads the registry, so a table edit on its own resolves
        // nothing - that is the "a rebind needs a restart" defect (Sunder's, in
        // command-core's own risk list). The check above therefore passed because the
        // CAPTURE put the chord in the registry, not because the table changed.
        map.get(QStringLiteral("SaveProject"))->binding = ctrl::KeyBinding(Qt::Key_K, Qt::ControlModifier);
        check(!dispatcher->dispatch(commandcore::Chord(Qt::Key_K, Qt::ControlModifier)),
              QStringLiteral("a chord written into the table alone does not resolve (the pre-A4 shape)"));
        catalogue.syncBindings(map);
        check(dispatcher->dispatch(commandcore::Chord(Qt::Key_K, Qt::ControlModifier)),
              QStringLiteral("publishing the table is what made it resolve - the round trip a restart used to need"));
        map.get(QStringLiteral("SaveProject"))->binding = map.get(QStringLiteral("SaveProject"))->defaultBinding;
        catalogue.syncBindings(map);

        // The same for a MENU-only command, which the old form could not offer a key at
        // all: the capture writes a registry override and the resolver answers it.
        newProjectRuns = 0;
        check(!dispatcher->dispatch(commandcore::Chord(Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier)),
              QStringLiteral("a menu command starts with no key"));
        model.startCapture(model.rowForId(QStringLiteral("new-project")));
        model.captureKeyEvent(Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier, false);
        check(dispatcher->dispatch(commandcore::Chord(Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier))
                  && newProjectRuns == 1,
              QStringLiteral("a key captured on a menu command runs it once"));
        check(chordText(model, QStringLiteral("new-project")) == QStringLiteral("Ctrl+Shift+N"),
              QStringLiteral("and the row shows it (%1)").arg(chordText(model, QStringLiteral("new-project"))));
    }

    // ================================ [5] Shift's symbol folds onto its key
    section(QStringLiteral("[5] a captured Shift+] is the chord the key path resolves"));
    {
        // Ctrl+Shift+]: free, and it puts the fold under the test's own nose - Qt delivers
        // the SHIFTED symbol (BraceRight) and the row must hold the UNSHIFTED key. (A bare
        // Shift+] would be refused: BrushHardnessIncrease ships it, which is the refusal
        // rule doing its job.)
        const Qt::KeyboardModifiers mods = Qt::ControlModifier | Qt::ShiftModifier;
        model.startCapture(model.rowForId(QStringLiteral("redo")));
        model.captureKeyEvent(Qt::Key_BraceRight, mods, false);
        const QVector<commandcore::Chord> chords = chordsOf(registry, QStringLiteral("redo"));
        check(chords.size() == 1, QStringLiteral("Redo holds one chord"));
        if (!chords.isEmpty()) {
            check(chords.constFirst().key() == Qt::Key_BracketRight,
                  QStringLiteral("the chord is spelled on the unshifted key (BracketRight)"));
            check(chords.constFirst().modifiers() == mods, QStringLiteral("with the modifiers it was pressed with"));
        }
        check(dispatcher->dispatch(commandcore::Chord(Qt::Key_BraceRight, mods)) == false,
              QStringLiteral("the shifted symbol alone claims nothing (that is why the fold exists)"));
        redoRuns = 0;
        check(dispatcher->dispatch(commandcore::Chord(Qt::Key_BracketRight, mods)) && redoRuns == 1,
              QStringLiteral("the folded chord the capture stored runs the command"));
        check(chordText(model, QStringLiteral("redo")) == QStringLiteral("Ctrl+Shift+]"),
              QStringLiteral("the row prints the chord the way the catalogue spells it (%1)")
                  .arg(chordText(model, QStringLiteral("redo"))));
    }

    // ================================ [6] the accept mirrors only what changed
    section(QStringLiteral("[6] the accept mirrors only what the user changed"));
    {
        // Back to the shipped table, then take the snapshot the dialog takes on open.
        for (auto* command : map.commands())
            command->binding = command->defaultBinding;
        catalogue.syncBindings(map);
        const QHash<QString, QVector<commandcore::Chord>> before = registry->overrides();

        check(catalogue.applyEditedBindings(before, map) == 0,
              QStringLiteral("an untouched form rewrites no row"));

        // One edit, one row.
        model.startCapture(model.rowForId(QStringLiteral("undo")));
        model.captureKeyEvent(Qt::Key_U, Qt::ControlModifier, false);
        check(catalogue.applyEditedBindings(before, map) == 1, QStringLiteral("one edit rewrites one row"));
        check(map.get(QStringLiteral("Undo"))->binding.matchesExactlyWith(ctrl::KeyBinding(Qt::Key_U, Qt::ControlModifier)),
              QStringLiteral("and it is written in the table's own form ('%1')")
                  .arg(map.get(QStringLiteral("Undo"))->binding.text()));
        check(map.get(QStringLiteral("Redo"))->binding.matchesExactlyWith(map.get(QStringLiteral("Redo"))->defaultBinding),
              QStringLiteral("an untouched row keeps its shipped binding"));
        // The mirror re-derives from the registry, so a second accept writes the same
        // value again: idempotent in effect, not a no-op in count. (The dialog accepts
        // once; this is here so nobody later reads the count as "rows still out of date".)
        check(catalogue.applyEditedBindings(before, map) == 1
                  && map.get(QStringLiteral("Undo"))->binding.matchesExactlyWith(
                         ctrl::KeyBinding(Qt::Key_U, Qt::ControlModifier)),
              QStringLiteral("a second accept rewrites the same row with the same value"));

        // The persistence call this step leaves in place: the table's own file format.
        QTemporaryDir dir;
        check(dir.isValid(), QStringLiteral("a scratch directory for the settings file"));
        const QString path = dir.filePath(QStringLiteral("key.ini"));
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.beginGroup(QStringLiteral("keybindings"));
            map.writeTo(settings);
            settings.endGroup();
            settings.sync();
            check(settings.value(QStringLiteral("keybindings/Undo")).toString() == QStringLiteral("85,1,-1"),
                  QStringLiteral("the stored entry is the table's int triple ('%1')")
                      .arg(settings.value(QStringLiteral("keybindings/Undo")).toString()));
        }
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.beginGroup(QStringLiteral("keybindings"));
            gui::KeyCommandMap reloaded(parent);
            reloaded.readFrom(settings);
            check(reloaded.get(QStringLiteral("Undo"))->binding.matchesExactlyWith(
                      ctrl::KeyBinding(Qt::Key_U, Qt::ControlModifier)),
                  QStringLiteral("re-reading the file gives back the captured chord"));
            const auto chord = gui::CommandCatalogue::chordFor(reloaded.get(QStringLiteral("Undo"))->binding);
            check(chord && *chord == commandcore::Chord(Qt::Key_U, Qt::ControlModifier),
                  QStringLiteral("and it converts to the chord the registry resolves"));
        }

        // A CLEARED row: unwritten from the file, so the shipped default comes back.
        const QHash<QString, QVector<commandcore::Chord>> beforeClear = registry->overrides();
        model.startCapture(model.rowForId(QStringLiteral("redo")));
        model.captureKeyEvent(Qt::Key_Delete, Qt::NoModifier, false);
        check(catalogue.applyEditedBindings(beforeClear, map) == 1,
              QStringLiteral("a cleared row is mirrored too"));
        check(!map.get(QStringLiteral("Redo"))->binding.isValidBinding(),
              QStringLiteral("the table row holds no key"));
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.beginGroup(QStringLiteral("keybindings"));
            map.writeTo(settings);
            settings.endGroup();
            settings.sync();
            // The old format's "no key" is the invalid triple, and it is an ENTRY: an
            // absent one would mean "the shipped default applies", which is the state the
            // user just rejected.
            check(settings.value(QStringLiteral("keybindings/Redo")).toString() == QStringLiteral("-1,0,-1"),
                  QStringLiteral("a cleared row is stored as the 'no key' triple ('%1')")
                      .arg(settings.value(QStringLiteral("keybindings/Redo")).toString()));
            settings.beginGroup(QStringLiteral("keybindings"));
            gui::KeyCommandMap cleared(parent);
            cleared.readFrom(settings);
            check(!cleared.get(QStringLiteral("Redo"))->binding.isValidBinding(),
                  QStringLiteral("and reading it back leaves the command unbound"));
        }
    }

    // ================================ [7] the two-key entry survives, and is shown
    section(QStringLiteral("[7] a stored two-key entry is state, not 'Not set'"));
    {
        ctrl::KeyBinding sequence(Qt::Key_Q, Qt::ControlModifier);
        sequence.setSubKeyCode(Qt::Key_P);
        map.get(QStringLiteral("Undo"))->binding = sequence;
        catalogue.syncBindings(map);
        check(registry->isUnbound(QStringLiteral("undo")) && chordsOf(registry, QStringLiteral("undo")).isEmpty(),
              QStringLiteral("the library publishes it as explicitly unbound (it has no chord)"));

        // The dialog tells the model which commands hold one, so the row prints the
        // binding the application fires instead of "Not set".
        QHash<QString, QString> sequences;
        sequences.insert(QStringLiteral("undo"), sequence.text());
        model.setLegacySequences(sequences);
        check(chordText(model, QStringLiteral("undo")) == sequence.text() && !sequence.text().isEmpty(),
              QStringLiteral("the row reads '%1'").arg(sequence.text()));
        check(role(model, QStringLiteral("undo"), EditorModel::SequenceRole).toBool(),
              QStringLiteral("and reports itself as a sequence"));
        check(!role(model, QStringLiteral("undo"), EditorModel::UnboundRole).toBool(),
              QStringLiteral("it is bound, just not in a form a chord can hold"));

        // An accept that does not touch it must not erase it: a two-key entry has no
        // chord to mirror, and the table is the only place it lives.
        const QHash<QString, QVector<commandcore::Chord>> before = registry->overrides();
        check(catalogue.applyEditedBindings(before, map) == 0,
              QStringLiteral("the untouched two-key row is not rewritten"));
        check(map.get(QStringLiteral("Undo"))->binding.hasSubKeyCode()
                  && map.get(QStringLiteral("Undo"))->binding.subKeyCode() == Qt::Key_P,
              QStringLiteral("and the table still holds the sequence"));

        // Replacing it with a chord IS an edit: the row stops showing the sequence and the
        // table gets the chord (command-core does not model multi-stroke bindings, so this
        // is the one way in or out of the form now).
        model.startCapture(model.rowForId(QStringLiteral("undo")));
        check(chordText(model, QStringLiteral("undo")) == sequence.text(),
              QStringLiteral("while capturing, the row still shows what it holds"));
        model.captureKeyEvent(Qt::Key_Y, Qt::ControlModifier, false);
        check(!role(model, QStringLiteral("undo"), EditorModel::SequenceRole).toBool(),
              QStringLiteral("an accepted chord supersedes the sequence"));
        check(chordText(model, QStringLiteral("undo")) == QStringLiteral("Ctrl+Y"),
              QStringLiteral("and the row shows the chord (%1)").arg(chordText(model, QStringLiteral("undo"))));

        // CANCEL first, because the two outcomes are alternatives: the registry goes back
        // to the snapshot and the dialog re-seeds the model from the table (which a cancel
        // never touched), so the row reads the sequence it still has.
        registry->setOverrides(before);
        model.setLegacySequences(sequences);
        check(map.get(QStringLiteral("Undo"))->binding.hasSubKeyCode(), QStringLiteral("the table still holds it"));
        check(chordText(model, QStringLiteral("undo")) == sequence.text(),
              QStringLiteral("a cancel shows the sequence again ('%1')").arg(chordText(model, QStringLiteral("undo"))));

        // ACCEPT instead: the same capture, mirrored this time.
        registry->setOverrides(before);
        model.setLegacySequences(sequences);
        model.startCapture(model.rowForId(QStringLiteral("undo")));
        model.captureKeyEvent(Qt::Key_Y, Qt::ControlModifier, false);
        check(catalogue.applyEditedBindings(before, map) == 1
                  && map.get(QStringLiteral("Undo"))->binding.matchesExactlyWith(
                         ctrl::KeyBinding(Qt::Key_Y, Qt::ControlModifier))
                  && !map.get(QStringLiteral("Undo"))->binding.hasSubKeyCode(),
              QStringLiteral("the accept replaces the two-key entry with the captured chord"));
    }

    // ================================ [8] a menu command's key survives the resync
    section(QStringLiteral("[8] a menu-only command's key survives the post-dialog resync"));
    {
        int aboutRuns = 0;
        catalogue.setMenuRun(QStringLiteral("about"), [&aboutRuns]() { ++aboutRuns; });
        model.startCapture(model.rowForId(QStringLiteral("about")));
        model.captureKeyEvent(Qt::Key_F9, Qt::ControlModifier, false);
        check(chordsOf(registry, QStringLiteral("about")).size() == 1,
              QStringLiteral("the menu command holds the captured chord"));

        // MainMenuBar calls this after the dialog closes. The table has no row for a
        // menu-only command, so republishing must MERGE rather than replace or the key the
        // editor just set would vanish the moment the dialog closed (step A5's store is
        // what makes it survive a restart).
        catalogue.syncBindings(map);
        check(chordsOf(registry, QStringLiteral("about")).size() == 1,
              QStringLiteral("republishing the table keeps it"));
        aboutRuns = 0;
        check(dispatcher->dispatch(commandcore::Chord(Qt::Key_F9, Qt::ControlModifier)) && aboutRuns == 1,
              QStringLiteral("and the key still runs its command"));
    }

    // ================================ [9] the real scene
    section(QStringLiteral("[9] the real dialog scene"));
    {
        // The scene's glyphs are read from a scratch dir the application tints on startup
        // (theme::tintIcons -> setIconDir); doing the same here keeps the log readable
        // instead of one "Cannot open: file:///..." per Image.
        gui::QmlTheme theme;
        QTemporaryDir iconDir;
        check(iconDir.isValid(), QStringLiteral("a scratch dir for the tinted icons"));
        theme::tintIcons(QStringLiteral(AE_ICON_SRC), iconDir.path(), theme::Colors::current());
        theme::setIconDir(iconDir.path());

        QQmlEngine engine;
        // NOT "model": a ListView's own `model` property shadows the context property.
        engine.rootContext()->setContextProperty(QStringLiteral("keyBindingModel"), &model);
        engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);

        QQmlComponent component(
            &engine, QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/KeyBindingDialog.qml"))
        );
        check(component.status() == QQmlComponent::Ready, QStringLiteral("the dialog's QML is Ready"));
        if (component.isError()) {
            QTextStream(stderr) << "the key-bindings dialog's QML does not load:\n";
            for (const QQmlError& error : component.errors())
                QTextStream(stderr) << "  " << error.toString() << "\n";
        }
        check(!component.isError(), QStringLiteral("and it reports no error"));

        QObject* created = component.create();
        auto* root = qobject_cast<QQuickItem*>(created);
        check(root != nullptr, QStringLiteral("the scene builds an Item root"));
        if (!root)
            return; // the failed check above is the failure

        QQuickWindow window;
        window.resize(900, 560);
        window.show();
        root->setParentItem(window.contentItem());
        root->setWidth(window.width());
        root->setHeight(window.height());
        check(pumpUntil([&] { return root->height() > 0 && rowsAreLaidOut(root->findChild<QQuickItem*>(QStringLiteral("keyBindingList"))); }),
              QStringLiteral("the scene lays its rows out"));

        check(root->property("currentCategory").toString() == QStringLiteral("edit"),
              QStringLiteral("the first category is the opening tab ('%1')")
                  .arg(root->property("currentCategory").toString()));
        const qreal wanted = root->implicitHeight();
        check(wanted > 300 && wanted < 900,
              QStringLiteral("the scene reports a sane height for the shell to size to (%1)").arg(wanted));

        QQuickItem* list = root->findChild<QQuickItem*>(QStringLiteral("keyBindingList"));
        check(list != nullptr, QStringLiteral("the binding list is addressable"));
        if (!list)
            return; // the failed check above is the failure
        QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, 0), Q_ARG(int, 0));
        check(pumpUntil([&] { return rowsAreLaidOut(list); }), QStringLiteral("row 0 is laid out"));

        QQuickItem* first = nullptr;
        pumpUntil([&] {
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, first), Q_ARG(int, 0));
            return first != nullptr;
        });
        QQuickItem* field = fieldAt(list, 0);
        check(field != nullptr, QStringLiteral("the first row's chord field is in the scene"));
        if (!field)
            return; // the failed check above is the failure
        check(field->property("accessibleName").toString() == QStringLiteral("Undo"),
              QStringLiteral("the chord field carries its command's title as its accessible name"));

        // A key pressed in the REAL scene's field reaches the model - the field's
        // Keys.onPressed handler is the wiring, so poking the model would prove nothing.
        QPointer<QQuickItem> stale(field);
        check(sendKey(field, Qt::Key_F5), QStringLiteral("the chord field consumes the key it captures"));
        check(chordText(model, QStringLiteral("undo")) == QStringLiteral("F5"),
              QStringLiteral("a real key press through the scene writes the row (%1)")
                  .arg(chordText(model, QStringLiteral("undo"))));
        // The library RESETS its model on every binding change (it re-reads the joined
        // chord text from the registry), so the view rebuilds its delegates' contents.
        // The field itself survives, which is why the form keeps its focus after an edit;
        // the next key below is poked after the event loop has run, the way a user's next
        // keystroke arrives (a key sent into the field in the SAME stack frame as the
        // reset is not delivered - measured here, which is why fieldAt() spins).
        check(!stale.isNull(), QStringLiteral("the row's chord field survives the model reset"));

        field = fieldAt(list, 0);
        check(field != nullptr, QStringLiteral("the row is addressable again"));
        if (!field)
            return; // the failed check above is the failure
        check(sendKey(field, Qt::Key_Delete), QStringLiteral("and it consumes the clear key too"));
        check(chordText(model, QStringLiteral("undo")).isEmpty(),
              QStringLiteral("Delete pressed in the scene clears the row"));

        // The keyboard stays with the field it was in: the library's reset rebuilds the
        // rows' contents but not the row, which is what lets a user correct a chord twice
        // without clicking again (and what keeps Tab moving to the next command).
        // The focus question is asked of the WINDOW, never of a held item pointer: the
        // view is free to destroy a delegate, and a check that reads a freed item is how a
        // test lies. "Who has the keyboard" is also exactly what the user notices.
        const auto focusedCommand = [&window]() {
            auto* focused = qobject_cast<QQuickItem*>(window.activeFocusItem());
            if (!focused || focused->objectName() != QLatin1String("keyBindingField"))
                return QString();
            return focused->property("accessibleName").toString();
        };
        field = fieldAt(list, 0);
        check(field != nullptr, QStringLiteral("the edit row is there"));
        if (!field)
            return; // the failed check above is the failure
        field->forceActiveFocus();
        check(pumpUntil([&] { return focusedCommand() == QStringLiteral("Undo"); }),
              QStringLiteral("the field takes the keyboard"));
        check(focusedCommand() == QStringLiteral("Undo"), QStringLiteral("clicking the field gives it the keyboard"));
        check(sendKey(field, Qt::Key_F4), QStringLiteral("and captures the key it is given"));
        check(chordText(model, QStringLiteral("undo")) == QStringLiteral("F4"),
              QStringLiteral("the focused row really changed (%1)").arg(chordText(model, QStringLiteral("undo"))));
        check(pumpUntil([&] { return focusedCommand() == QStringLiteral("Undo"); }),
              QStringLiteral("the keyboard stays on the edited command"));
        check(focusedCommand() == QStringLiteral("Undo"),
              QStringLiteral("and the keyboard stays on the command that was edited ('%1')").arg(focusedCommand()));

        // The tab strip switches THE ROWS. "Tools" is a category the key table declares, and
        // the first row (Undo, an edit command) must be gone while a Tools row is up - which
        // only a bound tab does.
        first = nullptr;
        QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, first), Q_ARG(int, 0));
        root->setProperty("currentCategory", QStringLiteral("tools"));
        check(pumpUntil([&] { return first != nullptr && !first->isVisible(); }),
              QStringLiteral("the other category's rows hide"));
        check(first != nullptr && !first->isVisible(),
              QStringLiteral("switching the tab hides the other category's rows"));
        int visibleRows = 0;
        for (int row = 0; row < list->property("count").toInt(); ++row) {
            QQuickItem* delegate = nullptr;
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, delegate), Q_ARG(int, row));
            if (delegate && delegate->isVisible())
                ++visibleRows;
        }
        check(visibleRows > 0, QStringLiteral("and shows the category it switched to (%1 rows)").arg(visibleRows));
        root->setProperty("currentCategory", QStringLiteral("edit"));
        check(pumpUntil([&] { return first != nullptr && first->isVisible(); }),
              QStringLiteral("the edit rows come back"));
        check(first != nullptr && first->isVisible(), QStringLiteral("switching back shows the edit rows again"));
    }
    }
};

QTEST_MAIN(TestBindingEditor)

#include "binding_editor.moc"
