// The Exports dock's header, its rows and the two side effects a row can have.
//
// harness: QTEST_MAIN — the contract is HOVER INK and a click on a row's action,
// so it needs a real QQuickWindow (a hover event has no meaning without one) and a
// scene graph. The platform is offscreen: no display server, no window manager.
//
// The scene is the shipped qml/ExportsPanel.qml, loaded over the real
// gui::ExportHistoryModel and the real gui::FileManagerReveal. Only the two things
// this machine cannot supply are replaced, both through the production seams:
// there is no file manager, so FileManagerReveal's two hooks record the call and
// the fallback instead of crossing the session bus, and no file opens, so
// QDesktopServices' own "file" handler records a URL instead of launching a viewer.
//
// The defects this gate holds down, each measured red on the scene before it:
//   1. the row lost its hover the moment the pointer entered one of the action
//      buttons, because the hover was a MouseArea UNDER them - the actions then
//      faded out from under the pointer (measured: opacity 0 where 1 is required);
//   2. the first action opened the FOLDER with Qt.openUrlExternally, so the file
//      was never selected (org.freedesktop.FileManager1.ShowItems is the call that
//      selects it; measured: zero calls, a folder URL instead);
//   3. the diagnostic "Show export log" was the row's first button, and the row
//      had no context menu at all;
//   4. every successful row printed "Done", which says nothing;
//   5. the header's headline was the record count, and there was no way to export.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/exports_panel
// Review capture: AE_EXPORTS_PANEL_SHOT=<file.png> writes the panel as it renders.
#include <QApplication>
#include <QColor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QHoverEvent>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QPointer>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <memory>

#include "gui/export/ExportHistoryModel.h"
#include "gui/export/FileManagerReveal.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {

// The file manager, without one running: the real reveal() logic (the file check,
// the URI it builds, the fallback) runs and only the two hooks are recorded.
class RecordingReveal : public gui::FileManagerReveal {
public:
    bool accept = true;
    QList<QStringList> sentUris;
    QList<QString> sentStartupIds;
    QList<QString> openedFolders;

protected:
    bool sendShowItems(const QStringList& aUris, const QString& aStartupId) override {
        sentUris << aUris;
        sentStartupIds << aStartupId;
        return accept;
    }
    void openFolder(const QString& aFolderPath) override { openedFolders << aFolderPath; }
};

// The dock host's own state (gui::ExportsWidget in the application): one property,
// because a panel cannot know whether a project is open.
class PanelState : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasProject READ hasProject WRITE setHasProject NOTIFY hasProjectChanged)
public:
    bool hasProject() const { return mHasProject; }
    void setHasProject(bool aOn) {
        if (mHasProject == aOn) return;
        mHasProject = aOn;
        emit hasProjectChanged();
    }

signals:
    void hasProjectChanged();

private:
    bool mHasProject = false;
};

// The shared export queue as the panel reads it: this gate is not about a running
// job, so it says "not running" and nothing else.
class QueueStub : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running CONSTANT)
    Q_PROPERTY(QString runningLabel READ runningLabel CONSTANT)
    Q_PROPERTY(qreal runningProgress READ runningProgress CONSTANT)
public:
    bool running() const { return false; }
    QString runningLabel() const { return QString(); }
    qreal runningProgress() const { return -1.0; }
};

} // namespace

class ExportsPanelTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void rowKeepsItsHoverOverItsOwnActions();
    void revealAsksTheFileManagerToSelectTheFile();
    void revealFallsBackToTheFolder();
    void contextMenuOpensOverAnAction();
    void successfulRowShowsNoStatusWord();
    void headerOffersTheExportVerb();
    void headerShowsNoRecordCount();

public slots:
    // QDesktopServices::setUrlHandler("file", ...): a launcher that records instead
    // of starting a viewer on the developer's desktop.
    void recordOpenedUrl(const QUrl& aUrl) { mOpenedUrls << aUrl; }

private:
    // A ListView delegate is NOT a QObject child of anything in the scene (the
    // DelegateModel owns it), so the scene is walked as an ITEM tree. Reaching a
    // row through findChildren<>() finds nothing at all.
    static void collectItems(QQuickItem* aItem, QList<QQuickItem*>* aOut);
    static QList<QQuickItem*> itemTree(QQuickItem* aRoot);
    static QQuickItem* itemNamed(QQuickItem* aRoot, const QString& aName);
    QQuickItem* rowNamed(const QString& aFileName) const;
    QList<QQuickItem*> actionButtons(QQuickItem* aRow) const;
    static QStringList textsOf(QQuickItem* aItem);
    static void hoverAt(QQuickWindow* aWindow, const QPointF& aPos);
    static void clickAt(QQuickWindow* aWindow, const QPointF& aPos, Qt::MouseButton aButton);
    static QPointF centreOf(QQuickItem* aItem, QQuickWindow* aWindow);

    QTemporaryDir mDir;
    QString mGoodPath, mGoodLogPath, mMissingPath, mCanceledPath;
    gui::QmlTheme mTheme;
    std::unique_ptr<gui::ExportHistoryModel> mHistory;
    std::unique_ptr<RecordingReveal> mReveal;
    std::unique_ptr<PanelState> mPanel;
    std::unique_ptr<QueueStub> mQueue;
    std::unique_ptr<QQmlEngine> mEngine;
    std::unique_ptr<QQuickWindow> mWindow;
    QPointer<QQuickItem> mRoot;
    QList<QUrl> mOpenedUrls;
};

void ExportsPanelTest::initTestCase() {
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QVERIFY2(mDir.isValid(), "a scratch directory for the records and the icons");
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), mDir.path(), theme::Colors::current());
    theme::setIconDir(mDir.path());

    // The records NAME files, so they live in this run's directory: a fixed /tmp
    // name would let an unrelated file decide whether a row's file exists.
    mGoodPath = mDir.path() + QStringLiteral("/cat.mp4");
    mGoodLogPath = mDir.path() + QStringLiteral("/cat.log");
    mMissingPath = mDir.path() + QStringLiteral("/gone.mp4");   // deliberately never written
    mCanceledPath = mDir.path() + QStringLiteral("/canceled.mp4");
    for (const QString& path : {mGoodPath, mGoodLogPath}) {
        QFile file(path);
        QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(path));
        file.write("x");
    }

    QDesktopServices::setUrlHandler(QStringLiteral("file"), this, "recordOpenedUrl");
}

void ExportsPanelTest::init() {
    mHistory = std::make_unique<gui::ExportHistoryModel>();
    // The real store, pointed at this run: a developer's own history must not be
    // read, written or cleared by a test.
    mHistory->setStoragePath(mDir.path() + QStringLiteral("/export-history.json"));

    gui::ExportRecord canceled;
    canceled.path = mCanceledPath;
    canceled.status = QStringLiteral("canceled");
    canceled.destinationLabel = QStringLiteral("Video");
    canceled.time = QDateTime::currentDateTime();
    mHistory->addRecord(canceled);

    gui::ExportRecord failed;
    failed.path = mMissingPath;
    failed.status = QStringLiteral("failed");
    failed.error = QStringLiteral("The encoder refused the frame.");
    failed.destinationLabel = QStringLiteral("Video");
    failed.time = QDateTime::currentDateTime();
    mHistory->addRecord(failed);

    gui::ExportRecord good;
    good.path = mGoodPath;
    good.bytes = 2 * 1024 * 1024;
    good.durationSeconds = 4.5;
    good.frames = 90;
    good.destinationId = QStringLiteral("video.mp4");
    good.destinationLabel = QStringLiteral("Video");
    good.status = QStringLiteral("ok");
    good.time = QDateTime::currentDateTime();
    good.logPath = mGoodLogPath;
    mHistory->addRecord(good);   // prepended: the successful record is row 0

    mReveal = std::make_unique<RecordingReveal>();
    mPanel = std::make_unique<PanelState>();
    mQueue = std::make_unique<QueueStub>();
    mOpenedUrls.clear();

    mEngine = std::make_unique<QQmlEngine>();
    mEngine->rootContext()->setContextProperty(QStringLiteral("exports"), mHistory.get());
    mEngine->rootContext()->setContextProperty(QStringLiteral("queue"), mQueue.get());
    mEngine->rootContext()->setContextProperty(QStringLiteral("reveal"), mReveal.get());
    mEngine->rootContext()->setContextProperty(QStringLiteral("exportsPanel"), mPanel.get());
    mEngine->rootContext()->setContextProperty(QStringLiteral("theme"), &mTheme);

    QQmlComponent component(
        mEngine.get(), QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/ExportsPanel.qml")));
    if (component.isError()) {
        for (const QQmlError& error : component.errors())
            qWarning().noquote() << error.toString();
    }
    QVERIFY2(!component.isError(), "the Exports panel scene loads");

    mWindow = std::make_unique<QQuickWindow>();
    mWindow->resize(360, 420);
    // The dock's own surface colour (gui::ExportsWidget does the same): the panel
    // is transparent where nothing is drawn, so a window left white would render
    // the theme's near-white text invisibly.
    mWindow->setColor(mTheme.base());
    mRoot = qobject_cast<QQuickItem*>(component.create());
    QVERIFY2(mRoot, "the panel's root is an item");
    mRoot->setParentItem(mWindow->contentItem());
    mRoot->setWidth(mWindow->width());
    mRoot->setHeight(mWindow->height());
    mWindow->show();
    // The list's delegates exist only once the window has laid the scene out; every
    // assertion below addresses a row, so wait for one instead of assuming a frame.
    QVERIFY(QTest::qWaitForWindowExposed(mWindow.get()));
    QTRY_VERIFY2(rowNamed(QStringLiteral("cat.mp4")) != nullptr,
                 "the list built a delegate for the first record");
    // A review capture, not an assertion (the same optional instrument the Tools
    // dock carries as AE_TOOLS_PANEL_SHOT): the header and a row's revealed
    // actions are geometry, and a reader of this change should be able to look.
    if (!qEnvironmentVariableIsEmpty("AE_EXPORTS_PANEL_SHOT")) {
        hoverAt(mWindow.get(), rowNamed(QStringLiteral("cat.mp4"))
                                   ->mapToItem(mWindow->contentItem(), QPointF(60, 26)));
        mWindow->grabWindow().save(qEnvironmentVariable("AE_EXPORTS_PANEL_SHOT"));
    }
}

void ExportsPanelTest::cleanup() {
    mRoot = nullptr;
    mWindow.reset();
    mEngine.reset();
    mQueue.reset();
    mPanel.reset();
    mReveal.reset();
    mHistory.reset();
}

void ExportsPanelTest::collectItems(QQuickItem* aItem, QList<QQuickItem*>* aOut) {
    if (!aItem) return;
    aOut->append(aItem);
    for (QQuickItem* child : aItem->childItems()) collectItems(child, aOut);
}

QList<QQuickItem*> ExportsPanelTest::itemTree(QQuickItem* aRoot) {
    QList<QQuickItem*> items;
    collectItems(aRoot, &items);
    return items;
}

QQuickItem* ExportsPanelTest::itemNamed(QQuickItem* aRoot, const QString& aName) {
    for (QQuickItem* item : itemTree(aRoot)) {
        if (item->objectName() == aName) return item;
    }
    return nullptr;
}

QQuickItem* ExportsPanelTest::rowNamed(const QString& aFileName) const {
    for (QQuickItem* item : itemTree(mRoot)) {
        if (item->objectName() == QLatin1String("exportsRow")
            && item->property("name").toString() == aFileName) {
            return item;
        }
    }
    return nullptr;
}

QList<QQuickItem*> ExportsPanelTest::actionButtons(QQuickItem* aRow) const {
    QList<QQuickItem*> buttons;
    QQuickItem* actions = itemNamed(aRow, QStringLiteral("exportsRowActions"));
    if (!actions) return buttons;
    for (QQuickItem* child : actions->childItems()) {
        if (child->isVisible()) buttons << child;
    }
    return buttons;
}

QStringList ExportsPanelTest::textsOf(QQuickItem* aItem) {
    QStringList texts;
    if (!aItem) return texts;
    const auto read = [&texts](QQuickItem* aChild) {
        const QVariant text = aChild->property("text");
        if (text.isValid() && !text.toString().isEmpty()) texts << text.toString();
    };
    for (QQuickItem* item : itemTree(aItem)) read(item);
    return texts;
}

// A synthesized event must carry the GLOBAL point, not a copy of the local one:
// the delivery agent maps the global position back into every item's coordinates,
// so a popup window (which does not sit at the screen's origin) would otherwise
// receive a click somewhere off its own surface.
void ExportsPanelTest::hoverAt(QQuickWindow* aWindow, const QPointF& aPos) {
    const QPointF global = aPos + QPointF(aWindow->position());
    QHoverEvent event(QEvent::HoverMove, aPos, global, aPos);
    QCoreApplication::sendEvent(aWindow, &event);
    QCoreApplication::processEvents();
}

void ExportsPanelTest::clickAt(QQuickWindow* aWindow, const QPointF& aPos, Qt::MouseButton aButton) {
    const QPointF global = aPos + QPointF(aWindow->position());
    QHoverEvent hover(QEvent::HoverMove, aPos, global, aPos);
    QCoreApplication::sendEvent(aWindow, &hover);
    QMouseEvent press(QEvent::MouseButtonPress, aPos, global, aButton, aButton, Qt::NoModifier);
    QCoreApplication::sendEvent(aWindow, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, aPos, global, aButton, Qt::NoButton,
                        Qt::NoModifier);
    QCoreApplication::sendEvent(aWindow, &release);
    QCoreApplication::processEvents();
}

QPointF ExportsPanelTest::centreOf(QQuickItem* aItem, QQuickWindow* aWindow) {
    return aItem->mapToItem(aWindow->contentItem(), QPointF(aItem->width() / 2, aItem->height() / 2));
}

// 1. THE ROW'S HOVER IS THE ROW'S, not a MouseArea's under the actions. The
//    pointer moving from the row onto its first action button must not take the
//    hover (and with it the actions' own visibility) away.
void ExportsPanelTest::rowKeepsItsHoverOverItsOwnActions() {
    QQuickItem* row = rowNamed(QStringLiteral("cat.mp4"));
    QVERIFY2(row, "the successful record has a row");
    QQuickItem* actions = itemNamed(row, QStringLiteral("exportsRowActions"));
    QQuickItem* fill = itemNamed(row, QStringLiteral("exportsRowHover"));
    QVERIFY2(actions && fill, "the row has its action strip and its hover fill");

    // Rest: the pointer is at the far bottom of the dock, past the last row.
    hoverAt(mWindow.get(), QPointF(4, mWindow->height() - 3));
    QTRY_COMPARE(actions->opacity(), 0.0);
    QVERIFY2(!row->property("hovered").toBool(), "the row reports a hover with the pointer away");
    QCOMPARE(fill->property("color").value<QColor>().alpha(), 0);

    // Over the row: the actions are revealed and the row takes the hover fill.
    hoverAt(mWindow.get(), row->mapToItem(mWindow->contentItem(), QPointF(40, row->height() / 2)));
    QTRY_COMPARE(actions->opacity(), 1.0);
    QVERIFY2(row->property("hovered").toBool(), "the row does not report a hover under the pointer");
    QCOMPARE(fill->property("color").value<QColor>(), mTheme.raisedHover());

    // Over the FIRST ACTION, still inside the row: the hover belongs to the row,
    // so neither the reveal nor the fill may be taken away by the button.
    hoverAt(mWindow.get(), centreOf(actionButtons(row).value(0), mWindow.get()));
    QCOMPARE(actions->opacity(), 1.0);
    QVERIFY2(row->property("hovered").toBool(),
             "the row lost its hover when the pointer entered one of its actions");
    QCOMPARE(fill->property("color").value<QColor>(), mTheme.raisedHover());

    // Leaving the row entirely takes it back, so the assertion above is about the
    // hover and not about a strip that is simply always visible.
    hoverAt(mWindow.get(), QPointF(4, mWindow->height() - 3));
    QTRY_COMPARE(actions->opacity(), 0.0);

    // The row's shape, asserted after the behaviour: three verbs, and the folder
    // one leads. (The log is a diagnostic and lives in the context menu, so it is
    // not here.)
    const QList<QQuickItem*> buttons = actionButtons(row);
    QCOMPARE(buttons.size(), 3);
    QCOMPARE(buttons.at(0)->objectName(), QStringLiteral("exportsRowReveal"));
    QCOMPARE(buttons.at(1)->objectName(), QStringLiteral("exportsRowAgain"));
    QCOMPARE(buttons.at(2)->objectName(), QStringLiteral("exportsRowRemove"));
}

// 2. "Open destination folder" SELECTS THE FILE: the freedesktop FileManager1
//    call, addressed with the row's own path as a file URI - not a folder URL.
void ExportsPanelTest::revealAsksTheFileManagerToSelectTheFile() {
    QQuickItem* row = rowNamed(QStringLiteral("cat.mp4"));
    QVERIFY2(row, "the successful record has a row");
    QQuickItem* reveal = actionButtons(row).value(0);
    QVERIFY2(reveal, "the row's first action is a button");
    QCOMPARE(reveal->property("label").toString(), QStringLiteral("Open destination folder"));

    clickAt(mWindow.get(), centreOf(reveal, mWindow.get()), Qt::LeftButton);

    QCOMPARE(mReveal->sentUris.size(), 1);
    QCOMPARE(mReveal->sentUris.first(),
             QStringList{gui::FileManagerReveal::fileUri(mGoodPath)});
    QCOMPARE(mReveal->sentUris.first().first(),
             QUrl::fromLocalFile(mGoodPath).toString(QUrl::FullyEncoded));
    QVERIFY2(mReveal->sentStartupIds.value(0).isEmpty(),
             "ShowItems is called with a startup id (empty: this launch is not awaited)");
    QVERIFY2(mReveal->openedFolders.isEmpty(),
             "the folder was opened even though a file manager accepted the file");

    // The wire form, asserted without a bus: a call to the documented service,
    // object path, interface and method.
    QCOMPARE(gui::FileManagerReveal::showItemsService(),
             QStringLiteral("org.freedesktop.FileManager1"));
    QCOMPARE(gui::FileManagerReveal::showItemsPath(),
             QStringLiteral("/org/freedesktop/FileManager1"));
    QCOMPARE(gui::FileManagerReveal::showItemsInterface(),
             QStringLiteral("org.freedesktop.FileManager1"));
    QCOMPARE(gui::FileManagerReveal::showItemsMethod(), QStringLiteral("ShowItems"));
}

// 2b. The fallback: a desktop whose file manager does not implement FileManager1
//     still shows the folder (and says nothing about a selection it cannot make).
void ExportsPanelTest::revealFallsBackToTheFolder() {
    mReveal->accept = false;
    QQuickItem* row = rowNamed(QStringLiteral("cat.mp4"));
    QVERIFY2(row, "the successful record has a row");
    QQuickItem* reveal = actionButtons(row).value(0);
    QVERIFY2(reveal, "the row's first action is a button");

    clickAt(mWindow.get(), centreOf(reveal, mWindow.get()), Qt::LeftButton);

    QCOMPARE(mReveal->sentUris.size(), 1);
    QCOMPARE(mReveal->openedFolders, QList<QString>{mDir.path()});

    // A file that is GONE has nothing to select either: the folder is the whole
    // answer, so no call is made for the failed record's missing output.
    mReveal->accept = true;
    mReveal->sentUris.clear();
    mReveal->openedFolders.clear();
    QQuickItem* failedRow = rowNamed(QStringLiteral("gone.mp4"));
    QVERIFY2(failedRow, "the failed record has a row");
    QQuickItem* failedReveal = actionButtons(failedRow).value(0);
    QVERIFY2(failedReveal, "the failed row's first action is a button");
    clickAt(mWindow.get(), centreOf(failedReveal, mWindow.get()), Qt::LeftButton);

    QVERIFY2(mReveal->sentUris.isEmpty(),
             "ShowItems was asked to select a file that is not there");
    QCOMPARE(mReveal->openedFolders, QList<QString>{mDir.path()});

    // And the PRODUCTION fallback, with no fake in the way: a file that is gone is
    // handed to the desktop as its parent FOLDER (the same URL, never the file's).
    mOpenedUrls.clear();
    gui::FileManagerReveal plain;
    QVERIFY(!plain.reveal(mMissingPath));
    QCOMPARE(mOpenedUrls, QList<QUrl>{QUrl::fromLocalFile(mDir.path())});
}

// The diagnostic that used to be the row's first button is the row's CONTEXT MENU
// now - and the right click has to work over the row's buttons too, or the menu is
// only reachable on the part of the row nobody clicks.
void ExportsPanelTest::contextMenuOpensOverAnAction() {
    QQuickItem* row = rowNamed(QStringLiteral("cat.mp4"));
    QVERIFY2(row, "a record with a log has a row");
    auto* menu = row->findChild<QObject*>(QStringLiteral("exportsRowMenu"));
    QVERIFY2(menu, "the row owns a context menu");
    QVERIFY(!menu->property("visible").toBool());

    // The RIGHT click lands on the reveal button: an action button must not
    // swallow the row's own right click.
    QQuickItem* reveal = actionButtons(row).value(0);
    const QPointF inRow = reveal->mapToItem(row, QPointF(reveal->width() / 2, reveal->height() / 2));
    clickAt(mWindow.get(), centreOf(reveal, mWindow.get()), Qt::RightButton);
    QTRY_VERIFY2(menu->property("visible").toBool(),
                 "right-clicking over a row's action did not open the row's menu");

    // It opened AT the pointer (clamped to the screen's right edge in this 360px
    // window, so x may be smaller - never larger - than the click).
    QCOMPARE(qRound(menu->property("y").toReal()), qRound(inRow.y()));
    QVERIFY2(menu->property("x").toReal() <= inRow.x() + 1,
             qPrintable(QStringLiteral("the menu opened right of the click (%1 > %2)")
                        .arg(menu->property("x").toReal()).arg(inRow.x())));

    // One row: the diagnostic, and nothing the row already shows as a button.
    QCOMPARE(menu->property("count").toInt(), 1);
    QQuickItem* item = nullptr;
    QVERIFY(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem*, item),
                                      Q_ARG(int, 0)));
    QVERIFY2(item, "the menu built a row");
    QCOMPARE(item->objectName(), QStringLiteral("exportsRowLog"));
    QCOMPARE(item->property("text").toString(), QStringLiteral("Show export log"));

    // Activated with the pointer, in the menu's own window, so the row is proven
    // to be operable and not just present. It opens the log through the desktop's
    // own handler: the URL the launcher recorded is the row's LOG, not the export.
    QQuickWindow* menuWindow = item->window();
    QVERIFY2(menuWindow, "the menu row is in the menu's own window");
    QVERIFY(menuWindow->isVisible());
    clickAt(menuWindow, item->mapToScene(QPointF(item->width() / 2, item->height() / 2)),
            Qt::LeftButton);
    QCOMPARE(mOpenedUrls.size(), 1);
    QCOMPARE(mOpenedUrls.first(), QUrl::fromLocalFile(mGoodLogPath));
    QTRY_VERIFY2(!menu->property("visible").toBool(), "choosing the row left the menu open");

    // A record with no log has no diagnostic, so a right click opens nothing.
    menu->setProperty("visible", false);
    QQuickItem* failedRow = rowNamed(QStringLiteral("gone.mp4"));
    QVERIFY2(failedRow, "the failed record has a row");
    auto* failedMenu = failedRow->findChild<QObject*>(QStringLiteral("exportsRowMenu"));
    QVERIFY2(failedMenu, "every row owns the menu; only a row with a log opens it");
    clickAt(mWindow.get(), centreOf(actionButtons(failedRow).value(0), mWindow.get()),
            Qt::RightButton);
    QVERIFY2(!failedMenu->property("visible").toBool(),
             "a right click on a record without a log opened an empty menu");
}

// 3. A successful row says nothing about being successful; the two states that
//    carry information still say so.
void ExportsPanelTest::successfulRowShowsNoStatusWord() {
    QQuickItem* good = rowNamed(QStringLiteral("cat.mp4"));
    QQuickItem* failed = rowNamed(QStringLiteral("gone.mp4"));
    QQuickItem* canceled = rowNamed(QStringLiteral("canceled.mp4"));
    QVERIFY2(good && failed && canceled, "all three records have rows");

    const QStringList goodTexts = textsOf(good);
    QVERIFY2(!goodTexts.join(QLatin1Char('|')).contains(QStringLiteral("Done"),
                                                       Qt::CaseInsensitive),
             qPrintable(QStringLiteral("a successful row still reads as done: ")
                        + goodTexts.join(QLatin1Char('|'))));
    QQuickItem* goodStatus = itemNamed(good, QStringLiteral("exportsRowStatus"));
    QVERIFY2(goodStatus && !goodStatus->isVisible(),
             "the successful row's status control is still on screen");
    QVERIFY2(goodStatus->property("text").toString().isEmpty(),
             "the successful row carries a status word it does not show");

    QQuickItem* failedStatus = itemNamed(failed, QStringLiteral("exportsRowStatus"));
    QVERIFY2(failedStatus && failedStatus->isVisible(), "a failed row no longer says so");
    QCOMPARE(failedStatus->property("text").toString(), QStringLiteral("Failed"));
    QVERIFY2(textsOf(failed).join(QLatin1Char('|')).contains(
                 QStringLiteral("The encoder refused the frame.")),
             "the failed row no longer shows why");

    QQuickItem* canceledStatus = itemNamed(canceled, QStringLiteral("exportsRowStatus"));
    QVERIFY2(canceledStatus && canceledStatus->isVisible(), "a canceled row no longer says so");
    QCOMPARE(canceledStatus->property("text").toString(), QStringLiteral("Canceled"));
}

// 4a. The header is the dock's export verb: the window's own command, enabled on
//     the same fact the menu's row is (a project is open), in both directions.
void ExportsPanelTest::headerOffersTheExportVerb() {
    QQuickItem* header = itemNamed(mRoot, QStringLiteral("exportsHeader"));
    QVERIFY2(header, "the panel has a header row");

    QQuickItem* exportAction = itemNamed(header, QStringLiteral("exportsExport"));
    QVERIFY2(exportAction, "the header has no export action");
    QCOMPARE(exportAction->property("text").toString(), QStringLiteral("Export project as"));
    // It is a button that fits its 30px row and is centred in it, not a strip of
    // text the layout stretched over the row's whole height.
    QVERIFY2(exportAction->height() <= header->height(),
             qPrintable(QStringLiteral("the export action is taller than its row (%1 > %2)")
                        .arg(exportAction->height()).arg(header->height())));
    QVERIFY2(qAbs(exportAction->y() - (header->height() - exportAction->height()) / 2) <= 1,
             qPrintable(QStringLiteral("the export action is not centred in its row (y=%1 h=%2)")
                        .arg(exportAction->y()).arg(exportAction->height())));
    QVERIFY2(exportAction->width() >= 72,
             qPrintable(QStringLiteral("the export action is squeezed (%1 px)")
                        .arg(exportAction->width())));

    // A project is required: the row's action is enabled on nothing else.
    QVERIFY2(!exportAction->isEnabled(), "the export action is enabled with no project open");
    mPanel->setHasProject(true);
    QTRY_VERIFY2(exportAction->isEnabled(), "the export action stayed disabled with a project open");

    QSignalSpy requested(mRoot, SIGNAL(exportRequested()));
    QVERIFY(requested.isValid());
    clickAt(mWindow.get(), centreOf(exportAction, mWindow.get()), Qt::LeftButton);
    QCOMPARE(requested.count(), 1);

    mPanel->setHasProject(false);
    QTRY_VERIFY(!exportAction->isEnabled());
    clickAt(mWindow.get(), centreOf(exportAction, mWindow.get()), Qt::LeftButton);
    QCOMPARE(requested.count(), 1);
}

// 4b. And it is not the record count: no count element, no bare number.
void ExportsPanelTest::headerShowsNoRecordCount() {
    QQuickItem* header = itemNamed(mRoot, QStringLiteral("exportsHeader"));
    QVERIFY2(header, "the panel has a header row");
    QVERIFY2(!itemNamed(header, QStringLiteral("exportsCount")),
             "the header still carries the record count");
    QVERIFY(mHistory->count() > 0);   // the count a header would have printed
    const QRegularExpression number(QStringLiteral("^[0-9]+$"));
    for (const QString& text : textsOf(header)) {
        QVERIFY2(!number.match(text).hasMatch(),
                 qPrintable(QStringLiteral("the header prints a bare count: ") + text));
    }
}

QTEST_MAIN(ExportsPanelTest)

#include "exports_panel.moc"
