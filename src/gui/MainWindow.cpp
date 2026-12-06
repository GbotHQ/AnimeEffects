#include <QApplication>
#include <QColor>
#include <QClipboard>
#include <QGuiApplication>
#include <QRegularExpression>
#include "GeneralSettingDialog.h"
#include "util/IProgressReporter.h"
#include "gl/Global.h"
#include "gui/MainWindow.h"

#include "gui/CommandCatalogue.h"
#include "gui/CommandLogView.h"
#include "gui/ExportDialog.h"
#include "gui/ExportsWidget.h"
#include "gui/HeaderBar.h"
#include "gui/export/ExportHistoryModel.h"
#include "gui/export/ExportQueue.h"
#include "gui/qml/DockSlotsModel.h"
#include "gui/qml/MenuCommand.h"
#include "gui/qml/ViewSettingsModel.h"
#include "gui/DockArea.h"
#include "gui/DockHost.h"
#include "gui/NewProjectDialog.h"
#include "gui/ProjectHook.h"
#include "gui/menu/menu_ProgressReporter.h"
#include "util/NetworkUtil.h"
#include <QTimer>
#include <set>
#include <utility>
#include "media/FFmpegHelpers.h"
#include <QComboBox>
#include <QStatusBar>
// This thing is held by duct tape and OOP hell I swear...

namespace {

// A Shift binding is SPELLED on the unshifted key ("Shift + ]" is a binding on
// BracketRight), while Qt DELIVERS the shifted symbol (BraceRight + Shift). Without
// this mapping every Shift+punctuation binding silently never fires - measured:
// Shift+] did nothing while ] worked, because the matcher compares the key exactly.
int unshiftedKeyForShift(int aKey) {
    switch (aKey) {
    case Qt::Key_BraceLeft: return Qt::Key_BracketLeft;
    case Qt::Key_BraceRight: return Qt::Key_BracketRight;
    case Qt::Key_Exclam: return Qt::Key_1;
    case Qt::Key_At: return Qt::Key_2;
    case Qt::Key_NumberSign: return Qt::Key_3;
    case Qt::Key_Dollar: return Qt::Key_4;
    case Qt::Key_Percent: return Qt::Key_5;
    case Qt::Key_AsciiCircum: return Qt::Key_6;
    case Qt::Key_Ampersand: return Qt::Key_7;
    case Qt::Key_Asterisk: return Qt::Key_8;
    case Qt::Key_ParenLeft: return Qt::Key_9;
    case Qt::Key_ParenRight: return Qt::Key_0;
    case Qt::Key_Underscore: return Qt::Key_Minus;
    case Qt::Key_Plus: return Qt::Key_Equal;
    case Qt::Key_Colon: return Qt::Key_Semicolon;
    case Qt::Key_QuoteDbl: return Qt::Key_Apostrophe;
    case Qt::Key_Less: return Qt::Key_Comma;
    case Qt::Key_Greater: return Qt::Key_Period;
    case Qt::Key_Question: return Qt::Key_Slash;
    case Qt::Key_AsciiTilde: return Qt::Key_QuoteLeft;
    case Qt::Key_Bar: return Qt::Key_Backslash;
    default: return aKey;
    }
}

// The event as a binding, with Shift's symbol folded back onto its key.
ctrl::KeyBinding eventBinding(const QKeyEvent& aEvent) {
    const int key = (aEvent.modifiers() & Qt::ShiftModifier) ? unshiftedKeyForShift(aEvent.key()) : aEvent.key();
    return ctrl::KeyBinding(key, aEvent.modifiers());
}

class EventSuspender {
    QWriteLocker mRenderingLocker;

public:
    EventSuspender(gui::MainDisplayWidget& aMainDisplay, gui::TargetWidget& aTarget, bool aStopPlayback = true):
        mRenderingLocker(&aMainDisplay.renderingLock()) {
        // Manual saves stop playback so the serialized state is stable. The
        // autosave path keeps playback running: the frame timer is starved
        // for the duration of the save anyway (single UI thread), and
        // stopping would leave the animation paused until the user re-presses
        // play — a surprise on every autosave tick.
        if (aStopPlayback) {
            aTarget.stop();
        }
    }
};

// The dim behind the modal export window. The export is a QDialog (a separate
// native window), so the main window behind it is neither dimmed nor de-emphasized
// by the OS; this child widget paints one translucent wash over the whole window
// while the dialog is up. Mouse-transparent: the dialog is modal and owns input.
class ModalScrim : public QWidget {
public:
    explicit ModalScrim(QWidget* aParent) : QWidget(aParent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        // 150/255: the window behind the card drops to ~40% of its brightness.
        // The old 130 left the docks and the canvas legible enough to compete
        // with the export card for attention; this is a wash, not a frosted
        // glass (Qt has no portable backdrop blur).
        painter.fillRect(rect(), QColor(0, 0, 0, 150));
    }
};

} // namespace

namespace gui {

MainWindow::MainWindow(ctrl::System& aSystem, GUIResources& aResources, LocaleParam  aLocaleParam):
    QMainWindow(nullptr),
    autosaveTimer(nullptr),
    mSystem(aSystem),
    mGUIResources(aResources),
    mViaPoint(this),
    mMainMenuBar(),
    mMainDisplay(),
    mProjectTabBar(),
    mTarget(),
    mProperty(),
    mTool(),
    mResourceDialog(),
    mCurrent(),
    mLocaleParam(std::move(aLocaleParam)) {
    // The export queue and the record of what was written. Both outlive any one
    // export window: the queue is what makes "one export at a time" true across
    // every entry point, and the history is what the Exports panel lists.
    mExportQueue = new ExportQueue(this);
    mExportHistory = new ExportHistoryModel(this);
    // Every finished item is a record, whichever window queued it: the dialog's
    // own Export and its "Add to queue" both go through the same queue, and the
    // Exports panel is the application's list of what was written.
    mExportQueue->setResultHook([this](const ExportQueue::Item& aItem) {
        mExportHistory->addResult(aItem.result, aItem.spec, aItem.destinationLabel);
    });

    // setup default opengl format
    {
        QSurfaceFormat format;
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setSamples(4);
        QSurfaceFormat::setDefaultFormat(format);
    }

    // setup UI
    {
        this->setObjectName(QStringLiteral("MainWindow"));
        this->setWindowIcon(QIcon("../src/AnimeEffects.ico"));
        this->setMouseTracking(true);
        this->setFocusPolicy(Qt::NoFocus);
    }

    // initialize via point
    {
        mViaPoint.setMainViewSetting(mMainViewSetting);

        mMouseSetting.load();
        mViaPoint.setMouseSetting(mMouseSetting);
    }

    // key binding
    {
        mKeyCommandMap.reset(new KeyCommandMap(*this));

        QSettings settings(
            QSettings::IniFormat,
            QSettings::UserScope,
            QApplication::organizationName(),
            QApplication::applicationName()
        );
        settings.beginGroup("keybindings");
        mKeyCommandMap->readFrom(settings);
        settings.endGroup();

        mViaPoint.setKeyCommandMap(mKeyCommandMap.data());

        // The command catalogue (step A1 of the move to command-core): the same table in
        // the library's shape, with the kebab ids and the rename the stored bindings need.
        // It does not dispatch - KeyCommandInvoker still owns delivery - so this is the
        // migration's shadow: the library re-checks a key table this application has
        // never had a gate for (a default that names no key, two commands on one chord)
        // and anything it finds is logged once here. Nothing is user-visible.
        mCommandCatalogue.reset(new CommandCatalogue);
        mCommandCatalogue->setRows(mKeyCommandMap->rows());
        const QStringList problems = mCommandCatalogue->unnamedRows()
            + mCommandCatalogue->unrepresentableDefaults() + mCommandCatalogue->validationLines();
        for (const QString& problem : problems)
            qWarning().noquote() << "command catalogue:" << problem;

        mKeyCommandInvoker.reset(new KeyCommandInvoker(*mKeyCommandMap));
        mViaPoint.setKeyCommandInvoker(mKeyCommandInvoker.data());
    }

    // The menu bar's command registry. The header scene is created AFTER the docks
    // and their Panels commands, because its Actions bind to a complete registry on
    // load; MainMenuBar itself owns no widget.
    {
        mMainMenuBar = new MainMenuBar(*this, mViaPoint, mGUIResources, this);
        mViaPoint.setMainMenuBar(mMainMenuBar);
    }
    // initialize timer
    {
        timeElapsed.start();
        lastPress = 0;
        lastRelease = 0;
    }

    // create main display
    {
#if defined(Q_OS_WIN)
        constexpr float fontScale = 1.5f;
#else
        const float fontScale = 1.3f;
#endif
        auto font = this->font();
        if (font.pixelSize() > 0)
            font.setPixelSize(font.pixelSize() * static_cast<int>(fontScale));
        else
            font.setPointSizeF(font.pointSizeF() * fontScale);
        mMainDisplayStyle.reset(new MainDisplayStyle(font, mGUIResources));
        mMainDisplay = new MainDisplayWidget(mViaPoint, this);
        // The drawable surface is a target a screen reader and the GUI probes can
        // name: it has no text of its own, and "the canvas" is what a user calls it.
        mMainDisplay->setAccessibleName(MainDisplayWidget::tr("Canvas"));
        this->applyViewportBackground();

        mProjectTabBar = new ProjectTabBar(mMainDisplay, mGUIResources);
        mMainDisplay->setProjectTabBar(mProjectTabBar);
        mProjectTabBar->onCurrentChanged.connect(this, &MainWindow::onProjectTabChanged);
        mProjectTabBar->onSaveTab.connect(this, &MainWindow::onTabSaveRequested);
        mProjectTabBar->onSaveTabAs.connect(this, &MainWindow::onTabSaveAsRequested);
        mProjectTabBar->onCloseTab.connect(this, &MainWindow::onTabCloseRequested);
        mProjectTabBar->onCloseOtherTabs.connect(this, &MainWindow::onTabCloseOthersRequested);
        mProjectTabBar->onCloseAllTabs.connect(this, &MainWindow::onTabCloseAllRequested);
        mProjectTabBar->onCopyPath.connect(this, &MainWindow::onTabCopyPathRequested);
    }

    // The dock area. One QML layout (qml/DockHost.qml over gui::DockLayout) sits
    // above the native panel surfaces; the canvas is a fixed leaf in the same
    // tree, so the layout can split the panels around it without a central
    // widget special case. See docs/design/ui/docking.md.
    {
        mDockHost = new DockHost(mLocaleParam, this);
        this->setCentralWidget(mDockHost);

        const auto panelSpec = [](const QString& aId, const QString& aTitle, DockArea aArea,
                                  bool aFixed, bool aClosable) {
            DockPanelSpec spec;
            spec.id = aId;
            spec.title = aTitle;
            spec.homeArea = aArea;
            spec.fixed = aFixed;
            spec.closable = aClosable;
            return spec;
        };

        // The canvas: a leaf with no chrome, never closed, never tabbed.
        mDockHost->registerPanel(
            panelSpec(QStringLiteral("canvas"), tr("Canvas"), DockArea::None, true, false),
            mMainDisplay);

        // Tools. 340 is the panel's design height, not a dock minimum.
        mTool = new ToolWidget(mViaPoint, *mKeyCommandMap, mLocaleParam, QSize(236, 340),
                               mDockHost);
        mDockHost->registerPanel(
            panelSpec(QStringLiteral("tools"), tr("Tools"), DockArea::Left, false, true), mTool);

        // Properties, with the command log in its panel-internal vertical split.
        // That split is the panel's own layout, not docking, so it stays a
        // ThinSplitter exactly as it was inside the QDockWidget.
        {
            auto* splitter = new gui::ThinSplitter(Qt::Vertical, mDockHost);
            splitter->setObjectName("propertysplitter");
            mPropertyPane = splitter;

            mProperty = new PropertyWidget(mViaPoint, splitter, &mGUIResources, mLocaleParam);
            splitter->addWidget(mProperty);

            // The command log: one text document, so a selection can cross entries
            // (see CommandLogView for why a delegate list would lose that). It owns
            // the cap, the read-only flags and the object/accessibility names; the
            // splitter owns the widget, ViaPoint is what everyone reports through.
            auto* commandLog = new CommandLogView(splitter);
            mViaPoint.setLogView(commandLog);
            splitter->addWidget(commandLog);
            splitter->setCollapsible(0, false);
            splitter->setCollapsible(1, false);

            QList<int> list;
            list.append(9000);
            list.append(1000);
            splitter->setSizes(list);

            mDockHost->registerPanel(
                panelSpec(QStringLiteral("properties"), tr("Properties"), DockArea::Right, false,
                          true),
                splitter);
        }

        // Exports: the record of what was written, and the way to repeat an
        // export from it. Tabbed with Properties on the right by default.
        mExportsWidget = new ExportsWidget(*mExportHistory, *mExportQueue, mLocaleParam, mDockHost);
        mDockHost->registerPanel(
            panelSpec(QStringLiteral("exports"), tr("Exports"), DockArea::Right, false, true),
            mExportsWidget);
        connect(mExportsWidget, &ExportsWidget::exportAgainRequested, this,
                [this](const QString& aDestinationId) {
                    // A history row knows its DESTINATION, not the whole spec a
                    // quick repeat would need. Open on settings with that
                    // destination and the remembered spec on screen, so the
                    // repeat is seen before it runs; the menu's "Export again"
                    // stays the one-click flow for the export just made.
                    openExportDialog(false, false, aDestinationId);
                });

        // Animation, the one panel still made of Widgets (the Canvas Painter
        // timeline and the ImGui graph). It keeps its whole surface and is
        // documented in the parity table as the explicit temporary host.
        // 296 rather than the 256 this dock used before the header bar: the bar
        // is 40px of fixed height above the surface, and the design's own budget
        // is that the DOCK gains that height (the ruler, the lanes and the tree
        // keep theirs) rather than the timeline losing it.
        mTarget = new TargetWidget(mViaPoint, mGUIResources, mLocaleParam, mDockHost,
                                   QSize(256, 296));
        mDockHost->registerPanel(
            panelSpec(QStringLiteral("animation"), tr("Animation"), DockArea::Bottom, false, true),
            mTarget);

        mDockHost->buildDefaultLayout();
        connect(mDockHost, &DockHost::panelVisibilityChanged, this,
                &MainWindow::updateLayoutButtons);
    }

    // create resource dialog
    {
        mResourceDialog = new ResourceDialog(mViaPoint, false, this);
        mViaPoint.setResourceDialog(mResourceDialog);
    }

    // panels are hidden from their own header menu, so the menu bar has to be
    // able to bring them back: one checkable command per panel. The command's
    // checked state is read back from the dock after every visibility change,
    // never assumed from the click. Exports has a row now too: it was the one
    // panel with no menu entry before the QML dock.
    {
        struct PanelCommand {
            const char* commandId;
            const char* panelId;
            const char* title;
        };
        static const PanelCommand kPanels[] = {
            {"panelTools", "tools", QT_TR_NOOP("Tools")},
            {"panelProperties", "properties", QT_TR_NOOP("Properties")},
            {"panelExports", "exports", QT_TR_NOOP("Exports")},
            {"panelAnimation", "animation", QT_TR_NOOP("Animation")},
        };
        for (const PanelCommand& panel : kPanels) {
            const QString panelId = QString::fromLatin1(panel.panelId);
            MenuCommand* command = mMainMenuBar->addCommand(
                QString::fromLatin1(panel.commandId), tr(panel.title), {}, true);
            connect(command, &MenuCommand::triggered, this, [this, panelId]() {
                if (mDockHost)
                    mDockHost->togglePanel(panelId);
                updateLayoutButtons();
            });
            mPanelToggles.push_back({panelId, command});
        }
    }

    // THE PANELS' OPENING SIZES are DockLayout's now: the default tree carries
    // the design sizes (236 / 320 / 296) as its preferred pixels, and the pane
    // containing the canvas absorbs every resize. A pane's floor is its
    // DockMetrics minimum (200 wide, 160 tall + the 32px strip), applied by the
    // layout rather than by a QDockWidget range.

    // The header itself: one Qt Quick scene for the menu bar, the view settings and
    // the slot toggles. It is created here, after the Panels commands, so the QML
    // Actions bind to a complete command registry the first time they evaluate.
    {
        mHeaderBar = new HeaderBar(*mMainMenuBar, mViaPoint, *mKeyCommandMap, mLocaleParam, this);
        this->setMenuWidget(mHeaderBar);
        connect(mHeaderBar, &HeaderBar::dockSlotToggleRequested,
                this, &MainWindow::onDockSlotToggleRequested);
        connect(mHeaderBar, &HeaderBar::viewSettingChanged, this, [this]() {
            if (mMainDisplay)
                mMainDisplay->onViewSettingChanged(mViaPoint.mainViewSetting());
        });
    }

    // Layout toggles in the header, where VS Code keeps them - one per *slot*, not
    // one per panel. A slot is a place a panel can be (left side, right side, bottom),
    // it exists whether or not anything is in it, and its glyph is the slot's shape
    // and never changes: a button whose picture followed a panel around the window was
    // describing the panel, which the tab already does. A slot with nothing in it is
    // simply empty, and its button says so by being disabled.
    //
    // The buttons themselves are HeaderSlotButton instances in qml/HeaderBar.qml;
    // this window owns only the model's contents and the toggle. The labels stay here
    // because their context is the window's, where the docking code lives.
    {
        struct Slot {
            DockArea area;
            const char* glyph;
            const char* name;
        };
        static const Slot kSlots[] = {
            {DockArea::Left, "sidebar-left", QT_TR_NOOP("left side")},
            {DockArea::Right, "sidebar-right", QT_TR_NOOP("right side")},
            {DockArea::Bottom, "sidebar-bottom", QT_TR_NOOP("bottom")},
        };

        QVector<DockSlotSpec> specs;
        for (const Slot& slot : kSlots) {
            // tr() the *fragment* from the QT_TR_NOOP above, so the whole tooltip is
            // in one language rather than English inside a translated sentence.
            const QString name = tr(slot.name);
            specs.push_back({int(slot.area), QString::fromLatin1(slot.glyph),
                             tr("Show or hide the %1").arg(name)});
            mLayoutSlots.push_back({int(slot.area), QString::fromLatin1(slot.glyph), name});
        }
        mHeaderBar->dockSlots()->setSlots(specs);
        updateLayoutButtons();
    }

    // create driver holder
    { mDriverHolder.reset(new DriverHolder(mViaPoint)); }

    // connection
    /// @note Maybe a sequence of connections is meaningful.
    {
        DriverHolder& driver = *mDriverHolder;
        MainDisplayWidget& disp = *mMainDisplay;
        PropertyWidget& prop = *mProperty;
        ToolWidget& tool = *mTool;
        ObjectTreeWidget& objTree = mTarget->objectTreeWidget();
        TimeLineWidget& timeLine = mTarget->timeLineWidget();
        MainMenuBar& menu = *mMainMenuBar;
        ViaPoint& via = mViaPoint;

        driver.onVisualUpdated.connect(&disp, &MainDisplayWidget::onVisualUpdated);
        tool.onVisualUpdated.connect(&disp, &MainDisplayWidget::onVisualUpdated);
        prop.onVisualUpdated.connect(&disp, &MainDisplayWidget::onVisualUpdated);
        objTree.onVisibilityUpdated.connect(&disp, &MainDisplayWidget::onVisualUpdated);
        menu.onVisualUpdated.connect(&disp, &MainDisplayWidget::onVisualUpdated);
        via.onVisualUpdated.connect(&disp, &MainDisplayWidget::onVisualUpdated);

        tool.onToolChanged.connect(&disp, &MainDisplayWidget::onToolChanged);
        // THE CARD'S PAINT BUTTON IS ARMED, NOT ARMED AGAIN: with the Mask tool already painting
        // THIS LAYER's matte, pressing Paint would re-arm what is already armed, so the card
        // disables it. The host is the only place that knows the tool AND its mask target, and
        // the target can move without the tool moving (a filter card's Paint).
        const auto updateMaskPaintState = [this, &prop]() {
            auto* driver = mDriverHolder->driver();
            core::ObjectNode* node = driver ? driver->currentTarget() : nullptr;
            const bool active = mTool && mTool->maskToolActive();
            prop.setMaskPaintState(
                node, active && mTool->maskPaintingLayerMask(),
                active && !mTool->maskPaintingLayerMask(),
                mTool ? mTool->maskLane() : core::TimeKeyType_TERM,
                mTool ? mTool->maskChannel() : core::FilterMaskChannel_Amount
            );
        };
        tool.onToolChanged.connect([updateMaskPaintState](ctrl::ToolType) { updateMaskPaintState(); });
        tool.onMaskTargetChanged.connect(updateMaskPaintState);

        // the temporary eyedropper: the viewport recognises it (it owns the modifiers)
        // and the mask panel takes the value
        prop.onMaskPaintRequested.connect([this](core::TimeKeyType aLane, core::FilterMaskChannel aChannel) {
            if (mTool)
                mTool->beginMaskPaint(aLane, aChannel);
        });
        prop.onLayerMaskPaintRequested.connect([this]() {
            if (mTool)
                mTool->beginLayerMaskPaint();
        });
        // The Properties mesh-spacing field's transient wireframe preview. The
        // viewport owns the target; the field only says when it wants it.
        prop.onMeshPreviewRequested.connect(
            [&disp](core::ObjectNode* aNode, bool aActive) {
                disp.setMeshPreviewTarget(aActive ? aNode : nullptr);
            }
        );
        disp.onBrushDragAdjusted.connect([this](int aSizeSteps, int aHardnessSteps) {
            if (mTool)
                mTool->adjustBrush(aSizeSteps, aHardnessSteps);
        });
        // the drag's continuous form: the fraction of a notch is applied as a fraction
        disp.onBrushNudged.connect([this](double aSizeSteps, double aHardnessSteps) {
            if (mTool)
                mTool->nudgeBrush(aSizeSteps, aHardnessSteps);
        });
        // the viewport's adjustment HUD reads the tools dock's ONE brush model
        disp.setBrushSource([this]() -> const ctrl::BrushParam* {
            return mTool ? mTool->activeBrush() : nullptr;
        });
        disp.onMaskValueSampled.connect([this](float aValue) {
            if (mTool)
                mTool->setMaskValue(aValue);
        });
        // THE CANVAS PICK's selection write. The viewport answers "which layer is under
        // this pixel"; the tree still OWNS the selection, so the pick goes through its
        // own write (which expands a folded ancestor first). Ctrl toggles the node, the
        // rows' own multi-selection rule.
        disp.onNodePicked.connect([this](core::ObjectNode* aNode, bool aAdditive) {
            if (mTarget)
                mTarget->objectTreeWidget().selectPickedNode(aNode, aAdditive);
        });
        tool.onInvertMaskRequested.connect([this]() {
            if (mProperty)
                mProperty->invertMask();
        });
        tool.onFinalizeTool.connect(&disp, &MainDisplayWidget::onFinalizeTool);
        // The FFD tool's autoshow-mesh convenience writes the same view setting the
        // header's buttons write; both end at the viewport's one consumer. The
        // header's Show mesh button is a binding to ViewSettingsModel, so a direct
        // write from the tool also has to re-announce the setting or the button
        // would keep the old check state.
        tool.onViewSettingChanged.connect([this, &disp](const MainViewSetting& aSetting) {
            if (mHeaderBar)
                mHeaderBar->viewSettings()->refresh();
            disp.onViewSettingChanged(aSetting);
        });

        // The whole selection, not only its representative: the Bone editor
        // resolves the rig and scopes weight painting to it, and the FFD editor
        // deforms every selected layer. `selectionNodes()` is the document's
        // selection, so a collapsed folder does not change the scope; the
        // widget's signal carries the representative (null for a multi-selection),
        // so the set is read beside it.
        objTree.onSelectionChanged.connect([&driver, &objTree](core::ObjectNode* aRepresent) {
            driver.onSelectionChanged(aRepresent, objTree.selectionNodes());
        });
        // A tree rebuild prunes the selection and drops the Bone editor's mode
        // (its cached node pointers may no longer be valid). Re-announce the
        // surviving selection so a rename or a key edit does not silently widen
        // the paint scope back to the whole rig.
        objTree.onRowsUpdated.connect([this, &driver, &objTree]() {
            if (mDriverHolder->driver())
                driver.onSelectionChanged(
                    objTree.findSelectingRepresentNode(), objTree.selectionNodes()
                );
        });
        objTree.onSelectionChanged.connect(mProperty, &PropertyWidget::onSelectionChanged);
        objTree.onSelectionChanged.connect(&timeLine, &TimeLineWidget::onSelectionChanged);
        // AFTER DriverHolder: the tools model derives its mask chooser from the
        // driver's target, which the first connection above has just moved.
        objTree.onSelectionChanged.connect(mTool, &ToolWidget::onSelectionChanged);
        objTree.onSelectionChanged.connect([updateMaskPaintState](core::ObjectNode*) {
            updateMaskPaintState();
        });
        prop.onMaskTargetsChanged.connect(mTool, &ToolWidget::refreshMaskTargets);

        // The graph works on every selected layer, but the signal above only
        // carries a representative node (null when the selection is empty or
        // mixed), so collect the whole tree selection here.
        objTree.onSelectionChanged.connect([this](core::ObjectNode*) {
            if (auto* drv = mDriverHolder->driver())
                drv->setGraphTargets(mTarget->objectTreeWidget().selectedNodes());
        });

        // A driver that already exists when the connections are made never saw
        // the selection, so hand it the current one (possibly empty).
        if (auto* drv = mDriverHolder->driver())
            drv->setGraphTargets(mTarget->objectTreeWidget().selectedNodes());
        updateMaskPaintState();

        // The tree's rows ARE the lanes (gui/AnimationRow.h): one row list, one height rule.
        // TargetWidget already pushes them on every change; this covers the case where a
        // restructure happened while this connection was being rewired.
        objTree.onRowsUpdated.connect([&timeLine, &objTree]() { timeLine.setRows(objTree.rows()); });
        objTree.onScrollUpdated.connect(&timeLine, &TimeLineWidget::onScrollUpdated);
        timeLine.onVerticalScrollRequested.connect([&objTree](int aValue) { objTree.setScrollOffset(aValue); });

        // The animation graph panel is a SECOND VIEW of this timeline: it shows the
        // timeline's own visible frame window and writes the timeline's own live key
        // selection (see MainDisplayWidget::setTimeLineWidget and
        // syncGraphPanelSharedState). Handed over here, once, because the timeline
        // widget outlives every project while the graph editor does not - it lives in
        // the driver, which is created and destroyed per project, so
        // MainDisplayWidget::setDriver re-hands the new editor this same state.
        disp.setTimeLineWidget(&timeLine);

        timeLine.onFrameUpdated.connect(&driver, &DriverHolder::onFrameUpdated);
        timeLine.onFrameUpdated.connect(&prop, &PropertyWidget::onFrameUpdated);
        timeLine.onFrameUpdated.connect(mTool, &ToolWidget::onFrameUpdated);
        timeLine.onPlayBackStateChanged.connect(&prop, &PropertyWidget::onPlayBackStateChanged);

        menu.onProjectAttributeUpdated.connect(&disp, &MainDisplayWidget::onProjectAttributeUpdated);
        menu.onProjectAttributeUpdated.connect(&timeLine, &TimeLineWidget::onProjectAttributeUpdated);
        menu.onProjectAttributeUpdated.connect(&driver, &DriverHolder::onProjectAttributeUpdated);
        menu.onProjectAttributeUpdated.connect(this, &MainWindow::applyViewportBackground);
        menu.onTimeFormatChanged.connect(&timeLine, &TimeLineWidget::triggerOnTimeFormatChanged);

        mGUIResources.onThemeChanged.connect(this, &MainWindow::onThemeUpdated);

        mSystem.setAnimator(*mTarget);
    }

    this->setFocusPolicy(Qt::StrongFocus);

#if 0
    auto scUndo = new QShortcut(QKeySequence("Ctrl+Z"), this);
    auto scRedo = new QShortcut(QKeySequence("Ctrl+Shift+Z"), this);
    //scUndo->setContext(Qt::WidgetWithChildrenShortcut);
    //scRedo->setContext(Qt::WidgetWithChildrenShortcut);
    scUndo->setContext(Qt::ApplicationShortcut);
    scRedo->setContext(Qt::ApplicationShortcut);

    this->connect(scUndo, &QShortcut::activated, [=](){ this->onUndoTriggered(); });
    this->connect(scRedo, &QShortcut::activated, [=](){ this->onRedoTriggered(); });
#else
    {
        auto key = mKeyCommandMap->get("Undo");
        if (key)
            key->addListener([=]() { this->onUndoTriggered(); });
    }
    {
        auto key = mKeyCommandMap->get("Redo");
        if (key)
            key->addListener([=]() { this->onRedoTriggered(); });
    }
    {
        auto key = mKeyCommandMap->get("SaveProject");
        if (key)
            key->addListener([=]() { this->onSaveProjectTriggered(); });
    }
    {
        auto key = mKeyCommandMap->get("PlayPause");
        if (key)
            key->addListener([=]() { this->onPlayPauseTriggered(); });
    }
    {
        auto key = mKeyCommandMap->get("ToggleDocks");
        if (key)
            key->addListener([=]() { this->onDockToggle(); });
    }
    {
        auto key = mKeyCommandMap->get("ToggleRepeat");
        if (key)
            key->addListener([=]() { this->onLoopToggle(); });
    }
    {
        auto key = mKeyCommandMap->get("MoveRight");
        if (key)
            key->addListener([=]() { this->onDisplacementTriggered(1); });
    }
    {
        auto key = mKeyCommandMap->get("MoveLeft");
        if (key)
            key->addListener([=]() { this->onDisplacementTriggered(-1); });
    }
    {
        auto key = mKeyCommandMap->get("MoveToInit");
        if (key)
            key->addListener([=]() { this->onMovementTriggered("Init"); });
    }
    {
        auto key = mKeyCommandMap->get("MoveToLast");
        if (key)
            key->addListener([=]() { this->onMovementTriggered("Last"); });
    }
    {
        auto key = mKeyCommandMap->get("MoveFrameLeft");
        if(key)
            key->addListener([=]() {this->onMoveFrameTriggered(false);});
    }
    {
        auto key = mKeyCommandMap->get("MoveFrameRight");
        if(key)
            key->addListener([=]() {this->onMoveFrameTriggered(true);});
    }
#endif

    // autosave
    // The settings dialog applies autosave changes live through
    // onGeneralSettingsApplied; the timer is (re)configured centrally here.
    mViaPoint.onGeneralSettingsChanged.connect(this, &MainWindow::onGeneralSettingsApplied);
    updateAutosaveState();
}

MainWindow::~MainWindow() { closeAllProjects(); }

void MainWindow::onGeneralSettingsApplied() { updateAutosaveState(); }

void MainWindow::updateAutosaveState() {
    QSettings settings;
    // Missing key defaults ON, matching the GeneralSettingsDialog checkbox.
    const QVariant enabledVar = settings.value("generalsettings/projects/enableAutosave");
    const bool enabled = !enabledVar.isValid() || enabledVar.toBool();
    const QVariant delayVar = settings.value("generalsettings/projects/autosaveDelay");
    int delayMin = delayVar.isValid() ? delayVar.toInt() : 5;
    if (delayMin < 1) {
        delayMin = 1; // 0 would arm a continuously-firing timer
    }

    if (enabled) {
        if (!autosaveTimer) {
            autosaveTimer = new QTimer(this);
            connect(autosaveTimer, SIGNAL(timeout()), this, SLOT(autoSave()));
        }
        // start() arms a fresh countdown; on a running timer it restarts it.
        autosaveTimer->start(delayMin * 60000);
    } else if (autosaveTimer) {
        autosaveTimer->stop();
    }
}

void MainWindow::autoSave() {
    if (!autosaveTimer) {
        return;
    }

    QSettings settings;
    const QVariant enabledVar = settings.value("generalsettings/projects/enableAutosave");
    if (!enabledVar.isValid() || !enabledVar.toBool()) {
        autosaveTimer->stop();
        return;
    }

    const QVariant delayVar = settings.value("generalsettings/projects/autosaveDelay");
    int autoDelay = delayVar.isValid() ? delayVar.toInt() : 5;
    if (autoDelay < 1) {
        autoDelay = 1;
    }
    // Re-arm so the next autosave is a full interval after this one, not
    // relative to app launch or the last manual save.
    autosaveTimer->start(autoDelay * 60000);

    // Save every modified project — not just the active tab. Background tabs
    // otherwise never get autosaved, losing work on a crash.
    for (int i = 0; i < mSystem.projectCount(); ++i) {
        core::Project* project = mSystem.project(i);
        if (!project || !project->isModified()) {
            continue;
        }

        if (project->isNameless()) {
            // Never-saved projects get a recovery copy in the app cache. The
            // project stays unsaved (dirty flag and Save As prompt remain);
            // the log line names the file so it can be reopened after a crash.
            EventSuspender suspender(*mMainDisplay, *mTarget, false);
            QString recoveryPath;
            auto result = mSystem.saveRecoveryCopy(*project, recoveryPath);
            if (result) {
                mViaPoint.pushLog("Automatically saved unsaved project to: " + recoveryPath, ctrl::UILogType_Info);
            } else {
                mViaPoint.pushLog(
                    "Failed to automatically save unsaved project: " + result.message, ctrl::UILogType_Warn
                );
            }
        } else {
            const QString label = QFileInfo(project->fileName()).fileName();
            if (processProjectSaving(*project, false, true, false)) {
                mViaPoint.pushLog("Automatically saved project: " + label, ctrl::UILogType_Info);
            } else {
                mViaPoint.pushLog("Failed to automatically save project: " + label, ctrl::UILogType_Warn);
            }
        }
    }
}

void MainWindow::showWithSettings() {
#if defined(QT_NO_DEBUG) || 1
    QSettings settings;
    // The dock layout comes back BEFORE the window is shown, so the first frame
    // is the user's layout rather than the default with a visible jump. A state
    // this build cannot read is dropped and the default layout stays.
    if (mDockHost) {
        const QByteArray dockState = settings.value(QStringLiteral("dock/layout")).toByteArray();
        if (!dockState.isEmpty() && !mDockHost->restoreState(dockState))
            settings.remove(QStringLiteral("dock/layout"));
        updateLayoutButtons();
    }
    auto winSize = settings.value("mainwindow/size");
    auto isMax = settings.value("mainwindow/ismaximized");

    if (winSize.isValid()) {
        this->resize(winSize.toSize());
    } else {
        // No saved size: open at the dock's working size. A compositor with a
        // window manager immediately maximizes below; without one (a bare
        // Xvfb) this is the difference between a window and a sliver.
        this->resize(mDockHost ? mDockHost->sizeHint() : QSize(1280, 800));
    }

    if (!isMax.isValid() || isMax.toBool()) {
        this->showMaximized();
    } else {
        this->show();
    }
#else
    this->showMaximized();
#endif

    // Offer crash-recovery of unsaved projects from a previous session once
    // the window is up; the prompt needs a visible parent.
    QTimer::singleShot(0, this, [this]() { offerRecoveryCopies(); });
}

void MainWindow::saveCurrentSettings(int aResultCode) {
#if defined(QT_NO_DEBUG) || 1
    if (aResultCode == 0) {
        QSettings settings;
        settings.setValue("mainwindow/ismaximized", this->isMaximized());
        if (!this->isMaximized()) {
            settings.setValue("mainwindow/size", this->size());
        }
        if (mDockHost)
            settings.setValue(QStringLiteral("dock/layout"), mDockHost->saveState());
    }
#else
    (void)aResultCode;
#endif
}

void MainWindow::testNewProject(const QString& aFilePath) {
    resetProjectRefs(nullptr);

    menu::ProgressReporter progress(false, this);

    core::Project::Attribute attribute;
    auto result = mSystem.newProject(aFilePath, attribute, new ProjectHook(), progress, false);

    if (result) {
        resetProjectRefs(result.project);
        mProjectTabBar->pushProject(*result.project);

        mMainDisplay->resetCamera();
    }
}

void MainWindow::closeAllProjects() {
    mProjectTabBar->removeAllProject();
    resetProjectRefs(nullptr);
    mSystem.closeAllProjects();
}

void MainWindow::resetProjectRefs(core::Project* aProject) {
    mCurrent = aProject;

    // THE PROJECT SWITCH IS THREE PHASES, IN THIS ORDER:
    //
    //  1. identify the new document to the shared context, and detach every widget
    //     from the outgoing driver. DriverHolder::create destroys that driver
    //     immediately, and the tree publishes its selection while the views are
    //     being set below - a consumer still holding the old pointer there would read
    //     freed memory (the Tools mask chooser would derive its fields from the dead
    //     driver and the old project's frame; no crash was observed, and the tree
    //     selection it publishes is the one described here);
    //  2. rebuild the driver and put every project-scoped view on the new document;
    //  3. hand the new driver to its consumers. The tree's selection was published
    //     in phase 2, so DriverHolder has already passed it to the new driver and
    //     the Tools chooser can derive from the target on its first refresh.
    mViaPoint.setProject(aProject);
    mMainDisplay->setDriver(nullptr);
    mTool->setDriver(nullptr);
    mTarget->setDriver(nullptr);

    if (aProject) {
        mDriverHolder->create(*aProject, *mMainDisplayStyle);
    } else {
        mDriverHolder->destroy();
    }

    mMainMenuBar->setProject(aProject);
    mMainDisplay->setProject(aProject);
    mProperty->setProject(aProject);
    mResourceDialog->setProject(aProject);
    // THE TREE LAST AMONG THE VIEWS: setting it rebuilds the rows and publishes the
    // (cleared) selection, and every receiver must already be reading the new
    // document when that signal lands.
    mTarget->setProject(aProject);

    mMainDisplay->setDriver(mDriverHolder->driver());
    mTool->setDriver(mDriverHolder->driver());
    // The dock's Graph tab draws the SAME panel the viewport's overlay does, so it
    // needs the same editor: the driver owns ctrl::GraphEditor and is created and
    // destroyed with the project, so the docked page is handed it here, from this one
    // call site, rather than reading it off the viewport.
    mTarget->setDriver(mDriverHolder->driver());

    // The driver is created here (and later destroyed with the project), which
    // is the first moment the tree selection can be handed to the graph.
    if (auto* drv = mDriverHolder->driver())
        drv->setGraphTargets(mTarget->objectTreeWidget().selectedNodes());

    // The viewport background follows the project that is now in front (its override,
    // or the theme colour when it has none) - a switch must not leave the previous
    // project's colour on screen.
    this->applyViewportBackground();
}

void MainWindow::onProjectTabChanged(core::Project& aProject) { resetProjectRefs(&aProject); }

void MainWindow::applyViewportBackground() {
    mMainDisplay->setViewportBackground(effectiveViewportBackground());
}

QColor MainWindow::effectiveViewportBackground() const {
    return (mCurrent && mCurrent->attribute().hasViewportBackground())
               ? mCurrent->attribute().viewportBackground()
               : mGUIResources.viewportBackground();
}

void MainWindow::onThemeUpdated(theme::Theme& aTheme) {
    this->applyViewportBackground();

    const QString standard = aTheme.loadStylesheet("standard.ssa");
    if (!standard.isEmpty()) {
        QString fontOption;
        {
            auto hasFamily = !mLocaleParam.fontFamily.isEmpty();
            auto hasSize = !mLocaleParam.fontSize.isEmpty();
            fontOption = "QWidget {" + (hasFamily ? ("font-family: " + mLocaleParam.fontFamily + ";") : "") +
                (hasSize ? ("font-size: " + mLocaleParam.fontSize + ";") : "") + " }\n";
            // top-level section headers step up one point from the base
            // font (QSS cannot express a relative size, so derive it from
            // the locale's pt value; the rule lives here so it tracks the
            // base font across locale/settings changes)
            if (hasSize) {
                const QString size = mLocaleParam.fontSize.trimmed();
                if (size.endsWith("pt", Qt::CaseInsensitive)) {
                    bool ok = false;
                    const qreal pt = size.left(size.size() - 2).toDouble(&ok);
                    if (ok) {
                        fontOption += QString("QAbstractButton#propertyPanelHeader { font-size: %1pt; }\n")
                                          .arg(QString::number(pt + 1.0, 'f', 0));
                    }
                }
            }
        }

        this->setStyleSheet(fontOption + standard);
    }

    // The header scene re-reads the palette and reloads its tinted glyphs from the
    // generation in QmlTheme::iconUrl.
    if (mHeaderBar) mHeaderBar->refreshTheme();

    // The dock's own scene is the tab strips, seams and drag preview, and each
    // float window's title bar; none of them is one of the panel scenes below.
    if (mDockHost) mDockHost->refreshTheme();

    if (mPropertyPane) mPropertyPane->setStyleSheet(aTheme.loadStylesheet("propertywidget.ssa"));
    if (mProperty) mProperty->refreshTheme();
    // The log's colours are per-run formats, not QSS: a stylesheet change cannot
    // reach them, so the view re-inks its own document in place from the palette
    // GUIResources just activated (text and selection survive).
    if (auto* logView = mViaPoint.logView()) logView->refreshTheme();
    if (mTool) {
        mTool->setStyleSheet(aTheme.loadStylesheet("toolwidget.ssa"));
        // The dock's QML scene re-reads the palette and re-loads its tinted glyphs
        // (the icon URL carries the tint generation).
        mTool->refreshTheme();
    }
    // Two panels were never re-read on a theme switch: the Exports page (its
    // history rows kept the old ink until a rebuild) and the Animation dock's
    // object tree. Both own a refresh hook; this is the one call site.
    if (mExportsWidget) mExportsWidget->refreshTheme();
    if (mTarget) mTarget->objectTreeWidget().refreshTheme();

    if (!onStartup && !themeChangeWarned) {
        QMessageBox visualArtifactWarning;
        visualArtifactWarning.setWindowTitle(tr("Theme changed"));
        visualArtifactWarning.setText(
            tr("There may be visual artifacts after changing themes, we recommend you restart "
               "the application.")
        );
        visualArtifactWarning.setDefaultButton(QMessageBox::Ok);
        visualArtifactWarning.exec();
        themeChangeWarned = true;
    }
    else{
        onStartup = false;
    }
}

#if 0

void MainWindow::keyPressEvent(QKeyEvent* aEvent)
{
    //qDebug() << "mainwindow: input key =" << aEvent->key() << "text =" << aEvent->text();
    bool shouldUpdate = false;

    if (mSystem.project())
    {        
        if(aEvent->key() == Qt::Key_Z)
        {
            if (aEvent->modifiers().testFlag(Qt::ControlModifier))
            {
                if (aEvent->modifiers().testFlag(Qt::ShiftModifier))
                {
                    mSystem.project()->commandStack().redo();
                    shouldUpdate = true;
                    qDebug() << "redo";
                }
                else
                {
                    mSystem.project()->commandStack().undo();
                    shouldUpdate = true;
                    qDebug() << "undo";
                }
            }
        }
    }

    if (shouldUpdate)
    {
        mMainDisplay->updateRender();
    }
    /*
    else
    {
        mMainDisplay->throwKeyPress(aEvent);
    }
    */
}
#endif

QList<QString> disallowedRepeats = {"MoveCanvas", "RotateCanvas", "SaveProject"};

void MainWindow::keyPressEvent(QKeyEvent* aEvent) {
    // qDebug() << "input key =" << aEvent->key() << "text =" << aEvent->text();
    if (aEvent->isAutoRepeat()) {
        for (auto command : mKeyCommandMap->commands()) {
            if (disallowedRepeats.contains(command->key)) {
                const ctrl::KeyBinding keyBind = eventBinding(*aEvent);
                if (command->binding.matchesExactlyWith(keyBind)) {
                    return;
                }
            }
        }
        // Default delay of 125ms
        QSettings settings;
        auto delay = settings.value("generalsettings/keybindings/keyDelay");
        qint64 delayInMs = delay.isValid() ? delay.toInt() : 125;
        if (lastPress + delayInMs < timeElapsed.elapsed()) {
            lastPress = timeElapsed.elapsed();
            mKeyCommandInvoker->onKeyPressed(aEvent);
            QMainWindow::keyPressEvent(aEvent);
        } else {
            // qDebug() << "Time elapsed is :" << (lastPress+500)-timeElapsed.elapsed();
            return;
        }
    } else {
        mKeyCommandInvoker->onKeyPressed(aEvent);
        QMainWindow::keyPressEvent(aEvent);
    }
}

void MainWindow::keyReleaseEvent(QKeyEvent* aEvent) {
    // qDebug() << "release key =" << aEvent->key() << "text =" << aEvent->text();
    if (aEvent->isAutoRepeat()) {
        for (auto command : mKeyCommandMap->commands()) {
            if (disallowedRepeats.contains(command->key)) {
                const ctrl::KeyBinding keyBind = eventBinding(*aEvent);
                if (command->binding.matchesExactlyWith(keyBind)) {
                    return;
                }
            }
        }
        // Default delay of 125ms
        QSettings settings;
        auto delay = settings.value("generalsettings/keybindings/keyDelay");
        qint64 delayInMs = delay.isValid() ? delay.toInt() : 125;
        if (lastRelease + delayInMs < timeElapsed.elapsed()) {
            lastRelease = timeElapsed.elapsed();
            mKeyCommandInvoker->onKeyReleased(aEvent);
            QMainWindow::keyPressEvent(aEvent);
        } else {
            // qDebug() << "time elapsed is :" << (lastPress+500)-timeElapsed.elapsed();
            return;
        }
    } else {
        mKeyCommandInvoker->onKeyReleased(aEvent);
        QMainWindow::keyReleaseEvent(aEvent);
    }
}

void MainWindow::closeEvent(QCloseEvent* aEvent) {
    QVector<core::Project*> projects;
    for (int i = 0; i < mSystem.projectCount(); ++i) {
        auto* project = mSystem.project(i);
        if (project) {
            projects.push_back(project);
        }
    }
    if (!closeProjects(projects)) {
        aEvent->ignore();
        return;
    }
    aEvent->accept();
}

bool MainWindow::closeProjects(const QVector<core::Project*>& aProjects) {
    bool anyModified = false;
    for (auto* project : aProjects) {
        if (project && project->isModified()) {
            anyModified = true;
            break;
        }
    }

    if (anyModified) {
        const int result = confirmProjectClosing(aProjects);
        if (result == QMessageBox::Cancel) {
            return false;
        }
        if (result == QMessageBox::Yes) {
            for (auto* project : aProjects) {
                if (project && project->isModified() && !processProjectSaving(*project)) {
                    return false;
                }
            }
        }
    }

    for (auto* project : aProjects) {
        if (project) {
            closeProjectTab(*project);
        }
    }
    return true;
}

void MainWindow::closeProjectTab(core::Project& aProject) {
    // Sneaky potential crash
    if (QFileSystemWatcher* watcher = getWatcher()) {
        // imageTrees() is a std::list, so its count is unsigned (size_type);
        // the index has to be that same unsigned type. It starts at 0 and
        // only counts up, so an unsigned index cannot wrap here, while the
        // old `int x` would have overflowed on a list longer than INT_MAX.
        for (size_t x = 0; x < aProject.resourceHolder().imageTrees().size(); x += 1) {
            if (watcher->files().contains(aProject.resourceHolder().findAbsoluteFilePath(
                    *aProject.resourceHolder().imageTree(x).topNode
                ))) {
                watcher->removePath(aProject.resourceHolder().findAbsoluteFilePath(
                    *aProject.resourceHolder().imageTree(x).topNode
                ));
            }
        }
    }

    // Only a closed ACTIVE project hands its playback state to the next tab
    // (continuity when closing what you're working on). Closing an inactive tab
    // must not overwrite the active project's mediaPlayer/config.
    const bool wasCurrent = (mProjectTabBar->currentProject() == &aProject);

    const auto playerBackup = *aProject.mediaPlayer;
    const auto configBackup = *aProject.pConf;

    const auto closeProject = &aProject;
    mProjectTabBar->removeProject(*closeProject);
    resetProjectRefs(nullptr); ///@note update mCurrent
    // A closed tab's autosave copy is stale — saved projects already cleared
    // it, discarded ones should not linger as litter in the app cache.
    mSystem.clearRecoveryCopy(*closeProject);
    mSystem.closeProject(*closeProject);

    if (mProjectTabBar->currentProject()) {
        if (wasCurrent) {
            mProjectTabBar->currentProject()->mediaPlayer = new mediaState(playerBackup);
            mProjectTabBar->currentProject()->pConf = new std::vector(configBackup);
        }
        resetProjectRefs(mProjectTabBar->currentProject());
    }
}

int MainWindow::confirmProjectClosing(const QVector<core::Project*>& aProjects) {
    // Scoped to the close-set: a single modified project is named, several use
    // the generic message. Matches the save loop in closeProjects, which also
    // only touches aProjects.
    QString singleName;
    bool found = false;
    for (auto* project : aProjects) {
        if (!project || !project->isModified()) {
            continue;
        }
        if (found) {
            singleName.clear();
            break;
        }
        singleName = mProjectTabBar->getTabName(*project);
        found = true;
    }

    if (!singleName.isEmpty()) {
        return confirmProjectClosing(singleName + tr(" has been modified. Save changes?"));
    }
    return confirmProjectClosing(tr("Some projects have been modified. Save changes?"));
}

int MainWindow::confirmProjectClosing(const QString& aMessage) {
    QMessageBox msgBox;

    msgBox.setText(aMessage);

    msgBox.addButton(tr("Save Changes"), QMessageBox::YesRole);
    msgBox.addButton(tr("Discard Changes"), QMessageBox::NoRole);
    auto cancel = msgBox.addButton(tr("Cancel"), QMessageBox::RejectRole);
    msgBox.setDefaultButton(cancel);
    msgBox.exec();
    auto clicked = msgBox.clickedButton();
    if (clicked) {
        auto role = msgBox.buttonRole(clicked);
        if (role == QMessageBox::YesRole)
            return QMessageBox::Yes;
        else if (role == QMessageBox::NoRole)
            return QMessageBox::No;
        else if (role == QMessageBox::RejectRole)
            return QMessageBox::Cancel;
    }
    return QMessageBox::Cancel;
}

void MainWindow::onUndoTriggered() {
    if (mCurrent) {
        bool undone = false;
        auto ret = mCurrent->commandStack().undo(&undone);
        if (undone) {
            mViaPoint.pushCommandLog(false, ret);
            mMainDisplay->updateRender();
        }
    }
}

void MainWindow::onDisplacementTriggered(int frameDisplacement) {
    mTarget->timeLineWidget().setFrame(mTarget->currentFrame().added(frameDisplacement));
}

void MainWindow::onPlayPauseTriggered() {
    mTarget->playBackWidget().PlayPause(); // If it's not playing then it will begin playback
}

void MainWindow::onMovementTriggered(const QString& frameMovement) {
    if (frameMovement == "Last") {
        // Land on the effective playback range's end (the temporary window's
        // end while it overrides) — the project range's max would fall short
        // when the window extends past it.
        mTarget->timeLineWidget().setFrame(core::Frame(mTarget->timeLineWidget().playbackRange().max()));
    } else {
        // Land on the effective playback range's start (the temporary
        // window's start while it overrides); the playhead clamps into it.
        mTarget->timeLineWidget().setFrame(core::Frame(mTarget->timeLineWidget().playbackRange().min()));
    }
}

void MainWindow::onDockToggle() {
    if (!mDockHost)
        return;
    // The shortcut's promise is the three side panels, each toggled on its own
    // state - "Hide/Show docks" rather than "hide everything".
    mDockHost->togglePanel(QStringLiteral("properties"));
    mDockHost->togglePanel(QStringLiteral("tools"));
    mDockHost->togglePanel(QStringLiteral("animation"));
    updateLayoutButtons();
}

void MainWindow::onLoopToggle() {
    if (mTarget->playBackWidget().isLoopChecked()) {
        mTarget->timeLineWidget().setPlayBackLoop(false);
        mTarget->playBackWidget().checkLoop(false);
    } else {
        mTarget->timeLineWidget().setPlayBackLoop(true);
        mTarget->playBackWidget().checkLoop(true);
    }
}

void MainWindow::onRedoTriggered() {
    if (mCurrent) {
        bool redone = false;
        auto ret = mCurrent->commandStack().redo(&redone);
        if (redone) {
            mViaPoint.pushCommandLog(true, ret);
            mMainDisplay->updateRender();
        }
    }
}

void MainWindow::onNewProjectTriggered() {
    // stop animation and main display rendering
    EventSuspender suspender(*mMainDisplay, *mTarget);

    // input attribute
    core::Project::Attribute attribute;
    QString fileName;
    bool specifiesCanvasSize = false;
    bool liveLink = false;
    {
        QScopedPointer<NewProjectDialog> dialog(new NewProjectDialog(this));

        dialog->exec();
        if (dialog->result() != QDialog::Accepted) {
            return;
        }
        attribute = dialog->attribute();
        fileName = dialog->fileName();
        specifiesCanvasSize = dialog->specifiesCanvasSize();
        liveLink = dialog->liveLink();
    }

    // clear old project
    resetProjectRefs(nullptr);

    // try loading
    ctrl::System::LoadResult result;
    {
        menu::ProgressReporter progress(false, this);

        result = mSystem.newProject(fileName, attribute, new ProjectHook(), progress, specifiesCanvasSize);
    }

    if (result.project) {
        resetProjectRefs(result.project);
        mProjectTabBar->pushProject(*result.project);

        mMainDisplay->resetCamera();

        // A successful load can still have degraded layers (see
        // ImageFileLoader::warnings) or a skeleton past the deformable cap:
        // say so now, once, while the user is looking at the file they just opened.
        announceLoadWarnings(result);

        // The project is live now, so its assets are the ones to monitor. The
        // resource dialog was just handed the new project by resetProjectRefs,
        // and its tree already lists the asset the new project was created from.
        if (liveLink && mResourceDialog) {
            mResourceDialog->watchAllAssets();
        }
    } else {
        QMessageBox::warning(nullptr, tr("Loading Error"), result.messages());

        if (mProjectTabBar->currentProject()) {
            resetProjectRefs(mProjectTabBar->currentProject());
        }
    }
}

QFileSystemWatcher* globalWatcher = new QFileSystemWatcher();

QFileSystemWatcher* MainWindow::getWatcher() { return globalWatcher; }

void MainWindow::showInfoPopup(
    const QString& aTitle, const QString& aDetailText, const QString& aIcon, const QString& aDetailed
) {
    QMessageBox box;
    if (aIcon == "Info") {
        box.setIcon(QMessageBox::Information);
    } else if (aIcon == "Warn") {
        box.setIcon(QMessageBox::Warning);
    } else if (aIcon == "Critical") {
        box.setIcon(QMessageBox::Critical);
    }
    box.setStandardButtons(QMessageBox::Ok);
    box.setDefaultButton(QMessageBox::Ok);
    box.setWindowTitle(aTitle);
    box.setText(aDetailText);
    if (aDetailed != "nullptr") {
        box.setDetailedText(aDetailed);
    }
    box.exec();
}

void MainWindow::announceLoadWarnings(const ctrl::System::LoadResult& aResult) {
    if (!aResult.project || aResult.message.isEmpty()) {
        return;
    }
    // The log keeps each line for later; the popup is what stops the silence.
    for (const QString& note : aResult.message) {
        mViaPoint.pushLog(note, ctrl::UILogType_Warn);
    }
    showInfoPopup(
        ctrl::System::LoadResult::warningTitle(),
        ctrl::System::LoadResult::warningSummary(),
        "Warn",
        aResult.message.join("\n")
    );
}

void MainWindow::onOpenProjectTriggered() {
    // stop animation and main display rendering
    EventSuspender suspender(*mMainDisplay, *mTarget);

    QString fileName = QFileDialog::getOpenFileName(this, tr("Open File"), "", "ProjectFile (*.anie)");
    if (fileName.isEmpty())
        return;

    // clear old project
    resetProjectRefs(nullptr);

    // try loading
    ctrl::System::LoadResult result;
    {
        menu::ProgressReporter progress(false, this);
        result = mSystem.openProject(fileName, new ProjectHook(), progress);
    }

    if (result) {
        resetProjectRefs(result.project);
        mProjectTabBar->pushProject(*result.project);

        mMainDisplay->resetCamera();
        mDriverHolder->driver()->updateFrame();
        mDriverHolder->driver()->updateProjectAttribute();

        announceLoadWarnings(result);
    } else {
        QMessageBox::warning(nullptr, tr("Loading Error"), result.messages());

        if (mProjectTabBar->currentProject()) {
            resetProjectRefs(mProjectTabBar->currentProject());
        }
    }
}

void MainWindow::onOpenRecentTriggered(QString aFileName) {
    // stop animation and main display rendering
    EventSuspender suspender(*mMainDisplay, *mTarget);

    QString fileName = std::move(aFileName);

    // clear old project
    resetProjectRefs(nullptr);

    // try loading
    ctrl::System::LoadResult result;
    {
        menu::ProgressReporter progress(false, this);
        result = mSystem.openProject(fileName, new ProjectHook(), progress);
    }

    if (result) {
        resetProjectRefs(result.project);
        mProjectTabBar->pushProject(*result.project);
        mMainDisplay->resetCamera();

        announceLoadWarnings(result);
    } else {
        QMessageBox::warning(nullptr, tr("Loading Error"), result.messages());

        if (mProjectTabBar->currentProject()) {
            resetProjectRefs(mProjectTabBar->currentProject());
        }
    }
}

void MainWindow::offerRecoveryCopies() {
    // Drop incomplete recovery writes first so they are never offered or
    // re-swept each launch; nothing here is a real project file.
    mSystem.sweepStaleRecoveryTmp();
    const QStringList paths = mSystem.recoveryCopyPaths();
    if (paths.isEmpty()) {
        return;
    }

    for (const QString& path : paths) {
        const auto answer = QMessageBox::question(
            this,
            tr("Recover unsaved project?"),
            tr("AnimeEffects found an unsaved project from a previous session:\n%1\n\nOpen it?").arg(
                QDir::toNativeSeparators(path)
            ),
            QMessageBox::Open | QMessageBox::Discard,
            QMessageBox::Open
        );
        if (answer == QMessageBox::Open) {
            openRecoveryCopy(path);
        } else if (answer == QMessageBox::Discard) {
            // Only an explicit Discard deletes the copy. Closing the prompt
            // (window X / Alt-F4) yields NoButton, and that must leave the
            // file so the work is still offered at the next launch.
            mSystem.removeRecoveryCopy(path);
        }
    }
}

void MainWindow::openRecoveryCopy(const QString& aFilePath) {
    // stop animation and main display rendering
    EventSuspender suspender(*mMainDisplay, *mTarget);

    // clear old project
    resetProjectRefs(nullptr);

    // try loading
    ctrl::System::LoadResult result;
    {
        menu::ProgressReporter progress(false, this);
        result = mSystem.openProject(aFilePath, new ProjectHook(), progress, false);
    }

    if (result) {
        // The recovery file is a crash artifact: keep the project unsaved so
        // Save prompts for a real location instead of writing into the cache
        // (the tab shows "New Project" and Save As asks for a path). The
        // images themselves are embedded in the file, so the copy reopens
        // fully; only the file-watch/re-import path metadata degrades.
        result.project->setFileName("");
        resetProjectRefs(result.project);
        mProjectTabBar->pushProject(*result.project);

        mMainDisplay->resetCamera();
        mDriverHolder->driver()->updateFrame();
        mDriverHolder->driver()->updateProjectAttribute();

        announceLoadWarnings(result);

        // Recovered: the copy has served its purpose.
        mSystem.removeRecoveryCopy(aFilePath);
    } else {
        QMessageBox::warning(nullptr, tr("Loading Error"), result.messages());

        if (mProjectTabBar->currentProject()) {
            resetProjectRefs(mProjectTabBar->currentProject());
        }
        // Keep the recovery file: opening failed, the user may retry.
    }
}

bool MainWindow::processProjectSaving(core::Project& aProject, bool aRename, bool aSilent, bool aStopPlayback) {
    // stop animation and main display rendering
    EventSuspender suspender(*mMainDisplay, *mTarget, aStopPlayback);

    if (aProject.isNameless() || aRename) {
        QString fileName = QFileDialog::getSaveFileName(this, tr("Save File"), "", "ProjectFile (*.anie)");

        // check cancel
        if (fileName.isEmpty()) {
            return false;
        }

        if (QFileInfo(fileName).suffix().isEmpty()) {
            fileName += ".anie";
        }
        aProject.setFileName(fileName);
    }

    // save
    auto result = mSystem.saveProject(aProject, !aSilent);
    if (!result) {
        if (aSilent) {
            // Autosave must never block the user with a modal dialog.
            mViaPoint.pushLog("Failed to save project: " + result.message, ctrl::UILogType_Warn);
        } else {
            QMessageBox::warning(nullptr, "Saving Error", result.message);
        }
        return false; // failed
    }

    mProjectTabBar->updateTabNames();
    // The project now has (or keeps) a real file — its recovery copy is stale.
    mSystem.clearRecoveryCopy(aProject);
    return true;
}

void MainWindow::onSaveProjectTriggered() {
    if (mCurrent) {
        processProjectSaving(*mCurrent);
    }
}

void MainWindow::onSaveProjectAsTriggered() {
    if (mCurrent) {
        processProjectSaving(*mCurrent, true);
    }
}

void MainWindow::onCloseProjectTriggered() {
    if (mCurrent) {
        closeProjects(QVector<core::Project*>(1, mCurrent));
    }
}

void MainWindow::onTabSaveRequested(core::Project& aProject) {
    processProjectSaving(aProject);
}

void MainWindow::onTabSaveAsRequested(core::Project& aProject) {
    processProjectSaving(aProject, true);
}

void MainWindow::onTabCloseRequested(core::Project& aProject) {
    closeProjects(QVector<core::Project*>(1, &aProject));
}

void MainWindow::onTabCloseOthersRequested(core::Project& aProject) {
    QVector<core::Project*> others;
    for (int i = 0; i < mSystem.projectCount(); ++i) {
        auto* project = mSystem.project(i);
        if (project && project != &aProject) {
            others.push_back(project);
        }
    }
    closeProjects(others);
}

void MainWindow::onTabCloseAllRequested() {
    QVector<core::Project*> projects;
    for (int i = 0; i < mSystem.projectCount(); ++i) {
        auto* project = mSystem.project(i);
        if (project) {
            projects.push_back(project);
        }
    }
    closeProjects(projects);
}

void MainWindow::onTabCopyPathRequested(core::Project& aProject) {
    const QString path = aProject.fileName();
    if (!path.isEmpty()) {
        QGuiApplication::clipboard()->setText(QFileInfo(path).absoluteFilePath());
    }
}

// Variable is set both locally and in the settings, a bit overkill...
void updateSettings(QVariant *var, QSettings *settings, int value, const QString& key){
    if(var->toInt() != value){
        var->setValue(value);
        settings->setValue(key, value);
    }
}
void updateSettings(QVariant *var, QSettings *settings, bool value, const QString& key){
    if(var->toBool() != value){
        var->setValue(value);
        settings->setValue(key, value);
    }
}
void updateSettings(QVariant *var, QSettings *settings, const QString& value, const QString& key){
    if(var->toString() != value){
        var->setValue(value);
        settings->setValue(key, value);
    }
}
void updateSettings(QVariant *var, QSettings *settings, const QStringList& value, const QString& key){
    if(QStringList(var->toStringList()) != value){
        var->setValue(value);
        settings->setValue(key, value);
    }
}

// Convert the app's audio config vector into media::AudioMixer tracks.
static QVector<media::AudioMixer::Track> toAudioTracks(const std::vector<audioConfig>& aStreams) {
    QVector<media::AudioMixer::Track> tracks;
    tracks.reserve(int(aStreams.size()));
    for (const auto& ac : aStreams) {
        // The mapping lives on the mixer's own type so it can be tested without the
        // GUI; the volume curve stays here because it belongs to the widget.
        tracks.push_back(media::AudioMixer::Track::fromSettings(
            ac.audioPath.absoluteFilePath(), AudioPlaybackWidget::getVol(ac.volume),
            ac.startFrame, ac.endFrame, ac.exportEnable));
    }
    return tracks;
}

// The destination a quick export repeats. "Export again", "Quickly export as..."
// and the menu's row all read the one key the export window writes.
static QString rememberedDestination() {
    return QSettings().value(QStringLiteral("export_destination")).toString();
}

// The per-project settings key. A frame range belongs to the animation it was
// chosen in; an untitled project gets its own bucket.
static QString exportProjectKey(core::Project* aProject) {
    if (!aProject) return QStringLiteral("untitled");
    return aProject->fileName().isEmpty() ? QStringLiteral("untitled") : aProject->fileName();
}

// The one export window. `aStartPage` decides where it opens; `aQuick` starts the
// remembered export immediately (quick export and "Export again") - the same job,
// the same plan, only without a stop at the settings page.
void MainWindow::openExportDialog(bool aDestinationPage, bool aQuick,
                                  const QString& aDestinationId) {
    if (!mCurrent) return;
    if (exporting) {
        if (mExportDialog) {
            mExportDialog->showNormal();
            mExportDialog->raise();
            mExportDialog->activateWindow();
        }
        return;
    }

    // Stop the canvas and the playback while the window is up: the export renders
    // through a context SHARING the viewport's textures, so the viewport must not
    // paint while the worker reads them. The write lock this holds is what makes
    // the worker safe; the dialog is modal, so the document is not editable.
    EventSuspender suspender(*mMainDisplay, *mTarget);

    // A timer-fired autosave would serialize the document on THIS thread while
    // the worker renders from it. The export window owns the document for as
    // long as it is up, so autosave waits too.
    const bool autosaveWasActive = autosaveTimer && autosaveTimer->isActive();
    if (autosaveWasActive) autosaveTimer->stop();
    // Sharing needs the viewport's context; when it does not exist yet the queue
    // falls back to the blocking inline path rather than failing the export.
    mExportQueue->setShareContext(mMainDisplay->context());

    ExportDialog::Init init;
    QSettings settings;

    int exportableTracks = 0;
    for (const audioConfig& ac : *mCurrent->pConf) {
        if (ac.exportEnable) ++exportableTracks;
    }
    const QString projectKey = exportProjectKey(mCurrent);
    ExportFormModel::loadPreferences(
        &init.form, mCurrent->attribute().imageSize(), mCurrent->attribute().fps(),
        mCurrent->attribute().frameRange().min(), mCurrent->attribute().frameRange().max(),
        mTarget->currentFrame().get(), exportableTracks,
        QFileInfo(mCurrent->fileName()).fileName(), projectKey, settings);
    if (!aDestinationId.isEmpty()) init.form.destinationId = aDestinationId;
    init.form.viewportBackground = effectiveViewportBackground();
    init.audioTracks = toAudioTracks(AudioPlaybackWidget::getValidAudioStreams(*mCurrent->pConf));
    init.projectKey = projectKey;
    // The settings page's preview shares the viewport's context, the same one
    // the export worker uses. Suspended by EventSuspender, so neither races the
    // canvas for those textures.
    init.shareContext = mMainDisplay->context();
    init.page = aQuick ? ExportDialog::StartPage::Quick
                       : (aDestinationPage ? ExportDialog::StartPage::Destination
                                           : ExportDialog::StartPage::Settings);

    exporting = true;
    ExportDialog dialog(mCurrent, mExportQueue, mExportHistory, init, this);
    mExportDialog = &dialog;
    connect(&dialog, &ExportDialog::exportFinished, this,
            [this](bool aOk, const QString& aMessage) {
                statusBar()->showMessage(aMessage, 20000);
                if (aOk && mMainMenuBar) mMainMenuBar->setExportAgainEnabled(true);
            });
    ModalScrim scrim(this);
    scrim.setGeometry(rect());
    scrim.show();
    scrim.raise();
    dialog.exec();
    scrim.hide();
    mExportDialog = nullptr;
    exporting = false;
    // The queue is idle here: a close with unfinished work asks, and the
    // confirmed answer stops the job and waits for the queue's report before
    // the dialog returns, so no worker still reads the document.
    if (autosaveWasActive && autosaveTimer) autosaveTimer->start();
}

// File > Export project as...: the one export window, opening on the destination
// page. The destination is the first question because everything the settings
// page asks afterwards is a consequence of it.
void MainWindow::onExportTriggered() {
    if (!mCurrent) return;
    openExportDialog(true, false, rememberedDestination());
}

// File > Quickly export as...: a shortcut through the same window, not a second
// flow. The remembered destination and its remembered settings run immediately;
// with nothing remembered there is nothing to repeat, so the destination page
// opens instead of guessing.
void MainWindow::onQuickExportTriggered() {
    if (!mCurrent) return;
    const QString destination = rememberedDestination();
    openExportDialog(destination.isEmpty(), !destination.isEmpty(), destination);
}

// File > Export again: the iteration loop. One click repeats the remembered
// export with no stop at the settings page; the collision policy appends " (2)"
// rather than destroying the previous file.
void MainWindow::onExportAgainTriggered() {
    if (!mCurrent) return;
    const QString destination = rememberedDestination();
    if (destination.isEmpty()) {
        openExportDialog(true, false, QString());
        return;
    }
    openExportDialog(false, true, destination);
}

void MainWindow::onMoveFrameTriggered(bool moveRight) {
    int frameDest = moveRight? 1: -1;
    core::Frame dest = mTarget->currentFrame();
    dest.add(frameDest);
    mTarget->timeLineWidget().setFrame(dest);
}

/// Synchronises the slot buttons and the Panels rows with the dock: a row is
/// checked while its panel is shown (a tab in a visible group, or a floating
/// window), and a slot is lit while anything docked there is showing. Read back
/// from DockLayout after every change rather than assumed from the click.
void MainWindow::updateLayoutButtons() {
    if (!mHeaderBar || !mDockHost)
        return;
    for (const PanelToggle& entry : mPanelToggles)
        entry.command->setChecked(mDockHost->panelVisible(entry.id));
    for (const LayoutSlot& entry : mLayoutSlots) {
        const bool available = mDockHost->areaAvailable(entry.area);
        // An icon-only button has no text for assistive technology to read, so
        // the slot's name goes in the accessible name as well as the tooltip.
        // The tooltip is the state-sensitive half: an empty slot explains why
        // the button is disabled instead of repeating "Show or hide".
        mHeaderBar->dockSlots()->setSlotState(
            entry.area, mDockHost->areaChecked(entry.area), available,
            tr("Show or hide the %1").arg(entry.name),
            available ? tr("Show or hide the %1").arg(entry.name)
                      : tr("Nothing is docked on the %1").arg(entry.name));
    }
}

/// The slot button's request: whatever is in the slot, shown or hidden, one
/// button and one slot. The checked state is not assumed here; the dock emits
/// its change and updateLayoutButtons reads the new state back.
void MainWindow::onDockSlotToggleRequested(int aArea) {
    if (mDockHost)
        mDockHost->toggleArea(aArea);
    updateLayoutButtons();
}

} // namespace gui
