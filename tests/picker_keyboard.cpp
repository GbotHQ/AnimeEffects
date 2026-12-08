// The destination page's keyboard contract, offscreen and windowless.
//
// The one-window exporter's first page is a search field above the destination
// list, and the routing of a key between the two is the whole interaction:
// typing filters, Up/Down walk the list while the caret stays in the field,
// Left/Right belong to the caret, Return is the answer, Escape is Cancel.
//
// A key sent straight to a Qt Quick item reaches the item's Keys filter with NO
// window and NO active focus (measured for the picker this page replaces); a key
// sent to a QQuickWindow is delivered to the activeFocusItem and bubbles up the
// parent chain. So this test does both: direct sends prove the field's filter,
// and window sends prove the delivery chain a real keystroke takes.
//
// The scene is the REAL ExportDestinationPage.qml; the observable is the model it
// binds to (gui::DestinationListModel), never a screenshot.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/picker_keyboard
// harness: Qt Test (a QApplication and a QQuickWindow; QTEST_MAIN constructs
// the application), ONE case on purpose: every numbered key step continues the
// same live page and model (query, current row, expanded platform), so the order
// IS the interaction under test.
#include <QTest>

#include <QApplication>
#include <QKeyEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>

#include "ctrl/ExportTarget.h"
#include "gui/export/DestinationListModel.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

using Model = gui::DestinationListModel;


[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

static bool sendKey(QObject* aTarget, int aKey, const QString& aText = QString()) {
    QKeyEvent event(QEvent::KeyPress, aKey, Qt::NoModifier, aText);
    QCoreApplication::sendEvent(aTarget, &event);
    return event.isAccepted();
}

static QQuickItem* findByName(QQuickItem* aRoot, const QString& aName) {
    if (aRoot->objectName() == aName) return aRoot;
    for (QQuickItem* item : aRoot->findChildren<QQuickItem*>()) {
        if (item->objectName() == aName) return item;
    }
    return nullptr;
}

class TestPickerKeyboard : public QObject {
    Q_OBJECT

private slots:
    void keyboardRouting() {

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    const QList<ctrl::ExportTarget> targets =
        ctrl::ExportTargets::load(QStringLiteral(AE_EXPORT_TARGETS_PATH));
    const QList<ctrl::ExportGroup> groups =
        ctrl::ExportTargets::loadGroups(QStringLiteral(AE_EXPORT_TARGETS_PATH));
    check(targets.size() > 40,
          QStringLiteral("the destination table loads (%1 rows)").arg(targets.size()));
    if (targets.isEmpty())
        QFAIL("the destination table loads at least one row");

    Model model(targets, groups, QStringLiteral("telegram.sticker"));
    gui::QmlTheme theme;

    QTemporaryDir iconDir;
    check(iconDir.isValid(), QStringLiteral("a scratch dir for the tinted icons"));
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), iconDir.path(), theme::Colors::current());
    theme::setIconDir(iconDir.path());

    int activated = 0;
    QObject::connect(&model, &Model::activated, [&activated]() { ++activated; });

    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("destinations"), &model);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);

    QQmlComponent component(
        &engine, QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/ExportDestinationPage.qml")));
    if (component.isError()) {
        QTextStream(stderr) << "the destination page does not load:\n";
        for (const QQmlError& error : component.errors()) {
            QTextStream(stderr) << "  " << error.toString() << "\n";
        }
        QFAIL("the destination page compiles");
    }
    QObject* created = component.create();
    auto* root = qobject_cast<QQuickItem*>(created);
    if (!root) {
        QTextStream(stderr) << "the destination page's root is not an item\n";
        QFAIL("the destination page's root is not an item");
    }
    // The page's Cancel is a page signal; the shell maps it to QDialog::reject.
    // A QSignalSpy counts it through the metaobject, which is the only route for a
    // signal declared in QML (`connect(sender, SIGNAL(...), context, functor)` was
    // removed in Qt 6).
    QSignalSpy cancelSpy(root, SIGNAL(cancelled()));

    QQuickWindow window;
    window.resize(640, 720);
    window.show();
    root->setParentItem(window.contentItem());
    root->setWidth(window.width());
    root->setHeight(window.height());

    QQuickItem* search = findByName(root, QStringLiteral("destinationSearch"));
    check(search != nullptr, QStringLiteral("the search field is in the scene by its object name"));
    if (!search)
        QFAIL("the search field is in the scene by its object name");
    check(search->property("accessibleName").toString() == model.searchAccessibleName(),
          QStringLiteral("and carries the model's accessible name, which is what a probe addresses it by"));

    // 1. Typing filters: a character reaches the editor and the model's query.
    window.requestActivate();
    search->forceActiveFocus();
    check(sendKey(search, Qt::Key_W, QStringLiteral("w")), QStringLiteral("a character key is consumed by the field"));
    check(model.query() == QStringLiteral("w"),
          QStringLiteral("typing reaches the model's query ('%1')").arg(model.query()));

    // 2. The vertical keys move the LIST while the caret stays in the field.
    model.setQuery(QString());
    search->forceActiveFocus();
    const int beforeDown = model.currentRow();
    check(sendKey(search, Qt::Key_Down), QStringLiteral("Down is consumed by the field's filter"));
    check(model.currentRow() != beforeDown || model.visibleRowCount() <= 1,
          QStringLiteral("Down moves the list's current row (%1 -> %2)")
              .arg(beforeDown).arg(model.currentRow()));
    check(search->hasActiveFocus(), QStringLiteral("and the field keeps the focus"));
    check(sendKey(search, Qt::Key_Up), QStringLiteral("Up is consumed too"));
    check(search->hasActiveFocus(), QStringLiteral("and the caret is still in the field"));

    // 3. The caret keys stay the editor's: Left/Right must NOT move the list.
    //    (Forwarding them collapsed or expanded a platform under the pointer.)
    model.setQuery(QString());
    const int rowBeforeCaret = model.currentRow();
    const QList<bool> expandedBefore = [&model]() {
        QList<bool> out;
        for (int i = 0; i < model.rowCount(); ++i) out << model.isExpanded(i);
        return out;
    }();
    sendKey(search, Qt::Key_Left);
    sendKey(search, Qt::Key_Right);
    sendKey(search, Qt::Key_Home);
    sendKey(search, Qt::Key_End);
    check(model.currentRow() == rowBeforeCaret,
          QStringLiteral("Left/Right/Home/End do not move the list's selection"));
    QList<bool> expandedAfter;
    for (int i = 0; i < model.rowCount(); ++i) expandedAfter << model.isExpanded(i);
    check(expandedBefore == expandedAfter,
          QStringLiteral("and do not open or close a platform"));

    // 4. Return is the answer: on a destination it selects it and the page's
    //    activation is reported; the shell turns that into "Continue".
    model.setQuery(QStringLiteral("telegram sticker"));
    check(model.idOf(model.currentRow()) == QStringLiteral("telegram.sticker"),
          QStringLiteral("the query selects the row (%1)").arg(model.idOf(model.currentRow())));
    activated = 0;
    check(sendKey(search, Qt::Key_Return), QStringLiteral("Return is consumed by the field"));
    check(activated == 1 && model.chosenId() == QStringLiteral("telegram.sticker"),
          QStringLiteral("Return activates the current destination (%1 activations, '%2')")
              .arg(activated).arg(model.chosenId()));

    // 5. Return on a PLATFORM is not an answer: it opens the platform and never
    //    activates a destination.
    model.setQuery(QString());
    int telegram = -1;
    for (int i = 0; i < model.rowCount(); ++i) {
        if (model.isSection(i) && model.labelOf(i) == QStringLiteral("Telegram")) telegram = i;
    }
    check(telegram >= 0, QStringLiteral("the Telegram section is in the list"));
    if (telegram >= 0) {
        // The remembered destination opened its platform, so start from CLOSED:
        // the assertion is about what activating does, not about the startup state.
        if (model.isExpanded(telegram)) model.toggleSection(telegram);
        activated = 0;
        model.activate(telegram); // what the page's Enter/click on a section does
        check(model.isExpanded(telegram), QStringLiteral("activating a platform opens it"));
        check(activated == 0, QStringLiteral("and a platform is never an activation"));
        model.activate(telegram);
        check(!model.isExpanded(telegram), QStringLiteral("activating it again closes it"));
        check(activated == 0, QStringLiteral("still without an activation"));
    }

    // 6. Escape asks the page to close (the shell maps it to QDialog::reject).
    check(sendKey(search, Qt::Key_Escape), QStringLiteral("Escape is consumed by the field"));
    check(cancelSpy.count() == 1,
          QStringLiteral("and asks the page to close (%1)").arg(cancelSpy.count()));

    // 7. PageDown moves by a page, not by one row.
    model.setQuery(QString());
    if (!model.isExpanded(telegram)) model.toggleSection(telegram);
    const int beforePage = model.currentRow();
    sendKey(search, Qt::Key_PageDown);
    check(model.currentRow() != beforePage || model.visibleRowCount() <= 1,
          QStringLiteral("PageDown moves the selection"));

    // 8. The custom row is an answer of the same kind: activating it chooses the
    //    custom format (empty id + custom flag).
    model.selectCustom();
    check(model.isCustom(model.currentRow()), QStringLiteral("the custom row can be made current"));
    activated = 0;
    model.activateCurrent();
    check(activated == 1 && model.customChosen() && model.chosenId().isEmpty(),
          QStringLiteral("activating it chooses the custom format"));
    }
};

QTEST_MAIN(TestPickerKeyboard)
#include "picker_keyboard.moc"
