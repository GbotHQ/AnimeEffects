#include <functional>
#include <QMenu>
#include <QEnterEvent>
#include <QMouseEvent>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QPainter>
#include <QOpenGLFunctions>
#include <QGuiApplication>
#include "XC.h"
#include "util/Finally.h"
#include "gl/Util.h"
#include "gl/FrameStats.h"
#include "gl/Framebuffer.h"
#include "gl/Texture.h"
#include "core/ClippingFrame.h"
#include "core/ScenePicker.h"
#include "gui/MainDisplayWidget.h"
#include "gui/CanvasCursor.h"
#include "gui/GraphChannelPopup.h"
#include "gui/ProjectHook.h"
#include "gui/TimeLineWidget.h"
#include "gui/TimeLineEditorWidget.h"
#include "gui/ViaPoint.h"
#include "gui/ProjectTabBar.h"
#include "ctrl/MaskEditor.h"
#include "gui/KeyCommandMap.h"
#include "gui/MouseSetting.h"
// The dock's Graph page: syncGraphPanelSharedState (and every list action that changes
// what it draws) asks it for a repaint, because the panel is a WIDGET of its own and
// the viewport's updateRender() no longer touches it.
#include "gui/GraphPanelWidget.h"

namespace gui {

namespace {
// The panel's editor, or null when the driver has none (before the driver is set, or
// after it is gone). The panel itself is DRAWN elsewhere (gui::GraphPanelWidget, the
// dock's Graph tab); this widget keeps the editor's applications-side connections:
// the CHANNEL LIST (showGraphChannelMenu) and the KEY MENU (showGraphKeyMenu) are
// opened from here, and the panel's accessibility items reach them through this class
// too. Both read the editor HERE, at the moment they fire, rather than capturing one:
// a list can be open across a project change. The editor is the driver's either way.
ctrl::GraphEditor* graphEditorOrNull(ctrl::Driver* aDriver) {
    return aDriver ? aDriver->graphEditor() : nullptr;
}

// Whether a row's node is still one the live editor knows: the list's rows are built
// from exactly that set (GraphPanelModel.cpp's buildChannels walks aEditor.targets()),
// so a node the document has dropped since the list was opened - or one a project
// change took out of the editor's targets - is no longer in it. Only POINTERS are
// compared, never dereferenced, so a stale node cannot be touched by the test itself.
bool channelRowNodeAlive(const ctrl::GraphEditor* aEditor, core::ObjectNode* aNode) {
    return aEditor && aNode && aEditor->targets().contains(aNode);
}
}

//-------------------------------------------------------------------------------------------------
MainDisplayWidget::MainDisplayWidget(ViaPoint& aViaPoint, QWidget* aParent):
    QOpenGLWidget(aParent),
    mViaPoint(aViaPoint),
    mGLDeviceInfo(),
    mProject(),
    mGLRoot(),
    mGLContextAccessor(this),
    mDefaultVAO(),
    mFramebuffer(),
    mClippingFrame(),
    mDestinationTexturizer(),
    mTextureDrawer(),
    mPainterHandle(),
    mRenderingLock(),
    mRenderInfo(),
    mAbstractCursor(),
    mDriver(),
    mProjectTabBar(),
    mChannelPopup(nullptr),
    mTimeLine(),
    mTimeLineRangeSlot(),
    mBrushDrag(),
    mInput(*this),
    mPlayWindowConnection(),
    mViewportBackground(),
    mUsingTablet(false),
    mViewSetting(),
    mMeshPreviewTarget(),
    mCanvasMover(),
    mMovingCanvasByTool(false),
    mMovingCanvasByKey(false),
    mMovingCanvasByMiddleMouseButton(false),
    mDevicePixelRatio(1.0) {
    this->setObjectName(QStringLiteral("MainDisplayWidget"));
    this->setMouseTracking(true);
    // THE VIEWPORT IS ITS OWN NATIVE SURFACE, AND EVERY FRAME IT PAINTS REACHES THE SCREEN.
    //
    // As a texture child of the window (Qt's default) the viewport's frames are composed by the
    // window's RHI flush, and a frame whose only change is the VIEWPORT'S OWN content does not get
    // there: MEASURED 2026-12-09 on the brush-dial gate (sway headless + rootful Xwayland, device
    // asserted), with the Alt+RIGHT drag held the canvas painted every held sample - `AE_DIAL_TRACE`
    // showed paintEvent running with the live cursor and values, and the repaint manager logged a
    // full-window flush per frame - while the X server's picture of the window stayed on the press
    // frame (byte-identical captures, and `import -window root`, `import -window <id>` and
    // `xwd -id` all agreed). A frame whose SCENE changed (a pan, a wheel zoom) DID present, which
    // is why ordinary drawing looked right. As a native window the viewport owns its swap chain:
    // the same drag presents every frame and that gate is 21/21 (its readout blob at the pointer
    // measures 1,517 px). `WA_AlwaysStackOnTop`, `PartialUpdate` and a `glFinish` at the end of the
    // frame were tried and none of them presents.
    //
    // The cost is that a raster sibling cannot paint over this surface: the export window's modal
    // scrim stops at the canvas, so the artwork behind the export card keeps full brightness (see
    // the note on MainWindow's ModalScrim). Nothing else in the window overlaps the viewport.
    this->setAttribute(Qt::WA_NativeWindow);
    mStrokeFrame.setSingleShot(true);
    mStrokeFrame.setInterval(16);
    connect(&mStrokeFrame, &QTimer::timeout, this, [this] { updateRender(); });

    this->setAutoFillBackground(false); // avoid autofill on QPainter::begin()

    // THE VIEWPORT TAKES THE KEYBOARD BACK ON A PRESS.
    //
    // Qt::NoFocus was the default here (QWidget's), and it made the keyboard a
    // one-way door: once the inspector's Qt Quick scene held focus, a click on the
    // artwork moved nothing, so every rebindable command stayed with the panel - and
    // Ctrl+Z with it (see KeyForwardingQuickWidget in PropertyWidget.cpp for the
    // other half of that fix). The timeline surface uses Qt::ClickFocus for exactly
    // this reason: it is the widget the document's own gestures live in, so a press
    // there must make it the focus widget again. ClickFocus, not StrongFocus: Tab
    // traversal must not start landing on the canvas. Nothing depended on the old
    // policy - this widget's keyPressEvent ignores its events, so the window's key
    // map still receives every key pressed over the artwork.
    this->setFocusPolicy(Qt::ClickFocus);

    // key binding
    if (mViaPoint.keyCommandMap()) {
        // move canvas
        {
            auto key = mViaPoint.keyCommandMap()->get(QStringLiteral("MoveCanvas"));
            if (key) {
                key->addListener(
                    [=]() {
                        mAbstractCursor.suspendEvent([=]() { updateCursor(); });
                        mMovingCanvasByKey = true;
                        applyCanvasMoverDragMode();
                    },
                    [=]() {
                        mMovingCanvasByKey = false;
                        applyCanvasMoverDragMode();
                        mAbstractCursor.resumeEvent();
                    }
                );
            }
        }

        // rotate canvas
        {
            auto key = mViaPoint.keyCommandMap()->get(QStringLiteral("RotateCanvas"));
            if (key) {
                key->addListener(
                    [=]() {
                        mAbstractCursor.suspendEvent([=]() { updateCursor(); });
                        mCanvasMover.setDragAndRotate(true);
                    },
                    [=]() {
                        mCanvasMover.setDragAndRotate(false);
                        mAbstractCursor.resumeEvent();
                    }
                );
            }
        }

        // rotate canvas clockwise
        {
            auto key = mViaPoint.keyCommandMap()->get(QStringLiteral("RotateCanvas15Clockwise"));
            if (key) {

                key->addListener([=]() {
                    mCanvasMover.rotate(qDegreesToRadians(15.0f));
                    noteViewNavigated();
                    requestFrame();
                });
            }
        }

        // rotate canvas anti-clockwise
        {
            auto key = mViaPoint.keyCommandMap()->get(QStringLiteral("RotateCanvas15AntiClockwise"));
            if (key) {

                key->addListener([=]() {
                    mCanvasMover.rotate(qDegreesToRadians(-15.0f));
                    noteViewNavigated();
                    requestFrame();
                });
            }
        }

        // reset canvas angle
        {
            auto key = mViaPoint.keyCommandMap()->get(QStringLiteral("ResetCanvasAngle"));
            if (key) {
                key->addListener([=]() {
                    mViaPoint.mainViewSetting().resetRotateView = true;
                    onViewSettingChanged(mViaPoint.mainViewSetting());
                    mViaPoint.mainViewSetting().resetRotateView = false;
                });
            }
        }
    }
}

// THE GL OBJECTS ARE RELEASED WHILE THE CONTEXT IS STILL CURRENT. A QOpenGLWidget
// drops its context when it is HIDDEN, and a window-manager close hides this widget
// before MainWindow's destructor runs - so the last moment with a usable context is the
// close itself (MainWindow::closeEvent calls this), not this object's destruction.
// MEASURED at the destructor of a quit that had already closed the window:
// `context() == nullptr`, `QOpenGLContext::currentContext() == nullptr`, and the
// stale gl::Global table still pointing into the destroyed context's functions object -
// `gl::Texture::destroy` then called 0xffffffffffffffff and the process died with
// SIGSEGV after Main.cpp printed "clearing main window".
//
// IDEMPOTENT, because both callers exist: closeEvent for the ordinary quit, and this
// destructor for a teardown that never closed the window (a quit() from a command, or a
// window destroyed while still visible, where the context IS alive here).
void MainDisplayWidget::releaseGLResources() {
    if (mGLReleased) {
        return;
    }
    mGLReleased = true;
    // A hidden QOpenGLWidget has no context at all, and makeCurrent() on it would be a
    // no-op: the objects are dropped either way, they just cannot be DELETED through a
    // driver call.
    const bool hasContext = context() != nullptr;
    if (hasContext) {
        makeCurrent();
    }
    mPainterHandle.reset();
    mTextureDrawer.reset();
    mScenePicker.reset();
    mDestinationTexturizer.reset();
    mClippingFrame.reset();
    mFilterFrame.reset();
    mFramebuffer.reset();
    mDefaultVAO.reset();
    if (hasContext) {
        doneCurrent();
    }

    gl::DeviceInfo::setInstance(nullptr);
    gl::Global::clearFunctions();
}

MainDisplayWidget::~MainDisplayWidget() { releaseGLResources(); }

void MainDisplayWidget::setProject(core::Project* aProject) {
    mMeshPreviewTarget.reset();
    mPickPressValid = false;
    mProject.reset();
    // An auto-fit belongs to the project that asked for it. The new project's
    // own resetCamera (the open/new paths call it) sets a fresh one.
    mCameraAutoFit = false;

    mRenderInfo = nullptr;
    mAbstractCursor = core::AbstractCursor();

    if (aProject) {
        mProject = aProject->pointee();
        mRenderInfo = &(static_cast<ProjectHook*>(mProject->hook())->renderInfo());
        mRenderInfo->camera.setDevicePixelRatio(this->devicePixelRatioF());
        mRenderInfo->camera.setScreenSize(this->size());
        mRenderInfo->camera.setImageSize(mProject->attribute().imageSize());
        mCanvasMover.setCamera(&(mRenderInfo->camera));
    }

    requestFrame();
}

void MainDisplayWidget::setDriver(ctrl::Driver* aDriver) {
    mMeshPreviewTarget.reset();
    mDriver = aDriver;

    // The driver owns the graph editor (and is created per project), so a NEW
    // driver is a new panel with no shared state: hand it the timeline's selection
    // and frame window here, which is also the moment a project's timeline is set
    // up (MainWindow::resetProjectRefs sets the timeline before it sets the
    // driver).
    syncGraphPanelSharedState();
}

void MainDisplayWidget::setTimeLineWidget(TimeLineWidget* aTimeLine) {
    if (mTimeLine == aTimeLine)
        return;

    if (mTimeLine) {
        mTimeLine->onViewRangeChanged.disconnect(mTimeLineRangeSlot);
        QObject::disconnect(mPlayWindowConnection);
    }

    mTimeLine = aTimeLine;
    mPlayWindowConnection = QMetaObject::Connection();

    if (mTimeLine) {
        mTimeLineRangeSlot =
            mTimeLine->onViewRangeChanged.connect(this, &MainDisplayWidget::syncGraphPanelSharedState);
        // THE TEMPORARY PLAYBACK WINDOW: the timeline's ruler gesture is not a frame
        // move and not a view-range change (a shift-drag can set a window and leave
        // both alone), so its own signal is what keeps the graph's overlay in step.
        // The surface is the widget's only TimeLineEditorWidget, the same lookup the
        // background menu uses.
        if (auto* surface = mTimeLine->findChild<TimeLineEditorWidget*>()) {
            mPlayWindowConnection =
                connect(surface, &TimeLineEditorWidget::playWindowChanged,
                        this, &MainDisplayWidget::syncGraphPanelSharedState);
        }
    }

    syncGraphPanelSharedState();
}

void MainDisplayWidget::syncGraphPanelSharedState() {
    ctrl::GraphEditor* editor = graphEditorOrNull(mDriver);
    if (!editor)
        return; // no panel yet (no driver, so no editor): nothing to hand it to

    ctrl::TimeLineEditor* timelineEditor = mTimeLine ? mTimeLine->editor() : nullptr;
    // THE RULER BAND'S SEEK is the timeline's own gesture: the graph hands its band's
    // frame to this same setter, so a press in either view's ruler moves ONE frame -
    // the project's - and both rulers' playheads follow it.
    if (timelineEditor) {
        editor->setFrameSeekDelegate([this](core::Frame aFrame) {
            if (mTimeLine)
                mTimeLine->setFrame(aFrame);
        });
        // THE RULER BAND'S SHIFT GESTURE is the SAME temporary playback window the
        // timeline's ruler defines: the graph hands its band's three steps to the
        // timeline widget, which applies them through the surface (which emits
        // playWindowChanged, the very notification below that pushes the window back
        // into this editor). So a Shift-drag in either ruler moves ONE window, and the
        // panel's overlay follows it on the same pass.
        editor->setPlayWindowDelegate(
            [this](ctrl::TimeLineEditor::PlayWindowStep aStep, core::Frame aFrame) {
                if (mTimeLine)
                    mTimeLine->updatePlayWindow(aStep, aFrame);
            }
        );
    }
    if (!mTimeLine || !timelineEditor) {
        // No timeline attached: the panel owns its frame axis and its selection
        // (its own private instance of the same set), which is the state the unit
        // tests drive it in.
        editor->clearFrameAxis();
        editor->setSelectionSource(nullptr);
        // No timeline, no temporary playback window: its window is the timeline's
        // state, and a detached panel must not keep drawing a stale one.
        editor->setPlayWindow(ctrl::TimeLineEditor::PlayWindow());
        // The panel draws that state, and it is a widget of its own.
        this->refreshGraphPanel();
        return;
    }

    // ONE selection: the panel writes the timeline's live set, which is what the
    // timeline renders its highlights from and what its own gestures (and its
    // Delete, its key menu) read - so a key selected in either view is
    // selected and highlighted in both.
    editor->setSelectionSource(&timelineEditor->selection());

    // ONE temporary playback window: the ruler gesture's window is the timeline's
    // state, and the panel's ruler overlays the same band, brackets and pills and
    // recesses by the same ACTIVE range (the window while it is active). Pushing it
    // as a VALUE means the graph's editor also derives the recession basis from the
    // project range through ctrl::GraphEditor::activeRange(), so the two views cannot
    // disagree about which frames are "outside".
    editor->setPlayWindow(timelineEditor->playWindow());

    // ONE frame window, pushed as VALUES: the frames the timeline is showing.
    // The panel maps them onto its own plot; it never fits, zooms or pans its own
    // X while this is in force, and the two gestures below send the horizontal
    // half of a wheel or a pan back HERE, so the panel scrolls and zooms the
    // timeline instead of drifting beside it. A sub-pixel pan therefore moves the
    // timeline, its new window comes back through onViewRangeChanged -> this
    // method, and the panel's X follows: one window, one owner.
    editor->setFrameGestureDelegates(
        [this](double aFrameDelta) {
            if (mTimeLine)
                mTimeLine->scrollFramesBy(aFrameDelta);
        },
        [this](int aWheelDelta, double aAnchorFrame) {
            if (mTimeLine)
                mTimeLine->zoomFramesAbout(aWheelDelta, aAnchorFrame);
        }
    );

    // The window itself: fractional frames, because that is what the timeline's
    // content-pixel viewport is. A whole-frame carrier (util::Range) made every pan
    // land on a frame and left the panel's zoom unable to hold its anchor.
    double lo = 0.0;
    double hi = 0.0;
    mTimeLine->visibleFrameWindow(lo, hi);
    if (hi > lo)
        editor->setFrameWindow(lo, hi);

    // The panel draws that window, so its own frame is now stale. TWO SURFACES READ
    // THIS STATE: the viewport (which no longer draws the panel) and the dock's Graph
    // page, which does - and that page is a QOpenGLWidget of its own, so the viewport's
    // update() does not paint it. This is the call that keeps the header's zoom and fit
    // buttons honest: they drive the timeline's view transform (TimeLineWidget::
    // zoomFramesAbout/scrollFramesBy), the new window comes back through
    // onViewRangeChanged -> HERE, and the page is asked for its frame.
    // the timeline's view changed under the panel: the viewport's own frame is not affected, so the
    // pan frame axis moving does not invalidate the canvas - only the docked page is repainted
    this->refreshGraphPanel();
}

void MainDisplayWidget::refreshGraphPanel() {
    // The dock's Graph page, found through the window (this widget is the viewport and
    // holds no reference to the dock, exactly as gui::GraphPanelWidget finds this one
    // for its own menus). It is one widget per window, and a no-op elsewhere: with no
    // dock (a harness) there is nothing to ask, and the request is dropped.
    if (QWidget* top = this->window()) {
        if (auto* panel = top->findChild<GraphPanelWidget*>())
            panel->refresh();
    }
}

bool MainDisplayWidget::showGraphKeyMenu(const core::TimeLineEvent::Target& aPressedKey, const QPoint& aGlobalPos) {
    if (!mTimeLine)
        return false; // no timeline to open its menu from (and no document to act on)

    // THE TIMELINE'S OWN MENU, opened where the press was: the panel maps its own
    // pointer to a screen position (QWidget::mapToGlobal) and that is what arrives
    // here, because the two widgets are siblings - this widget cannot map a point out
    // of the panel's space, and mapping one INTO its own space would put the menu
    // wherever the two widgets' origins happen to differ by. Which keys the menu acts
    // on, and whether the pressed one is lent to it, is the timeline's rule and stays
    // there (TimeLineWidget::openKeyMenu).
    return mTimeLine->openKeyMenu(aPressedKey, aGlobalPos);
}

bool MainDisplayWidget::showGraphHandleMenu(
    const ctrl::GraphEditor::ContextTarget& aTarget, const QPoint& aGlobalPos
) {
    ctrl::GraphEditor* editor = graphEditorOrNull(mDriver);
    if (!editor || aTarget.kind != ctrl::GraphEditor::ContextTarget::Kind_Handle)
        return false; // no panel, or the point names no handle: no handle menu

    // THE HANDLE'S OWN MENU, and it says WHICH SIDE it is about: a key owns two
    // tangents, and "Free" alone would not tell the user (or the undo history)
    // which one the entry changes. The section header names the owner side; the
    // entries are the five modes, with the one the side reads now checked.
    QMenu menu(this);
    menu.addSection(
        aTarget.handle == 1 ? tr("Incoming handle") : tr("Outgoing handle")
    );

    for (int i = util::Easing::HandleMode_Free; i < util::Easing::HandleMode_TERM; ++i) {
        const auto mode = static_cast<util::Easing::HandleMode>(i);
        QAction* action = menu.addAction(util::Easing::getHandleModeName(mode));
        action->setCheckable(true);
        action->setChecked(aTarget.mode == mode);
        // The editor applies ONE side of ONE segment as ONE undo step, named for
        // the side and the mode (ctrl::GraphEditor::setHandleMode). The document
        // notification is what repaints the panel and the timeline; repainting
        // here too is what makes the change visible the moment the menu closes
        // when the page had no other reason to redraw.
        action->connect(action, &QAction::triggered, this, [this, editor, aTarget, mode]() {
            editor->setHandleMode(aTarget, mode);
            requestFrame();
            this->refreshGraphPanel();
        });
    }

    menu.exec(aGlobalPos);
    return true;
}

bool MainDisplayWidget::showGraphBackgroundMenu(const QPoint& aGlobalPos) {
    if (!mTimeLine)
        return false; // no timeline: its menu is the one there is

    // THE TIMELINE'S OWN SURFACE, found through the widget MainWindow wired in (the
    // inner editor is that widget's only TimeLineEditorWidget). It is hidden while the
    // dock's Graph tab is current, which is exactly when this route is used: the menu
    // reads the editor and the shared selection, not the visible pixels.
    auto* surface = mTimeLine->findChild<TimeLineEditorWidget*>();
    if (!surface)
        return false;

    // THE SAME ITEMS a right-click on empty timeline space offers (buildKeyMenu over
    // the shared selection), opened at the pointer, plus the graph's own "Fit graph".
    // The surface does NOT hit-test the timeline's lanes with this widget's pixels:
    // the panel and the timeline are two different geometries, and reading one as the
    // other named a key of whatever row those pixels happened to land in - the reason
    // a menu's actions could edit a key the user was not looking at.
    //
    // "Fit graph" is the panel's explicit fit (ctrl::GraphEditor::fitAll), the action
    // the plot's double-click used to run and now the ONLY place the panel offers it.
    return surface->openBackgroundMenu(
        aGlobalPos, tr("Fit graph"), [this]() {
            if (ctrl::GraphEditor* editor = graphEditorOrNull(mDriver)) {
                editor->fitAll();
                requestFrame();
                this->refreshGraphPanel();
            }
        }
    );
}

void MainDisplayWidget::showGraphChannelMenu(const QVector<PanelChannelRow>& aRows, const QPoint& aWidgetPos) {
    if (aRows.isEmpty())
        return; // no channels: no list to show

    // ONE LIST, built fresh from the rows the panel's model published for the frame
    // the header's button was pressed in, and REUSED for the life of this widget: the
    // popup is a child of this one (so it dies with it) and hiding it on an outside
    // click leaves it ready to show again, while a QMenu-style WA_DeleteOnClose would
    // leak under a plain Qt::Popup (Qt's own dismissal HIDES a popup; it does not
    // close it). The rows are re-set on every open, so the state can never be stale.
    //
    // THE WIDGET IS gui::GraphChannelPopup, NOT A QMenu: the design's list has 22px
    // rows, an 8px swatch-to-name gap and 10px group titles at the swatch's own
    // padding, and none of those are reachable through gui::AppStyle's menu metrics
    // (24px rows, an icon margin and a QSS item padding). The row DATA is the panel
    // model's own (gui::PanelChannelRow), so the list, the curves and the timeline's
    // keys still name one channel one way.
    if (!mChannelPopup) {
        mChannelPopup = new GraphChannelPopup(this);

        // THE ROW'S ONE ACTION is its channel's visibility switch - the swatch beside
        // it IS its colour key, filled while the channel is shown and hollow while it
        // is hidden. The editor is read from the DRIVER at the moment the row is hit,
        // not captured: the list can be open across a project change, and the driver is
        // what owns the live editor. The popup hands back the row with its NEW
        // visibility (it flipped its own copy already, which is why the swatch follows
        // the click); a false answer means the row names a node the document no longer
        // holds, and the list closes rather than writing through it.
        mChannelPopup->onRowToggled = [this](const PanelChannelRow& aRow) {
            ctrl::GraphEditor* editor = graphEditorOrNull(mDriver);
            if (!channelRowNodeAlive(editor, aRow.node))
                return false; // the node is not one the live editor holds any more
            editor->setChannelVisible(*aRow.node, aRow.channel, aRow.visible);
            requestFrame();
            this->refreshGraphPanel();
            return true;
        };

        // HIGHLIGHTING A ROW FOCUSES ITS CHANNEL - the other half of what the list is
        // for ("the row itself focuses the type"): the panel then draws that channel's
        // tangent handles and the panel's own summary names it. Hover, not activation,
        // because activation is already spent on the visibility switch. The DOCKED
        // panel is the surface that has to show it, hence the panel refresh beside the
        // viewport's.
        mChannelPopup->onRowHovered = [this](const PanelChannelRow& aRow) {
            ctrl::GraphEditor* editor = graphEditorOrNull(mDriver);
            if (!channelRowNodeAlive(editor, aRow.node))
                return; // the node is not one the live editor holds any more
            editor->setFocusedChannel(*aRow.node, aRow.channel);
            this->refreshGraphPanel();
        };
    }

    mChannelPopup->setRows(aRows);

    // aWidgetPos is the ANCHOR's bottom-right corner in this widget's coordinates: the
    // list opens just under it, right-aligned to it, which is where the dock header's
    // channels button sits.
    mChannelPopup->openAt(this->mapToGlobal(aWidgetPos));
}

void MainDisplayWidget::resetCamera() {
    if (!mRenderInfo) {
        return;
    }
    // THE FIT MAY BE COMPUTED BEFORE THE WINDOW HAS BEEN LAID OUT. Opening a
    // project from the command line (or a file association) happens before the
    // event loop delivers the window's geometry, so this widget still has its
    // pre-layout size; a fit to that size leaves the artwork tiny in a corner.
    // Fit now for anything that reads the camera before the first frame, and keep
    // re-fitting on every resize until the user navigates: the final geometry can
    // arrive after the first paint, so "once at the next paint" is a race.
    mCameraAutoFit = true;
    applyCameraFit();
}

void MainDisplayWidget::applyCameraFit() {
    if (!mRenderInfo) {
        return;
    }
    auto& camera = mRenderInfo->camera;
    const QSize scrSize = this->size();
    const QSize imgSize = camera.imageSize();
    // Keep the camera's own size in step: the center is in screen pixels, and a
    // paint can reach here after the widget grew but before the next resizeGL.
    camera.setScreenSize(scrSize);
    camera.setCenter(QVector2D(scrSize.width() * 0.5f, scrSize.height() * 0.5f));
    if (scrSize.width() > 0 && scrSize.height() > 0 && imgSize.width() > 0 && imgSize.height() > 0) {
        const float scaleX = (float)scrSize.width() / imgSize.width();
        const float scaleY = (float)scrSize.height() / imgSize.height();
        camera.setScale(scaleX < scaleY ? scaleX : scaleY);
    }

    if (qEnvironmentVariableIsSet("AE_CAMERA_DEBUG")) {
        qDebug(
            "camera fit: widget %dx%d image %dx%d scale %.5f center %.2f,%.2f auto=%d",
            scrSize.width(), scrSize.height(), imgSize.width(), imgSize.height(), camera.scale(),
            camera.center().x(), camera.center().y(), int(mCameraAutoFit)
        );
    }

    mCanvasMover.setCamera(&camera);
}

void MainDisplayWidget::setProjectTabBar(ProjectTabBar* aTabBar) { mProjectTabBar = aTabBar; }

void MainDisplayWidget::setMeshPreviewTarget(core::ObjectNode* aNode) {
    core::ObjectNode* next = aNode;
    if (mMeshPreviewTarget.get() == next)
        return;
    if (next)
        mMeshPreviewTarget = next->pointee();
    else
        mMeshPreviewTarget.reset();
    requestFrame();
}

void MainDisplayWidget::setViewportBackground(const QColor& aColor) {
    if (mViewportBackground != aColor) {
        mViewportBackground = aColor;
        requestFrame();
    }
}

bool MainDisplayWidget::brushToolActive() const {
    if (!mDriver || !mDialSource)
        return false;
    if (mToolType == ctrl::ToolType_Cursor)
        return false;
    // The tools dock owns which modes have a brush (their rows are visible
    // there). Consulting the active brush instead of the tool's category keeps
    // the dial out of modes like FFD Move vertex, whose tool has a brush
    // parameter but no brush gesture and no brush rows.
    return mDialSource().brush != nullptr;
}

void MainDisplayWidget::updateRender() { this->update(); }

void MainDisplayWidget::initializeGL() {
    if (!this->context()->isValid()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Invalid opengl context."), QStringLiteral(""));
    }
    // check version
    {
        auto version = this->format().version();
        // fallback
        if (version < gl::Global::kVersion) {
            const QString v = QString::fromUtf8(
                reinterpret_cast<const char*>(this->context()->functions()->glGetString(GL_VERSION)));
            version = {v.at(0).digitValue(), v.at(2).digitValue()};
            if (version < gl::Global::kVersion) {
                // we ball
                QMessageBox::warning(this, QStringLiteral("OpenGL version check fail"), QStringLiteral("The minimum OpenGL version for AnimeEffects is ")
                    + QString::number(gl::Global::kVersion.first) + QStringLiteral(".") + QString::number(gl::Global::kVersion.second) +
                    QStringLiteral(" but we have detected version ") + QString::number(this->format().version().first) + QStringLiteral(".")
                    + QString::number(this->format().version().second)
                    + QStringLiteral(". AnimeEffects will attempt to run regardless but the app may "
                                     "crash unexpectedly."));
                version = {gl::Global::kVersion};
            }
        }
        if (version < gl::Global::kVersion) {
            auto obtainedVersion = QString::number(version.first) + QStringLiteral(".") + QString::number(version.second);
            auto requiredVersion =
                QString::number(gl::Global::kVersion.first) + QStringLiteral(".") + QString::number(gl::Global::kVersion.second);
            XC_FATAL_ERROR(
                QStringLiteral("OpenGL Error"),
                QStringLiteral("Failed to get the correct OpenGL version.\n"
                        "The obtained version is %1,\n"
                        "but the required version is %2.")
                    .arg(obtainedVersion)
                    .arg(requiredVersion),
                QStringLiteral("")
            );
        }
    }
    // initialize opengl functions
    auto functions = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(this->context());
    if (!functions) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to get opengl functions."), QStringLiteral(""));
    }
    if (!functions->initializeOpenGLFunctions()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to initialize opengl functions."), QStringLiteral(""));
    }

    // setup global info
    gl::Global::setContext(*this);
    gl::Global::setFunctions(*functions);

    // setup gl root
    mGLRoot.setContextAccessor(mGLContextAccessor);
    mGLRoot.setFunctions(*functions);

    // initialize opengl device info
    mGLDeviceInfo.load();
    gl::DeviceInfo::setInstance(&mGLDeviceInfo);
    mViaPoint.setGLDeviceInfo(mGLDeviceInfo);

#ifdef USE_GL_CORE_PROFILE
    // initialize default vao
    mDefaultVAO.reset(new gl::VertexArrayObject());
    mDefaultVAO->bind(); // keep binding
#endif

    mDevicePixelRatio = this->devicePixelRatioF();

    // create framebuffer for display
    mFramebuffer.reset(new QOpenGLFramebufferObject(deviceSize()));

    // the canvas pick's crop targets, with this context current
    mScenePicker.reset(new core::ScenePicker());

    // create clipping buffer
    mClippingFrame.reset(new core::ClippingFrame());
    mClippingFrame->resize(deviceSize());

    // create filter frame for folder composite filters
    mFilterFrame.reset(new core::FilterFrame());
    mFilterFrame->resize(deviceSize());

    // create texturizer for destination colors of the framebuffer
    mDestinationTexturizer.reset(new core::DestinationTexturizer());
    mDestinationTexturizer->resize(deviceSize());

    // create texture drawer for copying framebuffer to display
    mTextureDrawer.reset(new gl::EasyTextureDrawer());
    if (!mTextureDrawer->init()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to initialize texture drawer."), QStringLiteral(""));
    }

    mPainterHandle.reset(new ctrl::PainterHandle());

    GL_CHECK_ERROR();
}

void MainDisplayWidget::paintEvent(QPaintEvent* aEvent) {
    // try lock rendering!!
    if (!mRenderingLock.tryLockForRead())
        return;
    util::Finally unlocker([=]() { this->mRenderingLock.unlock(); });


    // THE FRAME'S DUTIES, IN ORDER: feed the held pointer sample to the gesture that owns it, let the
    // editor run the work it deferred to this frame, announce the mask's damage, then blend ONCE.
    // An input handler never blends, never renders and never forces a paint.
    if (mDriver) {
        mInput.frameTick();
        // the brush's queued work lands here, EVERY frame, whether or not a blend is pending
        mDriver->frameTick();
        if (ctrl::MaskEditor* editor = mDriver->maskEditor())
            editor->announcePendingPaint();
        mDriver->flushPendingBlend();
    }

    QOpenGLWidget::paintEvent(aEvent);

    QPainter* painter = mPainterHandle->begin(*this);
    painter->setRenderHint(QPainter::Antialiasing);

    // THE DIAL IS THE ONE FACT THE TOOLS READ ABOUT THE CURSOR (core::RenderInfo::brushDial): while
    // it is live the ring shows the hard core instead of the footprint (ctrl/BrushRing.h), so the
    // artist never sees the two rings together - the report this replaces.
    if (mRenderInfo)
        mRenderInfo->brushDial = mBrushDrag.isActive();

    // THE RESIZE PREVIEW: THE BRUSH'S OWN FALLOFF, PINNED AT THE POINT THE GESTURE BEGAN - a
    // resize is a dial, so the disc grows in place and its centre never moves. The pointer feeds
    // only the numeric readout below (mBrushDrag.cursor()); drawing the disc there instead made the
    // ring a second cursor and hid the point the size would apply at, which is the regression this
    // line and the comment on ctrl::BrushDrag::origin() exist to keep out (Sunder pins it the same
    // way; see that comment for what the three trees do and do not share). Its coverage IS the
    // brush's alpha (the ink is opaque), which is what makes a soft brush show a soft rim, and the
    // numbers say how much. The disc and the core ring are the pair the gesture shows; the
    // footprint ring is what it replaces.
    if (mBrushDrag.isActive() && mDialSource && mRenderInfo) {
        if (const ctrl::BrushParam* brush = mDialSource().brush) {
            const float radius = mRenderInfo->camera.toScreenLength(brush->radius);
            ctrl::paintBrushTip(
                *painter, mBrushDrag.origin(), radius, brush->hardness, QColor(232, 62, 62)
            );
            const QString text = QStringLiteral("Size %1   Hardness %2")
                                     .arg(int(std::lround(brush->radius)))
                                     .arg(int(std::lround(brush->hardness * 100.0f)));
            const QFontMetrics metrics(painter->font());
            // the READOUT follows the hand; the disc above does not
            const QPointF at = mBrushDrag.cursor() + QPointF(16.0, 6.0);
            const QRectF box(at, QSizeF(metrics.horizontalAdvance(text) + 12.0,
                                        metrics.height() + 6.0));
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(23, 23, 23, 216));
            painter->drawRect(box);
            painter->setPen(QColor(245, 245, 245));
            painter->setBrush(QColor(245, 245, 245));
            painter->drawText(box.adjusted(6.0, 0.0, -6.0, 0.0), Qt::AlignCenter, text);
        }
    }

    if (mDriver) {
        XC_PTR_ASSERT(mRenderInfo);
        mDriver->renderQt(*mRenderInfo, *painter);
        GL_CHECK_ERROR();
    }
    // we must call end function
    mPainterHandle->end();
}

void MainDisplayWidget::paintGL() {
    // AE_FRAME_STATS: one line per painted frame, opened before any layer draws and
    // closed on the way out - a frame that draws nothing still writes its line. The
    // size is the framebuffer's DEVICE-pixel grid, the one the draws count in.
    const QSize frameSize = deviceSize();
    gl::FrameStats& frameStats = gl::FrameStats::instance();
    frameStats.beginFrame();

    gl::Global::Functions& ggl = gl::Global::functions();

    // clear clipping
    mClippingFrame->clearTexture();
    mClippingFrame->resetClippingId();
    GL_CHECK_ERROR();

    mDestinationTexturizer->clearTexture();
    GL_CHECK_ERROR();

    mFilterFrame->clearAll();
    GL_CHECK_ERROR();

    if (!mFramebuffer->bind()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to bind framebuffer."), QStringLiteral(""));
    }

    // setup
    gl::Util::setViewportAsActualPixels(deviceSize());
    // THE FLOOR IS CLEARED EVERYWHERE, EVEN IN A BANDED FRAME: a layer's composite BLENDS onto the
    // floor, so a band that cleared only itself composited the new content over the PREVIOUS frame's
    // ink at the band's boundary (measured as two brighter 1px columns at the field's edges).
    gl::Util::clearColorBuffer(mViewportBackground.redF(), mViewportBackground.greenF(), mViewportBackground.blueF(), 1.0f);
    gl::Util::resetRenderState();
    GL_CHECK_ERROR();

    // setup renderinfo
    if (mProject) {
        XC_PTR_ASSERT(mRenderInfo);
        mRenderInfo->time = mProject->currentTimeInfo();
        mRenderInfo->framebuffer = mFramebuffer->handle();
        mRenderInfo->dest = mFramebuffer->texture();
        mRenderInfo->isGrid = false;
        mRenderInfo->nonPosed = false;
        mRenderInfo->clippingId = 0;
        mRenderInfo->clippingFrame = mClippingFrame.data();
        mRenderInfo->destTexturizer = mDestinationTexturizer.data();
        mRenderInfo->filterFrame = mFilterFrame.data();
        mRenderInfo->opacityScale = 1.0f;

        // THE MASK PREVIEW: while the Mask tool is up, the field it paints is drawn as
        // a tint over its target's content (the tint is the deviation from the
        // channel's neutral value, so unpainted areas stay clean).
        mRenderInfo->maskPreview = nullptr;
        mRenderInfo->maskPreviewKey = nullptr;
        mRenderInfo->maskPreviewTarget = nullptr;
        if (mDriver) {
            if (ctrl::MaskEditor* editor = mDriver->maskEditor()) {
                mRenderInfo->maskPreview = editor->previewMask();
                mRenderInfo->maskPreviewKey = editor->previewMaskKey();
                if (mRenderInfo->maskPreview || mRenderInfo->maskPreviewKey) {
                    mRenderInfo->maskPreviewTarget = editor->previewTarget();
                    // the same rubylith the thumbnail and the tree chip use
                    // 0.6, not 0.45: over pale artwork a 45% wash reads as the art's own
                    // colour (measured: a rubylith disc over a character's blush was
                    // indistinguishable from the blush), and a mask overlay has to be
                    // unmistakable while you paint it
                    mRenderInfo->maskPreviewColor =
                        QColor(theme::Colors::current().danger.red(),
                               theme::Colors::current().danger.green(),
                               theme::Colors::current().danger.blue(), 153);
                }
            }
        }
        XC_ASSERT(mRenderInfo->framebuffer != 0);
        XC_ASSERT(mRenderInfo->dest != 0);
        mRenderInfo->camera.setFlip(mViewSetting.flipCanvas);
    }

    if (mDriver) {
        XC_PTR_ASSERT(mRenderInfo);
        // The transient spacing preview wins over the persistent view toggle:
        // it is the field's own "show me this node's mesh" request. If the
        // persistent toggle is on a different target, one overlay is enough.
        auto gridTarget = mMeshPreviewTarget.get();
        if (!gridTarget && mViewSetting.showLayerMesh)
            gridTarget = mDriver->currentTarget();
        mDriver->renderGL(*mRenderInfo, gridTarget);
        GL_CHECK_ERROR();
    }

    // the mattes' CPU footprint for the frame line: the fields this frame blended plus the
    // pyramids their page fills read (the walk is guarded by the counter, see maskRamBytes)
    if (mProject && frameStats.enabled())
        frameStats.maskFieldBytes(mProject->objectTree().maskRamBytes());

    // AE_FRAMEBUFFER_DUMP=<prefix>: the SCENE surface, read while it is bound and just rendered. A
    // timer callback cannot do this (no current context -> black) and grabFramebuffer() comes back
    // sheared on a fractional DPR, so this is the only reliable point.
    if (qEnvironmentVariableIsSet("AE_FRAMEBUFFER_DUMP")) {
        static const QString prefix = qEnvironmentVariable("AE_FRAMEBUFFER_DUMP");
        static bool prepared = false;
        if (!prepared) {
            QDir().mkpath(QFileInfo(prefix).absolutePath());
            prepared = true;
        }
        static int frame = 0;
        const int index = frame++;
        if (index < 6 || index % 15 == 0) {
            const QImage image = mFramebuffer->toImage();
            image.save(QStringLiteral("%1-%2.png").arg(prefix).arg(index % 24));
        }
    }

    if (!mFramebuffer->release()) {
        XC_FATAL_ERROR(QStringLiteral("OpenGL Error"), QStringLiteral("Failed to unbind framebuffer."), QStringLiteral(""));
    }

    ggl.glBindFramebuffer(GL_FRAMEBUFFER, this->defaultFramebufferObject());

    if (mViewSetting.cutImagesByTheFrame && mProject) {
        XC_PTR_ASSERT(mRenderInfo);
        gl::Util::clearColorBuffer(mViewportBackground.redF(), mViewportBackground.greenF(), mViewportBackground.blueF(), 1.0f);

        auto imageQuad = mRenderInfo->camera.screenImageQuadangle();
        const QSize screenSize = mRenderInfo->camera.screenSize();

        mTextureDrawer->draw(mFramebuffer->texture(), imageQuad, screenSize, imageQuad, screenSize);
    } else {
        mTextureDrawer->draw(mFramebuffer->texture());
    }


    ggl.glFlush();
    GL_CHECK_ERROR();

    frameStats.endFrame(frameSize.width(), frameSize.height());
}

// ---------------------------------------------------------------- gui::ViewportHost
//
// The input router's whole surface. Every method is one of the things the handlers used to do
// inline: the routing decisions live in gui::ViewportInput, the viewport only supplies services.

core::RenderInfo& MainDisplayWidget::renderInfo() { return *mRenderInfo; }
core::CameraInfo& MainDisplayWidget::camera() { return mRenderInfo->camera; }
core::AbstractCursor& MainDisplayWidget::cursor() { return mAbstractCursor; }
ctrl::MaskEditor* MainDisplayWidget::maskEditor() { return mDriver ? mDriver->maskEditor() : nullptr; }

void MainDisplayWidget::forwardModifiers(Qt::KeyboardModifiers aModifiers) {
    if (mDriver)
        mDriver->setGraphModifiers(aModifiers);
}

ctrl::ToolType MainDisplayWidget::toolType() const {
    // THE DRIVER IS THE TRUTH. A cached copy left the viewport reading an uninitialised value until
    // the first tool switch (measured: the band path saw tool=3473454).
    if (mDriver)
        return mDriver->toolType();
    return mToolType;
}

const ctrl::BrushParam* MainDisplayWidget::activeBrush() const {
    return (mDialSource && brushToolActive()) ? mDialSource().brush : nullptr;
}

void MainDisplayWidget::updateCursorNow() {
    updateCursor();
    // THE POINTER'S SHAPE IS DERIVED, NOT ASSIGNED AT EACH CALL SITE (gui/CanvasCursor.h): the
    // pan's hand outranks the tool, a toolkit affordance outranks the crosshair, and the canvas's
    // resting mark is the crosshair. See applyPointerShape for the three facts it reads.
    applyPointerShape();

    // the changed view is a frame: no scissoring, no published band (that path was measured not to
    // change the stroke's sample rate at all, see AGENTS.md)
    requestFrame();

    // the canvas pan rides on the same cursor: the camera only ever cares about the END state, so
    // one move per frame is exact for it as well
    if (mCanvasMover.updateByMove(
            mAbstractCursor.screenPos(),
            mAbstractCursor.screenVel(),
            mAbstractCursor.isPressedLeft(),
            mAbstractCursor.isPressedMiddle(),
            mAbstractCursor.isPressedRight()
        )) {
        // the CAMERA moved: every pixel is stale, so the frame is the whole surface
        noteViewNavigated();
        requestFrame();
    }
}

void MainDisplayWidget::applyPointerShape() {
    CanvasPointerShape state;
    // A PAN IS A DRAG IN FLIGHT ONLY WHILE ITS BUTTON IS DOWN (the Cursor tool's left, the middle
    // button, or Space held with the left one). The tool's own press used to be enough: any left
    // press on the canvas took the closed hand, so a brush stroke showed a hand instead of the
    // drawing mark - the same defect row 83 reports, one state further in.
    const bool left = mAbstractCursor.isPressedLeft();
    const bool middle = mAbstractCursor.isPressedMiddle();
    state.panArmed = mMovingCanvasByTool || mMovingCanvasByKey;
    state.panning = middle || (left && (mMovingCanvasByTool || mMovingCanvasByKey));
    // The SRT gizmo's handles are the one tool that names its own cursor: an edge that stretches is
    // a resize cursor and the rotation knob is a drawn glyph, neither of which the crosshair can
    // say. Away from its handles the editor answers the arrow, i.e. "no opinion", and the crosshair
    // is the answer (gui/CanvasCursor.h).
    if (mDriver)
        state.toolCursor = mDriver->cursor();

    const QCursor shape = canvasPointerCursor(state);
    // QWidget::cursor() is spelled out: this class overrides cursor() with the TOOL's cursor state
    // (gui::ViewportHost), and the widget's own platform cursor is a different thing.
    // A GLYPH cursor is a different PIXMAP every time (it is built per focus), so it is always
    // applied rather than compared by shape alone.
    if (QWidget::cursor().shape() != shape.shape() || shape.shape() == Qt::BitmapCursor)
        setCursor(shape);
}

void MainDisplayWidget::enterEvent(QEnterEvent* aEvent) {
    // the canvas's mark comes back with the pointer (leaveEvent handed the arrow to the shell)
    applyPointerShape();
    QOpenGLWidget::enterEvent(aEvent);
}

void MainDisplayWidget::leaveEvent(QEvent* aEvent) {
    // THE MARK IS THE VIEWPORT'S, NOT THE WINDOW'S. Over a dock, a panel, a menu or the frame the
    // pointer is the platform's again - the same rule Mica and Sunder apply - so leaving hands the
    // arrow back instead of leaving a crosshair over a slider. A live drag keeps its shape: Qt owns
    // the grab, the gesture is still the pointer's meaning, and a drag that crosses the window edge
    // must not flip to an arrow mid-stroke.
    if (!mAbstractCursor.isPressedLeft() && !mAbstractCursor.isPressedMiddle()
        && !mAbstractCursor.isPressedRight()) {
        unsetCursor();
    }
    QOpenGLWidget::leaveEvent(aEvent);
}

void MainDisplayWidget::requestFrame() { requestStrokeFrame(); }



void MainDisplayWidget::sampleMaskValue(float aValue) { onMaskValueSampled(aValue); }

void MainDisplayWidget::beginBrushDial(const QPointF& aPos) {
    if (!mRenderInfo || !mDialSource)
        return;
    // THE START VALUES ARE THE GESTURE'S ANCHOR (the dial accumulates its travel from them, and
    // Escape restores them), and the Size range is the panel's own, so the travel clamp agrees
    // with the field the artist reads.
    const BrushDialSource source = mDialSource();
    if (!source.brush)
        return;
    mBrushDrag.begin(
        aPos, double(mRenderInfo->camera.scale()), double(source.brush->radius),
        double(source.brush->hardness), source.radiusMin, source.radiusMax
    );
    // THE PRESS SHOWS THE DIAL. The disc, the readout and the tool's hard-core ring are all facts
    // about mBrushDrag, so they are painted by the next frame - and without this request there is
    // no next frame: a press repaints nothing by itself, and a movement inside the dead band
    // changes no value, so nothing else would ask for one either. The artist pressed the dial, so
    // the dial is on screen from the press.
    requestFrame();
}

void MainDisplayWidget::stepBrushDial(const QPointF& aPos) {
    // THE POINTER POSITION IS THE DIAL'S INPUT, NOT ITS CENTRE. This call changes the VALUES and
    // nothing else: the tool is deliberately NOT fed the sample (gui::ViewportInput applies a
    // Sampling::Latest gesture through the host, without feeding the tool), so the tool's own
    // cursor - and therefore the hard-core ring it draws at mCursorPos - stays where the gesture
    // began. Feeding the sample here would move that ring with the hand; the disc's centre
    // (origin()) and the ring's would then disagree, which is the defect this shape prevents.
    if (mBrushDrag.move(aPos))
        onBrushDialValues(mBrushDrag.radius(), mBrushDrag.hardness());
}

bool MainDisplayWidget::cancelBrushDial() {
    if (!mBrushDrag.isActive())
        return false;
    // ESCAPE RESTORES, IT DOES NOT UNDO: the dial writes the brush as it runs (the panel, the
    // preview and the readout all follow it), so the press's pair is emitted back and the gesture
    // ends. The release that follows commits nothing, because there is no gesture left.
    onBrushDialValues(mBrushDrag.startRadius(), mBrushDrag.startHardness());
    mBrushDrag.end();
    requestFrame(); // the preview, the core ring and the readout go with the gesture
    return true;
}

bool MainDisplayWidget::brushDialActive() const { return mBrushDrag.isActive(); }
void MainDisplayWidget::endBrushDial() {
    mBrushDrag.end();
    // ...and the RELEASE takes it away: the disc is not part of the artwork and must not survive
    // the gesture as a stale overlay (the release commits the value the drag reached).
    requestFrame();
}

QPoint MainDisplayWidget::mapToGlobal(const QPoint& aPos) { return QWidget::mapToGlobal(aPos); }

void MainDisplayWidget::setGrabCursor(bool aClosed) {
    // The latch is the fact (which button is down decides the pan's drag mode); the ARGUMENT is the
    // caller's intent and only ever repeats it, so the shape is derived from the cursor's own button
    // state - see applyPointerShape. That is what keeps a left press with a brush a crosshair
    // instead of a hand.
    (void)aClosed;
    if (mAbstractCursor.isPressedMiddle() != mMovingCanvasByMiddleMouseButton) {
        mMovingCanvasByMiddleMouseButton = mAbstractCursor.isPressedMiddle();
        applyCanvasMoverDragMode();
    }
    applyPointerShape();
}

void MainDisplayWidget::requestStrokeFrame() {
    // A DRAG ASKS FOR A FRAME; it does not paint. One request per 16ms keeps the loop free between
    // frames, which is the whole point: a handler that repaints per sample is what starves the queue.
    if (mStrokeFrame.isActive())
        return;
    mStrokeFrame.start();
}




void MainDisplayWidget::resizeGL(int w, int h) {
    // currrent device pixel ratio (Attention that it is variable.)
    mDevicePixelRatio = this->devicePixelRatioF();
    const QSize devSize(mDevicePixelRatio * w, mDevicePixelRatio * h); // device pixel size
    const QSize absSize(w, h); // abstract pixel size

    if (mRenderInfo) {
        mRenderInfo->camera.setDevicePixelRatio(mDevicePixelRatio);
        mRenderInfo->camera.setScreenSize(absSize);
        mCanvasMover.onScreenResized();
        // A project opened at startup is fitted before this widget has its final
        // geometry; every resize keeps it fitted until the user navigates.
        if (mCameraAutoFit)
            applyCameraFit();
    }
    mFramebuffer.reset();
    mFramebuffer.reset(new QOpenGLFramebufferObject(devSize.width(), devSize.height()));

    mClippingFrame.reset();
    mClippingFrame.reset(new core::ClippingFrame());
    mClippingFrame->resize(devSize);

    mDestinationTexturizer->resize(devSize);

    mFilterFrame->resize(devSize);

    if (mProjectTabBar) {
        mProjectTabBar->updateTabPosition(absSize);
    }
    GL_CHECK_ERROR();
}

void MainDisplayWidget::applyCanvasMoverDragMode() {
    // ONE OWNER PER DRAG, written once: the flags are the gestures the user is making
    // (the Cursor tool, the MoveCanvas key, a middle press this widget began), and
    // folding them into one expression is what stops a tool change or a key press
    // mid-drag from re-enabling a pan the user has not asked for. The animation graph
    // panel used to hold ONE of these flags (it took the left drag while it was drawn
    // over this widget); it lives in the dock's own page now, where its gestures never
    // reach this camera.
    const bool dragging = mMovingCanvasByKey || mMovingCanvasByTool || mMovingCanvasByMiddleMouseButton;
    mCanvasMover.setDragAndMove(dragging);
}

void MainDisplayWidget::mouseMoveEvent(QMouseEvent* aEvent) {
    // A sample the router may HOLD (move/pan/resize only need the latest: the frame feeds it) or
    // APPLY at once (a brush stroke - every sample is part of the artwork).
    if (!mRenderInfo || !mDriver) {
        QOpenGLWidget::mouseMoveEvent(aEvent);
        return;
    }
    gui::PointerSample sample;
    sample.pos = aEvent->position();
    sample.button = aEvent->button();
    sample.buttons = aEvent->buttons();
    sample.modifiers = aEvent->modifiers();
    if (mInput.move(sample))
        aEvent->accept();
    else
        QOpenGLWidget::mouseMoveEvent(aEvent);
}


void MainDisplayWidget::mousePressEvent(QMouseEvent* aEvent) {
    // THE ROUTER'S JOB: gui::ViewportInput owns the "who has the pointer" decision and the "every
    // sample or only the latest" decision (see its header). Nothing here branches on the gesture.
    if (!mRenderInfo || !mDriver) {
        QOpenGLWidget::mousePressEvent(aEvent);
        return;
    }
    gui::PointerSample sample;
    sample.pos = aEvent->position();
    sample.button = aEvent->button();
    sample.buttons = aEvent->buttons();
    sample.modifiers = aEvent->modifiers();
    const bool taken = mInput.press(sample);
    // A CURSOR-TOOL LEFT PRESS MAY BECOME A PICK. The decision is not made here: a drag
    // is a pan, and only the release knows whether the pointer stayed. Alt is excluded
    // because the eyedropper claims it before any tool (ViewportInput). NO TOOL
    // (ToolType_TERM, the state the dock opens in) counts as the Cursor: an editing tool
    // owns its clicks, but a navigation-only canvas has no edit for the click to make.
    armPickPress(sample, taken);
    if (taken)
        aEvent->accept();
    else
        QOpenGLWidget::mousePressEvent(aEvent);
}


void MainDisplayWidget::mouseReleaseEvent(QMouseEvent* aEvent) {
    if (!mRenderInfo || !mDriver) {
        QOpenGLWidget::mouseReleaseEvent(aEvent);
        return;
    }
    gui::PointerSample sample;
    sample.pos = aEvent->position();
    sample.button = aEvent->button();
    sample.buttons = aEvent->buttons();
    sample.modifiers = aEvent->modifiers();
    const bool taken = mInput.release(sample);
    const bool clicked = takePickClick(sample);
    if (taken) {
        aEvent->accept();
        if (clicked)
            pickNodeAt(sample.pos, sample.modifiers);
    } else {
        QOpenGLWidget::mouseReleaseEvent(aEvent);
    }
}


void MainDisplayWidget::armPickPress(const PointerSample& aSample, bool aTaken) {
    const ctrl::ToolType type = toolType();
    mPickPressPos = aSample.pos;
    // The temporary PAN key (Space) takes the pointer for navigation, like an active
    // pan: a click there is not a selection, it is a hand the user is holding.
    mPickPressValid = aTaken && aSample.button == Qt::LeftButton
        && (type == ctrl::ToolType_Cursor || type == ctrl::ToolType_TERM) && mProject
        && !mMovingCanvasByKey && (aSample.modifiers & Qt::AltModifier) == Qt::NoModifier;
    if (qEnvironmentVariableIsSet("AE_PICK_DEBUG")) {
        qDebug(
            "canvas pick: press taken=%d button=%d tool=%d armed=%d", int(aTaken),
            int(aSample.button), int(type), int(mPickPressValid)
        );
    }
}


bool MainDisplayWidget::takePickClick(const PointerSample& aSample) {
    // ONE DEVICE PIXEL OF SLOP, the timeline's own click rule: a press that travelled is a
    // pan (the camera already followed it) and must not also select what it started on.
    const bool clicked = mPickPressValid && aSample.button == Qt::LeftButton
        && (aSample.pos - mPickPressPos).manhattanLength() <= 2.0;
    mPickPressValid = false;
    if (qEnvironmentVariableIsSet("AE_PICK_DEBUG")) {
        qDebug(
            "canvas pick: release clicked=%d at %.1f,%.1f (press %.1f,%.1f)", int(clicked),
            aSample.pos.x(), aSample.pos.y(), mPickPressPos.x(), mPickPressPos.y()
        );
    }
    return clicked;
}


void MainDisplayWidget::pickNodeAt(const QPointF& aWidgetPos, Qt::KeyboardModifiers aModifiers) {
    if (!mProject || !mRenderInfo || !mScenePicker || !isValid()
        || mRenderInfo->camera.screenSize().isEmpty())
        return;
    const QPoint device(
        qRound(aWidgetPos.x() * mDevicePixelRatio), qRound(aWidgetPos.y() * mDevicePixelRatio)
    );

    // The pick renders its own small crop; it does not go through paintGL, so nothing else
    // is mid-frame and the context has to be made current here. The VAO is re-bound because
    // the scene's own draws expect one (the viewport keeps it bound for its lifetime).
    QElapsedTimer timer;
    timer.start();
    makeCurrent();
    mDefaultVAO->bind();
    core::ObjectNode* picked = mScenePicker->pick(*mProject, *mRenderInfo, device);
    doneCurrent();

    if (qEnvironmentVariableIsSet("AE_PICK_DEBUG")) {
        qDebug(
            "canvas pick: %s at device %d,%d in %lld ms", picked ? qPrintable(picked->name()) : "(none)",
            device.x(), device.y(), timer.elapsed()
        );
    }
    onNodePicked(picked, (aModifiers & Qt::ControlModifier) != 0);
}


void MainDisplayWidget::wheelEvent(QWheelEvent* aEvent) {
    if (mCanvasMover.updateByWheel(
            QVector2D(aEvent->position()), aEvent->angleDelta().y(), mViaPoint.mouseSetting().invertZoom
        )) {
        noteViewNavigated();
        requestFrame();
    }
}

void MainDisplayWidget::tabletEvent(QTabletEvent* aEvent) {
    // THE PEN GOES THROUGH THE SAME ROUTER AS THE MOUSE. It used to have its own copy of the cursor
    // feed, the repaint and the canvas mover - a second input path, and the pen is exactly the case
    // whose path must never be compressed. Its pressure and tilt travel in the sample, and the router
    // applies a pen sample in the call that carried it (see gui::PointerSample).
    if (!mRenderInfo || !mDriver) {
        aEvent->accept();
        return;
    }
    gui::PointerSample sample;
    sample.pos = aEvent->position();
    sample.button = aEvent->button();
    sample.buttons = aEvent->buttons();
    sample.modifiers = aEvent->modifiers();
    sample.tablet = aEvent;
    sample.precise = true;

    const auto editingToolOwnsPointer = [this]() {
        const ctrl::ToolType type = toolType();
        return mInput.isBusy() && type != ctrl::ToolType_Cursor && type != ctrl::ToolType_TERM;
    };
    const bool editingToolStrokeBefore = editingToolOwnsPointer();

    switch (aEvent->type()) {
    case QEvent::TabletPress: {
        const bool taken = mInput.press(sample);
        if (!taken)
            mAbstractCursor.setTabletEvent(aEvent, mRenderInfo->camera);
        // A PEN TAP selects like a mouse click; a stroke's samples never do, because a
        // drawing tool is not the Cursor and the release would travel (takePickClick).
        armPickPress(sample, taken);
        break;
    }
    case QEvent::TabletRelease: {
        const bool taken = mInput.release(sample);
        if (!taken)
            mAbstractCursor.setTabletEvent(aEvent, mRenderInfo->camera);
        if (takePickClick(sample))
            pickNodeAt(sample.pos, sample.modifiers);
        break;
    }
    default:
        if (!mInput.move(sample))
            mAbstractCursor.setTabletEvent(aEvent, mRenderInfo->camera);
        break;
    }

    // the camera gestures a pen can carry (barrel-free rotate/scroll) are still the mover's, and
    // they invalidate the whole surface
    if (mAbstractCursor.shouldResetCanvas) {
        mCanvasMover.resetRotation();
        noteViewNavigated();
        requestFrame();
    }
    // A TOOL BRUSH STROKE OWNS SHIFT: FFD smooth is Shift+drag on the canvas, so the
    // pen's legacy Shift camera rotate/scroll must not fight the stroke it is modifying.
    // On release the gesture is already cleared, hence the before-the-switch snapshot.
    if (aEvent->modifiers().testFlag(Qt::ShiftModifier)
        && !editingToolStrokeBefore && !editingToolOwnsPointer()) {
        mCanvasMover.rotate(qDegreesToRadians(1.0 * mAbstractCursor.screenVel().x()));
        mCanvasMover.updateByWheel(mAbstractCursor.screenPos(), 2.0 * mAbstractCursor.screenVel().y(), false);
        noteViewNavigated();
        requestFrame();
    }
    aEvent->accept();
}

void MainDisplayWidget::mouseDoubleClickEvent(QMouseEvent* aEvent) {
    // QWidget's own double-click behaviour is "a press" (its default implementation
    // calls mousePressEvent), and that is what the viewport wants here: the second
    // click still drags the canvas and the tools' own gestures. (The panel's fit
    // gesture used to be taken here; it is the docked panel's, on its own page.)
    QOpenGLWidget::mouseDoubleClickEvent(aEvent);
}

void MainDisplayWidget::onVisualUpdated() {
    // A TOOL'S "the view changed" is its GIZMO, and gizmos are drawn in the overlay pass on top of
    // whatever the frame covered - so this needs a paint, not a whole-surface one. It used to force a
    // full frame, which made every brush sample a full frame and defeated the band entirely
    // (measured: the band path never engaged during an FFD stroke).
    requestStrokeFrame();
}

void MainDisplayWidget::onToolChanged(ctrl::ToolType aType) {
    requestFrame();
    // a click that belonged to the outgoing tool cannot become the incoming tool's pick
    mPickPressValid = false;
    // which tool owns the viewport decides whether the brush SIZE/HARDNESS drag
    // claims a right press (see brushToolActive)
    mToolType = aType;
    mMovingCanvasByTool = (aType == ctrl::ToolType_Cursor);
    applyCanvasMoverDragMode();
    // the incoming tool decides what the pointer means (the Cursor tool arms the hand, every other
    // tool's resting mark is the crosshair): one rule, not one branch per tool
    applyPointerShape();
}

void MainDisplayWidget::onFinalizeTool(ctrl::ToolType) {
    mAbstractCursor.suspendEvent([=]() { updateCursor(); });
    mAbstractCursor.resumeEvent();
}

void MainDisplayWidget::onViewSettingChanged(const MainViewSetting& aSetting) {
    mViewSetting = aSetting;

    if (mViewSetting.resetRotateView) {
        mCanvasMover.resetRotation();
        noteViewNavigated();
    } else if (mViewSetting.rotateViewACW) {
        mCanvasMover.rotate(qDegreesToRadians(-15.0f));
        noteViewNavigated();
    } else if (mViewSetting.rotateViewCW) {
        mCanvasMover.rotate(qDegreesToRadians(15.0f));
        noteViewNavigated();
    }

    requestFrame();
}

void MainDisplayWidget::onProjectAttributeUpdated() {
    if (mProject && mRenderInfo) {
        const QSize newSize = mProject->attribute().imageSize();
        if (newSize != mRenderInfo->camera.imageSize()) {
            mRenderInfo->camera.setImageSize(newSize);
        }
    }
}

bool MainDisplayWidget::updateCursor() {
    if (!mDriver)
        return false;
    XC_PTR_ASSERT(mRenderInfo);
    if (!mDriver->updateCursor(mAbstractCursor, mRenderInfo->camera))
        return false;
    // THE TIMELINE DRAWS THE SAME SELECTION (they share one set) and reads the same document; a key
    // selected here would otherwise keep an unhighlighted square there. It is asked directly, and
    // for the VIEWPORT the frame is requested through the router's one scheduler - this is not a
    // second scheduling path (see gui::ViewportInput::requestFrame).
    if (mTimeLine)
        mTimeLine->update();
    requestFrame();
    return true;
}

} // namespace gui
