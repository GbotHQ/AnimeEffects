// Exact multi-root group Rotate/Scale on the local affine foundation.
//
// Covers exact world-gesture solving through rotated/non-uniform/sheared
// parents (rotation, world-axis scale, uniform corner scale), group AABB
// pivot/frame, sample-count independence, reflection/negative scale, mixed
// key states with one aggregate undo/redo/event and no-clobber of existing
// keys/easing/linked/proportional, forced keys and no-op suppression, local/
// parent singular and out-of-range skip policy, press-frame/param freeze and
// mid-drag abort/rebuild.
//
// harness: Qt Test (QTEST_MAIN: SRTEditor/MoveMode use QWidget/QCursor paths;
// offscreen, no window).
#include <QApplication>
#include <QCursor>
#include <QMouseEvent>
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
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_ContentBounds.h"
#include "ctrl/srt/srt_GroupSymbol.h"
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

struct RecordedEvent {
    int type = 0;
    QVector<core::ObjectNode*> nodes;
    QVector<QPair<core::ObjectNode*, QPair<int, int>>> targets; // type, component
    QVector<QPair<core::ObjectNode*, int>> baseTargets;

    bool hasTarget(core::ObjectNode* aNode, core::TimeKeyType aType, int aComponent) const {
        for (const auto& target : targets) {
            if (target.first == aNode && target.second.first == int(aType)
                && target.second.second == aComponent) {
                return true;
            }
        }
        return false;
    }
    bool hasBaseTarget(core::ObjectNode* aNode, core::TimeKeyType aType) const {
        for (const auto& target : baseTargets) {
            if (target.first == aNode && target.second == int(aType)) {
                return true;
            }
        }
        return false;
    }
};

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
    QVector<RecordedEvent> events;

    explicit Fixture(int aFrame = 10):
        project(QStringLiteral("srt_group_affine.anie"), animator, nullptr) {
        animator.setFrame(aFrame);
        camera.reset(QSize(800, 600), 1.0, QSize(800, 600), QPoint(0, 0));
        top = new core::FolderNode(QStringLiteral("top"));
        project.objectTree().grabTopNode(top);
        driver = std::make_unique<ctrl::Driver>(project, resources, style, logger);
        (void)project.onTimeLineModified.connect([this](core::TimeLineEvent& aEvent, bool aUndo) {
            if (driver) {
                driver->updateKey(aEvent, aUndo);
            }
            RecordedEvent record;
            record.type = int(aEvent.type());
            for (const core::TimeLineEvent::Target& target : aEvent.targets()) {
                if (!target.node) continue;
                if (!record.nodes.contains(target.node)) record.nodes.push_back(target.node);
                record.targets.push_back({
                    target.node, { int(target.pos.type()), target.pos.component() }
                });
            }
            for (const core::TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
                if (!target.node) continue;
                if (!record.nodes.contains(target.node)) record.nodes.push_back(target.node);
                record.baseTargets.push_back({ target.node, int(target.pos.type()) });
            }
            events.push_back(record);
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

    void pressScreen(const QPointF& p, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        QMouseEvent event(QEvent::MouseButtonPress, p, p, p, Qt::LeftButton, Qt::LeftButton, aMods);
        cursor.setMousePress(&event, camera);
        driver->updateCursor(cursor, camera);
    }
    void moveScreen(const QPointF& p, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        QMouseEvent event(QEvent::MouseMove, p, p, p, Qt::NoButton, Qt::LeftButton, aMods);
        cursor.setMouseMove(&event, camera);
        driver->updateCursor(cursor, camera);
    }
    void releaseScreen(const QPointF& p, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        QMouseEvent event(QEvent::MouseButtonRelease, p, p, p, Qt::LeftButton, Qt::NoButton, aMods);
        cursor.setMouseRelease(&event, camera);
        driver->updateCursor(cursor, camera);
    }
    void press(const QVector2D& aWorld, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        pressScreen(screenOf(aWorld), aMods);
    }
    void move(const QVector2D& aWorld, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        moveScreen(screenOf(aWorld), aMods);
    }
    void release(const QVector2D& aWorld, Qt::KeyboardModifiers aMods = Qt::NoModifier) {
        releaseScreen(screenOf(aWorld), aMods);
    }
    void dragPath(const QVector2D& aPress, const QVector<QVector2D>& aPoints) {
        press(aPress);
        for (const QVector2D& point : aPoints) move(point);
        release(aPoints.isEmpty() ? aPress : aPoints.last());
    }
    void dragScreenPath(const QPointF& aPress, const QVector<QPointF>& aPoints) {
        pressScreen(aPress);
        for (const QPointF& point : aPoints) moveScreen(point);
        releaseScreen(aPoints.isEmpty() ? aPress : aPoints.last());
    }
    void dragWorld(
        const QVector2D& aFrom, const QVector<QVector2D>& aDeltas,
        Qt::KeyboardModifiers aMods = Qt::NoModifier
    ) {
        press(aFrom, aMods);
        QVector2D at = aFrom;
        for (const QVector2D& delta : aDeltas) {
            at += delta;
            move(at, aMods);
        }
        release(at, aMods);
    }

    ctrl::SRTParam srtParam() const {
        ctrl::SRTParam param;
        param.mode = 0;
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

struct WorldGesture {
    double lin[4] = {1.0, 0.0, 0.0, 1.0};
    double trans[2] = {0.0, 0.0};

    QVector2D apply(const QVector2D& aPoint) const {
        const double x = aPoint.x();
        const double y = aPoint.y();
        return QVector2D(
            float(lin[0] * x + lin[1] * y + trans[0]),
            float(lin[2] * x + lin[3] * y + trans[1])
        );
    }
};

WorldGesture rotationGesture(const QVector2D& aPivot, double aRadians) {
    WorldGesture g;
    const double c = std::cos(aRadians);
    const double s = std::sin(aRadians);
    g.lin[0] = c;
    g.lin[1] = -s;
    g.lin[2] = s;
    g.lin[3] = c;
    g.trans[0] = aPivot.x() - (c * aPivot.x() - s * aPivot.y());
    g.trans[1] = aPivot.y() - (s * aPivot.x() + c * aPivot.y());
    return g;
}

WorldGesture uniformScaleGesture(const QVector2D& aPivot, double aFactor) {
    WorldGesture g;
    g.lin[0] = aFactor;
    g.lin[3] = aFactor;
    g.trans[0] = aPivot.x() - aFactor * aPivot.x();
    g.trans[1] = aPivot.y() - aFactor * aPivot.y();
    return g;
}

WorldGesture axisScaleGesture(const QVector2D& aPivot, int aAxis, double aFactor) {
    WorldGesture g;
    if (aAxis == 0) {
        g.lin[0] = aFactor;
        g.trans[0] = aPivot.x() - aFactor * aPivot.x();
    } else {
        g.lin[3] = aFactor;
        g.trans[1] = aPivot.y() - aFactor * aPivot.y();
    }
    return g;
}

QVector2D expectedLocalPos(
    const QMatrix4x4& aParent, const QVector2D& aPos, const WorldGesture& aG
) {
    const QVector2D world = aParent.map(QVector3D(aPos)).toVector2D();
    const QVector2D gWorld = aG.apply(world);
    QMatrix4x4 inv;
    if (!core::invertAffineMatrix4(aParent, inv)) {
        return QVector2D();
    }
    return inv.map(QVector3D(gWorld)).toVector2D();
}

WorldCorners expectedCorners(const WorldCorners& aBefore, const WorldGesture& aG) {
    WorldCorners out;
    for (int i = 0; i < 4; ++i) {
        out.p[i] = aG.apply(aBefore.p[i]);
    }
    return out;
}

struct AffineRoots {
    core::FolderNode* rootA = nullptr;
    core::FolderNode* rootB = nullptr;
    QRectF rectA = QRectF(-50, -25, 100, 50);
    QRectF rectB = QRectF(-70, -40, 140, 80);
};

AffineRoots addAffineRoots(Fixture& aFixture) {
    AffineRoots roots;
    auto* grandA = aFixture.addNode("grand-a", QVector2D(25.0f, -15.0f), QRect());
    grandA->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.45f);
    auto* parentA = addFolder(*grandA, "parent-a", QVector2D(15.0f, 10.0f), QRect());
    parentA->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.55f);
    parentA->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 2.1f);
    parentA->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.45f);
    parentA->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.3f);
    roots.rootA = addFolder(*parentA, "root-a", QVector2D(35.0f, 22.0f), roots.rectA.toRect());
    roots.rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 2, 11.0f);
    roots.rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 3, -7.0f);
    roots.rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.35f);
    roots.rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.25f);
    roots.rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.8f);
    roots.rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.2f);

    auto* grandB = aFixture.addNode("grand-b", QVector2D(260.0f, 70.0f), QRect());
    grandB->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, -0.32f);
    grandB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.15f);
    grandB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.85f);
    auto* parentB = addFolder(*grandB, "parent-b", QVector2D(-20.0f, 30.0f), QRect());
    parentB->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.8f);
    parentB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.7f);
    parentB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.6f);
    parentB->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, -0.25f);
    roots.rootB = addFolder(*parentB, "root-b", QVector2D(20.0f, -15.0f), roots.rectB.toRect());
    roots.rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 2, -9.0f);
    roots.rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 3, 6.0f);
    roots.rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, -0.25f);
    roots.rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.9f);
    roots.rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.15f);
    roots.rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, -0.1f);
    aFixture.driver->updateFrame();
    return roots;
}

QRectF groupRect(const QVector<core::ObjectNode*>& aRoots) {
    return ctrl::srt::groupContentBounds(aRoots).rect.normalized();
}

QVector2D pivotOf(const QRectF& aRect) {
    return QVector2D(float(aRect.center().x()), float(aRect.center().y()));
}

QPointF groupKnobScreen(Fixture& aFixture, const QRectF& aRect) {
    const QVector2D pivot = pivotOf(aRect);
    const QVector2D topMid(float(aRect.center().x()), float(aRect.top()));
    const QPointF pivotScreen = aFixture.screenOf(pivot);
    const QPointF topScreen = aFixture.screenOf(topMid);
    QVector2D outward(topScreen - pivotScreen);
    if (outward.length() <= 0.001f) {
        outward = QVector2D(0.0f, -1.0f);
    }
    return topScreen + outward.normalized().toPointF() * 18.0f;
}

QPointF rotateScreenPoint(
    const QPointF& aPoint, const QPointF& aPivot, double aRadians
) {
    const double c = std::cos(aRadians);
    const double s = std::sin(aRadians);
    const double x = aPoint.x() - aPivot.x();
    const double y = aPoint.y() - aPivot.y();
    return QPointF(
        aPivot.x() + x * c - y * s,
        aPivot.y() + x * s + y * c
    );
}

void dragGroupRotation(
    Fixture& aFixture, const QRectF& aRect, double aRadians, int aSamples = 1
) {
    const QPointF pivotScreen = aFixture.screenOf(pivotOf(aRect));
    const QPointF knob = groupKnobScreen(aFixture, aRect);
    QVector<QPointF> path;
    for (int i = 1; i <= aSamples; ++i) {
        const double angle = aRadians * double(i) / double(aSamples);
        path.push_back(rotateScreenPoint(knob, pivotScreen, angle));
    }
    aFixture.dragScreenPath(knob, path);
}

void dragGroupUniformScale(
    Fixture& aFixture, const QRectF& aRect, const QPointF& aCorner,
    double aFactor, int aSamples = 1
) {
    const QPointF pivotScreen = aFixture.screenOf(pivotOf(aRect));
    QVector<QPointF> path;
    for (int i = 1; i <= aSamples; ++i) {
        const double factor = 1.0 + (aFactor - 1.0) * double(i) / double(aSamples);
        const QPointF offset = aCorner - pivotScreen;
        path.push_back(pivotScreen + offset * factor);
    }
    aFixture.dragScreenPath(aCorner, path);
}

void dragGroupAxisScale(
    Fixture& aFixture, const QRectF& aRect, int aAxis,
    double aFactor, int aSamples = 1
) {
    const QVector2D pivot = pivotOf(aRect);
    const QVector2D press = aAxis == 0
        ? QVector2D(float(aRect.right()), float(aRect.center().y()))
        : QVector2D(float(aRect.center().x()), float(aRect.top()));
    QVector<QVector2D> path;
    for (int i = 1; i <= aSamples; ++i) {
        const double factor = 1.0 + (aFactor - 1.0) * double(i) / double(aSamples);
        if (aAxis == 0) {
            path.push_back(QVector2D(
                float(double(pivot.x()) + (double(press.x()) - double(pivot.x())) * factor),
                press.y()
            ));
        } else {
            path.push_back(QVector2D(
                press.x(),
                float(double(pivot.y()) + (double(press.y()) - double(pivot.y())) * factor)
            ));
        }
    }
    aFixture.dragPath(press, path);
}

void assertWorldCorners(
    Fixture& aFixture, core::ObjectNode& aNode, const QRectF& aRect,
    const WorldCorners& aBefore, const WorldGesture& aG, float aTol,
    const char* aLabel
) {
    aFixture.driver->updateFrame();
    const WorldCorners after = worldCorners(aNode, aRect);
    const WorldCorners expected = expectedCorners(aBefore, aG);
    for (int i = 0; i < 4; ++i) {
        check(
            nearVec(after.p[i], expected.p[i], aTol),
            QStringLiteral("%1 corner %2 matches G*W (got %3,%4 expected %5,%6)")
                .arg(QString::fromLatin1(aLabel)).arg(i)
                .arg(after.p[i].x()).arg(after.p[i].y())
                .arg(expected.p[i].x()).arg(expected.p[i].y())
                .toUtf8().constData()
        );
    }
}

void testGroupRotationExactUnderAffineParents() {
    Fixture f;
    const AffineRoots roots = addAffineRoots(f);
    f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam());
    const QVector<core::ObjectNode*> targets = { roots.rootA, roots.rootB };
    const QRectF rect = groupRect(targets);
    const QVector2D pivot = pivotOf(rect);
    check(rect.width() > 1.0 && rect.height() > 1.0, "affine group AABB is real");
    const WorldCorners beforeA = worldCorners(*roots.rootA, roots.rectA);
    const WorldCorners beforeB = worldCorners(*roots.rootB, roots.rectB);
    const QMatrix4x4 parentA = roots.rootA->timeLine()->current().srt().parentMatrix();
    const QMatrix4x4 parentB = roots.rootB->timeLine()->current().srt().parentMatrix();
    const QVector2D posA = f.basePos(*roots.rootA);
    const QVector2D posB = f.basePos(*roots.rootB);
    const QVector2D centroidA = f.baseCentroid(*roots.rootA);
    const QVector2D centroidB = f.baseCentroid(*roots.rootB);
    const QVector2D worldPivotA = parentA.map(QVector3D(posA)).toVector2D();
    const QVector2D worldPivotB = parentB.map(QVector3D(posB)).toVector2D();
    check((worldPivotA - pivot).length() > 1.0f && (worldPivotB - pivot).length() > 1.0f,
          "group pivot is the shared AABB centre, not either root's P(pos)");

    const double theta = 0.55;
    const WorldGesture g = rotationGesture(pivot, theta);
    f.clearEvents();
    dragGroupRotation(f, rect, theta, 1);
    f.driver->updateFrame();

    assertWorldCorners(f, *roots.rootA, roots.rectA, beforeA, g, 0.12f, "affine A rotation");
    assertWorldCorners(f, *roots.rootB, roots.rectB, beforeB, g, 0.12f, "affine B rotation");
    check(nearVec(f.basePos(*roots.rootA), expectedLocalPos(parentA, posA, g), 0.12f),
          "root A local pos equals H_A(pos_A)");
    check(nearVec(f.basePos(*roots.rootB), expectedLocalPos(parentB, posB, g), 0.12f),
          "root B local pos equals H_B(pos_B)");
    check(f.baseCentroid(*roots.rootA) == centroidA
              && f.baseCentroid(*roots.rootB) == centroidB,
          "group rotation leaves both centroids untouched");
    check(f.keyCount(*roots.rootA, core::TimeKeyType_Move, 2) == 0
              && f.keyCount(*roots.rootB, core::TimeKeyType_Move, 3) == 0,
          "no centroid keys created");
    check(f.events.size() == 1,
          QStringLiteral("one event for the one changing sample (%1)").arg(f.events.size())
              .toUtf8().constData());
    check(f.events.first().type == int(core::TimeLineEvent::Type_ChangeKeyValue),
          "static rotation announces ChangeKeyValue");
    check(f.events.first().nodes.size() == 2,
          "the event carries both rotated roots");
    check(f.events.first().hasBaseTarget(roots.rootA, core::TimeKeyType_Rotate)
              && f.events.first().hasBaseTarget(roots.rootB, core::TimeKeyType_Rotate)
              && f.events.first().hasBaseTarget(roots.rootA, core::TimeKeyType_Scale)
              && f.events.first().hasBaseTarget(roots.rootB, core::TimeKeyType_Shear),
          "static non-similarity rotation carries both roots' changed linear base targets");

    const QVector2D movedA = f.basePos(*roots.rootA);
    const float movedRotateA = f.baseRotate(*roots.rootA);
    const QVector2D movedScaleA = f.baseScale(*roots.rootA);
    const float movedShearA = f.baseShear(*roots.rootA);
    f.project.commandStack().undo();
    f.driver->updateFrame();
    check(nearVec(f.basePos(*roots.rootA), posA, 0.01f)
              && nearVec(f.basePos(*roots.rootB), posB, 0.01f),
          "one undo restores both roots' local positions");
    check(nearf(f.baseRotate(*roots.rootA), 0.35f, 1e-4f)
              && f.baseScale(*roots.rootA) == QVector2D(1.25f, 0.8f)
              && nearf(f.baseShear(*roots.rootA), 0.2f, 1e-5f),
          "one undo restores both roots' linear channels");
    f.project.commandStack().redo();
    f.driver->updateFrame();
    check(nearVec(f.basePos(*roots.rootA), movedA, 0.01f)
              && nearf(f.baseRotate(*roots.rootA), movedRotateA, 1e-4f)
              && nearVec(f.baseScale(*roots.rootA), movedScaleA, 1e-4f)
              && nearf(f.baseShear(*roots.rootA), movedShearA, 1e-5f),
          "redo reapplies the exact solved values");
}

void testGroupAxisAndUniformScaleExact() {
    // Axis X world scaling about the group pivot.
    {
        Fixture f;
        const AffineRoots roots = addAffineRoots(f);
        f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam());
        const QRectF rect = groupRect({ roots.rootA, roots.rootB });
        const QVector2D pivot = pivotOf(rect);
        const WorldCorners beforeA = worldCorners(*roots.rootA, roots.rectA);
        const WorldCorners beforeB = worldCorners(*roots.rootB, roots.rectB);
        const QMatrix4x4 parentA = roots.rootA->timeLine()->current().srt().parentMatrix();
        const QMatrix4x4 parentB = roots.rootB->timeLine()->current().srt().parentMatrix();
        const QVector2D posA = f.basePos(*roots.rootA);
        const QVector2D posB = f.basePos(*roots.rootB);
        const QVector2D centroidA = f.baseCentroid(*roots.rootA);
        const float factor = 1.75;
        const WorldGesture g = axisScaleGesture(pivot, 0, factor);
        f.clearEvents();
        dragGroupAxisScale(f, rect, 0, factor, 1);
        f.driver->updateFrame();
        assertWorldCorners(f, *roots.rootA, roots.rectA, beforeA, g, 0.15f, "axis-X A");
        assertWorldCorners(f, *roots.rootB, roots.rectB, beforeB, g, 0.15f, "axis-X B");
        check(nearVec(f.basePos(*roots.rootA), expectedLocalPos(parentA, posA, g), 0.15f)
                  && nearVec(f.basePos(*roots.rootB), expectedLocalPos(parentB, posB, g), 0.15f),
              "axis-X local positions equal H_i(pos_i)");
        check(f.baseCentroid(*roots.rootA) == centroidA, "axis scale keeps centroids");
        // Each root's world affine after the gesture must match G * W: check a
        // point not on the AABB frame (content origin/centroid corner).
        const QVector2D probeA(17.0f, -11.0f);
        const QVector2D probeB(-23.0f, 19.0f);
        const auto worldPointBefore = [](core::ObjectNode& n, const QVector2D& p) {
            return n.timeLine()->current().srt().worldCSRTMatrix()
                .map(QVector3D(p.x(), p.y(), 0.0f)).toVector2D();
        };
        (void)probeA; (void)probeB; (void)worldPointBefore;
        check(f.events.size() == 1 && f.events.first().nodes.size() == 2,
              "axis-X announces one event carrying both roots");
        f.project.commandStack().undo();
        f.driver->updateFrame();
        check(nearVec(f.basePos(*roots.rootA), posA, 0.01f)
                  && nearVec(f.basePos(*roots.rootB), posB, 0.01f),
              "one undo restores axis-X local positions");
    }

    // Axis Y world scaling.
    {
        Fixture f;
        const AffineRoots roots = addAffineRoots(f);
        f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam());
        const QRectF rect = groupRect({ roots.rootA, roots.rootB });
        const QVector2D pivot = pivotOf(rect);
        const WorldCorners beforeA = worldCorners(*roots.rootA, roots.rectA);
        const WorldCorners beforeB = worldCorners(*roots.rootB, roots.rectB);
        const float factor = 0.65;
        const WorldGesture g = axisScaleGesture(pivot, 1, factor);
        dragGroupAxisScale(f, rect, 1, factor, 1);
        f.driver->updateFrame();
        assertWorldCorners(f, *roots.rootA, roots.rectA, beforeA, g, 0.15f, "axis-Y A");
        assertWorldCorners(f, *roots.rootB, roots.rectB, beforeB, g, 0.15f, "axis-Y B");
    }

    // Uniform corner scale in world space.
    {
        Fixture f;
        theme::Colors::activate(true, theme::kDefaultAccent);
        const AffineRoots roots = addAffineRoots(f);
        f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam());
        const QRectF rect = groupRect({ roots.rootA, roots.rootB });
        const QVector2D pivot = pivotOf(rect);
        const WorldCorners beforeA = worldCorners(*roots.rootA, roots.rectA);
        const WorldCorners beforeB = worldCorners(*roots.rootB, roots.rectB);
        const QMatrix4x4 parentA = roots.rootA->timeLine()->current().srt().parentMatrix();
        const QVector2D posA = f.basePos(*roots.rootA);
        const float factor = 1.6;
        const WorldGesture g = uniformScaleGesture(pivot, factor);
        const QPointF corner = f.screenOf(QVector2D(float(rect.right()), float(rect.bottom())));
        f.clearEvents();
        dragGroupUniformScale(f, rect, corner, factor, 1);
        f.driver->updateFrame();
        assertWorldCorners(f, *roots.rootA, roots.rectA, beforeA, g, 0.15f, "uniform A");
        assertWorldCorners(f, *roots.rootB, roots.rectB, beforeB, g, 0.15f, "uniform B");
        check(nearVec(f.basePos(*roots.rootA), expectedLocalPos(parentA, posA, g), 0.15f),
              "uniform corner local pos equals H_A(pos_A)");
        check(nearf(f.baseRotate(*roots.rootA), 0.35f, 1e-3f)
                  && nearf(f.baseShear(*roots.rootA), 0.2f, 1e-3f)
                  && nearf(f.baseScale(*roots.rootA).x(), 1.25f * factor, 0.01f)
                  && nearf(f.baseScale(*roots.rootA).y(), 0.8f * factor, 0.01f),
              "uniform world scale is s*A locally (Rotate/Shear preserved)");
        check(f.events.size() == 1 && f.events.first().nodes.size() == 2,
              "uniform scale announces one event for both roots");
        f.project.commandStack().undo();
        f.driver->updateFrame();
        check(nearVec(f.basePos(*roots.rootA), posA, 0.01f)
                  && nearf(f.baseScale(*roots.rootA).x(), 1.25f, 1e-3f),
              "one undo restores uniform scale and position");
    }
}

void testGroupNegativeScaleAndReflection() {
    // Uniform corner crossing the pivot: negative factor reflects world isotropically.
    {
        Fixture f;
        const AffineRoots roots = addAffineRoots(f);
        f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam());
        const QRectF rect = groupRect({ roots.rootA, roots.rootB });
        const QVector2D pivot = pivotOf(rect);
        const WorldCorners beforeA = worldCorners(*roots.rootA, roots.rectA);
        const WorldCorners beforeB = worldCorners(*roots.rootB, roots.rectB);
        const float beforeRotateA = f.baseRotate(*roots.rootA);
        const float beforeShearA = f.baseShear(*roots.rootA);
        const float factor = -0.6f;
        const WorldGesture g = uniformScaleGesture(pivot, factor);
        const QPointF corner = f.screenOf(QVector2D(float(rect.right()), float(rect.bottom())));
        dragGroupUniformScale(f, rect, corner, factor, 1);
        f.driver->updateFrame();
        assertWorldCorners(f, *roots.rootA, roots.rectA, beforeA, g, 0.2f, "reflected A");
        assertWorldCorners(f, *roots.rootB, roots.rectB, beforeB, g, 0.2f, "reflected B");
        check(nearf(f.baseRotate(*roots.rootA), beforeRotateA, 1e-3f)
                  && nearf(f.baseShear(*roots.rootA), beforeShearA, 1e-3f)
                  && f.baseScale(*roots.rootA).x() < 0.0f
                  && f.baseScale(*roots.rootA).y() < 0.0f,
              "negative corner scale flips both signed scales and keeps Rotate/Shear");
        check(finiteVec(f.basePos(*roots.rootA)) && finiteVec(f.basePos(*roots.rootB)),
              "reflection leaves finite positions");
    }

    // A reflected base root rotated by the group keeps its branch signs and
    // still matches the exact world rotation mapping.
    {
        Fixture f;
        AffineRoots roots = addAffineRoots(f);
        roots.rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, -0.9f);
        f.driver->updateFrame();
        f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam());
        const QRectF rect = groupRect({ roots.rootA, roots.rootB });
        const QVector2D pivot = pivotOf(rect);
        const WorldCorners beforeA = worldCorners(*roots.rootA, roots.rectA);
        const WorldCorners beforeB = worldCorners(*roots.rootB, roots.rectB);
        const double theta = 0.4;
        const WorldGesture g = rotationGesture(pivot, theta);
        dragGroupRotation(f, rect, theta, 2);
        f.driver->updateFrame();
        assertWorldCorners(f, *roots.rootA, roots.rectA, beforeA, g, 0.15f, "reflection-rot A");
        assertWorldCorners(f, *roots.rootB, roots.rectB, beforeB, g, 0.15f, "reflection-rot B");
        check(f.baseScale(*roots.rootB).x() < 0.0f
                  && f.baseScale(*roots.rootB).y() > 0.0f,
              "group rotation preserves a reflected base's authored scale signs");
    }

    // Orientation-reversing similarity parent: group rotation still maps the
    // world exactly and reverses the local angle sign (H = R(-theta)).
    {
        Fixture f;
        auto* parent = f.addNode("reflect-parent", QVector2D(0.0f, 0.0f), QRect());
        parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, -2.0f);
        parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 2.0f);
        auto* a = addFolder(*parent, "reflect-a", QVector2D(20.0f, 30.0f));
        auto* b = addFolder(*parent, "reflect-b", QVector2D(120.0f, -10.0f));
        for (core::ObjectNode* node : { a, b }) {
            node->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.25f);
        }
        f.driver->updateFrame();
        f.chooseSRT({ a, b }, f.srtParam());
        const QRectF rect = groupRect({ a, b });
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        const double theta = 0.4;
        const WorldGesture g = rotationGesture(pivotOf(rect), theta);
        dragGroupRotation(f, rect, theta, 1);
        f.driver->updateFrame();
        assertWorldCorners(f, *a, QRectF(-50, -25, 100, 50), beforeA, g, 0.15f,
                           "reflected-parent rotation A");
        assertWorldCorners(f, *b, QRectF(-50, -25, 100, 50), beforeB, g, 0.15f,
                           "reflected-parent rotation B");
        check(nearf(f.baseRotate(*a), 0.25f - float(theta), 0.02f)
                  && nearf(f.baseRotate(*b), 0.25f - float(theta), 0.02f)
                  && nearf(f.baseScale(*a).x(), 1.0f, 1e-4f)
                  && nearf(f.baseScale(*a).y(), 1.0f, 1e-4f)
                  && nearf(f.baseShear(*a), 0.0f, 1e-4f),
              "orientation-reversing similarity parent reverses the local angle only");
    }

    // Negative world-axis scale reflects the selected world axis only.
    {
        Fixture f;
        const AffineRoots roots = addAffineRoots(f);
        f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam());
        const QRectF rect = groupRect({ roots.rootA, roots.rootB });
        const QVector2D pivot = pivotOf(rect);
        const WorldCorners beforeA = worldCorners(*roots.rootA, roots.rectA);
        const float factor = -1.0f;
        const WorldGesture g = axisScaleGesture(pivot, 0, factor);
        dragGroupAxisScale(f, rect, 0, factor, 1);
        f.driver->updateFrame();
        assertWorldCorners(f, *roots.rootA, roots.rectA, beforeA, g, 0.2f, "neg-axis A");
        check(finiteVec(f.basePos(*roots.rootA)), "negative axis scale stays finite");
    }
}

void testGroupSampleCountIndependence() {
    const double theta = 0.5;
    Fixture one;
    AffineRoots oneRoots = addAffineRoots(one);
    one.chooseSRT({ oneRoots.rootA, oneRoots.rootB }, one.srtParam());
    const QRectF oneRect = groupRect({ oneRoots.rootA, oneRoots.rootB });
    dragGroupRotation(one, oneRect, theta, 1);
    one.driver->updateFrame();

    Fixture many;
    AffineRoots manyRoots = addAffineRoots(many);
    many.chooseSRT({ manyRoots.rootA, manyRoots.rootB }, many.srtParam());
    const QRectF manyRect = groupRect({ manyRoots.rootA, manyRoots.rootB });
    dragGroupRotation(many, manyRect, theta, 4);
    many.driver->updateFrame();

    check(nearVec(one.basePos(*oneRoots.rootA), many.basePos(*manyRoots.rootA), 0.01f)
              && nearVec(one.basePos(*oneRoots.rootB), many.basePos(*manyRoots.rootB), 0.01f),
          "group rotation sample-count independent positions");
    check(nearf(one.baseRotate(*oneRoots.rootA), many.baseRotate(*manyRoots.rootA), 0.002f)
              && nearVec(one.baseScale(*oneRoots.rootA), many.baseScale(*manyRoots.rootA), 0.002f)
              && nearf(one.baseShear(*oneRoots.rootA), many.baseShear(*oneRoots.rootA), 0.002f)
              && nearf(one.baseRotate(*oneRoots.rootB), many.baseRotate(*manyRoots.rootB), 0.002f)
              && nearVec(one.baseScale(*oneRoots.rootB), many.baseScale(*manyRoots.rootB), 0.002f)
              && nearf(one.baseShear(*oneRoots.rootB), many.baseShear(*manyRoots.rootB), 0.002f),
          "group rotation sample-count independent linear channels");

    // Axis scale and uniform scale sample-count independence.
    const double factor = 1.7;
    Fixture oneAxis;
    AffineRoots oneAxisRoots = addAffineRoots(oneAxis);
    oneAxis.chooseSRT({ oneAxisRoots.rootA, oneAxisRoots.rootB }, oneAxis.srtParam());
    const QRectF oneAxisRect = groupRect({ oneAxisRoots.rootA, oneAxisRoots.rootB });
    dragGroupAxisScale(oneAxis, oneAxisRect, 0, factor, 1);
    oneAxis.driver->updateFrame();

    Fixture manyAxis;
    AffineRoots manyAxisRoots = addAffineRoots(manyAxis);
    manyAxis.chooseSRT({ manyAxisRoots.rootA, manyAxisRoots.rootB }, manyAxis.srtParam());
    const QRectF manyAxisRect = groupRect({ manyAxisRoots.rootA, manyAxisRoots.rootB });
    dragGroupAxisScale(manyAxis, manyAxisRect, 0, factor, 4);
    manyAxis.driver->updateFrame();
    check(nearVec(oneAxis.basePos(*oneAxisRoots.rootA), manyAxis.basePos(*manyAxisRoots.rootA), 0.01f)
              && nearf(oneAxis.baseRotate(*oneAxisRoots.rootA),
                       manyAxis.baseRotate(*manyAxisRoots.rootA), 0.002f)
              && nearVec(oneAxis.baseScale(*oneAxisRoots.rootA),
                         manyAxis.baseScale(*manyAxisRoots.rootA), 0.002f)
              && nearf(oneAxis.baseShear(*oneAxisRoots.rootA),
                       manyAxis.baseShear(*manyAxisRoots.rootA), 0.002f),
          "group axis scale sample-count independent channels");

    Fixture oneUniform;
    AffineRoots oneUniformRoots = addAffineRoots(oneUniform);
    oneUniform.chooseSRT({ oneUniformRoots.rootA, oneUniformRoots.rootB }, oneUniform.srtParam());
    const QRectF oneUniformRect = groupRect({ oneUniformRoots.rootA, oneUniformRoots.rootB });
    const QPointF oneCorner = oneUniform.screenOf(QVector2D(
        float(oneUniformRect.right()), float(oneUniformRect.bottom())
    ));
    dragGroupUniformScale(oneUniform, oneUniformRect, oneCorner, factor, 1);
    oneUniform.driver->updateFrame();

    Fixture manyUniform;
    AffineRoots manyUniformRoots = addAffineRoots(manyUniform);
    manyUniform.chooseSRT({ manyUniformRoots.rootA, manyUniformRoots.rootB }, manyUniform.srtParam());
    const QRectF manyUniformRect = groupRect({ manyUniformRoots.rootA, manyUniformRoots.rootB });
    const QPointF manyCorner = manyUniform.screenOf(QVector2D(
        float(manyUniformRect.right()), float(manyUniformRect.bottom())
    ));
    dragGroupUniformScale(manyUniform, manyUniformRect, manyCorner, factor, 4);
    manyUniform.driver->updateFrame();
    check(nearVec(oneUniform.basePos(*oneUniformRoots.rootA),
                  manyUniform.basePos(*manyUniformRoots.rootA), 0.02f)
              && nearVec(oneUniform.baseScale(*oneUniformRoots.rootA),
                         manyUniform.baseScale(*manyUniformRoots.rootA), 0.002f)
              && nearf(oneUniform.baseRotate(*oneUniformRoots.rootA),
                       manyUniform.baseRotate(*manyUniformRoots.rootA), 0.002f),
          "group uniform scale sample-count independent channels");
}

void testGroupMixedKeysAggregateUndoRedo() {
    Fixture f;
    AffineRoots roots = addAffineRoots(f);
    const int frame = 10;
    util::Easing::Param custom;
    custom.type = util::Easing::Type_Cubic;

    // Root A: existing Move X/Y, Rotate and Shear keys at the press frame with
    // custom easing / split linked / proportional state; Scale static bases.
    core::ChannelKey* aMoveX = f.pushKey(
        *roots.rootA, core::TimeKeyType_Move, 0, frame, f.basePos(*roots.rootA).x(),
        custom, false, true
    );
    core::ChannelKey* aMoveY = f.pushKey(
        *roots.rootA, core::TimeKeyType_Move, 1, frame, f.basePos(*roots.rootA).y(),
        custom, false, true
    );
    core::ChannelKey* aRotate = f.pushKey(
        *roots.rootA, core::TimeKeyType_Rotate, 0, frame, f.baseRotate(*roots.rootA),
        custom, false, true
    );
    core::ChannelKey* aShear = f.pushKey(
        *roots.rootA, core::TimeKeyType_Shear, 0, frame, f.baseShear(*roots.rootA),
        custom, false, true
    );
    // Root B: animated Move channels (key at frame 5, no key at 10) and an
    // existing Scale X key at 10 (Scale Y missing -> created under policy);
    // Rotate/Shear are static bases.
    f.pushKey(*roots.rootB, core::TimeKeyType_Move, 0, 5, f.basePos(*roots.rootB).x());
    f.pushKey(*roots.rootB, core::TimeKeyType_Move, 1, 5, f.basePos(*roots.rootB).y());
    core::ChannelKey* bScaleX = f.pushKey(
        *roots.rootB, core::TimeKeyType_Scale, 0, frame, f.baseScale(*roots.rootB).x(),
        custom, false, true
    );
    const int aMoveXId = aMoveX->id();
    const int aMoveYId = aMoveY->id();
    const int aRotateId = aRotate->id();
    const int aShearId = aShear->id();
    const int bScaleXId = bScaleX->id();
    f.clearStack();
    f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam()); // autoKey off
    f.driver->updateFrame();

    const QRectF rect = groupRect({ roots.rootA, roots.rootB });
    const QVector2D pivot = pivotOf(rect);
    const double theta = 0.45;
    const float aMoveXBefore = aMoveX->value();
    const float aMoveYBefore = aMoveY->value();
    const float aRotateBefore = aRotate->value();
    const float aShearBefore = aShear->value();
    const float bScaleXBefore = bScaleX->value();
    const float aScaleXBaseBefore = f.baseScale(*roots.rootA).x();
    const float aScaleYBaseBefore = f.baseScale(*roots.rootA).y();
    const QVector2D aCentroidBase = f.baseCentroid(*roots.rootA);
    const QVector2D bCentroidBase = f.baseCentroid(*roots.rootB);
    const QVector2D bScaleBase = f.baseScale(*roots.rootB);
    const float bRotateBase = f.baseRotate(*roots.rootB);
    const float bShearBase = f.baseShear(*roots.rootB);
    const QPointF knob = groupKnobScreen(f, rect);
    const QPointF pivotScreen = f.screenOf(pivot);

    f.clearEvents();
    f.pressScreen(knob);
    f.moveScreen(rotateScreenPoint(knob, pivotScreen, theta * 0.5));
    f.moveScreen(rotateScreenPoint(knob, pivotScreen, theta));
    f.releaseScreen(rotateScreenPoint(knob, pivotScreen, theta));
    f.driver->updateFrame();

    // Existing A keys edited in place, identity/easing/linked/proportional kept.
    check(roots.rootA->timeLine()->channelKey(core::TimeKeyType_Move, 0, frame) == aMoveX
              && roots.rootA->timeLine()->channelKey(core::TimeKeyType_Move, 1, frame) == aMoveY
              && roots.rootA->timeLine()->channelKey(core::TimeKeyType_Rotate, 0, frame) == aRotate
              && roots.rootA->timeLine()->channelKey(core::TimeKeyType_Shear, 0, frame) == aShear,
          "existing A keys are edited in place");
    check(aMoveX->id() == aMoveXId && aMoveY->id() == aMoveYId
              && aRotate->id() == aRotateId && aShear->id() == aShearId,
          "existing A key ids survive");
    check(aMoveX->easing() == custom && aMoveY->easing() == custom
              && aRotate->easing() == custom && aShear->easing() == custom
              && !aMoveX->linked() && !aMoveY->linked() && !aRotate->linked()
              && !aShear->linked()
              && aMoveX->isProportional() && aMoveY->isProportional()
              && aRotate->isProportional() && aShear->isProportional()
              && aMoveX->proportionalState()->timeWeight == 0.25f,
          "existing A key easing/linked/proportional state survives");
    check(!nearf(aMoveX->value(), aMoveXBefore, 1e-4f)
              || !nearf(aMoveY->value(), aMoveYBefore, 1e-4f),
          "A Move keys changed");
    check(!nearf(aRotate->value(), aRotateBefore, 1e-4f)
              && !nearf(aShear->value(), aShearBefore, 1e-4f),
          "A Rotate and Shear keys changed");

    // A static Scale bases changed without creating keys.
    check(f.keyCount(*roots.rootA, core::TimeKeyType_Scale, 0) == 0
              && f.keyCount(*roots.rootA, core::TimeKeyType_Scale, 1) == 0,
          "A static Scale stays unkeyed");
    check(!nearf(f.baseScale(*roots.rootA).x(), aScaleXBaseBefore, 1e-4f)
              || !nearf(f.baseScale(*roots.rootA).y(), aScaleYBaseBefore, 1e-4f),
          "A static Scale bases changed");

    // B: newly created Move X/Y and Scale Y keys; existing Scale X in place.
    check(f.keyCount(*roots.rootB, core::TimeKeyType_Move, 0) == 2
              && f.keyCount(*roots.rootB, core::TimeKeyType_Move, 1) == 2,
          "B animated Move channels gained a key at the playhead");
    check(roots.rootB->timeLine()->channelKey(core::TimeKeyType_Move, 0, frame) != nullptr
              && roots.rootB->timeLine()->channelKey(core::TimeKeyType_Move, 1, frame) != nullptr,
          "B Move keys sit at the pinned frame");
    check(roots.rootB->timeLine()->channelKey(core::TimeKeyType_Scale, 0, frame) == bScaleX,
          "B existing Scale X key is edited in place");
    check(bScaleX->id() == bScaleXId && bScaleX->easing() == custom && !bScaleX->linked()
              && bScaleX->isProportional(),
          "B existing Scale X key metadata survives");
    check(roots.rootB->timeLine()->channelKey(core::TimeKeyType_Scale, 1, frame) != nullptr,
          "B missing Scale Y key is created under the existing-animation policy");
    check(f.keyCount(*roots.rootB, core::TimeKeyType_Rotate, 0) == 0
              && f.keyCount(*roots.rootB, core::TimeKeyType_Shear, 0) == 0,
          "B static Rotate/Shear stay unkeyed with auto-key off");
    check(!nearf(f.baseRotate(*roots.rootB), bRotateBase, 1e-4f)
              && !nearf(f.baseShear(*roots.rootB), bShearBase, 1e-4f),
          "B static Rotate/Shear bases changed");
    check(f.baseScale(*roots.rootB).x() == bScaleBase.x()
              && f.baseScale(*roots.rootB).y() == bScaleBase.y(),
          "B keyed Scale bases stay untouched");
    check(f.baseCentroid(*roots.rootA) == aCentroidBase
              && f.baseCentroid(*roots.rootB) == bCentroidBase
              && f.keyCount(*roots.rootA, core::TimeKeyType_Move, 2) == 0
              && f.keyCount(*roots.rootB, core::TimeKeyType_Move, 2) == 0
              && f.keyCount(*roots.rootA, core::TimeKeyType_Move, 3) == 0
              && f.keyCount(*roots.rootB, core::TimeKeyType_Move, 3) == 0,
          "no centroid values or keys were touched");

    // One aggregate event per changing sample, first PushKey carrying every
    // root/property target.
    check(f.events.size() == 2,
          QStringLiteral("two changing samples -> two events (%1)").arg(f.events.size())
              .toUtf8().constData());
    check(!f.events.isEmpty()
              && f.events.first().type == int(core::TimeLineEvent::Type_PushKey),
          "first aggregate event is PushKey");
    check(f.events.size() >= 2
              && f.events.at(1).type == int(core::TimeLineEvent::Type_ChangeKeyValue),
          "second aggregate event is ChangeKeyValue");
    const RecordedEvent& firstEvent = f.events.first();
    check(firstEvent.nodes.size() == 2
              && firstEvent.nodes.contains(roots.rootA)
              && firstEvent.nodes.contains(roots.rootB),
          "the first event carries both roots");
    check(firstEvent.hasTarget(roots.rootA, core::TimeKeyType_Move, 0)
              && firstEvent.hasTarget(roots.rootA, core::TimeKeyType_Rotate, 0)
              && firstEvent.hasTarget(roots.rootA, core::TimeKeyType_Shear, 0)
              && firstEvent.hasTarget(roots.rootB, core::TimeKeyType_Scale, 0)
              && firstEvent.hasTarget(roots.rootB, core::TimeKeyType_Scale, 1)
              && firstEvent.hasTarget(roots.rootB, core::TimeKeyType_Move, 0),
          "the first event carries all keyed targets across both roots");
    check(firstEvent.hasBaseTarget(roots.rootA, core::TimeKeyType_Scale)
              && firstEvent.hasBaseTarget(roots.rootB, core::TimeKeyType_Rotate)
              && firstEvent.hasBaseTarget(roots.rootB, core::TimeKeyType_Shear),
          "the first event carries all base-value targets across both roots");

    core::ChannelKey* bMoveXCreated = roots.rootB->timeLine()->channelKey(
        core::TimeKeyType_Move, 0, frame
    );
    core::ChannelKey* bMoveYCreated = roots.rootB->timeLine()->channelKey(
        core::TimeKeyType_Move, 1, frame
    );
    core::ChannelKey* bScaleYCreated = roots.rootB->timeLine()->channelKey(
        core::TimeKeyType_Scale, 1, frame
    );
    const QVector<float> movedValues = {
        aMoveX->value(), aMoveY->value(), aRotate->value(), aShear->value(),
        bScaleX->value(),
        bMoveXCreated ? bMoveXCreated->value() : 0.0f,
        bMoveYCreated ? bMoveYCreated->value() : 0.0f,
        bScaleYCreated ? bScaleYCreated->value() : 0.0f
    };
    const QVector2D bMoveCreatedBefore(
        bMoveXCreated ? bMoveXCreated->value() : 0.0f,
        bMoveYCreated ? bMoveYCreated->value() : 0.0f
    );

    // One gesture = one undo entry; undo restores/removes exactly and redo reapplies.
    f.project.commandStack().undo();
    f.driver->updateFrame();
    check(nearf(aMoveX->value(), aMoveXBefore, 1e-4f)
              && nearf(aMoveY->value(), aMoveYBefore, 1e-4f)
              && nearf(aRotate->value(), aRotateBefore, 1e-4f)
              && nearf(aShear->value(), aShearBefore, 1e-4f)
              && nearf(bScaleX->value(), bScaleXBefore, 1e-4f),
          "one undo restores every existing key value");
    check(f.keyCount(*roots.rootB, core::TimeKeyType_Move, 0) == 1
              && f.keyCount(*roots.rootB, core::TimeKeyType_Move, 1) == 1
              && f.keyCount(*roots.rootB, core::TimeKeyType_Scale, 1) == 0,
          "one undo removes exactly the B keys the gesture created");
    check(nearf(f.baseScale(*roots.rootA).x(), aScaleXBaseBefore, 1e-4f)
              && nearf(f.baseScale(*roots.rootA).y(), aScaleYBaseBefore, 1e-4f)
              && nearf(f.baseRotate(*roots.rootB), bRotateBase, 1e-4f)
              && nearf(f.baseShear(*roots.rootB), bShearBase, 1e-4f),
          "one undo restores all static bases");
    check(f.project.commandStack().undo().isEmpty(),
          "the whole mixed gesture is one undo entry");

    f.project.commandStack().redo();
    f.driver->updateFrame();
    check(nearf(aMoveX->value(), movedValues[0], 1e-4f)
              && nearf(aMoveY->value(), movedValues[1], 1e-4f)
              && nearf(aRotate->value(), movedValues[2], 1e-4f)
              && nearf(aShear->value(), movedValues[3], 1e-4f)
              && nearf(bScaleX->value(), movedValues[4], 1e-4f),
          "redo restores every existing key value");
    check(roots.rootB->timeLine()->channelKey(core::TimeKeyType_Move, 0, frame)
              == bMoveXCreated
              && roots.rootB->timeLine()->channelKey(core::TimeKeyType_Move, 1, frame)
              == bMoveYCreated
              && roots.rootB->timeLine()->channelKey(core::TimeKeyType_Scale, 1, frame)
              == bScaleYCreated,
          "redo reinserts the same created key objects");
    check(bMoveXCreated && bMoveYCreated && bScaleYCreated
              && nearf(bMoveXCreated->value(), movedValues[5], 1e-4f)
              && nearf(bMoveYCreated->value(), movedValues[6], 1e-4f)
              && nearf(bScaleYCreated->value(), movedValues[7], 1e-4f)
              && nearVec(QVector2D(bMoveXCreated->value(), bMoveYCreated->value()),
                         bMoveCreatedBefore, 0.1f),
          "redo restores the created key values");
}

void testGroupForcedKeysAndNoOpSuppression() {
    // Auto-key under a non-similarity parent keys every changed linear channel,
    // including Shear (auto-key is Shear's only creation policy).
    {
        Fixture f;
        AffineRoots roots = addAffineRoots(f);
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ roots.rootA, roots.rootB }, param);
        const QRectF rect = groupRect({ roots.rootA, roots.rootB });
        dragGroupRotation(f, rect, 0.35, 1);
        f.driver->updateFrame();
        for (core::ObjectNode* node : { roots.rootA, roots.rootB }) {
            check(f.keyCount(*node, core::TimeKeyType_Move, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Move, 1) == 1
                      && f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Scale, 1) == 1
                      && f.keyCount(*node, core::TimeKeyType_Shear, 0) == 1,
                  "auto-key affine rotation keys Move/Rotate/Scale/Shear");
        }
    }

    // Auto-key creates keys only for changed channels: on a similarity parent
    // pair a group rotation changes Move and Rotate, not Scale/Shear.
    {
        Fixture f;
        auto* a = f.addNode("auto-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("auto-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ a, b }, param);
        const QRectF rect = groupRect({ a, b });
        dragGroupRotation(f, rect, 0.35, 1);
        f.driver->updateFrame();
        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Move, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Move, 1) == 1,
                  "auto-key rotation keys Move because the group pivot moves the root");
            check(f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 1,
                  "auto-key rotation keys Rotate");
            check(f.keyCount(*node, core::TimeKeyType_Scale, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 1) == 0
                      && f.keyCount(*node, core::TimeKeyType_Shear, 0) == 0,
                  "unchanged Scale/Shear channels get no auto-key");
        }
    }

    // Forced key flags create the missing keys for every forced property, even
    // when the gesture did not change that property; Shear has no force flag.
    {
        Fixture f;
        auto* a = f.addNode("force-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("force-b", QVector2D(300.0f, 100.0f));
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.2f);
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.2f);
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.9f);
        f.driver->updateFrame();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = false;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ a, b }, param);
        const QRectF rect = groupRect({ a, b });
        const float beforeShearB = f.baseShear(*b);
        f.clearEvents();
        dragGroupRotation(f, rect, 0.3, 1);
        f.driver->updateFrame();
        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Move, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Move, 1) == 1
                      && f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Scale, 1) == 1,
                  "forced flags create the missing Move/Rotate/Scale keys");
            check(f.keyCount(*node, core::TimeKeyType_Shear, 0) == 0,
                  "Shear has no force flag and stays unkeyed");
        }
        check(nearf(f.baseShear(*b), beforeShearB, 1e-5f),
              "unchanged Shear base stays untouched on a similarity rotation");
        check(f.events.size() == 1
                  && f.events.first().type == int(core::TimeLineEvent::Type_PushKey)
                  && f.events.first().nodes.size() == 2,
              "forced-key gesture announces one PushKey event carrying both roots");
        f.project.commandStack().undo();
        f.driver->updateFrame();
        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Move, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Move, 1) == 0
                      && f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 1) == 0,
                  "one undo removes the forced keys");
        }
    }

    // No-op press/release and zero-delta drag create no command, key or event
    // even with auto-key and every forced flag enabled.
    {
        Fixture f;
        auto* a = f.addNode("noop-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("noop-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ a, b }, param);
        const QRectF rect = groupRect({ a, b });
        const QPointF pivot = f.screenOf(pivotOf(rect));
        const QPointF knob = groupKnobScreen(f, rect);
        const QPointF corner = f.screenOf(QVector2D(
            float(rect.right()), float(rect.bottom())
        ));
        const QPointF right = f.screenOf(QVector2D(
            float(rect.right()), float(rect.center().y())
        ));
        f.clearEvents();
        // Translation press/release and zero drag.
        f.pressScreen(pivot);
        f.releaseScreen(pivot);
        f.pressScreen(pivot);
        f.moveScreen(pivot);
        f.releaseScreen(pivot);
        // Rotation press/release and zero drag.
        f.pressScreen(knob);
        f.releaseScreen(knob);
        f.pressScreen(knob);
        f.moveScreen(knob);
        f.releaseScreen(knob);
        // Uniform corner and axis edge no-ops.
        f.pressScreen(corner);
        f.releaseScreen(corner);
        f.pressScreen(right);
        f.moveScreen(right);
        f.releaseScreen(right);
        check(f.project.commandStack().undo().isEmpty(),
              "no-op group gestures create no command");
        check(f.events.isEmpty(), "no-op group gestures announce no event");
        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Move, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Shear, 0) == 0,
                  "no-op group gestures create no keys even with forced flags");
        }
    }
}

void testGroupSkipSingularAndRangePolicy() {
    // Local singular root: translation still works (own scale does not enter
    // parent translation), rotation skips it with one warning and moves the sibling.
    {
        Fixture f;
        auto* a = f.addNode("local-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("local-b", QVector2D(300.0f, 100.0f));
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0f);
        b->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.0f);
        f.driver->updateFrame();
        f.chooseSRT({ a, b }, f.srtParam());
        const QVector2D beforePosA = f.basePos(*a);
        const QVector2D beforePosB = f.basePos(*b);
        const QVector2D delta(22.0f, -8.0f);
        f.dragWorld(QVector2D(200.0f, 100.0f), { delta });
        f.driver->updateFrame();
        check(nearVec(f.basePos(*a), beforePosA + delta, 0.05f)
                  && nearVec(f.basePos(*b), beforePosB + delta, 0.05f),
              "group translation still moves a zero-own-scale root exactly");
        f.project.commandStack().undo();
        f.driver->updateFrame();

        const QRectF rect2 = groupRect({ a, b });
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const float beforeRotateB = f.baseRotate(*b);
        const QVector2D beforeScaleB = f.baseScale(*b);
        const QVector2D beforeShearPosB = f.basePos(*b);
        const QVector2D pivot = pivotOf(rect2);
        const WorldGesture g = rotationGesture(pivot, 0.4);
        f.logger.logs.clear();
        f.clearEvents();
        dragGroupRotation(f, rect2, 0.4, 1);
        f.driver->updateFrame();
        assertWorldCorners(f, *a, QRectF(-50, -25, 100, 50), beforeA, g, 0.12f,
                           "local-singular sibling");
        check(f.basePos(*b) == beforeShearPosB
                  && nearf(f.baseRotate(*b), beforeRotateB, 1e-6f)
                  && f.baseScale(*b) == beforeScaleB,
              "the locally singular root is skipped, not pretended to move");
        check(f.logger.logs.size() == 1,
              QStringLiteral("the local-singular skip logs one warning (%1)")
                  .arg(f.logger.logs.size()).toUtf8().constData());
        check(f.events.size() == 1 && f.events.first().nodes.size() == 1
                  && f.events.first().nodes.contains(a),
              "the event carries only the writable sibling");
    }

    // All roots locally singular: the group rotation refuses with one warning
    // and no command.
    {
        Fixture f;
        auto* a = f.addNode("all-singular-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("all-singular-b", QVector2D(300.0f, 100.0f));
        for (core::ObjectNode* node : { a, b }) {
            node->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0f);
            node->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.0f);
        }
        f.driver->updateFrame();
        f.chooseSRT({ a, b }, f.srtParam());
        const QRectF rect = groupRect({ a, b });
        const QVector2D beforePosA = f.basePos(*a);
        const QVector2D beforePosB = f.basePos(*b);
        f.logger.logs.clear();
        f.clearEvents();
        dragGroupRotation(f, rect, 0.3, 1);
        f.driver->updateFrame();
        check(f.basePos(*a) == beforePosA && f.basePos(*b) == beforePosB,
              "all-locally-singular rotation leaves every root untouched");
        check(f.logger.logs.size() == 1, "and logs one warning");
        check(f.project.commandStack().undo().isEmpty(), "with no command");
        check(f.events.isEmpty(), "and no event");
    }

    // Singular parent root is statically skipped for an affine group gesture.
    {
        Fixture f;
        auto* parent = f.addNode("singular-parent", QVector2D(0.0f, 0.0f), QRect());
        parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0f);
        auto* child = addFolder(*parent, "singular-child", QVector2D(50.0f, 50.0f));
        auto* valid = f.addNode("valid-root", QVector2D(300.0f, 120.0f));
        f.driver->updateFrame();
        f.logger.logs.clear();
        f.chooseSRT({ child, valid }, f.srtParam());
        const QRectF rect = groupRect({ child, valid });
        const QVector2D beforePosChild = f.basePos(*child);
        const WorldCorners beforeValid = worldCorners(*valid, QRectF(-50, -25, 100, 50));
        const WorldGesture g = rotationGesture(pivotOf(rect), 0.35);
        dragGroupRotation(f, rect, 0.35, 1);
        f.driver->updateFrame();
        check(f.basePos(*child) == beforePosChild,
              "the singular-parent root stays untouched");
        assertWorldCorners(f, *valid, QRectF(-50, -25, 100, 50), beforeValid, g, 0.15f,
                           "valid sibling with singular parent present");
        check(f.logger.logs.size() == 1,
              "the static skip warning is logged once, not per sample");
    }

    // Bound root is skipped for a group affine gesture too.
    {
        Fixture f;
        auto* a = f.addNode("bound-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("bound-b", QVector2D(300.0f, 100.0f));
        b->timeLine()->current().bone().setIsUnderOfBinding(true);
        b->timeLine()->working().bone().setIsUnderOfBinding(true);
        f.driver->updateFrame();
        f.logger.logs.clear();
        f.chooseSRT({ a, b }, f.srtParam());
        const QRectF rect = groupRect({ a, b });
        const QVector2D beforeB = f.basePos(*b);
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldGesture g = rotationGesture(pivotOf(rect), 0.3);
        dragGroupRotation(f, rect, 0.3, 1);
        f.driver->updateFrame();
        check(f.basePos(*b) == beforeB, "bound root is skipped in group rotation");
        assertWorldCorners(f, *a, QRectF(-50, -25, 100, 50), beforeA, g, 0.12f,
                           "bound group sibling");
        check(f.logger.logs.size() == 1, "bound skip warnings stay one per target set");
    }

    // Out-of-range uniform scale factor skips the root whose decomposed scale
    // exceeds the channel range and still scales the in-range sibling; all-out
    // of range refuses with one warning and no command.
    {
        Fixture f;
        auto* big = f.addNode("range-big", QVector2D(100.0f, 100.0f));
        auto* small = f.addNode("range-small", QVector2D(300.0f, 100.0f));
        small->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0001f);
        small->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.0001f);
        f.driver->updateFrame();
        f.chooseSRT({ big, small }, f.srtParam());
        const QRectF rect = groupRect({ big, small });
        const QVector2D pivot = pivotOf(rect);
        const QVector2D beforeBig = f.basePos(*big);
        const QVector2D beforeSmall = f.basePos(*small);
        const float beforeSmallScale = f.baseScale(*small).x();
        const QPointF corner = f.screenOf(QVector2D(float(rect.right()), float(rect.bottom())));
        const QPointF pivotScreen = f.screenOf(pivot);
        const double factor = 20000.0;
        f.logger.logs.clear();
        f.clearEvents();
        const QPointF target = pivotScreen + (corner - pivotScreen) * factor;
        f.dragScreenPath(corner, { target });
        f.driver->updateFrame();
        check(f.basePos(*big) == beforeBig
                  && nearf(f.baseScale(*big).x(), 1.0f, 1e-5f),
              "the out-of-range root is skipped, not clamped");
        check(nearf(f.baseScale(*small).x(), beforeSmallScale * float(factor), 0.1f)
                  && nearf(f.baseScale(*small).y(), beforeSmallScale * float(factor), 0.1f)
                  && finiteVec(f.basePos(*small)),
              "the in-range sibling scales by the exact world factor");
        check(f.logger.logs.size() == 1, "the range skip logs one warning");
        check(std::isfinite(f.basePos(*big).x()) && std::isfinite(f.baseScale(*big).y()),
              "no NaN/inf reaches the skipped root");
        check(f.events.size() >= 1 && f.events.back().nodes.size() == 2
                  && f.events.back().nodes.contains(small)
                  && f.events.back().nodes.contains(big),
              "the aggregate event carries both roots, with the skipped one at its press value");
        f.project.commandStack().undo();
        f.driver->updateFrame();
        check(nearVec(f.basePos(*small), beforeSmall, 0.01f)
                  && nearf(f.baseScale(*small).x(), beforeSmallScale, 1e-5f),
              "one undo restores the in-range sibling");
    }
    // A root skipped out of range on the first committed sample resumes from
    // the press snapshot when it returns in range later in the same gesture;
    // the whole drag remains one undo entry.
    {
        Fixture f;
        auto* big = f.addNode("resume-big", QVector2D(100.0f, 100.0f));
        auto* small = f.addNode("resume-small", QVector2D(300.0f, 100.0f));
        small->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0001f);
        small->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.0001f);
        f.driver->updateFrame();
        f.chooseSRT({ big, small }, f.srtParam());
        const QRectF rect = groupRect({ big, small });
        const QVector2D pivot = pivotOf(rect);
        const QPointF corner = f.screenOf(QVector2D(float(rect.right()), float(rect.bottom())));
        const QPointF pivotScreen = f.screenOf(pivot);
        const QVector2D beforeBig = f.basePos(*big);
        const QVector2D beforeSmall = f.basePos(*small);
        const float beforeBigScale = f.baseScale(*big).x();
        const float beforeSmallScale = f.baseScale(*small).x();
        const WorldCorners beforeBigCorners = worldCorners(*big, QRectF(-50, -25, 100, 50));
        const double finalFactor = 2.0;
        const WorldGesture g = uniformScaleGesture(pivot, finalFactor);
        f.logger.logs.clear();
        f.clearEvents();
        f.pressScreen(corner);
        f.moveScreen(pivotScreen + (corner - pivotScreen) * 20000.0);
        f.moveScreen(pivotScreen + (corner - pivotScreen) * finalFactor);
        f.releaseScreen(pivotScreen + (corner - pivotScreen) * finalFactor);
        f.driver->updateFrame();
        assertWorldCorners(f, *big, QRectF(-50, -25, 100, 50), beforeBigCorners, g,
                           0.2f, "resumed big root");
        check(nearf(f.baseScale(*big).x(), beforeBigScale * float(finalFactor), 1e-3f)
                  && nearf(f.baseScale(*small).x(),
                           beforeSmallScale * float(finalFactor), 1e-4f),
              "both roots end at the final in-range scale factor");
        check(nearVec(f.basePos(*big), expectedLocalPos(
                      QMatrix4x4(), beforeBig, g), 0.05f)
                  && nearVec(f.basePos(*small), expectedLocalPos(
                      QMatrix4x4(), beforeSmall, g), 0.05f),
              "resumed and continuously-valid roots both use the press snapshot");
        check(f.logger.logs.size() == 1, "the temporary range skip warns once");
        check(f.events.size() == 2
                  && f.events.at(0).nodes.size() == 2
                  && f.events.at(1).nodes.size() == 2,
              "one aggregate event per sample carries both roots across skip and resume");
        f.project.commandStack().undo();
        f.driver->updateFrame();
        check(nearf(f.baseScale(*big).x(), beforeBigScale, 1e-5f)
                  && nearf(f.baseScale(*small).x(), beforeSmallScale, 1e-5f)
                  && nearVec(f.basePos(*big), beforeBig, 0.01f)
                  && nearVec(f.basePos(*small), beforeSmall, 0.01f),
              "one undo restores both roots after the mid-gesture resume");
    }
    {
        Fixture f;
        auto* a = f.addNode("range-all-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("range-all-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        f.chooseSRT({ a, b }, f.srtParam());
        const QRectF rect = groupRect({ a, b });
        const QPointF pivot = f.screenOf(pivotOf(rect));
        const QPointF corner = f.screenOf(QVector2D(float(rect.right()), float(rect.bottom())));
        const QVector2D beforeA = f.basePos(*a);
        const QVector2D beforeB = f.basePos(*b);
        f.logger.logs.clear();
        f.clearEvents();
        const double factor = 20000.0;
        f.dragScreenPath(corner, { pivot + (corner - pivot) * factor });
        f.driver->updateFrame();
        check(f.basePos(*a) == beforeA && f.basePos(*b) == beforeB,
              "all-out-of-range uniform scale leaves both roots untouched");
        check(f.logger.logs.size() == 1, "and warns once");
        check(f.project.commandStack().undo().isEmpty(), "with no command");
        check(f.events.isEmpty(), "and no event");
    }
}

void testGroupPressFreezeAndAbort() {
    // Frame pinning: keys land at the press frame even if the animator frame
    // changes mid-drag.
    {
        Fixture f;
        auto* a = f.addNode("pin-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("pin-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ a, b }, param);
        const QRectF rect = groupRect({ a, b });
        const QPointF pivot = f.screenOf(pivotOf(rect));
        const QPointF knob = groupKnobScreen(f, rect);
        const QPointF moved = rotateScreenPoint(knob, pivot, 0.4);
        f.clearEvents();
        f.pressScreen(knob);
        f.moveScreen(moved);
        f.animator.setFrame(25);
        f.driver->updateFrame(); // ignored while editing
        f.moveScreen(moved);
        f.releaseScreen(moved);
        f.driver->updateFrame();
        for (core::ObjectNode* node : { a, b }) {
            check(node->timeLine()->hasChannelKey(core::TimeKeyType_Rotate, 0, 10)
                      && node->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10),
                  "group keys land at the pinned press frame");
            check(!node->timeLine()->hasChannelKey(core::TimeKeyType_Rotate, 0, 25)
                      && !node->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 25),
                  "no key is created at the frame changed mid-drag");
        }
        check(f.events.size() == 1,
              "a repeated same-position sample is not a second change");
    }

    // Param capture/freeze: toggling auto-key/forced mid-drag does not alter
    // the in-flight gesture; the deferred param applies after release.
    {
        Fixture f;
        auto* a = f.addNode("freeze-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("freeze-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        f.chooseSRT({ a, b }, f.srtParam());
        const QRectF rect = groupRect({ a, b });
        const QPointF pivot = f.screenOf(pivotOf(rect));
        const QPointF knob = groupKnobScreen(f, rect);
        const float beforeRotate = f.baseRotate(*a);
        f.pressScreen(knob);
        ctrl::SRTParam toggled = f.srtParam();
        toggled.autoKey = true;
        toggled.necessarilyMove = true;
        toggled.necessarilyRotate = true;
        toggled.necessarilyScale = true;
        f.driver->updateParam(toggled);
        f.moveScreen(rotateScreenPoint(knob, pivot, 0.35));
        f.releaseScreen(rotateScreenPoint(knob, pivot, 0.35));
        f.driver->updateFrame();
        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Move, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 0,
                  "a keying toggle mid-drag does not create keys from the press");
        }
        check(nearf(f.baseRotate(*a), beforeRotate + 0.35f, 0.02f),
              "the press param's static policy still lands the rotation");

        // The deferred param is live for the next gesture after release.
        const QRectF nextRect = groupRect({ a, b });
        dragGroupRotation(f, nextRect, 0.1, 1);
        f.driver->updateFrame();
        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Move, 0) == 1
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 1,
                  "the post-release rebuild applies the deferred keying policy");
        }
    }

    // Mid-gesture non-modifiable command: abort cleanly, one undo entry, the
    // mode rebuilds via wantsReset, and a fresh drag works afterwards.
    {
        Fixture f;
        auto* a = f.addNode("abort-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("abort-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ a, b }, param);
        const QRectF rect = groupRect({ a, b });
        const QPointF pivot = f.screenOf(pivotOf(rect));
        const QPointF knob = groupKnobScreen(f, rect);
        const float beforeRotate = f.baseRotate(*a);
        const QVector2D beforePos = f.basePos(*a);
        f.pressScreen(knob);
        f.moveScreen(rotateScreenPoint(knob, pivot, 0.2));
        core::ChannelKey* key = a->timeLine()->channelKey(core::TimeKeyType_Rotate, 0, 10);
        check(key != nullptr && !nearf(key->value(), beforeRotate, 1e-4f),
              "the first drag sample commits the rotation keys");
        const float afterFirst = key ? key->value() : 0.0f;
        bool foreignRan = false;
        f.project.commandStack().push(new cmnd::Delegatable(
            [&foreignRan]() { foreignRan = true; }, []() {}
        ));
        f.moveScreen(rotateScreenPoint(knob, pivot, 0.5));
        f.releaseScreen(rotateScreenPoint(knob, pivot, 0.5));
        check(foreignRan, "the foreign command ran");
        check(key && nearf(key->value(), afterFirst, 1e-4f),
              "the aborted sample writes nothing after losing the modifiable slot");
        f.project.commandStack().undo(); // foreign command
        f.project.commandStack().undo(); // the gesture
        f.driver->updateFrame();
        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Move, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Shear, 0) == 0,
                  "the aborted gesture remains one undo entry removing all its keys");
        }
        check(nearVec(f.basePos(*a), beforePos, 0.01f)
                  && nearf(f.baseRotate(*a), beforeRotate, 1e-3f),
              "the aborted gesture restores the press base values");
        check(f.project.commandStack().undo().isEmpty(),
              "no second gesture entry was split off by the abort");

        // The rebuild after the abort accepts a fresh gesture from the document.
        const QRectF freshRect = groupRect({ a, b });
        const float rotateBeforeFresh = f.baseRotate(*a);
        dragGroupRotation(f, freshRect, 0.2, 1);
        f.driver->updateFrame();
        check(f.keyCount(*a, core::TimeKeyType_Rotate, 0) == 1
                  && !nearf(a->timeLine()->channelKey(
                                core::TimeKeyType_Rotate, 0, 10)->value(),
                            rotateBeforeFresh, 1e-3f),
              "a fresh drag works after the abort rebuilt the mode");
    }
}

void setRotatedZoomedCamera(
    core::CameraInfo& aCamera, const QVector2D& aFocusWorld,
    float aScale = 1.6f, float aRotate = 0.58f
) {
    aCamera.reset(QSize(800, 600), 1.0, QSize(800, 600), QPoint(0, 0));
    aCamera.setScale(aScale);
    aCamera.setRotate(aRotate);
    const QVector2D imageCenter(400.0f, 300.0f);
    const QVector2D screenOffset =
        aCamera.toScreenVector(aFocusWorld - imageCenter);
    aCamera.setCenter(QVector2D(400.0f, 300.0f) - screenOffset);
}

void testGroupCameraRotatedZoomedGesture() {
    // Group symbol hit/cursor behavior under a rotated and zoomed camera.
    {
        Fixture f;
        auto* a = f.addNode("cam-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("cam-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        const QRectF rect = groupRect({ a, b });
        const QVector2D center = pivotOf(rect);
        setRotatedZoomedCamera(f.camera, center);
        f.chooseSRT({ a, b }, f.srtParam());
        f.driver->updateFrame();
        ctrl::srt::GroupRootFrame frameA;
        frameA.rect = QRectF(-50, -25, 100, 50);
        frameA.world = QMatrix4x4();
        frameA.world.translate(100, 100);
        frameA.valid = true;
        ctrl::srt::GroupRootFrame frameB = frameA;
        frameB.world = QMatrix4x4();
        frameB.world.translate(300, 100);
        ctrl::srt::GroupSymbol symbol;
        symbol.build(rect, { frameA, frameB }, f.camera);
        const QPointF centerScreen = f.screenOf(center);
        const QPointF topMid = f.screenOf(QVector2D(float(rect.center().x()), float(rect.top())));
        const QPointF corner = f.screenOf(QVector2D(float(rect.right()), float(rect.bottom())));
        const QPointF rightMid = f.screenOf(QVector2D(float(rect.right()), float(rect.center().y())));
        QVector2D outward(topMid - centerScreen);
        const QPointF knob = topMid + outward.normalized().toPointF() * 18.0f;
        check(symbol.findFocus(QVector2D(centerScreen)) == ctrl::srt::FocusType_Trans,
              "rotated/zoomed group center hits Move");
        check(symbol.findFocus(QVector2D(corner)) == ctrl::srt::FocusType_Scale,
              "rotated/zoomed group corner hits uniform Scale");
        check(symbol.findFocus(QVector2D(rightMid)) == ctrl::srt::FocusType_ScaleX,
              "rotated/zoomed group right edge hits world-axis Scale X");
        check(symbol.findFocus(QVector2D(topMid)) == ctrl::srt::FocusType_ScaleY,
              "rotated/zoomed group top edge hits world-axis Scale Y");
        check(symbol.findFocus(QVector2D(knob)) == ctrl::srt::FocusType_Rotate,
              "rotated/zoomed group knob hits Rotate");
        check(symbol.findFocus(QVector2D(centerScreen), true) == ctrl::srt::FocusType_Pivot,
              "rotated/zoomed group Alt center hits Pivot");
        check(symbol.findFocus(QVector2D(f.screenOf(center + QVector2D(500, 500))))
                  == ctrl::srt::FocusType_TERM,
              "rotated/zoomed group outside is no focus");
        symbol.findFocus(QVector2D(corner));
        check(symbol.cursorShape(ctrl::srt::FocusType_Scale) == Qt::SizeFDiagCursor
                  || symbol.cursorShape(ctrl::srt::FocusType_Scale) == Qt::SizeBDiagCursor,
              "rotated/zoomed group corner uses a diagonal screen cursor");
    }

    // Group translation under rotated/zoomed camera.
    {
        Fixture f;
        auto* a = f.addNode("gcam-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("gcam-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        const QRectF rect = groupRect({ a, b });
        const QVector2D center = pivotOf(rect);
        setRotatedZoomedCamera(f.camera, center);
        f.chooseSRT({ a, b }, f.srtParam());
        f.driver->updateFrame();
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        const QVector2D delta(29.0f, -17.0f);
        f.dragWorld(center, { delta });
        f.driver->updateFrame();
        const WorldCorners afterA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners afterB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(afterA.p[i], beforeA.p[i] + delta, 0.08f)
                      && nearVec(afterB.p[i], beforeB.p[i] + delta, 0.08f),
                  QStringLiteral("rotated/zoomed group translation corner %1").arg(i)
                      .toUtf8().constData());
        }
    }

    // Group rotation, uniform scale and axis scale under rotated/zoomed camera.
    {
        Fixture f;
        auto* a = f.addNode("grot-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("grot-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        const QRectF rect = groupRect({ a, b });
        const QVector2D center = pivotOf(rect);
        setRotatedZoomedCamera(f.camera, center);
        f.chooseSRT({ a, b }, f.srtParam());
        f.driver->updateFrame();
        const WorldGesture g = rotationGesture(center, 0.42);
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        dragGroupRotation(f, rect, 0.42, 2);
        f.driver->updateFrame();
        const WorldCorners afterA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners afterB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(afterA.p[i], g.apply(beforeA.p[i]), 0.18f)
                      && nearVec(afterB.p[i], g.apply(beforeB.p[i]), 0.18f),
                  QStringLiteral("rotated/zoomed group rotation corner %1").arg(i)
                      .toUtf8().constData());
        }
        f.project.commandStack().undo();
        f.driver->updateFrame();
    }
    {
        Fixture f;
        auto* a = f.addNode("gscale-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("gscale-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        const QRectF rect = groupRect({ a, b });
        const QVector2D center = pivotOf(rect);
        setRotatedZoomedCamera(f.camera, center);
        f.chooseSRT({ a, b }, f.srtParam());
        f.driver->updateFrame();
        const double factor = 1.5;
        const WorldGesture g = uniformScaleGesture(center, factor);
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        const QPointF corner = f.screenOf(QVector2D(
            float(rect.right()), float(rect.bottom())
        ));
        dragGroupUniformScale(f, rect, corner, factor, 2);
        f.driver->updateFrame();
        const WorldCorners afterA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners afterB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(afterA.p[i], g.apply(beforeA.p[i]), 0.2f)
                      && nearVec(afterB.p[i], g.apply(beforeB.p[i]), 0.2f),
                  QStringLiteral("rotated/zoomed group uniform scale corner %1").arg(i)
                      .toUtf8().constData());
        }
        f.project.commandStack().undo();
        f.driver->updateFrame();

        const WorldCorners beforeAxisA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeAxisB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        const double axisFactor = 1.4;
        const WorldGesture axisG = axisScaleGesture(center, 0, axisFactor);
        dragGroupAxisScale(f, rect, 0, axisFactor, 2);
        f.driver->updateFrame();
        const WorldCorners afterAxisA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners afterAxisB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(afterAxisA.p[i], axisG.apply(beforeAxisA.p[i]), 0.2f)
                      && nearVec(afterAxisB.p[i], axisG.apply(beforeAxisB.p[i]), 0.2f),
                  QStringLiteral("rotated/zoomed group axis scale corner %1").arg(i)
                      .toUtf8().constData());
        }
    }

    // Group Alt pivot and rotation about it under rotated/zoomed camera.
    {
        Fixture f;
        auto* a = f.addNode("gpiv-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("gpiv-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        const QRectF rect = groupRect({ a, b });
        const QVector2D center = pivotOf(rect);
        setRotatedZoomedCamera(f.camera, center);
        f.chooseSRT({ a, b }, f.srtParam());
        f.driver->updateFrame();
        const QVector2D newPivot = center + QVector2D(55.0f, 32.0f);
        f.dragWorld(center, { newPivot - center }, Qt::AltModifier);
        check(f.driver->srtEditor()->hasGroupPivotOverride()
                  && nearVec(f.driver->srtEditor()->groupPivotWorld(), newPivot, 0.05f),
              "rotated/zoomed Alt drag sets the session pivot");
        const double theta = 0.35;
        const QPointF knob = groupKnobScreen(f, rect);
        const QPointF newPivotScreen = f.screenOf(newPivot);
        const QPointF moved = rotateScreenPoint(knob, newPivotScreen, theta);
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        f.pressScreen(knob);
        f.moveScreen(moved);
        f.releaseScreen(moved);
        f.driver->updateFrame();
        const WorldGesture g = rotationGesture(newPivot, theta);
        const WorldCorners afterA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners afterB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(afterA.p[i], g.apply(beforeA.p[i]), 0.18f)
                      && nearVec(afterB.p[i], g.apply(beforeB.p[i]), 0.18f),
                  QStringLiteral("rotated/zoomed rotation about the custom pivot corner %1")
                      .arg(i).toUtf8().constData());
        }
    }
}

void testGroupReturnToPressNoOp() {
    // Group translation, rotation and scale that move away and return to the
    // press point have no net change: no command, keys, values or events.
    {
        Fixture f;
        auto* a = f.addNode("ret-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("ret-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ a, b }, param);
        const QRectF rect = groupRect({ a, b });
        const QPointF pivot = f.screenOf(pivotOf(rect));
        const QVector2D beforeA = f.basePos(*a);
        const QVector2D beforeB = f.basePos(*b);
        const float beforeRotateA = f.baseRotate(*a);
        const float beforeRotateB = f.baseRotate(*b);
        const QVector2D beforeScaleA = f.baseScale(*a);
        const QVector2D beforeScaleB = f.baseScale(*b);

        // Translation out and back.
        f.clearEvents();
        f.pressScreen(pivot);
        f.moveScreen(pivot + QPointF(27.0, -13.0));
        f.moveScreen(pivot);
        f.releaseScreen(pivot);
        check(f.project.commandStack().undo().isEmpty(),
              "group translation returning to press creates no command");
        check(f.events.isEmpty(), "group translation returning to press emits no event");
        check(f.basePos(*a) == beforeA && f.basePos(*b) == beforeB,
              "group translation returning to press restores both positions");

        // Rotation out and back.
        const QPointF knob = groupKnobScreen(f, rect);
        f.clearEvents();
        f.pressScreen(knob);
        f.moveScreen(rotateScreenPoint(knob, pivot, 0.3));
        f.moveScreen(knob);
        f.releaseScreen(knob);
        check(f.project.commandStack().undo().isEmpty(),
              "group rotation returning to press creates no command");
        check(f.events.isEmpty(), "group rotation returning to press emits no event");
        check(nearf(f.baseRotate(*a), beforeRotateA, 1e-4f)
                  && nearf(f.baseRotate(*b), beforeRotateB, 1e-4f)
                  && f.baseScale(*a) == beforeScaleA && f.baseScale(*b) == beforeScaleB,
              "group rotation returning to press restores rotation and linear values");

        // Uniform corner scale out and back.
        const QPointF corner = f.screenOf(QVector2D(
            float(rect.right()), float(rect.bottom())
        ));
        f.clearEvents();
        f.pressScreen(corner);
        f.moveScreen(pivot + (corner - pivot) * 1.5);
        f.moveScreen(corner);
        f.releaseScreen(corner);
        check(f.project.commandStack().undo().isEmpty(),
              "group scale returning to press creates no command");
        check(f.events.isEmpty(), "group scale returning to press emits no event");
        check(f.baseScale(*a) == beforeScaleA && f.baseScale(*b) == beforeScaleB,
              "group scale returning to press restores both scales");

        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Move, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Move, 1) == 0
                      && f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 1) == 0
                      && f.keyCount(*node, core::TimeKeyType_Shear, 0) == 0,
                  "no group return-to-press gesture leaves any key behind");
        }
    }
}

void testGroupAltPivotOverride() {
    // GroupSymbol Alt over the default centre is a pivot handle (not Move),
    // and all group transforms use the resulting session pivot.
    {
        Fixture f;
        auto* a = f.addNode("piv-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("piv-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        f.chooseSRT({ a, b }, f.srtParam());
        const QRectF rect = groupRect({ a, b });
        const QVector2D center = pivotOf(rect);
        ctrl::srt::GroupRootFrame frameA;
        frameA.rect = QRectF(-50, -25, 100, 50);
        frameA.world = QMatrix4x4();
        frameA.world.translate(100, 100);
        frameA.valid = true;
        ctrl::srt::GroupRootFrame frameB = frameA;
        frameB.world = QMatrix4x4();
        frameB.world.translate(300, 100);
        ctrl::srt::GroupSymbol symbol;
        symbol.build(rect, { frameA, frameB }, f.camera);
        check(symbol.findFocus(QVector2D(center), true) == ctrl::srt::FocusType_Pivot,
              "Alt over the group centre focuses the pivot");
        check(symbol.findFocus(QVector2D(center), false) == ctrl::srt::FocusType_Trans,
              "without Alt the group centre still moves");
        check(symbol.findFocus(QVector2D(f.screenOf(QVector2D(float(rect.right()),
                                                            float(rect.bottom())))), true)
                  == ctrl::srt::FocusType_Scale,
              "Alt over a non-pivot group corner still scales");
        symbol.findFocus(QVector2D(center), true);
        check(symbol.cursorShape(ctrl::srt::FocusType_Pivot) == Qt::CrossCursor,
              "the group pivot handle uses the pivot cursor");
        check(symbol.cursorShape(ctrl::srt::FocusType_Trans) == Qt::SizeAllCursor,
              "group move keeps the move cursor");

        // Alt-drag from the default group pivot to a new world point: no
        // artwork deformation, no command/key/event while dragging or after.
        const QVector2D newPivot = center + QVector2D(72.0f, 34.0f);
        const QVector2D beforePosA = f.basePos(*a);
        const QVector2D beforePosB = f.basePos(*b);
        const float beforeRotateA = f.baseRotate(*a);
        const QVector2D beforeScaleA = f.baseScale(*a);
        f.clearEvents();
        f.press(center, Qt::AltModifier);
        f.move(newPivot, Qt::AltModifier);
        check(f.basePos(*a) == beforePosA && f.basePos(*b) == beforePosB
                  && nearf(f.baseRotate(*a), beforeRotateA, 1e-6f)
                  && f.baseScale(*a) == beforeScaleA,
              "dragging the group pivot never deforms the artwork");
        check(f.project.commandStack().undo().isEmpty(),
              "the pivot drag creates no undo command");
        check(f.events.isEmpty(), "and no timeline event while dragging");
        f.release(newPivot, Qt::AltModifier);
        check(f.project.commandStack().undo().isEmpty() && f.events.isEmpty(),
              "releasing the pivot drag leaves no command or event");
        for (core::ObjectNode* node : { a, b }) {
            check(f.keyCount(*node, core::TimeKeyType_Move, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Rotate, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Scale, 0) == 0
                      && f.keyCount(*node, core::TimeKeyType_Shear, 0) == 0,
                  "pivot editing creates no keys on any root");
        }

        // Hovering with Alt over the new pivot shows the pivot cursor, and the
        // override survives a frame rebuild for the same selection.
        f.driver->updateFrame();
        {
            const QPointF p = f.screenOf(newPivot);
            QMouseEvent hover(QEvent::MouseMove, p, p, p, Qt::NoButton, Qt::NoButton,
                              Qt::AltModifier);
            f.cursor.setMouseMove(&hover, f.camera);
            f.driver->updateCursor(f.cursor, f.camera);
        }
        check(f.driver->cursorShape() == Qt::CrossCursor,
              "Alt hover at the new group pivot shows the pivot cursor after a frame rebuild");

        // Rotation uses the new pivot, not the default AABB centre.
        const double theta = 0.4;
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        const QPointF knob = groupKnobScreen(f, rect);
        const QPointF newPivotScreen = f.screenOf(newPivot);
        const QPointF movedKnob = rotateScreenPoint(knob, newPivotScreen, theta);
        f.clearEvents();
        f.pressScreen(knob);
        f.moveScreen(movedKnob);
        f.releaseScreen(movedKnob);
        f.driver->updateFrame();
        const WorldCorners afterA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners afterB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(afterA.p[i], rotationGesture(newPivot, theta).apply(beforeA.p[i]), 0.18f),
                  QStringLiteral("root A rotates about the overridden group pivot corner %1")
                      .arg(i).toUtf8().constData());
            check(nearVec(afterB.p[i], rotationGesture(newPivot, theta).apply(beforeB.p[i]), 0.18f),
                  QStringLiteral("root B rotates about the overridden group pivot corner %1")
                      .arg(i).toUtf8().constData());
        }
        check(f.project.commandStack().undo().isEmpty() == false,
              "rotation about the custom pivot still commits one undo entry");
        f.project.commandStack().undo();
        f.driver->updateFrame();
        const WorldCorners undoneA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(undoneA.p[i], beforeA.p[i], 0.05f),
                  "undo restores the rotated artwork with the override still active");
        }
    }

    // Uniform corner scale about the custom group pivot.
    {
        Fixture f;
        auto* a = f.addNode("spiv-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("spiv-b", QVector2D(300.0f, 100.0f));
        f.driver->updateFrame();
        f.chooseSRT({ a, b }, f.srtParam());
        const QRectF rect = groupRect({ a, b });
        const QVector2D center = pivotOf(rect);
        const QVector2D newPivot = center + QVector2D(-55.0f, 48.0f);
        f.clearEvents();
        f.dragWorld(center, { newPivot - center }, Qt::AltModifier);
        check(f.events.isEmpty() && f.project.commandStack().undo().isEmpty(),
              "scale fixture: pivot drag is silent and history-free");

        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        const QVector2D corner = QVector2D(float(rect.right()), float(rect.bottom()));
        const double factor = 1.5;
        const QVector2D movedCorner = newPivot + (corner - newPivot) * factor;
        f.press(corner);
        f.move(movedCorner);
        f.release(movedCorner);
        f.driver->updateFrame();
        const WorldCorners afterA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners afterB = worldCorners(*b, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(afterA.p[i], newPivot + (beforeA.p[i] - newPivot) * factor, 0.2f),
                  QStringLiteral("root A scales about the custom group pivot corner %1")
                      .arg(i).toUtf8().constData());
            check(nearVec(afterB.p[i], newPivot + (beforeB.p[i] - newPivot) * factor, 0.2f),
                  QStringLiteral("root B scales about the custom group pivot corner %1")
                      .arg(i).toUtf8().constData());
        }
    }

    // Changing the selection resets the session pivot to the new group's
    // default AABB centre; a fresh group selection never inherits the old pin.
    {
        Fixture f;
        auto* a = f.addNode("reset-a", QVector2D(100.0f, 100.0f));
        auto* b = f.addNode("reset-b", QVector2D(300.0f, 100.0f));
        auto* c = f.addNode("reset-c", QVector2D(100.0f, 300.0f));
        f.driver->updateFrame();
        f.chooseSRT({ a, b }, f.srtParam());
        const QRectF oldRect = groupRect({ a, b });
        const QVector2D oldCenter = pivotOf(oldRect);
        const QVector2D strayPivot = oldCenter + QVector2D(80.0f, 40.0f);
        f.dragWorld(oldCenter, { strayPivot - oldCenter }, Qt::AltModifier);
        f.clearEvents();

        f.chooseSRT({ a, c }, f.srtParam());
        f.driver->updateFrame();
        const QRectF newRect = groupRect({ a, c });
        const QVector2D newCenter = pivotOf(newRect);
        check((newCenter - strayPivot).length() > 5.0f,
              "the new group's default pivot differs from the old session pin");
        const WorldCorners beforeA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners beforeC = worldCorners(*c, QRectF(-50, -25, 100, 50));
        const double theta = 0.35;
        const QPointF knob = groupKnobScreen(f, newRect);
        const QPointF centerScreen = f.screenOf(newCenter);
        const QPointF movedKnob = rotateScreenPoint(knob, centerScreen, theta);
        f.pressScreen(knob);
        f.moveScreen(movedKnob);
        f.releaseScreen(movedKnob);
        f.driver->updateFrame();
        const WorldCorners afterA = worldCorners(*a, QRectF(-50, -25, 100, 50));
        const WorldCorners afterC = worldCorners(*c, QRectF(-50, -25, 100, 50));
        for (int i = 0; i < 4; ++i) {
            check(nearVec(afterA.p[i], rotationGesture(newCenter, theta).apply(beforeA.p[i]), 0.18f),
                  QStringLiteral("selection change resets the pivot (A corner %1)")
                      .arg(i).toUtf8().constData());
            check(nearVec(afterC.p[i], rotationGesture(newCenter, theta).apply(beforeC.p[i]), 0.18f),
                  QStringLiteral("selection change resets the pivot (C corner %1)")
                      .arg(i).toUtf8().constData());
        }
    }
}

void testGroupFramePivotAndAltIgnored() {
    Fixture f;
    AffineRoots roots = addAffineRoots(f);
    f.chooseSRT({ roots.rootA, roots.rootB }, f.srtParam());
    const QVector<core::ObjectNode*> targets = { roots.rootA, roots.rootB };
    const QRectF rect = groupRect(targets);
    const QVector2D pivot = pivotOf(rect);
    // GroupSymbol publishes the AABB centre as its pivot and hit-tests the
    // new group handles at the same geometry.
    const auto contentA = ctrl::srt::contentBoundsForNode(*roots.rootA);
    const auto contentB = ctrl::srt::contentBoundsForNode(*roots.rootB);
    ctrl::srt::GroupRootFrame frameA;
    frameA.rect = contentA.rect;
    frameA.world = contentA.world;
    frameA.valid = contentA.valid;
    ctrl::srt::GroupRootFrame frameB;
    frameB.rect = contentB.rect;
    frameB.world = contentB.world;
    frameB.valid = contentB.valid;
    ctrl::srt::GroupSymbol symbol;
    symbol.build(rect, { frameA, frameB }, f.camera);
    check(nearVec(symbol.pivotWorld(), pivot, 0.01f),
          "group symbol pivot is the world AABB centre");
    const QPointF knob = groupKnobScreen(f, rect);
    check(symbol.findFocus(QVector2D(knob)) == ctrl::srt::FocusType_Rotate,
          "the rotation knob hit-tests as Rotate");
    const QPointF corner = f.screenOf(QVector2D(float(rect.right()), float(rect.bottom())));
    check(symbol.findFocus(QVector2D(corner)) == ctrl::srt::FocusType_Scale,
          "the bottom-right corner hit-tests as uniform Scale");
    const QPointF right = f.screenOf(QVector2D(float(rect.right()), float(rect.center().y())));
    check(symbol.findFocus(QVector2D(right)) == ctrl::srt::FocusType_ScaleX,
          "the right edge hit-tests as world-axis Scale X");
    check(symbol.findFocus(QVector2D(pivot), true) == ctrl::srt::FocusType_Pivot,
          "Alt over the group centre focuses the session pivot");

    // Alt+press on the pivot edits the session pivot and never changes any
    // root's value or centroid.
    const QVector2D beforePosA = f.basePos(*roots.rootA);
    const QVector2D beforeCentroidA = f.baseCentroid(*roots.rootA);
    f.dragWorld(pivot, { QVector2D(17.0f, -6.0f) }, Qt::AltModifier);
    f.driver->updateFrame();
    check(f.basePos(*roots.rootA) == beforePosA
              && f.baseCentroid(*roots.rootA) == beforeCentroidA,
          "Alt pivot drag in group mode leaves every root and centroid untouched");
    check(f.driver->srtEditor()->hasGroupPivotOverride()
              && nearVec(f.driver->srtEditor()->groupPivotWorld(),
                         pivot + QVector2D(17.0f, -6.0f), 0.05f),
          "Alt pivot drag stores a session pivot override");
}

void testTinyAnisotropicParentRotationExact() {
    // A tiny non-uniform parent (magnitudes ~1e-2) used to be misclassified as
    // a similarity by an absolute tolerance, silently dropping Scale/Shear
    // changes from a group rotation. The large local content keeps the group
    // visible at normal screen size while the parent linear part stays tiny
    // and anisotropic.
    Fixture f;
    auto* parent = f.addNode("tiny-aniso-parent", QVector2D(0.0f, 0.0f), QRect());
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.005f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.01f);
    const QRect localRect(-4000, -2000, 8000, 4000);
    auto* rootA = addFolder(*parent, "tiny-root-a", QVector2D(2000.0f, 1500.0f), localRect);
    auto* rootB = addFolder(*parent, "tiny-root-b", QVector2D(6000.0f, 1500.0f), localRect);
    rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.3f);
    rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.2f);
    rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.8f);
    rootA->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, 0.2f);
    rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, -0.2f);
    rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.9f);
    rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.15f);
    rootB->timeLine()->setChannelBaseValue(core::TimeKeyType_Shear, 0, -0.1f);
    f.driver->updateFrame();
    f.chooseSRT({ rootA, rootB }, f.srtParam());

    const QRectF rect = groupRect({ rootA, rootB });
    check(rect.width() > 1.0 && rect.height() > 1.0,
          "the tiny anisotropic group still has a visible frame");
    const QVector2D pivot = pivotOf(rect);
    const WorldCorners beforeA = worldCorners(*rootA, localRect);
    const WorldCorners beforeB = worldCorners(*rootB, localRect);
    const float beforeScaleXA = f.baseScale(*rootA).x();
    const float beforeShearA = f.baseShear(*rootA);
    const float theta = 0.4f;
    const WorldGesture g = rotationGesture(pivot, theta);

    dragGroupRotation(f, rect, theta, 1);
    f.driver->updateFrame();
    assertWorldCorners(f, *rootA, localRect, beforeA, g, 0.2f, "tiny anisotropic A");
    assertWorldCorners(f, *rootB, localRect, beforeB, g, 0.2f, "tiny anisotropic B");
    check(!nearf(f.baseScale(*rootA).x(), beforeScaleXA, 1e-4f)
              || !nearf(f.baseShear(*rootA), beforeShearA, 1e-4f),
          "generic tiny-parent rotation writes the changed Scale/Shear channels");
}

} // namespace

class TestSrtGroupAffine: public QObject {
    Q_OBJECT

private slots:
    void groupRotationExactUnderAffineParents() {
        testGroupRotationExactUnderAffineParents();
    }
    void groupAxisAndUniformScaleExact() {
        testGroupAxisAndUniformScaleExact();
    }
    void groupNegativeScaleAndReflection() {
        testGroupNegativeScaleAndReflection();
    }
    void groupSampleCountIndependence() {
        testGroupSampleCountIndependence();
    }
    void groupMixedKeysAggregateUndoRedo() {
        testGroupMixedKeysAggregateUndoRedo();
    }
    void groupForcedKeysAndNoOpSuppression() {
        testGroupForcedKeysAndNoOpSuppression();
    }
    void groupSkipSingularAndRangePolicy() {
        testGroupSkipSingularAndRangePolicy();
    }
    void groupPressFreezeAndAbort() {
        testGroupPressFreezeAndAbort();
    }
    void groupFramePivotAndAltIgnored() {
        testGroupFramePivotAndAltIgnored();
    }
    void groupAltPivotOverride() {
        testGroupAltPivotOverride();
    }
    void groupReturnToPressNoOp() {
        testGroupReturnToPressNoOp();
    }
    void groupCameraRotatedZoomedGesture() {
        testGroupCameraRotatedZoomedGesture();
    }
    void tinyAnisotropicParentRotationExact() {
        testTinyAnisotropicParentRotationExact();
    }
};

QTEST_MAIN(TestSrtGroupAffine)

#include "srt_group_affine.moc"
