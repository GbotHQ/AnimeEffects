// FFD Edit points: the complete direct-shaping contract, through the real
// Driver/FFDEditor/FFD mode path.
//
//   * mode defaults, target scope (all effective targets, skipped count);
//   * nearest screen-space picking (never first index / first target), frontmost
//     tie-break, hover candidate, click/Shift/Ctrl selection, box/lasso marquee;
//   * persistent weighted selection: falloff feather (point radial + polygon
//     boundary), survives frames/undo while topology matches, clears on target
//     or topology change, selection is never an undo entry;
//   * move/rotate/scale in world space mapped back into every target's mesh
//     space: rotated/scaled/nested/sheared targets, camera zoom/rotation, DPR 1
//     and 2, falloff weights (p' = p + w*(T(p)-p)), Shift axis/15-degree snaps,
//     Ctrl pixel snap, pivot drag, no-travel/net-zero no-op, Escape cancel;
//   * whole-FFD key semantics, panel state, resets, spacing remap and overlay.
//
// harness: Qt Test (QTEST_MAIN: FFDEditor compiles its GL shaders and the
// transform-feedback task needs a live core-profile context; initTestCase
// creates one QOpenGLWidget for the class).
#include <QApplication>
#include <QTest>
#include <QImage>
#include <QMouseEvent>
#include <QOpenGLWidget>
#include <QOpenGLVersionFunctionsFactory>
#include <QOpenGLVertexArrayObject>
#include <QPainter>
#include <QSurfaceFormat>
#include <QVector>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>
#include "XC.h"
#include "XCAssert.h"
#include "cmnd/Stack.h"
#include "core/AbstractCursor.h"
#include "core/CameraInfo.h"
#include "core/FFDKey.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/MeshKey.h"
#include "core/Project.h"
#include "core/RenderInfo.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/FFDParam.h"
#include "ctrl/FFDEditor.h"
#include "ctrl/ffd/ffd_DragMode.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/UILogger.h"
#include "ctrl/ffd/ffd_Selection.h"
#include "ctrl/ffd/ffd_Space.h"
#include "gl/Global.h"
#include "img/ResourceNode.h"
#include "gui/AudioPlaybackWidget.h"

namespace {

void check(bool aOk, const char* aWhat) {
    QTest::qVerify(aOk, aWhat, "", __FILE__, __LINE__);
}

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;

class TestAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return mFrame; }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
    void setFrame(int aFrame) { mFrame = core::Frame(aFrame); }
private:
    core::Frame mFrame;
};

class TestLogger: public ctrl::UILogger {
public:
    QStringList logs;
    void pushLog(const QString& aMessage, ctrl::UILogType) override { logs.push_back(aMessage); }
};

class NullStyle: public ctrl::GraphicStyle {
public:
    QFont font() const override { return QFont(); }
    QRect boundingRect(const QString&) const override { return QRect(0, 0, 10, 10); }
    QIcon icon(const QString&) const override { return QIcon(); }
};

void fillSolidResource(img::ResourceNode& aResource, const QSize& aSize) {
    const size_t bytes = size_t(aSize.width()) * aSize.height() * 4;
    uint8* pixels = new uint8[bytes];
    std::fill(pixels, pixels + bytes, uint8(255));
    aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
}

QPointF rotatePoint(const QPointF& aPoint, const QPointF& aCenter, double aRadians) {
    const double c = std::cos(aRadians);
    const double s = std::sin(aRadians);
    const QPointF d = aPoint - aCenter;
    return QPointF(aCenter.x() + c * d.x() - s * d.y(),
                   aCenter.y() + s * d.x() + c * d.y());
}

int targetIndexOf(ctrl::FFDEditor& aEditor, core::ObjectNode* aNode) {
    const QVector<core::ObjectNode*> nodes = aEditor.targetNodes();
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes.at(i) == aNode)
            return i;
    }
    return -1;
}

struct FixtureTree {
    TestAnimator animator;
    core::Project project;
    img::ResourceNode resource;
    core::FolderNode* root = nullptr;
    core::FolderNode* group = nullptr;
    core::FolderNode* a = nullptr;
    core::FolderNode* b = nullptr;
    core::FolderNode* c = nullptr;
    core::FolderNode* noMesh = nullptr;

    FixtureTree()
        : project(QString(), animator, nullptr),
          resource(QStringLiteral("ffd-edit-points-art")) {
        root = new core::FolderNode(QStringLiteral("root"));
        project.objectTree().grabTopNode(root);
        group = new core::FolderNode(QStringLiteral("group"));
        root->children().pushBack(group);
        a = new core::FolderNode(QStringLiteral("a"));
        group->children().pushBack(a);
        b = new core::FolderNode(QStringLiteral("b"));
        group->children().pushBack(b);
        c = new core::FolderNode(QStringLiteral("c"));
        root->children().pushBack(c);
        noMesh = new core::FolderNode(QStringLiteral("no-mesh"));
        root->children().pushBack(noMesh);
        fillSolidResource(resource, QSize(64, 64));
        addImage(*a, 16);
        addImage(*b, 16);
        addImage(*c, 16);
    }

    void addImage(core::ObjectNode& aNode, int aCell) {
        auto* image = new core::ImageKey();
        image->setImage(resource.handle());
        image->resetGridMesh(aCell);
        aNode.timeLine()->adoptKey(core::TimeKeyType_Image, 0, image);
    }
};

struct Fixture: FixtureTree {
    TestLogger logger;
    NullStyle style;
    ctrl::DriverResources resources;
    ctrl::Driver driver;
    core::CameraInfo camera;
    core::AbstractCursor cursor;

    Fixture(): FixtureTree(),
               logger(), style(), resources(),
               driver(project, resources, style, logger),
               camera(), cursor() {
        camera.reset(QSize(64, 64), 1.0, QSize(64, 64), QPoint(0, 0));
        project.onTimeLineModified.connect(
            [this](core::TimeLineEvent& aEvent, bool aUndo) { driver.updateKey(aEvent, aUndo); }
        );
        driver.setTool(ctrl::ToolType_FFD);
        driver.updateFrame();
    }

    ~Fixture() {
        driver.setSelection(nullptr, {});
        driver.setTool(ctrl::ToolType_TERM);
    }

    void use(int aCell = 16) {
        // Rebuild the fixture layers' grid at a chosen spacing.
        for (core::FolderNode* layer : {a, b, c}) {
            core::TimeKey* key = layer->timeLine()->timeKey(core::TimeKeyType_Image, 0);
            auto* image = dynamic_cast<core::ImageKey*>(key);
            if (image) {
                image->setImage(resource.handle());
                image->resetGridMesh(aCell);
            }
        }
        driver.updateFrame();
    }

    void activate(const QVector<core::ObjectNode*>& aSelection,
                  core::ObjectNode* aRepresent = nullptr) {
        driver.setSelection(aRepresent, aSelection);
        driver.updateFrame();
    }

    ctrl::FFDEditor* editor() const { return const_cast<ctrl::Driver&>(driver).ffdEditor(); }

    core::FFDKey* ffdKey(core::ObjectNode* aNode, int aFrame = 0) const {
        const core::TimeLine::MapType& map = aNode->timeLine()->map(core::TimeKeyType_FFD);
        return map.contains(aFrame) ? static_cast<core::FFDKey*>(map.value(aFrame)) : nullptr;
    }

    const core::LayerMesh* mesh(core::ObjectNode* aNode) const {
        return aNode->timeLine()->current().ffdMesh();
    }

    QVector<gl::Vector3> restPositions(core::ObjectNode* aNode) const {
        QVector<gl::Vector3> out;
        if (const core::LayerMesh* m = mesh(aNode)) {
            out.reserve(m->vertexCount());
            for (int i = 0; i < m->vertexCount(); ++i)
                out.push_back(m->positions()[i]);
        }
        return out;
    }

    QVector<gl::Vector3> currentPositions(core::ObjectNode* aNode, int aFrame = -1) const {
        QVector<gl::Vector3> out;
        if (aFrame < 0)
            aFrame = animator.currentFrame().get();
        core::FFDKey* key = ffdKey(aNode, aFrame);
        if (key) {
            out.reserve(key->data().count());
            for (int i = 0; i < key->data().count(); ++i)
                out.push_back(key->data().positions()[i]);
        }
        return out;
    }

    // The positions the mode edits: the existing key at the current frame, or
    // the temporary owned key created from the displayed blended shape.
    QVector<gl::Vector3> displayPositions(core::ObjectNode* aNode) const {
        const int ti = targetIndex(aNode);
        if (ti >= 0 && ti < editor()->targets().size()) {
            ctrl::ffd::Target* target = editor()->targets().at(ti);
            if (target && target->keyOwner.key) {
                QVector<gl::Vector3> out;
                const core::FFDKey* key = target->keyOwner.key;
                out.reserve(key->data().count());
                for (int i = 0; i < key->data().count(); ++i)
                    out.push_back(key->data().positions()[i]);
                return out;
            }
        }
        return restPositions(aNode);
    }

    int targetIndex(core::ObjectNode* aNode) const {
        return targetIndexOf(*editor(), aNode);
    }

    ctrl::ffd::WorldSpace* space(core::ObjectNode* aNode) const {
        const int ti = targetIndex(aNode);
        if (ti < 0)
            return nullptr;
        return editor()->targets().at(ti)->space.get();
    }

    QVector2D world(core::ObjectNode* aNode, int aVertex) const {
        const int ti = targetIndex(aNode);
        if (ti < 0)
            return QVector2D();
        ctrl::ffd::Target* target = editor()->targets().at(ti);
        if (!target || !target->space || !target->keyOwner.key)
            return QVector2D();
        return target->space->worldPoint(aVertex, target->keyOwner.key->data().positions()[aVertex]);
    }

    QPointF screen(core::ObjectNode* aNode, int aVertex) const {
        return camera.toScreenPos(world(aNode, aVertex)).toPointF();
    }

    int vertexCount(core::ObjectNode* aNode) const {
        const core::LayerMesh* m = mesh(aNode);
        return m ? m->vertexCount() : 0;
    }

    qreal distanceToNearestScreenVertex(core::ObjectNode* aNode, const QPointF& aScreen) const {
        qreal best = 1.0e9;
        for (int i = 0; i < vertexCount(aNode); ++i)
            best = std::min(best, qreal(QLineF(screen(aNode, i), aScreen).length()));
        return best;
    }

    // Screen bounds of the current explicit selection plus the transform
    // handles (handles sit outside the bounds; the knob further above).
    QRectF selectionScreenRect(qreal aPad = 12.0) const {
        const ctrl::ffd::SelectionState& sel = editor()->selection();
        bool first = true;
        qreal minX = 0.0, maxX = 0.0, minY = 0.0, maxY = 0.0;
        for (int ti = 0; ti < editor()->targets().size(); ++ti) {
            core::ObjectNode* node = editor()->targets().at(ti)->node;
            for (int vi = 0; vi < vertexCount(node); ++vi) {
                if (!sel.isSelected(ti, vi))
                    continue;
                const QPointF p = screen(node, vi);
                if (first) {
                    minX = maxX = p.x();
                    minY = maxY = p.y();
                    first = false;
                } else {
                    minX = std::min(minX, p.x());
                    maxX = std::max(maxX, p.x());
                    minY = std::min(minY, p.y());
                    maxY = std::max(maxY, p.y());
                }
            }
        }
        if (first)
            return QRectF();
        return QRectF(QPointF(minX, minY), QPointF(maxX, maxY))
            .adjusted(-aPad - 6.0, -aPad - 24.0, aPad + 6.0, aPad + 6.0);
    }

    // The point farthest from every projected vertex: a genuine empty-canvas
    // spot (outside the ~12 px pick radius and, when aAvoid is given, outside
    // the selection frame body/handles) for click-clear/marquee tests.
    QPointF emptyScreenPoint(core::ObjectNode* aNode, const QRectF& aAvoid = QRectF()) const {
        QPointF best;
        qreal bestDistance = -1.0;
        for (int y = 0; y <= 64; y += 2) {
            for (int x = 0; x <= 64; x += 2) {
                const QPointF p(x, y);
                if (!aAvoid.isNull() && aAvoid.contains(p))
                    continue;
                const qreal d = distanceToNearestScreenVertex(aNode, p);
                if (d > bestDistance) {
                    bestDistance = d;
                    best = p;
                }
            }
        }
        return best;
    }

    int nearestVertexIndex(core::ObjectNode* aNode, const QVector2D& aWorld) const {
        const core::LayerMesh* m = mesh(aNode);
        if (!m)
            return -1;
        int best = -1;
        float bestDist = 1.0e30f;
        for (int i = 0; i < m->vertexCount(); ++i) {
            const QVector2D p = world(aNode, i);
            const float d = (p - aWorld).lengthSquared();
            if (d < bestDist) { bestDist = d; best = i; }
        }
        return best;
    }
};

void sendPress(ctrl::Driver& aDriver, core::AbstractCursor& aCursor,
               const core::CameraInfo& aCamera, const QPointF& aPos,
               Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    QMouseEvent event(QEvent::MouseButtonPress, aPos, aPos, aPos, Qt::LeftButton, Qt::LeftButton,
                      aModifiers);
    aCursor.setMousePress(&event, aCamera);
    aDriver.updateCursor(aCursor, aCamera);
}

void sendMove(ctrl::Driver& aDriver, core::AbstractCursor& aCursor,
              const core::CameraInfo& aCamera, const QPointF& aPos,
              Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    QMouseEvent event(QEvent::MouseMove, aPos, aPos, aPos, Qt::NoButton, Qt::LeftButton,
                      aModifiers);
    aCursor.setMouseMove(&event, aCamera);
    aDriver.updateCursor(aCursor, aCamera);
}

void sendRelease(ctrl::Driver& aDriver, core::AbstractCursor& aCursor,
                 const core::CameraInfo& aCamera, const QPointF& aPos,
                 Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    QMouseEvent event(QEvent::MouseButtonRelease, aPos, aPos, aPos, Qt::LeftButton, Qt::NoButton,
                      aModifiers);
    aCursor.setMouseRelease(&event, aCamera);
    aDriver.updateCursor(aCursor, aCamera);
    aDriver.frameTick();
}

void hoverAt(ctrl::Driver& aDriver, core::AbstractCursor& aCursor,
             const core::CameraInfo& aCamera, const QPointF& aPos,
             Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    QMouseEvent event(QEvent::MouseMove, aPos, aPos, aPos, Qt::NoButton, Qt::NoButton,
                      aModifiers);
    aCursor.setMouseMove(&event, aCamera);
    aDriver.updateCursor(aCursor, aCamera);
}

void clickAt(ctrl::Driver& aDriver, core::AbstractCursor& aCursor,
             const core::CameraInfo& aCamera, const QPointF& aPos,
             Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    sendPress(aDriver, aCursor, aCamera, aPos, aModifiers);
    sendRelease(aDriver, aCursor, aCamera, aPos, aModifiers);
}

void dragBetween(Fixture& f, const QPointF& aFrom, const QPointF& aTo,
                 Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    sendPress(f.driver, f.cursor, f.camera, aFrom, aModifiers);
    sendMove(f.driver, f.cursor, f.camera, aTo, aModifiers);
    sendRelease(f.driver, f.cursor, f.camera, aTo, aModifiers);
}

bool near(float aValue, float aExpected, float aEps = 1.0e-3f) {
    return std::fabs(aValue - aExpected) <= aEps;
}

bool posNear(const gl::Vector3& aValue, const gl::Vector3& aExpected, float aEps = 1.0e-3f) {
    return std::fabs(aValue.x - aExpected.x) <= aEps
        && std::fabs(aValue.y - aExpected.y) <= aEps
        && std::fabs(aValue.z - aExpected.z) <= aEps;
}

void setSRT(core::ObjectNode& aNode, const QVector2D& aPos, float aRotateDeg,
            const QVector2D& aScale) {
    core::TimeLine* line = aNode.timeLine();
    line->setChannelBaseValue(core::TimeKeyType_Move, 0, aPos.x());
    line->setChannelBaseValue(core::TimeKeyType_Move, 1, aPos.y());
    line->setChannelBaseValue(core::TimeKeyType_Rotate, 0, float(aRotateDeg * M_PI / 180.0));
    line->setChannelBaseValue(core::TimeKeyType_Scale, 0, aScale.x());
    line->setChannelBaseValue(core::TimeKeyType_Scale, 1, aScale.y());
}

void setDepth(core::ObjectNode& aNode, float aDepth) {
    aNode.timeLine()->setChannelBaseValue(core::TimeKeyType_Depth, 0, aDepth);
}

void undoBlend(Fixture& f) {
    f.project.commandStack().undo();
    f.driver.flushPendingBlend();
}
void redoBlend(Fixture& f) {
    f.project.commandStack().redo();
    f.driver.flushPendingBlend();
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestFfdEditPoints : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void defaultsAndScope();
    void nearestPicking();
    void clickMarqueeAndPersistence();
    void falloffWeightsAndMultiTarget();
    void moveFalloffOffUndoNoOpCancel();
    void cancelAfterLiveFrameAndNetZero();
    void ctrlSnapUsesDocumentPixels();
    void worldTransformsAndDpr();
    void transformRotateScalePivot();
    void keyingResetAndSpacing();
    void spacingAndCustomMesh();
    void overlayRendersCageAndSelection();
    void cleanupTestCase();
private:
    std::unique_ptr<QOpenGLWidget> mWidget;
    QOpenGLVertexArrayObject mDefaultVao;
};

void TestFfdEditPoints::initTestCase() {
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
    QSurfaceFormat::setDefaultFormat(format);
    mWidget = std::make_unique<QOpenGLWidget>();
    mWidget->resize(4, 4);
    mWidget->show();
    mWidget->makeCurrent();
    QVERIFY2(mWidget->context() != nullptr, "a GL context exists");
    auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(mWidget->context());
    QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "core-profile functions initialise");
    gl::Global::setContext(*mWidget);
    gl::Global::setFunctions(*funcs);
    mDefaultVao.create();
    mDefaultVao.bind();
}

void TestFfdEditPoints::cleanupTestCase() {
    if (mWidget) {
        mWidget->makeCurrent();
        mDefaultVao.destroy();
        mWidget.reset();
    }
}

void TestFfdEditPoints::defaultsAndScope() {
    ctrl::FFDParam defaults;
    check(defaults.type == ctrl::FFDParam::Type_Drag, "FFD opens on Edit points (Type_Drag)");
    check(defaults.falloff, "Falloff defaults on");
    check(near(defaults.falloffRadius, 96.0f), "Falloff radius defaults to 96 document px");
    check(near(defaults.falloffHardness, 0.5f), "Falloff hardness defaults to 50%");
    check(defaults.selectionShape == ctrl::FFDParam::Selection_Box, "Box is the default selector");

    Fixture f;
    check(f.editor() && f.editor()->param().type == ctrl::FFDParam::Type_Drag,
          "the editor starts in Edit points mode");

    f.driver.setSelection(nullptr, {});
    ctrl::FFDViewState empty = f.editor()->panelState();
    check(!empty.hasTreeSelection && !empty.ready, "no selection: not ready");
    check(empty.targetCount == 0, "no selection: no targets");

    f.driver.setSelection(nullptr, {f.noMesh});
    ctrl::FFDViewState noArt = f.editor()->panelState();
    check(noArt.hasTreeSelection && !noArt.ready, "a non-mesh selection is an explicit empty state");
    check(f.editor()->targetNodes().isEmpty(), "no deformable artwork");

    f.activate({f.a, f.b, f.noMesh});
    ctrl::FFDViewState multi = f.editor()->panelState();
    check(multi.ready && multi.targetCount == 2, "both deformable layers are effective targets");
    check(multi.skippedCount == 1, "the non-mesh layer is reported as skipped");
    check(multi.targetName == QStringLiteral("a"), "single-target name is the active layer");
    check(multi.editingKey == false, "no key at frame 0 yet: a drag will create one");

    f.activate({f.group});
    ctrl::FFDViewState folder = f.editor()->panelState();
    check(folder.ready && folder.targetCount == 2 && folder.skippedCount == 0,
          "a folder walks its mesh-bearing subtree and does not count an unrelated sibling");
    f.activate({f.root});
    ctrl::FFDViewState whole = f.editor()->panelState();
    check(whole.ready && whole.targetCount == 3 && whole.skippedCount == 1,
          "the root selection reaches all layers and counts the non-mesh leaf");

    f.activate({f.a, f.b});
    check(f.editor()->targets().size() == 2, "two selected layers are both targets");
    f.activate({f.a});
    check(f.editor()->targets().size() == 1 && f.editor()->targets().at(0)->node == f.a,
          "narrowing the tree selection narrows the target set");
}

void TestFfdEditPoints::nearestPicking() {
    Fixture f;
    f.use(8); // 8 px grid: neighbouring points sit within the ~12 px hit radius
    ctrl::FFDParam param;
    param.falloff = false;
    f.driver.updateParam(param);
    f.activate({f.a});
    const int targetIndex = f.targetIndex(f.a);
    check(targetIndex == 0, "layer a is target 0");
    const int count = f.vertexCount(f.a);
    check(count >= 25, "the 64x64 layer at 8px spacing has a dense grid");

    // Pick a vertex with a higher index and put the pointer 1 px from it, so a
    // lower-index neighbour is still inside the generous hit radius (~7-8 px
    // away) but farther. The nearer one must move.
    int high = -1;
    int lowerNeighbour = -1;
    for (int i = 4; i < count; ++i) {
        const QPointF si = f.screen(f.a, i);
        for (int j = 0; j < i; ++j) {
            const float d = float(QLineF(si, f.screen(f.a, j)).length());
            if (d > 4.5f && d < 10.5f) {
                high = i;
                lowerNeighbour = j;
                break;
            }
        }
        if (high >= 0)
            break;
    }
    check(high >= 0 && lowerNeighbour >= 0, "fixture has two vertices within the hit radius");
    const QPointF nearHigh = f.screen(f.a, high) + QPointF(1.0, 0.0);
    const QVector<gl::Vector3> before = f.displayPositions(f.a);
    dragBetween(f, nearHigh, nearHigh + QPointF(12.0, 0.0));
    core::FFDKey* key = f.ffdKey(f.a);
    check(key != nullptr, "the drag created an FFD key");
    check(!posNear(key->data().positions()[high], before[high]),
          "the nearer (higher-index) vertex moved");
    check(posNear(key->data().positions()[lowerNeighbour], before[lowerNeighbour]),
          "the lower-index farther vertex did not move");
    const QVector2D movedWorld = f.world(f.a, high);
    const QVector2D movedWorldBefore = f.world(f.a, lowerNeighbour);
    check((movedWorld - movedWorldBefore).length() > 1.0f, "the moved point is a distinct screen point");

    // Undo, then test the same nearest rule at a zoomed-in view.
    undoBlend(f);
    check(f.ffdKey(f.a) == nullptr, "undo removed the created key");
    f.activate({f.a});
    const float basePair = float(QLineF(f.screen(f.a, high), f.screen(f.a, lowerNeighbour)).length());
    const float zoomScale = std::clamp(10.0f / std::max(1.0f, basePair), 1.05f, 2.0f);
    f.camera.setScale(zoomScale);
    f.camera.setCenter(QVector2D(64.0f, 64.0f));
    f.driver.updateFrame();
    const QPointF zoomNear = f.screen(f.a, high) + QPointF(1.0, 0.0);
    const QPointF zoomOther = f.screen(f.a, lowerNeighbour);
    check(QLineF(zoomNear, zoomOther).length() < 12.0,
          "zooming in keeps both vertices inside the hit radius while nearer is distinct");
    const QVector<gl::Vector3> beforeZoom = f.displayPositions(f.a);
    dragBetween(f, zoomNear, zoomNear + QPointF(10.0, 4.0));
    key = f.ffdKey(f.a);
    check(key && !posNear(key->data().positions()[high], beforeZoom[high]),
          "zoomed nearest picking moves the nearer vertex");
    check(key && posNear(key->data().positions()[lowerNeighbour], beforeZoom[lowerNeighbour]),
          "and leaves the farther vertex alone at zoom 2");

    // Frontmost tie-break: two overlapping layers at the same world position.
    Fixture overlap;
    overlap.activate({overlap.a, overlap.b});
    overlap.driver.updateParam(param);
    setDepth(*overlap.b, 5.0f);
    overlap.driver.updateFrame();
    overlap.activate({overlap.a, overlap.b});
    const int vA = overlap.nearestVertexIndex(overlap.a, QVector2D(32.0f, 32.0f));
    const int vB = overlap.nearestVertexIndex(overlap.b, QVector2D(32.0f, 32.0f));
    const QPointF point = overlap.screen(overlap.a, vA);
    overlap.driver.ffdClearPointSelection();
    clickAt(overlap.driver, overlap.cursor, overlap.camera, point);
    check(overlap.editor()->selection().activeTarget == 1
              && overlap.editor()->selection().activeVertex == vB,
          "equal distance picks the frontmost layer (higher depth)");
    setDepth(*overlap.b, 0.0f);
    setDepth(*overlap.a, 4.0f);
    overlap.driver.updateFrame();
    overlap.activate({overlap.a, overlap.b});
    overlap.driver.ffdClearPointSelection();
    clickAt(overlap.driver, overlap.cursor, overlap.camera, point);
    check(overlap.editor()->selection().activeTarget == 0
              && overlap.editor()->selection().activeVertex == vA,
          "when layer a is frontmost the same screen point picks a");
}

void TestFfdEditPoints::clickMarqueeAndPersistence() {
    Fixture f;
    f.use(32);
    f.activate({f.a, f.b});
    f.driver.ffdClearPointSelection();
    ctrl::FFDParam param;
    param.falloff = false;
    param.selectionShape = ctrl::FFDParam::Selection_Box;
    f.driver.updateParam(param);
    check(f.project.commandStack().isEdited() == false, "the fixture starts unedited");

    const int va = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const int vb = f.nearestVertexIndex(f.a, QVector2D(32.0f, 0.0f));
    check(va != vb, "fixture picks two distinct points");
    const QPointF pa = f.screen(f.a, va);
    const QPointF pb = f.screen(f.a, vb);
    clickAt(f.driver, f.cursor, f.camera, pa);
    check(f.editor()->selection().selectedCount() == 1
              && f.editor()->selection().isSelected(0, va),
          "a click selects the nearest point");
    check(!f.project.commandStack().isEdited(), "selection is not a document edit");

    sendPress(f.driver, f.cursor, f.camera, pb, Qt::ShiftModifier);
    sendRelease(f.driver, f.cursor, f.camera, pb, Qt::ShiftModifier);
    check(f.editor()->selection().selectedCount() == 2
              && f.editor()->selection().isSelected(0, vb),
          "Shift adds a point");
    sendPress(f.driver, f.cursor, f.camera, pb, Qt::ControlModifier);
    sendRelease(f.driver, f.cursor, f.camera, pb, Qt::ControlModifier);
    check(f.editor()->selection().selectedCount() == 1
              && !f.editor()->selection().isSelected(0, vb),
          "Ctrl toggles a selected point off");
    check(f.editor()->selection().activeVertex != vb,
          "deselecting the active point moves the active reference off it");
    sendPress(f.driver, f.cursor, f.camera, pb, Qt::ControlModifier);
    sendRelease(f.driver, f.cursor, f.camera, pb, Qt::ControlModifier);
    check(f.editor()->selection().selectedCount() == 2, "Ctrl adds an unselected point back");
    // An empty-canvas spot: far enough from every projected vertex that no
    // point hit (or frame handle on the two-point frame) claims it.
    const QPointF empty = f.emptyScreenPoint(f.a, f.selectionScreenRect());
    check(f.distanceToNearestScreenVertex(f.a, empty) > 12.5,
          "the fixture has an empty-canvas point outside the pick radius");
    clickAt(f.driver, f.cursor, f.camera, empty);
    check(f.editor()->selection().selectedCount() == 0,
          "clicking empty canvas clears the selection");

    // Box marquee selects across BOTH targets. Start on the empty canvas and
    // drag across a vertex and its counterpart on the other layer.
    const int boxA = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const int boxB = f.nearestVertexIndex(f.b, QVector2D(32.0f, 32.0f));
    const QPointF from = f.emptyScreenPoint(f.a);
    const QPointF anchor = f.screen(f.a, boxA);
    const QPointF to = anchor + (anchor - from) * 0.35; // past the anchor, starting empty
    dragBetween(f, from, to);
    check(f.editor()->selection().targets[0].selected[boxA]
              && f.editor()->selection().targets[1].selected[boxB],
          "box selection includes vertices on all target layers");
    check(f.editor()->selection().selectedCount() >= 2, "box selection selects a region");

    // Shift click adds a distant point without clearing the first region.
    int farA = 0;
    qreal farDistance = -1.0;
    for (int i = 0; i < f.vertexCount(f.a); ++i) {
        if (i == boxA)
            continue;
        const qreal d = QLineF(f.screen(f.a, i), anchor).length();
        if (d > farDistance) { farDistance = d; farA = i; }
    }
    clickAt(f.driver, f.cursor, f.camera, f.screen(f.a, farA), Qt::ShiftModifier);
    const int afterAdd = f.editor()->selection().selectedCount();
    check(f.editor()->selection().targets[0].selected[farA] && afterAdd > 2,
          "Shift click adds to the box selection");

    // Lasso selection: a triangle starting on the empty canvas and enclosing a
    // vertex on every target.
    param.selectionShape = ctrl::FFDParam::Selection_Lasso;
    f.driver.updateParam(param);
    const int lassoA = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const QPointF target = f.screen(f.a, lassoA);
    const QPointF l1 = f.emptyScreenPoint(f.a, f.selectionScreenRect());
    QVector2D away(target - l1);
    if (away.length() < 1.0e-3f)
        away = QVector2D(1.0f, 0.0f);
    away.normalize();
    const QVector2D perp(-away.y(), away.x());
    const QVector2D base = QVector2D(target) + away * 25.0f;
    const QPointF l2 = (base + perp * 28.0f).toPointF();
    const QPointF l3 = (base - perp * 28.0f).toPointF();
    sendPress(f.driver, f.cursor, f.camera, l1);
    sendMove(f.driver, f.cursor, f.camera, l2);
    sendMove(f.driver, f.cursor, f.camera, l3);
    sendRelease(f.driver, f.cursor, f.camera, l3);
    check(f.editor()->selection().isSelected(0, lassoA),
          "lasso marquee selects the point inside its polygon");
    check(f.editor()->selection().selectedCount() > 0, "lasso produces a selection");
    check(f.editor()->selection().polygons.size() == 1, "lasso stores its world polygon for the feather");

    // Persistence across frame change and undo while topology matches.
    const int countBeforeFrame = f.editor()->selection().selectedCount();
    f.animator.setFrame(4);
    f.driver.updateFrame();
    check(f.editor()->selection().selectedCount() == countBeforeFrame,
          "selection survives a frame change");
    // Deform something then undo; selection remains (topology unchanged).
    const int selV = lassoA;
    f.animator.setFrame(0);
    f.driver.updateFrame();
    dragBetween(f, f.screen(f.a, selV), f.screen(f.a, selV) + QPointF(8.0, 0.0));
    check(f.project.commandStack().isEdited(), "a move edited the document");
    undoBlend(f);
    check(f.editor()->selection().selectedCount() == countBeforeFrame,
          "selection survives undo while the topology matches");

    // Leaving the FFD tool destroys its editor, but the selection is tool state:
    // it must survive a round trip to another tool while the targets and
    // topology stay the same (and is still not a document edit).
    f.driver.setTool(ctrl::ToolType_SRT);
    check(f.editor() == nullptr, "switching away releases the active FFD editor");
    f.driver.setTool(ctrl::ToolType_FFD);
    check(f.editor() != nullptr
              && f.editor()->selection().selectedCount() == countBeforeFrame
              && f.editor()->selection().isSelected(0, lassoA),
          "selection survives switching tools away and back");
    check(f.editor()->selection().polygons.size() == 1,
          "polygon feather geometry survives switching tools away and back");
    check(!f.project.commandStack().isEdited(), "switching tools is not a document edit");

    // Target set change clears selection.
    f.activate({f.a});
    check(f.editor()->selection().selectedCount() == 0,
          "changing the target set clears selection");
    // Topology change clears selection: spacing edit regenerates the grid.
    clickAt(f.driver, f.cursor, f.camera, f.screen(f.a, 0));
    check(f.editor()->selection().selectedCount() == 1, "selected one point before topology change");
    f.driver.ffdSetImageSpacing(8);
    f.driver.flushPendingBlend();
    f.driver.updateFrame();
    check(f.editor()->selection().selectedCount() == 0,
          "changing grid topology clears selection (no stale indices)");
}

void TestFfdEditPoints::falloffWeightsAndMultiTarget() {
    Fixture f;
    f.driver.setSelection(nullptr, {f.a, f.b});
    f.driver.updateFrame();
    ctrl::FFDParam param;
    param.falloff = true;
    param.falloffRadius = 40.0f;
    param.falloffHardness = 0.5f; // hard core 20 px
    f.driver.updateParam(param);
    f.driver.ffdClearPointSelection();

    const int center = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const QPointF centerScreen = f.screen(f.a, center);
    clickAt(f.driver, f.cursor, f.camera, centerScreen);
    const ctrl::ffd::SelectionState& selection = f.editor()->selection();
    check(selection.isSelected(0, center), "point click selects the vertex explicitly");
    check(selection.targets[0].weights.value(center) == 1.0f,
          "the selected vertex has weight 1 (never under-transforms)");

    const QVector2D cw = f.world(f.a, center);
    bool hasCore = false, hasFeather = false, hasFar = false;
    int coreV = -1, featherV = -1, farV = -1;
    for (int i = 0; i < f.vertexCount(f.a); ++i) {
        if (i == center)
            continue;
        const float d = (f.world(f.a, i) - cw).length();
        if (d < 20.0f && coreV < 0) { coreV = i; hasCore = true; }
        if (d > 22.0f && d < 39.0f && featherV < 0) { featherV = i; hasFeather = true; }
        if (d > 41.0f && farV < 0) { farV = i; hasFar = true; }
    }
    check(hasCore && hasFeather && hasFar, "fixture has core/feather/outside neighbour distances");
    check(selection.targets[0].weights.value(coreV) == 1.0f,
          "a vertex inside the hard core has full weight");
    const float featherW = selection.targets[0].weights.value(featherV);
    check(featherW > 0.0f && featherW < 1.0f,
          "a vertex in the feather band has a partial weight");
    check(selection.targets[0].weights.value(farV) == 0.0f,
          "a vertex beyond Radius has zero weight");

    // Hardness changes the same field: 100% fills the radius core.
    param.falloffHardness = 1.0f;
    f.driver.updateParam(param);
    check(f.editor()->selection().targets[0].weights.value(featherV) > featherW,
          "hardness 100% raises the neighbour weight measurably");
    param.falloffHardness = 0.0f;
    f.driver.updateParam(param);
    check(f.editor()->selection().targets[0].weights.value(featherV) < featherW,
          "hardness 0% lowers the neighbour weight measurably");
    param.falloffHardness = 0.5f;
    f.driver.updateParam(param);

    // Radius 0 is identical to Falloff off for weights.
    param.falloffRadius = 0.0f;
    f.driver.updateParam(param);
    check(f.editor()->selection().targets[0].weights.value(coreV) == 0.0f
              && f.editor()->selection().targets[0].weights.value(center) == 1.0f,
          "Radius 0 leaves only explicit selected vertices weighted");

    // Restore radius and drag the selected point: selected full delta, core full,
    // feather partial, far untouched; layer B follows in the same world weights.
    param.falloffRadius = 40.0f;
    f.driver.updateParam(param);
    const QVector2D delta(10.0f, 4.0f);
    const QVector<gl::Vector3> beforeA = f.displayPositions(f.a);
    const int centerB = f.nearestVertexIndex(f.b, cw);
    const QVector<gl::Vector3> restB = f.restPositions(f.b);
    const QVector2D cwB = f.world(f.b, centerB);
    QVector<float> weightsBBefore;
    for (int i = 0; i < restB.size(); ++i)
        weightsBBefore.push_back(f.editor()->selection().targets[1].weights.value(i));

    const QPointF from = f.screen(f.a, center);
    sendPress(f.driver, f.cursor, f.camera, from);
    sendMove(f.driver, f.cursor, f.camera, from + delta.toPointF());
    sendRelease(f.driver, f.cursor, f.camera, from + delta.toPointF());

    const QVector<gl::Vector3> afterA = f.currentPositions(f.a);
    core::FFDKey* keyB = f.ffdKey(f.b);
    check(afterA.size() == beforeA.size() && keyB != nullptr,
          "the falloff drag keyed both affected layers");
    const gl::Vector3 dCenter = afterA[center] - beforeA[center];
    check(near(dCenter.x, delta.x(), 1.0e-2f) && near(dCenter.y, delta.y(), 1.0e-2f),
          "selected vertex gets the full pointer delta");
    const gl::Vector3 dCore = afterA[coreV] - beforeA[coreV];
    check(near(dCore.x, delta.x(), 1.0e-2f) && near(dCore.y, delta.y(), 1.0e-2f),
          "hard-core neighbour gets the full delta");
    const gl::Vector3 dFeather = afterA[featherV] - beforeA[featherV];
    check(near(dFeather.x, delta.x() * featherW, 2.0e-2f)
              && near(dFeather.y, delta.y() * featherW, 2.0e-2f),
          "feather neighbour moves by weight * delta");
    check(posNear(afterA[farV], beforeA[farV]), "vertex beyond Radius is bit-identical");

    // Layer B: nearest vertex to the same world point gets its own weight.
    const int featherB = f.nearestVertexIndex(f.b, cwB + QVector2D(0.0f, 0.0f));
    Q_UNUSED(featherB);
    bool bMoved = false;
    for (int i = 0; i < restB.size() && i < keyB->data().count(); ++i) {
        const float wB = weightsBBefore.value(i);
        if (wB <= 0.0f) {
            check(posNear(keyB->data().positions()[i], restB[i]),
                  "layer B vertex outside Radius is untouched");
        } else {
            const QVector2D expect = f.space(f.b)
                ? f.space(f.b)->contentVectorToWorld(i, QVector2D()) : QVector2D();
            Q_UNUSED(expect);
            const gl::Vector3 moved = keyB->data().positions()[i] - restB[i];
            if (std::fabs(moved.x) > 1.0e-3f || std::fabs(moved.y) > 1.0e-3f)
                bMoved = true;
        }
    }
    check(bMoved, "a nearby vertex of layer B moved in the same falloff field");
    check(f.editor()->selection().targets[1].weights.value(0) <= 1.0f,
          "multi-target weights never exceed 1");
    undoBlend(f);
    check(posNear(f.displayPositions(f.a).value(center), beforeA[center])
              && f.ffdKey(f.b) == nullptr,
          "one undo restores layer A and removes layer B's created key");

    // Falloff off: only the active layer's selected vertices move; layer B untouched.
    Fixture single;
    single.activate({single.a, single.b});
    param.falloff = false;
    single.driver.updateParam(param);
    const int va = single.nearestVertexIndex(single.a, QVector2D(32.0f, 32.0f));
    const QPointF ps = single.screen(single.a, va);
    const QVector<gl::Vector3> restSingleA = single.restPositions(single.a);
    const QVector<gl::Vector3> restSingleB = single.restPositions(single.b);
    dragBetween(single, ps, ps + QPointF(9.0, 0.0));
    check(single.ffdKey(single.a) != nullptr && single.ffdKey(single.b) == nullptr,
          "Falloff off keys only the layer whose point was selected");
    check(single.ffdKey(single.b) == nullptr
              && posNear(single.restPositions(single.b).value(0), restSingleB.value(0)),
          "Falloff off leaves layer B untouched");
    Q_UNUSED(restSingleA);

    // Box/lasso feather uses the polygon boundary in world pixels.
    Fixture box;
    box.activate({box.a, box.b});
    ctrl::FFDParam bparam;
    bparam.falloff = true;
    bparam.falloffRadius = 40.0f;
    bparam.falloffHardness = 0.5f;
    box.driver.updateParam(bparam);
    const int inside = box.nearestVertexIndex(box.a, QVector2D(24.0f, 24.0f));
    const QPointF inP = box.screen(box.a, inside);
    // Box around one point only (small 2 px box centred on the vertex).
    dragBetween(box, inP - QPointF(2.0, 2.0), inP + QPointF(2.0, 2.0));
    check(box.editor()->selection().isSelected(0, inside),
          "box selects the vertex inside its polygon");
    const QVector2D inW = box.world(box.a, inside);
    bool insideFull = true;
    bool featherPartial = false;
    bool featherOut = true;
    for (int i = 0; i < box.vertexCount(box.a); ++i) {
        const float w = box.editor()->selection().targets[0].weights.value(i);
        const QVector2D p = box.world(box.a, i);
        // distance from the small box around inP's world point (axis aligned ~2 px)
        const float dx = std::max(0.0f, std::fabs(p.x() - inW.x()) - 2.0f);
        const float dy = std::max(0.0f, std::fabs(p.y() - inW.y()) - 2.0f);
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d <= 20.0f && !box.editor()->selection().isSelected(0, i))
            insideFull = insideFull && w == 1.0f;
        if (d > 22.0f && d < 39.0f) {
            if (w > 0.0f && w < 1.0f) featherPartial = true;
        }
        if (d > 41.0f)
            featherOut = featherOut && w == 0.0f;
    }
    check(insideFull, "box feather keeps its hard core at full weight");
    check(featherPartial, "box feather produces partial weights across the boundary");
    check(featherOut, "box feather leaves vertices outside Radius at zero");
    check(box.editor()->selection().targets[0].selected[inside] != 0,
          "explicit selected vertices remain selected");
}

void TestFfdEditPoints::moveFalloffOffUndoNoOpCancel() {
    Fixture f;
    f.activate({f.a});
    ctrl::FFDParam param;
    param.falloff = false;
    f.driver.updateParam(param);
    const int v = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const QPointF from = f.screen(f.a, v);
    const QVector<gl::Vector3> rest = f.restPositions(f.a);

    // Press without travel selects and creates nothing.
    clickAt(f.driver, f.cursor, f.camera, from);
    check(f.editor()->selection().isSelected(0, v), "no-travel press selected the point");
    check(f.ffdKey(f.a) == nullptr && !f.project.commandStack().isEdited(),
          "no-travel press creates no key or command");

    // Net-zero drag: out and back to the press position.
    sendPress(f.driver, f.cursor, f.camera, from);
    sendMove(f.driver, f.cursor, f.camera, from + QPointF(15.0, 0.0));
    sendMove(f.driver, f.cursor, f.camera, from);
    sendRelease(f.driver, f.cursor, f.camera, from);
    check(f.ffdKey(f.a) == nullptr && !f.project.commandStack().isEdited(),
          "net-zero drag creates no command and no key");
    check(posNear(f.displayPositions(f.a).value(v), rest.value(v)),
          "net-zero drag leaves the mesh exactly at rest");

    // Escape during a drag restores positions and leaves no command/key.
    sendPress(f.driver, f.cursor, f.camera, from);
    sendMove(f.driver, f.cursor, f.camera, from + QPointF(18.0, 3.0));
    check(f.ffdKey(f.a) != nullptr, "the drag is live (a temporary key was pushed)");
    check(f.driver.cancelActiveEdit(), "Escape/cancel consumes the in-flight edit");
    sendRelease(f.driver, f.cursor, f.camera, from + QPointF(18.0, 3.0));
    check(f.ffdKey(f.a) == nullptr, "cancel removed the newly created key");
    bool undone = true;
    f.project.commandStack().undo(&undone);
    check(!undone && !f.project.commandStack().isEdited(),
          "cancel leaves no undo entry (and no redo entry)");
    check(posNear(f.displayPositions(f.a).value(v), rest.value(v)),
          "cancel restored the mesh positions exactly");

    // A real drag moves the selected vertex and nothing else, one undo/redo.
    const QVector<gl::Vector3> before = rest;
    const QPointF delta(12.0, 6.0);
    dragBetween(f, from, from + delta);
    core::FFDKey* key = f.ffdKey(f.a);
    check(key != nullptr, "the drag created the key");
    const QVector<gl::Vector3> after = f.currentPositions(f.a);
    const gl::Vector3 diff = after[v] - before[v];
    check(near(diff.x, delta.x(), 1.0e-2f) && near(diff.y, delta.y(), 1.0e-2f),
          "Falloff off moves the selected vertex by the mapped delta");
    int movedCount = 0;
    for (int i = 0; i < before.size(); ++i) {
        if (i != v && !posNear(after[i], before[i]))
            ++movedCount;
    }
    check(movedCount == 0, "Falloff off leaves every other vertex bit-identical");
    undoBlend(f);
    check(f.ffdKey(f.a) == nullptr, "one undo removes the created key");
    check(posNear(f.displayPositions(f.a).value(v), before.value(v)),
          "undo also restores the displayed cage, not the pre-undo blend");
    redoBlend(f);
    check(f.ffdKey(f.a) != nullptr
              && posNear(f.currentPositions(f.a).value(v), after[v]),
          "redo reapplies the moved positions");

    // Shift locks to the dominant screen axis, Ctrl snaps content pixels, HUD
    // text reflects the gesture.
    Fixture sh;
    sh.activate({sh.a});
    sh.driver.updateParam(param);
    const int sv = sh.nearestVertexIndex(sh.a, QVector2D(32.0f, 32.0f));
    const QPointF sp = sh.screen(sh.a, sv);
    const QVector<gl::Vector3> sbefore = sh.displayPositions(sh.a);
    sendPress(sh.driver, sh.cursor, sh.camera, sp);
    sendMove(sh.driver, sh.cursor, sh.camera, sp + QPointF(20.0, 5.0), Qt::ShiftModifier);
    sendRelease(sh.driver, sh.cursor, sh.camera, sp + QPointF(20.0, 5.0), Qt::ShiftModifier);
    const gl::Vector3 sdiff = sh.currentPositions(sh.a).value(sv) - sbefore.value(sv);
    check(near(sdiff.y, 0.0f, 1.0e-3f) && near(sdiff.x, 20.0f, 1.0e-2f),
          "Shift locks movement to the dominant screen X axis");

    Fixture snap;
    snap.activate({snap.a});
    snap.driver.updateParam(param);
    const int cv = snap.nearestVertexIndex(snap.a, QVector2D(32.0f, 32.0f));
    const QPointF cp = snap.screen(snap.a, cv);
    const QVector<gl::Vector3> cbefore = snap.displayPositions(snap.a);
    sendPress(snap.driver, snap.cursor, snap.camera, cp);
    sendMove(snap.driver, snap.cursor, snap.camera, cp + QPointF(10.4, 4.7), Qt::ControlModifier);
    sendRelease(snap.driver, snap.cursor, snap.camera, cp + QPointF(10.4, 4.7), Qt::ControlModifier);
    const gl::Vector3 cdiff = snap.currentPositions(snap.a).value(cv) - cbefore.value(cv);
    check(near(cdiff.x, std::round(cdiff.x), 1.0e-4f) && near(cdiff.y, std::round(cdiff.y), 1.0e-4f),
          "Ctrl snaps the stored content delta to whole pixels");
}

void TestFfdEditPoints::cancelAfterLiveFrameAndNetZero() {
    // A live frame during a drag re-blends the document to the in-flight
    // deformation. Cancel and net-zero must still restore the press-time
    // displayed shape, including the temporary owned key the overlay and the
    // next drag read when the frame has no FFD key yet.
    {
        Fixture f;
        f.activate({f.a});
        ctrl::FFDParam param;
        param.falloff = false;
        f.driver.updateParam(param);
        const int v = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
        const QPointF p = f.screen(f.a, v);
        const QVector<gl::Vector3> rest = f.restPositions(f.a);

        sendPress(f.driver, f.cursor, f.camera, p);
        sendMove(f.driver, f.cursor, f.camera, p + QPointF(17.0, 4.0));
        f.driver.flushPendingBlend();
        check(f.ffdKey(f.a) != nullptr, "the drag is live with a temporary key at the frame");
        check(f.driver.cancelActiveEdit(), "Escape/cancel consumes the in-flight drag");
        sendRelease(f.driver, f.cursor, f.camera, p + QPointF(17.0, 4.0));
        check(f.ffdKey(f.a) == nullptr && !f.project.commandStack().isEdited(),
              "cancel after a live frame leaves no key and no command");
        check(posNear(f.displayPositions(f.a).value(v), rest.value(v)),
              "cancel restores the press-time displayed shape after a live frame blend");

        // The next drag starts from the restored shape, not the cancelled offset.
        dragBetween(f, p, p + QPointF(8.0, 0.0));
        const gl::Vector3 moved = f.currentPositions(f.a).value(v) - rest.value(v);
        check(near(moved.x, 8.0f, 0.05f) && near(moved.y, 0.0f, 0.05f),
              "the next drag starts from the restored shape (not the cancelled offset)");
    }

    // Net-zero move after a live frame blend creates no command/key and keeps
    // the displayed press-time shape.
    {
        Fixture f;
        f.activate({f.a});
        ctrl::FFDParam param;
        param.falloff = false;
        f.driver.updateParam(param);
        const int v = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
        const QPointF p = f.screen(f.a, v);
        const QVector<gl::Vector3> rest = f.restPositions(f.a);
        sendPress(f.driver, f.cursor, f.camera, p);
        sendMove(f.driver, f.cursor, f.camera, p + QPointF(15.0, 0.0));
        f.driver.flushPendingBlend();
        sendMove(f.driver, f.cursor, f.camera, p);
        sendRelease(f.driver, f.cursor, f.camera, p);
        check(f.ffdKey(f.a) == nullptr && !f.project.commandStack().isEdited(),
              "a net-zero drag after a live frame creates no command and no key");
        check(posNear(f.displayPositions(f.a).value(v), rest.value(v)),
              "a net-zero drag restores the press-time displayed shape after a live frame");
    }

    // Net-zero rotation detour (out and back to the knob) also leaves no
    // command/key or stale temporary key.
    {
        Fixture f;
        f.activate({f.a});
        ctrl::FFDParam param;
        param.falloff = false;
        f.driver.updateParam(param);
        const int v0 = f.nearestVertexIndex(f.a, QVector2D(24.0f, 24.0f));
        const int v1 = f.nearestVertexIndex(f.a, QVector2D(40.0f, 40.0f));
        clickAt(f.driver, f.cursor, f.camera, f.screen(f.a, v0));
        clickAt(f.driver, f.cursor, f.camera, f.screen(f.a, v1), Qt::ShiftModifier);
        const QVector<gl::Vector3> rest = f.restPositions(f.a);
        const QPointF p0 = f.screen(f.a, v0);
        const QPointF p1 = f.screen(f.a, v1);
        const QRectF bounds = QRectF(p0, p1).normalized();
        const QPointF topMid((bounds.left() + bounds.right()) * 0.5, bounds.top());
        const QPointF knob = topMid + QPointF(0.0, -ctrl::ffd::kRotationKnobOffset);
        const QPointF pivot = f.camera.toScreenPos(f.editor()->selection().pivotWorld).toPointF();
        const QPointF quarter = rotatePoint(knob, pivot, M_PI * 0.5);
        sendPress(f.driver, f.cursor, f.camera, knob);
        sendMove(f.driver, f.cursor, f.camera, quarter);
        f.driver.flushPendingBlend();
        check(f.ffdKey(f.a) != nullptr, "the rotation detour is live at the frame");
        sendMove(f.driver, f.cursor, f.camera, knob);
        sendRelease(f.driver, f.cursor, f.camera, knob);
        check(f.ffdKey(f.a) == nullptr && !f.project.commandStack().isEdited(),
              "a net-zero rotation creates no command and no key");
        check(posNear(f.displayPositions(f.a).value(v0), rest.value(v0), 1.0e-3f)
                  && posNear(f.displayPositions(f.a).value(v1), rest.value(v1), 1.0e-3f),
              "a net-zero rotation restores the selected points exactly");
    }
}

void TestFfdEditPoints::ctrlSnapUsesDocumentPixels() {
    Fixture f;
    // Nested parent + child rotation/scale give a sheared content -> world map.
    setSRT(*f.group, QVector2D(3.0f, -4.0f), 28.0f, QVector2D(1.6f, 0.55f));
    setSRT(*f.a, QVector2D(0.0f, 0.0f), -17.0f, QVector2D(1.25f, 0.8f));
    f.use(16);
    ctrl::FFDParam param;
    param.falloff = false;
    f.driver.updateParam(param);
    f.activate({f.a});
    const int v = 12;
    check(f.vertexCount(f.a) > v, "the 5x5 grid has a centre vertex");
    const QPointF from = f.screen(f.a, v);
    const QVector2D worldBefore = f.world(f.a, v);
    const QVector<gl::Vector3> contentBefore = f.displayPositions(f.a);

    // Press plain (a Ctrl press on a point is a selection toggle), then move
    // and release with Ctrl held.
    sendPress(f.driver, f.cursor, f.camera, from);
    sendMove(f.driver, f.cursor, f.camera, from + QPointF(13.4, -7.6), Qt::ControlModifier);
    sendRelease(f.driver, f.cursor, f.camera, from + QPointF(13.4, -7.6), Qt::ControlModifier);
    check(f.ffdKey(f.a) != nullptr, "the Ctrl-snap drag created the key");
    const QVector2D worldDelta = f.world(f.a, v) - worldBefore;
    check(near(worldDelta.x(), 13.0f, 0.15f) && near(worldDelta.y(), -8.0f, 0.15f),
          "Ctrl snaps the WORLD/document delta to whole pixels");
    const gl::Vector3 contentDelta =
        f.currentPositions(f.a).value(v) - contentBefore.value(v);
    check(std::fabs(contentDelta.x - std::round(contentDelta.x)) > 0.02f
              || std::fabs(contentDelta.y - std::round(contentDelta.y)) > 0.02f,
          "the local content delta is not what Ctrl snapped on a rotated/scaled layer");
}

void TestFfdEditPoints::worldTransformsAndDpr() {
    // Nested parent rotation + non-uniform scale on the layer, with the layer's
    // own rotation making a sheared combined transform. The grabbed point must
    // follow the pointer in screen space and store the inverse-mapped content
    // delta.
    Fixture f;
    setSRT(*f.group, QVector2D(4.0f, -2.0f), 32.0f, QVector2D(1.7f, 0.6f));
    setSRT(*f.a, QVector2D(0.0f, 0.0f), -21.0f, QVector2D(1.2f, 0.8f));
    f.use(16);
    ctrl::FFDParam param;
    param.falloff = false;
    f.driver.updateParam(param);
    f.activate({f.a});
    const int v = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const QPointF beforeScreen = f.screen(f.a, v);
    const QVector2D beforeWorld = f.world(f.a, v);
    const QVector<gl::Vector3> before = f.displayPositions(f.a);
    const QPointF delta(14.0, -9.0);
    dragBetween(f, beforeScreen, beforeScreen + delta);
    const QPointF afterScreen = f.screen(f.a, v);
    check(QLineF(afterScreen, beforeScreen + delta).length() < 0.35,
          "the grabbed point tracks the pointer on a rotated/scaled/sheared nested target");
    const QVector2D afterWorld = f.world(f.a, v);
    const QVector2D worldDelta = afterWorld - beforeWorld;
    // camera is identity: screen delta == world delta in document pixels
    check(near(worldDelta.x(), float(delta.x()), 0.35f)
              && near(worldDelta.y(), float(delta.y()), 0.35f),
          "the world delta matches the pointer delta");
    check(!posNear(f.currentPositions(f.a).value(v), before.value(v)),
          "the stored FFD content position changed");

    // Camera zoom + rotation: same pointer follows in screen and world.
    Fixture cam;
    cam.use(16);
    cam.driver.updateParam(param);
    cam.camera.setScale(1.8f);
    cam.camera.setRotate(0.47f);
    cam.camera.setCenter(QVector2D(90.0f, 75.0f));
    cam.activate({cam.a});
    const int cv = cam.nearestVertexIndex(cam.a, QVector2D(32.0f, 32.0f));
    const QPointF cBefore = cam.screen(cam.a, cv);
    const QPointF cDelta(13.0, -7.0);
    dragBetween(cam, cBefore, cBefore + cDelta);
    const QPointF cAfter = cam.screen(cam.a, cv);
    check(QLineF(cAfter, cBefore + cDelta).length() < 0.35,
          "the grabbed point tracks the pointer under camera zoom and rotation");

    // DPR 1 and 2: CameraInfo's logical screen mapping is DPR-invariant.
    Fixture dpr;
    dpr.use(16);
    dpr.driver.updateParam(param);
    dpr.activate({dpr.a});
    const int dv = dpr.nearestVertexIndex(dpr.a, QVector2D(32.0f, 32.0f));
    dpr.camera.setDevicePixelRatio(1.0);
    const QPointF p1 = dpr.screen(dpr.a, dv);
    dpr.camera.setDevicePixelRatio(2.0);
    const QPointF p2 = dpr.screen(dpr.a, dv);
    check(QLineF(p1, p2).length() < 0.01, "DPR does not move the projected pick position");
    const QVector<gl::Vector3> dBefore = dpr.displayPositions(dpr.a);
    dragBetween(dpr, p2, p2 + QPointF(10.0, 5.0));
    const gl::Vector3 dDiff = dpr.currentPositions(dpr.a).value(dv) - dBefore.value(dv);
    check(near(dDiff.x, 10.0f, 0.05f) && near(dDiff.y, 5.0f, 0.05f),
          "DPR 2 drag maps the pointer delta through the document space exactly");

    // Multi-target coherence: two layers with different transforms receive the
    // same world delta in their own content spaces.
    Fixture multi;
    setSRT(*multi.b, QVector2D(0.0f, 0.0f), 90.0f, QVector2D(1.0f, 1.0f));
    multi.use(16);
    multi.activate({multi.a, multi.b});
    ctrl::FFDParam mparam;
    mparam.falloff = true;
    mparam.falloffRadius = 80.0f;
    mparam.falloffHardness = 1.0f;
    multi.driver.updateParam(mparam);
    const int ma = multi.nearestVertexIndex(multi.a, QVector2D(32.0f, 32.0f));
    const int mb = multi.nearestVertexIndex(multi.b, QVector2D(32.0f, 32.0f));
    const QVector2D mwA = multi.world(multi.a, ma);
    const QVector2D mwB = multi.world(multi.b, mb);
    // Click the A point; B is near in world but rotated.
    const QPointF ms = multi.screen(multi.a, ma);
    const QVector<gl::Vector3> restB = multi.restPositions(multi.b);
    sendPress(multi.driver, multi.cursor, multi.camera, ms);
    sendMove(multi.driver, multi.cursor, multi.camera, ms + QPointF(12.0, 0.0));
    sendRelease(multi.driver, multi.cursor, multi.camera, ms + QPointF(12.0, 0.0));
    check(multi.ffdKey(multi.b) != nullptr, "multi-target drag keyed layer B through falloff");
    const QVector2D worldA = multi.world(multi.a, ma);
    const QVector2D worldB = multi.world(multi.b, mb);
    check(near((worldA - mwA).x(), 12.0f, 0.5f) && near((worldA - mwA).y(), 0.0f, 0.5f),
          "layer A's selected point moves by the world delta");
    check(near((worldB - mwB).x(), 12.0f, 0.6f) && near((worldB - mwB).y(), 0.0f, 0.6f),
          "layer B's corresponding point follows the same world delta on a rotated layer");
    Q_UNUSED(restB);
}

void TestFfdEditPoints::transformRotateScalePivot() {
    Fixture f;
    f.use(16);
    f.activate({f.a});
    ctrl::FFDParam param;
    param.falloff = false;
    f.driver.updateParam(param);
    const int v0 = f.nearestVertexIndex(f.a, QVector2D(24.0f, 24.0f));
    const int v1 = f.nearestVertexIndex(f.a, QVector2D(40.0f, 40.0f));
    const int farV = f.nearestVertexIndex(f.a, QVector2D(56.0f, 56.0f));
    check(v0 != v1 && v0 != farV && v1 != farV, "fixture picks three distinct vertices");
    const QVector<gl::Vector3> rest = f.restPositions(f.a);
    clickAt(f.driver, f.cursor, f.camera, f.screen(f.a, v0));
    clickAt(f.driver, f.cursor, f.camera, f.screen(f.a, v1), Qt::ShiftModifier);
    check(f.editor()->selection().selectedCount() == 2, "two points selected for the transform frame");

    auto currentFrame = [&]() {
        const QPointF p0 = f.screen(f.a, v0);
        const QPointF p1 = f.screen(f.a, v1);
        return QRectF(p0, p1).normalized();
    };
    const QVector2D pivotWorld = f.editor()->selection().pivotWorld;
    const QPointF pivotScreen = f.camera.toScreenPos(pivotWorld).toPointF();

    // Rotation via the knob: 90 degrees about the default weighted centroid.
    {
        const QRectF frame = currentFrame();
        const QPointF topMid((frame.left() + frame.right()) * 0.5, frame.top());
        const QPointF knob = topMid + QPointF(0.0, -ctrl::ffd::kRotationKnobOffset);
        const QPointF before0 = f.screen(f.a, v0);
        const QPointF before1 = f.screen(f.a, v1);
        const QPointF target = rotatePoint(knob, pivotScreen, M_PI * 0.5);
        sendPress(f.driver, f.cursor, f.camera, knob);
        sendMove(f.driver, f.cursor, f.camera, target);
        sendRelease(f.driver, f.cursor, f.camera, target);
        check(f.ffdKey(f.a) != nullptr, "rotation created one FFD key");
        const QPointF expected0 = rotatePoint(before0, pivotScreen, M_PI * 0.5);
        const QPointF expected1 = rotatePoint(before1, pivotScreen, M_PI * 0.5);
        check(QLineF(f.screen(f.a, v0), expected0).length() < 0.8,
              "selected point 0 rotates about the pivot by the knob angle");
        check(QLineF(f.screen(f.a, v1), expected1).length() < 0.8,
              "selected point 1 rotates about the pivot by the knob angle");
        check(posNear(f.currentPositions(f.a).value(farV), rest.value(farV)),
              "unselected vertex outside the selection stays bit-identical on rotate");
        check(f.editor()->selection().selectedCount() == 2,
              "rotation does not clear the selection");
        undoBlend(f);
        check(f.ffdKey(f.a) == nullptr, "one undo restores the pre-rotation state");
        check(posNear(f.displayPositions(f.a).value(v0), rest.value(v0)),
              "undo restores exact positions after rotation");
    }

    // Shift rotation snap: 21 degrees snaps to 15.
    {
        const QRectF frame = currentFrame();
        const QPointF topMid((frame.left() + frame.right()) * 0.5, frame.top());
        const QPointF knob = topMid + QPointF(0.0, -ctrl::ffd::kRotationKnobOffset);
        const QPointF before0 = f.screen(f.a, v0);
        const QPointF target = rotatePoint(knob, pivotScreen, 21.0 * M_PI / 180.0);
        sendPress(f.driver, f.cursor, f.camera, knob, Qt::ShiftModifier);
        sendMove(f.driver, f.cursor, f.camera, target, Qt::ShiftModifier);
        sendRelease(f.driver, f.cursor, f.camera, target, Qt::ShiftModifier);
        const QPointF expected = rotatePoint(before0, pivotScreen, 15.0 * M_PI / 180.0);
        check(QLineF(f.screen(f.a, v0), expected).length() < 0.8,
              "Shift snaps rotation to 15-degree increments");
        undoBlend(f);
        check(f.ffdKey(f.a) == nullptr, "undo after snapped rotation");
    }

    // Edge scale: horizontal axis only (right edge handle).
    {
        const QRectF frame = currentFrame();
        const QPointF pivot = f.camera.toScreenPos(f.editor()->selection().pivotWorld).toPointF();
        const QPointF rightMid(frame.right() + ctrl::ffd::kFrameHandleGap,
                               (frame.top() + frame.bottom()) * 0.5);
        const QPointF before0 = f.screen(f.a, v0);
        const QPointF before1 = f.screen(f.a, v1);
        const QPointF target(pivot.x() + 2.0 * (rightMid.x() - pivot.x()),
                             rightMid.y());
        sendPress(f.driver, f.cursor, f.camera, rightMid);
        sendMove(f.driver, f.cursor, f.camera, target);
        sendRelease(f.driver, f.cursor, f.camera, target);
        check(f.ffdKey(f.a) != nullptr, "edge scale created one key");
        const QPointF e0(pivot.x() + 2.0 * (before0.x() - pivot.x()), before0.y());
        const QPointF e1(pivot.x() + 2.0 * (before1.x() - pivot.x()), before1.y());
        check(QLineF(f.screen(f.a, v0), e0).length() < 0.9
                  && QLineF(f.screen(f.a, v1), e1).length() < 0.9,
              "edge handle scales that screen axis by the pointer factor");
        check(posNear(f.currentPositions(f.a).value(farV), rest.value(farV)),
              "scale leaves unselected vertices untouched");
        undoBlend(f);
    }

    // Corner uniform scale (Shift also preserves aspect on an edge).
    {
        const QRectF frame = currentFrame();
        const QPointF pivot = f.camera.toScreenPos(f.editor()->selection().pivotWorld).toPointF();
        const QPointF corner = frame.topLeft()
            + QPointF(-ctrl::ffd::kFrameHandleGap, -ctrl::ffd::kFrameHandleGap);
        const QPointF before0 = f.screen(f.a, v0);
        const QPointF fromPivot = corner - pivot;
        const QPointF target = pivot + fromPivot * 1.5;
        sendPress(f.driver, f.cursor, f.camera, corner);
        sendMove(f.driver, f.cursor, f.camera, target);
        sendRelease(f.driver, f.cursor, f.camera, target);
        const QPointF e0 = pivot + (before0 - pivot) * 1.5;
        check(QLineF(f.screen(f.a, v0), e0).length() < 0.9,
              "corner handle scales uniformly about the pivot");
        undoBlend(f);
        const QRectF frame2 = currentFrame();
        const QPointF rightMid(frame2.right() + ctrl::ffd::kFrameHandleGap,
                               (frame2.top() + frame2.bottom()) * 0.5);
        const QPointF before1 = f.screen(f.a, v0);
        const QPointF target2(pivot.x() + 1.5 * (rightMid.x() - pivot.x()), rightMid.y());
        sendPress(f.driver, f.cursor, f.camera, rightMid, Qt::ShiftModifier);
        sendMove(f.driver, f.cursor, f.camera, target2, Qt::ShiftModifier);
        sendRelease(f.driver, f.cursor, f.camera, target2, Qt::ShiftModifier);
        const QPointF e1(pivot.x() + 1.5 * (before1.x() - pivot.x()),
                         pivot.y() + 1.5 * (before1.y() - pivot.y()));
        check(QLineF(f.screen(f.a, v0), e1).length() < 0.9,
              "Shift on an edge handle keeps aspect and scales both axes");
        undoBlend(f);
    }

    // Pivot drag moves no geometry and creates no command; rotating about the
    // moved pivot then produces a different result.
    {
        const QPointF pivot = f.camera.toScreenPos(f.editor()->selection().pivotWorld).toPointF();
        const QVector<gl::Vector3> before = f.displayPositions(f.a);
        const QVector2D oldPivotWorld = f.editor()->selection().pivotWorld;
        sendPress(f.driver, f.cursor, f.camera, pivot);
        sendMove(f.driver, f.cursor, f.camera, pivot + QPointF(12.0, 7.0));
        sendRelease(f.driver, f.cursor, f.camera, pivot + QPointF(12.0, 7.0));
        check(!f.project.commandStack().isEdited() && f.ffdKey(f.a) == nullptr,
              "dragging the pivot creates no command or key");
        check(posNear(f.displayPositions(f.a).value(v0), before.value(v0)),
              "dragging the pivot does not deform geometry");
        const QVector2D newPivot = f.editor()->selection().pivotWorld;
        check((newPivot - oldPivotWorld).length() > 5.0f, "the pivot moved");
        check(f.editor()->selection().pivotManual, "the moved pivot is manual tool state");

        const QRectF frame = currentFrame();
        const QPointF topMid((frame.left() + frame.right()) * 0.5, frame.top());
        const QPointF knob = topMid + QPointF(0.0, -ctrl::ffd::kRotationKnobOffset);
        const QPointF newPivotScreen = f.camera.toScreenPos(newPivot).toPointF();
        const QPointF before0 = f.screen(f.a, v0);
        const QPointF target = rotatePoint(knob, newPivotScreen, M_PI * 0.5);
        sendPress(f.driver, f.cursor, f.camera, knob);
        sendMove(f.driver, f.cursor, f.camera, target);
        sendRelease(f.driver, f.cursor, f.camera, target);
        const QPointF expectedNew = rotatePoint(before0, newPivotScreen, M_PI * 0.5);
        const QPointF expectedOld = rotatePoint(before0, pivot, M_PI * 0.5);
        check(QLineF(f.screen(f.a, v0), expectedNew).length() < 0.9,
              "rotation uses the dragged pivot");
        check(QLineF(expectedNew, expectedOld).length() > 2.0,
              "the moved pivot gives a different result from the old centroid");
        undoBlend(f);
    }
}

void TestFfdEditPoints::keyingResetAndSpacing() {
    Fixture f;
    f.activate({f.a});
    ctrl::FFDParam param;
    param.falloff = false;
    f.driver.updateParam(param);
    const int v0 = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const int v1 = f.nearestVertexIndex(f.a, QVector2D(48.0f, 48.0f));
    const QVector<gl::Vector3> rest = f.restPositions(f.a);

    // Seed an existing key at frame 0 with one displaced point.
    const QPointF p0 = f.screen(f.a, v0);
    dragBetween(f, p0, p0 + QPointF(10.0, 0.0));
    core::FFDKey* key0 = f.ffdKey(f.a, 0);
    check(key0 != nullptr, "frame 0 key created by the drag");
    check(f.editor()->panelState().editingKey, "panel reports editing the existing key at frame 0");
    const QVector<gl::Vector3> key0Shape = f.currentPositions(f.a, 0);

    // Frame 5 has no key: displayed shape equals key 0; a drag creates key 5
    // starting from the displayed shape, and one undo removes it.
    f.animator.setFrame(5);
    f.driver.updateFrame();
    check(!f.editor()->panelState().editingKey,
          "frame 5 without a key reports that a drag creates one");
    check(f.editor()->panelState().frame == 5, "panel frame tracks the playhead");
    check(f.ffdKey(f.a, 5) == nullptr, "no key at frame 5 yet");
    const int v5 = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const int moveV = v5 != v0 ? v5 : v1;
    const QPointF p5 = f.screen(f.a, moveV);
    const QVector<gl::Vector3> displayed5 = f.displayPositions(f.a);
    dragBetween(f, p5, p5 + QPointF(9.0, 3.0));
    core::FFDKey* key5 = f.ffdKey(f.a, 5);
    check(key5 != nullptr, "the drag created key 5");
    check(f.editor()->panelState().editingKey, "panel now reports editing key 5");
    check(key5 && key5->data().count() == displayed5.size(), "key 5 has the mesh's vertices");
    int sameAsDisplayed = 0;
    for (int i = 0; i < displayed5.size(); ++i) {
        if (key5 && posNear(key5->data().positions()[i], displayed5[i], 2.0e-3f))
            ++sameAsDisplayed;
    }
    check(sameAsDisplayed >= displayed5.size() - 4,
          "key 5 starts from the displayed blended shape and only the edited region differs");
    check(f.ffdKey(f.a, 0) == key0, "editing at frame 5 left the frame 0 key in place");
    undoBlend(f);
    check(f.ffdKey(f.a, 5) == nullptr, "one undo removes the newly created key 5");
    check(!f.editor()->panelState().editingKey, "panel returns to creates-key after undo");
    redoBlend(f);
    check(f.ffdKey(f.a, 5) != nullptr, "redo restores key 5");

    // Existing key edited in place: back at frame 0 the same key object changes.
    f.animator.setFrame(0);
    f.driver.updateFrame();
    check(f.editor()->panelState().editingKey, "frame 0 key status after returning");
    const QVector<gl::Vector3> key0Before = f.currentPositions(f.a, 0);
    const int vEdit = f.nearestVertexIndex(f.a, QVector2D(40.0f, 40.0f));
    const QPointF pe = f.screen(f.a, vEdit);
    dragBetween(f, pe, pe + QPointF(7.0, 2.0));
    check(f.ffdKey(f.a, 0) == key0, "editing an existing key edits it in place");
    check(!posNear(f.currentPositions(f.a, 0).value(vEdit), key0Before.value(vEdit)),
          "the existing key's positions changed");
    check(f.ffdKey(f.a, 0) != nullptr, "the existing key remains");
    undoBlend(f);
    check(f.ffdKey(f.a, 0) == key0, "undo keeps the existing key object");
    check(posNear(f.currentPositions(f.a, 0).value(vEdit), key0Before.value(vEdit)),
          "undo restores the existing key's exact positions");
    redoBlend(f);
    check(!posNear(f.currentPositions(f.a, 0).value(vEdit), key0Before.value(vEdit)),
          "redo reapplies the existing-key edit");

    // Reset selected points: only the selected vertex of the active layer, one
    // undo, leaves the key and the other deformed vertex in place.
    f.activate({f.a});
    const int resetV = v0; // deformed by the very first drag
    clickAt(f.driver, f.cursor, f.camera, p0);
    check(f.editor()->selection().isSelected(0, resetV), "selected one deformed point for reset");
    const bool canSel = f.editor()->canResetSelectedPoints();
    check(canSel, "Reset selected points is enabled for a deformed selected point");
    const QVector<gl::Vector3> beforeResetSelected = f.currentPositions(f.a, 0);
    check(f.driver.ffdResetSelectedPoints(), "Reset selected points ran");
    check(f.ffdKey(f.a, 0) != nullptr, "Reset selected points keeps the key");
    check(posNear(f.currentPositions(f.a, 0).value(resetV), rest.value(resetV)),
          "Reset selected points restores the selected vertex to rest");
    check(!posNear(f.currentPositions(f.a, 0).value(vEdit), rest.value(vEdit)),
          "Reset selected points leaves other deformed points alone");
    undoBlend(f);
    check(posNear(f.currentPositions(f.a, 0).value(resetV), beforeResetSelected.value(resetV)),
          "one undo restores the reset selected point");

    // Reset deformation: all points of all selected targets at the playhead.
    f.activate({f.a, f.b});
    const int vb = f.nearestVertexIndex(f.b, QVector2D(32.0f, 32.0f));
    const QPointF pb = f.screen(f.b, vb);
    dragBetween(f, pb, pb + QPointF(8.0, 0.0));
    check(f.ffdKey(f.b, 0) != nullptr, "layer B deformed before reset deformation");
    check(f.editor()->canResetDeformation(), "Reset deformation enabled on deformed targets");
    check(f.driver.ffdResetDeformation(), "Reset deformation ran across both targets");
    check(f.ffdKey(f.a, 0) != nullptr && f.ffdKey(f.b, 0) != nullptr,
          "Reset deformation keeps both keys");
    bool allRest = true;
    const QVector<gl::Vector3> restA = f.restPositions(f.a);
    const QVector<gl::Vector3> afterResetA = f.currentPositions(f.a, 0);
    for (int i = 0; i < restA.size() && i < afterResetA.size(); ++i) {
        if (!posNear(afterResetA[i], restA[i])) { allRest = false; break; }
    }
    check(allRest, "Reset deformation restores every vertex of layer A to rest");
    check(posNear(f.currentPositions(f.b, 0).value(vb), f.restPositions(f.b).value(vb)),
          "Reset deformation restores layer B to rest");
    check(!f.editor()->canResetDeformation(), "nothing left to reset after reset deformation");
    check(!f.driver.ffdResetDeformation(), "a no-op reset creates no command");
    undoBlend(f);
    check(!posNear(f.currentPositions(f.b, 0).value(vb), f.restPositions(f.b).value(vb)),
          "one undo restores the pre-reset deformation");

    // Missing-key reset creates a current-frame key and undo removes it.
    f.animator.setFrame(7);
    f.driver.updateFrame();
    f.activate({f.a});
    check(f.ffdKey(f.a, 7) == nullptr, "frame 7 has no key before reset");
    clickAt(f.driver, f.cursor, f.camera, f.screen(f.a, v0));
    check(f.editor()->selection().isSelected(0, v0), "selected a point at frame 7");
    check(f.driver.ffdResetDeformation(), "reset at an unkeyed frame creates a key");
    check(f.ffdKey(f.a, 7) != nullptr, "key 7 created from the displayed shape");
    undoBlend(f);
    check(f.ffdKey(f.a, 7) == nullptr, "undo removes the key the reset created");
}

void TestFfdEditPoints::overlayRendersCageAndSelection() {
    Fixture f;
    f.activate({f.a, f.b});
    ctrl::FFDParam param;
    param.falloff = true;
    param.falloffRadius = 40.0f;
    f.driver.updateParam(param);

    core::RenderInfo info;
    info.camera = f.camera;
    info.time = f.project.currentTimeInfo();

    auto render = [&]() {
        info.camera = f.camera;
        QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        f.driver.renderQt(info, painter);
        painter.end();
        return image;
    };

    const QImage cage = render();
    int opaque = 0;
    for (int y = 0; y < cage.height(); ++y) {
        for (int x = 0; x < cage.width(); ++x) {
            if (qAlpha(cage.pixel(x, y)) > 20)
                ++opaque;
        }
    }
    check(opaque > 50, "the FFD-owned cage draws without the global Show mesh setting");

    // Selection and hover markers still render at a dense zoomed-out grid.
    const int v = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    clickAt(f.driver, f.cursor, f.camera, f.screen(f.a, v));
    const QImage selected = render();
    check(selected != cage, "selected point state changes the overlay");
    hoverAt(f.driver, f.cursor, f.camera, f.screen(f.a, v));
    const QImage hovered = render();
    check(hovered != selected, "hover candidate ring changes the overlay");

    // Zoom out: the cage edges stay visible at every zoom (they are batched,
    // not dropped), while bulk neutral dots may be omitted on a dense grid.
    f.camera.setScale(0.25f);
    f.driver.updateFrame();
    const QImage dense = render();
    check(dense != cage, "zoomed-out overlay still draws the cage and selection");
    int denseOpaque = 0;
    for (int y = 0; y < dense.height(); ++y) {
        for (int x = 0; x < dense.width(); ++x) {
            if (qAlpha(dense.pixel(x, y)) > 20)
                ++denseOpaque;
        }
    }
    check(denseOpaque > 0, "dense zoomed-out cage is not blank");

    // Measure the interior lattice away from the outer border and the selected
    // handle: a dashed-bounds-only LOD leaves this region empty, while a visible
    // cage still spans the mesh.
    QRectF denseBounds;
    for (int i = 0; i < f.vertexCount(f.a); ++i) {
        const QPointF p = f.screen(f.a, i);
        if (i == 0) {
            denseBounds = QRectF(p, QSizeF());
        } else {
            denseBounds.setLeft(std::min(denseBounds.left(), p.x()));
            denseBounds.setRight(std::max(denseBounds.right(), p.x()));
            denseBounds.setTop(std::min(denseBounds.top(), p.y()));
            denseBounds.setBottom(std::max(denseBounds.bottom(), p.y()));
        }
    }
    const QRectF interior = denseBounds.adjusted(2.5, 2.5, -2.5, -2.5);
    const QPointF selectedPos = f.screen(f.a, v);
    int interiorOpaque = 0;
    for (int y = 0; y < dense.height(); ++y) {
        for (int x = 0; x < dense.width(); ++x) {
            const QPointF center(x + 0.5, y + 0.5);
            if (!interior.contains(center))
                continue;
            if (QLineF(center, selectedPos).length() <= 5.0)
                continue;
            if (qAlpha(dense.pixel(x, y)) > 20)
                ++interiorOpaque;
        }
    }
    check(interiorOpaque > 8, "the dense zoomed-out cage keeps its interior grid visible");
}

void TestFfdEditPoints::spacingAndCustomMesh() {
    Fixture f;
    f.activate({f.a});
    ctrl::FFDParam param;
    param.falloff = false;
    f.driver.updateParam(param);
    const int v = f.nearestVertexIndex(f.a, QVector2D(32.0f, 32.0f));
    const QPointF p = f.screen(f.a, v);
    dragBetween(f, p, p + QPointF(10.0, 0.0));
    check(f.editor()->panelState().activeIsImageGrid
              && f.editor()->panelState().imageSpacing == 16,
          "image grid active layer exposes its spacing");
    const int oldCount = f.vertexCount(f.a);
    check(f.editor()->selection().selectedCount() >= 1, "selection exists before spacing change");
    check(f.driver.ffdSetImageSpacing(8), "spacing change accepted");
    f.driver.flushPendingBlend();
    f.driver.updateFrame();
    check(f.vertexCount(f.a) != oldCount, "spacing change rebuilt the grid");
    check(f.editor()->panelState().imageSpacing == 8, "panel reports the new spacing");
    check(f.editor()->selection().selectedCount() == 0,
          "spacing topology change clears selection");
    // The deformation survives through the transition/remap path (not reset).
    const QVector<gl::Vector3> restAfter = f.restPositions(f.a);
    const QVector<gl::Vector3> keyAfter = f.currentPositions(f.a);
    check(!keyAfter.isEmpty() && keyAfter.size() == restAfter.size(),
          "the FFD key was remapped to the new grid");
    bool anyDeformed = false;
    for (int i = 0; i < keyAfter.size(); ++i) {
        if (!posNear(keyAfter[i], restAfter[i], 0.05f)) { anyDeformed = true; break; }
    }
    check(anyDeformed, "the existing deformation remains after spacing change");
    undoBlend(f);
    f.driver.updateFrame();
    check(f.editor()->panelState().imageSpacing == 16 && f.vertexCount(f.a) == oldCount,
          "one undo restores the original grid spacing/count");

    // A custom MeshKey layer reports the read-only custom mesh count and offers
    // no spacing field.
    Fixture meshFix;
    meshFix.animator.setFrame(0);
    auto* mesh = new core::MeshKey();
    meshFix.c->timeLine()->adoptKey(core::TimeKeyType_Mesh, 0, mesh);
    QVector<QVector2D> tri;
    tri << QVector2D(0, 0) << QVector2D(32, 0) << QVector2D(0, 32);
    QVector<core::MeshVtx*> refs(3, nullptr);
    core::MeshFace* face = nullptr;
    meshFix.project.commandStack().push(mesh->createTrianglePusher(tri, refs, &face));
    meshFix.project.commandStack().clear();
    mesh->updateVtxIndices();
    mesh->updateGLAttribute();
    meshFix.driver.updateFrame();
    meshFix.activate({meshFix.c});
    const ctrl::FFDViewState customState = meshFix.editor()->panelState();
    check(customState.ready && customState.activeIsCustomMesh
              && !customState.activeIsImageGrid,
          "a custom mesh reports read-only custom mesh state");
    check(customState.customMeshPoints == 3, "custom mesh point count is reported");
}

QTEST_MAIN(TestFfdEditPoints)
#include "ffd_edit_points.moc"
