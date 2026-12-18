// THE HEADER SCENE: the Qt Quick Controls MenuBar, its delegates and the
// Action<->MenuCommand bridge.
//
// The models have their own test (header_model). This one loads qml/HeaderBar.qml
// with fake context objects and asks the scene the questions a GUI probe cannot ask
// cheaply: are the five menus there, are the rows Actions with the registry's words,
// does a trigger reach the command, and does a checkable Panels row show the state
// the window owns? It is widget-free on the application side - no MainWindow, no
// docks - so a broken QML binding fails here instead of at a screenshot.
//
// harness: Qt Test (QApplication + a QQuickWindow). ONE sequential case: the scene is
// loaded once, and every later check reads the same delegates and window state, so
// naming the blocks as separate cases would invent an order contract.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/header_scene
#include <QApplication>
#include <QFile>
#include <QObject>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QUrl>
#include <QVariantList>

#include "commandcore/dispatcher.h"
#include "commandcore/registry.h"

#include "gui/MainViewSetting.h"
#include "gui/DockArea.h"
#include "gui/qml/DockSlotsModel.h"
#include "gui/qml/MenuCommand.h"
#include "gui/qml/QmlTheme.h"
#include "gui/qml/ViewSettingsModel.h"
#include "gui/theme/Icons.h"

namespace {

#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

// The registry as the scene sees it. The real one is MainMenuBar, which needs a
// MainWindow; this fake has the same shape (titles, command(id), recentFiles,
// openRecentPath) and records what the rows do. Since step A3 a row IS a catalogue id,
// so the fake builds real commandcore registry entries and gui::MenuCommand adapters
// over them - the ids below are exactly the kebab ids HeaderBar.qml names, which makes
// this test a second check on the scene's commandId literals.
class FakeMenuHost: public QObject {
    Q_OBJECT
    Q_PROPERTY(QString fileTitle READ fileTitle CONSTANT)
    Q_PROPERTY(QString editTitle READ editTitle CONSTANT)
    Q_PROPERTY(QString panelsTitle READ panelsTitle CONSTANT)
    Q_PROPERTY(QString preferencesTitle READ preferencesTitle CONSTANT)
    Q_PROPERTY(QString helpTitle READ helpTitle CONSTANT)
    Q_PROPERTY(QString openRecentTitle READ openRecentTitle CONSTANT)
    Q_PROPERTY(QVariantList recentFiles READ recentFiles CONSTANT)
public:
    FakeMenuHost(): mDispatcher(&mRegistry) {
        commandcore::Category category;
        category.id = QStringLiteral("file");
        category.title = QStringLiteral("File");
        mRegistry.setCategories(QVector<commandcore::Category>{category});

        add(QStringLiteral("new-project"), QStringLiteral("New project"));
        add(QStringLiteral("open-project"), QStringLiteral("Open project"));
        add(QStringLiteral("save-project"), QStringLiteral("Save project"), false, QStringLiteral("Ctrl+S"));
        add(QStringLiteral("save-project-as"), QStringLiteral("Save project as"));
        add(QStringLiteral("export-project"), QStringLiteral("Export project as"));
        add(QStringLiteral("quick-export"), QStringLiteral("Quickly export as..."));
        add(QStringLiteral("export-again"), QStringLiteral("Export again"));
        add(QStringLiteral("close-project"), QStringLiteral("Close project"));
        add(QStringLiteral("undo"), QStringLiteral("Undo"), false, QStringLiteral("Ctrl+Z"));
        add(QStringLiteral("redo"), QStringLiteral("Redo"), false, QStringLiteral("Ctrl+Shift+Z"));
        add(QStringLiteral("project-settings"), QStringLiteral("Project settings"));
        add(QStringLiteral("panel-tools"), QStringLiteral("Tools"), true);
        add(QStringLiteral("panel-properties"), QStringLiteral("Properties"), true);
        add(QStringLiteral("panel-exports"), QStringLiteral("Exports"), true);
        add(QStringLiteral("panel-rig"), QStringLiteral("Rig"), true);
        add(QStringLiteral("panel-assets"), QStringLiteral("Assets"), true);
        add(QStringLiteral("panel-animation"), QStringLiteral("Animation"), true);
        add(QStringLiteral("settings"), QStringLiteral("Settings"));
        add(QStringLiteral("keybindings"), QStringLiteral("Keybindings"));
        add(QStringLiteral("about"), QStringLiteral("About AnimeEffects"));
        add(QStringLiteral("check-updates"), QStringLiteral("Check for updates"));
        add(QStringLiteral("telemetry"), QStringLiteral("System telemetry"));

        // R9-ok: a recent-file ROW: the menu shows text/path and the fake menu only
        // records openRecentPath, so the string is never opened.
        const QString recentPath = QStringLiteral("/tmp/example.anie");
        QVariantMap recent;
        recent.insert(QStringLiteral("text"), recentPath);
        recent.insert(QStringLiteral("path"), recentPath);
        recent.insert(QStringLiteral("enabled"), true);
        mRecentFiles.push_back(recent);
    }

    QString fileTitle() const { return QStringLiteral("File"); }
    QString editTitle() const { return QStringLiteral("Edit"); }
    QString panelsTitle() const { return QStringLiteral("Panels"); }
    QString preferencesTitle() const { return QStringLiteral("Preferences"); }
    QString helpTitle() const { return QStringLiteral("Help"); }
    QString openRecentTitle() const { return QStringLiteral("Open recent"); }
    QVariantList recentFiles() const { return mRecentFiles; }

    Q_INVOKABLE QObject* command(const QString& aId) const { return mCommands.value(aId); }
    Q_INVOKABLE bool hasCommand(const QString& aId) const { return mCommands.contains(aId); }
    Q_INVOKABLE void openRecentPath(const QString& aPath) {
        openedRecent = aPath;
        ++recentOpenCount;
    }

    gui::MenuCommand* menuCommand(const QString& aId) const { return mCommands.value(aId); }
    int triggered = 0;
    int recentOpenCount = 0;
    QString openedRecent;

private:
    void add(const QString& aId, const QString& aText, bool aCheckable = false,
             const QString& aChord = QString()) {
        commandcore::CommandSpec spec;
        spec.id = aId;
        spec.title = aText;
        spec.category = QStringLiteral("file");
        spec.checkable = aCheckable;
        if (!aChord.isEmpty())
            spec.defaultChords = QStringList{aChord};
        mRegistry.addCommand(spec);
        mRegistry.subscribe(aId, [this, aId]() {
            ++triggered;
            last = aId;
            // The window's half of a checkable row: read the dock back and push it.
            if (aId.startsWith(QStringLiteral("panel-")))
                mRegistry.setState(aId, commandcore::CommandState{true, false, QString()});
        });
        mCommands.insert(aId, new gui::MenuCommand(mRegistry, mDispatcher, aId, this));
    }

public:
    QString last;

private:
    commandcore::Registry mRegistry;
    commandcore::Dispatcher mDispatcher;
    QHash<QString, gui::MenuCommand*> mCommands;
    QVariantList mRecentFiles;
};

} // namespace

class TestHeaderScene : public QObject {
    Q_OBJECT

    QTemporaryDir mIconDir;

private slots:
    void initTestCase() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QVERIFY2(mIconDir.isValid(), "a scratch dir for the tinted icons");
        theme::tintIcons(QStringLiteral(AE_ICON_SRC), mIconDir.path(), theme::Colors::current());
        theme::setIconDir(mIconDir.path());
    }

    // One sequential case: the scene is loaded once and every later check reads the
    // same delegates and window state.
    void headerSceneContract() {
    gui::QmlTheme theme;
    check(mIconDir.isValid(), QStringLiteral("a scratch dir for the tinted icons"));

    // The header's slot toggles take their checked state from the glyph's FORM:
    // the filled phosphor sidebar for a showing slot, the outline for an empty
    // one. Both are the same quiet tint, and neither is an -active variant (that
    // brighter tint is what made a showing slot the loudest glyph in the header).
    const auto iconText = [this](const QString& aName) {
        QFile f(mIconDir.path() + QLatin1Char('/') + aName + QStringLiteral(".svg"));
        if (!f.open(QIODevice::ReadOnly)) return QString();
        return QString::fromUtf8(f.readAll());
    };
    const QString dimTint = theme::Colors::current().textMutedDim.name();
    check(iconText(QStringLiteral("sidebar-left-fill")).contains(dimTint),
          QStringLiteral("the filled slot glyph is tinted with the quiet group color"));
    check(iconText(QStringLiteral("sidebar-left")).contains(dimTint),
          QStringLiteral("the outline slot glyph takes the same color"));
    check(!iconText(QStringLiteral("sidebar-left-fill")).isEmpty()
              && !iconText(QStringLiteral("sidebar-right-fill")).isEmpty()
              && !iconText(QStringLiteral("sidebar-bottom-fill")).isEmpty(),
          QStringLiteral("every slot has its filled counterpart"));
    check(iconText(QStringLiteral("sidebar-left-active")).isEmpty(),
          QStringLiteral("and the sidebar toggles no longer generate an -active tint"));
    // The header's view settings sit between the dock's content and the slot
    // toggles: Muted, while the same glyphs stay Text for their dock call sites.
    const QString mutedTint = theme::Colors::current().textMuted.name();
    check(iconText(QStringLiteral("cube-quiet")).contains(mutedTint),
          QStringLiteral("the header's view glyph takes the middle Muted tint"));
    check(iconText(QStringLiteral("cube")).contains(theme::Colors::current().icon.name()),
          QStringLiteral("while the dock's cube keeps the Text tint"));

    FakeMenuHost menu;
    gui::MainViewSetting setting;
    gui::ViewSettingsModel view(&setting);
    gui::DockSlotsModel slotModel;
    slotModel.setSlots({{int(gui::DockArea::Left), QStringLiteral("sidebar-left"), QStringLiteral("left side")},
                    {int(gui::DockArea::Right), QStringLiteral("sidebar-right"), QStringLiteral("right side")},
                    {int(gui::DockArea::Bottom), QStringLiteral("sidebar-bottom"), QStringLiteral("bottom")}});
    QObject host; // headerHost: no popup is opened here, so it is never called

    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("mainMenu"), &menu);
    engine.rootContext()->setContextProperty(QStringLiteral("viewSettings"), &view);
    engine.rootContext()->setContextProperty(QStringLiteral("dockSlots"), &slotModel);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("uiFont"), QApplication::font());
    engine.rootContext()->setContextProperty(QStringLiteral("headerHost"), &host);

    QQmlComponent component(&engine, QUrl(QStringLiteral("file:" AE_QML_DIR "/HeaderBar.qml")));
    if (component.isError()) {
        QTextStream(stderr) << "the header scene's QML does not load:\n";
        for (const QQmlError& error : component.errors())
            QTextStream(stderr) << "  " << error.toString() << "\n";
        QFAIL("the header scene's QML does not load");
    }
    check(component.status() == QQmlComponent::Ready, QStringLiteral("the header scene's QML is Ready"));

    QScopedPointer<QObject> root(component.create());
    check(!root.isNull(), QStringLiteral("the header scene instantiates"));
    if (root.isNull())
        return; // the failed check above is the failure

    auto* rootItem = qobject_cast<QQuickItem*>(root.data());
    QQuickWindow window;
    if (rootItem)
        rootItem->setParentItem(window.contentItem());
    window.resize(900, 32);
    window.show();
    QApplication::processEvents();

    // ---- the slot toggle's checked state is the glyph's FORM -----------------
    // The delegates live in the Repeater, so walk the item tree rather than the
    // QObject tree (a Repeater's delegates are not children of its root).
    QQuickItem* leftSlot = nullptr;
    const auto findSlot = [&](auto&& self, QQuickItem* aItem) -> void {
        if (aItem == nullptr) return;
        if (aItem->property("iconName").toString() == QStringLiteral("sidebar-left"))
            leftSlot = aItem;
        for (QQuickItem* child : aItem->childItems()) self(self, child);
    };
    findSlot(findSlot, rootItem);
    check(leftSlot != nullptr, QStringLiteral("the left slot toggle is in the header"));

    const auto slotIconSource = [](QQuickItem* aButton) {
        QString source;
        const auto walk = [&](auto&& self, QQuickItem* aItem) -> void {
            const QVariant value = aItem->property("source");
            if (value.isValid() && value.canConvert<QUrl>())
                source = value.toUrl().toString();
            for (QQuickItem* child : aItem->childItems()) self(self, child);
        };
        walk(walk, aButton);
        return source;
    };
    if (leftSlot) {
        check(!leftSlot->property("checked").toBool(),
              QStringLiteral("the left slot starts unchecked"));
        check(slotIconSource(leftSlot).contains(QStringLiteral("sidebar-left.svg"))
                  && !slotIconSource(leftSlot).contains(QStringLiteral("-fill")),
              QStringLiteral("an empty slot draws the hollow sidebar"));
        slotModel.setSlotState(int(gui::DockArea::Left), true, true,
                               QStringLiteral("Show or hide the left side"), QStringLiteral("tip"));
        QApplication::processEvents();
        check(leftSlot->property("checked").toBool(),
              QStringLiteral("a showing slot takes the checked state"));
        check(slotIconSource(leftSlot).contains(QStringLiteral("sidebar-left-fill.svg")),
              QStringLiteral("and draws the filled sidebar instead of a brighter tint"));
    }

    // ---- the five menus and their titles ------------------------------------
    QObject* fileMenu = root->findChild<QObject*>(QStringLiteral("fileMenu"));
    QObject* panelsMenu = root->findChild<QObject*>(QStringLiteral("panelsMenu"));
    check(fileMenu != nullptr, QStringLiteral("the File menu exists"));
    check(panelsMenu != nullptr, QStringLiteral("the Panels menu exists"));
    if (!fileMenu || !panelsMenu)
        return; // the failed checks above are the failure
    check(fileMenu->property("title").toString() == QStringLiteral("File"),
          QStringLiteral("its title is the registry's word"));
    check(fileMenu->property("count").toInt() > 5, QStringLiteral("the File menu has its rows"));
    check(panelsMenu->property("count").toInt() == 6,
          QStringLiteral("the Panels menu has six rows (Rig, Exports and Assets included)"));

    // ---- an ordinary Action is a MenuCommand proxy ---------------------------
    QObject* newProject = fileMenu->findChild<QObject*>(QStringLiteral("action_new-project"));
    check(newProject != nullptr, QStringLiteral("the File menu's first action exists"));
    if (newProject) {
        check(newProject->property("text").toString() == QStringLiteral("New project"),
              QStringLiteral("and carries the command's words"));
        check(newProject->property("enabled").toBool(), QStringLiteral("and its enabled state"));
        check(newProject->property("shortcutText").toString().isEmpty(),
              QStringLiteral("a row with no key shows no shortcut"));
        check(QMetaObject::invokeMethod(newProject, "trigger"), QStringLiteral("the action can be triggered"));
        QApplication::processEvents(); // HeaderAction defers the command one loop turn
        check(menu.triggered == 1 && menu.last == QStringLiteral("new-project"),
              QStringLiteral("triggering it runs the command registry, once"));

        menu.menuCommand(QStringLiteral("new-project"))->setEnabled(false);
        check(!newProject->property("enabled").toBool(),
              QStringLiteral("disabling the command disables the action"));
        QMetaObject::invokeMethod(newProject, "trigger");
        QApplication::processEvents();
        check(menu.triggered == 1, QStringLiteral("and a disabled action does not run it"));
        menu.menuCommand(QStringLiteral("new-project"))->setEnabled(true);
    }

    // ---- the shortcut column is the EFFECTIVE chord (step A3) --------------
    QObject* saveRow = fileMenu->findChild<QObject*>(QStringLiteral("action_save-project"));
    check(saveRow != nullptr, QStringLiteral("the File menu's Save project row exists"));
    if (saveRow) {
        check(saveRow->property("shortcutText").toString() == QStringLiteral("Ctrl+S"),
              QStringLiteral("and shows the chord the dispatcher resolves"));
    }

    // The Assets row is a Panels row now, not Edit's dialog toggle: the panel it
    // shows is a dock, so its row is checkable exactly like the other four.
    QObject* assetsRow = panelsMenu->findChild<QObject*>(QStringLiteral("action_panel-assets"));
    check(assetsRow != nullptr, QStringLiteral("the Panels menu carries the Assets row"));
    if (assetsRow) {
        check(assetsRow->property("text").toString() == QStringLiteral("Assets"),
              QStringLiteral("and names the panel"));
        check(assetsRow->property("checkableState").toBool(),
              QStringLiteral("it is checkable, so it can show the dock's state"));
    }
    check(root->findChild<QObject*>(QStringLiteral("action_assets")) == nullptr,
          QStringLiteral("the old Edit > Assets row is gone (the dialog toggle)"));

    // ---- a checkable Panels row follows the window-owned state --------------
    QObject* toolsRow = panelsMenu->findChild<QObject*>(QStringLiteral("action_panel-tools"));
    check(toolsRow != nullptr, QStringLiteral("the Panels menu has its Tools row"));
    if (toolsRow) {
        check(toolsRow->property("checkableState").toBool(), QStringLiteral("the row is checkable"));
        check(!toolsRow->property("checkedState").toBool(), QStringLiteral("and starts unchecked"));
        menu.menuCommand(QStringLiteral("panel-tools"))->setChecked(true);
        check(toolsRow->property("checkedState").toBool(),
              QStringLiteral("the command's checked state reaches the row"));
        QMetaObject::invokeMethod(toolsRow, "trigger");
        // HeaderCheckableAction defers trigger() one event-loop turn (Qt.callLater)
        // and the registry coalesces its state signal into a zero-timer turn; wait
        // for the settled value instead of assuming one processEvents() covers both.
        check(QTest::qWaitFor([&] {
                  return menu.triggered == 2 && menu.last == QStringLiteral("panel-tools")
                         && !toolsRow->property("checkedState").toBool();
              }, 2000),
              QStringLiteral("pressing the checkable row triggers the one command and settles "
                             "on the state the window pushed back"));
        // The library flips a checkable command before running its body; the fake window
        // pushes the dock's real state back, and that is what the row must show.
        check(!toolsRow->property("checkedState").toBool(),
              QStringLiteral("and the state the window pushed back wins over the library's flip"));

        menu.menuCommand(QStringLiteral("panel-tools"))->setChecked(false);
        check(!toolsRow->property("checkedState").toBool(),
              QStringLiteral("the window can correct the row after a refused toggle"));
    }

    // ---- the dynamic submenu uses the documented Instantiator + addAction ---
    QObject* recentMenu = fileMenu->findChild<QObject*>(QStringLiteral("recentMenu"));
    check(recentMenu != nullptr, QStringLiteral("the Open recent submenu exists"));
    if (recentMenu) {
        check(recentMenu->property("count").toInt() == 1,
              QStringLiteral("and the Instantiator added the one recent entry"));
        check(recentMenu->property("title").toString() == QStringLiteral("Open recent"),
              QStringLiteral("with the registry's title"));
    }

    // ---- the delegates are the app's, not Basic's ----------------------------
    QVariant menuDelegate = fileMenu->property("delegate");
    check(menuDelegate.isValid() && menuDelegate.value<QObject*>() != nullptr,
          QStringLiteral("the menu carries a delegate component"));
    }
};

QTEST_MAIN(TestHeaderScene)

#include "header_scene.moc"
