#include <QApplication>
#include <QColor>
#include <QClipboard>
#include <QGuiApplication>
#include <QRegularExpression>
#include "GeneralSettingDialog.h"
#include "XCAssert.h"
#include "util/IProgressReporter.h"
#include "gl/Global.h"
#include "gui/MainWindow.h"
#include "ctrl/ExportTarget.h"

#include "gui/CommandCatalogue.h"
#include "gui/CommandLogView.h"
#include "gui/ExportDialog.h"
#include "gui/AssetsWidget.h"
#include "gui/ExportsWidget.h"
#include "gui/HeaderBar.h"
#include "gui/MenuCommandTable.h"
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
#include <QMenuBar>
#include <QStatusBar>
// This thing is held by duct tape and OOP hell I swear...

namespace {

// The Shift fold this file used to keep a private copy of now lives in ctrl/KeyBinding
// only: the key path (gui::KeyCommandDelivery) builds its chord through it.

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
        // NOTE: the CANVAS is a native surface now (MainDisplayWidget), so this
        // wash cannot reach it: the artwork behind the card keeps full
        // brightness. See that attribute's comment.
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
    mAssetsWidget(),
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
        this->setWindowIcon(QIcon(QStringLiteral("../src/AnimeEffects.ico")));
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
        // The ONE settings file the key table and command-core's binding store share:
        // IniFormat, because [keybindings] has always been the .ini (everything else is
        // the NativeFormat .conf beside it). The store holds a pointer to this object,
        // so the window owns it and it is declared before the catalogue.
        mKeyBindingSettings.reset(new QSettings(
            QSettings::IniFormat,
            QSettings::UserScope,
            QApplication::organizationName(),
            QApplication::applicationName()
        ));
        mKeyBindingSettings->beginGroup("keybindings");
        mKeyCommandMap->readFrom(*mKeyBindingSettings);
        mKeyBindingSettings->endGroup();

        mViaPoint.setKeyCommandMap(mKeyCommandMap.data());

        // The command catalogue (command-core): the same table in the library's shape,
        // with the kebab ids and the rename the stored bindings need. The library
        // re-checks a key table this application has never had a gate for (a default
        // that names no key, two commands on one chord) and anything it finds is
        // logged once here. Delivery is attached at the END of this constructor (see
        // mKeyCommandDelivery): the panels register their listeners through the map,
        // and the catalogue subscribes one handler per command.
        mCommandCatalogue.reset(new CommandCatalogue);
        mCommandCatalogue->setRows(mKeyCommandMap->rows());
        const QStringList problems = mCommandCatalogue->unnamedRows()
            + mCommandCatalogue->unrepresentableDefaults() + mCommandCatalogue->validationLines();
        for (const QString& problem : problems)
            qWarning().noquote() << "command catalogue:" << problem;
    }

    // The menu bar's command registry. The header scene is created AFTER the docks
    // and their Panels commands, because its Actions bind to a complete registry on
    // load; MainMenuBar itself owns no widget.
    {
        mMainMenuBar = new MainMenuBar(*this, mViaPoint, mGUIResources, *mCommandCatalogue, this);
        mViaPoint.setMainMenuBar(mMainMenuBar);
    }

    // THE PERSISTED BINDINGS (command-core step A5), read AFTER the catalogue is
    // complete: MainMenuBar has just declared the menu-only commands, and the store's
    // load applies overrides by catalogue id, so a key on one of them is no longer
    // reported as an unknown command. The store imports the legacy [keybindings] group
    // exactly once, writes [commands] from then on, and its answer is what the registry
    // resolves. The key table is then brought in line with it - where the table still
    // matters is the two-key form (a sequence has no chord, so the table is its home)
    // and the header's key hints; it is a MIRROR, never the authority.
    {
        mCommandCatalogue->loadBindings(*mKeyBindingSettings, *mKeyCommandMap);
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

        // Rig: the selected bone's rest/envelope/constraint data, the rig
        // outliner, variants and pose presets. It shares ToolWidget's model so
        // the Tools dock can stay focused on the active tool's gesture.
        mRigWidget = new RigWidget(mTool->model(), mLocaleParam, mDockHost);
        mDockHost->registerPanel(
            panelSpec(QStringLiteral("rig"), tr("Rig"), DockArea::Right, false, true),
            mRigWidget);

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
        // The dock's header verb IS the window's: one presenter, one flow. Its
        // enabled state follows the same fact the menu's row does (a project is
        // open), pushed from resetProjectRefs.
        connect(mExportsWidget, &ExportsWidget::exportRequested, this,
                &MainWindow::onExportTriggered);

        // Assets: the project's asset tree. A Widgets panel because the tree is a
        // QTreeWidget and the improvement here is WHERE it lives, not how it draws
        // (the Animation panel is the documented temporary Widgets host). Tabbed
        // with Properties and Exports on the right.
        mAssetsWidget = new AssetsWidget(mViaPoint, mDockHost);
        mDockHost->registerPanel(
            panelSpec(QStringLiteral("assets"), menuCommandTitle(QStringLiteral("panel-assets")),
                      DockArea::Right, false, true),
            mAssetsWidget);
        mViaPoint.setAssetsWidget(mAssetsWidget);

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

    // panels are hidden from their own header menu, so the menu bar has to be
    // able to bring them back: one checkable command per panel. The command's
    // checked state is read back from the dock after every visibility change,
    // never assumed from the click. Assets joined the table with the panel that
    // replaced Edit > Assets' dialog toggle.
    {
        struct PanelCommand {
            const char* commandId;
            const char* panelId;
        };
        // The row's ID is the catalogue's (and the scene's commandId); its TITLE is the
        // dock's title, declared once in gui/MenuCommandTable.h in gui::MainWindow's
        // catalog - the same message the panel tab shows, so the menu and the dock
        // cannot call one panel two names.
        static const PanelCommand kPanels[] = {
            {"panel-tools", "tools"},
            {"panel-properties", "properties"},
            {"panel-exports", "exports"},
            {"panel-rig", "rig"},
            {"panel-assets", "assets"},
            {"panel-animation", "animation"},
        };
        for (const PanelCommand& panel : kPanels) {
            const QString panelId = QString::fromLatin1(panel.panelId);
            // The body is the toggle; the row's checked state is read back from the dock
            // (updateLayoutButtons), never assumed from the click.
            MenuCommand* command = mMainMenuBar->addCommand(
                QString::fromLatin1(panel.commandId),
                [this, panelId]() {
                    if (mDockHost)
                        mDockHost->togglePanel(panelId);
                    updateLayoutButtons();
                }
            );
            XC_PTR_ASSERT(command);
            if (!command)
                continue; // the debug build has already asserted; a missing row is not a crash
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
        // THE DIAL'S RESULT IS AN ABSOLUTE PAIR (brush-core's dial accumulates its travel from the
        // press and reports the values that result, never a step), so it is written straight into
        // the brush model - the panel, the overlay and the HUD all read that one place. Escape
        // re-sends the press's own pair, which is the cancel.
        disp.onBrushDialValues.connect([this](double aRadius, double aHardness) {
            if (mTool)
                mTool->setBrushDialValues(aRadius, aHardness);
        });
        // the viewport's dial and its adjustment HUD read the tools dock's ONE brush model, and the
        // Size range it clamps its travel to is the panel's own
        disp.setBrushDialSource([this]() -> MainDisplayWidget::BrushDialSource {
            MainDisplayWidget::BrushDialSource source;
            if (mTool) {
                source.brush = mTool->activeBrush();
                source.radiusMin = mTool->brushRadiusMin();
                source.radiusMax = mTool->brushRadiusMax();
            }
            return source;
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
            if (mProperty)
                mProperty->setSelection(
                    objTree.findSelectingRepresentNode(), objTree.selectionNodes()
                );
            // A tree restructure can collapse a multi-selection to one resolved
            // transform root without emitting selectionChanged; keep the Tools
            // panel's move-only group state synchronized with the editor.
            if (mTool)
                mTool->syncSRTGroupMode();
        });
        objTree.onSelectionChanged.connect([this, &objTree](core::ObjectNode* aRepresent) {
            if (mProperty)
                mProperty->setSelection(aRepresent, objTree.selectionNodes());
        });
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
        auto key = mKeyCommandMap->get(QStringLiteral("Undo"));
        if (key)
            key->addListener([=]() { this->onUndoTriggered(); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("Redo"));
        if (key)
            key->addListener([=]() { this->onRedoTriggered(); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("SaveProject"));
        if (key)
            key->addListener([=]() { this->onSaveProjectTriggered(); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("PlayPause"));
        if (key)
            key->addListener([=]() { this->onPlayPauseTriggered(); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("ToggleDocks"));
        if (key)
            key->addListener([=]() { this->onDockToggle(); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("ToggleRepeat"));
        if (key)
            key->addListener([=]() { this->onLoopToggle(); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("MoveRight"));
        if (key)
            key->addListener([=]() { this->onDisplacementTriggered(1); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("MoveLeft"));
        if (key)
            key->addListener([=]() { this->onDisplacementTriggered(-1); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("MoveToInit"));
        if (key)
            key->addListener([=]() { this->onMovementTriggered(QStringLiteral("Init")); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("MoveToLast"));
        if (key)
            key->addListener([=]() { this->onMovementTriggered(QStringLiteral("Last")); });
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("MoveFrameLeft"));
        if(key)
            key->addListener([=]() {this->onMoveFrameTriggered(false);});
    }
    {
        auto key = mKeyCommandMap->get(QStringLiteral("MoveFrameRight"));
        if(key)
            key->addListener([=]() {this->onMoveFrameTriggered(true);});
    }
#endif

    // THE KEY PATH, attached last on purpose: every panel above has registered its
    // listeners through mKeyCommandMap, and KeyCommandDelivery's constructor subscribes
    // one handler per command to the catalogue's registry, so a chord the dispatcher
    // resolves runs what KeyCommandInvoker used to run. The throttle is the user's own
    // setting (generalsettings/keybindings/keyDelay), read here and re-read when the
    // general settings dialog applies.
    mKeyCommandDelivery.reset(new KeyCommandDelivery(*mCommandCatalogue, *mKeyCommandMap));
    mKeyCommandDelivery->applyRepeatDelay();
    mViaPoint.setKeyCommandDelivery(mKeyCommandDelivery.data());

    // autosave
    // The settings dialog applies autosave changes live through
    // onGeneralSettingsApplied; the timer is (re)configured centrally here.
    mViaPoint.onGeneralSettingsChanged.connect(this, &MainWindow::onGeneralSettingsApplied);
    updateAutosaveState();
}

// THE WIDGET TREE DIES HERE, WHILE THE MEMBERS ARE STILL ALIVE. A member is destroyed
// BEFORE this class's QWidget base deletes its children, and several panels hold
// `ViaPoint& mViaPoint` - a REFERENCE to a member of this window. The panel that
// dereferenced it was gui::ToolWidget (`mViaPoint.onAutoKeyChanged.disconnect(mAutoKeySlot)`
// in its destructor, which walked a freed std::list):
//
//   #3 util::Signaler<void()>::disconnect(SlotId)   src/util/Signaler.h:45
//   #4 gui::ToolWidget::~ToolWidget()               src/gui/ToolWidget.cpp:332
//   #6 QObjectPrivate::deleteChildren()
//   #8 gui::DockHost::~DockHost()
//  #12 gui::MainWindow::~MainWindow()
//  #16 entryPoint                                   src/gui/Main.cpp:275
//
// MEASURED before this body existed: EVERY quit exited 139 (SIGSEGV, one core per run),
// with the log stopping at Main.cpp's "clearing main window" - the line printed just
// before `mainWindow.reset()`. The gate that keeps it fixed is tests/app_quit_clean.cpp
// (a spawned app closed through WM_DELETE_WINDOW, asserting exit 0 and the teardown's
// last line); it is registered with ctest, unlike the probe that found this.
//
// The INVARIANT, for anything this window grows: a widget that holds a reference INTO
// this object must be destroyed here, not by the sweep. `takeCentralWidget()` is the
// dock host - every panel surface, and any floating panel window (a DockFloatWindow is
// parented to the dock host) - and the menu bar is the other direct child that carries
// the reference. takeCentralWidget()/setMenuBar(nullptr) hand the widget back to us
// first, so QMainWindow's layout is not left pointing at a widget this body destroys.
MainWindow::~MainWindow() {
    closeAllProjects();
    if (QWidget* dock = takeCentralWidget()) {
        delete dock;
    }
    if (QMenuBar* menuBar = this->menuBar()) {
        setMenuBar(nullptr);
        delete menuBar;
    }
}

void MainWindow::onGeneralSettingsApplied() {
    updateAutosaveState();
    // The held-key throttle is applied live too: a value the user just chose applies to
    // the next repeat, not to the next launch.
    if (mKeyCommandDelivery)
        mKeyCommandDelivery->applyRepeatDelay();
}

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
                mViaPoint.pushLog(QStringLiteral("Automatically saved unsaved project to: ") + recoveryPath, ctrl::UILogType_Info);
            } else {
                mViaPoint.pushLog(
                    QStringLiteral("Failed to automatically save unsaved project: ") + result.message, ctrl::UILogType_Warn
                );
            }
        } else {
            const QString label = QFileInfo(project->fileName()).fileName();
            if (processProjectSaving(*project, false, true, false)) {
                mViaPoint.pushLog(QStringLiteral("Automatically saved project: ") + label, ctrl::UILogType_Info);
            } else {
                mViaPoint.pushLog(QStringLiteral("Failed to automatically save project: ") + label, ctrl::UILogType_Warn);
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
    // The Exports dock's export verb is the menu's File > Export project as, so it
    // is enabled on exactly the same fact: a project is open.
    if (mExportsWidget) mExportsWidget->setHasProject(aProject != nullptr);
    mAssetsWidget->setProject(aProject);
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

    const QString standard = aTheme.loadStylesheet(QStringLiteral("standard.ssa"));
    if (!standard.isEmpty()) {
        QString fontOption;
        {
            // A QSS font-family names ONE face, so a locale with a CJK fallback
            // leaves the family out: QApplication::setFont already carries the
            // primary + fallback list, and setting a single family here would
            // discard it for every widget. A CJK locale's primary covers its
            // script by itself, so naming it is safe and keeps the QSS explicit.
            auto hasFamily = !mLocaleParam.fontFamily.isEmpty() && mLocaleParam.fallbackFamilies.isEmpty();
            auto hasSize = !mLocaleParam.fontSize.isEmpty();
            fontOption = QStringLiteral("QWidget {")
                + (hasFamily ? (QStringLiteral("font-family: ") + mLocaleParam.fontFamily
                               + QStringLiteral(";"))
                             : QStringLiteral(""))
                + (hasSize ? (QStringLiteral("font-size: ") + mLocaleParam.fontSize
                             + QStringLiteral(";"))
                           : QStringLiteral(""))
                + QStringLiteral(" }\n");
            // top-level section headers step up one point from the base
            // font (QSS cannot express a relative size, so derive it from
            // the locale's pt value; the rule lives here so it tracks the
            // base font across locale/settings changes)
            if (hasSize) {
                const QString size = mLocaleParam.fontSize.trimmed();
                if (size.endsWith(QLatin1String("pt"), Qt::CaseInsensitive)) {
                    bool ok = false;
                    const qreal pt = size.left(size.size() - 2).toDouble(&ok);
                    if (ok) {
                        fontOption += QStringLiteral("QAbstractButton#propertyPanelHeader { font-size: %1pt; }\n")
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

    if (mPropertyPane) mPropertyPane->setStyleSheet(aTheme.loadStylesheet(QStringLiteral("propertywidget.ssa")));
    if (mProperty) mProperty->refreshTheme();
    // The log's colours are per-run formats, not QSS: a stylesheet change cannot
    // reach them, so the view re-inks its own document in place from the palette
    // GUIResources just activated (text and selection survive).
    if (auto* logView = mViaPoint.logView()) logView->refreshTheme();
    if (mTool) {
        mTool->setStyleSheet(aTheme.loadStylesheet(QStringLiteral("toolwidget.ssa")));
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

// THE KEY PATH (command-core migration, step A2).
//
// Everything below the focus walk: a key reaches this window only when no widget
// wanted it, because Qt delivers a key to the focused widget FIRST (a QLineEdit
// accepts "x", Enter and its own Ctrl+Z; a QML scene gives the key to its active focus
// item), and the walk climbs to the window only for what is left. So a text field,
// a dialog or a QML editor keeps its keys by construction - which is why delivery is
// `Dispatcher::Install::Manual` and no event filter is installed on this window:
// a filter here would see exactly the same events, one layer earlier, and nothing
// more. tests/command_dispatch.cpp measures both halves.
//
// The library resolves the chord and runs the command through the catalogue's
// subscribers; a repeated key is `RepeatPress`/`RepeatRelease`, which is where
// `CommandSpec::repeats` (Move canvas, Rotate canvas, Save project: false) and the
// user's `keyDelay` throttle live now, in the dispatcher instead of here.
void MainWindow::keyPressEvent(QKeyEvent* aEvent) {
    // ESCAPE TAKES THE SIZE/HARDNESS DIAL BACK TO THE PRESS'S VALUES. Checked BEFORE the command
    // dispatcher: the dial is a modal gesture over the viewport, no command is bound to a bare
    // Escape, and a dialog's Escape never reaches this window. The release that follows commits
    // nothing - the gesture has already ended, so there is no value left to keep.
    if (aEvent->key() == Qt::Key_Escape) {
        if (mMainDisplay && mMainDisplay->cancelBrushDial()) {
            aEvent->accept();
            return;
        }
        if (mDriverHolder && mDriverHolder->driver()
            && mDriverHolder->driver()->cancelActiveEdit()) {
            aEvent->accept();
            return;
        }
    }
    if (aEvent->key() == Qt::Key_A && aEvent->modifiers() == Qt::ControlModifier
        && mDriverHolder && mDriverHolder->driver()
        && mDriverHolder->driver()->ffdSelectAllPoints()) {
        aEvent->accept();
        return;
    }
    if (mKeyCommandDelivery && mKeyCommandDelivery->press(*aEvent)) {
        aEvent->accept();
        return;
    }
    QMainWindow::keyPressEvent(aEvent);
}

void MainWindow::keyReleaseEvent(QKeyEvent* aEvent) {
    // The release is what ends a held command (Move canvas, Rotate canvas): a
    // swallowed release would leave the canvas mover armed.
    if (mKeyCommandDelivery && mKeyCommandDelivery->release(*aEvent)) {
        aEvent->accept();
        return;
    }
    QMainWindow::keyReleaseEvent(aEvent);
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
    // THE VIEWPORT'S GL OBJECTS GO WHILE ITS CONTEXT IS STILL CURRENT. Accepting this close
    // HIDES the window, and a QOpenGLWidget destroys its context when it is hidden - after
    // which MainDisplayWidget's destructor has no context to delete its textures in (it
    // used to call the driver through a dangling entry point table and take the whole
    // process down with SIGSEGV after Main.cpp printed "clearing main window"). This is
    // the last moment that has a context, so it is where they are released.
    //
    // ONLY ON AN ACCEPTED CLOSE: a cancelled close leaves the viewport untouched, because a
    // released viewport cannot paint the document the user kept.
    // Stop and drain any background export worker (and release its frozen
    // in-memory document on that worker's GL context) while the application is
    // still alive. A job that did not commit is requeued in the session; its
    // partial output was already removed by OutputTransaction.
    if (mExportQueue) mExportQueue->shutdown();
    if (mMainDisplay) {
        mMainDisplay->releaseGLResources();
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
    if (frameMovement == QLatin1String("Last")) {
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
        if (mMainMenuBar)
            mMainMenuBar->refreshRecentFiles();

        // The project is live now, so its assets are the ones to monitor. The
        // Assets panel was just handed the new project by resetProjectRefs, and
        // its tree already lists the asset the new project was created from.
        if (liveLink && mAssetsWidget) {
            mAssetsWidget->watchAllAssets();
        }
    } else {
        QMessageBox::warning(nullptr, tr("Loading Error"), result.messages());

        if (mProjectTabBar->currentProject()) {
            resetProjectRefs(mProjectTabBar->currentProject());
        }
    }
}

QFileSystemWatcher* MainWindow::getWatcher() {
    // Constructed on first use, after QApplication owns the event dispatcher.
    // A namespace-scope QObject here created QSocketNotifiers before the
    // dispatcher existed and printed a noisy destroyed-dispatcher warning.
    static QFileSystemWatcher* watcher = nullptr;
    if (!watcher && QCoreApplication::instance()) {
        watcher = new QFileSystemWatcher(QCoreApplication::instance());
    }
    return watcher;
}

void MainWindow::showInfoPopup(
    const QString& aTitle, const QString& aDetailText, const QString& aIcon, const QString& aDetailed
) {
    QMessageBox box;
    if (aIcon == QLatin1String("Info")) {
        box.setIcon(QMessageBox::Information);
    } else if (aIcon == QLatin1String("Warn")) {
        box.setIcon(QMessageBox::Warning);
    } else if (aIcon == QLatin1String("Critical")) {
        box.setIcon(QMessageBox::Critical);
    }
    box.setStandardButtons(QMessageBox::Ok);
    box.setDefaultButton(QMessageBox::Ok);
    box.setWindowTitle(aTitle);
    box.setText(aDetailText);
    if (aDetailed != QLatin1String("nullptr")) {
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
        QStringLiteral("Warn"),
        aResult.message.join(QStringLiteral("\n"))
    );
}

void MainWindow::onOpenProjectTriggered() {
    // stop animation and main display rendering
    EventSuspender suspender(*mMainDisplay, *mTarget);

    QString fileName = QFileDialog::getOpenFileName(this, tr("Open File"), QStringLiteral(""), QStringLiteral("ProjectFile (*.anie)"));
    if (fileName.isEmpty())
        return;

    // An already-open project is one document: bring its tab back instead of
    // loading a second copy from disk and losing unsaved edits in the new tab.
    if (mProjectTabBar->activateProjectForFile(fileName)) {
        this->raise();
        this->activateWindow();
        return;
    }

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
        if (mMainMenuBar)
            mMainMenuBar->refreshRecentFiles();
    } else {
        QMessageBox::warning(nullptr, tr("Loading Error"), result.messages());

        if (mProjectTabBar->currentProject()) {
            resetProjectRefs(mProjectTabBar->currentProject());
        }
    }
}

void MainWindow::onOpenRecentTriggered(QString aFileName) {
    QString fileName = std::move(aFileName);

    // Opening a recent entry that is already in a tab focuses that tab. Reloading
    // it as a new project was a duplicate tab with two histories for one file.
    if (mProjectTabBar->activateProjectForFile(fileName)) {
        this->raise();
        this->activateWindow();
        return;
    }

    // stop animation and main display rendering
    EventSuspender suspender(*mMainDisplay, *mTarget);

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
        if (mMainMenuBar)
            mMainMenuBar->refreshRecentFiles();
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
        result.project->setFileName(QStringLiteral(""));
        resetProjectRefs(result.project);
        mProjectTabBar->pushProject(*result.project);

        mMainDisplay->resetCamera();
        mDriverHolder->driver()->updateFrame();
        mDriverHolder->driver()->updateProjectAttribute();

        announceLoadWarnings(result);
        if (mMainMenuBar)
            mMainMenuBar->refreshRecentFiles();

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
        QString fileName = QFileDialog::getSaveFileName(this, tr("Save File"), QStringLiteral(""), QStringLiteral("ProjectFile (*.anie)"));

        // check cancel
        if (fileName.isEmpty()) {
            return false;
        }

        if (QFileInfo(fileName).suffix().isEmpty()) {
            fileName += QStringLiteral(".anie");
        }
        aProject.setFileName(fileName);
    }

    // save
    auto result = mSystem.saveProject(aProject, !aSilent);
    if (!result) {
        if (aSilent) {
            // Autosave must never block the user with a modal dialog.
            mViaPoint.pushLog(QStringLiteral("Failed to save project: ") + result.message, ctrl::UILogType_Warn);
        } else {
            QMessageBox::warning(nullptr, QStringLiteral("Saving Error"), result.message);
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
    const QString id = QSettings().value(QStringLiteral("export_destination")).toString();
    if (id.isEmpty()) return id;
    // A destination this host cannot produce (a row for another OS) is not a
    // remembered export here: quick export must fall back to choosing one.
    const ctrl::ExportTarget row = ctrl::ExportTargets::find(ctrl::ExportTargets::load(), id);
    if (!row.id.isEmpty() && !ctrl::platformSupported(row.platform)) return QString();
    return id;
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

    // No viewport write lock and no autosave pause: exports freeze an in-memory
    // clone of the document and render it through an independent offscreen GL
    // context, so the canvas stays alive and editing after this window closes is safe.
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
    // Previews and exports use independent contexts over frozen in-memory
    // documents; the viewport context is deliberately not handed to either.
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
    // Pending/running export jobs belong to the application queue and continue
    // after the dialog closes; a running job's frozen clone is independent of the document.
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
    for (const PanelToggle& entry : mPanelToggles) {
        if (entry.command)
            entry.command->setChecked(mDockHost->panelVisible(entry.id));
    }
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
