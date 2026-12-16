// Transform multiselection, translation-first slice.
//
// Covers selection-root routing/dedupe, group translation exactness under
// affine parents, the move-only group gizmo/union bounds, channel-aware Move
// position writes (no centroid clobber/creation, linked/split aware), one
// gesture = one macro + one aggregate command + one event per sample with
// mixed static/existing/new key states, undo/redo, no-op suppression,
// mid-gesture non-modifiable abort, frame pinning, tree-restructure safety,
// same-selection re-entrancy, and the skip/refuse policies for hidden, bound,
// singular and out-of-range roots.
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
#include <cmath>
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
#include "core/MoveKey.h"
#include "core/ObjectTreeEvent.h"
#include "core/Project.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/CmndName.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/SRTEditor.h"
#include "ctrl/SRTParam.h"
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_ContentBounds.h"
#include "ctrl/srt/srt_GroupSymbol.h"
#include "ctrl/srt/srt_TargetRoots.h"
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
    core::FolderNode* a = nullptr;
    core::FolderNode* b = nullptr;
    core::FolderNode* c = nullptr;
    core::FolderNode* group = nullptr;
    core::FolderNode* groupChild = nullptr;
    TestLogger logger;
    ctrl::DriverResources resources;
    NullStyle style;
    std::unique_ptr<ctrl::Driver> driver;
    core::CameraInfo camera;
    core::AbstractCursor cursor;
    QVector<core::ObjectNode*> reannounceSelection;
    bool reannounceOnPush = false;
    QVector<QPair<int, QVector<core::ObjectNode*>>> events;

    explicit Fixture(int aFrame = 10):
        project(QStringLiteral("srt_multiselect.anie"), animator, nullptr) {
        animator.setFrame(aFrame);
        camera.reset(QSize(800, 600), 1.0, QSize(800, 600), QPoint(0, 0));
        top = new core::FolderNode(QStringLiteral("top"));
        project.objectTree().grabTopNode(top);
        a = addFolder(*top, "a", QVector2D(100.0f, 100.0f));
        b = addFolder(*top, "b", QVector2D(300.0f, 100.0f));
        c = addFolder(*top, "c", QVector2D(300.0f, 300.0f));
        group = addFolder(*top, "group", QVector2D(50.0f, 300.0f), QRect());
        groupChild = addFolder(*group, "child", QVector2D(10.0f, 0.0f), QRect(-10, -10, 20, 20));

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
            if (reannounceOnPush && driver
                && aEvent.type() == core::TimeLineEvent::Type_PushKey) {
                core::ObjectNode* represent = reannounceSelection.size() == 1
                    ? reannounceSelection.first() : nullptr;
                driver->setSelection(represent, reannounceSelection);
            }
        });
        driver->updateFrame();
    }

    void clearEvents() { events.clear(); }

    core::FolderNode* addNode(
        const char* aName, const QVector2D& aPos, const QRect& aRect = QRect(-50, -25, 100, 50)
    ) {
        return addFolder(*top, aName, aPos, aRect);
    }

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

    QVector2D posAt(const core::ObjectNode& aNode, int aFrame) const {
        const core::TimeLine& line = *aNode.timeLine();
        const core::ChannelKey* x = line.channelKey(core::TimeKeyType_Move, 0, aFrame);
        const core::ChannelKey* y = line.channelKey(core::TimeKeyType_Move, 1, aFrame);
        return QVector2D(x ? x->value() : 0.0f, y ? y->value() : 0.0f);
    }

    int keyCount(const core::ObjectNode& aNode, int aComponent) const {
        const core::ChannelTrack* track = aNode.timeLine()->channelTrack(
            core::TimeKeyType_Move, aComponent
        );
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
            state.timeWeight = 0.375f;
            state.leftId = key->id();
            key->setProportionalState(state);
        }
        project.commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
        project.commandStack().push(
            aNode.timeLine()->createChannelPusher(aType, aComponent, aFrame, key)
        );
        return key;
    }

    void pushPositionPair(
        core::ObjectNode& aNode, int aFrame, const QVector2D& aPos,
        const util::Easing::Param& aEasing = util::Easing::defaultParam(),
        bool aLinked = true, bool aProportional = false
    ) {
        pushKey(aNode, core::TimeKeyType_Move, 0, aFrame, aPos.x(), aEasing, aLinked, aProportional);
        pushKey(aNode, core::TimeKeyType_Move, 1, aFrame, aPos.y(), aEasing, aLinked, aProportional);
    }

    void clearStack() { project.commandStack().clear(); }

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

    void dragScreen(const QPointF& aFrom, const QVector<QPointF>& aDeltas) {
        QPointF at = aFrom;
        QMouseEvent pressEvent(
            QEvent::MouseButtonPress, at, at, at, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier
        );
        cursor.setMousePress(&pressEvent, camera);
        driver->updateCursor(cursor, camera);
        for (const QPointF& delta : aDeltas) {
            at += delta;
            QMouseEvent moveEvent(
                QEvent::MouseMove, at, at, at, Qt::NoButton, Qt::LeftButton, Qt::NoModifier
            );
            cursor.setMouseMove(&moveEvent, camera);
            driver->updateCursor(cursor, camera);
        }
        QMouseEvent releaseEvent(
            QEvent::MouseButtonRelease, at, at, at, Qt::LeftButton, Qt::NoButton, Qt::NoModifier
        );
        cursor.setMouseRelease(&releaseEvent, camera);
        driver->updateCursor(cursor, camera);
    }

    ctrl::SRTParam srtParam(int aMode = 0) {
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
    }
};

bool nearVec(const QVector2D& aLhs, const QVector2D& aRhs, float aTolerance = 0.01f) {
    return (aLhs - aRhs).length() <= aTolerance;
}

void dragRotationHandle(Fixture& aFixture, const QVector2D& aCenterWorld, float aDegrees) {
    const QPointF center = aFixture.screenOf(aCenterWorld);
    const QPointF topMid = aFixture.screenOf(aCenterWorld + QVector2D(0.0f, -25.0f));
    QVector2D outward(topMid - center);
    const QPointF handle = topMid + (outward.length() > 0.001f
        ? outward.normalized().toPointF() * 18.0f : QPointF(0.0, -18.0));
    QMouseEvent press(QEvent::MouseButtonPress, handle, handle, handle,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    aFixture.cursor.setMousePress(&press, aFixture.camera);
    aFixture.driver->updateCursor(aFixture.cursor, aFixture.camera);
    const float radians = aDegrees * 3.14159265f / 180.0f;
    const QPointF offset = handle - center;
    const QPointF moved = center + QPointF(
        offset.x() * std::cos(radians) - offset.y() * std::sin(radians),
        offset.x() * std::sin(radians) + offset.y() * std::cos(radians)
    );
    QMouseEvent move(QEvent::MouseMove, moved, moved, moved, Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    aFixture.cursor.setMouseMove(&move, aFixture.camera);
    aFixture.driver->updateCursor(aFixture.cursor, aFixture.camera);
    QMouseEvent release(QEvent::MouseButtonRelease, moved, moved, moved, Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    aFixture.cursor.setMouseRelease(&release, aFixture.camera);
    aFixture.driver->updateCursor(aFixture.cursor, aFixture.camera);
}

QVector2D parentLinearInverseTimes(const core::ObjectNode& aNode, const QVector2D& aDelta) {
    const QMatrix4x4 parent = aNode.timeLine()->current().srt().parentMatrix();
    const double a = parent(0, 0);
    const double b = parent(0, 1);
    const double c = parent(1, 0);
    const double d = parent(1, 1);
    const double det = a * d - b * c;
    const double dx = aDelta.x();
    const double dy = aDelta.y();
    return QVector2D(
        float((d * dx - b * dy) / det),
        float((-c * dx + a * dy) / det)
    );
}

void testTargetRootsAndRouting() {
    Fixture f;

    // srt::targetRoots: outer ancestor dedupe, duplicates collapse, input order
    // preserved, null/nodeless ignored.
    QVector<core::ObjectNode*> roots = ctrl::srt::targetRoots(
        nullptr, QVector<core::ObjectNode*>() << f.groupChild << f.b << f.group << f.a << f.b
    );
    check(roots == (QVector<core::ObjectNode*>() << f.b << f.group << f.a),
          "targetRoots drops a selected node covered by a selected ancestor, keeps input order");

    roots = ctrl::srt::targetRoots(
        nullptr, QVector<core::ObjectNode*>() << nullptr << f.a << f.group << f.groupChild
    );
    check(roots == (QVector<core::ObjectNode*>() << f.a << f.group),
          "group + its descendant resolves to the group once; nulls are ignored");

    // Driver routes the full selection, and setTool keeps it.
    f.driver->setTool(ctrl::ToolType_SRT);
    f.driver->setSelection(nullptr, QVector<core::ObjectNode*>() << f.a << f.b);
    check(f.driver->srtEditor()->targetNodes()
              == (QVector<core::ObjectNode*>() << f.a << f.b),
          "Driver::setSelection gives SRT both selected roots in order");
    f.driver->setTool(ctrl::ToolType_Cursor);
    f.driver->setTool(ctrl::ToolType_SRT);
    check(f.driver->srtEditor()->targetNodes()
              == (QVector<core::ObjectNode*>() << f.a << f.b),
          "switching away and back keeps the multi-selection");
    f.driver->setSelection(nullptr, QVector<core::ObjectNode*>() << f.group << f.groupChild);
    check(f.driver->srtEditor()->targetNodes() == (QVector<core::ObjectNode*>() << f.group),
          "folder + child selection edits only the folder root");
    f.driver->setSelection(f.groupChild, QVector<core::ObjectNode*>() << f.groupChild);
    check(f.driver->srtEditor()->targetNodes() == (QVector<core::ObjectNode*>() << f.groupChild),
          "a single selected node inside a folder is the target");

    // Empty selection: normal no-target; no warning. Non-empty all-invalid: refused.
    ctrl::SRTEditor editor(f.project, f.logger);
    check(editor.setSelection(nullptr, QVector<core::ObjectNode*>()),
          "an empty selection clears the target without a rejection");
    check(editor.targetNodes().isEmpty(), "and leaves no target roots");
    check(editor.setSelection(nullptr, QVector<core::ObjectNode*>() << nullptr) == false,
          "a non-empty selection with no editable node is refused");
    check(!f.logger.logs.isEmpty(), "the refusal logs one warning");
}

void testGroupTranslationStaticAndUndo() {
    Fixture f;
    f.chooseSRT({ f.a, f.b }, f.srtParam());
    check(f.driver->srtEditor()->targetNodes() == (QVector<core::ObjectNode*>() << f.a << f.b),
          "group targets are both roots");

    const QVector2D beforeA = f.basePos(*f.a);
    const QVector2D beforeB = f.basePos(*f.b);
    const QVector2D center(200.0f, 100.0f);
    const QVector2D delta(40.0f, -15.0f);
    f.clearEvents();
    f.dragWorld(center, { delta });
    check(nearVec(f.basePos(*f.a), beforeA + delta),
          QStringLiteral("root A moved by the world delta (got %1,%2)")
              .arg(f.basePos(*f.a).x()).arg(f.basePos(*f.a).y()).toUtf8().constData());
    check(nearVec(f.basePos(*f.b), beforeB + delta), "root B moved by the same world delta");
    check(f.baseCentroid(*f.a) == QVector2D() && f.baseCentroid(*f.b) == QVector2D(),
          "group translation leaves both centroids untouched");
    check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.b, 0) == 0,
          "static group translation creates no keys");
    check(f.events.size() == 1 && f.events.first().first == int(core::TimeLineEvent::Type_ChangeKeyValue),
          "one event for the one changing sample, Type_ChangeKeyValue (no key created)");
    check(f.events.first().second.size() == 2
              && f.events.first().second.contains(f.a)
              && f.events.first().second.contains(f.b),
          "the event carries both affected roots");

    f.project.commandStack().undo();
    check(nearVec(f.basePos(*f.a), beforeA) && nearVec(f.basePos(*f.b), beforeB),
          "ONE undo restores both roots");
    f.project.commandStack().redo();
    check(nearVec(f.basePos(*f.a), beforeA + delta) && nearVec(f.basePos(*f.b), beforeB + delta),
          "redo reapplies both roots");
}

void testGroupDifferentParentsSameWorldDelta() {
    Fixture f;
    auto* grand = f.addNode("g-grand", QVector2D(20.0f, 30.0f), QRect());
    grand->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.5f);
    auto* parent = addFolder(*grand, "g-parent", QVector2D(15.0f, -5.0f), QRect());
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.7f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 2.0f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.5f);
    auto* affine = addFolder(*parent, "g-affine", QVector2D(40.0f, 20.0f));
    auto* plain = f.addNode("g-plain", QVector2D(500.0f, 100.0f));
    f.driver->updateFrame();
    f.chooseSRT({ affine, plain }, f.srtParam());
    f.driver->updateFrame();

    const QVector2D beforeAffine = f.basePos(*affine);
    const QVector2D beforePlain = f.basePos(*plain);
    const QVector2D beforeAffineWorld = affine->timeLine()->current().srt().worldCSRTMatrix()
        .map(QVector3D(10.0f, -5.0f, 0.0f)).toVector2D();
    const QVector2D beforePlainWorld = plain->timeLine()->current().srt().worldCSRTMatrix()
        .map(QVector3D(10.0f, -5.0f, 0.0f)).toVector2D();
    const ctrl::srt::WorldBounds bounds = ctrl::srt::groupContentBounds({ affine, plain });
    check(bounds.valid, "bounds valid for two different-parent roots");
    const QVector2D center(bounds.rect.center().x(), bounds.rect.center().y());
    const QVector2D delta(28.0f, -14.0f);
    f.dragWorld(center, { delta });

    const QVector2D expectedAffine = parentLinearInverseTimes(*affine, delta);
    check(nearVec(f.basePos(*affine), beforeAffine + expectedAffine, 0.02f),
          "root under affine parent moved by its own local delta");
    check(nearVec(f.basePos(*plain), beforePlain + delta, 0.02f),
          "root under identity parent moved by the world delta");
    check((expectedAffine - delta).length() > 1.0f,
          "the two roots received different local deltas");
    f.driver->updateFrame();
    const QVector2D afterAffineWorld = affine->timeLine()->current().srt().worldCSRTMatrix()
        .map(QVector3D(10.0f, -5.0f, 0.0f)).toVector2D();
    const QVector2D afterPlainWorld = plain->timeLine()->current().srt().worldCSRTMatrix()
        .map(QVector3D(10.0f, -5.0f, 0.0f)).toVector2D();
    check(nearVec(afterAffineWorld - beforeAffineWorld, delta, 0.03f),
          QStringLiteral("affine-root content point moved by the shared world delta (got %1,%2)")
              .arg((afterAffineWorld - beforeAffineWorld).x())
              .arg((afterAffineWorld - beforeAffineWorld).y()).toUtf8().constData());
    check(nearVec(afterPlainWorld - beforePlainWorld, delta, 0.03f),
          QStringLiteral("plain-root content point moved by the same world delta (got %1,%2)")
              .arg((afterPlainWorld - beforePlainWorld).x())
              .arg((afterPlainWorld - beforePlainWorld).y()).toUtf8().constData());
}

void testFailedInitializeClearsState() {
    Fixture f;
    auto* singularParent = f.addNode("init-parent", QVector2D(0.0f, 0.0f), QRect());
    singularParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0f);
    auto* child = addFolder(*singularParent, "init-child", QVector2D(30.0f, 40.0f));
    f.driver->updateFrame();
    f.logger.logs.clear();
    f.driver->setTool(ctrl::ToolType_SRT);
    f.driver->setSelection(child, { child });
    check(f.driver->srtEditor()->targetNodes().isEmpty(),
          "failed initializeKey clears the target roots and mode");
    check(!f.logger.logs.isEmpty(), "and logs the invalid posture");
    singularParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.0f);
    f.driver->updateFrame();
    f.driver->setSelection(child, { child });
    check(f.driver->srtEditor()->targetNodes() == (QVector<core::ObjectNode*>() << child),
          "a later valid selection rebuilds after the cleared failure");
}

void testGroupSymbolHandlesAndBounds() {
    Fixture f;
    theme::Colors::activate(true, theme::kDefaultAccent);
    ctrl::srt::GroupRootFrame frameA;
    frameA.rect = QRectF(-50, -25, 100, 50);
    frameA.world = QMatrix4x4();
    frameA.world.translate(100, 100);
    frameA.valid = true;
    frameA.skipped = false;
    ctrl::srt::GroupRootFrame frameB = frameA;
    frameB.world = QMatrix4x4();
    frameB.world.translate(300, 100);
    frameB.skipped = true;

    ctrl::srt::GroupSymbol symbol;
    const QRectF worldRect(50.0, 75.0, 300.0, 50.0);
    symbol.build(worldRect, { frameA, frameB }, f.camera);
    const QPointF center = f.screenOf(QVector2D(200.0f, 100.0f));
    const QPointF corner = f.screenOf(QVector2D(50.0f, 75.0f));
    const QPointF topMid = f.screenOf(QVector2D(200.0f, 75.0f));
    const QPointF rightMid = f.screenOf(QVector2D(350.0f, 100.0f));
    const QPointF knob = topMid + QPointF(0.0, -18.0);
    check(symbol.findFocus(QVector2D(center)) == ctrl::srt::FocusType_Trans,
          "group center is Move");
    check(symbol.findFocus(QVector2D(f.screenOf(QVector2D(210.0f, 105.0f))))
              == ctrl::srt::FocusType_Trans,
          "group interior is Move");
    check(symbol.findFocus(QVector2D(corner)) == ctrl::srt::FocusType_Scale,
          "group corner is uniform Scale");
    check(symbol.findFocus(QVector2D(rightMid)) == ctrl::srt::FocusType_ScaleX,
          "group right edge is world-axis Scale X");
    check(symbol.findFocus(QVector2D(topMid)) == ctrl::srt::FocusType_ScaleY,
          "group top edge is world-axis Scale Y");
    check(symbol.findFocus(QVector2D(knob)) == ctrl::srt::FocusType_Rotate,
          "group top knob is Rotate");
    check(symbol.findFocus(QVector2D(center), true) == ctrl::srt::FocusType_Pivot,
          "Alt over the group centre exposes the pivot handle");
    check(symbol.findFocus(QVector2D(corner), true) == ctrl::srt::FocusType_Scale,
          "Alt over a group corner still scales, never pivots");
    check(symbol.findFocus(QVector2D(corner + QPointF(-50.0, -50.0)))
              == ctrl::srt::FocusType_TERM,
          "outside the group union is no focus");
    symbol.findFocus(QVector2D(corner));
    check(symbol.cursorShape(ctrl::srt::FocusType_Scale) == Qt::SizeFDiagCursor,
          "top-left group corner uses the diagonal resize cursor");
    symbol.findFocus(QVector2D(rightMid));
    check(symbol.cursorShape(ctrl::srt::FocusType_ScaleX) == Qt::SizeHorCursor,
          "right group edge uses the horizontal resize cursor");
    symbol.findFocus(QVector2D(topMid));
    check(symbol.cursorShape(ctrl::srt::FocusType_ScaleY) == Qt::SizeVerCursor,
          "top group edge uses the vertical resize cursor");
    check(symbol.cursorShape(ctrl::srt::FocusType_Trans) == Qt::SizeAllCursor
              && symbol.cursorShape(ctrl::srt::FocusType_Rotate) == Qt::CrossCursor
              && symbol.cursorShape(ctrl::srt::FocusType_Pivot) == Qt::CrossCursor,
          "group move/rotate/pivot cursors follow the single-target grammar");

    QImage image(800, 600, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(32, 32, 32));
    core::RenderInfo info;
    info.camera = f.camera;
    {
        QPainter painter(&image);
        symbol.draw(info, painter, ctrl::srt::FocusType_TERM, false);
    }
    int inked = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixel(x, y) != image.pixel(0, 0)) {
                ++inked;
            }
        }
    }
    check(inked > 200, "the group symbol paints a non-empty frame and roots");

    QImage writableImage;
    {
        ctrl::srt::GroupRootFrame frameB2 = frameB;
        frameB2.skipped = false;
        ctrl::srt::GroupSymbol writable;
        writable.build(worldRect, { frameA, frameB2 }, f.camera);
        writableImage = QImage(800, 600, QImage::Format_ARGB32_Premultiplied);
        writableImage.fill(QColor(32, 32, 32));
        QPainter painter(&writableImage);
        writable.draw(info, painter, ctrl::srt::FocusType_TERM, false);
    }
    check(writableImage != image,
          "a skipped root is drawn with a distinct gray/dashed outline");

    // A session pivot override moves the pivot handle and changes the drawn
    // gizmo feedback (accent ring/pivot location) without moving the box.
    const QVector2D customPivot(120.0f, 40.0f);
    ctrl::srt::GroupSymbol customSymbol;
    customSymbol.build(worldRect, { frameA, frameB }, f.camera, &customPivot);
    check(customSymbol.pivotOverridden()
              && nearVec(customSymbol.pivotWorld(), customPivot, 0.01f),
          "the group symbol publishes the overridden pivot world point");
    check(customSymbol.findFocus(QVector2D(f.screenOf(customPivot)), true)
              == ctrl::srt::FocusType_Pivot,
          "Alt hits the overridden pivot even outside the group box");
    check(customSymbol.findFocus(QVector2D(center), true)
              == ctrl::srt::FocusType_Trans,
          "the default centre is Move again with Alt once the pivot moved away");
    QImage customImage(800, 600, QImage::Format_ARGB32_Premultiplied);
    customImage.fill(QColor(32, 32, 32));
    {
        QPainter painter(&customImage);
        customSymbol.draw(info, painter, ctrl::srt::FocusType_TERM, false);
    }
    check(customImage != writableImage,
          "the overridden pivot is visibly redrawn with active feedback");

    // Group bounds: world-aligned union of content bounds; hidden selected root
    // still contributes; rotated root contributes its world AABB.
    f.a->setVisibility(false);
    f.a->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 1.57079632679f);
    f.driver->updateFrame();
    const ctrl::srt::WorldBounds bounds = ctrl::srt::groupContentBounds({ f.a, f.b });
    check(bounds.valid, "group bounds are valid for two roots");
    // a rect (-50,-25,100,50) rotated 90 around pos(100,100) -> x75..125 y50..150;
    // b rect at (300,100) -> x250..350 y75..125; union -> x75..350 y50..150.
    check(std::abs(bounds.rect.left() - 75.0) < 0.01
              && std::abs(bounds.rect.right() - 350.0) < 0.01
              && std::abs(bounds.rect.top() - 50.0) < 0.01
              && std::abs(bounds.rect.bottom() - 150.0) < 0.01,
          QStringLiteral("group AABB is the world union (got %1,%2 %3x%4)")
              .arg(bounds.rect.x()).arg(bounds.rect.y())
              .arg(bounds.rect.width()).arg(bounds.rect.height()).toUtf8().constData());
}

void testSingleAffineTranslationExact() {
    Fixture f;
    // Grandparent rotated, parent non-uniformly scaled + rotated -> inherited shear.
    auto* grand = f.addNode("grand", QVector2D(20.0f, 30.0f));
    grand->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.5f);
    auto* parent = addFolder(*grand, "parent", QVector2D(15.0f, -5.0f), QRect());
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.7f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 2.0f);
    parent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.5f);
    auto* child = addFolder(*parent, "child", QVector2D(40.0f, 20.0f));
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 2, 15.0f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 3, -9.0f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.4f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.25f);
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.75f);
    f.driver->updateFrame();

    f.chooseSRT({ child }, ctrl::SRTParam());
    f.driver->updateFrame();
    const QVector2D beforePos = f.basePos(*child);
    const QVector2D beforeCentroid = f.baseCentroid(*child);
    const float beforeRotate = child->timeLine()->channelBaseValue(core::TimeKeyType_Rotate, 0);
    const QVector2D beforeScale(
        child->timeLine()->channelBaseValue(core::TimeKeyType_Scale, 0),
        child->timeLine()->channelBaseValue(core::TimeKeyType_Scale, 1)
    );
    const QVector2D worldChild = child->timeLine()->current().srt().worldCSRTMatrix()
        .map(QVector3D(12.0f, -7.0f, 0.0f)).toVector2D();
    const ctrl::srt::ContentBounds childBounds = ctrl::srt::contentBoundsForNode(*child);
    const QPointF childCenter = childBounds.rect.center();
    const QVector2D pressWorld = childBounds.world
        .map(QVector3D(float(childCenter.x()), float(childCenter.y()), 0.0f)).toVector2D();
    const QVector2D delta(35.0f, -22.0f);

    f.dragWorld(pressWorld, { QVector2D(8.0f, -5.0f), QVector2D(8.0f, -5.0f),
                              QVector2D(8.0f, -5.0f), QVector2D(11.0f, -7.0f) });
    const QVector2D expectedLocal = parentLinearInverseTimes(
        *child, delta
    );
    check(nearVec(f.basePos(*child), beforePos + expectedLocal, 0.02f),
          QStringLiteral("local pos moved by P_linear^-1 * D (got %1,%2 expected %3,%4)")
              .arg(f.basePos(*child).x()).arg(f.basePos(*child).y())
              .arg(beforePos.x() + expectedLocal.x())
              .arg(beforePos.y() + expectedLocal.y()).toUtf8().constData());
    check(f.baseCentroid(*child) == beforeCentroid, "centroid is unchanged");
    check(child->timeLine()->channelBaseValue(core::TimeKeyType_Rotate, 0) == beforeRotate,
          "rotation is unchanged");
    check(QVector2D(child->timeLine()->channelBaseValue(core::TimeKeyType_Scale, 0),
                    child->timeLine()->channelBaseValue(core::TimeKeyType_Scale, 1))
              == beforeScale,
          "scale is unchanged");
    check(f.keyCount(*child, 2) == 0 && f.keyCount(*child, 3) == 0,
          "no centroid keys were created by translation");

    f.driver->updateFrame();
    const QVector2D worldChildAfter = child->timeLine()->current().srt().worldCSRTMatrix()
        .map(QVector3D(12.0f, -7.0f, 0.0f)).toVector2D();
    check(nearVec(worldChildAfter - worldChild, delta, 0.03f),
          QStringLiteral("a content point moves by exactly the world delta (got %1,%2)")
              .arg((worldChildAfter - worldChild).x())
              .arg((worldChildAfter - worldChild).y()).toUtf8().constData());

    // Sample count independence: one sample and four reach the same state.
    f.project.commandStack().undo();
    f.dragWorld(pressWorld, { delta });
    check(nearVec(f.basePos(*child), beforePos + expectedLocal, 0.02f),
          "a one-sample drag reaches the same local position");
    f.project.commandStack().undo();
    check(nearVec(f.basePos(*child), beforePos), "one undo restores the single target");
}

void testWriterPreservesKeysAndSkipsCentroid() {
    Fixture f;
    f.chooseSRT({ f.a }, ctrl::SRTParam());
    f.driver->updateFrame();

    util::Easing::Param custom;
    custom.type = util::Easing::Type_Cubic;
    const core::KeyProportional proportionalState = [] {
        core::KeyProportional state;
        state.timeValid = true;
        state.timeWeight = 0.375f;
        state.leftId = 42;
        state.rightId = 77;
        state.valueValid[0] = true;
        state.valueWeight[0] = 0.25f;
        return state;
    }();
    core::ChannelKey* xKey = f.pushKey(*f.a, core::TimeKeyType_Move, 0, 10, 100.0f, custom, true, true);
    core::ChannelKey* yKey = f.pushKey(*f.a, core::TimeKeyType_Move, 1, 10, 100.0f, custom, true, true);
    xKey->setProportionalState(proportionalState);
    yKey->setProportionalState(proportionalState);
    const int xId = xKey->id();
    const int yId = yKey->id();
    // A centroid key at another frame must stay untouched; no centroid key at 10.
    core::ChannelKey* centroidFar = f.pushKey(
        *f.a, core::TimeKeyType_Move, 2, 20, 11.0f, custom, true, true
    );
    const int centroidId = centroidFar->id();
    f.a->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 2, 5.0f);
    f.a->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 3, 7.0f);
    f.clearStack();
    f.chooseSRT({ f.a }, ctrl::SRTParam());
    f.driver->updateFrame();

    const QPointF press = f.screenOf(f.basePos(*f.a));
    f.dragScreen(press, { QPointF(30.0, 0.0) });

    check(f.keyCount(*f.a, 0) == 1 && f.keyCount(*f.a, 1) == 1,
          "existing X/Y linked keyframe stays one key per channel");
    check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == xKey
              && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10) == yKey,
          "existing key objects are edited in place (pointer identity)");
    check(xKey->id() == xId && yKey->id() == yId,
          "stable key ids survive the edit");
    check(xKey->easing() == custom && yKey->easing() == custom,
          "easing survives the edit");
    check(xKey->linked() && yKey->linked(), "linked bits survive the edit");
    check(xKey->isProportional() && yKey->isProportional()
              && xKey->proportionalState()->timeWeight == 0.375f
              && xKey->proportionalState()->leftId == 42
              && xKey->proportionalState()->rightId == 77,
          "proportional state survives the edit");
    check(nearVec(f.posAt(*f.a, 10), QVector2D(130.0f, 100.0f)),
          "the existing key carries the translated position");
    check(f.keyCount(*f.a, 2) == 1
              && !f.a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 2, 10),
          "a pure translation creates no centroid key at the playhead");
    check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 2, 20) == centroidFar
              && centroidFar->id() == centroidId && centroidFar->value() == 11.0f,
          "the centroid curve and key identity elsewhere are untouched");
    check(f.baseCentroid(*f.a) == QVector2D(5.0f, 7.0f),
          "base centroid is untouched");

    f.project.commandStack().undo();
    check(f.posAt(*f.a, 10) == QVector2D(100.0f, 100.0f)
              && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == xKey
              && xKey->id() == xId,
          "one undo restores the existing key value in place");
    check(f.keyCount(*f.a, 2) == 1
              && !f.a->timeLine()->hasChannelKey(core::TimeKeyType_Move, 2, 10),
          "undo leaves the centroid channel unkeyed at 10");
    f.project.commandStack().redo();
    check(nearVec(f.posAt(*f.a, 10), QVector2D(130.0f, 100.0f)),
          "redo reapplies the existing key value");

    // Split frame: an X-only key at frame 30, no Y key. Translation creates only
    // Y (unlinked) and edits X in place; centroid stays alone.
    Fixture split;
    split.chooseSRT({ split.a }, ctrl::SRTParam());
    split.driver->updateFrame();
    core::ChannelKey* splitX = split.pushKey(
        *split.a, core::TimeKeyType_Move, 0, 10, 100.0f, custom, false, false
    );
    split.clearStack();
    split.chooseSRT({ split.a }, split.srtParam());
    split.driver->updateFrame();
    const QPointF splitPress = split.screenOf(split.basePos(*split.a));
    split.dragScreen(splitPress, { QPointF(25.0, 0.0) });
    check(split.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == splitX,
          "split frame: the existing X key keeps its identity");
    check(splitX->linked() == false, "split frame: existing unlinked bit is preserved");
    core::ChannelKey* createdY = split.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10);
    check(createdY != nullptr && createdY->linked() == false,
          "split frame: the missing Y key is created unlinked");
    check(split.keyCount(*split.a, 2) == 0,
          "split frame: no centroid key is created");
}

void testMixedKeyStatesAndAggregateEvents() {
    Fixture f;
    f.a->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 2, 9.0f);
    f.a->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 3, -3.0f);
    util::Easing::Param existingEasing;
    existingEasing.type = util::Easing::Type_Sine;
    f.pushPositionPair(*f.b, 10, QVector2D(300.0f, 100.0f), existingEasing, true, true);
    core::ChannelKey* bKeyX = f.b->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10);
    const int bId = bKeyX->id();
    f.pushPositionPair(*f.c, 5, QVector2D(300.0f, 300.0f));
    f.pushPositionPair(*f.c, 20, QVector2D(300.0f, 300.0f));
    // Centroid key on b far from 10; centroid base on c.
    f.pushKey(*f.b, core::TimeKeyType_Move, 2, 20, 2.0f);
    f.c->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 2, 4.0f);
    f.c->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 3, 6.0f);
    f.clearStack();
    f.chooseSRT({ f.a, f.b, f.c }, f.srtParam());
    f.driver->updateFrame();
    const QVector2D currentC = f.c->timeLine()->current().srt().pos();
    const QVector2D beforeA = f.basePos(*f.a);
    const QVector2D beforeB = f.basePos(*f.b);
    const QVector2D beforeBKey = f.posAt(*f.b, 10);
    f.clearEvents();

    const QVector2D center(233.0f, 166.0f);
    f.dragWorld(center, { QVector2D(10.0f, 0.0f), QVector2D(20.0f, 10.0f) });

    const QVector2D delta(30.0f, 10.0f);
    check(nearVec(f.basePos(*f.a), beforeA + delta),
          "static root writes its base value");
    check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.b, 0) == 1 && f.keyCount(*f.c, 0) == 3,
          "static base, existing key and new animated key keep their key counts");
    check(f.b->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == bKeyX
              && bKeyX->id() == bId && bKeyX->easing() == existingEasing,
          "existing animated root edits its key in place");
    check(nearVec(f.posAt(*f.b, 10), beforeBKey + delta),
          "existing key value is the full absolute displacement");
    check(nearVec(f.posAt(*f.c, 10), currentC + delta),
          "new animated key is seeded from the press value and carries the full delta");
    check(f.c->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10)->linked()
              && f.c->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10)->linked(),
          "a new key on a linked document frame is created linked");
    check(nearVec(f.posAt(*f.c, 5), QVector2D(300.0f, 300.0f))
              && nearVec(f.posAt(*f.c, 20), QVector2D(300.0f, 300.0f)),
          "the other keys on the animated root are unchanged");
    check(f.basePos(*f.b) == beforeB, "existing-key root base is untouched");
    check(f.keyCount(*f.a, 2) == 0 && f.keyCount(*f.b, 2) == 1 && f.keyCount(*f.c, 2) == 0,
          "no centroid key is created anywhere by pure translation");
    check(f.baseCentroid(*f.a) == QVector2D(9.0f, -3.0f)
              && f.baseCentroid(*f.c) == QVector2D(4.0f, 6.0f),
          "centroid bases are untouched");

    check(f.events.size() == 2,
          QStringLiteral("one event per changing sample, not per target (%1)").arg(f.events.size())
              .toUtf8().constData());
    check(f.events.at(0).first == int(core::TimeLineEvent::Type_PushKey),
          "first commit is Type_PushKey when any root created a key");
    check(f.events.at(1).first == int(core::TimeLineEvent::Type_ChangeKeyValue),
          "later samples are Type_ChangeKeyValue");
    check(f.events.at(0).second.size() == 3
              && f.events.at(0).second.contains(f.a)
              && f.events.at(0).second.contains(f.b)
              && f.events.at(0).second.contains(f.c),
          "the first event carries all three affected roots");

    // ONE undo for the whole gesture: base restored, existing key restored,
    // created keys removed only.
    f.project.commandStack().undo();
    check(nearVec(f.basePos(*f.a), beforeA), "one undo restores the static base");
    check(nearVec(f.posAt(*f.b, 10), beforeBKey)
              && f.b->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == bKeyX,
          "one undo restores the existing key value");
    check(f.keyCount(*f.c, 0) == 2 && f.keyCount(*f.c, 1) == 2
              && !f.c->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10),
          "one undo removes only the keys this gesture created");
    check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.b, 0) == 1,
          "undo does not duplicate or remove unrelated keys");

    f.project.commandStack().redo();
    check(nearVec(f.basePos(*f.a), beforeA + delta)
              && nearVec(f.posAt(*f.b, 10), beforeBKey + delta),
          "redo restores base and existing key values");
    check(nearVec(f.posAt(*f.c, 10), currentC + delta)
              && f.keyCount(*f.c, 0) == 3,
          "redo reinserts the created key with its moved value");
}

void testNoOpAndAbortAndFramePin() {
    // No-op press/release and unchanged drag create no command, key or event.
    {
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        f.chooseSRT({ f.a, f.b }, param);
        f.clearEvents();
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeB = f.basePos(*f.b);
        f.press(QVector2D(200.0f, 100.0f));
        f.release(QVector2D(200.0f, 100.0f));
        check(f.project.commandStack().undo().isEmpty(),
              "a no-op press/release creates no command even with auto-key/Always key Move");
        check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.b, 0) == 0,
              "and no keys");
        check(f.events.isEmpty(), "and no timeline event");
        check(f.basePos(*f.a) == beforeA && f.basePos(*f.b) == beforeB,
              "and no value changed");

        f.press(QVector2D(200.0f, 100.0f));
        f.move(QVector2D(200.0f, 100.0f));
        f.move(QVector2D(200.0f, 100.0f));
        f.release(QVector2D(200.0f, 100.0f));
        check(f.project.commandStack().undo().isEmpty(),
              "a zero-delta drag creates no command");
        check(f.events.isEmpty(), "and no event");
        check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.b, 0) == 0,
              "and no keys");
    }

    // Mid-gesture non-modifiable: a foreign push takes the modifiable slot;
    // the next sample aborts without opening a second macro.
    {
        Fixture f;
        f.chooseSRT({ f.a, f.b }, f.srtParam());
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeB = f.basePos(*f.b);
        const QVector2D center(200.0f, 100.0f);
        f.press(center);
        f.move(center + QVector2D(10.0f, 0.0f));
        const QVector2D afterFirstA = f.basePos(*f.a);
        const QVector2D afterFirstB = f.basePos(*f.b);
        check(nearVec(afterFirstA, beforeA + QVector2D(10.0f, 0.0f)),
              "the first sample commits the group move");
        bool foreignRan = false;
        f.project.commandStack().push(new cmnd::Delegatable(
            [&foreignRan]() { foreignRan = true; }, []() {}
        ));
        f.move(center + QVector2D(30.0f, 0.0f));
        f.release(center + QVector2D(30.0f, 0.0f));
        check(foreignRan, "the foreign command ran");
        check(nearVec(f.basePos(*f.a), afterFirstA)
                  && nearVec(f.basePos(*f.b), afterFirstB),
              "the aborted gesture does not write after it lost the modifiable slot");
        f.project.commandStack().undo(); // foreign command
        f.project.commandStack().undo(); // the gesture
        check(nearVec(f.basePos(*f.a), beforeA) && nearVec(f.basePos(*f.b), beforeB),
              "the gesture remains ONE undo entry and restores both roots");
    }

    // Frame pinning: changing the animator frame mid-drag must not move the key
    // or change the parent inverse captured at press.
    {
        Fixture f;
        auto* grand = f.addNode("pin-grand", QVector2D(0.0f, 0.0f), QRect());
        auto* parent = addFolder(*grand, "pin-parent", QVector2D(0.0f, 0.0f), QRect());
        auto* child = addFolder(*parent, "pin-child", QVector2D(20.0f, 10.0f));
        // Parent scale animates 1 -> 2 across frames 5..15 (linear default).
        f.pushKey(*parent, core::TimeKeyType_Scale, 0, 5, 1.0f);
        f.pushKey(*parent, core::TimeKeyType_Scale, 1, 5, 1.0f);
        f.pushKey(*parent, core::TimeKeyType_Scale, 0, 15, 2.0f);
        f.pushKey(*parent, core::TimeKeyType_Scale, 1, 15, 2.0f);
        f.clearStack();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ child }, param);
        f.driver->updateFrame();
        const float parentScaleAt10 = parent->timeLine()->current().srt().scale().x();
        const QVector2D pressWorld = parent->timeLine()->current().srt().worldCSRTMatrix()
            .map(QVector3D(20.0f, 10.0f, 0.0f)).toVector2D();
        const QVector2D delta(32.0f, 0.0f);
        f.press(pressWorld);
        f.move(pressWorld + delta);
        f.animator.setFrame(15);
        f.driver->updateFrame(); // editor's EventType_Frame is ignored while editing
        f.move(pressWorld + delta);
        f.release(pressWorld + delta);
        const QVector2D expected = QVector2D(delta.x() / parentScaleAt10, 0.0f);
        check(child->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 10),
              "the key lands at the press frame, not the changed playhead");
        check(!child->timeLine()->hasChannelKey(core::TimeKeyType_Move, 0, 15),
              "no key is created at the frame changed mid-drag");
        check(nearVec(f.posAt(*child, 10), QVector2D(20.0f, 10.0f) + expected, 0.02f),
              QStringLiteral("the pinned parent inverse is used (got %1,%2 expected %3,%4)")
                  .arg(f.posAt(*child, 10).x()).arg(f.posAt(*child, 10).y())
                  .arg(20.0f + expected.x()).arg(10.0f).toUtf8().constData());
    }
}

void testReentrancyAndTreeSafety() {
    // Same selection re-announced on Type_PushKey (tree rows rebuild) must not
    // destroy the active gesture.
    {
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ f.a, f.b }, param);
        f.driver->updateFrame();
        f.reannounceSelection = { f.a, f.b };
        f.reannounceOnPush = true;
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeB = f.basePos(*f.b);
        const QVector2D center(200.0f, 100.0f);
        f.dragWorld(center, { QVector2D(10.0f, 0.0f), QVector2D(10.0f, 0.0f),
                              QVector2D(10.0f, 0.0f) });
        check(nearVec(f.posAt(*f.a, 10), beforeA + QVector2D(30.0f, 0.0f)),
              "all drag samples survive the tree's same-selection re-announcement");
        check(nearVec(f.posAt(*f.b, 10), beforeB + QVector2D(30.0f, 0.0f)),
              "both roots carry the full displacement");
        check(f.driver->srtEditor()->targetNodes()
                  == (QVector<core::ObjectNode*>() << f.a << f.b),
              "the target set is still both roots");
        f.reannounceOnPush = false;
        f.project.commandStack().undo();
        check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.b, 0) == 0,
              "ONE undo removes both roots' created keys");
    }

    // A tree restructure drops raw roots before any dereference; the surviving
    // re-announcement rebuilds.
    {
        Fixture f;
        f.chooseSRT({ f.a, f.b }, f.srtParam());
        f.driver->updateFrame();
        check(f.driver->srtEditor()->targetNodes().size() == 2, "two roots before restructure");
        core::FolderNode* dead = f.b;
        const int index = f.top->children().indexOf(dead);
        check(index >= 0, "b is attached to the top node");
        f.top->children().erase(index);
        delete dead;
        f.b = nullptr;
        core::ObjectTreeEvent treeEvent(f.project);
        treeEvent.setType(core::ObjectTreeEvent::Type_Add);
        f.driver->updateTree(treeEvent, false);
        check(f.driver->srtEditor()->targetNodes().isEmpty(),
              "EventType_Tree drops the target set before walking stale roots");
        f.driver->setSelection(f.a, { f.a });
        check(f.driver->srtEditor()->targetNodes() == (QVector<core::ObjectNode*>() << f.a),
              "the surviving selection rebuilds after a restructure");
    }
}

void testGroupPoliciesHiddenBoundSingularRangeAlt() {
    // Hidden selected roots are included.
    {
        Fixture f;
        f.a->setVisibility(false);
        f.chooseSRT({ f.a, f.b }, f.srtParam());
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeB = f.basePos(*f.b);
        f.dragWorld(QVector2D(200.0f, 100.0f), { QVector2D(12.0f, 4.0f) });
        check(nearVec(f.basePos(*f.a), beforeA + QVector2D(12.0f, 4.0f)),
              "an explicitly selected hidden root moves");
        check(nearVec(f.basePos(*f.b), beforeB + QVector2D(12.0f, 4.0f)),
              "and its visible sibling moves too");
    }

    // Mixed bound root is skipped with one warning; unbound root moves.
    {
        Fixture f;
        f.driver->setTool(ctrl::ToolType_SRT);
        f.driver->updateParam(f.srtParam());
        f.driver->updateFrame();
        f.b->timeLine()->current().bone().setIsUnderOfBinding(true);
        f.b->timeLine()->working().bone().setIsUnderOfBinding(true);
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeB = f.basePos(*f.b);
        f.logger.logs.clear();
        f.driver->setSelection(nullptr, { f.a, f.b });
        check(f.logger.logs.size() == 1, "bound root logs one warning when the set is built");
        f.dragWorld(QVector2D(200.0f, 100.0f),
                    { QVector2D(15.0f, 0.0f), QVector2D(15.0f, 0.0f) });
        check(nearVec(f.basePos(*f.a), beforeA + QVector2D(30.0f, 0.0f)),
              "the writable sibling moves");
        check(f.basePos(*f.b) == beforeB,
              "the bound root is skipped, not pretended to move");
        check(f.logger.logs.size() == 1, "and the warning is not repeated per sample");
    }

    // All-bound group refuses the gesture with one warning and no command.
    {
        Fixture f;
        f.driver->setTool(ctrl::ToolType_SRT);
        f.driver->updateParam(f.srtParam());
        f.driver->updateFrame();
        f.a->timeLine()->current().bone().setIsUnderOfBinding(true);
        f.a->timeLine()->working().bone().setIsUnderOfBinding(true);
        f.b->timeLine()->current().bone().setIsUnderOfBinding(true);
        f.b->timeLine()->working().bone().setIsUnderOfBinding(true);
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeB = f.basePos(*f.b);
        f.logger.logs.clear();
        f.driver->setSelection(nullptr, { f.a, f.b });
        f.dragWorld(QVector2D(200.0f, 100.0f), { QVector2D(25.0f, 0.0f) });
        check(f.basePos(*f.a) == beforeA && f.basePos(*f.b) == beforeB,
              "all-bound group does not move");
        check(f.logger.logs.size() == 1, "one warning for the all-skipped group");
        check(f.project.commandStack().undo().isEmpty(),
              "and no undo command is created");
    }

    // Singular parent is skipped; valid sibling moves. Own zero scale is allowed.
    {
        Fixture f;
        auto* singularParent = f.addNode("singular-parent", QVector2D(0.0f, 0.0f), QRect());
        singularParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0f);
        auto* singularChild = addFolder(*singularParent, "singular-child",
                                        QVector2D(50.0f, 50.0f));
        auto* zeroScale = addFolder(*singularParent, "zero-own", QVector2D());
        auto* invertibleParent = f.addNode("invertible-parent", QVector2D(0.0f, 0.0f), QRect());
        invertibleParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 2.0f);
        auto* zeroOwnParent = addFolder(*invertibleParent, "zero-own-parent",
                                        QVector2D(20.0f, 20.0f), QRect());
        zeroOwnParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0f);
        zeroOwnParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.0f);
        (void)zeroScale;
        f.logger.logs.clear();
        f.chooseSRT({ f.a, singularChild, zeroOwnParent }, f.srtParam());
        f.driver->updateFrame();
        check(f.logger.logs.size() == 1, "singular root logs one warning");
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeSingular = f.basePos(*singularChild);
        const QVector2D beforeZeroOwn = f.basePos(*zeroOwnParent);
        f.dragWorld(QVector2D(100.0f, 100.0f), { QVector2D(20.0f, 0.0f) });
        check(nearVec(f.basePos(*f.a), beforeA + QVector2D(20.0f, 0.0f)),
              "the valid root moves");
        check(f.basePos(*singularChild) == beforeSingular,
              "the singular-parent root is skipped");
        check(nearVec(f.basePos(*zeroOwnParent), beforeZeroOwn + QVector2D(10.0f, 0.0f)),
              "a root with zero OWN scale still translates through its invertible parent");
    }

    // Out-of-range local delta skips that root and warns once; no clamp/no NaN.
    {
        Fixture f;
        auto* tinyParent = f.addNode("tiny-parent", QVector2D(0.0f, 0.0f), QRect());
        tinyParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.0e-5f);
        tinyParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.0e-5f);
        auto* rangeChild = addFolder(*tinyParent, "range-child", QVector2D(0.0f, 0.0f));
        f.logger.logs.clear();
        f.chooseSRT({ f.a, rangeChild }, f.srtParam());
        f.driver->updateFrame();
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeRange = f.basePos(*rangeChild);
        f.dragWorld(QVector2D(100.0f, 100.0f), { QVector2D(300.0f, 0.0f) });
        check(nearVec(f.basePos(*f.a), beforeA + QVector2D(300.0f, 0.0f)),
              "the in-range sibling moves by the world delta");
        check(f.basePos(*rangeChild) == beforeRange,
              "the out-of-range root is skipped rather than clamped");
        check(f.logger.logs.size() >= 1, "the range skip logs a warning");
        check(std::isfinite(f.basePos(*rangeChild).x())
                  && std::isfinite(f.basePos(*rangeChild).y()),
              "the skipped root contains no NaN/inf");
    }

    // A root that leaves the valid range mid-drag and comes back in range in
    // the same gesture resumes from the press snapshot instead of staying
    // locked out for the rest of the gesture.
    {
        Fixture f;
        auto* tinyParent = f.addNode("tiny-parent", QVector2D(0.0f, 0.0f), QRect());
        tinyParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.0e-5f);
        tinyParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.0e-5f);
        auto* first = addFolder(*tinyParent, "range-one", QVector2D(0.0f, 0.0f));
        auto* second = addFolder(*tinyParent, "range-two", QVector2D(10.0f, 0.0f));
        f.chooseSRT({ first, second }, f.srtParam());
        f.driver->updateFrame();
        const ctrl::srt::WorldBounds bounds = ctrl::srt::groupContentBounds({ first, second });
        const QVector2D pressWorld(float(bounds.rect.center().x()), float(bounds.rect.center().y()));
        const QVector2D beforeFirst = f.basePos(*first);
        const QVector2D beforeSecond = f.basePos(*second);
        f.dragWorld(pressWorld, { QVector2D(300.0f, 0.0f), QVector2D(-280.0f, 0.0f) });
        const QVector2D expectedLocal(2000000.0f, 0.0f);
        check(nearVec(f.basePos(*first), beforeFirst + expectedLocal, 2.0f)
                  && nearVec(f.basePos(*second), beforeSecond + expectedLocal, 2.0f),
              "a root returning in range mid-gesture resumes from the press snapshot");
    }

    // Mixed first committing sample: root A commits while root B is range-skipped;
    // returning in range later must still move B in the same gesture (its edit
    // slot belongs to the aggregate command from the first commit).
    {
        Fixture f;
        auto* tinyParent = f.addNode("tiny-parent", QVector2D(0.0f, 0.0f), QRect());
        tinyParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.0e-5f);
        tinyParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.0e-5f);
        auto* rangeChild = addFolder(*tinyParent, "range-child", QVector2D(0.0f, 0.0f));
        f.chooseSRT({ rangeChild, f.a }, f.srtParam());
        f.driver->updateFrame();
        const ctrl::srt::WorldBounds bounds = ctrl::srt::groupContentBounds({ rangeChild, f.a });
        const QVector2D pressWorld(float(bounds.rect.center().x()),
                                   float(bounds.rect.center().y()));
        const QVector2D beforeRange = f.basePos(*rangeChild);
        const QVector2D beforeA = f.basePos(*f.a);
        f.dragWorld(pressWorld, { QVector2D(200.0f, 0.0f), QVector2D(-180.0f, 0.0f) });
        const QVector2D expectedRange = parentLinearInverseTimes(
            *rangeChild, QVector2D(20.0f, 0.0f)
        );
        check(nearVec(f.basePos(*f.a), beforeA + QVector2D(20.0f, 0.0f), 0.05f),
              "the in-range root ends at the net world delta");
        check(nearVec(f.basePos(*rangeChild), beforeRange + expectedRange, 2.0f),
              "the root skipped on the first committed sample resumes when it returns in range");
    }

    // Alt over the group pivot edits the session pivot; Alt elsewhere inside
    // the group still translates, and no centroid is touched.
    {
        Fixture f;
        f.chooseSRT({ f.a, f.b }, f.srtParam());
        f.driver->updateFrame();
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeCentroid = f.baseCentroid(*f.a);
        const QVector2D inside(240.0f, 110.0f); // inside the union, outside the pivot hit
        f.dragWorld(inside, { QVector2D(17.0f, 3.0f) }, Qt::AltModifier);
        check(nearVec(f.basePos(*f.a), beforeA + QVector2D(17.0f, 3.0f)),
              "Alt+drag inside the group away from the pivot still translates");
        check(f.baseCentroid(*f.a) == beforeCentroid,
              "Alt in group mode never rewrites a centroid");
        check(f.keyCount(*f.a, 2) == 0,
              "and never creates a centroid key");
        check(!f.driver->srtEditor()->hasGroupPivotOverride(),
              "and does not create a pivot override");
    }
}

void testReturnToPressNoOp() {
    // A drag that leaves the press point and later returns to it has no net
    // change: no command, no created keys, no values changed and no timeline
    // event. A genuinely moved gesture still commits one undo entry.
    {
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ f.a }, param);
        f.driver->updateFrame();
        const QVector2D before = f.basePos(*f.a);
        const QVector2D delta(18.0f, -7.0f);
        f.clearEvents();
        f.press(before);
        f.move(before + delta);
        f.move(before);
        f.release(before);
        check(f.project.commandStack().undo().isEmpty(),
              "single translation returning to press creates no command");
        check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.a, 1) == 0
                  && f.keyCount(*f.a, 2) == 0 && f.keyCount(*f.a, 3) == 0,
              "single translation returning to press creates no keys, even forced ones");
        check(f.a->timeLine()->channelTrack(core::TimeKeyType_Rotate, 0)->keyCount() == 0
                  && f.a->timeLine()->channelTrack(core::TimeKeyType_Scale, 0)->keyCount() == 0,
              "and no forced Rotate/Scale keys");
        check(f.events.isEmpty(), "and announces no timeline event");
        check(f.basePos(*f.a) == before, "and leaves the value at its press position");

        f.dragWorld(before, { delta });
        const auto currentPos = [&]() {
            const core::TimeLine& line = *f.a->timeLine();
            if (line.channelKey(core::TimeKeyType_Move, 0, 10)
                || line.channelKey(core::TimeKeyType_Move, 1, 10)) {
                return f.posAt(*f.a, 10);
            }
            return f.basePos(*f.a);
        };
        check(nearVec(currentPos(), before + delta),
              "a genuinely moved single gesture applies its displacement");
        check(!f.project.commandStack().undo().isEmpty(),
              "and still commits one undo entry");
        f.project.commandStack().undo();
        check(nearVec(currentPos(), before), "whose undo restores the press value");
    }

    // Existing key edited out and back: pointer, key count and base survive,
    // and no event is announced.
    {
        Fixture f;
        f.pushPositionPair(*f.a, 10, QVector2D(100.0f, 100.0f));
        f.clearStack();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = false;
        f.chooseSRT({ f.a }, param);
        f.driver->updateFrame();
        core::ChannelKey* xKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10);
        core::ChannelKey* yKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10);
        const QVector2D before = f.posAt(*f.a, 10);
        const QVector2D delta(12.0f, 9.0f);
        f.clearEvents();
        f.press(before);
        f.move(before + delta);
        f.move(before);
        f.release(before);
        check(f.project.commandStack().undo().isEmpty(),
              "an existing-key drag returning to press creates no command");
        check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == xKey
                  && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10) == yKey
                  && f.keyCount(*f.a, 0) == 1 && f.keyCount(*f.a, 1) == 1,
              "the existing key objects and count are preserved");
        check(f.posAt(*f.a, 10) == before, "the existing key keeps its press value");
        check(f.events.isEmpty(), "and no timeline event is emitted");
    }

    // Group translation: every root returns to its press value.
    {
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ f.a, f.b }, param);
        f.driver->updateFrame();
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeB = f.basePos(*f.b);
        const QVector2D center(200.0f, 100.0f);
        const QVector2D delta(24.0f, 11.0f);
        f.clearEvents();
        f.dragWorld(center, { delta, -delta });
        check(f.project.commandStack().undo().isEmpty(),
              "group translation returning to press creates no command");
        check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.b, 0) == 0
                  && f.keyCount(*f.a, 2) == 0 && f.keyCount(*f.b, 2) == 0
                  && f.a->timeLine()->channelTrack(core::TimeKeyType_Rotate, 0)->keyCount() == 0
                  && f.b->timeLine()->channelTrack(core::TimeKeyType_Rotate, 0)->keyCount() == 0,
              "group translation returning to press creates no keys on any root");
        check(f.events.isEmpty(), "and announces no timeline event");
        check(f.basePos(*f.a) == beforeA && f.basePos(*f.b) == beforeB,
              "and leaves every root at its press value");
    }
}

void testGroupMoveCentroidRefusedAndGroupKeyPolicy() {
    // Move Centroid is refused for a multi-root selection.
    {
        Fixture f;
        ctrl::SRTParam param = f.srtParam(1);
        f.logger.logs.clear();
        f.chooseSRT({ f.a, f.b }, param);
        f.driver->updateFrame();
        const QVector2D beforeA = f.basePos(*f.a);
        const QVector2D beforeB = f.basePos(*f.b);
        f.dragWorld(QVector2D(200.0f, 100.0f), { QVector2D(30.0f, 0.0f) });
        check(f.basePos(*f.a) == beforeA && f.basePos(*f.b) == beforeB,
              "group Move Centroid refuses to move");
        check(!f.logger.logs.isEmpty(), "and says why");
        check(f.project.commandStack().undo().isEmpty(), "with no command");
    }

    // Auto-key group translation keys only the channels it changes: Move X/Y,
    // never Rotate/Scale/Shear or centroid.
    {
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ f.a, f.b }, param);
        f.driver->updateFrame();
        f.dragWorld(QVector2D(200.0f, 100.0f), { QVector2D(22.0f, 0.0f) });
        for (core::ObjectNode* node : { f.a, f.b }) {
            check(f.keyCount(*node, 0) == 1 && f.keyCount(*node, 1) == 1,
                  "auto-key translation creates Move X/Y keys");
            check(!node->timeLine()->hasChannelKeys(core::TimeKeyType_Rotate, 0),
                  "no auto-key Rotate key is created for a translation");
            check(!node->timeLine()->hasChannelKeys(core::TimeKeyType_Scale, 0)
                      && !node->timeLine()->hasChannelKeys(core::TimeKeyType_Scale, 1),
                  "no auto-key Scale key is created for a translation");
            check(!node->timeLine()->hasChannelKeys(core::TimeKeyType_Shear, 0),
                  "no auto-key Shear key is created for a translation");
            check(!node->timeLine()->hasChannelKeys(core::TimeKeyType_Move, 2)
                      && !node->timeLine()->hasChannelKeys(core::TimeKeyType_Move, 3),
                  "no centroid key created");
        }
        f.project.commandStack().undo();
        check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.b, 0) == 0,
              "one undo removes the created Move keys");
    }

    // Forced key toggles are usable in group mode (Always key Rotation/Scale
    // are no longer disabled): a group translation creates the forced missing
    // Rotate and Scale keys at the reviewed press values alongside Move X/Y.
    {
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = false;
        param.necessarilyMove = true;
        param.necessarilyRotate = true;
        param.necessarilyScale = true;
        f.chooseSRT({ f.a, f.b }, param);
        f.driver->updateFrame();
        const QVector2D beforeA = f.basePos(*f.a);
        const float beforeRotate = f.a->timeLine()->channelBaseValue(
            core::TimeKeyType_Rotate, 0
        );
        const QVector2D beforeScale(
            f.a->timeLine()->channelBaseValue(core::TimeKeyType_Scale, 0),
            f.a->timeLine()->channelBaseValue(core::TimeKeyType_Scale, 1)
        );
        const auto keyCountOf = [](const core::ObjectNode& aNode,
                                   core::TimeKeyType aType, int aComponent) {
            const core::ChannelTrack* track =
                aNode.timeLine()->channelTrack(aType, aComponent);
            return track ? track->keyCount() : 0;
        };
        f.dragWorld(QVector2D(200.0f, 100.0f), { QVector2D(22.0f, 0.0f) });
        for (core::ObjectNode* node : { f.a, f.b }) {
            check(f.keyCount(*node, 0) == 1 && f.keyCount(*node, 1) == 1,
                  "forced translation creates Move X/Y keys");
            check(keyCountOf(*node, core::TimeKeyType_Rotate, 0) == 1,
                  "Always key Rotation creates the missing Rotate key in group mode");
            check(keyCountOf(*node, core::TimeKeyType_Scale, 0) == 1
                      && keyCountOf(*node, core::TimeKeyType_Scale, 1) == 1,
                  "Always key Scale creates the missing Scale keys in group mode");
            check(!node->timeLine()->hasChannelKeys(core::TimeKeyType_Move, 2)
                      && !node->timeLine()->hasChannelKeys(core::TimeKeyType_Move, 3),
                  "forced translation still creates no centroid keys");
            check(!node->timeLine()->hasChannelKeys(core::TimeKeyType_Shear, 0),
                  "forced translation creates no Shear key");
        }
        const core::ChannelKey* rotateKey = f.a->timeLine()->channelKey(
            core::TimeKeyType_Rotate, 0, 10
        );
        const core::ChannelKey* scaleXKey = f.a->timeLine()->channelKey(
            core::TimeKeyType_Scale, 0, 10
        );
        check(rotateKey && std::abs(rotateKey->value() - beforeRotate) < 1e-4f,
              "the forced Rotate key holds the unchanged press value");
        check(scaleXKey && std::abs(scaleXKey->value() - beforeScale.x()) < 1e-4f,
              "the forced Scale key holds the unchanged press value");
        const core::ChannelKey* moveX = f.a->timeLine()->channelKey(
            core::TimeKeyType_Move, 0, 10
        );
        check(moveX && std::abs(moveX->value() - (beforeA.x() + 22.0f)) < 0.05f,
              "the translation itself moved the forced Move key");
        f.project.commandStack().undo();
        for (core::ObjectNode* node : { f.a, f.b }) {
            check(keyCountOf(*node, core::TimeKeyType_Move, 0) == 0
                      && keyCountOf(*node, core::TimeKeyType_Move, 1) == 0
                      && keyCountOf(*node, core::TimeKeyType_Rotate, 0) == 0
                      && keyCountOf(*node, core::TimeKeyType_Scale, 0) == 0
                      && keyCountOf(*node, core::TimeKeyType_Scale, 1) == 0,
                  "one undo removes Move and forced Rotate/Scale keys");
        }
        check(f.basePos(*f.a) == beforeA, "and restores the static position base");
    }
}

void testTranslationThenForcedKeyRotationPreservesMoveKeys() {
    Fixture f;
    ctrl::SRTParam param = f.srtParam();
    param.autoKey = false;
    param.necessarilyMove = true;
    param.necessarilyRotate = true;
    param.necessarilyScale = true;
    f.chooseSRT({ f.a }, param);
    f.driver->updateFrame();

    const QPointF startCenter = f.screenOf(f.basePos(*f.a));
    f.dragScreen(startCenter, { QPointF(30.0, 0.0) });

    core::ChannelKey* xKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10);
    core::ChannelKey* yKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10);
    check(xKey && yKey, "forced-key translation creates Move X/Y keys");
    check(f.a->timeLine()->hasChannelKey(core::TimeKeyType_Rotate, 0, 10),
          "forced-key translation also creates the Rotate key");
    check(f.keyCount(*f.a, 2) == 0 && f.keyCount(*f.a, 3) == 0,
          "forced-key translation creates no centroid keys");
    const int xId = xKey ? xKey->id() : -1;
    const int yId = yKey ? yKey->id() : -1;
    core::ChannelKey* rotateKey = f.a->timeLine()->channelKey(
        core::TimeKeyType_Rotate, 0, 10
    );
    const float rotateBefore = rotateKey ? rotateKey->value() : 0.0f;

    // Now rotate the same target without leaving MoveMode. Before the fix,
    // KeyOwner still believed Move was NewKey and the rotation gesture re-pushed
    // the Move property through the legacy 4-channel writer, replacing both keys
    // and creating centroid keys.
    // The forced-key translation wrote key 10, not the base; its new visual
    // centre is the key's position. Folder a's 100x50 rect is centred on it.
    const QVector2D movedPos = f.posAt(*f.a, 10);
    const QPointF center = f.screenOf(movedPos);
    const QPointF topMidScreen = f.screenOf(movedPos + QVector2D(0.0f, -25.0f));
    QVector2D outward(topMidScreen - center);
    const QPointF handle = topMidScreen + (outward.length() > 0.001f
        ? outward.normalized().toPointF() * 18.0f : QPointF(0.0, -18.0));

    QMouseEvent press(QEvent::MouseButtonPress, handle, handle, handle,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    f.cursor.setMousePress(&press, f.camera);
    f.driver->updateCursor(f.cursor, f.camera);
    const float radians = 30.0f * 3.14159265f / 180.0f;
    const QPointF offset = handle - center;
    const QPointF moved = center + QPointF(
        offset.x() * std::cos(radians) - offset.y() * std::sin(radians),
        offset.x() * std::sin(radians) + offset.y() * std::cos(radians)
    );
    QMouseEvent move(QEvent::MouseMove, moved, moved, moved, Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    f.cursor.setMouseMove(&move, f.camera);
    f.driver->updateCursor(f.cursor, f.camera);
    QMouseEvent release(QEvent::MouseButtonRelease, moved, moved, moved, Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    f.cursor.setMouseRelease(&release, f.camera);
    f.driver->updateCursor(f.cursor, f.camera);

    check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == xKey
              && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10) == yKey,
          "a later rotation edits the existing Move key objects in place");
    check(xKey && yKey && xKey->id() == xId && yKey->id() == yId,
          "Move key ids survive the rotation gesture");
    check(f.keyCount(*f.a, 2) == 0 && f.keyCount(*f.a, 3) == 0,
          "the rotation gesture does not create centroid keys");
    check(f.a->timeLine()->hasChannelKey(core::TimeKeyType_Rotate, 0, 10),
          "the rotation still edits its own key");
    check(rotateKey && std::abs(rotateKey->value() - rotateBefore - radians) < 0.05f,
          "the rotation gesture actually turned the target");
}

void testGroupRangeSkipRetryAcrossGestures() {
    Fixture f;
    auto* tinyParent = f.addNode("tiny-parent", QVector2D(0.0f, 0.0f), QRect());
    tinyParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.0e-5f);
    tinyParent->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.0e-5f);
    auto* first = addFolder(*tinyParent, "range-one", QVector2D(0.0f, 0.0f));
    auto* second = addFolder(*tinyParent, "range-two", QVector2D(10.0f, 0.0f));
    f.chooseSRT({ first, second }, f.srtParam());
    f.driver->updateFrame();

    const ctrl::srt::WorldBounds bounds = ctrl::srt::groupContentBounds({ first, second });
    check(bounds.valid, "the tiny parent group still has a valid frame");
    const QVector2D pressWorld(float(bounds.rect.center().x()), float(bounds.rect.center().y()));
    const QVector2D beforeFirst = f.basePos(*first);
    const QVector2D beforeSecond = f.basePos(*second);

    // Both roots require a local delta beyond transMax; the gesture skips both.
    f.dragWorld(pressWorld, { QVector2D(300.0f, 0.0f) });
    check(f.basePos(*first) == beforeFirst && f.basePos(*second) == beforeSecond,
          "an out-of-range group drag leaves both roots untouched");

    // The next gesture is in range (20 / 1e-5 = 2e6). A finished gesture's skip
    // state must not make the group look unwritable before begin().
    f.dragWorld(pressWorld, { QVector2D(20.0f, 0.0f) });
    check(f.basePos(*first) != beforeFirst && f.basePos(*second) != beforeSecond,
          "a second, in-range drag starts and moves after the skipped gesture");
    const QVector2D expectedLocal(2000000.0f, 0.0f);
    check(nearVec(f.basePos(*first), beforeFirst + expectedLocal, 2.0f)
              && nearVec(f.basePos(*second), beforeSecond + expectedLocal, 2.0f),
          "the retry moves by the expected local delta");
}

void testTranslationReinitAndCentroidPathsPreserveMoveKeys() {
    // A fresh initialization after a position-only translation must preserve the
    // X/Y keys through forced rotation/scale and centroid/pivot edits, creating
    // only the missing centroid keys when those gestures need them.
    {
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        param.necessarilyScale = true;
        f.chooseSRT({ f.a }, param);
        f.driver->updateFrame();
        const QVector2D start = f.basePos(*f.a);
        f.dragScreen(f.screenOf(start), { QPointF(30.0, 0.0) });
        core::ChannelKey* xKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10);
        core::ChannelKey* yKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10);
        check(xKey && yKey, "auto-key translation creates position keys");
        check(f.keyCount(*f.a, 2) == 0 && f.keyCount(*f.a, 3) == 0,
              "auto-key translation creates no centroid keys");
        const int xId = xKey ? xKey->id() : -1;
        const int yId = yKey ? yKey->id() : -1;

        // Recreating the editor forces initializeKey to run against the
        // position-only key state (centroid channels are still absent).
        f.chooseSRT({ f.a }, param);
        f.driver->updateFrame();
        dragRotationHandle(f, f.posAt(*f.a, 10), 25.0f);

        check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == xKey
                  && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10) == yKey,
              "forced rotation after re-init keeps the existing Move key objects");
        check(xKey && yKey && xKey->id() == xId && yKey->id() == yId,
              "and keeps their stable ids");
        check(f.keyCount(*f.a, 2) == 0 && f.keyCount(*f.a, 3) == 0,
              "a rotation appending forced keys never creates centroid keys");
    }
    {
        // Moving to the Centroid mode after an auto-keyed translation must edit
        // the position keys without replacing them and create the missing
        // centroid keys at the playhead.
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ f.a }, param);
        f.driver->updateFrame();
        f.dragScreen(f.screenOf(f.basePos(*f.a)), { QPointF(30.0, 0.0) });
        core::ChannelKey* xKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10);
        core::ChannelKey* yKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10);
        check(xKey && yKey, "translation created position keys");
        const int xId = xKey ? xKey->id() : -1;
        const int yId = yKey ? yKey->id() : -1;

        ctrl::SRTParam centroidParam = f.srtParam(1);
        centroidParam.autoKey = true;
        f.chooseSRT({ f.a }, centroidParam);
        f.driver->updateFrame();
        f.dragScreen(f.screenOf(f.posAt(*f.a, 10)), { QPointF(18.0, 0.0) });

        check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == xKey
                  && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10) == yKey,
              "Centroid mode preserves the existing position key objects");
        check(xKey && yKey && xKey->id() == xId && yKey->id() == yId,
              "and their ids");
        check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 2, 10) != nullptr
                  && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 3, 10) != nullptr,
              "Centroid mode creates the missing centroid keys at the playhead");
    }
    {
        // Alt-pivot in MoveMode after an auto-keyed translation: same no-clobber
        // rule, and the pivot edit becomes keyed at the playhead instead of
        // writing centroid to the base value while position is keyed.
        Fixture f;
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = true;
        f.chooseSRT({ f.a }, param);
        f.driver->updateFrame();
        f.dragScreen(f.screenOf(f.basePos(*f.a)), { QPointF(30.0, 0.0) });
        core::ChannelKey* xKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10);
        core::ChannelKey* yKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10);
        check(xKey && yKey, "translation created position keys");
        const QVector2D movedPos = f.posAt(*f.a, 10);
        const QVector2D baseCentroid = f.baseCentroid(*f.a);

        f.press(movedPos, Qt::AltModifier);
        f.move(movedPos + QVector2D(16.0f, 0.0f), Qt::AltModifier);
        f.release(movedPos + QVector2D(16.0f, 0.0f), Qt::AltModifier);

        check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == xKey
                  && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10) == yKey,
              "Alt-pivot preserves the existing position keys");
        check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 2, 10) != nullptr
                  && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 3, 10) != nullptr,
              "Alt-pivot keys centroid at the playhead");
        check(f.baseCentroid(*f.a) == baseCentroid,
              "Alt-pivot does not write the centroid base while keyed");
    }
}

void testParamToggleMidDragDoesNotChangeCapturedForcedKeys() {
    Fixture f;
    ctrl::SRTParam param = f.srtParam();
    f.chooseSRT({ f.a }, param);
    f.driver->updateFrame();
    const QVector2D start = f.basePos(*f.a);

    f.press(start);
    ctrl::SRTParam changed = param;
    changed.necessarilyRotate = true;
    changed.necessarilyScale = true;
    f.driver->updateParam(changed);
    f.move(start + QVector2D(20.0f, 0.0f));
    f.release(start + QVector2D(20.0f, 0.0f));

    check(!f.a->timeLine()->hasChannelKeys(core::TimeKeyType_Rotate, 0),
          "a mid-drag keying toggle does not create Rotate keys from the old press");
    check(!f.a->timeLine()->hasChannelKeys(core::TimeKeyType_Scale, 0)
              && !f.a->timeLine()->hasChannelKeys(core::TimeKeyType_Scale, 1),
          "nor Scale keys");
    check(nearVec(f.basePos(*f.a), start + QVector2D(20.0f, 0.0f), 0.05f),
          "the translation itself still lands from the press snapshot");
}

void testAbortedTranslationResetsStaleModeState() {
    Fixture f;
    ctrl::SRTParam param = f.srtParam();
    f.chooseSRT({ f.a }, param);
    f.driver->updateFrame();
    const QVector2D before = f.basePos(*f.a);

    f.press(before);
    f.move(before + QVector2D(25.0f, 0.0f));
    const QVector2D afterFirst = before + QVector2D(25.0f, 0.0f);
    check(nearVec(f.basePos(*f.a), afterFirst, 0.05f),
          "the first drag samples move the base value");

    // Another command takes the modifiable slot mid-drag (the gesture's
    // ScopedModifier suspends undo itself, so this is the reachable way the
    // command stops being modifiable).
    f.project.commandStack().push(new cmnd::Delegatable([]() {}, []() {}));
    f.move(before + QVector2D(45.0f, 0.0f));
    f.release(before + QVector2D(45.0f, 0.0f));
    check(nearVec(f.basePos(*f.a), afterFirst, 0.05f),
          "the aborted sample does not overwrite the last committed value");
    check(f.project.commandStack().undo().isEmpty(),
          "no further command was added by the aborted gesture");
    // Undo the unrelated marker command, leaving the committed translation.
    f.project.commandStack().redo();
    f.project.commandStack().undo();

    f.dragScreen(f.screenOf(afterFirst), { QPointF(15.0, 0.0) });
    check(nearVec(f.basePos(*f.a), afterFirst + QVector2D(15.0f, 0.0f), 0.05f),
          "a fresh drag works from the rebuilt mode and document state");
}

void testGroupModeAutoCorrectionClearsRejection() {
    Fixture f;
    f.driver->setTool(ctrl::ToolType_SRT);
    f.driver->updateParam(f.srtParam(1));
    f.driver->updateFrame();
    f.driver->setSelection(nullptr, { f.a, f.b });
    check(f.driver->targetRejected(),
          "selecting a group while Move Centroid is active is refused first");

    // ToolWidget's group auto-correction pushes Transform (mode 0).
    f.driver->updateParam(f.srtParam(0));
    check(!f.driver->targetRejected(),
          "the mode correction clears the stale rejection/ban mark");
    check(f.driver->srtEditor() && f.driver->srtEditor()->targetNodes().size() == 2,
          "and the group target set is live");

    const ctrl::srt::WorldBounds bounds = ctrl::srt::groupContentBounds({ f.a, f.b });
    const QVector2D pressWorld(float(bounds.rect.center().x()), float(bounds.rect.center().y()));
    const QVector2D before = f.basePos(*f.a);
    f.dragWorld(pressWorld, { QVector2D(11.0f, 2.0f) });
    check(nearVec(f.basePos(*f.a), before + QVector2D(11.0f, 2.0f), 0.05f),
          "the recovered group mode translates");
}

void testNonAutoKeyCentroidPathsDoNotCreateUnwantedKeys() {
    // Centroid keys already exist at the frame, position is static, auto-key off:
    // a Centroid-mode drag must not invent position keys.
    {
        Fixture f;
        core::ChannelKey* cx = f.pushKey(*f.a, core::TimeKeyType_Move, 2, 10, 5.0f);
        core::ChannelKey* cy = f.pushKey(*f.a, core::TimeKeyType_Move, 3, 10, 6.0f);
        f.clearStack();
        f.chooseSRT({ f.a }, f.srtParam(1));
        f.driver->updateFrame();
        f.dragScreen(f.screenOf(f.basePos(*f.a)), { QPointF(15.0, 0.0) });

        check(f.keyCount(*f.a, 0) == 0 && f.keyCount(*f.a, 1) == 0,
              "Centroid mode leaves static position unkeyed when auto-key is off");
        check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 2, 10) == cx
                  && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 3, 10) == cy,
              "and preserves the existing centroid key objects");
    }

    // Position keys exist, centroid is static, auto-key off, adjustPosition off:
    // Alt-pivot must edit the position keys in place and the centroid BASE, not
    // create centroid keys.
    {
        Fixture f;
        f.pushPositionPair(*f.a, 10, QVector2D(100.0f, 100.0f));
        f.clearStack();
        ctrl::SRTParam param = f.srtParam();
        param.autoKey = false;
        param.adjustPosition = false;
        f.chooseSRT({ f.a }, param);
        f.driver->updateFrame();
        core::ChannelKey* xKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10);
        core::ChannelKey* yKey = f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10);
        const QVector2D basePosBefore = f.basePos(*f.a);
        const QVector2D baseCentroidBefore = f.baseCentroid(*f.a);
        const QVector2D pos = f.posAt(*f.a, 10);
        f.clearEvents();
        f.press(pos, Qt::AltModifier);
        f.move(pos + QVector2D(16.0f, 0.0f), Qt::AltModifier);
        f.release(pos + QVector2D(16.0f, 0.0f), Qt::AltModifier);

        check(f.a->timeLine()->channelKey(core::TimeKeyType_Move, 0, 10) == xKey
                  && f.a->timeLine()->channelKey(core::TimeKeyType_Move, 1, 10) == yKey,
              "Alt-pivot preserves existing position keys");
        check(f.keyCount(*f.a, 2) == 0 && f.keyCount(*f.a, 3) == 0,
              "Alt-pivot with static centroid and auto-key off creates no centroid keys");
        check(f.basePos(*f.a) == basePosBefore,
              "adjustPosition off keeps the position base untouched");
        check(f.baseCentroid(*f.a) != baseCentroidBefore,
              "the centroid base is what the pivot edit updates");
        check(!f.events.isEmpty()
                  && f.events.last().first
                      == int(core::TimeLineEvent::Type_ChangeKeyValue),
              "no centroid key was created, so the event is ChangeKeyValue not PushKey");
    }
}

} // namespace

class TestSrtMultiselect: public QObject {
    Q_OBJECT

private slots:
    void targetRootsAndRouting() { testTargetRootsAndRouting(); }
    void groupTranslationStaticAndUndo() { testGroupTranslationStaticAndUndo(); }
    void groupDifferentParentsSameWorldDelta() { testGroupDifferentParentsSameWorldDelta(); }
    void groupSymbolHandlesAndBounds() { testGroupSymbolHandlesAndBounds(); }
    void failedInitializeClearsState() { testFailedInitializeClearsState(); }
    void singleAffineTranslationExact() { testSingleAffineTranslationExact(); }
    void writerPreservesKeysAndSkipsCentroid() { testWriterPreservesKeysAndSkipsCentroid(); }
    void mixedKeyStatesAndAggregateEvents() { testMixedKeyStatesAndAggregateEvents(); }
    void noOpAndAbortAndFramePin() { testNoOpAndAbortAndFramePin(); }
    void reentrancyAndTreeSafety() { testReentrancyAndTreeSafety(); }
    void groupPoliciesHiddenBoundSingularRangeAlt() {
        testGroupPoliciesHiddenBoundSingularRangeAlt();
    }
    void groupMoveCentroidRefusedAndGroupKeyPolicy() {
        testGroupMoveCentroidRefusedAndGroupKeyPolicy();
    }
    void returnToPressNoOp() { testReturnToPressNoOp(); }
    void translationThenForcedKeyRotationPreservesMoveKeys() {
        testTranslationThenForcedKeyRotationPreservesMoveKeys();
    }
    void groupRangeSkipRetryAcrossGestures() {
        testGroupRangeSkipRetryAcrossGestures();
    }
    void translationReinitAndCentroidPathsPreserveMoveKeys() {
        testTranslationReinitAndCentroidPathsPreserveMoveKeys();
    }
    void paramToggleMidDragDoesNotChangeCapturedForcedKeys() {
        testParamToggleMidDragDoesNotChangeCapturedForcedKeys();
    }
    void abortedTranslationResetsStaleModeState() {
        testAbortedTranslationResetsStaleModeState();
    }
    void groupModeAutoCorrectionClearsRejection() {
        testGroupModeAutoCorrectionClearsRejection();
    }
    void nonAutoKeyCentroidPathsDoNotCreateUnwantedKeys() {
        testNonAutoKeyCentroidPathsDoNotCreateUnwantedKeys();
    }
};

QTEST_MAIN(TestSrtMultiselect)

#include "srt_multiselect.moc"
