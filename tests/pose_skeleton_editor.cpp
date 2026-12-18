// The live PoseEditor path on a rest rig: enter Move bone, drag a child bone,
// and one channel key appears. The editor's scratch PoseKey is destroyed before
// the undo, so this also pins the command's no-dangling-scratch rule.
//
// harness: Qt Test (QApplication: the real PoseEditor path), ONE slot: every step edits
// the same rig/editor and the later checks assert what earlier steps left, so the order
// is a real dependency.
#include <QApplication>
#include <QTest>
#include <cmath>
#include <QMouseEvent>
#include <cstdio>
#include <memory>

#include "XCAssert.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/Skeleton.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "core/PoseKey.h"
#include "ctrl/PoseEditor.h"
#include "ctrl/PoseParam.h"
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
    core::Frame currentFrame() const override { return mFrame; }
    void setFrame(int aFrame) { mFrame = core::Frame(aFrame); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }

private:
    core::Frame mFrame;
};

class TestLogger: public ctrl::UILogger {
public:
    QStringList logs;
    void pushLog(const QString& aMessage, ctrl::UILogType) override { logs.push_back(aMessage); }
};

QMouseEvent mouse(QEvent::Type aType, const QPointF& aPos, Qt::MouseButton aButton,
                  Qt::MouseButtons aButtons,
                  Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    return QMouseEvent(
        aType, aPos, aPos, aPos, aButton, aButtons, aModifiers
    );
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestPoseSkeletonEditor : public QObject {
    Q_OBJECT

private slots:
    void poseEditorScenario() {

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
        auto editor = std::make_unique<ctrl::PoseEditor>(project, logger);
        check(editor->setTarget(owner), "the pose editor targets the rest rig");
        ctrl::PoseParam param;
        param.autoKey = true;
        param.mode = ctrl::PoseEditMode_Move;
        editor->updateParam(param);
        check(editor->boneRows().size() == 2, "the Pose tool publishes the rig outliner");
        check(editor->selectBone(childId), "an outliner row selects a pose bone");
        check(editor->selectedBoneId() == childId, "and the editor keeps that selection");
        check(editor->selectBone(editor->boneRows().at(0).id, true),
              "Ctrl-selection adds another pose bone");
        check(editor->selectedBoneIds().size() == 2,
              "and the Pose editor carries the whole selection");
        int selectedRows = 0;
        for (const auto& row : editor->boneRows()) if (row.selected) ++selectedRows;
        check(selectedRows == 2, "both outliner rows show selected");
        param.mode = ctrl::PoseEditMode_Scale;
        editor->updateParam(param);
        check(editor->selectedBoneId() == editor->boneRows().at(0).id,
              "the last clicked pose bone is primary after a mode rebuild");
        check(editor->selectedBoneIds().size() == 2, "and the whole pose selection");
        param.mode = ctrl::PoseEditMode_Move;
        editor->updateParam(param);
        check(editor->selectedBoneId() == editor->boneRows().at(0).id,
              "returning to Move keeps the last clicked pose bone");
        check(editor->selectBone(rootId), "the root becomes the range-selection anchor");
        check(editor->selectBoneRange(childId), "Shift-selection selects the inclusive row range");
        check((editor->selectedBoneIds() == QVector<int>{rootId, childId}
              && editor->selectedBoneId() == childId),
              "the range keeps tree order and makes the clicked end primary");
        check(editor->selectBoneRange(rootId, true), "Ctrl+Shift extends the existing selection");
        check((editor->selectedBoneIds() == QVector<int>{childId, rootId}
              && editor->selectedBoneId() == rootId),
              "an additive range preserves prior order and the new primary");

        core::CameraInfo camera;
        camera.reset(QSize(100, 100), 1.0, QSize(100, 100), QPoint(0, 0));
        core::AbstractCursor cursor;
        const QMatrix4x4 targetMtx = owner->timeLine()->current().srt().worldCSRTMatrix();
        const QVector2D pressWorld =
            targetMtx.map(QVector3D(19.0f, 10.0f, 0.0f)).toVector2D();
        const QVector2D dragWorld =
            targetMtx.map(QVector3D(20.0f, 15.0f, 0.0f)).toVector2D();
        const QPointF pressPos = camera.toScreenPos(pressWorld).toPointF();
        const QPointF dragPos = camera.toScreenPos(dragWorld).toPointF();

        auto press = mouse(QEvent::MouseButtonPress, pressPos, Qt::LeftButton, Qt::LeftButton);
        cursor.setMousePress(&press, camera);
        check(editor->updateCursor(camera, cursor), "the press reaches the pose mode");
        check(editor->selectedBoneId() == childId, "the canvas press and outliner select the same bone");
        check(editor->selectedBoneIds().size() == 1,
              "a plain canvas press replaces the previous multi-selection");

        auto drag = mouse(QEvent::MouseMove, dragPos, Qt::NoButton, Qt::LeftButton);
        cursor.setMouseMove(&drag, camera);
        editor->updateCursor(camera, cursor);

        auto release = mouse(QEvent::MouseButtonRelease, dragPos, Qt::LeftButton, Qt::NoButton);
        cursor.setMouseRelease(&release, camera);
        editor->updateCursor(camera, cursor);
        check(editor->selectedBoneIds().size() == 1,
              "the pose selection survives release");

        const int slot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
        check(slot >= 0, "the drag creates a rotation channel on the child bone");
        const core::ChannelTrack* track =
            slot >= 0 ? skeleton.trackAtSlot(slot) : nullptr;
        const core::ChannelKey* key = track ? track->keyAt(0) : nullptr;
        check(key != nullptr, "the drag writes a key at the playhead");
        check(key && std::abs(key->value()) > 1e-4f, "the key carries a non-zero rotation");

        // Destroy the editor (and its scratch PoseKey) BEFORE the undo: the command
        // must not hold a Bone2* into that scratch.
        editor.reset();
        project.commandStack().undo();
        check(!track || !track->hasKey(0), "undo after the editor closed removes the key");
        project.commandStack().redo();
        check(track && track->hasKey(0), "redo after the editor closed restores the key");

        // The SCALE mode: drag the child's segment 10 px along its own axis. The
        // bone is 10 units long, so the gesture writes Scale X 2 and Scale Y 1 - two
        // channels in one command, and one undo takes both. The Move test's rotation
        // is removed first: this section measures the axis, and a rotated bone would
        // split a horizontal world drag between the two scale axes correctly but
        // unhelpfully (that decomposition is the mode's own rule, not this check's).
        if (auto* mutableTrack = slot >= 0 ? skeleton.trackAtSlot(slot) : nullptr) {
            mutableTrack->removeKey(0);
        }
        {
            auto scaleEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(scaleEditor->setTarget(owner), "the pose editor targets the rig for scaling");
            ctrl::PoseParam scaleParam;
            scaleParam.autoKey = true;
            scaleParam.mode = ctrl::PoseEditMode_Scale;
            scaleEditor->updateParam(scaleParam);

            const QPointF scalePress = camera.toScreenPos(targetMtx.map(QVector3D(19.0f, 10.0f, 0.0f)).toVector2D()).toPointF();
            const QPointF scaleDrag = camera.toScreenPos(targetMtx.map(QVector3D(29.0f, 10.0f, 0.0f)).toVector2D()).toPointF();
            core::AbstractCursor scaleCursor;
            auto scaleDown = mouse(QEvent::MouseButtonPress, scalePress, Qt::LeftButton, Qt::LeftButton);
            scaleCursor.setMousePress(&scaleDown, camera);
            check(scaleEditor->updateCursor(camera, scaleCursor), "the scale press reaches the mode");
            auto scaleMove = mouse(QEvent::MouseMove, scaleDrag, Qt::NoButton, Qt::LeftButton);
            scaleCursor.setMouseMove(&scaleMove, camera);
            scaleEditor->updateCursor(camera, scaleCursor);
            auto scaleUp = mouse(QEvent::MouseButtonRelease, scaleDrag, Qt::LeftButton, Qt::NoButton);
            scaleCursor.setMouseRelease(&scaleUp, camera);
            scaleEditor->updateCursor(camera, scaleCursor);

            const int xSlot = skeleton.slotFor(childId, core::Skeleton::Channel_ScaleX);
            const int ySlot = skeleton.slotFor(childId, core::Skeleton::Channel_ScaleY);
            check(xSlot >= 0 && ySlot >= 0, "the drag authors both scale channels");
            const core::ChannelKey* xKey = xSlot >= 0 ? skeleton.trackAtSlot(xSlot)->keyAt(0) : nullptr;
            const core::ChannelKey* yKey = ySlot >= 0 ? skeleton.trackAtSlot(ySlot)->keyAt(0) : nullptr;
            check(xKey && std::abs(xKey->value() - 2.0f) < 1e-3f,
                  "one bone length of drag doubles Scale X");
            check(yKey && std::abs(yKey->value() - 1.0f) < 1e-3f,
                  "a drag along the bone leaves Scale Y at one");

            project.commandStack().undo();
            check((xSlot < 0 || !skeleton.trackAtSlot(xSlot)->hasKey(0))
                  && (ySlot < 0 || !skeleton.trackAtSlot(ySlot)->hasKey(0)),
                  "one undo removes both scale channels");
            project.commandStack().redo();
            check(xSlot >= 0 && skeleton.trackAtSlot(xSlot)->hasKey(0)
                  && ySlot >= 0 && skeleton.trackAtSlot(ySlot)->hasKey(0),
                  "redo restores both scale channels");
        }

        // The TRANSLATE mode: drag the child 5 px along world X. The pose's
        // translate is parent-local; this child's frame is unrotated, so the local
        // delta is the same 5. Both Position channels are written as ONE command.
        {
            for (int channel : {int(core::Skeleton::Channel_ScaleX), int(core::Skeleton::Channel_ScaleY)}) {
                const int s = skeleton.slotFor(childId, channel);
                if (auto* t = s >= 0 ? skeleton.trackAtSlot(s) : nullptr) {
                    t->removeKey(0);
                }
            }

            auto moveEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(moveEditor->setTarget(owner), "the pose editor targets the rig for translation");
            ctrl::PoseParam moveParam;
            moveParam.autoKey = true;
            moveParam.mode = ctrl::PoseEditMode_Translate;
            moveEditor->updateParam(moveParam);

            const QPointF movePress = camera.toScreenPos(targetMtx.map(QVector3D(19.0f, 10.0f, 0.0f)).toVector2D()).toPointF();
            const QPointF moveDrag = camera.toScreenPos(targetMtx.map(QVector3D(24.0f, 10.0f, 0.0f)).toVector2D()).toPointF();
            core::AbstractCursor moveCursor;
            auto moveDown = mouse(QEvent::MouseButtonPress, movePress, Qt::LeftButton, Qt::LeftButton);
            moveCursor.setMousePress(&moveDown, camera);
            check(moveEditor->updateCursor(camera, moveCursor), "the translate press reaches the mode");
            auto moveMove = mouse(QEvent::MouseMove, moveDrag, Qt::NoButton, Qt::LeftButton);
            moveCursor.setMouseMove(&moveMove, camera);
            moveEditor->updateCursor(camera, moveCursor);
            auto moveUp = mouse(QEvent::MouseButtonRelease, moveDrag, Qt::LeftButton, Qt::NoButton);
            moveCursor.setMouseRelease(&moveUp, camera);
            moveEditor->updateCursor(camera, moveCursor);

            const int xSlot = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateX);
            const int ySlot = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateY);
            check(xSlot >= 0 && ySlot >= 0, "the drag authors both position channels");
            const core::ChannelKey* xKey = xSlot >= 0 ? skeleton.trackAtSlot(xSlot)->keyAt(0) : nullptr;
            const core::ChannelKey* yKey = ySlot >= 0 ? skeleton.trackAtSlot(ySlot)->keyAt(0) : nullptr;
            check(xKey && std::abs(xKey->value() - 5.0f) < 1e-3f,
                  "a 5 px world drag writes Position X 5");
            check(yKey && std::abs(yKey->value()) < 1e-3f, "a horizontal drag leaves Position Y at zero");

            core::PoseKey::Data moved;
            skeleton.samplePose(core::TimeInfo(), moved);
            const core::Bone2* movedChild = *moved.topBones().at(0)->children().at(0);
            check(std::abs(movedChild->worldPos().x() - 25.0f) < 1e-3f,
                  "the sampled pose moves the joint");
            check(std::abs(movedChild->worldPos().y() - 10.0f) < 1e-3f,
                  "the sampled pose does not move it across");

            project.commandStack().undo();
            check((xSlot < 0 || !skeleton.trackAtSlot(xSlot)->hasKey(0))
                  && (ySlot < 0 || !skeleton.trackAtSlot(ySlot)->hasKey(0)),
                  "one undo removes both position channels");
            project.commandStack().redo();
            check(xSlot >= 0 && skeleton.trackAtSlot(xSlot)->hasKey(0)
                  && ySlot >= 0 && skeleton.trackAtSlot(ySlot)->hasKey(0),
                  "redo restores both position channels");
        }

        // ---- multi-bone Pose transforms -----------------------------------------
        {
            // Ctrl-clicking the primary bone removes it and must not turn the
            // following motion into a drag of the remaining selection.
            auto cancelEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(cancelEditor->setTarget(owner), "the pose editor opens for selection cancellation");
            ctrl::PoseParam cancelParam;
            cancelParam.autoKey = true;
            cancelParam.mode = ctrl::PoseEditMode_Move;
            cancelEditor->updateParam(cancelParam);
            check(cancelEditor->selectBone(childId)
                  && cancelEditor->selectBone(rootId, true),
                  "two bones are selected before a Ctrl toggle");
            core::AbstractCursor cancelCursor;
            auto cancelDown = mouse(QEvent::MouseButtonPress, pressPos, Qt::LeftButton,
                                    Qt::LeftButton, Qt::ControlModifier);
            cancelCursor.setMousePress(&cancelDown, camera);
            cancelEditor->updateCursor(camera, cancelCursor);
            check((cancelEditor->selectedBoneIds() == QVector<int>{rootId}),
                  "Ctrl-click removes the pressed bone from the selection");
            auto cancelMove = mouse(QEvent::MouseMove, dragPos, Qt::NoButton,
                                    Qt::LeftButton, Qt::ControlModifier);
            cancelCursor.setMouseMove(&cancelMove, camera);
            cancelEditor->updateCursor(camera, cancelCursor);
            auto cancelUp = mouse(QEvent::MouseButtonRelease, dragPos, Qt::LeftButton,
                                  Qt::NoButton, Qt::ControlModifier);
            cancelCursor.setMouseRelease(&cancelUp, camera);
            cancelEditor->updateCursor(camera, cancelCursor);
            check((skeleton.slotFor(rootId, core::Skeleton::Channel_Rotate) < 0
                   || !skeleton.trackAtSlot(skeleton.slotFor(rootId, core::Skeleton::Channel_Rotate))->hasKey(0))
                  && (skeleton.slotFor(childId, core::Skeleton::Channel_Rotate) < 0
                      || !skeleton.trackAtSlot(skeleton.slotFor(childId, core::Skeleton::Channel_Rotate))->hasKey(0)),
                  "a deselection press cannot start a transform");
        }

        {
            // Clear only the earlier single-bone rotation; the command stack's top
            // is still the single-bone translation used by the IK checks below.
            const int oldRotateSlot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
            if (auto* oldRotate = oldRotateSlot >= 0 ? skeleton.trackAtSlot(oldRotateSlot) : nullptr) {
                oldRotate->removeKey(0);
            }
            auto multiEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(multiEditor->setTarget(owner), "the pose editor opens for a multi-bone rotate");
            ctrl::PoseParam multiParam;
            multiParam.autoKey = true;
            multiParam.mode = ctrl::PoseEditMode_Move;
            multiEditor->updateParam(multiParam);
            check(multiEditor->selectBone(rootId), "the root is selected in the outliner");
            core::AbstractCursor rotateCursor;
            auto rotateDown = mouse(QEvent::MouseButtonPress, pressPos, Qt::LeftButton,
                                    Qt::LeftButton, Qt::ControlModifier);
            rotateCursor.setMousePress(&rotateDown, camera);
            multiEditor->updateCursor(camera, rotateCursor);
            check((multiEditor->selectedBoneIds() == QVector<int>{rootId, childId}
                  && multiEditor->selectedBoneId() == childId),
                  "Ctrl-press adds the child and makes it primary");
            auto rotateMove = mouse(QEvent::MouseMove, dragPos, Qt::NoButton,
                                    Qt::LeftButton, Qt::ControlModifier);
            rotateCursor.setMouseMove(&rotateMove, camera);
            multiEditor->updateCursor(camera, rotateCursor);
            auto rotateUp = mouse(QEvent::MouseButtonRelease, dragPos, Qt::LeftButton,
                                  Qt::NoButton, Qt::ControlModifier);
            rotateCursor.setMouseRelease(&rotateUp, camera);
            multiEditor->updateCursor(camera, rotateCursor);

            const int rootSlot = skeleton.slotFor(rootId, core::Skeleton::Channel_Rotate);
            const int childSlot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
            const core::ChannelKey* rootKey = rootSlot >= 0
                ? skeleton.trackAtSlot(rootSlot)->keyAt(0) : nullptr;
            const core::ChannelKey* childKey = childSlot >= 0
                ? skeleton.trackAtSlot(childSlot)->keyAt(0) : nullptr;
            check(rootKey && childKey && std::abs(rootKey->value()) > 1.0e-4f,
                  "one rotate gesture authors both selected bones");
            check(rootKey && childKey
                  && std::abs(rootKey->value() - childKey->value()) < 1.0e-5f,
                  "both bones receive the same angular delta");
            check(multiEditor->selectedBoneIds().size() == 2,
                  "the multi-selection survives release");
            multiParam.mode = ctrl::PoseEditMode_Scale;
            multiEditor->updateParam(multiParam);
            check((multiEditor->selectedBoneIds() == QVector<int>{rootId, childId}
                  && multiEditor->selectedBoneId() == childId),
                  "and a mode rebuild preserves order and primary");

            project.commandStack().undo();
            check((rootSlot < 0 || !skeleton.trackAtSlot(rootSlot)->hasKey(0))
                  && (childSlot < 0 || !skeleton.trackAtSlot(childSlot)->hasKey(0)),
                  "one undo removes both bones' rotation keys");
            project.commandStack().redo();
            check(rootSlot >= 0 && childSlot >= 0
                  && skeleton.trackAtSlot(rootSlot)->hasKey(0)
                  && skeleton.trackAtSlot(childSlot)->hasKey(0),
                  "redo restores both rotation keys");
            project.commandStack().undo();
        }

        {
            auto moveEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(moveEditor->setTarget(owner), "the pose editor opens for a multi-bone move");
            ctrl::PoseParam moveParam;
            moveParam.autoKey = true;
            moveParam.mode = ctrl::PoseEditMode_Translate;
            moveEditor->updateParam(moveParam);
            check(moveEditor->selectBone(rootId), "the move starts with the root selected");
            const QPointF multiMoveDrag = camera.toScreenPos(
                targetMtx.map(QVector3D(24.0f, 13.0f, 0.0f)).toVector2D()
            ).toPointF();
            core::AbstractCursor moveCursor;
            auto moveDown = mouse(QEvent::MouseButtonPress, pressPos, Qt::LeftButton,
                                  Qt::LeftButton, Qt::ControlModifier);
            moveCursor.setMousePress(&moveDown, camera);
            moveEditor->updateCursor(camera, moveCursor);
            auto multiMove = mouse(QEvent::MouseMove, multiMoveDrag, Qt::NoButton,
                                   Qt::LeftButton, Qt::ControlModifier);
            moveCursor.setMouseMove(&multiMove, camera);
            moveEditor->updateCursor(camera, moveCursor);
            auto moveUp = mouse(QEvent::MouseButtonRelease, multiMoveDrag, Qt::LeftButton,
                                Qt::NoButton, Qt::ControlModifier);
            moveCursor.setMouseRelease(&moveUp, camera);
            moveEditor->updateCursor(camera, moveCursor);

            const int rootX = skeleton.slotFor(rootId, core::Skeleton::Channel_TranslateX);
            const int rootY = skeleton.slotFor(rootId, core::Skeleton::Channel_TranslateY);
            const int childX = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateX);
            const int childY = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateY);
            check(rootX >= 0 && rootY >= 0 && childX >= 0 && childY >= 0,
                  "one move gesture authors both bones' position channels");
            const core::ChannelKey* rootXKey = rootX >= 0 ? skeleton.trackAtSlot(rootX)->keyAt(0) : nullptr;
            const core::ChannelKey* rootYKey = rootY >= 0 ? skeleton.trackAtSlot(rootY)->keyAt(0) : nullptr;
            const core::ChannelKey* childXKey = childX >= 0 ? skeleton.trackAtSlot(childX)->keyAt(0) : nullptr;
            const core::ChannelKey* childYKey = childY >= 0 ? skeleton.trackAtSlot(childY)->keyAt(0) : nullptr;
            check(rootXKey && rootYKey
                  && std::abs(rootXKey->value() - 5.0f) < 1.0e-3f
                  && std::abs(rootYKey->value() - 3.0f) < 1.0e-3f,
                  "the root takes the world drag as its local translation");
            check(childXKey && childYKey
                  && std::abs(childXKey->value() - 5.0f) < 1.0e-3f
                  && std::abs(childYKey->value()) < 1.0e-3f,
                  "the selected child keeps its prior local offset instead of moving twice");

            core::PoseKey::Data movedTogether;
            skeleton.samplePose(core::TimeInfo(), movedTogether);
            const core::Bone2* movedRoot = movedTogether.topBones().at(0);
            const core::Bone2* movedChild = *movedRoot->children().at(0);
            check(std::abs(movedRoot->worldPos().x() - 15.0f) < 1.0e-3f
                  && std::abs(movedRoot->worldPos().y() - 13.0f) < 1.0e-3f
                  && std::abs(movedChild->worldPos().x() - 30.0f) < 1.0e-3f
                  && std::abs(movedChild->worldPos().y() - 13.0f) < 1.0e-3f,
                  "both selected origins receive exactly the same world displacement");

            project.commandStack().undo();
            check((rootX < 0 || !skeleton.trackAtSlot(rootX)->hasKey(0))
                  && (rootY < 0 || !skeleton.trackAtSlot(rootY)->hasKey(0))
                  && childX >= 0 && childY >= 0
                  && skeleton.trackAtSlot(childX)->keyAt(0)
                  && skeleton.trackAtSlot(childY)->keyAt(0)
                  && std::abs(skeleton.trackAtSlot(childX)->keyAt(0)->value() - 5.0f) < 1.0e-3f
                  && std::abs(skeleton.trackAtSlot(childY)->keyAt(0)->value()) < 1.0e-3f,
                  "one undo removes the root keys and restores the child's prior local offset");
            project.commandStack().redo();
            check(rootX >= 0 && rootY >= 0 && childX >= 0 && childY >= 0
                  && skeleton.trackAtSlot(rootX)->hasKey(0)
                  && skeleton.trackAtSlot(rootY)->hasKey(0)
                  && skeleton.trackAtSlot(childX)->hasKey(0)
                  && skeleton.trackAtSlot(childY)->hasKey(0),
                  "redo restores the whole multi-bone move");
            project.commandStack().undo();
        }

        {
            auto scaleEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(scaleEditor->setTarget(owner), "the pose editor opens for a multi-bone scale");
            ctrl::PoseParam scaleParam;
            scaleParam.autoKey = true;
            scaleParam.mode = ctrl::PoseEditMode_Scale;
            scaleEditor->updateParam(scaleParam);
            check(scaleEditor->selectBone(rootId), "the scale starts with the root selected");
            const QPointF multiScaleDrag = camera.toScreenPos(
                targetMtx.map(QVector3D(29.0f, 10.0f, 0.0f)).toVector2D()
            ).toPointF();
            core::AbstractCursor scaleCursor;
            auto scaleDown = mouse(QEvent::MouseButtonPress, pressPos, Qt::LeftButton,
                                   Qt::LeftButton, Qt::ControlModifier);
            scaleCursor.setMousePress(&scaleDown, camera);
            scaleEditor->updateCursor(camera, scaleCursor);
            auto multiScaleMove = mouse(QEvent::MouseMove, multiScaleDrag, Qt::NoButton,
                                        Qt::LeftButton, Qt::ControlModifier);
            scaleCursor.setMouseMove(&multiScaleMove, camera);
            scaleEditor->updateCursor(camera, scaleCursor);
            auto scaleUp = mouse(QEvent::MouseButtonRelease, multiScaleDrag, Qt::LeftButton,
                                 Qt::NoButton, Qt::ControlModifier);
            scaleCursor.setMouseRelease(&scaleUp, camera);
            scaleEditor->updateCursor(camera, scaleCursor);

            const int rootX = skeleton.slotFor(rootId, core::Skeleton::Channel_ScaleX);
            const int rootY = skeleton.slotFor(rootId, core::Skeleton::Channel_ScaleY);
            const int childX = skeleton.slotFor(childId, core::Skeleton::Channel_ScaleX);
            const int childY = skeleton.slotFor(childId, core::Skeleton::Channel_ScaleY);
            const core::ChannelKey* rootXKey = rootX >= 0 ? skeleton.trackAtSlot(rootX)->keyAt(0) : nullptr;
            const core::ChannelKey* rootYKey = rootY >= 0 ? skeleton.trackAtSlot(rootY)->keyAt(0) : nullptr;
            const core::ChannelKey* childXKey = childX >= 0 ? skeleton.trackAtSlot(childX)->keyAt(0) : nullptr;
            const core::ChannelKey* childYKey = childY >= 0 ? skeleton.trackAtSlot(childY)->keyAt(0) : nullptr;
            const float rootLength = std::sqrt(root->localPos().x() * root->localPos().x()
                                             + root->localPos().y() * root->localPos().y());
            check(rootXKey && childXKey
                  && std::abs(childXKey->value() - 2.0f) < 1.0e-3f
                  && std::abs(rootXKey->value() - (1.0f + 10.0f / rootLength)) < 1.0e-3f,
                  "the same drag scales each bone by its own rest length");
            check(rootYKey && childYKey
                  && std::abs(rootYKey->value() - 1.0f) < 1.0e-3f
                  && std::abs(childYKey->value() - 1.0f) < 1.0e-3f,
                  "an along-axis drag leaves both across scales unchanged");
            check(scaleEditor->selectedBoneIds().size() == 2,
                  "the scale selection survives release");

            project.commandStack().undo();
            check((rootX < 0 || !skeleton.trackAtSlot(rootX)->hasKey(0))
                  && (rootY < 0 || !skeleton.trackAtSlot(rootY)->hasKey(0))
                  && (childX < 0 || !skeleton.trackAtSlot(childX)->hasKey(0))
                  && (childY < 0 || !skeleton.trackAtSlot(childY)->hasKey(0)),
                  "one undo removes all four scale keys");
            project.commandStack().redo();
            check(rootX >= 0 && rootY >= 0 && childX >= 0 && childY >= 0
                  && skeleton.trackAtSlot(rootX)->hasKey(0)
                  && skeleton.trackAtSlot(rootY)->hasKey(0)
                  && skeleton.trackAtSlot(childX)->hasKey(0)
                  && skeleton.trackAtSlot(childY)->hasKey(0),
                  "redo restores the whole multi-bone scale");
            project.commandStack().undo();
        }

        // An IK-driven bone refuses an FK rotation gesture: the channel would be
        // overridden by the next solve, so the mode logs why and writes nothing.
        {
            auto* ikTarget = new core::Bone2();
            ikTarget->setWorldPos(QVector2D(10.0f, 30.0f), nullptr);
            skeleton.topBones().push_back(ikTarget);
            ikTarget->updateWorldTransform();
            child->setIkConstraint(ikTarget->boneId(), 2);
            check(skeleton.isIkDriven(childId), "the child is IK-driven for the gesture test");

            auto ikEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(ikEditor->setTarget(owner), "the pose editor targets the IK rig");
            ctrl::PoseParam ikParam;
            ikParam.autoKey = true;
            ikParam.mode = ctrl::PoseEditMode_Move;
            ikEditor->updateParam(ikParam);
            QString error;

            const int logsBefore = logger.logs.size();
            // The IK solve has already aimed the child at the target (vertical, from
            // the root's tail), so the press names the posed segment, not the FK one.
            const QPointF ikPress = camera.toScreenPos(targetMtx.map(QVector3D(10.0f, 20.0f, 0.0f)).toVector2D()).toPointF();
            const QPointF ikDrag = camera.toScreenPos(targetMtx.map(QVector3D(20.0f, 30.0f, 0.0f)).toVector2D()).toPointF();
            core::AbstractCursor ikCursor;
            auto ikDown = mouse(QEvent::MouseButtonPress, ikPress, Qt::LeftButton, Qt::LeftButton);
            ikCursor.setMousePress(&ikDown, camera);
            ikEditor->updateCursor(camera, ikCursor);
            auto ikMove = mouse(QEvent::MouseMove, ikDrag, Qt::NoButton, Qt::LeftButton);
            ikCursor.setMouseMove(&ikMove, camera);
            ikEditor->updateCursor(camera, ikCursor);
            auto ikUp = mouse(QEvent::MouseButtonRelease, ikDrag, Qt::LeftButton, Qt::NoButton);
            ikCursor.setMouseRelease(&ikUp, camera);
            ikEditor->updateCursor(camera, ikCursor);

            const int rotSlot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
            check(rotSlot < 0 || !skeleton.trackAtSlot(rotSlot)->hasKey(0),
                  "the IK-driven bone writes no rotation key");
            check(logger.logs.size() > logsBefore, "the refusal is reported");
            bool warned = false;
            for (const QString& log : logger.logs) {
                warned = warned || log.contains(QStringLiteral("driven by IK"));
            }
            check(warned, "the refusal names IK");
            check(ikEditor->setSelectedPoseChannel(core::Skeleton::Channel_IkWeight, 0.25f, &error),
                  "an IK effector exposes its animatable weight");
            const int weightSlot = skeleton.slotFor(childId, core::Skeleton::Channel_IkWeight);
            check(weightSlot >= 0 && skeleton.trackAtSlot(weightSlot)->keyAt(0)
                  && std::abs(skeleton.trackAtSlot(weightSlot)->keyAt(0)->value() - 0.25f) < 1e-4f,
                  "the precise IK weight writes a playhead key and value together");
            check(!ikEditor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.4f, &error),
                  "a partially driven effector still refuses an FK rotation write");
            check(ikEditor->setSelectedPoseChannel(core::Skeleton::Channel_IkWeight, 0.0f, &error)
                  && ikEditor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.4f, &error),
                  "zero IK weight releases the effector for exact FK authoring");
            const int authoredRotateSlot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
            if (auto* authoredRotate = authoredRotateSlot >= 0
                    ? skeleton.trackAtSlot(authoredRotateSlot) : nullptr) {
                authoredRotate->removeKey(0);
            }
            if (auto* authoredWeight = weightSlot >= 0
                    ? skeleton.trackAtSlot(weightSlot) : nullptr) {
                authoredWeight->removeKey(0);
                authoredWeight->setBaseValue(1.0f);
            }

            child->setIkConstraint(0, 0);
            check(!skeleton.isIkDriven(childId), "clearing the constraint releases the gesture");
        }

        // An IK-driven bone is a HANDLE: the Move gesture translates its constraint's
        // TARGET, not the effector. The effector's channels stay untouched and the
        // target's Position keys carry the drag.
        {
            auto* ikTarget = new core::Bone2();
            ikTarget->setWorldPos(QVector2D(10.0f, 30.0f), nullptr);
            skeleton.topBones().push_back(ikTarget);
            ikTarget->updateWorldTransform();
            child->setIkConstraint(ikTarget->boneId(), 2);
            const int ikTargetId = ikTarget->boneId();

            // The press lands on the posed effector's tail, computed from the same
            // channels the editor samples (the earlier translate/scale tests left
            // their keys in place).
            core::PoseKey::Data pressedPose;
            skeleton.samplePose(core::TimeInfo(), pressedPose);
            const core::Bone2* posedEffector = nullptr;
            for (core::Bone2::ConstIterator itr(pressedPose.topBones().at(0)); itr.hasNext();) {
                const core::Bone2* bone = itr.next();
                if (bone->boneId() == childId) {
                    posedEffector = bone;
                }
            }
            check(posedEffector != nullptr, "the IK-posed effector is in the sampled pose");

            auto handleEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(handleEditor->setTarget(owner), "the pose editor targets the IK handle rig");
            ctrl::PoseParam handleParam;
            handleParam.autoKey = true;
            handleParam.mode = ctrl::PoseEditMode_Translate;
            handleEditor->updateParam(handleParam);

            const QPointF handlePress = camera.toScreenPos(
                targetMtx.map(QVector3D(posedEffector->worldPos(), 0.0f)).toVector2D()
            ).toPointF();
            const QPointF handleDrag = handlePress + QPointF(0.0, 5.0);
            core::AbstractCursor handleCursor;
            auto handleDown = mouse(QEvent::MouseButtonPress, handlePress, Qt::LeftButton, Qt::LeftButton);
            handleCursor.setMousePress(&handleDown, camera);
            check(handleEditor->updateCursor(camera, handleCursor), "the handle press reaches the mode");
            auto handleMove = mouse(QEvent::MouseMove, handleDrag, Qt::NoButton, Qt::LeftButton);
            handleCursor.setMouseMove(&handleMove, camera);
            handleEditor->updateCursor(camera, handleCursor);
            auto handleUp = mouse(QEvent::MouseButtonRelease, handleDrag, Qt::LeftButton, Qt::NoButton);
            handleCursor.setMouseRelease(&handleUp, camera);
            handleEditor->updateCursor(camera, handleCursor);

            const int targetX = skeleton.slotFor(ikTargetId, core::Skeleton::Channel_TranslateX);
            const int targetY = skeleton.slotFor(ikTargetId, core::Skeleton::Channel_TranslateY);
            check(targetX >= 0 && targetY >= 0, "the handle drag keys the TARGET's position channels");
            const core::ChannelKey* targetXKey = targetX >= 0 ? skeleton.trackAtSlot(targetX)->keyAt(0) : nullptr;
            const core::ChannelKey* targetYKey = targetY >= 0 ? skeleton.trackAtSlot(targetY)->keyAt(0) : nullptr;
            check(targetYKey && std::abs(targetYKey->value() - 5.0f) < 1e-3f,
                  "the target moves by the drag's world delta");
            check(targetXKey && std::abs(targetXKey->value()) < 1e-3f,
                  "and not across it");

            // The effector's own Position channels were written by the earlier
            // translate test and must not be touched here.
            const int childX = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateX);
            const core::ChannelKey* childXKey = childX >= 0 ? skeleton.trackAtSlot(childX)->keyAt(0) : nullptr;
            check(childXKey && std::abs(childXKey->value() - 5.0f) < 1e-3f,
                  "the effector's own position channel is untouched");

            core::PoseKey::Data movedPose;
            skeleton.samplePose(core::TimeInfo(), movedPose);
            const core::Bone2* movedTarget = nullptr;
            for (core::Bone2::ConstIterator itr(movedPose.topBones().at(0)); itr.hasNext();) {
                const core::Bone2* bone = itr.next();
                if (bone->boneId() == ikTargetId) {
                    movedTarget = bone;
                }
            }
            for (core::Bone2::ConstIterator itr(movedPose.topBones().at(1)); itr.hasNext();) {
                const core::Bone2* bone = itr.next();
                if (bone->boneId() == ikTargetId) {
                    movedTarget = bone;
                }
            }
            // The target is a top bone of the rest rig; find its pose twin by id.
            if (!movedTarget) {
                for (core::Bone2* top : movedPose.topBones()) {
                    for (core::Bone2::ConstIterator itr(top); itr.hasNext();) {
                        const core::Bone2* bone = itr.next();
                        if (bone->boneId() == ikTargetId) {
                            movedTarget = bone;
                        }
                    }
                }
            }
            check(movedTarget && std::abs(movedTarget->worldPos().y() - 35.0f) < 1e-2f,
                  "the sampled target follows the drag");

            project.commandStack().undo();
            check((targetX < 0 || !skeleton.trackAtSlot(targetX)->hasKey(0))
                  && (targetY < 0 || !skeleton.trackAtSlot(targetY)->hasKey(0)),
                  "one undo removes the target's position keys");
            child->setIkConstraint(0, 0);
        }

        // ---- mixed IK/FK multi-selection ----------------------------------------
        {
            auto* fkSibling = new core::Bone2();
            fkSibling->setWorldPos(QVector2D(10.0f, 40.0f), root);
            root->children().pushBack(fkSibling);
            root->updateWorldTransform();
            const int siblingId = fkSibling->boneId();

            auto* mixTarget = new core::Bone2();
            mixTarget->setWorldPos(QVector2D(50.0f, 50.0f), nullptr);
            skeleton.topBones().push_back(mixTarget);
            mixTarget->updateWorldTransform();
            const int mixTargetId = mixTarget->boneId();
            child->setIkConstraint(mixTargetId, 2);

            auto mixedEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(mixedEditor->setTarget(owner), "the pose editor opens a mixed IK/FK selection");
            ctrl::PoseParam mixedParam;
            mixedParam.autoKey = true;
            mixedParam.mode = ctrl::PoseEditMode_Move;
            mixedEditor->updateParam(mixedParam);
            check(mixedEditor->selectBone(childId), "the IK effector is selected first");
            core::PoseKey::Data mixedPose;
            skeleton.samplePose(core::TimeInfo(), mixedPose);
            const core::Bone2* posedSibling = nullptr;
            for (core::Bone2* top : mixedPose.topBones()) {
                for (core::Bone2::Iterator itr(top); itr.hasNext();) {
                    core::Bone2* bone = itr.next();
                    if (bone->boneId() == siblingId) {
                        posedSibling = bone;
                    }
                }
            }
            check(posedSibling && posedSibling->parent(), "the FK sibling is present in the solved pose");
            const QVector2D siblingPressWorld = posedSibling && posedSibling->parent()
                ? posedSibling->parent()->worldPos() * 0.15f + posedSibling->worldPos() * 0.85f
                : QVector2D(10.0f, 30.0f);
            core::Linear2 siblingInverse;
            const bool siblingInverted = posedSibling && posedSibling->parent()
                && posedSibling->worldLinear().inverted(siblingInverse);
            const QVector2D expectedSiblingDelta = siblingInverted
                ? siblingInverse.map(QVector2D(5.0f, 3.0f)) : QVector2D(5.0f, 3.0f);
            const QPointF siblingPress = camera.toScreenPos(
                targetMtx.map(QVector3D(siblingPressWorld, 0.0f)).toVector2D()
            ).toPointF();
            const QPointF siblingDrag = camera.toScreenPos(
                targetMtx.map(QVector3D(siblingPressWorld + QVector2D(5.0f, 5.0f), 0.0f)).toVector2D()
            ).toPointF();
            core::AbstractCursor mixedCursor;
            auto mixedDown = mouse(QEvent::MouseButtonPress, siblingPress, Qt::LeftButton,
                                   Qt::LeftButton, Qt::ControlModifier);
            mixedCursor.setMousePress(&mixedDown, camera);
            mixedEditor->updateCursor(camera, mixedCursor);
            check((mixedEditor->selectedBoneIds() == QVector<int>{childId, siblingId}),
                  "Ctrl-press adds the FK sibling to the IK selection");
            bool mixedReachFlag = false;
            for (const auto& row : mixedEditor->boneRows()) {
                if (row.id == childId) {
                    mixedReachFlag = row.ikUnreachable;
                }
            }
            check(mixedReachFlag, "the Pose outliner flags the current unreachable IK target");
            auto mixedMove = mouse(QEvent::MouseMove, siblingDrag, Qt::NoButton,
                                   Qt::LeftButton, Qt::ControlModifier);
            mixedCursor.setMouseMove(&mixedMove, camera);
            mixedEditor->updateCursor(camera, mixedCursor);
            auto mixedUp = mouse(QEvent::MouseButtonRelease, siblingDrag, Qt::LeftButton,
                                 Qt::NoButton, Qt::ControlModifier);
            mixedCursor.setMouseRelease(&mixedUp, camera);
            mixedEditor->updateCursor(camera, mixedCursor);

            const int siblingRotate = skeleton.slotFor(siblingId, core::Skeleton::Channel_Rotate);
            const int childRotate = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
            check(siblingRotate >= 0 && skeleton.trackAtSlot(siblingRotate)->keyAt(0),
                  "the FK sibling receives the multi-bone rotation");
            check(childRotate < 0 || !skeleton.trackAtSlot(childRotate)->hasKey(0),
                  "the IK-driven selection member writes no overridden rotation");
            project.commandStack().undo();
            check(siblingRotate < 0 || !skeleton.trackAtSlot(siblingRotate)->hasKey(0),
                  "one undo removes the FK sibling's rotation");

            auto mixedMoveEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(mixedMoveEditor->setTarget(owner), "the pose editor reopens for mixed moving");
            ctrl::PoseParam mixedMoveParam;
            mixedMoveParam.autoKey = true;
            mixedMoveParam.mode = ctrl::PoseEditMode_Translate;
            mixedMoveEditor->updateParam(mixedMoveParam);
            check(mixedMoveEditor->selectBone(childId)
                  && mixedMoveEditor->selectBone(mixTargetId, true),
                  "the effector and its target are both selected");
            const QPointF mixedMoveDrag = camera.toScreenPos(
                targetMtx.map(QVector3D(siblingPressWorld + QVector2D(5.0f, 3.0f), 0.0f)).toVector2D()
            ).toPointF();
            core::AbstractCursor mixedMoveCursor;
            auto mixedMoveDown = mouse(QEvent::MouseButtonPress, siblingPress, Qt::LeftButton,
                                       Qt::LeftButton, Qt::ControlModifier);
            mixedMoveCursor.setMousePress(&mixedMoveDown, camera);
            mixedMoveEditor->updateCursor(camera, mixedMoveCursor);
            auto mixedMoveSample = mouse(QEvent::MouseMove, mixedMoveDrag, Qt::NoButton,
                                         Qt::LeftButton, Qt::ControlModifier);
            mixedMoveCursor.setMouseMove(&mixedMoveSample, camera);
            mixedMoveEditor->updateCursor(camera, mixedMoveCursor);
            auto mixedMoveUp = mouse(QEvent::MouseButtonRelease, mixedMoveDrag, Qt::LeftButton,
                                     Qt::NoButton, Qt::ControlModifier);
            mixedMoveCursor.setMouseRelease(&mixedMoveUp, camera);
            mixedMoveEditor->updateCursor(camera, mixedMoveCursor);

            const int targetX = skeleton.slotFor(mixTargetId, core::Skeleton::Channel_TranslateX);
            const int targetY = skeleton.slotFor(mixTargetId, core::Skeleton::Channel_TranslateY);
            const int siblingX = skeleton.slotFor(siblingId, core::Skeleton::Channel_TranslateX);
            const int siblingY = skeleton.slotFor(siblingId, core::Skeleton::Channel_TranslateY);
            check(targetX >= 0 && targetY >= 0 && siblingX >= 0 && siblingY >= 0,
                  "the effector resolves to its target and the target is deduplicated");
            const core::ChannelKey* targetXKey = targetX >= 0 ? skeleton.trackAtSlot(targetX)->keyAt(0) : nullptr;
            const core::ChannelKey* targetYKey = targetY >= 0 ? skeleton.trackAtSlot(targetY)->keyAt(0) : nullptr;
            const core::ChannelKey* siblingXKey = siblingX >= 0 ? skeleton.trackAtSlot(siblingX)->keyAt(0) : nullptr;
            const core::ChannelKey* siblingYKey = siblingY >= 0 ? skeleton.trackAtSlot(siblingY)->keyAt(0) : nullptr;
            check(targetXKey && targetYKey && siblingXKey && siblingYKey
                  && std::abs(targetXKey->value() - 5.0f) < 1.0e-3f
                  && std::abs(targetYKey->value() - 3.0f) < 1.0e-3f
                  && std::abs(siblingXKey->value() - expectedSiblingDelta.x()) < 1.0e-3f
                  && std::abs(siblingYKey->value() - expectedSiblingDelta.y()) < 1.0e-3f,
                  "the IK target takes the world delta and the FK sibling maps it through its parent frame");
            const int childX = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateX);
            check(childX >= 0 && skeleton.trackAtSlot(childX)->keyAt(0)
                  && std::abs(skeleton.trackAtSlot(childX)->keyAt(0)->value() - 5.0f) < 1.0e-3f,
                  "the effector's own position channel is not overwritten");
            project.commandStack().undo();
            check((targetX < 0 || !skeleton.trackAtSlot(targetX)->hasKey(0))
                  && (targetY < 0 || !skeleton.trackAtSlot(targetY)->hasKey(0))
                  && (siblingX < 0 || !skeleton.trackAtSlot(siblingX)->hasKey(0))
                  && (siblingY < 0 || !skeleton.trackAtSlot(siblingY)->hasKey(0)),
                  "one undo removes the resolved target and sibling channels");
            project.commandStack().redo();
            check(targetX >= 0 && targetY >= 0 && siblingX >= 0 && siblingY >= 0
                  && skeleton.trackAtSlot(targetX)->hasKey(0)
                  && skeleton.trackAtSlot(targetY)->hasKey(0)
                  && skeleton.trackAtSlot(siblingX)->hasKey(0)
                  && skeleton.trackAtSlot(siblingY)->hasKey(0),
                  "redo restores the whole mixed selection move");
            project.commandStack().undo();
            check(mixedMoveEditor->selectBone(childId) && !mixedMoveEditor->canCopyPose(),
                  "an IK-driven bone is not copied as an editable FK pose");
            child->setIkConstraint(0, 0);
        }

        // ---- selection-aware pose clipboard ------------------------------------
        {
            animator.setFrame(0);
            auto clipboardEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            ctrl::PoseParam clipboardParam;
            clipboardParam.autoKey = true;
            clipboardEditor->updateParam(clipboardParam);
            check(clipboardEditor->setTarget(owner), "the Pose editor opens for clipboard work");
            check(clipboardEditor->selectBone(childId), "a bone is selected for pose copy");
            check(clipboardEditor->canCopyPose() && !clipboardEditor->canPastePose(),
                  "copy is available before anything has been copied");
            QString error;
            check(clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.3f, &error)
                  && clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_TranslateX, 2.0f, &error)
                  && clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_TranslateY, -1.0f, &error)
                  && clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_ScaleX, 1.2f, &error)
                  && clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_ScaleY, 0.8f, &error),
                  "a known five-channel pose is authored");
            check(clipboardEditor->copyPose(&error) && clipboardEditor->canPastePose(),
                  "Copy pose captures the selected bone");
            check(clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.9f, &error)
                  && clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_TranslateX, 7.0f, &error)
                  && clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_TranslateY, 4.0f, &error)
                  && clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_ScaleX, 1.6f, &error)
                  && clipboardEditor->setSelectedPoseChannel(core::Skeleton::Channel_ScaleY, 0.6f, &error),
                  "the pose is changed before paste");
            check(clipboardEditor->pastePose(&error), "Paste pose writes the copied channels");
            const auto value = [&](int aChannel) {
                const int slot = skeleton.slotFor(childId, aChannel);
                const core::ChannelKey* key = slot >= 0 ? skeleton.trackAtSlot(slot)->keyAt(0) : nullptr;
                return key ? key->value() : 999.0f;
            };
            check(std::abs(value(core::Skeleton::Channel_Rotate) - 0.3f) < 1.0e-4f
                  && std::abs(value(core::Skeleton::Channel_TranslateX) - 2.0f) < 1.0e-4f
                  && std::abs(value(core::Skeleton::Channel_TranslateY) + 1.0f) < 1.0e-4f
                  && std::abs(value(core::Skeleton::Channel_ScaleX) - 1.2f) < 1.0e-4f
                  && std::abs(value(core::Skeleton::Channel_ScaleY) - 0.8f) < 1.0e-4f,
                  "all five copied values land together");
            project.commandStack().undo();
            check(std::abs(value(core::Skeleton::Channel_Rotate) - 0.9f) < 1.0e-4f
                  && std::abs(value(core::Skeleton::Channel_TranslateX) - 7.0f) < 1.0e-4f
                  && std::abs(value(core::Skeleton::Channel_TranslateY) - 4.0f) < 1.0e-4f
                  && std::abs(value(core::Skeleton::Channel_ScaleX) - 1.6f) < 1.0e-4f
                  && std::abs(value(core::Skeleton::Channel_ScaleY) - 0.6f) < 1.0e-4f,
                  "one undo restores the whole pre-paste pose");
            project.commandStack().redo();
            check(std::abs(value(core::Skeleton::Channel_Rotate) - 0.3f) < 1.0e-4f,
                  "redo restores the copied pose");
            check(clipboardEditor->selectBone(rootId)
                  && !clipboardEditor->canPastePose()
                  && !clipboardEditor->pastePose(&error),
                  "a selection with no matching copied bone refuses paste");
        }

        {
            auto wholeEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            ctrl::PoseParam wholeParam;
            wholeParam.autoKey = true;
            wholeEditor->updateParam(wholeParam);
            check(wholeEditor->setTarget(owner) && wholeEditor->canCopyPose(),
                  "with no bone selection the whole pose is copyable");
            QString error;
            check(wholeEditor->copyPose(&error) && wholeEditor->selectBone(childId),
                  "a whole-pose copy can then be pasted onto a selection");
            check(wholeEditor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.7f, &error),
                  "the selected bone is changed before the scoped paste");
            check(wholeEditor->pastePose(&error), "Paste applies only the selected matching bone");
            const int slot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
            check(slot >= 0 && skeleton.trackAtSlot(slot)->keyAt(0)
                  && std::abs(skeleton.trackAtSlot(slot)->keyAt(0)->value() - 0.3f) < 1.0e-4f,
                  "the whole-pose clipboard respects the current selection");
            project.commandStack().undo();
            check(slot >= 0 && std::abs(skeleton.trackAtSlot(slot)->keyAt(0)->value() - 0.7f) < 1.0e-4f,
                  "and the scoped paste is one undo step");
        }

        // ---- the named pose library ---------------------------------------------
        {
            auto presetEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(presetEditor->setTarget(owner), "the pose editor targets the rig for presets");
            check(presetEditor->targetHasRestRig(), "a rest rig has a pose library");

            QString error;
            check(presetEditor->savePosePreset(QStringLiteral("  Handle  "), &error),
                  "a pose is saved under its trimmed name");
            check(presetEditor->posePresetNames() == QStringList{QStringLiteral("Handle")},
                  "the library lists the pose");
            check(!presetEditor->savePosePreset(QStringLiteral("Handle"), &error),
                  "a duplicate name is refused");
            check(!error.isEmpty(), "and explained");

            const int xSlot = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateX);
            const float before = skeleton.trackAtSlot(xSlot)->keyAt(0)->value();
            skeleton.trackAtSlot(xSlot)->setKeyValue(0, before + 3.0f);

            check(presetEditor->applyPosePreset(0, &error), "the saved pose applies");
            check(std::abs(skeleton.trackAtSlot(xSlot)->keyAt(0)->value() - before) < 1e-4f,
                  "and restores the captured value");
            project.commandStack().undo();
            check(std::abs(skeleton.trackAtSlot(xSlot)->keyAt(0)->value() - (before + 3.0f)) < 1e-4f,
                  "one undo returns the edited value");
            project.commandStack().redo();
            check(std::abs(skeleton.trackAtSlot(xSlot)->keyAt(0)->value() - before) < 1e-4f,
                  "redo applies the pose again");

            // Update: change the animation, then replace the preset's values.
            skeleton.trackAtSlot(xSlot)->setKeyValue(0, 9.0f);
            check(presetEditor->updatePosePreset(0, &error), "the selected pose can be updated");
            skeleton.trackAtSlot(xSlot)->setKeyValue(0, 2.0f);
            check(presetEditor->applyPosePreset(0, &error), "the updated pose applies");
            check(std::abs(skeleton.trackAtSlot(xSlot)->keyAt(0)->value() - 9.0f) < 1e-4f,
                  "the updated capture is the value that applies");
            check(std::abs(skeleton.trackAtSlot(xSlot)->keyAt(0)->value()) > 0.0f,
                  "and it is not the pre-update capture");

            check(presetEditor->deletePosePreset(0, &error), "a pose can be deleted");
            check(presetEditor->posePresetNames().isEmpty(), "and leaves the library");
            project.commandStack().undo();
            check(presetEditor->posePresetNames() == QStringList{QStringLiteral("Handle")},
                  "undo restores the deleted pose");
            project.commandStack().redo();
            check(presetEditor->posePresetNames().isEmpty(), "redo deletes it again");
        }

        // ---- key whole pose: materialise every AUTHORED channel at the playhead ----
        {
            // A channel that spans the playhead: 0 at frame 0, 1 rad at frame 10.
            core::ChannelTrack& rotation = skeleton.ensureTrack(
                childId, core::Skeleton::Channel_Rotate
            );
            rotation.insertKey(0, 0.0f);
            rotation.insertKey(10, 1.0f);
            animator.setFrame(5);

            auto keyEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(keyEditor->setTarget(owner), "the pose editor targets the rig at frame 5");
            QString error;
            check(keyEditor->keyWholePose(&error), "key whole pose writes the authored channels");
            const core::ChannelKey* rotKey = rotation.keyAt(5);
            check(rotKey != nullptr, "the rotation channel gains a key at the playhead");
            check(rotKey && std::abs(rotKey->value() - 0.5f) < 1e-3f,
                  "the key carries the interpolated value");
            const int transSlot = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateX);
            const core::ChannelKey* transKey = transSlot >= 0 ? skeleton.trackAtSlot(transSlot)->keyAt(5) : nullptr;
            check(transKey != nullptr, "and every other authored channel is keyed too");

            project.commandStack().undo();
            check(!rotation.hasKey(5), "one undo removes the whole-pose keys");
            project.commandStack().redo();
            check(rotation.hasKey(5), "redo restores them");
            animator.setFrame(0);
        }

        // ---- reset pose: every authored channel returns to its rest value ----
        {
            animator.setFrame(5);
            auto resetEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(resetEditor->setTarget(owner), "the pose editor targets the rig for a reset");
            QString error;
            check(resetEditor->resetPoseAtPlayhead(&error), "reset pose writes the rest values");
            const int rotSlot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
            const int transSlot = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateX);
            const core::ChannelKey* rotKey = rotSlot >= 0 ? skeleton.trackAtSlot(rotSlot)->keyAt(5) : nullptr;
            const core::ChannelKey* transKey = transSlot >= 0 ? skeleton.trackAtSlot(transSlot)->keyAt(5) : nullptr;
            check(rotKey && std::abs(rotKey->value()) < 1e-4f, "the rotation is back at the rest value");
            check(transKey && std::abs(transKey->value()) < 1e-4f, "the position is back at zero");
            project.commandStack().undo();
            check(rotSlot >= 0 && skeleton.trackAtSlot(rotSlot)->keyAt(5)
                  && std::abs(skeleton.trackAtSlot(rotSlot)->keyAt(5)->value() - 0.5f) < 1e-3f,
                  "one undo restores the pre-reset rotation");
            project.commandStack().redo();
            check(rotSlot >= 0 && skeleton.trackAtSlot(rotSlot)->keyAt(5)
                  && std::abs(skeleton.trackAtSlot(rotSlot)->keyAt(5)->value()) < 1e-4f,
                  "redo resets it again");
            animator.setFrame(0);
        }

        // ---- rig variant: Pose writes the step-held switch at the playhead ----
        {
            core::BoneKey::Data wide = skeleton.rest();
            wide.topBones().at(0)->setWorldPos(QVector2D(110.0f, 10.0f), nullptr);
            wide.topBones().at(0)->updateWorldTransform();
            check(skeleton.insertVariant(1, QStringLiteral("Wide"), wide),
                  "a second rest variant is available to the Pose tool");
            animator.setFrame(7);
            auto variantEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(variantEditor->setTarget(owner), "the pose editor targets the variant rig");
            QStringList variantNames;
            variantNames << QStringLiteral("Base") << QStringLiteral("Wide");
            check(variantEditor->rigVariantNames() == variantNames,
                  "the Pose tool sees the named variants");
            check(variantEditor->currentRigVariant() == 0, "base is selected before a switch key");
            QString error;
            check(variantEditor->keyRigVariant(1, &error), "choosing a variant writes the switch key");
            check(skeleton.variantTrack().keyAt(7)
                  && skeleton.variantTrack().keyAt(7)->value() == float(skeleton.variantId(1)),
                  "the key carries the stable variant id at the playhead");
            check(variantEditor->currentRigVariant() == 1, "the panel follows the keyed variant");
            core::PoseKey::Data posed;
            skeleton.samplePose(project.currentTimeInfo(), posed);
            check(posed.topBones().at(0)->worldPos().x() == 110.0f,
                  "the sampled pose uses the selected rest geometry");

            project.commandStack().undo();
            check(!skeleton.variantTrack().hasKey(7), "one undo removes the switch key");
            check(variantEditor->currentRigVariant() == 0, "and the current variant returns to base");
            project.commandStack().redo();
            check(variantEditor->currentRigVariant() == 1, "redo restores the switch");
            check(!variantEditor->keyRigVariant(99, &error), "an absent variant is refused");
            animator.setFrame(0);
        }

        // ---- precise selected-bone channel fields ----------------------------
        {
            animator.setFrame(3);
            auto preciseEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            check(preciseEditor->setTarget(owner), "the pose editor targets the rig for precise fields");
            check(preciseEditor->selectBone(childId), "a bone is selected for precise editing");
            const auto initial = preciseEditor->selectedPoseChannels();
            check(initial.hasBone && initial.editable && initial.supportsTransform,
                  "the selected rest-rig bone exposes editable channels");
            const float previousRotate = initial.rotateDeg * 3.14159265f / 180.0f;
            QString error;
            check(preciseEditor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.6f, &error),
                  "a precise rotation writes an absolute channel value");
            const int rotSlot = skeleton.slotFor(childId, core::Skeleton::Channel_Rotate);
            check(rotSlot >= 0 && skeleton.trackAtSlot(rotSlot)->keyAt(3)
                      && std::abs(skeleton.trackAtSlot(rotSlot)->keyAt(3)->value() - 0.6f) < 1e-4f,
                  "the key carries the exact radians");
            check(preciseEditor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.8f, &error),
                  "a second scrub value rewrites the same edit");
            project.commandStack().undo();
            check(rotSlot >= 0 && !skeleton.trackAtSlot(rotSlot)->hasKey(3),
                  "one undo removes the newly authored rotation key");
            core::PoseKey::Data restored;
            skeleton.samplePose(project.currentTimeInfo(), restored);
            check(std::abs((**restored.topBones().at(0)->children().at(0)).rotate() - previousRotate) < 1e-4f,
                  "and the sampled pose returns to its previous value");
            project.commandStack().redo();
            check(rotSlot >= 0 && skeleton.trackAtSlot(rotSlot)->keyAt(3)
                      && std::abs(skeleton.trackAtSlot(rotSlot)->keyAt(3)->value() - 0.8f) < 1e-4f,
                  "redo restores the final field value");
            project.commandStack().undo();

            check(preciseEditor->setSelectedPoseChannel(core::Skeleton::Channel_TranslateX, 12.0f, &error),
                  "a precise Position X field writes its channel");
            const int posSlot = skeleton.slotFor(childId, core::Skeleton::Channel_TranslateX);
            check(posSlot >= 0 && skeleton.trackAtSlot(posSlot)->keyAt(3)
                      && std::abs(skeleton.trackAtSlot(posSlot)->keyAt(3)->value() - 12.0f) < 1e-4f,
                  "and the key carries the exact position");
            project.commandStack().undo();
            check(posSlot >= 0 && !skeleton.trackAtSlot(posSlot)->hasKey(3),
                  "one undo removes the newly authored position key");

            check(preciseEditor->setSelectedPoseChannel(core::Skeleton::Channel_ScaleX, 1.25f, &error),
                  "a precise Scale X field writes its channel");
            const int scaleSlot = skeleton.slotFor(childId, core::Skeleton::Channel_ScaleX);
            check(scaleSlot >= 0 && skeleton.trackAtSlot(scaleSlot)->keyAt(3)
                      && std::abs(skeleton.trackAtSlot(scaleSlot)->keyAt(3)->value() - 1.25f) < 1e-4f,
                  "and the key carries the exact scale");
            project.commandStack().undo();

            child->setIkConstraint(root->boneId(), 1);
            preciseEditor->updateEvent(ctrl::IEditor::EventType_TimeKey);
            const auto driven = preciseEditor->selectedPoseChannels();
            check(driven.ikDriven && !driven.editable,
                  "an IK-driven bone exposes read-only precise fields");
            check(!preciseEditor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.2f, &error)
                      && error.contains(QStringLiteral("IK")),
                  "and a direct channel write refuses with the IK reason");
            child->setIkConstraint(0, 0);
            animator.setFrame(0);
        }

        // ---- legacy PoseKey multi-bone rotation ---------------------------------
        {
            auto* legacyOwner = new core::FolderNode(QStringLiteral("legacy owner"));
            owner->children().pushBack(legacyOwner);
            auto* legacyBone = new core::BoneKey();
            auto* legacyRoot = new core::Bone2();
            legacyRoot->setWorldPos(QVector2D(10.0f, 10.0f), nullptr);
            legacyBone->data().topBones().push_back(legacyRoot);
            auto* legacyChild = new core::Bone2();
            legacyChild->setWorldPos(QVector2D(20.0f, 10.0f), legacyRoot);
            legacyRoot->children().pushBack(legacyChild);
            legacyRoot->updateWorldTransform();
            check(legacyOwner->timeLine()->adoptKey(core::TimeKeyType_Bone, 0, legacyBone),
                  "a legacy BoneKey is adopted for the compatibility gesture");
            auto* legacyPose = new core::PoseKey();
            legacyPose->data().createBonesBy(*legacyBone);
            check(legacyOwner->timeLine()->adoptKey(core::TimeKeyType_Pose, 0, legacyPose),
                  "and its PoseKey stays on the legacy renderer");
            const int legacyRootId = legacyRoot->boneId();
            const int legacyChildId = legacyChild->boneId();

            auto legacyEditor = std::make_unique<ctrl::PoseEditor>(project, logger);
            QString error;
            check(legacyEditor->setTarget(legacyOwner), "the Pose editor opens the legacy rig");
            check(!legacyEditor->canCopyPose() && !legacyEditor->copyPose(&error),
                  "legacy PoseKeys refuse pose clipboard writes rather than dropping channels");
            ctrl::PoseParam legacyParam;
            legacyParam.autoKey = true;
            legacyParam.mode = ctrl::PoseEditMode_Move;
            legacyEditor->updateParam(legacyParam);
            check(legacyEditor->selectBone(legacyRootId), "the legacy root is selected");
            core::AbstractCursor legacyCursor;
            auto legacyDown = mouse(QEvent::MouseButtonPress, pressPos, Qt::LeftButton,
                                    Qt::LeftButton, Qt::ControlModifier);
            legacyCursor.setMousePress(&legacyDown, camera);
            legacyEditor->updateCursor(camera, legacyCursor);
            auto legacyMove = mouse(QEvent::MouseMove, dragPos, Qt::NoButton,
                                    Qt::LeftButton, Qt::ControlModifier);
            legacyCursor.setMouseMove(&legacyMove, camera);
            legacyEditor->updateCursor(camera, legacyCursor);
            auto legacyUp = mouse(QEvent::MouseButtonRelease, dragPos, Qt::LeftButton,
                                  Qt::NoButton, Qt::ControlModifier);
            legacyCursor.setMouseRelease(&legacyUp, camera);
            legacyEditor->updateCursor(camera, legacyCursor);

            core::Bone2* posedLegacyRoot = legacyPose->data().topBones().at(0);
            core::Bone2* posedLegacyChild = *posedLegacyRoot->children().at(0);
            check(posedLegacyChild->boneId() == legacyChildId,
                  "the legacy pose shadow keeps the child bone identity");
            check(std::abs(posedLegacyRoot->rotate()) > 1.0e-4f
                  && std::abs(posedLegacyChild->rotate()) > 1.0e-4f
                  && std::abs(posedLegacyRoot->rotate() - posedLegacyChild->rotate()) < 1.0e-5f,
                  "one legacy gesture rotates both selected PoseKey bones");
            legacyEditor.reset();
            project.commandStack().undo();
            check(std::abs(posedLegacyRoot->rotate()) < 1.0e-6f
                  && std::abs(posedLegacyChild->rotate()) < 1.0e-6f,
                  "one undo restores both legacy bones after the editor closes");
            project.commandStack().redo();
            check(std::abs(posedLegacyRoot->rotate() - posedLegacyChild->rotate()) < 1.0e-5f
                  && std::abs(posedLegacyRoot->rotate()) > 1.0e-4f,
                  "redo restores both legacy rotations");
        }
    }
    void transformGizmoHandles() {
        NullAnimator animator;
        core::Project project(QString(), animator, nullptr);
        auto* owner = new core::FolderNode(QStringLiteral("owner"));
        project.objectTree().grabTopNode(owner);

        core::Skeleton& skeleton = owner->timeLine()->ensureSkeleton();
        skeleton.setBindFrame(0);
        auto* root = new core::Bone2();
        root->setWorldPos(QVector2D(80.0f, 150.0f), nullptr);
        root->updateWorldTransform();
        skeleton.topBones().push_back(root);
        auto* child = new core::Bone2();
        child->setWorldPos(QVector2D(120.0f, 150.0f), root);
        root->children().pushBack(child);
        root->updateWorldTransform();
        const int childId = child->boneId();

        TestLogger logger;
        auto editor = std::make_unique<ctrl::PoseEditor>(project, logger);
        check(editor->setTarget(owner), "the transform gizmo targets the rest rig");
        ctrl::PoseParam param;
        param.mode = ctrl::PoseEditMode_Transform;
        param.autoKey = false;
        editor->updateParam(param);
        check(editor->selectBone(childId), "the transform gizmo has a selected bone");

        core::CameraInfo camera;
        camera.reset(QSize(300, 300), 1.0, QSize(300, 300), QPoint(0, 0));
        core::AbstractCursor cursor;
        const auto send = [&](QEvent::Type aType, const QPointF& aPos,
                              Qt::MouseButton aButton, Qt::MouseButtons aButtons) {
            QMouseEvent event(aType, aPos, aPos, aPos, aButton, aButtons, Qt::NoModifier);
            if (aType == QEvent::MouseButtonPress) {
                cursor.setMousePress(&event, camera);
            } else if (aType == QEvent::MouseButtonRelease) {
                cursor.setMouseRelease(&event, camera);
            } else {
                cursor.setMouseMove(&event, camera);
            }
            editor->updateCursor(camera, cursor);
        };
        const auto drag = [&](const QPointF& aFrom, const QPointF& aTo) {
            send(QEvent::MouseButtonPress, aFrom, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseMove, aTo, Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, aTo, Qt::LeftButton, Qt::NoButton);
        };
        const auto sampled = [&](int aChannel) -> float {
            core::PoseKey::Data pose;
            skeleton.samplePose(project.currentTimeInfo(), pose);
            for (core::Bone2* top : pose.topBones()) {
                for (core::Bone2::ConstIterator itr(top); itr.hasNext();) {
                    const core::Bone2* bone = itr.next();
                    if (bone->boneId() != childId) continue;
                    if (aChannel == core::Skeleton::Channel_Rotate) return bone->rotate();
                    if (aChannel == core::Skeleton::Channel_TranslateX) return bone->translate().x();
                    if (aChannel == core::Skeleton::Channel_TranslateY) return bone->translate().y();
                    if (aChannel == core::Skeleton::Channel_ScaleX) return bone->scale().x();
                    if (aChannel == core::Skeleton::Channel_ScaleY) return bone->scale().y();
                }
            }
            return 999.0f;
        };

        // SRT knob above the gizmo box rotates about the selected bone pivot.
        const QMatrix4x4 targetMtx = owner->timeLine()->current().srt().worldCSRTMatrix();
        const auto screen = [&](const QVector2D& aWorld) {
            return camera.toScreenPos(
                targetMtx.map(QVector3D(aWorld, 0.0f)).toVector2D()).toPointF();
        };
        const QPointF pivot = screen(QVector2D(120.0f, 150.0f));
        drag(pivot + QPointF(0.0, -36.0), pivot + QPointF(36.0, 0.0));
        check(std::abs(std::abs(sampled(core::Skeleton::Channel_Rotate)) - 1.57f) < 0.25f,
              "the gizmo rotation handle writes the child rotation base");
        project.commandStack().undo();
        editor->updateEvent(ctrl::IEditor::EventType_TimeKey);

        // Empty interior of the SRT box translates without selecting a bone.
        const QPointF emptyInside = pivot + QPointF(-10.0, -9.0);
        send(QEvent::MouseMove, emptyInside, Qt::NoButton, Qt::NoButton);
        drag(emptyInside, emptyInside + QPointF(12.0, 4.0));
        const float tx = sampled(core::Skeleton::Channel_TranslateX);
        const float ty = sampled(core::Skeleton::Channel_TranslateY);
        check(std::abs(tx - 12.0f) < 0.5f && std::abs(ty - 4.0f) < 0.5f,
              QByteArray("the gizmo interior translates the selected bone (got ")
                  + QByteArray::number(tx) + ", " + QByteArray::number(ty) + ")");
        project.commandStack().undo();
        editor->updateEvent(ctrl::IEditor::EventType_TimeKey);

        // Top-right corner handle scales proportionally from the pivot.
        drag(pivot + QPointF(26.0, -18.0), pivot + QPointF(39.0, -27.0));
        check(std::abs(sampled(core::Skeleton::Channel_ScaleX) - 1.5f) < 0.1f
                  && std::abs(sampled(core::Skeleton::Channel_ScaleY) - 1.5f) < 0.1f,
              "the gizmo corner handle scales the selected bone");
        project.commandStack().undo();
        editor->updateEvent(ctrl::IEditor::EventType_TimeKey);
    }

};

QTEST_GUILESS_MAIN(TestPoseSkeletonEditor)
#include "pose_skeleton_editor.moc"
