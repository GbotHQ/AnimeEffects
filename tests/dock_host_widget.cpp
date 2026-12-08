// The QML dock HOST, with real native panel surfaces: where the widgets sit,
// that the chrome's mask really lets panel input through, that no QDockWidget
// is involved, and that a layout survives a save/restore and a float/dock cycle.
//
// The mask is the non-obvious half. The chrome is a QQuickWidget raised ABOVE
// the panel widgets; if its widget mask did not clip hit-testing, every panel
// would be dead the moment the dock was built. `childAt` is the same hit-test
// the event dispatcher uses, so a content point resolving to the panel (and a
// tab-strip point resolving to the chrome) is the contract.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/dock_host_widget
// harness: Qt Test (a QApplication and a QQuickWidget chrome; QTEST_MAIN
// constructs the application), ONE case on purpose: the blocks drive one native
// dock through geometry, input, drags, close/reopen, persistence and float, in
// order.
#include <QApplication>
#include <QDockWidget>
#include <QHash>
#include <QDir>
#include <QFileInfo>
#include <QMouseEvent>
#include <QPainter>
#include <QQuickStyle>
#include <QQuickWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QVariantList>

#include "gui/DockFloatWindow.h"
#include "gui/DockHost.h"
#include "gui/qml/QmlFormAccessibility.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {


[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

class Probe: public QWidget {
public:
    explicit Probe(const QColor& aColor, QWidget* aParent = nullptr)
        : QWidget(aParent), mColor(aColor) {
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_OpaquePaintEvent, false);
    }
    int presses = 0;
    QString lastTitle;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), mColor);
    }
    void mousePressEvent(QMouseEvent* aEvent) override {
        ++presses;
        aEvent->accept();
    }

private:
    QColor mColor;
};

gui::DockPanelSpec panelSpec(const QString& aId, const QString& aTitle, gui::DockArea aHome,
                             bool aFixed = false, bool aClosable = true) {
    gui::DockPanelSpec spec;
    spec.id = aId;
    spec.title = aTitle;
    spec.homeArea = aHome;
    spec.fixed = aFixed;
    spec.closable = aClosable;
    spec.minWidth = 200;
    spec.minHeight = 160;
    return spec;
}

struct Fixture {
    QHash<QString, Probe*> probes;
    void registerAll(gui::DockHost& aHost) {
        struct Item {
            const char* id;
            const char* title;
            gui::DockArea area;
            bool fixed;
            bool closable;
        };
        static const Item items[] = {
            {"canvas", "Canvas", gui::DockArea::None, true, false},
            {"tools", "Tools", gui::DockArea::Left, false, true},
            {"properties", "Properties", gui::DockArea::Right, false, true},
            {"exports", "Exports", gui::DockArea::Right, false, true},
            {"animation", "Animation", gui::DockArea::Bottom, false, true},
        };
        static const QColor colors[] = {
            QColor(20, 20, 20), QColor(60, 90, 120), QColor(80, 60, 100),
            QColor(90, 110, 70), QColor(120, 100, 50),
        };
        int index = 0;
        for (const Item& item : items) {
            auto* probe = new Probe(colors[index++], &aHost);
            probes.insert(QString::fromLatin1(item.id), probe);
            aHost.registerPanel(panelSpec(QString::fromLatin1(item.id),
                                          QString::fromLatin1(item.title), item.area,
                                          item.fixed, item.closable),
                                probe);
        }
    }
};

} // namespace

// The old main took an optional screenshot directory as argv[1]; Qt Test owns
// argv and ctest appends its loggers (-o -,txt -o <xml>,junitxml), so main
// filters those out and keeps the positional argument.
static QStringList gTestArgs;

class TestDockHostWidget : public QObject {
    Q_OBJECT

private slots:
    void nativeDockSurfacesFollowTheModel() {

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    gui::installQmlFormAccessibility();

    QTemporaryDir iconDir;
    check(iconDir.isValid(), QStringLiteral("a scratch dir for the tinted icons"));
    gui::QmlTheme theme;
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), iconDir.path(), theme::Colors::current());
    theme::setIconDir(iconDir.path());

    const QString outDir = gTestArgs.isEmpty() ? QStringLiteral("build/shots")
                                              : gTestArgs.first();

    QWidget shell;
    shell.resize(1200, 780);
    shell.show();
    auto* host = new gui::DockHost(gui::LocaleParam(), &shell);
    host->setGeometry(0, 0, 1200, 780);
    host->show();

    Fixture fixture;
    fixture.registerAll(*host);
    host->buildDefaultLayout();
    QApplication::processEvents();

    auto* chrome = host->findChild<QQuickWidget*>(QStringLiteral("dockChrome"));
    check(chrome != nullptr, QStringLiteral("the dock owns one QML chrome widget"));
    check(chrome && chrome->status() == QQuickWidget::Ready,
          QStringLiteral("the QML chrome scene loads"));
    check(host->findChildren<QDockWidget*>().isEmpty(),
          QStringLiteral("no QDockWidget is created anywhere in the dock"));
    {
        bool anyDock = false;
        for (QWidget* widget : shell.findChildren<QWidget*>())
            anyDock = anyDock || qobject_cast<QDockWidget*>(widget) != nullptr;
        check(!anyDock, QStringLiteral("and none in the whole window"));
    }

    auto* layout = host->layout();
    auto* tools = fixture.probes.value(QStringLiteral("tools"));
    auto* canvas = fixture.probes.value(QStringLiteral("canvas"));
    auto* properties = fixture.probes.value(QStringLiteral("properties"));
    auto* exports = fixture.probes.value(QStringLiteral("exports"));
    check(tools && canvas && properties && exports,
          QStringLiteral("every native surface is registered"));

    // ---- native surfaces sit exactly in the model's content rectangles ------
    {
        const QRect toolsContent =
            layout->contentRect(layout->groupIdForPanel(QStringLiteral("tools")));
        check(tools->isVisible() && tools->geometry() == toolsContent,
              QStringLiteral("the Tools surface fills its group's content rectangle"));
        const QRect canvasContent =
            layout->contentRect(layout->groupIdForPanel(QStringLiteral("canvas")));
        check(canvas->isVisible() && canvas->geometry() == canvasContent,
              QStringLiteral("the canvas fills the centre"));
        check(properties->isVisible(), QStringLiteral("the active right tab is shown"));
        check(!exports->isVisible(),
              QStringLiteral("the inactive tab of a group is hidden, not stacked"));
        check(layout->activePanel(layout->groupIdForPanel(QStringLiteral("properties")))
                  == QStringLiteral("properties"),
              QStringLiteral("Properties is the right group's active tab"));
    }

    // ---- the mask lets panel input through ----------------------------------
    {
        const QPoint contentPoint = canvas->geometry().center();
        check(host->childAt(contentPoint) == canvas,
              QStringLiteral("a content point hit-tests to the canvas, not the chrome"));
        const QRect toolsRect =
            layout->groupRect(layout->groupIdForPanel(QStringLiteral("tools")));
        const QPoint stripPoint(toolsRect.x() + 24, toolsRect.y() + 8);
        check(host->childAt(stripPoint) == chrome,
              QStringLiteral("a tab-strip point hit-tests to the QML chrome"));
        const QPoint sashPoint = [&]() {
            for (const QVariant& value : layout->sashes()) {
                auto* sash = qobject_cast<gui::DockSashItem*>(value.value<QObject*>());
                if (sash && sash->height() > 40)
                    return QPoint(sash->x() + sash->width() / 2,
                                  sash->y() + sash->height() / 2);
            }
            return QPoint(-1, -1);
        }();
        check(sashPoint.x() >= 0 && host->childAt(sashPoint) == chrome,
              QStringLiteral("a seam hit-tests to the QML chrome"));
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(contentPoint),
                          QPointF(host->mapToGlobal(contentPoint)), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &press);
        check(canvas->presses == 1, QStringLiteral("a synthesized press reaches the panel"));
    }

    // ---- a seam drag receives the press even when a native panel owns it ----
    {
        gui::DockSashItem* seam = nullptr;
        for (const QVariant& value : layout->sashes()) {
            auto* sash = qobject_cast<gui::DockSashItem*>(value.value<QObject*>());
            if (sash && sash->vertical() && sash->height() > 40) {
                seam = sash;
                break;
            }
        }
        check(seam != nullptr, QStringLiteral("the layout exposes a vertical seam"));
        if (seam) {
            const QString toolsGroup = layout->groupIdForPanel(QStringLiteral("tools"));
            const int before = layout->contentRect(toolsGroup).width();
            const int canvasPresses = canvas->presses;
            const QPoint start(seam->x() + seam->width() / 2, seam->y() + 40);
            const QPoint end = start + QPoint(60, 0);
            const auto send = [&](QEvent::Type type, const QPoint& global,
                                  Qt::MouseButton button, Qt::MouseButtons buttons) {
                QMouseEvent event(type, QPointF(canvas->mapFromGlobal(global)),
                                  QPointF(global), button, buttons, Qt::NoModifier);
                QApplication::sendEvent(canvas, &event);
                QApplication::processEvents();
            };
            send(QEvent::MouseButtonPress, host->mapToGlobal(start), Qt::LeftButton,
                 Qt::LeftButton);
            send(QEvent::MouseMove, host->mapToGlobal(start + QPoint(20, 0)), Qt::NoButton,
                 Qt::LeftButton);
            send(QEvent::MouseMove, host->mapToGlobal(end), Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, host->mapToGlobal(end), Qt::LeftButton,
                 Qt::NoButton);
            check(layout->contentRect(toolsGroup).width() == before + 60,
                  QStringLiteral("dragging the seam over a native panel resizes the area"));
            check(canvas->presses == canvasPresses,
                  QStringLiteral("and the panel never sees the seam press"));
        }
    }

    // ---- a key the scene has no use for reaches the window -------------------
    {
        int escapedKeys = 0;
        class KeyCounter: public QObject {
        public:
            int* count;
            explicit KeyCounter(int* aCount): count(aCount) {}
            bool eventFilter(QObject*, QEvent* aEvent) override {
                if (aEvent->type() == QEvent::KeyPress
                    && static_cast<QKeyEvent*>(aEvent)->key() == Qt::Key_F12) {
                    ++*count;
                    return true;
                }
                return false;
            }
        } counter(&escapedKeys);
        shell.installEventFilter(&counter);
        chrome->setFocus(Qt::OtherFocusReason);
        QApplication::processEvents();
        QTest::keyClick(chrome, Qt::Key_F12);
        QApplication::processEvents();
        check(escapedKeys == 1,
              QStringLiteral("an unhandled key walks out of the QML chrome to the window"));
        shell.removeEventFilter(&counter);
    }

    // ---- the drag ghost is inside the chrome mask at the window edges -------
    {
        const QSize size = host->size();
        layout->beginDrag(QStringLiteral("tools"), size.width() - 5, size.height() - 5);
        QApplication::processEvents();
        // DockHost.qml clamps the ghost inside the scene; the mask that makes
        // it visible must use the same origin or the edge clips it.
        const int ghostWidth = 170;
        const int ghostHeight = 28;
        const QPoint ghostOrigin(qMin(layout->dragX() + 10, size.width() - ghostWidth - 2),
                                 qMin(layout->dragY() + 10, size.height() - ghostHeight - 2));
        const QRegion mask = chrome->mask();
        check(mask.contains(ghostOrigin),
              QStringLiteral("the dragged tab is inside the chrome mask at the edge"));
        check(mask.contains(ghostOrigin + QPoint(ghostWidth - 2, ghostHeight - 2)),
              QStringLiteral("and the ghost is visible right up to its corner"));
        layout->cancelDrag();
        QApplication::processEvents();
        check(host->childAt(canvas->geometry().center()) == canvas,
              QStringLiteral("cancelling the drag restores the content hit-test"));
    }

    // ---- a screenshot of the real native dock --------------------------------
    {
        QDir().mkpath(outDir);
        const QImage image = host->grab().toImage();
        check(!image.isNull(), QStringLiteral("the dock host renders"));
        check(image.save(outDir + QStringLiteral("/dock-host-native.png")),
              QStringLiteral("the native dock is captured"));
    }

    // ---- close / reopen keeps the native surfaces in step -------------------
    {
        const QString rightGroup = layout->groupIdForPanel(QStringLiteral("exports"));
        host->closePanel(QStringLiteral("exports"));
        QApplication::processEvents();
        check(!exports->isVisible(), QStringLiteral("closing a tab hides its surface"));
        check(!layout->groupTabs(rightGroup).contains(QStringLiteral("exports")),
              QStringLiteral("and removes it from the group"));
        host->showPanel(QStringLiteral("exports"));
        QApplication::processEvents();
        check(layout->groupTabs(layout->groupIdForPanel(QStringLiteral("exports")))
                  .contains(QStringLiteral("properties")),
              QStringLiteral("reopening puts it back with its old tab"));
        // Reopening made Exports the active tab; the slot-toggle section below
        // asserts the Properties surface, so make it the visible tab again.
        layout->activate(QStringLiteral("properties"));
        QApplication::processEvents();
    }

    // ---- persistence ---------------------------------------------------------
    {
        host->closePanel(QStringLiteral("animation"));
        const QByteArray state = host->saveState();
        check(!state.isEmpty(), QStringLiteral("the dock serializes"));

        QWidget shell2;
        shell2.resize(1200, 780);
        shell2.show();
        auto* host2 = new gui::DockHost(gui::LocaleParam(), &shell2);
        host2->setGeometry(0, 0, 1200, 780);
        host2->show();
        Fixture fixture2;
        fixture2.registerAll(*host2);
        host2->buildDefaultLayout();
        check(host2->restoreState(state), QStringLiteral("the state restores into a new host"));
        QApplication::processEvents();
        check(!host2->panelVisible(QStringLiteral("animation")),
              QStringLiteral("the closed panel is still closed"));
        check(host2->layout()->panelArea(QStringLiteral("tools")) == gui::DockArea::Left,
              QStringLiteral("and Tools is still on the left"));
        check(host2->panelVisible(QStringLiteral("properties")),
              QStringLiteral("the right group is still populated"));
        check(host2->saveState() == state,
              QStringLiteral("saving the restored host produces the same state"));
    }

    // ---- float and dock back -------------------------------------------------
    {
        const QRect dockedTools =
            host->layout()->groupRect(host->layout()->groupIdForPanel(QStringLiteral("tools")));
        host->floatPanel(QStringLiteral("tools"));
        QApplication::processEvents();
        auto* window = host->findChild<gui::DockFloatWindow*>();
        check(window != nullptr, QStringLiteral("floating a panel opens a plain tool window"));
        check(window && window->windowTitle() == QStringLiteral("Tools"),
              QStringLiteral("with the panel's title for the window manager"));
        check(tools->window() == window,
              QStringLiteral("the panel's surface moved into it"));
        check(host->layout()->panel(QStringLiteral("tools"))->groupId().isEmpty(),
              QStringLiteral("and the panel is out of the tree"));
        check(host->layout()->panel(QStringLiteral("tools"))->isFloating(),
              QStringLiteral("the model marks it floating"));
        check(host->layout()->panel(QStringLiteral("tools"))->floatGeometry().isValid(),
              QStringLiteral("with a real geometry to restore"));

        host->dockPanel(QStringLiteral("tools"));
        QApplication::processEvents();
        check(tools->window() == &shell,
              QStringLiteral("docking back reparents the surface into the window"));
        check(host->layout()->panelArea(QStringLiteral("tools")) == gui::DockArea::Left,
              QStringLiteral("and it returns to its side"));
        check(host->layout()->groupTabs(
                  host->layout()->groupIdForPanel(QStringLiteral("tools")))
                  .contains(QStringLiteral("tools")),
              QStringLiteral("as a real tab again"));
        const QRect redockedTools =
            host->layout()->groupRect(host->layout()->groupIdForPanel(QStringLiteral("tools")));
        check(qAbs(redockedTools.width() - dockedTools.width()) <= 2,
              QStringLiteral("at its docked width (%1 vs %2)")
                  .arg(redockedTools.width()).arg(dockedTools.width()));
    }

    // ---- a floating panel survives a save/restore ---------------------------
    {
        // A docked-back float window is deleteLater()'d, so findChild() can
        // still see the old hidden one; the live window is the visible one.
        const auto liveFloatWindow = [](gui::DockHost* aHost) -> gui::DockFloatWindow* {
            for (auto* window : aHost->findChildren<gui::DockFloatWindow*>()) {
                if (window->isVisible())
                    return window;
            }
            return nullptr;
        };
        host->floatPanel(QStringLiteral("tools"));
        QApplication::processEvents();
        auto* floatWindow = liveFloatWindow(host);
        const QRect geometry(140, 160, 300, 320);
        if (floatWindow)
            floatWindow->setCurrentGeometry(geometry);
        QApplication::processEvents();
        check(floatWindow != nullptr, QStringLiteral("the floating window is live before saving"));
        const QByteArray floatingState = host->saveState();

        QWidget shell3;
        shell3.resize(1200, 780);
        shell3.show();
        auto* host3 = new gui::DockHost(gui::LocaleParam(), &shell3);
        host3->setGeometry(0, 0, 1200, 780);
        host3->show();
        Fixture fixture3;
        fixture3.registerAll(*host3);
        host3->buildDefaultLayout();
        check(host3->restoreState(floatingState),
              QStringLiteral("a floating panel's state restores into a new host"));
        QApplication::processEvents();
        auto* tools3 = fixture3.probes.value(QStringLiteral("tools"));
        auto* restoredWindow = host3->findChild<gui::DockFloatWindow*>();
        check(host3->layout()->panel(QStringLiteral("tools"))->isFloating(),
              QStringLiteral("the panel is still floating"));
        check(restoredWindow != nullptr,
              QStringLiteral("and gets its own tool window back"));
        check(tools3->window() == restoredWindow,
              QStringLiteral("with its surface inside it"));
        check(host3->layout()->panel(QStringLiteral("tools"))->floatGeometry() == geometry,
              QStringLiteral("at the saved geometry"));
        host3->refreshTheme();
        host->refreshTheme();
        QApplication::processEvents();
        check(restoredWindow->isVisible(),
              QStringLiteral("and the float window survives a theme refresh"));
        host3->dockPanel(QStringLiteral("tools"));
        QApplication::processEvents();
        check(tools3->window() == &shell3,
              QStringLiteral("and docking it back still works after a restore"));

        // Restoring another document over a live floated panel must bring its
        // surface back: the model resets the floating flags while it restores,
        // so the host has to reconcile its windows, not just create the ones
        // the new state names.
        check(host->layout()->panel(QStringLiteral("tools"))->isFloating(),
              QStringLiteral("the first host still has its float open"));
        const QByteArray dockedState = host3->saveState();
        check(host->restoreState(dockedState),
              QStringLiteral("a docked state restores over a live float"));
        QApplication::processEvents();
        check(!host->layout()->panel(QStringLiteral("tools"))->isFloating(),
              QStringLiteral("the panel is docked again"));
        check(tools->window() == &shell,
              QStringLiteral("and its surface is back in the window"));
        bool anyVisibleFloat = false;
        for (auto* window : host->findChildren<gui::DockFloatWindow*>())
            anyVisibleFloat = anyVisibleFloat || window->isVisible();
        check(!anyVisibleFloat, QStringLiteral("with no stale tool window left"));
    }

    // ---- the slot toggles move the native surfaces too ----------------------
    {
        const QRect before =
            layout->groupRect(layout->groupIdForPanel(QStringLiteral("canvas")));
        host->toggleArea(int(gui::DockArea::Right));
        QApplication::processEvents();
        const QRect after =
            layout->groupRect(layout->groupIdForPanel(QStringLiteral("canvas")));
        check(after.width() > before.width(),
              QStringLiteral("hiding the right slot gives its width back to the canvas"));
        check(!properties->isVisible(), QStringLiteral("and hides the right surfaces"));
        host->toggleArea(int(gui::DockArea::Right));
        QApplication::processEvents();
        check(properties->isVisible(), QStringLiteral("showing the slot brings them back"));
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
    TestDockHostWidget test;
    return QTest::qExec(&test, argc, argv);
}
#include "dock_host_widget.moc"
