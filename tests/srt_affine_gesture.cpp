// Exact single-target world-space Rotate/Scale gestures on the affine
// foundation.
//
// Covers the solve math and pivot invariant, exact world rotation and
// content-axis/isotropic scaling under rotated+nonuniform+sheared parents,
// authored-shear axis scaling, sample-count independence, reflection/negative
// scale and singular/range refusal, the channel-aware aggregate gesture
// (created keys, events, one undo/redo, in-place key no-clobber), preview/gizmo
// updates from the solved affine, press parameter/frame pinning and mid-drag
// abort, and the preserved identity/similarity behaviour.
//
// harness: Qt Test (QTEST_MAIN: SRTEditor/MoveMode use QWidget/QCursor paths;
// offscreen, no window).
#include <QApplication>
#include <QCursor>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QTest>
#include <QVector>
#include <QVector2D>
#include <array>
#include <cmath>
#include <limits>
#include <memory>

#include "XCAssert.h"
#include "XCReport.h"
#include "cmnd/BasicCommands.h"
#include "cmnd/Stack.h"
#include "core/AbstractCursor.h"
#include "core/CameraInfo.h"
#include "core/ChannelKey.h"
#include "core/ChannelSpec.h"
#include "core/ChannelTrack.h"
#include "core/FolderNode.h"
#include "core/KeyProportional.h"
#include "core/Linear2.h"
#include "core/Project.h"
#include "core/SRTExpans.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/SRTEditor.h"
#include "ctrl/SRTParam.h"
#include "ctrl/srt/srt_Symbol.h"
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_AffineSolve.h"
#include "ctrl/srt/srt_ContentBounds.h"
#include "gui/theme/Colors.h"
#include "util/Easing.h"

// Project.cpp references this GUI entry point for the optional .aemus sidecar.
#include "gui/AudioPlaybackWidget.h"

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
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace {

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

bool nearf(float aLhs, float aRhs, float aEps = 1.0e-3f) {
    return std::fabs(aLhs - aRhs) <= aEps;
}

bool nearVec(const QVector2D& aLhs, const QVector2D& aRhs, float aEps = 0.05f) {
    return (aLhs - aRhs).length() <= aEps;
}

bool finiteVec(const QVector2D& aValue) {
    return std::isfinite(aValue.x()) && std::isfinite(aValue.y());
}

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

core::FolderNode* addFolder(
    core::FolderNode& aParent, const char* aName, const QVector2D& aPos,
    const QRect& aRect = QRect(-50, -25, 100, 50)
) {
    auto* node = new core::FolderNode(QString::fromLatin1(aName));
    node->setDefaultPosture(aPos);
    node->setInitialRect(aRect);
    aParent.children().pushBack(node);
    return node;
}

struct Fixture {
    TestAnimator animator;
    core::Project project;
    core::FolderNode* top = nullptr;
    TestLogger logger;
    ctrl::DriverResources resources;
    NullStyle style;
    std::unique_ptr<ctrl::Driver> driver;
    core::CameraInfo camera;
    core::AbstractCursor cursor;
    QVector<QPair<int, QVector<core::ObjectNode*>>> events;

    explicit Fixture(int aFrame = 10):
        project(QStringLiteral("srt_affine_gesture.anie"), animator, nullptr) {
        animator.setFrame(aFrame);
        camera.reset(QSize(800, 600), 1.0, QSize(800, 600), QPoint(0, 0));
        top = new core::FolderNode(QStringLiteral("top"));
        project.objectTree().grabTopNode(top);
        driver = std::make_unique<ctrl::Driver>(project, resources, style, logger);
        (void)project.onTimeLineModified.connect([this](core::TimeLineEvent& aEvent, bool aUndo) {
            if (driver) {
                driver->updateKey(aEvent, aUndo);
            }
            QVector<core::ObjectNode*> nodes;
            for (const core::TimeLineEvent::Target& target : aEvent.targets()) {
                if (target.node && !nodes.contains(target.node)) {
                    nodes.push_back(target.node);
                }
            }
            for (const core::TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
                if (target.node && !nodes.contains(target.node)) {
                    nodes.push_back(target.node);
                }
            }
            events.push_back({ int(aEvent.type()), nodes });
        });
        driver->updateFrame();
    }

    core::FolderNode* addNode(
        const char* aName, const QVector2D& aPos, const QRect& aRect = QRect(-50, -25, 100, 50)
    ) {
        return addFolder(*top, aName, aPos, aRect);
    }

    void clearEvents() { events.clear(); }
    void clearStack() { project.commandStack().clear(); }

    QVector2D basePos(const core::ObjectNode& aNode) const {
        const core::TimeLine& line = *aNode.timeLine();
        return QVector2D(
            line.channelBaseValue(core::TimeKeyType_Move, 0),
            line.channelBaseValue(core::TimeKeyType_Move, 1)
        );
    }
    QVector2D baseCentroid(const core::ObjectNode& aNode) const {
        const core::TimeLine& line = *aNode.timeLine();
        return QVector2D(
            line.channelBaseValue(core::TimeKeyType_Move, 2),
            line.channelBaseValue(core::TimeKeyType_Move, 3)
        );
    }
    float baseRotate(const core::ObjectNode& aNode) const {
        return aNode.timeLine()->channelBaseValue(core::TimeKeyType_Rotate, 0);
    }
    QVector2D baseScale(const core::ObjectNode& aNode) const {
        const core::TimeLine& line = *aNode.timeLine();
        return QVector2D(
            line.channelBaseValue(core::TimeKeyType_Scale, 0),
            line.channelBaseValue(core::TimeKeyType_Scale, 1)
        );
    }
    float baseShear(const core::ObjectNode& aNode) const {
        return aNode.timeLine()->channelBaseValue(core::TimeKeyType_Shear, 0);
    }
    int keyCount(const core::ObjectNode& aNode, core::TimeKeyType aType, int aComponent) const {
        const core::ChannelTrack* track = aNode.timeLine()->channelTrack(aType, aComponent);
        return track ? track->keyCount() : 0;
    }

    core::ChannelKey* pushKey(
        core::ObjectNode& aNode, core::TimeKeyType aType, int aComponent, int aFrame,
        float aValue, const util::Easing::Param& aEasing = util::Easing::defaultParam(),
        bool aLinked = true, bool aProportional = false
    ) {
        auto* key = new core::ChannelKey(aType, aComponent);
        key->setFrame(aFrame);
        key->setValue(aValue);
        key->easing() = aEasing;
        key->setLinked(aLinked);
        if (aProportional) {
            key->setProportional(true);
            core::KeyProportional state;
            state.timeValid = true;
            state.timeWeight = 0.25f;
            state.leftId = key->id();
            key->setProportionalState(state);
        }
        project.commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
        project.commandStack().push(
            aNode.timeLine()->createChannelPusher(aType, aComponent, aFrame, key)
        );
        return key;
    }

    QPointF screenOf(const QVector2D& aWorld) const {
        return camera.toScreenPos(aWorld).toPointF();
    }

    void press(const QVector2D& aWorld, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        const QPointF p = screenOf(aWorld);
        QMouseEvent event(
            QEvent::MouseButtonPress, p, p, p, Qt::LeftButton, Qt::LeftButton, aMods
        );
        cursor.setMousePress(&event, camera);
        driver->updateCursor(cursor, camera);
    }
    void move(const QVector2D& aWorld, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        const QPointF p = screenOf(aWorld);
        QMouseEvent event(QEvent::MouseMove, p, p, p, Qt::NoButton, Qt::LeftButton, aMods);
        cursor.setMouseMove(&event, camera);
        driver->updateCursor(cursor, camera);
    }
    void release(const QVector2D& aWorld, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        const QPointF p = screenOf(aWorld);
        QMouseEvent event(
            QEvent::MouseButtonRelease, p, p, p, Qt::LeftButton, Qt::NoButton, aMods
        );
        cursor.setMouseRelease(&event, camera);
        driver->updateCursor(cursor, camera);
    }
    void dragPath(const QVector2D& aPress, const QVector<QVector2D>& aPoints) {
        press(aPress);
        for (const QVector2D& point : aPoints) {
            move(point);
        }
        release(aPoints.isEmpty() ? aPress : aPoints.last());
    }

    ctrl::SRTParam srtParam(int aMode = 0) const {
        ctrl::SRTParam param;
        param.mode = aMode;
        return param;
    }
    void chooseSRT(const QVector<core::ObjectNode*>& aSelection, const ctrl::SRTParam& aParam) {
        driver->setTool(ctrl::ToolType_SRT);
        driver->updateParam(aParam);
        driver->updateFrame();
        core::ObjectNode* represent = aSelection.size() == 1 ? aSelection.first() : nullptr;
        driver->setSelection(represent, aSelection);
        driver->updateFrame();
    }
};

struct WorldCorners {
    std::array<QVector2D, 4> p;
};

WorldCorners worldCorners(core::ObjectNode& aNode, const QRectF& aRect) {
    const QMatrix4x4 world = aNode.timeLine()->current().srt().worldCSRTMatrix();
    const QPointF points[4] = {
        aRect.topLeft(), aRect.topRight(), aRect.bottomRight(), aRect.bottomLeft()
    };
    WorldCorners out;
    for (int i = 0; i < 4; ++i) {
        out.p[i] = world.map(QVector3D(float(points[i].x()), float(points[i].y()), 0.0f))
            .toVector2D();
    }
    return out;
}

QVector2D pivotWorldOf(core::ObjectNode& aNode) {
    const auto& srt = aNode.timeLine()->current().srt();
    return srt.parentMatrix().map(QVector3D(srt.pos())).toVector2D();
}

QVector2D rotationKnobWorld(core::ObjectNode& aNode, const QRectF& aRect) {
    const WorldCorners corners = worldCorners(aNode, aRect);
    const QVector2D center =
        (corners.p[0] + corners.p[1] + corners.p[2] + corners.p[3]) * 0.25f;
    const QVector2D topMid = (corners.p[0] + corners.p[1]) * 0.5f;
    QVector2D outward = topMid - center;
    if (outward.length() < 0.001f) {
        outward = QVector2D(0.0f, -1.0f);
    }
    return topMid + outward.normalized() * 18.0f;
}

QVector2D rightEdgeMidWorld(core::ObjectNode& aNode, const QRectF& aRect) {
    const WorldCorners c = worldCorners(aNode, aRect);
    return (c.p[1] + c.p[2]) * 0.5f;
}

QVector2D topEdgeMidWorld(core::ObjectNode& aNode, const QRectF& aRect) {
    const WorldCorners c = worldCorners(aNode, aRect);
    return (c.p[0] + c.p[1]) * 0.5f;
}

QVector2D cornerWorld(core::ObjectNode& aNode, const QRectF& aRect, int aIndex) {
    return worldCorners(aNode, aRect).p[aIndex];
}

core::Linear2 localAffineOf(const core::ObjectNode& aNode) {
    const core::TimeLine& line = *aNode.timeLine();
    return core::Linear2::fromRotateScaleShear(
        line.current().srt().rotate(), line.current().srt().scale(),
        line.current().srt().shear()
    );
}

QVector2D rotateAbout(const QVector2D& aPoint, const QVector2D& aPivot, float aRadians) {
    const core::Linear2 rot = core::Linear2::rotation(aRadians);
    return aPivot + rot.map(aPoint - aPivot);
}

// Builds grand -> parent (rotated, non-uniformly scaled, sheared) -> child.
core::FolderNode* addAffineChild(Fixture& aFixture, const QRect& aRect = QRect(-50, -25, 100, 50)) {
    auto* grand = aFixture.addNode("grand", QVector2D(25.0f, -15.0f), QRect());
    grand->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.45f);
    auto* parent = addFolder(*grand, "affine-parent", QVector2D(15.0f, 10.0f), QRect());
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.55f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 2.1f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.45f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.3f);
    auto* child = addFolder(*parent, "affine-child", QVector2D(35.0f, 22.0f), aRect);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 2, 11.0f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 3, -7.0f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.35f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.25f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.8f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.2f);
    aFixture.driver->updateFrame();
    return child;
}

void drapRotationSamplesForKnob(
    Fixture& aFixture, core::ObjectNode& aNode, const QVector2D& aKnob,
    const QVector2D& aPivot, float aRadians, int aSamples
) {
    (void)aNode;
    QVector<QVector2D> points;
    for (int i = 1; i <= aSamples; ++i) {
        const float angle = aRadians * float(i) / float(aSamples);
        points.push_back(rotateAbout(aKnob, aPivot, angle));
    }
    aFixture.dragPath(aKnob, points);
}

void drapRotationSamples(
    Fixture& aFixture, core::ObjectNode& aNode, const QRectF& aRect,
    const QVector2D& aPivot, float aRadians, int aSamples
) {
    drapRotationSamplesForKnob(
        aFixture, aNode, rotationKnobWorld(aNode, aRect), aPivot, aRadians, aSamples
    );
}

void dragUniformScaleSamples(
    Fixture& aFixture, core::ObjectNode& aNode, const QRectF& aRect,
    int aCorner, const QVector2D& aPivot, float aFactor, int aSamples
) {
    const QVector2D corner = cornerWorld(aNode, aRect, aCorner);
    const QVector2D direction = corner - aPivot;
    QVector<QVector2D> points;
    for (int i = 1; i <= aSamples; ++i) {
        const float partial = 1.0f + (aFactor - 1.0f) * float(i) / float(aSamples);
        points.push_back(aPivot + direction * partial);
    }
    aFixture.dragPath(corner, points);
}

// Drags an axis handle to a pointer whose B-coordinate along `aAxis` scales by
// `aFactor`. Returns B's inverse and press B-coordinate through aOutB/aOutU0 if wanted.
struct AxisPointerInfo {
    double invB[4] = {1, 0, 0, 1};
    QVector2D pressContentLinear;
};

AxisPointerInfo axisPointerInfo(
    core::ObjectNode& aNode, const QVector2D& aPivot, const QVector2D& aPress
) {
    const auto& srt = aNode.timeLine()->current().srt();
    const QMatrix4x4 parent = srt.parentMatrix();
    core::Linear2 pLin(
        parent(0, 0), parent(0, 1), parent(1, 0), parent(1, 1)
    );
    const core::Linear2 b = pLin * localAffineOf(aNode);
    AxisPointerInfo out;
    core::Linear2 invB;
    if (b.inverted(invB)) {
        out.invB[0] = invB.xx;
        out.invB[1] = invB.xy;
        out.invB[2] = invB.yx;
        out.invB[3] = invB.yy;
    }
    const QVector2D d = aPress - aPivot;
    out.pressContentLinear = QVector2D(
        float(out.invB[0] * d.x() + out.invB[1] * d.y()),
        float(out.invB[2] * d.x() + out.invB[3] * d.y())
    );
    return out;
}

QVector2D axisPointerForFactor(
    core::ObjectNode& aNode, const QRect& aRect, const QVector2D& aPivot,
    int aAxis, double aFactor
) {
    const QVector2D press = aAxis == 0 ? rightEdgeMidWorld(aNode, QRectF(aRect))
                                       : topEdgeMidWorld(aNode, QRectF(aRect));
    const AxisPointerInfo info = axisPointerInfo(aNode, aPivot, press);
    QVector2D u = info.pressContentLinear;
    if (aAxis == 0) {
        u.setX(float(double(u.x()) * aFactor));
    } else {
        u.setY(float(double(u.y()) * aFactor));
    }
    const auto& srt = aNode.timeLine()->current().srt();
    const QMatrix4x4 parent = srt.parentMatrix();
    core::Linear2 pLin(parent(0, 0), parent(0, 1), parent(1, 0), parent(1, 1));
    const core::Linear2 b = pLin * localAffineOf(aNode);
    return aPivot + QVector2D(
        float(b.xx * u.x() + b.xy * u.y()),
        float(b.yx * u.x() + b.yy * u.y())
    );
}

void testDirectSolveAndPivotInvariant() {
    using namespace core;
    using namespace ctrl::srt;

    AffineBase base;
    base.pos = QVector2D(35.0f, 22.0f);
    base.centroid = QVector2D(11.0f, -7.0f);
    base.rotate = 0.35f;
    base.scale = QVector2D(1.25f, 0.8f);
    base.shear = 0.2f;
    QMatrix4x4 parent;
    parent.rotate(31.5f, 0.0f, 0.0f, 1.0f);
    parent.scale(2.1f, 0.45f, 1.0f);
    QMatrix4x4 shearM;
    shearM(0, 1) = 0.3f;
    parent = parent * shearM;
    parent.translate(40.0f, 32.0f);

    AffineSolveContext context;
    check(setupAffineSolve(base, parent, context), "an invertible affine parent/local solves");
    const QVector2D pivot = parent.map(QVector3D(base.pos)).toVector2D();
    const double theta = 0.7;
    AffineSolved rotated;
    check(solveWorldRotation(context, theta, rotated), "world rotation solves");
    double gLin[4] = { std::cos(theta), -std::sin(theta), std::sin(theta), std::cos(theta) };
    QVector2D posAfter;
    check(localPositionFromWorldLinear(context, gLin, pivot, posAfter),
          "H(pos) computes");
    check(nearVec(posAfter, base.pos, 0.01f),
          QStringLiteral("pivot q=P(pos) keeps pos unchanged (got %1,%2 expected %3,%4)")
              .arg(posAfter.x()).arg(posAfter.y()).arg(base.pos.x()).arg(base.pos.y())
              .toUtf8().constData());

    // The solved local linear is H_lin * A.
    const Linear2 a0 = Linear2::fromRotateScaleShear(base.rotate, base.scale, base.shear);
    const Linear2 pLin(parent(0, 0), parent(0, 1), parent(1, 0), parent(1, 1));
    Linear2 pInv;
    check(pLin.inverted(pInv), "parent linear inverts");
    const Linear2 hLin2 = pInv * Linear2::rotation(float(theta)) * pLin;
    const Linear2 expectedA = hLin2 * a0;
    const Linear2 solvedA = Linear2::fromRotateScaleShear(
        rotated.values.rotate, rotated.values.scale, rotated.values.shear
    );
    check(nearf(solvedA.xx, expectedA.xx, 1e-3f) && nearf(solvedA.xy, expectedA.xy, 1e-3f)
              && nearf(solvedA.yx, expectedA.yx, 1e-3f)
              && nearf(solvedA.yy, expectedA.yy, 1e-3f),
          "regenerated parameters compose H_lin * A");
    check((rotated.activeMask & kAffineChannelRotate) != 0
              && (rotated.activeMask & kAffineChannelScaleX) != 0
              && (rotated.activeMask & kAffineChannelScaleY) != 0
              && (rotated.activeMask & kAffineChannelShear) != 0,
          "rotation under a non-similarity parent marks all linear channels active");

    AffineSolved axis;
    check(solveAxisScale(context, 0, 1.6, axis), "axis scale solves");
    const Linear2 expectedAxis = a0 * Linear2(1.6f, 0.0f, 0.0f, 1.0f);
    const Linear2 solvedAxis = Linear2::fromRotateScaleShear(
        axis.values.rotate, axis.values.scale, axis.values.shear
    );
    check(nearf(solvedAxis.xx, expectedAxis.xx, 1e-3f)
              && nearf(solvedAxis.xy, expectedAxis.xy, 1e-3f)
              && nearf(solvedAxis.yx, expectedAxis.yx, 1e-3f)
              && nearf(solvedAxis.yy, expectedAxis.yy, 1e-3f),
          "A_new = A * diag(s,1) for content-axis scaling");
    check(nearf(axis.values.rotate, base.rotate) && nearf(axis.values.shear, base.shear / 1.6f),
          "axis X preserves rotation and folds shear by 1/s");

    AffineSolved uniform;
    check(solveUniformScale(context, -0.5, uniform), "reflection uniform scale solves");
    check(nearf(uniform.values.rotate, base.rotate)
              && nearf(uniform.values.scale.x(), -0.5f * base.scale.x())
              && nearf(uniform.values.scale.y(), -0.5f * base.scale.y())
              && nearf(uniform.values.shear, base.shear),
          "uniform scale is s*A with the press branch preserved");

    // Guards: singular parent, singular local A, zero factors and non-finite input.
    QMatrix4x4 singularParent = parent;
    singularParent(0, 0) = 0.0f;
    singularParent(1, 0) = 0.0f;
    AffineSolveContext bad;
    check(!setupAffineSolve(base, singularParent, bad), "singular parent pauses affine setup");
    AffineBase singularBase = base;
    singularBase.scale = QVector2D(0.0f, 1.0f);
    check(!setupAffineSolve(singularBase, parent, bad), "singular local A pauses affine setup");
    check(!solveUniformScale(context, 0.0, uniform), "zero uniform factor is refused");
    check(!solveAxisScale(context, 0, 0.0, axis), "zero axis factor is refused");
    check(!solveAxisScale(context, 0, std::numeric_limits<double>::quiet_NaN(), axis),
          "non-finite factor is refused");
}

void testExactWorldRotationUnderAffineParent() {
    Fixture f;
    const QRect rect(-50, -25, 100, 50);
    core::FolderNode* child = addAffineChild(f, rect);
    f.chooseSRT({ child }, f.srtParam());
    f.driver->updateFrame();

    const QRectF r(rect);
    const WorldCorners before = worldCorners(*child, r);
    const QVector2D pivot = pivotWorldOf(*child);
    const QVector2D beforePos = f.basePos(*child);
    const QVector2D beforeCentroid = f.baseCentroid(*child);
    const QVector2D beforeWorld = before.p[0];
    const float theta = 0.55f;

    f.clearEvents();
    drapRotationSamples(f, *child, r, pivot, theta, 1);
    f.driver->updateFrame();

    const WorldCorners after = worldCorners(*child, r);
    for (int i = 0; i < 4; ++i) {
        const QVector2D expected = rotateAbout(before.p[i], pivot, theta);
        check(nearVec(after.p[i], expected, 0.03f),
              QStringLiteral("world corner %1 matches exact rotation about P(pos) (got %2,%3 expected %4,%5)")
                  .arg(i).arg(after.p[i].x()).arg(after.p[i].y())
                  .arg(expected.x()).arg(expected.y()).toUtf8().constData());
    }
    check(nearVec(pivotWorldOf(*child), pivot, 0.01f),
          "the symbol pivot P(pos) stays fixed under world rotation");
    check(f.basePos(*child) == beforePos, "the local position is unchanged by rotation about P(pos)");
    check(f.baseCentroid(*child) == beforeCentroid, "the centroid is unchanged");
    check((beforeWorld - pivot).length() > 1.0f, "the test rotates a real non-pivot corner");
    check(!f.events.isEmpty(), "the rotation gesture announced an event");
}

void testExactAxisAndUniformScaleUnderAffineParent() {
    // Axis X under rotated + nonuniform + sheared parent.
    {
        Fixture f;
        const QRect rect(-100, -150, 200, 300);
        core::FolderNode* child = addAffineChild(f, rect);
        // No local shear: geometry is clean for the axis expectation.
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.0f);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();

        const QRectF r(rect);
        const WorldCorners before = worldCorners(*child, r);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D press = rightEdgeMidWorld(*child, r);
        const QVector2D movePoint = axisPointerForFactor(*child, rect, pivot, 0, 1.75);
        const QVector2D beforePos = f.basePos(*child);
        const QVector2D beforeScale = f.baseScale(*child);
        const float beforeRotate = f.baseRotate(*child);

        f.dragPath(press, { movePoint });
        f.driver->updateFrame();

        // Exact world G = B diag(s,1) B^-1 about q, from the press basis.
        const auto& srt = child->timeLine()->current().srt();
        const QMatrix4x4 parent = srt.parentMatrix();
        core::Linear2 pLin(parent(0, 0), parent(0, 1), parent(1, 0), parent(1, 1));
        const core::Linear2 a0 = core::Linear2::fromRotateScaleShear(
            beforeRotate, beforeScale, 0.0f
        );
        const core::Linear2 b0 = pLin * a0;
        core::Linear2 b0Inv;
        check(b0.inverted(b0Inv), "press B inverts");
        const core::Linear2 gLin = b0 * core::Linear2(1.75f, 0.0f, 0.0f, 1.0f) * b0Inv;
        const WorldCorners after = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            const QVector2D expected = pivot + gLin.map(before.p[i] - pivot);
            check(nearVec(after.p[i], expected, 0.04f),
                  QStringLiteral("axis X world corner %1 matches B diag(s,1) B^-1 (got %2,%3 expected %4,%5)")
                      .arg(i).arg(after.p[i].x()).arg(after.p[i].y())
                      .arg(expected.x()).arg(expected.y()).toUtf8().constData());
        }
        check(nearVec(pivotWorldOf(*child), pivot, 0.01f), "axis X pivot stays fixed");
        check(f.basePos(*child) == beforePos, "axis X leaves local pos unchanged");
        check(nearf(f.baseRotate(*child), beforeRotate, 1e-3f),
              "axis X leaves Rotate unchanged");
        check(nearf(f.baseScale(*child).x(), beforeScale.x() * 1.75f, 0.002f)
                  && nearf(f.baseScale(*child).y(), beforeScale.y(), 1e-3f),
              "axis X scales the content X axis only");
        check(nearf(f.baseShear(*child), 0.0f, 1e-4f), "zero authored shear stays zero");
    }

    // Uniform corner scale under the same affine/sheared parent: isotropic world
    // scaling, which is s*A locally.
    {
        Fixture f;
        const QRect rect(-50, -25, 100, 50);
        core::FolderNode* child = addAffineChild(f, rect);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();

        const QRectF r(rect);
        const WorldCorners before = worldCorners(*child, r);
        const QVector2D pivot = pivotWorldOf(*child);
        const float factor = 1.6f;
        const QVector2D press = cornerWorld(*child, r, 2);
        const QVector2D movePoint = pivot + (press - pivot) * factor;
        const QVector2D beforePos = f.basePos(*child);
        const float beforeRotate = f.baseRotate(*child);
        const float beforeShear = f.baseShear(*child);
        const QVector2D beforeScale = f.baseScale(*child);

        f.dragPath(press, { movePoint });
        f.driver->updateFrame();

        const WorldCorners after = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            const QVector2D expected = pivot + (before.p[i] - pivot) * factor;
            check(nearVec(after.p[i], expected, 0.04f),
                  QStringLiteral("uniform corner world corner %1 is isotropic about q (got %2,%3 expected %4,%5)")
                      .arg(i).arg(after.p[i].x()).arg(after.p[i].y())
                      .arg(expected.x()).arg(expected.y()).toUtf8().constData());
        }
        check(nearVec(pivotWorldOf(*child), pivot, 0.01f),
              "uniform corner pivot stays fixed");
        check(f.basePos(*child) == beforePos, "uniform corner leaves local pos unchanged");
        check(nearf(f.baseRotate(*child), beforeRotate, 1e-3f)
                  && nearf(f.baseShear(*child), beforeShear, 1e-3f)
                  && nearf(f.baseScale(*child).x(), beforeScale.x() * factor, 0.002f)
                  && nearf(f.baseScale(*child).y(), beforeScale.y() * factor, 0.002f),
              "uniform corner is s*A in the local parameters");
    }
}

void testAuthoredShearAxisScale() {
    Fixture f;
    const QRect rect(-100, -150, 200, 300);
    core::FolderNode* child = addAffineChild(f, rect);
    f.chooseSRT({ child }, f.srtParam());
    f.driver->updateFrame();

    const QRectF r(rect);
    const QVector2D beforeRotateVec = QVector2D(f.baseRotate(*child), f.baseShear(*child));
    const QVector2D beforeScale = f.baseScale(*child);
    const float beforeShear = f.baseShear(*child);
    const QVector2D pivot = pivotWorldOf(*child);
    const WorldCorners before = worldCorners(*child, r);

    const double factor = 1.5;
    const QVector2D press = rightEdgeMidWorld(*child, r);
    const QVector2D movePoint = axisPointerForFactor(*child, rect, pivot, 0, factor);
    f.dragPath(press, { movePoint });
    f.driver->updateFrame();

    check(nearf(f.baseRotate(*child), beforeRotateVec.x(), 1e-3f),
          "authored-shear axis X keeps Rotate");
    check(nearf(f.baseScale(*child).x(), beforeScale.x() * factor, 0.003f)
              && nearf(f.baseScale(*child).y(), beforeScale.y(), 1e-3f),
          "authored-shear axis X scales only content X");
    check(nearf(f.baseShear(*child), beforeShear / factor, 0.003f),
          "authored shear folds to k/s on content X scaling");

    const QMatrix4x4 parent = child->timeLine()->current().srt().parentMatrix();
    core::Linear2 pLin(parent(0, 0), parent(0, 1), parent(1, 0), parent(1, 1));
    const core::Linear2 a0 = core::Linear2::fromRotateScaleShear(
        beforeRotateVec.x(), beforeScale, beforeShear
    );
    const core::Linear2 b0 = pLin * a0;
    core::Linear2 b0Inv;
    check(b0.inverted(b0Inv), "authored-shear B inverts");
    const core::Linear2 gLin = b0 * core::Linear2(factor, 0.0f, 0.0f, 1.0f) * b0Inv;
    const WorldCorners after = worldCorners(*child, r);
    for (int i = 0; i < 4; ++i) {
        const QVector2D expected = pivot + gLin.map(before.p[i] - pivot);
        check(nearVec(after.p[i], expected, 0.05f),
              QStringLiteral("authored-shear axis X corner %1 matches G (got %2,%3 expected %4,%5)")
                  .arg(i).arg(after.p[i].x()).arg(after.p[i].y())
                  .arg(expected.x()).arg(expected.y()).toUtf8().constData());
    }

    // Scale Y on the same authored-shear layer folds shear by *s.
    Fixture y;
    core::FolderNode* childY = addAffineChild(y, rect);
    y.chooseSRT({ childY }, y.srtParam());
    y.driver->updateFrame();
    const QVector2D pivotY = pivotWorldOf(*childY);
    const QVector2D beforeScaleY = y.baseScale(*childY);
    const float beforeShearY = y.baseShear(*childY);
    const float beforeRotateY = y.baseRotate(*childY);
    const QVector2D pressY = topEdgeMidWorld(*childY, r);
    const QVector2D moveY = axisPointerForFactor(*childY, rect, pivotY, 1, factor);
    y.dragPath(pressY, { moveY });
    y.driver->updateFrame();
    check(nearf(y.baseRotate(*childY), beforeRotateY, 1e-3f)
              && nearf(y.baseScale(*childY).x(), beforeScaleY.x(), 1e-3f)
              && nearf(y.baseScale(*childY).y(), beforeScaleY.y() * factor, 0.003f)
              && nearf(y.baseShear(*childY), beforeShearY * factor, 0.003f),
          "authored sheer axis Y scales content Y and folds k*s");
}

void testSampleCountIndependence() {
    const QRect rect(-50, -25, 100, 50);
    const float theta = 0.5f;

    Fixture one;
    core::FolderNode* oneChild = addAffineChild(one, rect);
    one.chooseSRT({ oneChild }, one.srtParam());
    one.driver->updateFrame();
    drapRotationSamples(one, *oneChild, QRectF(rect), pivotWorldOf(*oneChild), theta, 1);

    Fixture many;
    core::FolderNode* manyChild = addAffineChild(many, rect);
    many.chooseSRT({ manyChild }, many.srtParam());
    many.driver->updateFrame();
    drapRotationSamples(many, *manyChild, QRectF(rect), pivotWorldOf(*manyChild), theta, 4);

    check(nearf(one.baseRotate(*oneChild), many.baseRotate(*manyChild), 0.003f)
              && nearVec(one.baseScale(*oneChild), many.baseScale(*manyChild), 0.003f)
              && nearf(one.baseShear(*oneChild), many.baseShear(*manyChild), 0.003f),
          "one-sample and four-sample affine rotation end at the same channels");

    // Axis scale sample-count independence.
    const QRect axisRect(-100, -150, 200, 300);
    Fixture oneScale;
    core::FolderNode* oneScaleChild = addAffineChild(oneScale, axisRect);
    oneScale.chooseSRT({ oneScaleChild }, oneScale.srtParam());
    oneScale.driver->updateFrame();
    {
        const QRectF r(axisRect);
        const QVector2D pivot = pivotWorldOf(*oneScaleChild);
        const QVector2D press = rightEdgeMidWorld(*oneScaleChild, r);
        const QVector2D movePoint = axisPointerForFactor(*oneScaleChild, axisRect, pivot, 0, 1.8);
        oneScale.dragPath(press, { movePoint });
    }
    Fixture manyScale;
    core::FolderNode* manyScaleChild = addAffineChild(manyScale, axisRect);
    manyScale.chooseSRT({ manyScaleChild }, manyScale.srtParam());
    manyScale.driver->updateFrame();
    {
        const QRectF r(axisRect);
        const QVector2D pivot = pivotWorldOf(*manyScaleChild);
        const QVector2D press = rightEdgeMidWorld(*manyScaleChild, r);
        const QVector2D movePoint = axisPointerForFactor(*manyScaleChild, axisRect, pivot, 0, 1.8);
        QVector<QVector2D> path;
        for (int i = 1; i <= 4; ++i) {
            path.push_back(press + (movePoint - press) * (float(i) / 4.0f));
        }
        manyScale.dragPath(press, path);
    }
    check(nearVec(oneScale.baseScale(*oneScaleChild),
                  manyScale.baseScale(*manyScaleChild), 0.003f)
              && nearf(oneScale.baseShear(*oneScaleChild),
                       manyScale.baseShear(*manyScaleChild), 0.003f),
          "one-sample and four-sample axis scale end at the same channels");

    // Uniform corner scale sample-count independence.
    Fixture oneUniform;
    core::FolderNode* oneUniformChild = addAffineChild(oneUniform, rect);
    oneUniform.chooseSRT({ oneUniformChild }, oneUniform.srtParam());
    oneUniform.driver->updateFrame();
    dragUniformScaleSamples(oneUniform, *oneUniformChild, QRectF(rect), 2,
                            pivotWorldOf(*oneUniformChild), 1.7f, 1);
    Fixture manyUniform;
    core::FolderNode* manyUniformChild = addAffineChild(manyUniform, rect);
    manyUniform.chooseSRT({ manyUniformChild }, manyUniform.srtParam());
    manyUniform.driver->updateFrame();
    dragUniformScaleSamples(manyUniform, *manyUniformChild, QRectF(rect), 2,
                            pivotWorldOf(*manyUniformChild), 1.7f, 4);
    check(nearVec(oneUniform.baseScale(*oneUniformChild),
                  manyUniform.baseScale(*manyUniformChild), 0.003f)
              && nearf(oneUniform.baseRotate(*oneUniformChild),
                       manyUniform.baseRotate(*manyUniformChild), 0.003f),
          "one-sample and four-sample uniform corner scale end at the same channels");
}

void testNegativeScaleReflectionAndRefusalPolicy() {
    const QRect rect(-50, -25, 100, 50);

    // Uniform corner crossing the pivot: negative factor keeps Rotate and flips
    // both scale signs (legacy corner-scale branch), mapping world isotropically.
    {
        Fixture f;
        core::FolderNode* child = f.addNode("reflect", QVector2D(120.0f, 140.0f), rect);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.3f);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.2f);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.8f);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.15f);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const WorldCorners before = worldCorners(*child, r);
        const float beforeRotate = f.baseRotate(*child);
        const float beforeShear = f.baseShear(*child);
        const QVector2D corner = cornerWorld(*child, r, 2);
        const float factor = -0.6f;
        f.dragPath(corner, { pivot + (corner - pivot) * factor });
        f.driver->updateFrame();
        const WorldCorners after = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            check(nearVec(after.p[i], pivot + (before.p[i] - pivot) * factor, 0.05f),
                  QStringLiteral("negative corner scale corner %1 is isotropic (got %2,%3)")
                      .arg(i).arg(after.p[i].x()).arg(after.p[i].y()).toUtf8().constData());
        }
        check(nearf(f.baseRotate(*child), beforeRotate, 1e-3f)
                  && nearf(f.baseShear(*child), beforeShear, 1e-3f)
                  && f.baseScale(*child).x() < 0.0f && f.baseScale(*child).y() < 0.0f,
              "negative corner scale flips both signed scales, keeping Rotate/Shear");
    }

    // Base reflection (negative scale) under generic affine rotation keeps the
    // authored scale signs on the chosen branch and still matches exact rotation.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, -1.25f);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.8f);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(rect);
        const WorldCorners before = worldCorners(*child, r);
        const QVector2D pivot = pivotWorldOf(*child);
        const float theta = 0.4f;
        drapRotationSamples(f, *child, r, pivot, theta, 2);
        f.driver->updateFrame();
        const WorldCorners after = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            check(nearVec(after.p[i], rotateAbout(before.p[i], pivot, theta), 0.05f),
                  QStringLiteral("reflected layer corner %1 rotates exactly").arg(i)
                      .toUtf8().constData());
        }
        check(f.baseScale(*child).x() < 0.0f && f.baseScale(*child).y() > 0.0f,
              "generic rotation keeps the authored reflection signs on its branch");
    }

    // Singular/range: scale factor zero is refused (no command/write); values
    // beyond the channel range are skipped and a later in-range sample resumes
    // from the press snapshot; nothing is NaN/inf.
    {
        Fixture f;
        const QRect refusalRect(-100, -150, 200, 300);
        core::FolderNode* child = addAffineChild(f, refusalRect);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(refusalRect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D press = rightEdgeMidWorld(*child, r);
        const QVector2D zeroPoint = axisPointerForFactor(*child, refusalRect, pivot, 0, 0.0);
        const QVector2D bigPoint = axisPointerForFactor(*child, refusalRect, pivot, 0, 50000.0);
        const QVector2D validPoint = axisPointerForFactor(*child, refusalRect, pivot, 0, 1.5);
        const QVector2D beforeScale = f.baseScale(*child);
        const float beforeShear = f.baseShear(*child);

        // Exactly singular sample alone: no command, no value change.
        f.dragPath(press, { zeroPoint });
        check(f.baseScale(*child) == beforeScale && f.baseShear(*child) == beforeShear,
              "scale factor zero is refused as singular");
        check(f.project.commandStack().undo().isEmpty(),
              "a singular-only drag creates no command");

        // Out-of-range sample alone: no command/write.
        f.clearEvents();
        f.dragPath(press, { bigPoint });
        check(f.baseScale(*child) == beforeScale && f.baseShear(*child) == beforeShear,
              "an out-of-range scale sample writes nothing");
        check(f.project.commandStack().undo().isEmpty(),
              "an out-of-range-only drag creates no command");
        check(!f.logger.logs.isEmpty(), "the refusal is warned once");
        check(finiteVec(f.baseScale(*child)) && std::isfinite(f.baseShear(*child)),
              "no NaN/inf reaches the document");

        // In-range sample after a refused sample in the same gesture commits
        // from the press snapshot; a later out-of-range sample is skipped.
        f.logger.logs.clear();
        f.clearEvents();
        f.press(press);
        f.move(bigPoint);
        f.move(validPoint);
        const QVector2D committed = f.baseScale(*child);
        f.move(bigPoint);
        f.release(bigPoint);
        f.driver->updateFrame();
        check(nearf(committed.x(), beforeScale.x() * 1.5f, 0.005f),
              "the in-range sample commits scale after the refused one");
        check(nearf(f.baseScale(*child).x(), committed.x(), 0.001f),
              "a later out-of-range sample does not overwrite the last valid value");
        check(std::isfinite(f.baseShear(*child)), "the skipped sample stays finite");
        f.project.commandStack().undo();
        check(f.baseScale(*child) == beforeScale && f.baseShear(*child) == beforeShear,
              "one undo restores the press values after the skipped sample");
    }
}

void testAggregatedKeysUndoRedoAndNoClobber() {
    const QRect rect(-50, -25, 100, 50);
    const float theta = 0.45f;

    // Created keys: auto-key creates keys only for the changed linear
    // properties; one aggregate command, one undo removes them all, redo
    // restores; first event PushKey carries all key targets.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D beforeRotateVec(f.baseRotate(*child), f.baseShear(*child));
        const QVector2D beforeScale = f.baseScale(*child);
        f.clearEvents();
        const QVector2D knob = rotationKnobWorld(*child, r);
        f.press(knob);
        f.move(rotateAbout(knob, pivot, theta * 0.5f));
        f.move(rotateAbout(knob, pivot, theta));
        f.release(rotateAbout(knob, pivot, theta));
        f.driver->updateFrame();

        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 1
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 1
                  && f.keyCount(*child, core::TimeKeyType_Scale, 1) == 1
                  && f.keyCount(*child, core::TimeKeyType_Shear, 0) == 1,
              "affine rotation under auto-key creates one key per changed linear channel");
        check(child->timeLine()->hasChannelKey(core::TimeKeyType_Rotate, 0, 10)
                  && child->timeLine()->hasChannelKey(core::TimeKeyType_Scale, 0, 10)
                  && child->timeLine()->hasChannelKey(core::TimeKeyType_Scale, 1, 10)
                  && child->timeLine()->hasChannelKey(core::TimeKeyType_Shear, 0, 10),
              "all created keys sit at the pinned playhead frame");
        check(f.baseRotate(*child) == beforeRotateVec.x()
                  && f.baseScale(*child) == beforeScale
                  && f.baseShear(*child) == beforeRotateVec.y(),
              "auto-key leaves the static bases untouched");
        check(f.events.size() == 2,
              QStringLiteral("one aggregate event per changing sample (%1)")
                  .arg(f.events.size()).toUtf8().constData());
        check(!f.events.isEmpty()
                  && f.events.at(0).first == int(core::TimeLineEvent::Type_PushKey),
              "the first commit event is Type_PushKey");
        check(f.events.size() >= 2
                  && f.events.at(1).first == int(core::TimeLineEvent::Type_ChangeKeyValue),
              "later samples announce Type_ChangeKeyValue");
        const QVector<float> keyedValuesBeforeUndo = {
            child->timeLine()->channelKey(core::TimeKeyType_Rotate, 0, 10)->value(),
            child->timeLine()->channelKey(core::TimeKeyType_Scale, 0, 10)->value(),
            child->timeLine()->channelKey(core::TimeKeyType_Scale, 1, 10)->value(),
            child->timeLine()->channelKey(core::TimeKeyType_Shear, 0, 10)->value()
        };

        f.project.commandStack().undo();
        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 1) == 0
                  && f.keyCount(*child, core::TimeKeyType_Shear, 0) == 0,
              "one undo removes every key the gesture created");
        check(f.project.commandStack().undo().isEmpty(),
              "the gesture was one undo entry");
        f.project.commandStack().redo();
        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 1
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 1
                  && f.keyCount(*child, core::TimeKeyType_Scale, 1) == 1
                  && f.keyCount(*child, core::TimeKeyType_Shear, 0) == 1,
              "redo reinserts all created keys");
        check(nearf(child->timeLine()->channelKey(core::TimeKeyType_Rotate, 0, 10)->value(),
                    keyedValuesBeforeUndo[0], 1e-3f)
                  && nearf(child->timeLine()->channelKey(core::TimeKeyType_Scale, 0, 10)->value(),
                           keyedValuesBeforeUndo[1], 1e-3f)
                  && nearf(child->timeLine()->channelKey(core::TimeKeyType_Scale, 1, 10)->value(),
                           keyedValuesBeforeUndo[2], 1e-3f)
                  && nearf(child->timeLine()->channelKey(core::TimeKeyType_Shear, 0, 10)->value(),
                           keyedValuesBeforeUndo[3], 1e-3f),
              "redo restores the solved key values");
    }

    // Existing keys keep pointer, stable id, easing, linked bit and proportional
    // state; a static Shear base changes in the same gesture/event and undo.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        util::Easing::Param custom;
        custom.type = util::Easing::Type_Cubic;
        core::ChannelKey* rotateKey = f.pushKey(
            *child, core::TimeKeyType_Rotate, 0, 10, f.baseRotate(*child),
            custom, false, true
        );
        core::ChannelKey* scaleXKey = f.pushKey(
            *child, core::TimeKeyType_Scale, 0, 10, f.baseScale(*child).x(),
            custom, false, true
        );
        core::ChannelKey* scaleYKey = f.pushKey(
            *child, core::TimeKeyType_Scale, 1, 10, f.baseScale(*child).y(),
            custom, false, true
        );
        const int rotateId = rotateKey->id();
        const int scaleXId = scaleXKey->id();
        const int scaleYId = scaleYKey->id();
        f.clearStack();
        f.chooseSRT({ child }, f.srtParam()); // autoKey off: Shear stays static base
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const float beforeRotate = rotateKey->value();
        const float beforeShearBase = f.baseShear(*child);
        const QVector2D beforeScaleBase = f.baseScale(*child);
        const float beforeRotateBase = f.baseRotate(*child);
        f.clearEvents();
        drapRotationSamples(f, *child, r, pivot, theta, 2);
        f.driver->updateFrame();

        check(child->timeLine()->channelKey(core::TimeKeyType_Rotate, 0, 10) == rotateKey
                  && child->timeLine()->channelKey(core::TimeKeyType_Scale, 0, 10) == scaleXKey
                  && child->timeLine()->channelKey(core::TimeKeyType_Scale, 1, 10) == scaleYKey,
              "existing Rotate/Scale key pointers are edited in place");
        check(rotateKey->id() == rotateId && scaleXKey->id() == scaleXId
                  && scaleYKey->id() == scaleYId,
              "existing key stable ids survive");
        check(rotateKey->easing() == custom && scaleXKey->easing() == custom
                  && scaleYKey->easing() == custom,
              "existing key easing survives");
        check(!rotateKey->linked() && !scaleXKey->linked() && !scaleYKey->linked(),
              "existing split linked bits survive");
        check(rotateKey->isProportional() && scaleXKey->isProportional()
                  && scaleYKey->isProportional()
                  && rotateKey->proportionalState()->timeWeight == 0.25f
                  && scaleXKey->proportionalState()->leftId == scaleXId,
              "existing proportional state survives");
        check(!nearf(rotateKey->value(), beforeRotate, 0.001f),
              "existing Rotate key value changed");
        check(f.keyCount(*child, core::TimeKeyType_Shear, 0) == 0,
              "static Shear does not create a key with auto-key off");
        check(nearf(f.baseRotate(*child), beforeRotateBase, 1e-5f)
                  && f.baseScale(*child) == beforeScaleBase,
              "existing-key properties leave their bases untouched");
        check(!nearf(f.baseShear(*child), beforeShearBase, 1e-4f),
              "the static Shear base changes in the same aggregate");
        check(f.events.size() == 2
                  && f.events.at(0).first == int(core::TimeLineEvent::Type_ChangeKeyValue),
              "mixed existing-key/base edit announces ChangeKeyValue once per changing sample");
        const QVector2D scaleBefore = f.baseScale(*child);
        const float shearBefore = f.baseShear(*child);
        const float rotateBefore = rotateKey->value();
        f.project.commandStack().undo();
        check(nearf(rotateKey->value(), beforeRotate, 0.001f)
                  && f.baseScale(*child) == beforeScaleBase
                  && nearf(f.baseShear(*child), beforeShearBase, 1e-5f),
              "one undo restores existing keys and the static base");
        f.project.commandStack().redo();
        check(nearf(rotateKey->value(), rotateBefore, 0.001f)
                  && nearf(f.baseShear(*child), shearBefore, 0.001f)
                  && f.baseScale(*child) == scaleBefore,
              "redo reapplies keyed and base edits together");
    }

    // Identity/similarity parent: auto-key rotation only creates the Rotate key;
    // Scale/Shear channels are unchanged and skipped.
    {
        Fixture f;
        core::FolderNode* child = f.addNode("similar", QVector2D(120.0f, 140.0f), rect);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.2f);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.3f);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.7f);
        f.driver->updateFrame();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D beforeScale = f.baseScale(*child);
        const float beforeRotate = f.baseRotate(*child);
        drapRotationSamples(f, *child, r, pivot, 0.4f, 2);
        f.driver->updateFrame();
        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 1,
              "similarity rotation creates the Rotate key");
        check(f.keyCount(*child, core::TimeKeyType_Scale, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 1) == 0
                  && f.keyCount(*child, core::TimeKeyType_Shear, 0) == 0,
              "similarity rotation skips unchanged Scale/Shear channels");
        check(nearf(child->timeLine()->channelKey(core::TimeKeyType_Rotate, 0, 10)->value(),
                    beforeRotate + 0.4f, 0.01f),
              "similarity rotation matches the previous rotation value");
        check(f.baseScale(*child) == beforeScale, "similarity leaves Scale untouched");
    }

    // Forced key flags create only the forced missing keys (Move position pair
    // only, never centroid) even when their values are unchanged.
    {
        Fixture f;
        core::FolderNode* child = f.addNode("forced", QVector2D(120.0f, 140.0f), rect);
        f.driver->updateFrame();
        ctrl::SRTParam param = f.srtParam();
        param.necessarilyMove = true;
        param.necessarilyScale = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D beforePos = f.basePos(*child);
        const QVector2D beforeScale = f.baseScale(*child);
        const float beforeRotate = f.baseRotate(*child);
        drapRotationSamples(f, *child, r, pivot, 0.3f, 1);
        f.driver->updateFrame();
        check(f.keyCount(*child, core::TimeKeyType_Move, 0) == 1
                  && f.keyCount(*child, core::TimeKeyType_Move, 1) == 1
                  && f.keyCount(*child, core::TimeKeyType_Move, 2) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 3) == 0,
              "forced Move creates X/Y position keys and no centroid keys");
        check(f.keyCount(*child, core::TimeKeyType_Scale, 0) == 1
                  && f.keyCount(*child, core::TimeKeyType_Scale, 1) == 1,
              "forced Scale creates both unchanged Scale keys");
        check(nearf(f.baseRotate(*child), beforeRotate + 0.3f, 0.01f),
              "unforced static rotation still edits its base");
        check(f.basePos(*child) == beforePos && f.baseScale(*child) == beforeScale,
              "forced keys seed the unchanged channels without moving them");
        f.project.commandStack().undo();
        check(f.keyCount(*child, core::TimeKeyType_Move, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 0
                  && nearf(f.baseRotate(*child), beforeRotate, 1e-4f),
              "one undo removes forced keys and restores the Rotate base");
    }
}

void testPreviewGizmoAndPivotUnchanged() {
    Fixture f;
    theme::Colors::activate(true, theme::kDefaultAccent);
    const QRect rect(-50, -25, 100, 50);
    auto* parent = f.addNode("preview-parent", QVector2D(300.0f, 250.0f), QRect());
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.3f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.2f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.8f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.2f);
    auto* child = addFolder(*parent, "preview-child", QVector2D(80.0f, 10.0f), rect);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.2f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.1f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.7f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.15f);
    f.chooseSRT({ child }, f.srtParam());
    f.driver->updateFrame();

    const QRectF r(rect);
    const QVector2D pivot = pivotWorldOf(*child);
    const QVector2D knob = rotationKnobWorld(*child, r);
    const float theta = 0.6f;
    const QVector2D moved = rotateAbout(knob, pivot, theta);
    const WorldCorners before = worldCorners(*child, r);
    const QVector2D beforePos = f.basePos(*child);
    const QVector2D beforeCentroid = f.baseCentroid(*child);

    auto renderGizmo = [&]() {
        QImage image(800, 600, QImage::Format_ARGB32_Premultiplied);
        image.fill(QColor(32, 32, 32));
        core::RenderInfo info;
        info.camera = f.camera;
        QPainter painter(&image);
        f.driver->srtEditor()->renderQt(info, painter);
        painter.end();
        return image;
    };
    auto inkNear = [](const QImage& aImage, const QPointF& aPoint, int aRadius) {
        const QColor background(32, 32, 32);
        int count = 0;
        const int cx = int(std::lround(aPoint.x()));
        const int cy = int(std::lround(aPoint.y()));
        for (int y = cy - aRadius; y <= cy + aRadius; ++y) {
            for (int x = cx - aRadius; x <= cx + aRadius; ++x) {
                if (x >= 0 && y >= 0 && x < aImage.width() && y < aImage.height()
                    && aImage.pixelColor(x, y) != background) {
                    ++count;
                }
            }
        }
        return count;
    };
    const QImage initial = renderGizmo();

    f.press(knob);
    f.move(moved);
    f.driver->updateFrame(); // reblend the document while the mode is still editing
    // Preview during the held drag (before release).
    const WorldCorners previewCorners = worldCorners(*child, r);
    const int checkCorner = 2;
    const QVector2D expectedCorner =
        rotateAbout(before.p[checkCorner], pivot, theta);
    check(nearVec(previewCorners.p[checkCorner], expectedCorner, 0.05f),
          "preview document channels already carry the solved affine mid-drag");
    check(f.basePos(*child) == beforePos && f.baseCentroid(*child) == beforeCentroid,
          "preview keeps pos and centroid unchanged");
    const QImage during = renderGizmo();
    check(during != initial, "the gizmo redraws from the solved preview");
    const QPointF expectedScreen = f.screenOf(expectedCorner);
    const QPointF oldScreen = f.screenOf(before.p[checkCorner]);
    const int movedInk = inkNear(during, expectedScreen, 8);
    const int oldInk = inkNear(initial, oldScreen, 8);
    check(movedInk > 0, "the solved corner handle is painted during the preview");
    check(oldInk > 0, "the initial corner handle was painted at the old position");
    check(inkNear(during, oldScreen, 3) < movedInk,
          "the preview gizmo follows the solved corner away from the old position");
    f.release(moved);
    f.driver->updateFrame();
    check(nearVec(worldCorners(*child, r).p[checkCorner], expectedCorner, 0.05f),
          "releasing keeps the exact solved world corner");
}

void testPressParamFreezeFramePinAndAbort() {
    const QRect rect(-50, -25, 100, 50);

    // Parameter toggle mid-drag is ignored for the in-flight gesture (no auto
    // keys or forced keys from the new toggle); pinning anchors keys at press.
    {
        Fixture f;
        core::FolderNode* child = f.addNode("freeze", QVector2D(120.0f, 140.0f), rect);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D knob = rotationKnobWorld(*child, r);
        const float beforeRotate = f.baseRotate(*child);
        f.press(knob);
        ctrl::SRTParam toggled = f.srtParam();
        toggled.autoKey = true;
        toggled.necessarilyMove = true;
        toggled.necessarilyRotate = true;
        toggled.necessarilyScale = true;
        f.driver->updateParam(toggled);
        f.move(rotateAbout(knob, pivot, 0.35f));
        f.release(rotateAbout(knob, pivot, 0.35f));
        f.driver->updateFrame();
        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 0) == 0,
              "a keying toggle mid-drag does not create keys from the press");
        check(nearf(f.baseRotate(*child), beforeRotate + 0.35f, 0.01f),
              "the press param's static-base policy still lands the rotation");

        // The deferred parameter change is applied after the release: the next
        // gesture uses the toggled auto-key/forced policy.
        f.driver->updateFrame();
        const QVector2D nextKnob = rotationKnobWorld(*child, r);
        const QVector2D nextPivot = pivotWorldOf(*child);
        drapRotationSamplesForKnob(f, *child, nextKnob, nextPivot, 0.12f, 1);
        f.driver->updateFrame();
        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 1,
              "the post-release mode rebuild applies the deferred auto-key policy");
    }

    // Frame pinning: changing the animator frame mid-drag must not move the key
    // or change the press parent snapshot.
    {
        Fixture f;
        auto* grand = f.addNode("pin-grand", QVector2D(20.0f, 30.0f), QRect());
        auto* parent = addFolder(*grand, "pin-parent", QVector2D(15.0f, -5.0f), QRect());
        parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.4f);
        parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.0f);
        parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.0f);
        auto* child = addFolder(*parent, "pin-child", QVector2D(40.0f, 20.0f), rect);
        // Parent scale animates 1 -> 2 across frames 5..15.
        f.pushKey(*parent, core::TimeKeyType_Scale, 0, 5, 1.0f);
        f.pushKey(*parent, core::TimeKeyType_Scale, 1, 5, 1.0f);
        f.pushKey(*parent, core::TimeKeyType_Scale, 0, 15, 2.0f);
        f.pushKey(*parent, core::TimeKeyType_Scale, 1, 15, 2.0f);
        f.clearStack();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D knob = rotationKnobWorld(*child, r);
        const QVector2D moved = rotateAbout(knob, pivot, 0.4f);
        f.clearEvents();
        f.press(knob);
        f.move(moved);
        f.animator.setFrame(15);
        f.driver->updateFrame(); // ignored while editing
        f.move(moved);
        f.release(moved);
        f.driver->updateFrame();
        check(child->timeLine()->hasChannelKey(core::TimeKeyType_Rotate, 0, 10),
              "the rotation key lands at the press frame");
        check(!child->timeLine()->hasChannelKey(core::TimeKeyType_Rotate, 0, 15),
              "no key is created at the frame changed mid-drag");
        check(f.events.size() == 1,
              "the repeated same-position sample is not a second change");
    }

    // Mid-gesture non-modifiable: abort without a second macro/undo entry and
    // with the preview/mode rebuilt from the document.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D knob = rotationKnobWorld(*child, r);
        const float beforeRotate = f.baseRotate(*child);
        const QVector2D beforeScale = f.baseScale(*child);
        const float beforeShear = f.baseShear(*child);
        f.press(knob);
        f.move(rotateAbout(knob, pivot, 0.2f));
        const float afterFirstRotate =
            child->timeLine()->channelKey(core::TimeKeyType_Rotate, 0, 10)->value();
        check(!nearf(afterFirstRotate, beforeRotate, 1e-4f),
              "the first drag sample commits the rotation");
        bool foreignRan = false;
        f.project.commandStack().push(new cmnd::Delegatable(
            [&foreignRan]() { foreignRan = true; }, []() {}
        ));
        f.move(rotateAbout(knob, pivot, 0.5f));
        f.release(rotateAbout(knob, pivot, 0.5f));
        check(foreignRan, "the foreign command ran");
        check(nearf(child->timeLine()->channelKey(
                        core::TimeKeyType_Rotate, 0, 10)->value(),
                    afterFirstRotate, 1e-4f),
              "the aborted sample writes nothing after losing the modifiable slot");
        f.project.commandStack().undo(); // foreign command
        f.project.commandStack().undo(); // the gesture
        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Shear, 0) == 0
                  && nearf(f.baseRotate(*child), beforeRotate, 1e-3f)
                  && nearVec(f.baseScale(*child), beforeScale, 0.01f)
                  && nearf(f.baseShear(*child), beforeShear, 0.01f),
              "the aborted gesture remains one undo entry restoring press values");
        check(f.project.commandStack().undo().isEmpty(),
              "no second gesture entry was split off by the abort");

        // The rebuild after the abort accepts a fresh gesture from the document.
        f.driver->updateFrame();
        const QVector2D freshKnob = rotationKnobWorld(*child, r);
        const QVector2D freshPivot = pivotWorldOf(*child);
        const float rotateBeforeFresh = f.baseRotate(*child);
        drapRotationSamplesForKnob(f, *child, freshKnob, freshPivot, 0.15f, 1);
        f.driver->updateFrame();
        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 1
                  && !nearf(child->timeLine()->channelKey(
                                core::TimeKeyType_Rotate, 0, 10)->value(),
                            rotateBeforeFresh, 1e-3f),
              "a fresh drag works after the abort rebuilt the mode");
    }

    // No-op press/release and zero-delta drag create no command/keys/events even
    // with auto-key and forced flags.
    {
        Fixture f;
        core::FolderNode* child = f.addNode("noop", QVector2D(120.0f, 140.0f), rect);
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D knob = rotationKnobWorld(*child, r);
        f.clearEvents();
        f.press(knob);
        f.release(knob);
        f.press(knob);
        f.move(knob);
        f.release(knob);
        const QVector2D press = cornerWorld(*child, r, 2);
        f.press(press);
        f.release(press);
        const QVector2D right = rightEdgeMidWorld(*child, r);
        f.press(right);
        f.move(right);
        f.release(right);
        check(f.project.commandStack().undo().isEmpty(),
              "a no-op rotation/scale press or zero-delta drag creates no command");
        check(f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Shear, 0) == 0,
              "no-op gestures create no keys even with forced flags");
        check(f.events.isEmpty(), "no-op gestures announce no timeline event");
    }
}

void setRotatedZoomedCamera(
    core::CameraInfo& aCamera, const QVector2D& aFocusWorld,
    float aScale = 1.7f, float aRotate = 0.62f
) {
    aCamera.reset(QSize(800, 600), 1.0, QSize(800, 600), QPoint(0, 0));
    aCamera.setScale(aScale);
    aCamera.setRotate(aRotate);
    const QVector2D imageCenter(400.0f, 300.0f);
    const QVector2D screenOffset =
        aCamera.toScreenVector(aFocusWorld - imageCenter);
    aCamera.setCenter(QVector2D(400.0f, 300.0f) - screenOffset);
}

QPointF contentKnobScreen(
    Fixture& aFixture, core::ObjectNode& aNode, const QRectF& aRect
) {
    const WorldCorners c = worldCorners(aNode, aRect);
    const QPointF p0 = aFixture.screenOf(c.p[0]);
    const QPointF p1 = aFixture.screenOf(c.p[1]);
    const QPointF p2 = aFixture.screenOf(c.p[2]);
    const QPointF p3 = aFixture.screenOf(c.p[3]);
    const QPointF center = (p0 + p1 + p2 + p3) * 0.25;
    const QPointF topMid = (p0 + p1) * 0.5;
    QVector2D outward(topMid - center);
    if (outward.length() <= 0.001f) {
        outward = QVector2D(0.0f, -1.0f);
    }
    return topMid + outward.normalized().toPointF() * 18.0f;
}

void testCameraRotatedZoomedGesture() {
    const QRect rect(-50, -25, 100, 50);

    // Symbol geometry/hit targets under a rotated and zoomed camera.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        setRotatedZoomedCamera(f.camera, pivotWorldOf(*child));
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();

        const QRectF r(rect);
        const auto& srt = child->timeLine()->current().srt();
        ctrl::srt::Symbol symbol;
        symbol.build(
            srt.worldCSRTMatrix(), r, pivotWorldOf(*child), f.camera
        );
        const WorldCorners corners = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            const QVector2D screen = f.camera.toScreenPos(corners.p[i]);
            check(symbol.findFocus(screen).first == ctrl::srt::FocusType_Scale,
                  QStringLiteral("rotated/zoomed camera corner %1 hits Scale").arg(i)
                      .toUtf8().constData());
        }
        const QVector2D centerWorld =
            srt.worldCSRTMatrix().map(QVector3D(
                float(r.center().x()), float(r.center().y()), 0.0f)).toVector2D();
        check(symbol.findFocus(f.camera.toScreenPos(centerWorld)).first
                  == ctrl::srt::FocusType_Trans,
              "rotated/zoomed camera content center hits Move");
        check(symbol.findFocus(f.camera.toScreenPos(pivotWorldOf(*child)), true).first
                  == ctrl::srt::FocusType_Pivot,
              "rotated/zoomed camera Alt over the pivot hits Pivot");
        const QPointF knob = contentKnobScreen(f, *child, r);
        check(symbol.findFocus(QVector2D(knob)).first == ctrl::srt::FocusType_Rotate,
              "rotated/zoomed camera rotation knob hits Rotate");
        check(symbol.findFocus(f.camera.toScreenPos(corners.p[0] + QVector2D(300, 300)))
                  .first == ctrl::srt::FocusType_TERM,
              "rotated/zoomed camera outside the gizmo is no focus");
        // Axis cursors follow the SCREEN orientation of the rotated edges.
        const QVector2D topMid = (corners.p[0] + corners.p[1]) * 0.5f;
        const QVector2D topMidScreen = f.camera.toScreenPos(topMid);
        const auto focus = symbol.findFocus(topMidScreen);
        const Qt::CursorShape shape = symbol.cursorShape(focus.first);
        check(shape == Qt::SizeHorCursor || shape == Qt::SizeVerCursor,
              "rotated camera edge uses a horizontal/vertical screen resize cursor");
    }

    // Single translation under rotated/zoomed camera.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        const QVector2D focus = pivotWorldOf(*child);
        setRotatedZoomedCamera(f.camera, focus);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(rect);
        const WorldCorners before = worldCorners(*child, r);
        const QVector2D delta(31.0f, -18.0f);
        f.dragPath(focus, { focus + delta });
        f.driver->updateFrame();
        const WorldCorners after = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            check(nearVec(after.p[i], before.p[i] + delta, 0.08f),
                  QStringLiteral("rotated/zoomed translation corner %1").arg(i)
                      .toUtf8().constData());
        }
    }

    // Single rotation under rotated/zoomed camera.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        const QVector2D focus = pivotWorldOf(*child);
        setRotatedZoomedCamera(f.camera, focus);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QPointF knobScreen = contentKnobScreen(f, *child, r);
        const QVector2D knobWorld = f.camera.toWorldPos(QVector2D(knobScreen));
        const WorldCorners before = worldCorners(*child, r);
        const double theta = 0.45;
        f.dragPath(knobWorld, {
            rotateAbout(knobWorld, pivot, float(theta * 0.5)),
            rotateAbout(knobWorld, pivot, float(theta))
        });
        f.driver->updateFrame();
        const WorldCorners after = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            check(nearVec(after.p[i], rotateAbout(before.p[i], pivot, float(theta)), 0.06f),
                  QStringLiteral("rotated/zoomed rotation corner %1").arg(i)
                      .toUtf8().constData());
        }
    }

    // Single uniform and axis scale under rotated/zoomed camera.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        const QVector2D focus = pivotWorldOf(*child);
        setRotatedZoomedCamera(f.camera, focus);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const WorldCorners before = worldCorners(*child, r);
        const QVector2D corner = cornerWorld(*child, r, 2);
        const float factor = 1.6f;
        f.dragPath(corner, { pivot + (corner - pivot) * factor });
        f.driver->updateFrame();
        const WorldCorners after = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            check(nearVec(after.p[i], pivot + (before.p[i] - pivot) * factor, 0.06f),
                  QStringLiteral("rotated/zoomed uniform scale corner %1").arg(i)
                      .toUtf8().constData());
        }
    }
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        child->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.0f);
        const QVector2D focus = pivotWorldOf(*child);
        setRotatedZoomedCamera(f.camera, focus);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const WorldCorners before = worldCorners(*child, r);
        const QVector2D press = rightEdgeMidWorld(*child, r);
        const QVector2D movePoint = axisPointerForFactor(*child, rect, pivot, 0, 1.7);
        const auto& srtBefore = child->timeLine()->current().srt();
        const QMatrix4x4 parentBefore = srtBefore.parentMatrix();
        core::Linear2 pLin(parentBefore(0, 0), parentBefore(0, 1),
                           parentBefore(1, 0), parentBefore(1, 1));
        const core::Linear2 b0 = pLin * localAffineOf(*child);
        core::Linear2 b0Inv;
        check(b0.inverted(b0Inv), "rotated/zoomed press B inverts");
        const core::Linear2 gLin =
            b0 * core::Linear2(1.7f, 0.0f, 0.0f, 1.0f) * b0Inv;
        f.dragPath(press, { movePoint });
        f.driver->updateFrame();
        const WorldCorners after = worldCorners(*child, r);
        check(nearVec(pivotWorldOf(*child), pivot, 0.02f),
              "rotated/zoomed axis scale keeps the pivot fixed");
        for (int i = 0; i < 4; ++i) {
            const QVector2D expected = pivot + gLin.map(before.p[i] - pivot);
            check(nearVec(after.p[i], expected, 0.08f),
                  QStringLiteral("rotated/zoomed axis scale corner %1 matches world-axis G")
                      .arg(i).toUtf8().constData());
        }
    }

    // Alt pivot under rotated/zoomed camera keeps the artwork still.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        const QVector2D focus = pivotWorldOf(*child);
        setRotatedZoomedCamera(f.camera, focus);
        f.chooseSRT({ child }, f.srtParam());
        f.driver->updateFrame();
        const QRectF r(rect);
        const WorldCorners before = worldCorners(*child, r);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D delta(28.0f, 14.0f);
        f.press(pivot, Qt::AltModifier);
        f.move(pivot + delta, Qt::AltModifier);
        f.release(pivot + delta, Qt::AltModifier);
        f.driver->updateFrame();
        const WorldCorners after = worldCorners(*child, r);
        for (int i = 0; i < 4; ++i) {
            check(nearVec(after.p[i], before.p[i], 0.06f),
                  "rotated/zoomed Alt pivot keeps the artwork still");
        }
        check(nearVec(pivotWorldOf(*child), pivot + delta, 0.06f),
              "rotated/zoomed Alt pivot moves the pivot exactly");
    }
}

void testReturnToPressNoOp() {
    const QRect rect(-50, -25, 100, 50);
    // Single-target affine rotation: move the knob away, then return it to the
    // press point before release.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D knob = rotationKnobWorld(*child, r);
        const QVector2D beforeWorld = worldCorners(*child, r).p[0];
        const QVector2D beforePos = f.basePos(*child);
        const float beforeRotate = f.baseRotate(*child);
        const QVector2D beforeScale = f.baseScale(*child);
        const float beforeShear = f.baseShear(*child);
        f.clearEvents();
        f.press(knob);
        f.move(rotateAbout(knob, pivot, 0.35f));
        f.move(knob);
        f.release(knob);
        f.driver->updateFrame();
        check(f.project.commandStack().undo().isEmpty(),
              "single rotation returning to press creates no command");
        check(f.keyCount(*child, core::TimeKeyType_Move, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 1) == 0
                  && f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 1) == 0
                  && f.keyCount(*child, core::TimeKeyType_Shear, 0) == 0,
              "single rotation returning to press creates no keys, including forced ones");
        check(f.events.isEmpty(), "single rotation returning to press emits no event");
        check(nearVec(f.basePos(*child), beforePos)
                  && nearf(f.baseRotate(*child), beforeRotate, 1e-5f)
                  && nearVec(f.baseScale(*child), beforeScale)
                  && nearf(f.baseShear(*child), beforeShear, 1e-5f)
                  && nearVec(worldCorners(*child, r).p[0], beforeWorld),
              "single rotation returning to press restores every value and the world corner");
    }

    // Single-target uniform-corner scale returning to its press corner.
    {
        Fixture f;
        core::FolderNode* child = addAffineChild(f, rect);
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QRectF r(rect);
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D corner = cornerWorld(*child, r, 2);
        const QVector2D beforePos = f.basePos(*child);
        const float beforeRotate = f.baseRotate(*child);
        const QVector2D beforeScale = f.baseScale(*child);
        const float beforeShear = f.baseShear(*child);
        f.clearEvents();
        f.press(corner);
        f.move(pivot + (corner - pivot) * 1.6f);
        f.move(corner);
        f.release(corner);
        f.driver->updateFrame();
        check(f.project.commandStack().undo().isEmpty(),
              "single scale returning to press creates no command");
        check(f.keyCount(*child, core::TimeKeyType_Move, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 1) == 0
                  && f.keyCount(*child, core::TimeKeyType_Rotate, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Scale, 1) == 0
                  && f.keyCount(*child, core::TimeKeyType_Shear, 0) == 0,
              "single scale returning to press creates no keys, including forced ones");
        check(f.events.isEmpty(), "single scale returning to press emits no event");
        check(nearVec(f.basePos(*child), beforePos)
                  && nearf(f.baseRotate(*child), beforeRotate, 1e-5f)
                  && nearVec(f.baseScale(*child), beforeScale)
                  && nearf(f.baseShear(*child), beforeShear, 1e-5f),
              "single scale returning to press restores every value");
    }

    // Single-target Alt pivot returning to the press pivot.
    {
        Fixture f;
        core::FolderNode* child = f.addNode("pivot-return", QVector2D(120.0f, 140.0f), rect);
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QVector2D pivot = pivotWorldOf(*child);
        const QVector2D beforePos = f.basePos(*child);
        const QVector2D beforeCentroid = f.baseCentroid(*child);
        const QVector2D delta(25.0f, -8.0f);
        f.clearEvents();
        f.press(pivot, Qt::AltModifier);
        f.move(pivot + delta, Qt::AltModifier);
        f.move(pivot, Qt::AltModifier);
        f.release(pivot, Qt::AltModifier);
        f.driver->updateFrame();
        check(f.project.commandStack().undo().isEmpty(),
              "Alt pivot returning to press creates no command");
        check(f.keyCount(*child, core::TimeKeyType_Move, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 1) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 2) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 3) == 0,
              "Alt pivot returning to press creates no Move keys");
        check(f.events.isEmpty(), "Alt pivot returning to press emits no event");
        check(f.basePos(*child) == beforePos && f.baseCentroid(*child) == beforeCentroid,
              "Alt pivot returning to press leaves position and centroid unchanged");
    }

    // Move Centroid mode returning to the press centroid.
    {
        Fixture f;
        core::FolderNode* child = f.addNode("centroid-return", QVector2D(120.0f, 140.0f), rect);
        ctrl::SRTParam param = f.srtParam(1);
        param.autoKey = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const QVector2D center = child->timeLine()->current().srt().worldCSRTMatrix()
            .map(QVector3D()).toVector2D();
        const QVector2D beforePos = f.basePos(*child);
        const QVector2D beforeCentroid = f.baseCentroid(*child);
        const QVector2D delta(18.0f, 12.0f);
        f.clearEvents();
        f.press(center);
        f.move(center + delta);
        f.move(center);
        f.release(center);
        f.driver->updateFrame();
        check(f.project.commandStack().undo().isEmpty(),
              "Move Centroid returning to press creates no command");
        check(f.keyCount(*child, core::TimeKeyType_Move, 0) == 0
                  && f.keyCount(*child, core::TimeKeyType_Move, 2) == 0,
              "Move Centroid returning to press creates no keys");
        check(f.events.isEmpty(), "Move Centroid returning to press emits no event");
        check(f.basePos(*child) == beforePos && f.baseCentroid(*child) == beforeCentroid,
              "Move Centroid returning to press leaves values unchanged");
    }
}

} // namespace

class TestSrtAffineGesture: public QObject {
    Q_OBJECT

private slots:
    void directSolveAndPivotInvariant() { testDirectSolveAndPivotInvariant(); }
    void exactWorldRotationUnderAffineParent() {
        testExactWorldRotationUnderAffineParent();
    }
    void exactAxisAndUniformScaleUnderAffineParent() {
        testExactAxisAndUniformScaleUnderAffineParent();
    }
    void authoredShearAxisScale() { testAuthoredShearAxisScale(); }
    void sampleCountIndependence() { testSampleCountIndependence(); }
    void negativeScaleReflectionAndRefusalPolicy() {
        testNegativeScaleReflectionAndRefusalPolicy();
    }
    void aggregatedKeysUndoRedoAndNoClobber() {
        testAggregatedKeysUndoRedoAndNoClobber();
    }
    void previewGizmoAndPivotUnchanged() { testPreviewGizmoAndPivotUnchanged(); }
    void pressParamFreezeFramePinAndAbort() {
        testPressParamFreezeFramePinAndAbort();
    }
    void returnToPressNoOp() { testReturnToPressNoOp(); }
    void cameraRotatedZoomedGesture() { testCameraRotatedZoomedGesture(); }
};

QTEST_MAIN(TestSrtAffineGesture)

#include "srt_affine_gesture.moc"
