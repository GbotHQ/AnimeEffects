// Numeric fields and Escape: the F34 contract, offscreen.
//
// Decided 2026-09-30 (docs/export-dialog-behavior.md item 34): Escape in a numeric
// field's text-entry mode restores the value FROM WHEN THIS EDIT BEGAN - the
// field's focused moment - not the value from when the dialog opened, and the edit
// exits. Item 33 keeps the existing blur-on-Escape design.
//
// Why the obvious reading is not enough, and why the middle scenario below exists:
// a cancel path that "keeps the committed value" is USUALLY the edit-start value -
// but the owner can write `value` while an edit is open (the dialog re-syncs on
// aspect locks and range clamps; the accessibility setter writes through the same
// path), and "keep whatever the property holds now" then restores a value the
// user's edit never saw. The decided semantics name the moment - edit start - so
// the control must REMEMBER it.
//
// The control is Anie.UI's NumberField now (the shared kit), whose core keeps
// exactly that memory (`m_editValue`, restored by cancelEdit). This gate is what
// makes the AE contract, not the kit's own unit test: it drives the two fields
// this application ships - a bare `Anie.NumberField` and the real
// AeNumberField.qml wrapper - and asserts the semantics through them.
//
// The word ("Auto") is part of the same line: AeNumberField draws it from the `auto`
// property its owner sets, and a cancelled edit must report the restored value back to
// that owner - the field never decides for itself what the word means.
//
// Routing facts measured before writing this (scratch: escape-spike/):
//   * a key sent straight to an item reaches THAT item's Keys filters and its
//     editor, and does NOT bubble to ancestors - direct send is a same-item probe;
//   * a key sent to a QQuickWindow under QT_QPA_PLATFORM=offscreen is delivered to
//     the activeFocusItem and DOES bubble up the parent chain - so the window route
//     is the honest end-to-end route, and it works headless (active focus included).
// Escape is sent to the EDITOR (objectName "anieNumberFieldEditor") here because
// the control's Keys.onEscapePressed lives ON the editor - same-item delivery is
// the exact path a real keystroke takes through it.
//
// harness: Qt Test (QTEST_MAIN: a QQuickWindow and a QQmlEngine need a GUI
// application and a real (offscreen) window for the focus lifecycle). One slot
// per scenario; each builds a FRESH scene, which is what "the value at edit
// start" means and what keeps an imperative write from crossing scenarios.
#include <QAccessible>
#include <QApplication>
#include <QTest>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>
#include <memory>

#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

// Non-fatal, like the old reporter: a scenario reports its later wiring checks too.
static void check(bool ok, const QString& what) {
    QTest::qVerify(ok, "check", what.toUtf8().constData(), __FILE__, __LINE__);
}

// Send one key straight to the item (same-item delivery). The return value - the
// item accepted it - is a useful extra fact, never the assertion by itself.
static bool sendKey(
    QQuickItem* aItem, int aKey, const QString& aText = QString(),
    Qt::KeyboardModifiers aModifiers = Qt::NoModifier
) {
    QKeyEvent event(QEvent::KeyPress, aKey, aModifiers, aText);
    QCoreApplication::sendEvent(aItem, &event);
    return event.isAccepted();
}

// Type a string into whatever holds the editor's selection/caret, key by key.
static void typeText(QQuickItem* aItem, const QString& aText) {
    for (const QChar& ch : aText) sendKey(aItem, ch.unicode(), QString(ch));
}

// The screen reader's two routes, through the REAL interfaces the kit installs
// for its accessible node (not a QML helper that only tests call): a press opens
// the editor, a Value write is one edit gesture.
static QAccessibleInterface* accessibleFor(QQuickItem* aNode) {
    return aNode ? QAccessible::queryAccessibleInterface(aNode) : nullptr;
}

static bool accessiblePress(QQuickItem* aNode) {
    QAccessibleInterface* iface = accessibleFor(aNode);
    QAccessibleActionInterface* actions = iface ? iface->actionInterface() : nullptr;
    if (!actions) return false;
    actions->doAction(QAccessibleActionInterface::pressAction());
    return true;
}

static bool accessibleWrite(QQuickItem* aNode, double aValue) {
    QAccessibleInterface* iface = accessibleFor(aNode);
    QAccessibleValueInterface* value = iface ? iface->valueInterface() : nullptr;
    if (!value) return false;
    value->setCurrentValue(aValue);
    return true;
}

// One scene instance per scenario: a cancel writes `value` imperatively, and an
// imperative write destroys the QML binding that feeds the property - reusing one
// instance across scenarios would have the SECOND scenario quietly lose its owner
// link and measure nothing. A fresh scene per scenario is also what "the value at
// edit start" means: no state carries over.
struct Scene {
    QQuickItem* root = nullptr;      // the scene root (the test's frame)
    QQuickItem* owner = nullptr;     // plainOwner: external + signal counters
    QQuickItem* plain = nullptr;     // the bare Anie.NumberField (objectName "plain")
    QQuickItem* plainEdit = nullptr; // its editor ("anieNumberFieldEditor")
    QQuickItem* num = nullptr;       // the real AeNumberField (objectName "num")
    QQuickItem* numValueNode = nullptr; // its accessibility node ("anieAccessibleNumberField")
    QQuickItem* numEdit = nullptr;   // the AeNumberField's editor

    bool found() const {
        return root && owner && plain && plainEdit && num && numValueNode && numEdit;
    }
};


class TestScrubEscape : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void f34EditStartValue();
    void f34TwoEdits();
    void f34PlainCancel();
    void f34AutoWord();
    void commitPath();
    void escapeConsumed();
    void accessiblePrecision();
    void arrowSteps();
    void wheelSteps();
    void cleanupTestCase();

private:
    bool freshScene(const char* aWhat);
    void makeScene();

    gui::QmlTheme mTheme;
    QTemporaryDir mIconDir;
    QTemporaryDir mSceneDir;
    QString mScenePath;
    std::unique_ptr<QQmlEngine> mEngine;
    std::unique_ptr<QQmlComponent> mComponent;
    QQuickWindow* mWindow = nullptr;
    Scene mScene;
};

void TestScrubEscape::initTestCase() {
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // The scene's glyphs come from the tinted scratch dir (see picker_keyboard.cpp):
    // without it the log fills with "Cannot open: ...svg" and nobody reads the run.
    check(mIconDir.isValid(), QStringLiteral("a scratch dir for the tinted icons"));
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), mIconDir.path(), theme::Colors::current());
    theme::setIconDir(mIconDir.path());

    // The scene wraps the REAL controls (AeNumberField pulls in the shared kit's
    // NumberField and AeIconButton; the bare field is the same kit file) and wires
    // the owner exactly as AeNumberField wires its own owner: `value` is fed by a
    // binding, and the control's edited()/editFinished() carry writes back.
    check(mSceneDir.isValid(), QStringLiteral("a scratch dir for the scene"));
    mScenePath = mSceneDir.path() + QStringLiteral("/scene.qml");
    {
        QFile f(mScenePath);
        check(f.open(QIODevice::WriteOnly | QIODevice::Text), QStringLiteral("the scene file can be written"));
        QByteArray qml;
        qml += "import QtQuick\n";
        qml += "import Anie.UI as Anie\n";
        qml += "import \"file:" AE_QML_DIR "\"\n";
        qml += "Item {\n";
        qml += "    width: 320; height: 220\n";
        qml += "    AeTokens { id: plainTokens }\n";
        qml += "    Item {\n";
        qml += "        id: plainOwner\n";
        qml += "        objectName: \"plainOwner\"\n";
        qml += "        property real external: 95\n";
        qml += "        property int editedCount: 0\n";
        qml += "        property int finishedCount: 0\n";
        qml += "        property real lastEdited: -1000000\n";
        qml += "        Anie.NumberField {\n";
        qml += "            id: plain\n";
        qml += "            objectName: \"plain\"\n";
        qml += "            width: 72; height: 24\n";
        qml += "            tokens: plainTokens\n";
        qml += "            value: plainOwner.external\n";
        qml += "            minimum: 0; maximum: 100; step: 1; precision: 0\n";
        qml += "            onEdited: (v) => { plainOwner.editedCount++; plainOwner.lastEdited = v; plainOwner.external = v }\n";
        qml += "            onEditFinished: { plainOwner.finishedCount++ }\n";
        qml += "        }\n";
        qml += "    }\n";
        qml += "    AeNumberField {\n";
        qml += "        id: num\n";
        qml += "        objectName: \"num\"\n";
        qml += "        y: 60\n";
        qml += "        width: 140\n";
        qml += "        label: \"Width\"\n";
        qml += "        placeholder: \"Auto\"\n";
        // The scene's owner keeps its own rule - its Auto IS the negative value - which
        // is deliberately NOT the form's rule (ExportFormModel::qualityOverride is
        // a state, because a number must never MEAN the word). What this scenario pins
        // is the FIELD's half: the word is drawn from `auto`, and a cancelled edit
        // reports the restored value so the owner can put its state back.
        qml += "        property bool externalAuto: true\n";
        qml += "        auto: externalAuto\n";
        qml += "        from: -1; to: 4096; step: 1; decimals: 2\n";
        qml += "        property real external: -1\n";
        qml += "        value: external\n";
        qml += "        onValueEdited: (v) => { external = v; externalAuto = (v < 0) }\n";
        qml += "    }\n";
        qml += "}\n";
        f.write(qml);
    }

    mEngine = std::make_unique<QQmlEngine>();
    mEngine->rootContext()->setContextProperty(QStringLiteral("theme"), &mTheme);
    mComponent = std::make_unique<QQmlComponent>(mEngine.get(), QUrl::fromLocalFile(mScenePath));
    if (mComponent->isError()) {
        QTextStream(stderr) << "the scene does not load:\n";
        for (const QQmlError& error : mComponent->errors())
            QTextStream(stderr) << "  " << error.toString() << "\n";
    }
    QVERIFY2(mComponent->status() == QQmlComponent::Ready, "the scene builds");

    // A real (offscreen) window: the F34 flow is focus-driven - beginEdit() focuses
    // the editor, Escape blurs it, and onActiveFocusChanged IS the edit lifecycle.
    // Measured: under the offscreen platform forceActiveFocus() really moves the
    // window's activeFocusItem, so the lifecycle runs exactly as in the dialog.
    mWindow = new QQuickWindow();
    mWindow->resize(320, 220);
    mWindow->show();
}

void TestScrubEscape::cleanupTestCase() {
    if (mScene.root) { delete mScene.root; mScene = Scene(); }
    mComponent.reset();
    mEngine.reset();
    delete mWindow;
    mWindow = nullptr;
}

void TestScrubEscape::makeScene() {
    if (mScene.root) { delete mScene.root; mScene = Scene(); }
    QObject* created = mComponent->create();
    mScene.root = qobject_cast<QQuickItem*>(created);
    if (!mScene.root) return;
    mScene.root->setParentItem(mWindow->contentItem());
    mScene.owner = mScene.root->findChild<QQuickItem*>(QStringLiteral("plainOwner"));
    mScene.plain = mScene.root->findChild<QQuickItem*>(QStringLiteral("plain"));
    mScene.num = mScene.root->findChild<QQuickItem*>(QStringLiteral("num"));
    if (mScene.plain) mScene.plainEdit = mScene.plain->findChild<QQuickItem*>(QStringLiteral("anieNumberFieldEditor"));
    if (mScene.num) {
        mScene.numValueNode = mScene.num->findChild<QQuickItem*>(QStringLiteral("anieAccessibleNumberField"));
        mScene.numEdit = mScene.num->findChild<QQuickItem*>(QStringLiteral("anieNumberFieldEditor"));
    }
}

bool TestScrubEscape::freshScene(const char* aWhat) {
    makeScene();
    return QTest::qVerify(mScene.found(), "scene", aWhat, __FILE__, __LINE__);
}

void TestScrubEscape::f34EditStartValue() {
    if (!freshScene("the scene builds: a bare NumberField + AeNumberField with their editors")) return;

    // How an edit begins everywhere in the dialog: the click's release calls
    // beginEdit(), and the accessibility press calls it through the same function
    // (f34AutoWord takes that route). Both routes land here, so the tests enter the
    // edit through it too.
    auto beginPlainEdit = [&]() {
        return QMetaObject::invokeMethod(mScene.plain, "beginEdit");
    };

    // ---- F34 core: the value FROM WHEN THIS EDIT BEGAN ------------------------
    // The scenario the old behavior gets wrong: the owner re-syncs `value` while
    // the edit is open (here: 95 -> 50), the user's typed "12" is never committed,
    // and Escape must undo the edit back to 95 - not keep 50 (the property's value
    // at Escape time) and not apply 12 (the uncommitted text).
    check(beginPlainEdit(), QStringLiteral("the edit begins (the route a click and a screen reader take)"));
    check(mScene.plainEdit->property("activeFocus").toBool(),
          QStringLiteral("precondition: the editor has the focus the edit lifecycle needs"));
    check(mScene.plainEdit->property("text").toString() == QLatin1String("95"),
          QStringLiteral("precondition: the editor opened on the value at edit start (95)"));

    typeText(mScene.plainEdit, QStringLiteral("12"));
    check(mScene.plainEdit->property("text").toString() == QLatin1String("12"),
          QStringLiteral("precondition: the typed text is in the editor, uncommitted"));
    check(mScene.plain->property("value").toReal() == 95.0,
          QStringLiteral("precondition: typing alone did not move the value"));

    // The dialog's mid-edit re-sync: an external write lands on `value`.
    mScene.owner->setProperty("external", 50.0);
    check(mScene.plain->property("value").toReal() == 50.0,
          QStringLiteral("precondition: the owner's mid-edit re-sync landed (value is 50 now)"));

    sendKey(mScene.plainEdit, Qt::Key_Escape);
    check(mScene.plain->property("value").toReal() == 95.0,
          QStringLiteral("F34: Escape restores the value from when THIS edit began (95), "
                         "not the re-synced value (50), not the typed text (12)"));
    check(mScene.owner->property("external").toReal() == 95.0,
          QStringLiteral("F34: the owner re-syncs to the restored value (edited() carried it out)"));
    check(!mScene.plainEdit->property("activeFocus").toBool(),
          QStringLiteral("F34: and the edit exits (item 33's blur-on-Escape stays)"));
}

// ---- F34 "not the value from when the dialog opened" ----------------------
void TestScrubEscape::f34TwoEdits() {
    if (!freshScene("precondition: a fresh scene for the two-edits scenario")) return;

    // Two edits in a row: the first commits 30, the second is cancelled - the
    // restore must come back to 30 (this edit's start), not to 95 (where the
    // session started).
    check(QMetaObject::invokeMethod(mScene.plain, "beginEdit"), QStringLiteral("precondition: first edit begins"));
    typeText(mScene.plainEdit, QStringLiteral("30"));
    sendKey(mScene.plainEdit, Qt::Key_Return); // commit
    check(mScene.plain->property("value").toReal() == 30.0,
          QStringLiteral("precondition: the first edit committed 30"));

    check(QMetaObject::invokeMethod(mScene.plain, "beginEdit"), QStringLiteral("precondition: second edit begins on 30"));
    typeText(mScene.plainEdit, QStringLiteral("12"));
    sendKey(mScene.plainEdit, Qt::Key_Escape);
    check(mScene.plain->property("value").toReal() == 30.0,
          QStringLiteral("F34: Escape restores this edit's start (30), not the session's first value (95)"));
}

// ---- F34 plain cancel: the settled common case ---------------------------
// No re-sync happened, so decided behavior and the old keep-the-value behavior
// agree - pinned here so a future change cannot drift it apart silently.
void TestScrubEscape::f34PlainCancel() {
    if (!freshScene("precondition: a fresh scene for the plain-cancel scenario")) return;

    const int editedBefore = mScene.owner->property("editedCount").toInt();
    check(QMetaObject::invokeMethod(mScene.plain, "beginEdit"), QStringLiteral("precondition: the edit begins"));
    typeText(mScene.plainEdit, QStringLiteral("12"));
    sendKey(mScene.plainEdit, Qt::Key_Escape);
    check(mScene.plain->property("value").toReal() == 95.0,
          QStringLiteral("F34: a cancelled edit leaves the value where the edit found it (95)"));
    check(mScene.owner->property("external").toReal() == 95.0,
          QStringLiteral("F34: and the owner agrees (nothing to re-sync, nothing to report)"));
    check(mScene.owner->property("editedCount").toInt() == editedBefore,
          QStringLiteral("F34: a cancelled edit reports no live change to anyone"));
}

// ---- F34 + Auto: the word comes back, not a number underneath ------------
void TestScrubEscape::f34AutoWord() {
    if (!freshScene("precondition: a fresh scene for the Auto scenario")) return;

    // What the field owes its owner on a cancelled edit: the value the edit began
    // with, reported so the owner can put its own state back - the word is the
    // OWNER's (see AeNumberField's `auto` and ExportFormModel::qualityOverride),
    // so the field can never produce it by itself.
    check(accessiblePress(mScene.numValueNode),
          QStringLiteral("the edit begins through the accessibility press (the probe route)"));
    check(mScene.numEdit->property("activeFocus").toBool(),
          QStringLiteral("precondition: the number field's editor has focus"));
    check(mScene.num->property("auto").toBool(),
          QStringLiteral("precondition: the owner has the field in its Auto state before the edit"));

    typeText(mScene.numEdit, QStringLiteral("30"));
    // A mid-edit re-sync here too: the owner names a real number on the same write
    // path the dialog uses when a re-sync moves a field. The restore must beat it.
    mScene.num->setProperty("externalAuto", false);
    mScene.num->setProperty("external", 7.0);
    check(!mScene.num->property("auto").toBool(),
          QStringLiteral("precondition: the re-sync moved the owner off Auto (a number is drawn)"));

    sendKey(mScene.numEdit, Qt::Key_Escape);
    check(mScene.num->property("value").toReal() == -1.0,
          QStringLiteral("F34: Escape restores the value the edit began with (-1), not 7 and not 30"));
    check(mScene.num->property("auto").toBool(),
          QStringLiteral("F34: the restored value is reported, so the owner's own Auto state is back"));
    check(!mScene.numEdit->property("activeFocus").toBool(),
          QStringLiteral("F34: the number field's edit exits too"));
}

// ---- the commit path is untouched ----------------------------------------
// A regression that made every exit a cancel would pass everything above.
void TestScrubEscape::commitPath() {
    if (!freshScene("precondition: a fresh scene for the commit scenario")) return;

    check(QMetaObject::invokeMethod(mScene.plain, "beginEdit"), QStringLiteral("precondition: the edit begins"));
    typeText(mScene.plainEdit, QStringLiteral("12"));
    sendKey(mScene.plainEdit, Qt::Key_Return);
    check(mScene.plain->property("value").toReal() == 12.0,
          QStringLiteral("Enter still commits what was typed (12)"));
    check(mScene.owner->property("external").toReal() == 12.0,
          QStringLiteral("and the owner sees the commit"));
    check(mScene.owner->property("finishedCount").toInt() == 1,
          QStringLiteral("and it is reported as finalized exactly once"));
}

// ---- routing fact (supplementary, never the assertion by itself) ----------
// The control's Escape lives on the editor; it must CONSUME the key - the
// swallow is what keeps a dialog-level Escape (A2: cancel) from firing under an
// undone edit.
void TestScrubEscape::escapeConsumed() {
    if (!freshScene("precondition: a fresh scene for the routing fact")) return;

    check(QMetaObject::invokeMethod(mScene.plain, "beginEdit"), QStringLiteral("precondition: the edit begins"));
    check(sendKey(mScene.plainEdit, Qt::Key_Escape),
          QStringLiteral("the editor consumes Escape (an undone edit must not also cancel the dialog)"));
}

// ---- the field's precision survives an accessibility write ----------------
// Measured 2026-09-30 (probe_capped read back 0): an accessibility set used to
// Math.round its input, so the size cap's 0.25 MB landed as 0 — and the scrub
// drag path rounded the same way. The write must take the typed-edit path AT
// THE FIELD'S PRECISION (decimals: 2 on this scene's number field).
void TestScrubEscape::accessiblePrecision() {
    if (!freshScene("precondition: a fresh scene for the precision check")) return;

    check(accessibleWrite(mScene.numValueNode, 0.25),
          QStringLiteral("the accessibility write lands through the Value interface"));
    check(qFuzzyCompare(mScene.num->property("value").toReal() + 1.0, 1.25),
          QStringLiteral("and the value keeps the field's decimals (0.25, not rounded to 0)"));
    check(qFuzzyCompare(mScene.num->property("external").toReal() + 1.0, 1.25),
          QStringLiteral("and the owner's re-sync carries the same precision"));
}

// ---- Up/Down step the value while editing --------------------------------
// The old widgets were QAbstractSpinBoxes: Up/Down stepped, and Escape still
// restored the value the edit began with. The shared kit's table is Blender's -
// Shift fine (x0.1), Alt coarse (x10) - where this app's own field used Shift as
// x10 on the STEP path; adopting the control adopts its table (see the report and
// AGENTS.md). What must not change is the cancel semantics after stepping.
void TestScrubEscape::arrowSteps() {
    if (!freshScene("precondition: a fresh scene for the step scenario")) return;

    mScene.num->setProperty("external", 95.0);
    check(mScene.num->property("value").toReal() == 95.0,
          QStringLiteral("precondition: the field holds 95 at whole steps (precision 2)"));
    check(accessiblePress(mScene.numValueNode), QStringLiteral("precondition: the step edit begins"));
    check(sendKey(mScene.numEdit, Qt::Key_Up), QStringLiteral("Up is consumed by the field"));
    QCoreApplication::processEvents();
    check(mScene.num->property("value").toReal() == 96.0,
          QStringLiteral("Up steps 95 -> 96 (%1)").arg(mScene.num->property("value").toReal()));
    // A DIALOG field keeps its declared precision in the editor ("96.00", this
    // scene's decimals: 2) - the size cap's 0.25 MB is a real value, and the
    // readout trims only where the host asks (the inspector's trimZeros).
    check(mScene.numEdit->property("text").toString() == QStringLiteral("96.00"),
          QStringLiteral("the editor text follows the step (%1)")
              .arg(mScene.numEdit->property("text").toString()));
    check(sendKey(mScene.numEdit, Qt::Key_Down, QString(), Qt::ShiftModifier),
          QStringLiteral("Shift+Down is consumed"));
    check(qFuzzyCompare(mScene.num->property("value").toReal(), 95.9),
          QStringLiteral("Shift+Down is the FINE step, x0.1 (%1)")
              .arg(mScene.num->property("value").toReal()));
    check(sendKey(mScene.numEdit, Qt::Key_Down, QString(), Qt::AltModifier),
          QStringLiteral("Alt+Down is consumed"));
    check(qFuzzyCompare(mScene.num->property("value").toReal(), 85.9),
          QStringLiteral("Alt+Down is the COARSE step, x10 (%1)")
              .arg(mScene.num->property("value").toReal()));
    check(sendKey(mScene.numEdit, Qt::Key_Down), QStringLiteral("Down is consumed"));
    check(qFuzzyCompare(mScene.num->property("value").toReal(), 84.9),
          QStringLiteral("Down steps back one (%1)").arg(mScene.num->property("value").toReal()));
    sendKey(mScene.numEdit, Qt::Key_Escape);
    check(mScene.num->property("value").toReal() == 95.0,
          QStringLiteral("Escape still restores the value the edit began with after stepping"));
    check(mScene.num->property("external").toReal() == 95.0,
          QStringLiteral("and the owner sees the restored value"));
}

// ---- the wheel steps the field while it is being edited ------------------
// This app's scope: a long form scrolls, so the wheel belongs to the field only
// while the editor is open (AeNumberField sets `wheelScope: "editing"`).
void TestScrubEscape::wheelSteps() {
    if (!freshScene("precondition: a fresh scene for the wheel scenario")) return;

    mScene.num->setProperty("external", 95.0);
    check(accessiblePress(mScene.numValueNode), QStringLiteral("precondition: the wheel edit begins"));
    const QPointF local(mScene.num->width() * 0.5, mScene.num->height() * 0.5);
    const QPointF scenePos = mScene.num->mapToItem(mWindow->contentItem(), local);
    const QPointF globalPos = mWindow->mapToGlobal(scenePos.toPoint());
    QWheelEvent wheel(scenePos, globalPos, QPoint(), QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(mWindow, &wheel);
    QCoreApplication::processEvents();
    check(mScene.num->property("value").toReal() == 96.0,
          QStringLiteral("one wheel notch steps 95 -> 96 (%1)")
              .arg(mScene.num->property("value").toReal()));
    check(mScene.numEdit->property("text").toString() == QStringLiteral("96.00"),
          QStringLiteral("and the editor text follows the wheel (%1)")
              .arg(mScene.numEdit->property("text").toString()));
    QWheelEvent wheelBack(scenePos, globalPos, QPoint(), QPoint(0, -120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, true);
    QCoreApplication::sendEvent(mWindow, &wheelBack);
    QCoreApplication::processEvents();
    check(mScene.num->property("value").toReal() == 95.0,
          QStringLiteral("the reverse notch steps back (%1)")
              .arg(mScene.num->property("value").toReal()));
    sendKey(mScene.numEdit, Qt::Key_Escape);
    check(mScene.num->property("value").toReal() == 95.0,
          QStringLiteral("Escape still restores the value the wheel edit began with"));
}

QTEST_MAIN(TestScrubEscape)
#include "scrub_escape.moc"
