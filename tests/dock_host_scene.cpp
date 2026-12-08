// The QML dock SCENE, offscreen: the tab strips, the seams and the drag
// preview are drawn from the model, the tabs are reachable through QAccessible
// by name, and every state the dock can take is captured as a PNG.
//
// This is the visual/documentation gate for docs/design/ui/docking.md: the
// screenshots in build/shots/dock-*.png are the "after" side of the parity
// table. They are rendered by a real QQuickWindow under QT_QPA_PLATFORM=offscreen,
// so no display, compositor or window manager is involved.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/dock_host_scene [outdir]
#include <QAccessible>
// harness: Qt Test (a QApplication and a QQuickWindow; QTEST_MAIN constructs the
// application), ONE case on purpose: the blocks drive one dock scene through
// tab activation, menu, close/reopen, drag preview and split, in order.
#include <QApplication>
#include <QDir>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <QTextStream>
#include <QUrl>
#include <QVariantList>

#include "gui/DockLayout.h"
#include "gui/qml/QmlFormAccessibility.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {


[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

void collectItems(QQuickItem* aItem, QList<QQuickItem*>& aOut) {
    if (!aItem)
        return;
    aOut << aItem;
    for (QQuickItem* child : aItem->childItems())
        collectItems(child, aOut);
}

QList<QQuickItem*> itemsWithRole(QQuickItem* aRoot, QAccessible::Role aRole,
                                 const QString& aName = QString()) {
    QList<QQuickItem*> out;
    QList<QQuickItem*> all;
    collectItems(aRoot, all);
    for (QQuickItem* item : all) {
        QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(item);
        if (!iface || iface->role() != aRole)
            continue;
        if (!aName.isEmpty() && iface->text(QAccessible::Name) != aName)
            continue;
        out << item;
    }
    return out;
}

gui::DockPanelSpec panelSpec(const QString& aId, gui::DockArea aHome, bool aFixed = false,
                             bool aClosable = true) {
    gui::DockPanelSpec spec;
    spec.id = aId;
    spec.title = aId.left(1).toUpper() + aId.mid(1);
    spec.homeArea = aHome;
    spec.fixed = aFixed;
    spec.closable = aClosable;
    return spec;
}

void registerAll(gui::DockLayout& aLayout) {
    aLayout.registerPanel(panelSpec(QStringLiteral("canvas"), gui::DockArea::None, true, false));
    aLayout.registerPanel(panelSpec(QStringLiteral("tools"), gui::DockArea::Left));
    aLayout.registerPanel(panelSpec(QStringLiteral("properties"), gui::DockArea::Right));
    aLayout.registerPanel(panelSpec(QStringLiteral("exports"), gui::DockArea::Right));
    aLayout.registerPanel(panelSpec(QStringLiteral("animation"), gui::DockArea::Bottom));
}

bool grab(QQuickWindow& aWindow, const QString& aPath) {
    // The scene paints only the chrome; the content rectangles belong to the
    // native panel surfaces and are transparent here. Composite the grab over
    // the dock's base so the artifact shows what the dock looks like rather
    // than a transparent page (the real window shows the panel widgets there).
    const QImage grabbed = aWindow.grabWindow();
    if (grabbed.isNull())
        return false;
    QImage image(grabbed.size(), QImage::Format_RGB32);
    image.fill(theme::Colors::current().base);
    QPainter painter(&image);
    painter.drawImage(0, 0, grabbed);
    painter.end();
    QDir().mkpath(QFileInfo(aPath).absolutePath());
    return image.save(aPath);
}

} // namespace

// QML items created by a delegate can be visually parented without being QObject
// children of the scene root, so findChild() misses them: walk the item tree.
QQuickItem* itemNamed(QQuickItem* aRoot, const QString& aName)
{
    if (!aRoot)
        return nullptr;
    if (aRoot->objectName() == aName)
        return aRoot;
    for (QQuickItem* child : aRoot->childItems()) {
        if (QQuickItem* hit = itemNamed(child, aName))
            return hit;
    }
    return nullptr;
}

// The old main took an optional screenshot directory as argv[1]; Qt Test owns
// argv and ctest appends its loggers (-o -,txt -o <xml>,junitxml), so main
// filters those out and keeps the positional argument.
static QStringList gTestArgs;

class TestDockHostScene : public QObject {
    Q_OBJECT

private slots:
    void dockSceneTabsMenuAndDragPreview() {

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    gui::installQmlFormAccessibility();

    QTemporaryDir iconDir;
    check(iconDir.isValid(), QStringLiteral("a scratch dir for the tinted icons"));
    gui::QmlTheme theme;
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), iconDir.path(), theme::Colors::current());
    theme::setIconDir(iconDir.path());

    const QString outDir = gTestArgs.isEmpty() ? QStringLiteral("build/shots")
                                              : gTestArgs.first();

    gui::DockLayout layout;
    registerAll(layout);
    layout.setViewport(QSize(1200, 760));
    layout.buildDefaultLayout();

    QObject host; // the scene does not call back into the host
    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("dockLayout"), &layout);
    engine.rootContext()->setContextProperty(QStringLiteral("dockHost"), &host);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("uiFont"), QApplication::font());

    QQmlComponent component(&engine, QUrl(QStringLiteral("file:" AE_QML_DIR "/DockHost.qml")));
    if (component.isError()) {
        QTextStream(stderr) << "the dock scene's QML does not load:\n";
        for (const QQmlError& error : component.errors())
            QTextStream(stderr) << "  " << error.toString() << "\n";
        QFAIL("the dock scene QML does not load");
    }
    check(component.status() == QQmlComponent::Ready, QStringLiteral("the dock scene's QML is Ready"));

    QScopedPointer<QObject> created(component.create());
    auto* root = qobject_cast<QQuickItem*>(created.data());
    check(root != nullptr, QStringLiteral("the dock scene instantiates"));
    if (!root)
        QFAIL("the dock scene instantiates");

    QQuickWindow window;
    // The scene is only the chrome. In the application the content rectangles
    // are covered by the native panel surfaces; for this capture the window's
    // own clear colour stands in for them, so a screenshot shows the dock's ink
    // rather than an unrelated white page.
    window.setColor(theme.base());
    root->setParentItem(window.contentItem());
    window.resize(1200, 760);
    window.show();
    QApplication::processEvents();
    root->setWidth(1199);
    root->setHeight(759);
    QApplication::processEvents();

    // ---- the tabs are real accessible controls -------------------------------
    {
        const QList<QQuickItem*> tabs = itemsWithRole(root, QAccessible::PageTab);
        check(tabs.size() == 4,
              QStringLiteral("four dockable panel tabs are in the accessibility tree (got %1)")
                  .arg(tabs.size()));
        for (const QString& title : {QStringLiteral("tools"), QStringLiteral("properties"),
                                     QStringLiteral("exports"), QStringLiteral("animation")}) {
            const QList<QQuickItem*> found = itemsWithRole(
                root, QAccessible::PageTab, title.left(1).toUpper() + title.mid(1));
            check(!found.isEmpty(), QStringLiteral("the %1 tab is addressable by name").arg(title));
        }
        check(itemsWithRole(root, QAccessible::PageTab, QStringLiteral("Canvas")).isEmpty(),
              QStringLiteral("the canvas has no tab (it is the fixed centre)"));
    }

    // ---- the tab's context menu opens as its own window -----------------------
    {
        // The application hosts this scene in a QQuickWidget whose WIDGET MASK is
        // only the tab strips and seams (DockHost::updateChromeMask), so a popup
        // left in the scene is clipped away by that mask: MEASURED 2026-12-01, a
        // right-click on a tab put "Float panel"/"Close panel" in the
        // accessibility tree while the screen showed nothing, and a click at the
        // menu's own reported row reached the panel underneath. Popup.Window makes
        // the menu a window of its own, which a widget mask cannot clip; the header
        // scene sets the same type for the same reason (HeaderMenu.qml). The gate
        // is the behaviour, not a property read: a right press on the tab must
        // produce a visible Qt::Popup window.
        const QList<QQuickItem*> exportsTab =
            itemsWithRole(root, QAccessible::PageTab, QStringLiteral("Exports"));
        check(!exportsTab.isEmpty(), QStringLiteral("the Exports tab is there to right-click"));
        QStringList windowsSeen;
        if (!exportsTab.isEmpty()) {
            QQuickItem* tab = exportsTab.first();
            QTest::mouseClick(&window, Qt::RightButton, Qt::NoModifier,
                              tab->mapToScene(QPointF(tab->width() / 2, tab->height() / 2))
                                  .toPoint());
            QApplication::processEvents();
        }
        bool popupWindow = false;
        for (QWindow* candidate : QGuiApplication::topLevelWindows()) {
            windowsSeen << QStringLiteral("%1 popup=%2 visible=%3")
                               .arg(QString::fromLatin1(candidate->metaObject()->className()),
                                    (candidate->flags() & Qt::Popup) ? QStringLiteral("yes")
                                                                     : QStringLiteral("no"),
                                    candidate->isVisible() ? QStringLiteral("yes")
                                                           : QStringLiteral("no"));
            if ((candidate->flags() & Qt::Popup) && candidate->isVisible())
                popupWindow = true;
        }
        check(popupWindow,
              QStringLiteral("the tab context menu opens as its own window [%1]")
                  .arg(windowsSeen.join(QStringLiteral("; "))));
        // Leave no popup open behind us: the captures below grab the scene.
        for (QWindow* candidate : QGuiApplication::topLevelWindows()) {
            if ((candidate->flags() & Qt::Popup) && candidate->isVisible())
                candidate->close();
        }
        QApplication::processEvents();
    }

    // ---- activate through the scene's own tab --------------------------------
    {
        const QList<QQuickItem*> exportsTab =
            itemsWithRole(root, QAccessible::PageTab, QStringLiteral("Exports"));
        if (!exportsTab.isEmpty()) {
            QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(exportsTab.first());
            if (iface && iface->actionInterface())
                iface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        }
        check(layout.activePanel(layout.groupIdForPanel(QStringLiteral("exports")))
                  == QStringLiteral("exports"),
              QStringLiteral("pressing the Exports tab activates it through QAccessible"));
        const QList<QQuickItem*> closeButtons =
            itemsWithRole(root, QAccessible::Button, QStringLiteral("Close Exports"));
        check(!closeButtons.isEmpty(),
              QStringLiteral("the active tab exposes a named close button"));
        check(grab(window, outDir + QStringLiteral("/dock-active.png")),
              QStringLiteral("the active-tab state is captured"));
    }

    // ---- a press ON the close cross closes the panel -------------------------
    {
        // The cross is drawn for the active or hovered tab, and the POINTER must
        // reach it. The tab's own drag/activate area spans the whole tab; while it
        // was declared after the cross it sat on top, so every press on the cross
        // was read as a press on the tab (activate/drag) and the panel never closed
        // - measured 2026-12-01 on the real app: the cross was visible and clicking
        // it just re-activated Exports. The accessible action above cannot catch
        // this (it bypasses the scene's stacking), so the gate is a real click at
        // the cross's own scene rect.
        const QList<QQuickItem*> closeButtons =
            itemsWithRole(root, QAccessible::Button, QStringLiteral("Close Exports"));
        check(!closeButtons.isEmpty(),
              QStringLiteral("the active tab's close cross is in the tree to click"));
        if (!closeButtons.isEmpty()) {
            QQuickItem* cross = closeButtons.first();
            // The invariant the fix establishes, asked of the scene's own paint
            // order: among the tab's children, the cross has to come after the
            // drag/activate area - higher z, or the same z declared later. Qt
            // Quick paints and hit-tests in exactly that order, so while the
            // cross was declared FIRST and the drag area filled the whole tab,
            // every press on the cross reached the tab instead (activate/drag,
            // panel never closed; measured 2026-12-01 on the real app). The click
            // below is the user-visible half, but it is not the gate: it passed
            // with and without the fix, because the scene's event routing does
            // not reproduce the widget-backed path. This does fail without it.
            const QPointF inside(cross->width() / 2, cross->height() / 2);
            QQuickItem* dragArea = itemNamed(root, QStringLiteral("dockTabDragArea"));
            QQuickItem* closeItem = itemNamed(root, QStringLiteral("dockTabClose"));
            check(dragArea && closeItem, QStringLiteral("both tab hit areas are addressable"));
            if (dragArea && closeItem) {
                const QList<QQuickItem*> siblings = dragArea->parentItem()->childItems();
                const int dragIndex = int(siblings.indexOf(dragArea));
                const int closeIndex = int(siblings.indexOf(closeItem));
                const bool above = (closeItem->z() > dragArea->z())
                    || (closeItem->z() == dragArea->z() && closeIndex > dragIndex
                        && closeIndex >= 0 && dragIndex >= 0);
                check(above,
                      QStringLiteral("the close cross paints above the tab's drag area "
                                     "(z %1 at %2, drag z %3 at %4)")
                          .arg(closeItem->z())
                          .arg(closeIndex)
                          .arg(dragArea->z())
                          .arg(dragIndex));
            }
            const QPointF at = cross->mapToScene(inside);
            QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, at.toPoint());
            QApplication::processEvents();
        }
        gui::DockPanelItem* exports = layout.panel(QStringLiteral("exports"));
        check(exports && !exports->isVisible(),
              QStringLiteral("a press on the Exports tab's close cross closes the panel"));
        check(itemsWithRole(root, QAccessible::PageTab, QStringLiteral("Exports")).isEmpty(),
              QStringLiteral("and its tab leaves the strip"));
    }

    // ---- closing and reopening is drawn, not just modelled -------------------
    {
        layout.closePanel(QStringLiteral("exports"));
        QApplication::processEvents();
        check(itemsWithRole(root, QAccessible::PageTab, QStringLiteral("Exports")).isEmpty(),
              QStringLiteral("a closed panel's tab leaves the scene"));
        layout.showPanel(QStringLiteral("exports"));
        QApplication::processEvents();
        check(!itemsWithRole(root, QAccessible::PageTab, QStringLiteral("Exports")).isEmpty(),
              QStringLiteral("and comes back when it is reopened"));
    }

    // ---- the drag preview and the ghost ---------------------------------------
    {
        auto* preview = root->findChild<QQuickItem*>(QStringLiteral("dockDropPreview"));
        auto* ghost = root->findChild<QQuickItem*>(QStringLiteral("dockDragGhost"));
        check(preview != nullptr && ghost != nullptr,
              QStringLiteral("the scene owns a preview and a drag ghost"));
        if (preview && ghost) {
            check(!preview->isVisible(), QStringLiteral("nothing is drawn before a drag"));
            const QRect canvas =
                layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas")));
            layout.beginDrag(QStringLiteral("tools"), canvas.center().x(), canvas.center().y());
            layout.updateDrag(canvas.left() + 5, canvas.center().y());
            QApplication::processEvents();
            check(preview->isVisible() && ghost->isVisible(),
                  QStringLiteral("a drag shows the target and the carried tab"));
            check(preview->width() == layout.dropWidth()
                      && preview->height() == layout.dropHeight(),
                  QStringLiteral("the preview is the model's own rectangle"));
            check(grab(window, outDir + QStringLiteral("/dock-drag.png")),
                  QStringLiteral("the drag state is captured"));
            layout.cancelDrag();
            QApplication::processEvents();
            check(!preview->isVisible() && !ghost->isVisible(),
                  QStringLiteral("Esc's cancel path clears both"));
        }
    }

    // ---- a split is drawn where the model puts it ----------------------------
    {
        layout.splitPanel(QStringLiteral("tools"),
                          layout.groupIdForPanel(QStringLiteral("canvas")),
                          int(gui::DockArea::Right));
        QApplication::processEvents();
        const QRect tools = layout.groupRect(layout.groupIdForPanel(QStringLiteral("tools")));
        check(tools.width() > 0 && tools.height() > 0,
              QStringLiteral("the split group has a real tab strip rectangle"));
        check(grab(window, outDir + QStringLiteral("/dock-split.png")),
              QStringLiteral("the split state is captured"));
    }

    // ---- the default, for the parity table -----------------------------------
    {
        layout.buildDefaultLayout();
        QApplication::processEvents();
        check(grab(window, outDir + QStringLiteral("/dock-default.png")),
              QStringLiteral("the default layout is captured"));
    }

    // Every screenshot the table names must exist: a QML scene that silently
    // stopped painting would otherwise leave an empty record.
    for (const QString& name : {QStringLiteral("dock-default"), QStringLiteral("dock-active"),
                                QStringLiteral("dock-drag"), QStringLiteral("dock-split")}) {
        check(QFileInfo::exists(outDir + QLatin1Char('/') + name + QStringLiteral(".png")),
              QStringLiteral("%1.png exists").arg(name));
    }

    QTextStream(stdout) << "OK\n";
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    for (int i = 1; i < argc; ++i) {
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (argument == QLatin1String("-o"))
            ++i;
        else if (!argument.startsWith(QLatin1Char('-')))
            gTestArgs << argument;
    }
    TestDockHostScene test;
    return QTest::qExec(&test, argc, argv);
}
#include "dock_host_scene.moc"
