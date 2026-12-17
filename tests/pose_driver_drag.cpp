// A POSE DRAG THROUGH THE REAL DRIVER IS ONE COMMAND.
//
// Every sample pushes its command's timeline event synchronously, and the GUI's
// DriverHolder forwards it to Driver::updateKey, which tells the active editor.
// Two things keep the mode alive between samples: Driver::updateCursor runs inside
// mOnUpdating (so the event does not reach updateEvent there) and PoseEditor's
// isEditing check covers an announcement outside that scope. This drives a press
// and TWO moves through Driver::updateCursor and the project's own event
// forwarding, and checks the second move rewrote the same open command, that one
// undo removes the whole drag, and that redo restores the final rotation.
//
// harness: Qt Test (QApplication: the real Driver/editor path), ONE slot: the press,
// two moves, undo and redo continue one document, so their order is a dependency.
#include <QApplication>
#include <QTest>
#include <QMouseEvent>
#include <cmath>
#include <cstdio>

#include "XCAssert.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/Skeleton.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/PoseParam.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/UILogger.h"
#include "gui/AudioPlaybackWidget.h"

// Project.cpp references this GUI entry point; this gate never loads a .aemus.

namespace {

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

QByteArray aeCheckMessage(const char* aText) { return QByteArray(aText); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckMessage(what).constData(), __FILE__, __LINE__)

class NullAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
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

QMouseEvent mouse(QEvent::Type aType, const QPointF& aPos, Qt::MouseButton aButton,
                  Qt::MouseButtons aButtons,
                  Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    return QMouseEvent(aType, aPos, aPos, aPos, aButton, aButtons, aModifiers);
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestPoseDriverDrag : public QObject {
    Q_OBJECT

private slots:
    void oneDragIsOneCommand() {

        NullAnimator animator;
        core::Project project(QString(), animator, nullptr);
        auto* owner = new core::FolderNode(QStringLiteral("owner"));
        project.objectTree().grabTopNode(owner);

        core::Skeleton& skeleton = owner->timeLine()->ensureSkeleton();
        skeleton.setBindFrame(0);
        auto* root = new core::Bone2();
        root->setWorldPos(QVector2D(10.0f, 10.0f), nullptr);
        root->updateWorldTransform();
        skeleton.topBones().push_back(root);
        auto* child = new core::Bone2();
        child->setWorldPos(QVector2D(20.0f, 10.0f), root);
        root->children().pushBack(child);
        root->updateWorldTransform();
        const int childId = child->boneId();
        const int rootId = root->boneId();

        TestLogger logger;
        NullStyle style;
        ctrl::DriverResources resources;
        ctrl::Driver driver(project, resources, style, logger);
        // The GUI's DriverHolder is the one that forwards the project's timeline
        // events into Driver::updateKey (which tells the editor). Without this
        // connection the drag would never see its own announcement and the guard
        // this gate exists for would be untested.
        auto eventSlot = project.onTimeLineModified.connect(
            [&](core::TimeLineEvent& aEvent, bool aUndo) { driver.updateKey(aEvent, aUndo); }
        );
        (void)eventSlot;

        driver.setTool(ctrl::ToolType_Pose);
        ctrl::PoseParam poseParam;
        poseParam.autoKey = true;
        driver.updateParam(poseParam);
        driver.setSelection(owner, {owner});
        check(driver.currentTarget() == owner, "the Pose tool targets the rig owner");
        check(driver.poseEditor() && driver.poseEditor()->boneRows().size() == 2,
              "the Driver exposes the Pose tool's rig outliner");
        check(driver.poseEditor() && driver.poseEditor()->selectBone(childId),
              "the host can select a pose bone by id");

        core::CameraInfo camera;
        camera.reset(QSize(100, 100), 1.0, QSize(100, 100), QPoint(0, 0));
        const QMatrix4x4 targetMtx = owner->timeLine()->current().srt().worldCSRTMatrix();
        const auto screen = [&](const QVector2D& aWorld) {
            return camera.toScreenPos(targetMtx.map(QVector3D(aWorld, 0.0f)).toVector2D()).toPointF();
        };

        core::AbstractCursor cursor;
        const QPointF pressPos = screen(QVector2D(19.0f, 10.0f));
        auto press = mouse(QEvent::MouseButtonPress, pressPos, Qt::LeftButton, Qt::LeftButton);
        cursor.setMousePress(&press, camera);
        check(driver.updateCursor(cursor, camera), "the press reaches the pose mode");

        auto firstMove = mouse(QEvent::MouseMove, screen(QVector2D(20.0f, 15.0f)), Qt::NoButton, Qt::LeftButton);
        cursor.setMouseMove(&firstMove, camera);
        driver.updateCursor(cursor, camera);
        const int slot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
        check(slot >= 0, "the first move writes a rotation channel");
        core::ChannelTrack* track = slot >= 0 ? skeleton.trackAtSlot(slot) : nullptr;
        const core::ChannelKey* key = track ? track->keyAt(0) : nullptr;
        check(key != nullptr, "and a key at the playhead");
        const float firstValue = key ? key->value() : 0.0f;
        check(std::abs(firstValue) > 1.0e-4f, "the key carries a rotation");

        auto secondMove = mouse(QEvent::MouseMove, screen(QVector2D(20.0f, 20.0f)), Qt::NoButton, Qt::LeftButton);
        cursor.setMouseMove(&secondMove, camera);
        driver.updateCursor(cursor, camera);
        key = track ? track->keyAt(0) : nullptr;
        check(key != nullptr, "the second move still finds the open key");
        check(key && std::abs(key->value() - firstValue) > 1.0e-3f,
              "the second move REWRITES the drag (the mode survived its own event)");

        auto release = mouse(QEvent::MouseButtonRelease, screen(QVector2D(20.0f, 20.0f)),
                             Qt::LeftButton, Qt::NoButton);
        cursor.setMouseRelease(&release, camera);
        driver.updateCursor(cursor, camera);

        const float finalValue = key ? key->value() : 0.0f;
        project.commandStack().undo();
        check(track && !track->hasKey(0), "one undo takes the whole drag off");
        project.commandStack().redo();
        check(track && track->keyAt(0) && std::abs(track->keyAt(0)->value() - finalValue) < 1.0e-6f,
              "redo restores the final rotation");
        check(driver.poseEditor() && driver.poseEditor()->selectBone(rootId),
              "the host replaces the selection with the root");
        core::AbstractCursor multiCursor;
        auto multiDown = mouse(QEvent::MouseButtonPress, pressPos, Qt::LeftButton,
                               Qt::LeftButton, Qt::ControlModifier);
        multiCursor.setMousePress(&multiDown, camera);
        driver.updateCursor(multiCursor, camera);
        check((driver.poseEditor()->selectedBoneIds() == QVector<int>{rootId, childId}
              && driver.poseEditor()->selectedBoneId() == childId),
              "a Ctrl canvas press adds the child and makes it primary");
        auto multiMove = mouse(QEvent::MouseMove, screen(QVector2D(20.0f, 20.0f)),
                               Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
        multiCursor.setMouseMove(&multiMove, camera);
        driver.updateCursor(multiCursor, camera);
        auto multiUp = mouse(QEvent::MouseButtonRelease, screen(QVector2D(20.0f, 20.0f)),
                             Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
        multiCursor.setMouseRelease(&multiUp, camera);
        driver.updateCursor(multiCursor, camera);

        const int rootSlot = skeleton.slotFor(rootId, core::Skeleton::Channel_Rotate);
        check(rootSlot >= 0 && skeleton.trackAtSlot(rootSlot)->keyAt(0),
              "the Driver path authors the second selected bone");
        const float multiChildValue = track->keyAt(0)->value();
        check(std::abs(multiChildValue - finalValue) > 1.0e-3f,
              "and rewrites the first bone in the same gesture");
        project.commandStack().undo();
        check((rootSlot < 0 || !skeleton.trackAtSlot(rootSlot)->hasKey(0))
              && track && std::abs(track->keyAt(0)->value() - finalValue) < 1.0e-6f,
              "one Driver undo restores the old child key and removes the new root key");
        project.commandStack().redo();
        check(rootSlot >= 0 && skeleton.trackAtSlot(rootSlot)->hasKey(0)
              && track && std::abs(track->keyAt(0)->value() - multiChildValue) < 1.0e-6f,
              "redo restores both bones' final rotations");
        check(driver.poseEditor()->selectedBoneIds().size() == 2,
              "the Driver path keeps the multi-selection after release");

        check(driver.setPoseBoneChannel(core::Skeleton::Channel_Rotate, 0.4),
              "the Driver routes a precise pose channel edit");
        check(track && track->keyAt(0) && std::abs(track->keyAt(0)->value() - 0.4f) < 1e-6f,
              "and the selected bone key carries the exact value");
        check(driver.setPoseBoneChannel(core::Skeleton::Channel_Rotate, 0.5),
              "a second precise value follows the first without resetting the editor");
        project.commandStack().undo();
        check(track && track->keyAt(0) && std::abs(track->keyAt(0)->value() - multiChildValue) < 1e-6f,
              "one undo restores the prior pose value");
        project.commandStack().redo();
        check(track && track->keyAt(0) && std::abs(track->keyAt(0)->value() - 0.5f) < 1e-6f,
              "redo restores the final field value");
        check(driver.selectBone(rootId),
              "the Driver path sets a range anchor");
        check(driver.selectBoneRange(childId),
              "and resolves an inclusive Pose range");
        check((driver.poseEditor()->selectedBoneIds() == QVector<int>{rootId, childId}
              && driver.poseEditor()->selectedBoneId() == childId),
              "the Driver-facing range keeps order and primary identity");
    }
};

QTEST_GUILESS_MAIN(TestPoseDriverDrag)
#include "pose_driver_drag.moc"
