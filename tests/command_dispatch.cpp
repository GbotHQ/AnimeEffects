// THE KEY PATH'S GATE (command-core migration, step A2).
//
// Step A1 made the library's catalogue agree with KeyCommandMap's table. This step
// makes the library DELIVER: MainWindow::keyPressEvent/keyReleaseEvent hand the event
// to commandcore::Dispatcher (through gui::KeyCommandDelivery) instead of to
// gui::KeyCommandInvoker, and the catalogue - which until now only described the table
// - subscribes one handler per command so a resolved chord runs what the invoker ran.
//
// The questions below are the ones a user would notice if they broke, so each is asked
// through the real objects the window uses (KeyCommandMap -> CommandCatalogue ->
// KeyCommandDelivery -> commandcore::Dispatcher), never through a stand-in:
//
//   [1] the auto-repeat policy moved from a hard-coded list in the window to the three
//       commands' own `repeats` flag - and it is those three and only those;
//   [2] EVERY shipped key still runs the command it names, once per press, including
//       the ones on Shift's shifted symbol;
//   [3] Shift's symbol folds back onto its key (Qt delivers "}" for Shift+"]");
//   [4] a held key repeats where the command allows it, never for the three, and the
//       user's `keyDelay` setting is what throttles the rest (125 ms by default);
//   [5] a TEXT FIELD keeps its keys. This is the one that cannot be argued: the same
//       key that runs a command when the window has it types a character when a
//       QLineEdit has it, because Qt's focus walk delivers to the focus widget first
//       and the window only ever sees what is left. It is also why delivery is
//       Dispatcher::Install::Manual with no event filter (asserted in [5]);
//   [6] Enter and Escape inside a dialog stay the dialog's;
//   [7] a user's stored bindings are what resolve - both a one-combination rebind and
//       the two-key form (Ctrl+Q then P), which command-core cannot hold and the
//       application therefore completes itself - and a rebind through the dialog is
//       live on the next key, not at the next launch;
//   [8] a listener added AFTER delivery still runs (the subscriber reads the live
//       listener list, which is the invoker's rule).
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/command_dispatch
//
// harness: Qt Test (QApplication; offscreen, no GL). TWO cases: [1]-[7] share ONE
// sequential scene (the same map/catalogue/delivery and their counters), so they are
// one case deliberately; [8] builds its own scene and is its own case.
#include <QApplication>
#include <QTest>
#include <QDialog>
#include <QHash>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QVBoxLayout>
#include <QWidget>

#include <optional>

#include "commandcore/chord.h"
#include "commandcore/dispatcher.h"
#include "commandcore/registry.h"

#include "ctrl/KeyBinding.h"
#include "gui/CommandCatalogue.h"
#include "gui/KeyCommandDelivery.h"
#include "gui/KeyCommandMap.h"

namespace {

// Non-fatal: a case reports every failed contract it finds.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

void section(const QString& aTitle) {
    QTextStream(stdout) << "\n-- " << aTitle << "\n";
}

void note(const QString& aText) {
    QTextStream(stdout) << "      " << aText << "\n";
}

// A key as the platform delivers it: one press or release, optionally one the platform
// repeated, and with the text a text field would insert.
bool sendKey(
    QWidget* aReceiver, QEvent::Type aType, int aKey, Qt::KeyboardModifiers aModifiers = Qt::NoModifier,
    const QString& aText = QString(), bool aRepeat = false
) {
    QKeyEvent event(aType, aKey, aModifiers, aText, aRepeat);
    QCoreApplication::sendEvent(aReceiver, &event);
    return event.isAccepted();
}

// The same two calls without a widget: what MainWindow's handlers do is exactly
// `press()`/`release()` on one event.
bool pressKey(gui::KeyCommandDelivery& aDelivery, int aKey, Qt::KeyboardModifiers aModifiers = Qt::NoModifier, bool aRepeat = false) {
    QKeyEvent event(QEvent::KeyPress, aKey, aModifiers, QString(), aRepeat);
    return aDelivery.press(event);
}

bool releaseKey(gui::KeyCommandDelivery& aDelivery, int aKey, Qt::KeyboardModifiers aModifiers = Qt::NoModifier, bool aRepeat = false) {
    QKeyEvent event(QEvent::KeyRelease, aKey, aModifiers, QString(), aRepeat);
    return aDelivery.release(event);
}

// The key Qt DELIVERS for a binding: a Shift binding on a punctuation key arrives as
// the shifted SYMBOL (BraceRight for BracketRight), which is the whole reason the fold
// exists. The shipped table uses two of them.
int deliveredKey(const ctrl::KeyBinding& aBinding) {
    if (aBinding.hasShiftModifier()) {
        if (aBinding.keyCode() == Qt::Key_BracketRight)
            return Qt::Key_BraceRight;
        if (aBinding.keyCode() == Qt::Key_BracketLeft)
            return Qt::Key_BraceLeft;
    }
    return aBinding.keyCode();
}

// The window's two lines: MainWindow::keyPressEvent/keyReleaseEvent, reduced to what
// this test needs to stand in for the main window. A test CANNOT build gui::MainWindow
// (it needs ctrl::System, a GL context and the whole dock), so the delivery is driven
// through this widget for the focus-walk sections - and directly (pressKey/releaseKey)
// everywhere else, which is the same call.
class KeyWindow: public QWidget {
public:
    explicit KeyWindow(gui::KeyCommandDelivery& aDelivery): mDelivery(aDelivery) {}

protected:
    void keyPressEvent(QKeyEvent* aEvent) override {
        if (mDelivery.press(*aEvent)) {
            aEvent->accept();
            return;
        }
        QWidget::keyPressEvent(aEvent);
    }
    void keyReleaseEvent(QKeyEvent* aEvent) override {
        if (mDelivery.release(*aEvent)) {
            aEvent->accept();
            return;
        }
        QWidget::keyReleaseEvent(aEvent);
    }

private:
    gui::KeyCommandDelivery& mDelivery;
};

// The widget the platform would hand a key to. Offscreen there need not be an active
// window, in which case the caller addresses the widget directly (QWidget::event still
// runs the same propagation walk from there).
QWidget* focusOr(QWidget* aFallback) {
    if (QWidget* focus = QApplication::focusWidget())
        return focus;
    return aFallback;
}

} // namespace

class TestCommandDispatch: public QObject {
    Q_OBJECT

private slots:
    void dispatch() {
    QTemporaryDir temp;
    // The dispatcher keeps the clock as a std::function, so what it points at has to
    // outlive the dispatcher, not the block that installed it (ASan caught the first
    // version reading a dead stack slot from section [5]).
    qint64 now = 5000;

    // ---- the table, as the application builds it -----------------------------
    // The shipped table, with no stored entry: [2] is a statement about what ships.
    QWidget parent;
    gui::KeyCommandMap map(parent);
    {
        QTemporaryDir stored;
        QSettings settings(stored.filePath(QStringLiteral("keybindings.ini")), QSettings::IniFormat);
        settings.beginGroup(QStringLiteral("keybindings"));
        map.readFrom(settings);
        settings.endGroup();
    }

    gui::CommandCatalogue catalogue;
    catalogue.setRows(map.rows());

    // Every command gets one counting listener, keyed by the table key. The delivery is
    // constructed AFTER them on purpose: its constructor is what subscribes a command to
    // the registry, and a command without listeners is not subscribed.
    QHash<QString, int> runs;
    QHash<QString, int> releases;
    for (auto* command : map.commands()) {
        const QString key = command->key;
        command->addListener([&runs, key]() { ++runs[key]; });
    }

    // The two held commands also count their release (they arm a canvas drag). The
    // press half stays the counter above; the empty lambda is only there because a
    // listener is a (press, release) pair - an empty std::function in the press list
    // would be called like any other.
    for (const char* held : {"MoveCanvas", "RotateCanvas"}) {
        if (auto* command = map.get(QString::fromLatin1(held))) {
            const QString key = command->key;
            command->addListener([]() {}, [&releases, key]() { ++releases[key]; });
        }
    }

    gui::KeyCommandDelivery delivery(catalogue, map);

    // ============================================================ [1] repeat policy
    section(QStringLiteral("[1] the auto-repeat policy is data on the three commands"));
    {
        const QStringList holdCommands = {
            QStringLiteral("move-canvas"),
            QStringLiteral("rotate-canvas"),
            QStringLiteral("save-project"),
        };
        note(QStringLiteral("the window used to hard-code: MoveCanvas, RotateCanvas, SaveProject"));

        int declaredHold = 0;
        int wrong = 0;
        for (const commandcore::CommandSpec& spec : catalogue.specs()) {
            const bool expected = !holdCommands.contains(spec.id);
            if (!spec.repeats)
                ++declaredHold;
            if (spec.repeats != expected) {
                ++wrong;
                check(false, QStringLiteral("'%1': repeats is %2").arg(spec.id).arg(spec.repeats));
            }
        }
        check(wrong == 0, QStringLiteral("no other command declares repeats = false"));
        check(declaredHold == holdCommands.size(),
              QStringLiteral("exactly the three hold commands declare repeats = false (%1)").arg(declaredHold));

        // The dispatcher reads that flag off the registry, so the two cannot disagree.
        bool agree = true;
        for (const QString& id : holdCommands) {
            agree = agree && catalogue.registry() && !catalogue.registry()->repeats(id);
        }
        check(agree, QStringLiteral("the registry reports repeats = false for all three"));
        check(catalogue.registry() && catalogue.registry()->repeats(QStringLiteral("undo")),
              QStringLiteral("and repeats = true for a command that may repeat"));
    }

    // ================================================== [2] every shipped key still runs
    section(QStringLiteral("[2] every shipped key still runs the command it names"));
    {
        check(map.commands().size() == catalogue.specs().size(),
              QStringLiteral("the table holds %1 commands, all with one-combination defaults")
                  .arg(map.commands().size()));

        int sent = 0;
        int mismatched = 0;
        for (auto* command : map.commands()) {
            // The chord is the catalogue's conversion of the SAME binding, so the event
            // this test sends and the default the library holds cannot disagree; the key
            // is what Qt DELIVERS (the shifted symbol), not the spelling.
            const std::optional<commandcore::Chord> chord = gui::CommandCatalogue::chordFor(command->binding);
            if (!chord) {
                ++mismatched;
                check(false, QStringLiteral("'%1': the binding has no chord form").arg(command->key));
                continue;
            }
            const int key = deliveredKey(command->binding);
            const bool consumed = pressKey(delivery, key, chord->modifiers());
            ++sent;
            if (!consumed) {
                ++mismatched;
                check(false, QStringLiteral("'%1' (%2): the key was not consumed")
                                 .arg(command->key, command->binding.text()));
            }
            releaseKey(delivery, key, chord->modifiers());
            if (runs.value(command->key) != 1) {
                ++mismatched;
                check(false, QStringLiteral("'%1' (%2): ran %3 times")
                                 .arg(command->key, command->binding.text())
                                 .arg(runs.value(command->key)));
            }
        }
        check(mismatched == 0,
              QStringLiteral("%1 shipped keys each ran their own command exactly once").arg(sent));
        check(sent == map.commands().size(),
              QStringLiteral("and the loop covered every command in the table"));
        runs.clear();
        releases.clear();
    }

    // ========================================================== [3] the Shift fold
    section(QStringLiteral("[3] Shift's symbol folds back onto its key"));
    {
        // Qt delivers BraceRight with Shift for "Shift+]", and the binding is spelled on
        // BracketRight: the chord an event means and the chord a default means must be
        // the same one, or every Shift+punctuation binding is silently dead.
        QKeyEvent shifted(QEvent::KeyPress, Qt::Key_BraceRight, Qt::ShiftModifier);
        const auto fromEvent = gui::KeyCommandDelivery::chordFor(shifted);
        check(fromEvent && fromEvent->text() == QStringLiteral("Shift+]"),
              QStringLiteral("BraceRight+Shift is the chord 'Shift+]' (%1)")
                  .arg(fromEvent ? fromEvent->text() : QStringLiteral("none")));

        const auto shipped = commandcore::Chord::fromString(QStringLiteral("Shift+]"));
        check(shipped && fromEvent && *shipped == *fromEvent,
              QStringLiteral("and it equals the shipped default's chord"));

        // Through the delivery: the shifted symbol reaches the HARDNESS command, not the
        // plain bracket one.
        pressKey(delivery, Qt::Key_BraceRight, Qt::ShiftModifier);
        check(runs.value(QStringLiteral("BrushHardnessIncrease")) == 1
                  && runs.value(QStringLiteral("BrushSizeIncrease")) == 0,
              QStringLiteral("Shift+] raises the hardness and does not increase the size"));
        runs.clear();
    }

    // ============================================ [4] repeats, the three, and the setting
    section(QStringLiteral("[4] a held key repeats where allowed, never for the three"));
    {
        // The repeat window is the subject here, so the dispatcher's clock is a seam:
        // advancing it states "140 ms later" exactly, where a real sleep was both the
        // slowest and the flakiest part of this gate (R3).
        delivery.dispatcher()->setNowMsForTesting([&now] { return now; });
        QSettings empty(temp.filePath(QStringLiteral("empty.ini")), QSettings::IniFormat);
        check(gui::KeyCommandDelivery::repeatDelayMsFrom(empty) == 125,
              QStringLiteral("the delay defaults to 125 ms"));
        delivery.applyRepeatDelay(empty);
        check(delivery.dispatcher() && delivery.dispatcher()->repeatDelayMs() == 125,
              QStringLiteral("and the dispatcher holds it"));

        // Ctrl+Right: one frame to the right, a command that MAY repeat.
        pressKey(delivery, Qt::Key_Right, Qt::ControlModifier);
        check(runs.value(QStringLiteral("MoveRight")) == 1, QStringLiteral("the press runs once"));

        const bool firstRepeat = pressKey(delivery, Qt::Key_Right, Qt::ControlModifier, true);
        check(firstRepeat && runs.value(QStringLiteral("MoveRight")) == 1,
              QStringLiteral("a repeat inside the 125 ms is consumed and does not run"));

        now += 140;
        pressKey(delivery, Qt::Key_Right, Qt::ControlModifier, true);
        check(runs.value(QStringLiteral("MoveRight")) == 2,
              QStringLiteral("a repeat after the delay runs again"));

        pressKey(delivery, Qt::Key_Right, Qt::ControlModifier, true);
        check(runs.value(QStringLiteral("MoveRight")) == 2,
              QStringLiteral("and the delay restarts from that repeat"));

        // The user's own value: the general settings dialog writes this key.
        QSettings slower(temp.filePath(QStringLiteral("keydelay.ini")), QSettings::IniFormat);
        slower.setValue(QStringLiteral("generalsettings/keybindings/keyDelay"), 400);
        delivery.applyRepeatDelay(slower);
        check(gui::KeyCommandDelivery::repeatDelayMsFrom(slower) == 400
                  && delivery.dispatcher()->repeatDelayMs() == 400,
              QStringLiteral("a stored keyDelay of 400 ms becomes the dispatcher's delay"));

        runs.clear();
        pressKey(delivery, Qt::Key_Right, Qt::ControlModifier);
        now += 150;
        pressKey(delivery, Qt::Key_Right, Qt::ControlModifier, true);
        check(runs.value(QStringLiteral("MoveRight")) == 1,
              QStringLiteral("at 400 ms a repeat at 150 ms is dropped"));
        now += 300;
        pressKey(delivery, Qt::Key_Right, Qt::ControlModifier, true);
        check(runs.value(QStringLiteral("MoveRight")) == 2,
              QStringLiteral("and one at 450 ms runs"));

        // Space: Move canvas, repeats = false (holding it pans; it must not pan per repeat).
        runs.clear();
        delivery.applyRepeatDelay(empty); // 125 ms again, so only the policy can stop it
        pressKey(delivery, Qt::Key_Space);
        check(runs.value(QStringLiteral("MoveCanvas")) == 1, QStringLiteral("Space (Move canvas) runs once"));
        now += 140;
        const bool heldRepeat = pressKey(delivery, Qt::Key_Space, Qt::NoModifier, true);
        check(heldRepeat && runs.value(QStringLiteral("MoveCanvas")) == 1,
              QStringLiteral("a held Space is CONSUMED but never runs again"));
        check(releases.value(QStringLiteral("MoveCanvas")) == 0,
              QStringLiteral("a repeat release does not end the command"));
        releaseKey(delivery, Qt::Key_Space);
        check(releases.value(QStringLiteral("MoveCanvas")) == 1,
              QStringLiteral("its release runs the releaser once (the pan ends)"));
        runs.clear();
        releases.clear();

        // A release belongs to the press of the same KEY, not to the chord it would
        // resolve to now. Measured against the real dispatcher (AE_KEY_TRACE): a user who
        // lets go of Shift before Space delivers a BARE Space release, and resolving that
        // by chord ends Move canvas while Rotate canvas (Shift+Space) stays armed for the
        // rest of the session. Shift up, then Space up: Rotate canvas must be the one
        // released, and Move canvas must not be touched.
        pressKey(delivery, Qt::Key_Space, Qt::ShiftModifier);
        check(runs.value(QStringLiteral("RotateCanvas")) == 1,
              QStringLiteral("Shift+Space arms Rotate canvas"));
        check(!releaseKey(delivery, Qt::Key_Shift, Qt::NoModifier),
              QStringLiteral("releasing Shift on its own is nobody's command"));
        releaseKey(delivery, Qt::Key_Space, Qt::NoModifier);
        check(releases.value(QStringLiteral("RotateCanvas")) == 1,
              QStringLiteral("the bare Space release ends Rotate canvas, the key it was pressed with"));
        check(releases.value(QStringLiteral("MoveCanvas")) == 0,
              QStringLiteral("and it does not release Move canvas, whose chord that release spells"));

        // The same rule for REPEATS: a modifier coming up mid-hold must not turn the
        // repeats (or the release) into another command. Measured live: without this the
        // repeats re-armed the bare chord, and the release ended Move canvas while
        // Rotate canvas stayed armed for the rest of the session.
        runs.clear();
        releases.clear();
        pressKey(delivery, Qt::Key_Space, Qt::ShiftModifier);
        pressKey(delivery, Qt::Key_Space, Qt::NoModifier, /*aRepeat=*/true);
        check(runs.value(QStringLiteral("MoveCanvas")) == 0,
              QStringLiteral("a repeat after Shift came up does not run Move canvas"));
        releaseKey(delivery, Qt::Key_Space, Qt::NoModifier);
        check(releases.value(QStringLiteral("RotateCanvas")) == 1
                  && releases.value(QStringLiteral("MoveCanvas")) == 0,
              QStringLiteral("and the release still ends Rotate canvas, the chord the press armed"));
        runs.clear();
        releases.clear();
    }

    // ===================================== [5] a text field keeps its keys
    section(QStringLiteral("[5] a text field keeps its keys"));
    {
        check(delivery.dispatcher()->install() == commandcore::Dispatcher::Install::Manual,
              QStringLiteral("delivery is Install::Manual: this application keeps the event"));
        check(delivery.dispatcher()->target() == nullptr,
              QStringLiteral("and the dispatcher has no target, so no event filter is installed"));

        KeyWindow window(delivery);
        window.setFocusPolicy(Qt::StrongFocus);
        auto* layout = new QVBoxLayout(&window);
        auto* field = new QLineEdit(&window);
        layout->addWidget(field);
        window.resize(320, 120);
        window.show();
        window.activateWindow();
        field->setFocus(Qt::OtherFocusReason);
        QApplication::processEvents();
        note(QStringLiteral("focus widget: %1")
                 .arg(QApplication::focusWidget() == field ? QStringLiteral("the line edit")
                      : QApplication::focusWidget() == &window ? QStringLiteral("the window")
                                                                : QStringLiteral("none (offscreen)")));

        // X is bound to swap-mask-value, and it is a BARE PRINTABLE key: exactly the case
        // a tool key must lose to a text field.
        runs.clear();
        sendKey(focusOr(field), QEvent::KeyPress, Qt::Key_X, Qt::NoModifier, QStringLiteral("x"));
        check(field->text() == QStringLiteral("x"), QStringLiteral("the line edit got the key and typed it"));
        check(runs.value(QStringLiteral("SwapMaskValue")) == 0,
              QStringLiteral("and the command bound to X did NOT run"));
        sendKey(focusOr(field), QEvent::KeyRelease, Qt::Key_X);

        // The control: the same key, with the window as the receiver, is the command's.
        sendKey(&window, QEvent::KeyPress, Qt::Key_X);
        check(runs.value(QStringLiteral("SwapMaskValue")) == 1,
              QStringLiteral("the same key with the window as the receiver runs the command"));
        check(field->text() == QStringLiteral("x"),
              QStringLiteral("and the line edit still holds just its own character"));
        sendKey(&window, QEvent::KeyRelease, Qt::Key_X);

        // A chord with a modifier is the command's whatever has focus? No - a text field
        // accepts Ctrl+A and Ctrl+Z itself, and that is Qt's decision, not this window's.
        runs.clear();
        field->clear();
        field->insert(QStringLiteral("abc"));
        field->selectAll();
        sendKey(focusOr(field), QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        check(runs.value(QStringLiteral("Copy")) == 0,
              QStringLiteral("Ctrl+C over a selected field text does not run the timeline's Copy"));
        runs.clear();
    }

    // ======================================== [6] Enter and Escape in a dialog
    section(QStringLiteral("[6] Enter and Escape in a dialog stay the dialog's"));
    {
        QDialog dialog;
        auto* layout = new QVBoxLayout(&dialog);
        auto* field = new QLineEdit(&dialog);
        layout->addWidget(field);
        auto* ok = new QPushButton(QStringLiteral("OK"), &dialog);
        ok->setDefault(true);
        layout->addWidget(ok);
        QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
        dialog.resize(260, 140);
        dialog.show();
        field->setFocus(Qt::OtherFocusReason);
        QApplication::processEvents();

        runs.clear();
        sendKey(&dialog, QEvent::KeyPress, Qt::Key_Return);
        check(dialog.result() == QDialog::Accepted,
              QStringLiteral("Enter presses the dialog's default button"));
        sendKey(&dialog, QEvent::KeyPress, Qt::Key_Escape);
        check(dialog.result() == QDialog::Rejected, QStringLiteral("Escape rejects the dialog"));
        check(runs.isEmpty(), QStringLiteral("and no command ran: neither key is a shortcut"));

        // A field inside the dialog keeps the bound key too (the dialog is its own
        // window, so the main window's path is never reached).
        dialog.show();
        field->setFocus(Qt::OtherFocusReason);
        QApplication::processEvents();
        sendKey(focusOr(field), QEvent::KeyPress, Qt::Key_X, Qt::NoModifier, QStringLiteral("x"));
        check(field->text() == QStringLiteral("x") && runs.isEmpty(),
              QStringLiteral("its field types a bound key without running the command"));
    }

    // ============================== [7] the user's stored bindings are what resolve
    section(QStringLiteral("[7] a stored rebinding and the two-key form still resolve"));
    {
        // A second table with two stored entries, exactly as the LEGACY settings file
        // carries them: a one-combination rebind and a two-key sequence. Since step A5
        // the store imports the old group once and applies the registry's overrides; the
        // sequence has no chord form, so the table stays its home.
        QTemporaryDir dir;
        QSettings settings(dir.filePath(QStringLiteral("keybindings.ini")), QSettings::IniFormat);
        QWidget storedParent;
        gui::KeyCommandMap storedMap(storedParent);
        {
            ctrl::KeyBinding twoKey(Qt::Key_Z, Qt::ControlModifier);
            twoKey.setSubKeyCode(Qt::Key_P);
            ctrl::KeyBinding rebound(Qt::Key_S, Qt::ControlModifier | Qt::AltModifier);
            settings.beginGroup(QStringLiteral("keybindings"));
            settings.setValue(QStringLiteral("Undo"), twoKey.serialValue());
            settings.setValue(QStringLiteral("SaveProject"), rebound.serialValue());
            storedMap.readFrom(settings);
            settings.endGroup();
        }
        gui::CommandCatalogue storedCatalogue;
        storedCatalogue.setRows(storedMap.rows());
        storedCatalogue.setMenuCommands();
        storedCatalogue.loadBindings(settings, storedMap);

        QHash<QString, int> storedRuns;
        for (auto* command : storedMap.commands()) {
            const QString key = command->key;
            command->addListener([&storedRuns, key]() { ++storedRuns[key]; });
        }
        gui::KeyCommandDelivery storedDelivery(storedCatalogue, storedMap);

        // command-core models ONE combination per binding, so a two-key entry has no
        // chord form. The catalogue publishes it as explicitly UNBOUND rather than as its
        // shipped default: that is what makes the first key fall through instead of
        // running half of the user's binding. (A1's unrepresentableDefaults speaks about
        // the SHIPPED table, which is representable here; a user's two-key entry has no
        // report of its own until the store's LegacyImport in step A5.)
        check(storedCatalogue.registry()->isUnbound(QStringLiteral("undo"))
                  && storedCatalogue.registry()->bindings(QStringLiteral("undo")).isEmpty(),
              QStringLiteral("the two-key entry is published as explicitly unbound"));

        // The two-key form: the first key is a prefix, and it must NOT resolve to the
        // shipped Ctrl+Z default - the user replaced that binding.
        check(!pressKey(storedDelivery, Qt::Key_Z, Qt::ControlModifier)
                  && storedRuns.value(QStringLiteral("Undo")) == 0,
              QStringLiteral("with a two-key entry, Ctrl+Z alone runs nothing"));
        check(pressKey(storedDelivery, Qt::Key_P) && storedRuns.value(QStringLiteral("Undo")) == 1,
              QStringLiteral("the bare second key completes the binding and runs it once"));
        releaseKey(storedDelivery, Qt::Key_P);
        check(storedRuns.value(QStringLiteral("Undo")) == 1, QStringLiteral("and nothing runs twice"));

        // The one-combination rebind: the table has Ctrl+Alt+S, so Ctrl+S is nobody's.
        storedRuns.clear();
        check(!pressKey(storedDelivery, Qt::Key_S, Qt::ControlModifier)
                  && storedRuns.value(QStringLiteral("SaveProject")) == 0,
              QStringLiteral("a rebound command no longer answers its shipped chord"));
        check(pressKey(storedDelivery, Qt::Key_S, Qt::ControlModifier | Qt::AltModifier)
                  && storedRuns.value(QStringLiteral("SaveProject")) == 1,
              QStringLiteral("it answers the chord the user chose"));

        // A LIVE rebind, the way the binding editor's capture does it since step A4:
        // the chord goes into the REGISTRY, so it resolves on the next key - the defect
        // command-core's own risk list names (Sunder's rebind that waited for a restart).
        storedRuns.clear();
        storedCatalogue.registry()->setChord(
            QStringLiteral("undo"), 0, commandcore::Chord(Qt::Key_U, Qt::ControlModifier));
        check(pressKey(storedDelivery, Qt::Key_U, Qt::ControlModifier)
                  && storedRuns.value(QStringLiteral("Undo")) == 1,
              QStringLiteral("a captured chord takes effect on the next key"));
        check(!pressKey(storedDelivery, Qt::Key_Z, Qt::ControlModifier),
              QStringLiteral("and the old chord is nobody's afterwards"));
    }

    }

    void lateListener() {
    section(QStringLiteral("[8] a listener added after delivery still runs"));
    {
        QWidget lateParent;
        gui::KeyCommandMap lateMap(lateParent);
        gui::CommandCatalogue lateCatalogue;
        lateCatalogue.setRows(lateMap.rows());
        gui::KeyCommandDelivery lateDelivery(lateCatalogue, lateMap);

        int undoRuns = 0;
        // AFTER the delivery was built: the subscriber reads the live listener list, so
        // this is the invoker's `!invokers.isEmpty()` behaviour kept, and it is why
        // attach() subscribes every command rather than only the ones with a listener.
        lateMap.get(QStringLiteral("Undo"))->addListener([&undoRuns]() { ++undoRuns; });
        check(pressKey(lateDelivery, Qt::Key_Z, Qt::ControlModifier) && undoRuns == 1,
              QStringLiteral("a listener registered after attach() is delivered to"));

        // The library consumes a chord that is BOUND, listener or not (measured here so
        // no later step mistakes it for a bug): every command of this table has one, so
        // nothing that used to fall through does.
        check(pressKey(lateDelivery, Qt::Key_F1),
              QStringLiteral("a bound chord is consumed even with nothing to run it"));
    }

    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    TestCommandDispatch test;
    return QTest::qExec(&test, argc, argv);
}

#include "command_dispatch.moc"
