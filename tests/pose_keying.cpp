// Global auto-key policy on the rest rig's per-bone channels.
//
// Off edits a never-keyed property's base value. On keys the playhead. An
// already-keyed property always keys, even with auto-key off. Position and Scale
// are two-component properties; authoring either component makes both animated.
//
// harness: Qt Test (QApplication, no window). One slot per policy: the file's six
// testX() functions were the old main's whole table.
#include <QApplication>
#include <QMouseEvent>
#include <QTest>
#include <cmath>
#include <cstdio>
#include <memory>

#include "XCAssert.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/ChannelKey.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/Skeleton.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyExpans.h"
#include "ctrl/PoseEditor.h"
#include "ctrl/PoseParam.h"
#include "ctrl/UILogger.h"
#include "gui/AudioPlaybackWidget.h"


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

#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what), __FILE__, __LINE__)

class TestAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(10); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

class TestLogger: public ctrl::UILogger {
public:
    void pushLog(const QString&, ctrl::UILogType) override {}
};

QMouseEvent mouse(QEvent::Type aType, const QPointF& aPos, Qt::MouseButton aButton,
                  Qt::MouseButtons aButtons,
                  Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
    return QMouseEvent(aType, aPos, aPos, aPos, aButton, aButtons, aModifiers);
}

struct Fixture {
    TestAnimator animator;
    core::Project project;
    core::FolderNode* owner = nullptr;
    core::Skeleton* skeleton = nullptr;
    core::Bone2* root = nullptr;
    core::Bone2* child = nullptr;
    int rootId = 0;
    int childId = 0;
    TestLogger logger;
    core::CameraInfo camera;
    QMatrix4x4 targetMtx;

    Fixture(): project(QString(), animator, nullptr) {
        owner = new core::FolderNode(QStringLiteral("owner"));
        project.objectTree().grabTopNode(owner);
        skeleton = &owner->timeLine()->ensureSkeleton();
        skeleton->setBindFrame(0);
        root = new core::Bone2();
        root->setWorldPos(QVector2D(10.0f, 10.0f), nullptr);
        root->updateWorldTransform();
        skeleton->topBones().push_back(root);
        child = new core::Bone2();
        child->setWorldPos(QVector2D(20.0f, 10.0f), root);
        root->children().pushBack(child);
        root->updateWorldTransform();
        rootId = root->boneId();
        childId = child->boneId();
        camera.reset(QSize(100, 100), 1.0, QSize(100, 100), QPoint(0, 0));
        targetMtx = owner->timeLine()->current().srt().worldCSRTMatrix();
    }

    core::ChannelTrack* track(int aBoneId, int aChannel) {
        const int slot = skeleton->slotFor(aBoneId, aChannel);
        return slot >= 0 ? skeleton->trackAtSlot(slot) : nullptr;
    }

    const core::ChannelTrack* track(int aBoneId, int aChannel) const {
        const int slot = skeleton->slotFor(aBoneId, aChannel);
        return slot >= 0 ? skeleton->trackAtSlot(slot) : nullptr;
    }

    float sampled(int aBoneId, int aChannel) const {
        core::PoseKey::Data pose;
        skeleton->samplePose(project.currentTimeInfo(), pose);
        for (core::Bone2* top : pose.topBones()) {
            for (core::Bone2::ConstIterator itr(top); itr.hasNext();) {
                const core::Bone2* bone = itr.next();
                if (bone->boneId() != aBoneId) continue;
                switch (aChannel) {
                case core::Skeleton::Channel_Rotate: return bone->rotate();
                case core::Skeleton::Channel_TranslateX: return bone->translate().x();
                case core::Skeleton::Channel_TranslateY: return bone->translate().y();
                case core::Skeleton::Channel_ScaleX: return bone->scale().x();
                case core::Skeleton::Channel_ScaleY: return bone->scale().y();
                default: break;
                }
            }
        }
        return 999.0f;
    }

    QPointF screen(const QVector2D& aWorld) const {
        return camera.toScreenPos(targetMtx.map(QVector3D(aWorld, 0.0f)).toVector2D()).toPointF();
    }

    void drag(ctrl::PoseEditor& aEditor, const QPointF& aPress, const QPointF& aDrag,
              Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
        core::AbstractCursor cursor;
        auto down = mouse(QEvent::MouseButtonPress, aPress, Qt::LeftButton, Qt::LeftButton, aModifiers);
        cursor.setMousePress(&down, camera);
        aEditor.updateCursor(camera, cursor);
        auto move = mouse(QEvent::MouseMove, aDrag, Qt::NoButton, Qt::LeftButton, aModifiers);
        cursor.setMouseMove(&move, camera);
        aEditor.updateCursor(camera, cursor);
        auto up = mouse(QEvent::MouseButtonRelease, aDrag, Qt::LeftButton, Qt::NoButton, aModifiers);
        cursor.setMouseRelease(&up, camera);
        aEditor.updateCursor(camera, cursor);
    }
};

void testPreciseStaticAndAutoKey() {
    Fixture f;
    auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
    ctrl::PoseParam param;
    editor->updateParam(param);
    check(editor->setTarget(f.owner) && editor->selectBone(f.childId),
          "a static bone is selected for precise editing");

    QString error;
    check(editor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.4f, &error),
          "auto-key off still edits a static rotation");
    core::ChannelTrack* rotation = f.track(f.childId, core::Skeleton::Channel_Rotate);
    check(rotation && rotation->keyCount() == 0 && std::abs(rotation->baseValue() - 0.4f) < 1e-6f,
          "the static rotation lands in the base value, not a key");
    check(std::abs(f.sampled(f.childId, core::Skeleton::Channel_Rotate) - 0.4f) < 1e-6f,
          "the sampled pose reads the authored base rotation");
    check(editor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.7f, &error),
          "a second scrub value rewrites the same edit");
    check(std::abs(rotation->baseValue() - 0.7f) < 1e-6f,
          "the final scrub value reaches the base track");

    f.project.commandStack().undo();
    check(f.track(f.childId, core::Skeleton::Channel_Rotate) == nullptr
          && std::abs(f.sampled(f.childId, core::Skeleton::Channel_Rotate)) < 1e-6f,
          "undo removes the newly authored static channel and restores the rest pose");
    f.project.commandStack().redo();
    rotation = f.track(f.childId, core::Skeleton::Channel_Rotate);
    check(rotation && rotation->keyCount() == 0 && std::abs(rotation->baseValue() - 0.7f) < 1e-6f,
          "redo restores the static base value without creating a key");

    param.autoKey = true;
    editor->updateParam(param);
    check(editor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 1.1f, &error),
          "auto-key on accepts the next precise edit");
    rotation = f.track(f.childId, core::Skeleton::Channel_Rotate);
    const core::ChannelKey* key = rotation ? rotation->keyAt(10) : nullptr;
    check(key && std::abs(key->value() - 1.1f) < 1e-6f,
          "auto-key creates the playhead key and writes its value together");
}

void testAnimatedPropertyKeysWithAutoKeyOff() {
    Fixture f;
    core::ChannelTrack& rotation = f.skeleton->ensureTrack(
        f.childId, core::Skeleton::Channel_Rotate
    );
    rotation.insertKey(0, 0.2f);
    auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
    ctrl::PoseParam param;
    editor->updateParam(param);
    check(editor->setTarget(f.owner) && editor->selectBone(f.childId),
          "an animated bone is selected");
    QString error;
    check(editor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.6f, &error),
          "an already-animated property accepts an edit with auto-key off");
    const core::ChannelKey* key = rotation.keyAt(10);
    check(key && std::abs(key->value() - 0.6f) < 1e-6f,
          "the edit creates a key at the playhead, not a competing base value");
    check(rotation.keyAt(0) && std::abs(rotation.keyAt(0)->value() - 0.2f) < 1e-6f,
          "the earlier animation key is unchanged");
    f.project.commandStack().undo();
    check(!rotation.hasKey(10) && rotation.keyAt(0),
          "undo removes only the new playhead key");
    f.project.commandStack().redo();
    check(rotation.keyAt(10) && std::abs(rotation.keyAt(10)->value() - 0.6f) < 1e-6f,
          "redo restores the keyed edit");
}

void testTwoComponentPropertyPolicy() {
    Fixture f;
    core::ChannelTrack& positionY = f.skeleton->ensureTrack(
        f.childId, core::Skeleton::Channel_TranslateY
    );
    positionY.insertKey(0, -1.0f);
    auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
    ctrl::PoseParam param;
    editor->updateParam(param);
    check(editor->setTarget(f.owner) && editor->selectBone(f.childId),
          "a bone with one keyed Position component is selected");
    QString error;
    check(editor->setSelectedPoseChannel(core::Skeleton::Channel_TranslateX, 3.0f, &error),
          "the other Position component accepts an edit");
    core::ChannelTrack* positionX = f.track(f.childId, core::Skeleton::Channel_TranslateX);
    const core::ChannelKey* key = positionX ? positionX->keyAt(10) : nullptr;
    check(key && std::abs(key->value() - 3.0f) < 1e-6f,
          "Position is animated when either X or Y has keys");
    check(std::abs(f.sampled(f.childId, core::Skeleton::Channel_TranslateY) + 1.0f) < 1e-6f,
          "the unauthored component still reads its existing animation");
}

void testCanvasModesAndMixedSelection() {
    {
        Fixture f;
        auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
        ctrl::PoseParam param;
        param.mode = ctrl::PoseEditMode_Translate;
        editor->updateParam(param);
        check(editor->setTarget(f.owner) && editor->selectBone(f.childId),
              "a static bone is selected for canvas translation");
        f.drag(*editor, f.screen(QVector2D(19.0f, 10.0f)), f.screen(QVector2D(24.0f, 10.0f)));
        core::ChannelTrack* x = f.track(f.childId, core::Skeleton::Channel_TranslateX);
        core::ChannelTrack* y = f.track(f.childId, core::Skeleton::Channel_TranslateY);
        check(x && x->keyCount() == 0 && std::abs(x->baseValue() - 5.0f) < 1e-4f
              && (!y || (y->keyCount() == 0 && std::abs(y->baseValue()) < 1e-4f)),
              "a static canvas Move edits both Position base values and authors no keys");
        check(std::abs(f.sampled(f.childId, core::Skeleton::Channel_TranslateX) - 5.0f) < 1e-4f,
              "the sampled joint follows the static Position base");
        f.project.commandStack().undo();
        check(!f.track(f.childId, core::Skeleton::Channel_TranslateX)
              && !f.track(f.childId, core::Skeleton::Channel_TranslateY),
              "one undo removes both static Position channels");
        f.project.commandStack().redo();
        check(f.track(f.childId, core::Skeleton::Channel_TranslateX)
              && std::abs(f.sampled(f.childId, core::Skeleton::Channel_TranslateX) - 5.0f) < 1e-4f,
              "redo restores the whole static translation");
    }
    {
        Fixture f;
        auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
        ctrl::PoseParam param;
        param.mode = ctrl::PoseEditMode_Scale;
        editor->updateParam(param);
        check(editor->setTarget(f.owner) && editor->selectBone(f.childId),
              "a static bone is selected for canvas scaling");
        f.drag(*editor, f.screen(QVector2D(19.0f, 10.0f)), f.screen(QVector2D(29.0f, 10.0f)));
        core::ChannelTrack* x = f.track(f.childId, core::Skeleton::Channel_ScaleX);
        core::ChannelTrack* y = f.track(f.childId, core::Skeleton::Channel_ScaleY);
        check(x && x->keyCount() == 0 && std::abs(x->baseValue() - 2.0f) < 1e-4f
              && (!y || (y->keyCount() == 0 && std::abs(y->baseValue() - 1.0f) < 1e-4f)),
              "a static canvas Scale edits both Scale base values and authors no keys");
    }
    {
        Fixture f;
        f.skeleton->ensureTrack(f.childId, core::Skeleton::Channel_Rotate).insertKey(0, 0.0f);
        auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
        ctrl::PoseParam param;
        param.mode = ctrl::PoseEditMode_Move;
        editor->updateParam(param);
        check(editor->setTarget(f.owner) && editor->selectBone(f.rootId),
              "a mixed static/animated selection starts with the static root");
        f.drag(*editor, f.screen(QVector2D(19.0f, 10.0f)), f.screen(QVector2D(20.0f, 15.0f)),
               Qt::ControlModifier);
        core::ChannelTrack* rootTrack = f.track(f.rootId, core::Skeleton::Channel_Rotate);
        core::ChannelTrack* childTrack = f.track(f.childId, core::Skeleton::Channel_Rotate);
        const core::ChannelKey* childKey = childTrack ? childTrack->keyAt(10) : nullptr;
        check(rootTrack && rootTrack->keyCount() == 0 && std::abs(rootTrack->baseValue()) > 1e-4f,
              "the never-keyed selected bone edits its static base rotation");
        check(childKey && std::abs(childKey->value()) > 1e-4f,
              "the already-animated selected bone gets a playhead key");
        check(std::abs(rootTrack->baseValue() - childKey->value()) < 1e-5f,
              "one gesture still gives both bones the same angular delta");
        f.project.commandStack().undo();
        check(!f.track(f.rootId, core::Skeleton::Channel_Rotate)
              && childTrack && !childTrack->hasKey(10) && childTrack->keyAt(0),
              "one undo restores the mixed static/keyed selection together");
        f.project.commandStack().redo();
        check(f.track(f.rootId, core::Skeleton::Channel_Rotate)
              && childTrack->keyAt(10),
              "redo restores both halves of the mixed edit");
    }
}

void testIkWeightKeying() {
    Fixture f;
    auto* target = new core::Bone2();
    target->setWorldPos(QVector2D(10.0f, 30.0f), nullptr);
    target->updateWorldTransform();
    f.skeleton->topBones().push_back(target);
    f.child->setIkConstraint(target->boneId(), 2);
    auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
    ctrl::PoseParam param;
    editor->updateParam(param);
    check(editor->setTarget(f.owner) && editor->selectBone(f.childId),
          "an IK effector is selected for weight editing");
    QString error;
    check(editor->setSelectedPoseChannel(core::Skeleton::Channel_IkWeight, 0.4f, &error),
          "auto-key off accepts a static IK weight edit");
    core::ChannelTrack* track = f.track(f.childId, core::Skeleton::Channel_IkWeight);
    check(track && track->keyCount() == 0 && std::abs(track->baseValue() - 0.4f) < 1e-6f,
          "a never-keyed IK weight edits its base value without creating a key");
    f.project.commandStack().undo();
    check(f.track(f.childId, core::Skeleton::Channel_IkWeight) == nullptr,
          "undo removes the newly authored static IK weight channel");
    param.autoKey = true;
    editor->updateParam(param);
    check(editor->setSelectedPoseChannel(core::Skeleton::Channel_IkWeight, 0.6f, &error),
          "auto-key on accepts the next IK weight edit");
    track = f.track(f.childId, core::Skeleton::Channel_IkWeight);
    const core::ChannelKey* key = track ? track->keyAt(10) : nullptr;
    check(key && std::abs(key->value() - 0.6f) < 1e-6f,
          "auto-key creates the IK weight key and writes its value together");
}

void testUnauthoredChannelsKeepTheirRestValues() {
    Fixture f;
    f.root->setRotate(0.35f);
    f.root->updateWorldTransform();
    f.skeleton->ensureTrack(f.rootId, core::Skeleton::Channel_TranslateX).setBaseValue(2.0f);
    check(std::abs(f.sampled(f.rootId, core::Skeleton::Channel_Rotate) - 0.35f) < 1e-6f,
          "authoring Position does not reset an unauthored rest rotation");
    f.skeleton->ensureTrack(f.rootId, core::Skeleton::Channel_Rotate).setBaseValue(0.6f);
    check(std::abs(f.sampled(f.rootId, core::Skeleton::Channel_TranslateX) - 2.0f) < 1e-6f,
          "authoring Rotation does not reset an unauthored Position base");
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestPoseKeying : public QObject {
    Q_OBJECT

private slots:
    void preciseStaticAndAutoKey() { testPreciseStaticAndAutoKey(); }
    void animatedPropertyKeysWithAutoKeyOff() { testAnimatedPropertyKeysWithAutoKeyOff(); }
    void twoComponentPropertyPolicy() { testTwoComponentPropertyPolicy(); }
    void canvasModesAndMixedSelection() { testCanvasModesAndMixedSelection(); }
    void ikWeightKeying() { testIkWeightKeying(); }
    void unauthoredChannelsKeepTheirRestValues() { testUnauthoredChannelsKeepTheirRestValues(); }
};

QTEST_GUILESS_MAIN(TestPoseKeying)

#include "pose_keying.moc"
