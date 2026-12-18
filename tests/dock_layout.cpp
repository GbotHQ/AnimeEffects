// The QML dock's MODEL: the tree, the tab/slot actions, the sash geometry and
// the persisted form. Widget-free and window-free on purpose - the scene test
// (dock_host_scene) draws it, the widget test (dock_host_widget) seats native
// panels in its rectangles, and this one pins the decisions both of them trust.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/dock_layout
//
// harness: Catch2 v3 (QCoreApplication; widget-free, no window, no GL). Each old
// "---- ..." block is one TEST_CASE, so a failure names the contract.
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTextStream>
#include <QVariantList>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include "gui/DockLayout.h"

namespace {

std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }

// Non-fatal: a case still reports every failed contract it finds.
#define check(ok, what)               \
    do {                              \
        INFO(aeCheckMessage(what));   \
        CHECK(static_cast<bool>(ok)); \
    } while (false)

gui::DockPanelSpec spec(const QString& aId, gui::DockArea aHome, bool aFixed = false, bool aClosable = true) {
    gui::DockPanelSpec result;
    result.id = aId;
    result.title = aId;
    result.homeArea = aHome;
    result.fixed = aFixed;
    result.closable = aClosable;
    result.minWidth = 200;
    result.minHeight = 160;
    return result;
}

void registerAll(gui::DockLayout& aLayout) {
    aLayout.registerPanel(spec(QStringLiteral("canvas"), gui::DockArea::None, true, false));
    aLayout.registerPanel(spec(QStringLiteral("tools"), gui::DockArea::Left));
    aLayout.registerPanel(spec(QStringLiteral("properties"), gui::DockArea::Right));
    aLayout.registerPanel(spec(QStringLiteral("exports"), gui::DockArea::Right));
    aLayout.registerPanel(spec(QStringLiteral("assets"), gui::DockArea::Right));
    aLayout.registerPanel(spec(QStringLiteral("animation"), gui::DockArea::Bottom));
}

QString groupKey(gui::DockLayout& aLayout, const QString& aPanelId) {
    return aLayout.groupTabs(aLayout.groupIdForPanel(aPanelId)).join(QLatin1Char(','));
}

} // namespace

TEST_CASE("default window", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();

        check(layout.groupCount() == 4, QStringLiteral("the default layout has four groups"));
        check(layout.sashCount() == 3, QStringLiteral("and three seams (two columns, one row)"));
        check(groupKey(layout, QStringLiteral("properties"))
                  == QStringLiteral("properties,exports,assets"),
              QStringLiteral("Properties, Exports and Assets share the right group as tabs"));
        check(layout.activePanel(layout.groupIdForPanel(QStringLiteral("properties")))
                  == QStringLiteral("properties"),
              QStringLiteral("Properties is the right group's active tab"));
        check(layout.panelArea(QStringLiteral("tools")) == gui::DockArea::Left,
              QStringLiteral("Tools is on the left"));
        check(layout.panelArea(QStringLiteral("properties")) == gui::DockArea::Right,
              QStringLiteral("Properties is on the right"));
        check(layout.panelArea(QStringLiteral("exports")) == gui::DockArea::Right,
              QStringLiteral("Exports keeps the right area"));
        check(layout.panelArea(QStringLiteral("assets")) == gui::DockArea::Right,
              QStringLiteral("Assets is a right-area tab, not a new column"));
        check(layout.panelArea(QStringLiteral("animation")) == gui::DockArea::Bottom,
              QStringLiteral("Animation is at the bottom"));
        check(layout.panelArea(QStringLiteral("canvas")) == gui::DockArea::None,
              QStringLiteral("the canvas is the centre, not a dock area"));
        check(layout.panel(QStringLiteral("canvas"))->isFixed(),
              QStringLiteral("the canvas is a fixed panel"));

        const QRect tools = layout.groupRect(layout.groupIdForPanel(QStringLiteral("tools")));
        const QRect canvas = layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas")));
        const QRect animation = layout.groupRect(layout.groupIdForPanel(QStringLiteral("animation")));
        const QRect properties = layout.groupRect(layout.groupIdForPanel(QStringLiteral("properties")));
        check(tools.left() == 0 && tools.top() == 0 && tools.height() < 900,
              QStringLiteral("Tools is in the top-left, stopping above Animation"));
        check(canvas.left() == tools.right() + 1,
              QStringLiteral("the canvas starts where the left column ends"));
        check(canvas.top() == tools.top() && canvas.height() == tools.height(),
              QStringLiteral("Tools and Canvas share the top row"));
        check(animation.left() == 0,
              QStringLiteral("Animation spans from the left edge"));
        check(animation.right() == canvas.right(),
              QStringLiteral("Animation spans under both Tools and Canvas"));
        check(animation.top() == canvas.bottom() + 1 && animation.top() == tools.bottom() + 1,
              QStringLiteral("Animation sits directly below the top row"));
        check(properties.left() == canvas.right() + 1,
              QStringLiteral("the right column starts where the canvas ends"));
        check(properties.top() == 0 && properties.height() == 900,
              QStringLiteral("only the right column is full height"));
        check(canvas.width() > 0 && canvas.height() > 0,
              QStringLiteral("the canvas got the flexible space"));
        check(layout.contentRect(layout.groupIdForPanel(QStringLiteral("animation"))).top()
                  == animation.top() + 32,
              QStringLiteral("a group's content starts below its 32px tab strip"));
        check(layout.contentRect(layout.groupIdForPanel(QStringLiteral("animation"))).height()
                  == 296,
              QStringLiteral("the Animation panel keeps its 296px content below the strip"));
        check(layout.contentRect(layout.groupIdForPanel(QStringLiteral("canvas"))) == canvas,
              QStringLiteral("the canvas group has no tab strip"));
        for (const QString& id : {QStringLiteral("tools"), QStringLiteral("properties"),
                                  QStringLiteral("exports"), QStringLiteral("assets"),
                                  QStringLiteral("animation"), QStringLiteral("canvas")}) {
            check(layout.panel(id)->isVisible(), QStringLiteral("%1 is visible by default").arg(id));
        }
    }
}

TEST_CASE("panel registration and toggle", "[dock_layout]") {
    // A test cannot build gui::MainWindow (its constructor needs the whole app;
    // see tests/command_dispatch.cpp). The registration and the toggle row are
    // therefore read from the source the window compiles, and the model above
    // proves what that registration MEANS: an assets panel on the right becomes
    // a tab of Properties' and Exports' group, not a fourth column.
    {
        QFile file(QStringLiteral(AE_GUI_SRC_DIR "/MainWindow.cpp"));
        check(file.open(QIODevice::ReadOnly | QIODevice::Text),
              QStringLiteral("MainWindow.cpp is readable from %1").arg(QStringLiteral(AE_GUI_SRC_DIR)));
        const QString source = QString::fromUtf8(file.readAll());
        check(QRegularExpression(QStringLiteral(
                  "panelSpec\\(QStringLiteral\\(\"assets\"\\), "
                  "menuCommandTitle\\(QStringLiteral\\(\"panel-assets\"\\)\\),\\s*"
                  "DockArea::Right"))
                  .match(source)
                  .hasMatch(),
              QStringLiteral("MainWindow registers the assets panel on the right, titled by the table"));
        check(QRegularExpression(QStringLiteral("\\{\"panel-assets\", \"assets\"\\}"))
                  .match(source)
                  .hasMatch(),
              QStringLiteral("and the panel-assets row in its table toggles that panel"));
        // The matcher can fail: the same expression finds nothing for a panel the
        // window does not register.
        check(!QRegularExpression(QStringLiteral(
                  "panelSpec\\(QStringLiteral\\(\"nonesuch\"\\), tr\\(\"Nonesuch\"\\), DockArea::Right"))
                  .match(source)
                  .hasMatch(),
              QStringLiteral("control: an unregistered panel id is not matched"));
    }
}

TEST_CASE("activation close and reopen", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();

        layout.activate(QStringLiteral("exports"));
        check(layout.activePanel(layout.groupIdForPanel(QStringLiteral("exports")))
                  == QStringLiteral("exports"),
              QStringLiteral("activating a tab makes it the group's active panel"));

        layout.closePanel(QStringLiteral("exports"));
        check(!layout.panel(QStringLiteral("exports"))->isVisible(),
              QStringLiteral("a closed panel is not visible"));
        check(groupKey(layout, QStringLiteral("properties")) == QStringLiteral("properties,assets"),
              QStringLiteral("closing a tab leaves the group's other tabs"));

        layout.showPanel(QStringLiteral("exports"));
        check(groupKey(layout, QStringLiteral("exports")) == QStringLiteral("properties,exports,assets"),
              QStringLiteral("reopening returns it to its remembered group and tab position"));
        check(layout.panel(QStringLiteral("exports"))->isActive(),
              QStringLiteral("and reopens it active"));

        layout.closePanel(QStringLiteral("properties"));
        check(groupKey(layout, QStringLiteral("exports")) == QStringLiteral("exports,assets"),
              QStringLiteral("closing one tab leaves the others"));
        layout.closePanel(QStringLiteral("exports"));
        layout.closePanel(QStringLiteral("assets"));
        check(layout.group(layout.groupIdForPanel(QStringLiteral("properties"))) == nullptr,
              QStringLiteral("closing the last tab removes the group"));
        check(layout.groupCount() == 3, QStringLiteral("and the tree loses that leaf"));

        layout.showPanel(QStringLiteral("properties"));
        check(layout.panelArea(QStringLiteral("properties")) == gui::DockArea::Right,
              QStringLiteral("a panel whose group is gone opens on the remembered side"));
        const QRect canvas = layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas")));
        const QRect properties = layout.groupRect(layout.groupIdForPanel(QStringLiteral("properties")));
        check(properties.left() == canvas.right() + 1,
              QStringLiteral("the new right column is split off the canvas"));
        check(layout.panel(QStringLiteral("properties"))->isActive(),
              QStringLiteral("the reopened panel is active"));

        layout.closePanel(QStringLiteral("canvas"));
        check(layout.panel(QStringLiteral("canvas"))->isVisible(),
              QStringLiteral("the canvas cannot be closed"));
        check(layout.groupCount() == 4, QStringLiteral("and the tree is unchanged"));
    }
}

TEST_CASE("splitting", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();

        layout.splitPanel(QStringLiteral("tools"), layout.groupIdForPanel(QStringLiteral("canvas")),
                          int(gui::DockArea::Right));
        const QRect canvas = layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas")));
        const QRect tools = layout.groupRect(layout.groupIdForPanel(QStringLiteral("tools")));
        check(tools.left() == canvas.right() + 1,
              QStringLiteral("a split puts the panel on the requested side of its target"));
        check(tools.top() == canvas.top() && tools.height() == canvas.height(),
              QStringLiteral("and the two halves share the target's other axis"));
        check(layout.groupCount() == 4,
              QStringLiteral("the vacated left group is gone (four groups again)"));
        check(groupKey(layout, QStringLiteral("tools")) == QStringLiteral("tools"),
              QStringLiteral("the split panel is a group of its own"));
        check(layout.panelArea(QStringLiteral("tools")) == gui::DockArea::Right,
              QStringLiteral("and its area follows where it now sits"));

        layout.splitPanel(QStringLiteral("tools"), layout.groupIdForPanel(QStringLiteral("canvas")),
                          int(gui::DockArea::Top));
        const QRect above = layout.groupRect(layout.groupIdForPanel(QStringLiteral("tools")));
        const QRect below = layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas")));
        check(above.bottom() + 1 == below.top(),
              QStringLiteral("a second split stacks the tool group above the canvas"));
        check(layout.panelArea(QStringLiteral("tools")) == gui::DockArea::Top,
              QStringLiteral("a pane above the canvas has no header toggle"));
    }
}

TEST_CASE("tabs across groups", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();
        const QString toolsGroup = layout.groupIdForPanel(QStringLiteral("tools"));

        layout.movePanelToTab(QStringLiteral("exports"), toolsGroup, 0);
        check(groupKey(layout, QStringLiteral("tools")) == QStringLiteral("exports,tools"),
              QStringLiteral("a tab drop inserts at the index it names"));
        check(layout.activePanel(toolsGroup) == QStringLiteral("exports"),
              QStringLiteral("and activates the moved tab"));
        check(groupKey(layout, QStringLiteral("properties")) == QStringLiteral("properties,assets"),
              QStringLiteral("the source group keeps its other tabs"));

        layout.movePanelToTab(QStringLiteral("canvas"), toolsGroup, 1);
        check(!layout.groupTabs(toolsGroup).contains(QStringLiteral("canvas")),
              QStringLiteral("the canvas can never become a tab"));

        layout.movePanelToTab(QStringLiteral("tools"), toolsGroup, 0);
        check(groupKey(layout, QStringLiteral("tools")) == QStringLiteral("tools,exports"),
              QStringLiteral("reordering inside a group uses the same drop index"));
    }
}

TEST_CASE("sashes", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();

        const QString toolsGroup = layout.groupIdForPanel(QStringLiteral("tools"));
        const int toolsWidth = layout.groupRect(toolsGroup).width();
        gui::DockSashItem* sash = nullptr;
        for (const QVariant& value : layout.sashes()) {
            auto* candidate = qobject_cast<gui::DockSashItem*>(value.value<QObject*>());
            if (candidate && candidate->vertical() && candidate->x() > 0 && candidate->x() < 400)
                sash = candidate;
        }
        check(sash != nullptr, QStringLiteral("the Tools seam is addressable"));
        if (sash) {
            const int line = sash->lineX();
            sash->beginDrag(line);
            sash->dragTo(line + 60);
            sash->endDrag();
            const int grown = layout.groupRect(toolsGroup).width();
            check(grown == toolsWidth + 60,
                  QStringLiteral("a 60px sash drag widens Tools by exactly 60px"));

            sash = nullptr;
            for (const QVariant& value : layout.sashes()) {
                auto* candidate = qobject_cast<gui::DockSashItem*>(value.value<QObject*>());
                if (candidate && candidate->vertical() && candidate->x() > 0 && candidate->x() < 500)
                    sash = candidate;
            }
            if (sash) {
                sash->beginDrag(sash->lineX());
                sash->dragTo(0);
                sash->endDrag();
                check(!layout.panel(QStringLiteral("tools"))->isVisible(),
                      QStringLiteral("past half the minimum the seam folds the pane away"));
            }

            sash = nullptr;
            for (const QVariant& value : layout.sashes()) {
                auto* candidate = qobject_cast<gui::DockSashItem*>(value.value<QObject*>());
                if (candidate && candidate->vertical() && candidate->x() == 0)
                    sash = candidate;
            }
            check(sash != nullptr, QStringLiteral("a folded pane keeps its seam as the way back"));
            if (sash) {
                sash->beginDrag(0);
                sash->dragTo(260);
                sash->endDrag();
                check(layout.panel(QStringLiteral("tools"))->isVisible(),
                      QStringLiteral("dragging the seam back restores the pane"));
                check(layout.groupRect(toolsGroup).width() >= 200,
                      QStringLiteral("and never below the pane's minimum"));
            }
        }
    }
}

TEST_CASE("drag targets", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();

        const QRect canvas = layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas")));
        layout.beginDrag(QStringLiteral("properties"), canvas.center().x(), canvas.center().y());
        check(layout.dragActive(), QStringLiteral("a tab drag starts"));
        check(layout.dropKind() == int(gui::DockLayout::DropKind::None),
              QStringLiteral("the canvas centre is not a tab target"));

        layout.updateDrag(canvas.left() + 4, canvas.center().y());
        check(layout.dropKind() == int(gui::DockLayout::DropKind::Split)
                  && layout.dropArea() == int(gui::DockArea::Left),
              QStringLiteral("the canvas' left band previews a left split"));
        const QRect leftPreview(layout.dropX(), layout.dropY(),
                                layout.dropWidth(), layout.dropHeight());
        const bool dropped = layout.endDrag(canvas.left() + 4, canvas.center().y());
        check(dropped, QStringLiteral("the release performs the previewed split"));
        const QRect properties = layout.groupRect(layout.groupIdForPanel(QStringLiteral("properties")));
        const QRect canvasAfter = layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas")));
        check(properties.right() < canvasAfter.left(),
              QStringLiteral("Properties now sits to the left of the canvas"));
        // The canvas' parent splits vertically, so a sideways split used to
        // take the canvas HEIGHT as the width budget: the preview drew 422px
        // and the drop delivered the 200px minimum.
        check(qAbs(properties.width() - leftPreview.width()) <= 2
                  && qAbs(properties.left() - leftPreview.left()) <= 2,
              QStringLiteral("the sideways drop is the previewed rectangle (%1x%2 vs %3x%4)")
                  .arg(properties.width()).arg(properties.height())
                  .arg(leftPreview.width()).arg(leftPreview.height()));

        // The other axis too: split the now-smaller canvas downwards.
        const QRect midCanvas = layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas")));
        layout.beginDrag(QStringLiteral("properties"), midCanvas.center().x(),
                         midCanvas.center().y());
        layout.updateDrag(midCanvas.center().x(), midCanvas.bottom() - 4);
        check(layout.dropKind() == int(gui::DockLayout::DropKind::Split)
                  && layout.dropArea() == int(gui::DockArea::Bottom),
              QStringLiteral("the canvas' bottom band previews a bottom split"));
        const QRect bottomPreview(layout.dropX(), layout.dropY(),
                                  layout.dropWidth(), layout.dropHeight());
        check(layout.endDrag(midCanvas.center().x(), midCanvas.bottom() - 4),
              QStringLiteral("the release performs that split too"));
        const QRect below = layout.groupRect(layout.groupIdForPanel(QStringLiteral("properties")));
        check(qAbs(below.height() - bottomPreview.height()) <= 2
                  && qAbs(below.top() - bottomPreview.top()) <= 2,
              QStringLiteral("and it also matches the preview (%1h vs %2h)")
                  .arg(below.height()).arg(bottomPreview.height()));
        check(layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas"))).height()
                  < midCanvas.height(),
              QStringLiteral("the canvas gave the bottom half away"));

        // Drop on a group's tab strip: a tab at the index under the pointer.
        const QString toolsGroup = layout.groupIdForPanel(QStringLiteral("tools"));
        const QRect tools = layout.groupRect(toolsGroup);
        layout.setTabGeometry(QStringLiteral("tools"), tools.x() + 4, 120);
        layout.beginDrag(QStringLiteral("animation"), tools.x() + 60, tools.top() + 8);
        check(layout.dropKind() == int(gui::DockLayout::DropKind::Tab),
              QStringLiteral("the tab strip is a tab target"));
        check(layout.dropGroupId() == toolsGroup, QStringLiteral("and names the group under it"));
        layout.cancelDrag();
        check(!layout.dragActive(), QStringLiteral("cancelDrag ends the gesture with no move"));
    }
}

TEST_CASE("outside drop floats", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();
        const QRect animationBefore =
            layout.groupRect(layout.groupIdForPanel(QStringLiteral("animation")));

        layout.beginDrag(QStringLiteral("animation"), 400, 400);
        layout.updateDrag(-40, 400);
        check(layout.dropKind() == int(gui::DockLayout::DropKind::Outside),
              QStringLiteral("leaving the host is the Float target"));
        check(layout.endDrag(-40, 400), QStringLiteral("releasing outside floats the panel"));
        check(layout.panel(QStringLiteral("animation"))->isFloating(),
              QStringLiteral("the panel is floating"));
        check(layout.groupIdForPanel(QStringLiteral("animation")).isEmpty(),
              QStringLiteral("and no longer belongs to a group"));
        check(!layout.groupTabs(layout.groupIdForPanel(QStringLiteral("canvas")))
                    .contains(QStringLiteral("animation")),
              QStringLiteral("the canvas group is untouched"));
        check(layout.panelArea(QStringLiteral("animation")) == gui::DockArea::Bottom,
              QStringLiteral("a floating panel remembers the side it came from"));

        layout.setFloatGeometry(QStringLiteral("animation"), QRect(40, 60, 300, 340));
        layout.dockPanel(QStringLiteral("animation"));
        check(!layout.panel(QStringLiteral("animation"))->isFloating(),
              QStringLiteral("docking back clears the floating state"));
        check(layout.panelArea(QStringLiteral("animation")) == gui::DockArea::Bottom,
              QStringLiteral("and returns it to the bottom"));
        check(layout.panel(QStringLiteral("animation"))->isVisible(),
              QStringLiteral("as a normal tab again"));
        const QRect animationAfter =
            layout.groupRect(layout.groupIdForPanel(QStringLiteral("animation")));
        check(qAbs(animationAfter.height() - animationBefore.height()) <= 2
                  && qAbs(animationAfter.width() - animationBefore.width()) <= 2,
              QStringLiteral("back at its docked size (%1x%2 vs %3x%4)")
                  .arg(animationAfter.width()).arg(animationAfter.height())
                  .arg(animationBefore.width()).arg(animationBefore.height()));
    }
}

TEST_CASE("slot toggles", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();

        check(layout.areaChecked(gui::DockArea::Right),
              QStringLiteral("the right slot is lit while it holds panels"));
        layout.toggleArea(int(gui::DockArea::Right));
        check(!layout.areaChecked(gui::DockArea::Right),
              QStringLiteral("the right slot's toggle hides its panels"));
        check(layout.areaAvailable(gui::DockArea::Right),
              QStringLiteral("but the slot still exists"));
        check(!layout.panel(QStringLiteral("properties"))->isVisible()
                  && !layout.panel(QStringLiteral("exports"))->isVisible()
                  && !layout.panel(QStringLiteral("assets"))->isVisible(),
              QStringLiteral("every panel in it is hidden"));
        check(layout.groupRect(layout.groupIdForPanel(QStringLiteral("canvas"))).right()
                  == layout.viewport().width() - 1,
              QStringLiteral("the space goes back to the canvas"));
        layout.toggleArea(int(gui::DockArea::Right));
        check(layout.areaChecked(gui::DockArea::Right),
              QStringLiteral("toggling again brings the slot back"));
        check(layout.panel(QStringLiteral("properties"))->isVisible()
                  && layout.panel(QStringLiteral("exports"))->isVisible()
                  && layout.panel(QStringLiteral("assets"))->isVisible(),
              QStringLiteral("with all of its panels"));
        check(groupKey(layout, QStringLiteral("properties")) == QStringLiteral("properties,exports,assets"),
              QStringLiteral("and their tab order"));

        layout.closePanel(QStringLiteral("exports"));
        layout.toggleArea(int(gui::DockArea::Right));
        layout.toggleArea(int(gui::DockArea::Right));
        check(layout.panel(QStringLiteral("exports"))->isVisible(),
              QStringLiteral("a slot toggle also reopens a panel closed individually"));
    }
}

TEST_CASE("a background tab becomes active instead of closing", "[dock_layout]") {
    gui::DockLayout layout;
    registerAll(layout);
    layout.setViewport(QSize(1400, 900));
    layout.buildDefaultLayout();

    check(layout.activePanel(layout.groupIdForPanel(QStringLiteral("properties")))
              == QStringLiteral("properties"),
          QStringLiteral("Properties is the right group's active tab"));
    layout.togglePanel(QStringLiteral("assets"));
    check(layout.groupTabs(layout.groupIdForPanel(QStringLiteral("properties")))
              .contains(QStringLiteral("assets")),
          QStringLiteral("toggling a background tab keeps it in the group"));
    check(layout.activePanel(layout.groupIdForPanel(QStringLiteral("assets")))
              == QStringLiteral("assets"),
          QStringLiteral("toggling a background tab activates it"));
    layout.togglePanel(QStringLiteral("assets"));
    check(!layout.groupTabs(layout.groupIdForPanel(QStringLiteral("properties")))
               .contains(QStringLiteral("assets")),
          QStringLiteral("toggling the active tab again closes it"));
    layout.togglePanel(QStringLiteral("assets"));
    check(groupKey(layout, QStringLiteral("properties"))
              == QStringLiteral("properties,exports,assets"),
          QStringLiteral("reopening the tab restores its original position in the strip"));
}

TEST_CASE("version 1 default layout migrates to the tools-above-animation default", "[dock_layout]") {
    gui::DockLayout layout;
    registerAll(layout);
    layout.setViewport(QSize(1400, 900));

    const QJsonObject oldTools = {
        {QStringLiteral("kind"), QStringLiteral("group")},
        {QStringLiteral("tabs"), QJsonArray{QStringLiteral("tools")}},
        {QStringLiteral("active"), QStringLiteral("tools")}};
    const QJsonObject oldCanvas = {
        {QStringLiteral("kind"), QStringLiteral("group")},
        {QStringLiteral("tabs"), QJsonArray{QStringLiteral("canvas")}},
        {QStringLiteral("active"), QStringLiteral("canvas")}};
    const QJsonObject oldAnimation = {
        {QStringLiteral("kind"), QStringLiteral("group")},
        {QStringLiteral("tabs"), QJsonArray{QStringLiteral("animation")}},
        {QStringLiteral("active"), QStringLiteral("animation")}};
    const QJsonObject oldMiddle = {
        {QStringLiteral("kind"), QStringLiteral("split")},
        {QStringLiteral("orientation"), QStringLiteral("vertical")},
        {QStringLiteral("sizes"), QJsonArray{572, 328}},
        {QStringLiteral("children"), QJsonArray{oldCanvas, oldAnimation}}};
    const QJsonObject oldRight = {
        {QStringLiteral("kind"), QStringLiteral("group")},
        {QStringLiteral("tabs"), QJsonArray{QStringLiteral("properties"), QStringLiteral("exports"),
                                             QStringLiteral("assets")}},
        {QStringLiteral("active"), QStringLiteral("properties")}};
    const QJsonObject oldRoot = {
        {QStringLiteral("kind"), QStringLiteral("split")},
        {QStringLiteral("orientation"), QStringLiteral("horizontal")},
        {QStringLiteral("sizes"), QJsonArray{236, 884, 320}},
        {QStringLiteral("children"), QJsonArray{oldTools, oldMiddle, oldRight}}};
    const QJsonObject state = {
        {QStringLiteral("version"), 1},
        {QStringLiteral("tree"), oldRoot},
        {QStringLiteral("floating"), QJsonArray()},
        {QStringLiteral("closed"), QJsonArray()}};
    QString error;
    check(layout.restoreState(state, &error),
          QStringLiteral("the old default state restores (%1)").arg(error));
    const QRect tools = layout.groupRect(layout.groupIdForPanel(QStringLiteral("tools")));
    const QRect animation = layout.groupRect(layout.groupIdForPanel(QStringLiteral("animation")));
    check(tools.bottom() + 1 == animation.top(),
          QStringLiteral("the old full-height Tools column is migrated away"));
    check(animation.left() == 0, QStringLiteral("Animation spans the left+centre width"));
}

TEST_CASE("persistence", "[dock_layout]") {
    {
        gui::DockLayout first;
        registerAll(first);
        first.setViewport(QSize(1400, 900));
        first.buildDefaultLayout();
        first.activate(QStringLiteral("exports"));
        first.splitPanel(QStringLiteral("tools"), first.groupIdForPanel(QStringLiteral("canvas")),
                         int(gui::DockArea::Right));
        first.closePanel(QStringLiteral("animation"));
        first.floatPanel(QStringLiteral("exports"));
        first.setFloatGeometry(QStringLiteral("exports"), QRect(100, 120, 320, 400));
        first.closePanel(QStringLiteral("animation"));

        const QJsonObject state = first.saveState();
        check(state.value(QStringLiteral("version")).toInt() == 2,
              QStringLiteral("saveState names its format version"));
        check(!state.value(QStringLiteral("floating")).toArray().isEmpty(),
              QStringLiteral("and records the floating panel"));
        check(!state.value(QStringLiteral("closed")).toArray().isEmpty(),
              QStringLiteral("and the closed one"));

        gui::DockLayout second;
        registerAll(second);
        second.setViewport(QSize(1400, 900));
        second.buildDefaultLayout();
        QString error;
        check(second.restoreState(state, &error),
              QStringLiteral("the state restores (%1)").arg(error));

        check(second.panel(QStringLiteral("exports"))->isFloating(),
              QStringLiteral("the floating panel comes back floating"));
        check(second.panel(QStringLiteral("exports"))->floatGeometry()
                  == QRect(100, 120, 320, 400),
              QStringLiteral("with its geometry"));
        check(!second.panel(QStringLiteral("animation"))->isVisible(),
              QStringLiteral("the closed panel comes back closed"));
        check(second.panelArea(QStringLiteral("tools")) == gui::DockArea::Right,
              QStringLiteral("the split survives the round trip"));
        check(second.groupTabs(second.groupIdForPanel(QStringLiteral("canvas")))
                  == QStringList{QStringLiteral("canvas")},
              QStringLiteral("and the canvas is still alone"));

        QJsonObject broken = state;
        broken.insert(QStringLiteral("version"), 99);
        check(!second.restoreState(broken, &error),
              QStringLiteral("an unknown version is refused"));
        check(!error.isEmpty(), QStringLiteral("with an explanation"));

    }
}

TEST_CASE("version 0 bridge", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();

        QJsonObject areas;
        areas.insert(QStringLiteral("left"), QJsonArray{QStringLiteral("tools")});
        areas.insert(QStringLiteral("right"),
                     QJsonArray{QStringLiteral("properties"), QStringLiteral("exports")});
        areas.insert(QStringLiteral("bottom"), QJsonArray{QStringLiteral("animation")});
        QJsonObject legacy;
        legacy.insert(QStringLiteral("areas"), areas);
        QString error;
        check(layout.restoreLegacyState(legacy, &error),
              QStringLiteral("an area-based (version 0) layout migrates (%1)").arg(error));
        check(layout.panelArea(QStringLiteral("tools")) == gui::DockArea::Left,
              QStringLiteral("the migrated Tools land on the left"));
        check(groupKey(layout, QStringLiteral("properties")) == QStringLiteral("properties,exports"),
              QStringLiteral("and both right panels share one tab group (got '%1', exports in group '%2')")
                  .arg(groupKey(layout, QStringLiteral("properties")))
                  .arg(layout.groupIdForPanel(QStringLiteral("exports"))));
        check(layout.panelArea(QStringLiteral("animation")) == gui::DockArea::Bottom,
              QStringLiteral("the migrated Animation lands at the bottom"));
    }
}

TEST_CASE("small window", "[dock_layout]") {
    {
        gui::DockLayout layout;
        registerAll(layout);
        layout.setViewport(QSize(1400, 900));
        layout.buildDefaultLayout();
        layout.setViewport(QSize(360, 260));
        for (const QVariant& value : layout.groups()) {
            auto* group = qobject_cast<gui::DockGroupItem*>(value.value<QObject*>());
            check(group && group->width() >= 0 && group->height() >= 0,
                  QStringLiteral("a tiny host never produces a negative rectangle"));
            check(group && group->x() >= 0 && group->y() >= 0,
                  QStringLiteral("and keeps every pane inside the host origin"));
        }
        check(layout.panel(QStringLiteral("canvas"))->isVisible(),
              QStringLiteral("the canvas survives a tiny window"));
        check(layout.sashCount() >= 1, QStringLiteral("the seams still exist to grow it back"));
    }
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
