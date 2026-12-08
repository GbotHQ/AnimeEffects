// Persistent bone visibility/lock: stable-id rig state, historical block
// compatibility, outliner projection, edit protection and canvas/render behavior.
//
// harness: Qt Test (QApplication: the outliners are Qt widgets). One slot per
// contract: the file's seven testX() functions were the old main's whole table.
#include <QApplication>
#include <QColor>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QVersionNumber>
#include <cmath>
#include <QTest>
#include <cstdio>
#include <memory>
#include <sstream>

#include "XCAssert.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/Deserializer.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/RenderInfo.h"
#include "core/Serializer.h"
#include "core/Skeleton.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyExpans.h"
#include "ctrl/BoneEditor.h"
#include "ctrl/BoneParam.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/PoseEditor.h"
#include "ctrl/PoseParam.h"
#include "ctrl/UILogger.h"
#include "ctrl/bone/bone_Focuser.h"
#include "ctrl/bone/bone_Renderer.h"
#include "gl/DeviceInfo.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/theme/Colors.h"
#include "util/IProgressReporter.h"
#include "util/StreamWriter.h"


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

bool isUniform(const QImage& aImage, const QColor& aColor) {
    for (int y = 0; y < aImage.height(); ++y) {
        for (int x = 0; x < aImage.width(); ++x) {
            if (aImage.pixel(x, y) != aColor.rgb()) return false;
        }
    }
    return true;
}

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

class NullReporter: public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

gl::DeviceInfo makeDeviceInfo() {
    gl::DeviceInfo device;
    device.vender = "test";
    device.renderer = "test";
    device.version = "5";
    device.maxTextureSize = 16384;
    device.maxRenderBufferSize = 16384;
    return device;
}

struct Fixture {
    NullAnimator animator;
    core::Project project;
    core::FolderNode* owner = nullptr;
    core::Skeleton* skeleton = nullptr;
    core::Bone2* root = nullptr;
    core::Bone2* child = nullptr;
    int rootId = 0;
    int childId = 0;
    TestLogger logger;
    NullStyle style;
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
        child->setWorldPos(QVector2D(30.0f, 10.0f), root);
        root->children().pushBack(child);
        root->updateWorldTransform();
        rootId = root->boneId();
        childId = child->boneId();
        camera.reset(QSize(100, 100), 1.0, QSize(100, 100), QPoint(0, 0));
        targetMtx = owner->timeLine()->current().srt().worldCSRTMatrix();
    }

    QPointF screen(const QVector2D& aWorld) const {
        return camera.toScreenPos(targetMtx.map(QVector3D(aWorld, 0.0f)).toVector2D()).toPointF();
    }
};

std::unique_ptr<core::Skeleton> roundTrip(const core::Skeleton& aSkeleton, bool* aOk) {
    std::stringstream stream;
    util::StreamWriter writer(stream);
    core::Serializer out(writer);
    const bool written = aSkeleton.serialize(out);
    const std::string bytes = stream.str();
    std::istringstream input(bytes);
    util::LEStreamReader reader(input);
    core::Deserializer::IDSolverType solver;
    static gl::DeviceInfo device = makeDeviceInfo();
    NullReporter reporter;
    core::Deserializer in(reader, solver, bytes.size(), QVersionNumber(0, 28),
                          device, reporter, 0);
    auto loaded = std::make_unique<core::Skeleton>();
    const bool read = loaded->deserialize(in);
    const bool solved = solver.solve();
    *aOk = written && read && solved && in.checkStream() && in.remainingBytes() == 0;
    return loaded;
}

void testCoreStateAndRoundTrip() {
    Fixture f;
    check(!f.root->isHidden() && !f.child->isLocked(),
          "old and fresh rigs default to visible and unlocked");
    core::Skeleton::BoneDisplayState rootState;
    rootState.hidden = true;
    f.skeleton->setBoneDisplayState(f.rootId, rootState);
    core::Skeleton::BoneDisplayState childState;
    childState.locked = true;
    f.skeleton->setBoneDisplayState(f.childId, childState);
    check(f.root->isHidden() && f.child->isHidden() && f.child->isLocked(),
          "a hidden parent projects effective hidden state onto its subtree");

    core::PoseKey::Data pose;
    core::TimeInfo time;
    time.frame = core::Frame(0);
    time.frameRange = util::Range(0, 24);
    f.skeleton->samplePose(time, pose);
    check(pose.topBones().at(0)->isHidden()
          && (*pose.topBones().at(0)->children().at(0))->isHidden()
          && (*pose.topBones().at(0)->children().at(0))->isLocked(),
          "sampled pose shadows carry the same display state");

    bool ok = false;
    auto loaded = roundTrip(*f.skeleton, &ok);
    check(ok, "the current skeleton block reads to its exact end");
    check(loaded->boneDisplayState(f.rootId).hidden
          && loaded->boneDisplayState(f.childId).locked,
          "visibility and lock survive the project block round trip");
    check(loaded->findBone(f.rootId)->isHidden()
          && loaded->findBone(f.childId)->isHidden()
          && loaded->findBone(f.childId)->isLocked(),
          "loaded rest bones receive the projected state");

    core::Skeleton copied;
    copied.copyFrom(*f.skeleton);
    check(copied.boneDisplayState(f.rootId).hidden
          && copied.findBone(f.childId)->isLocked(),
          "duplicating a rig copies display state independently");
    copied.setBoneDisplayState(f.childId, core::Skeleton::BoneDisplayState());
    check(f.skeleton->boneDisplayState(f.childId).locked,
          "editing the duplicate does not reach the source rig");

    core::BoneKey::Data wide = f.skeleton->rest();
    wide.topBones().at(0)->setWorldPos(QVector2D(50.0f, 10.0f), nullptr);
    wide.topBones().at(0)->updateWorldTransform();
    check(f.skeleton->insertVariant(1, QStringLiteral("Wide"), wide),
          "a second rest variant is available");
    check(f.skeleton->setAuthoringVariant(1)
          && f.skeleton->findBone(f.childId)->isHidden()
          && f.skeleton->findBone(f.childId)->isLocked(),
          "stable-id display state is shared by every rest variant");
    auto* variantOnly = new core::Bone2();
    variantOnly->setWorldPos(QVector2D(90.0f, 10.0f), nullptr);
    f.skeleton->topBones().push_back(variantOnly);
    variantOnly->updateWorldTransform();
    core::Skeleton::BoneDisplayState variantState;
    variantState.hidden = true;
    variantState.locked = true;
    f.skeleton->setBoneDisplayState(variantOnly->boneId(), variantState);
    check(f.skeleton->setAuthoringVariant(0),
          "authoring can return to a variant without the topology-specific bone");
    check(f.skeleton->hiddenBoneIds().contains(variantOnly->boneId())
          && f.skeleton->lockedBoneIds().contains(variantOnly->boneId()),
          "bulk display queries include stable ids absent from the open variant");
    f.skeleton->setBoneDisplayState(variantOnly->boneId(), core::Skeleton::BoneDisplayState());
    check(!f.skeleton->hiddenBoneIds().contains(variantOnly->boneId()),
          "a topology-specific display state can be cleared from another variant");
}

void testBoneEditorCommandsAndProtection() {
    Fixture f;
    ctrl::BoneEditor editor(f.project, f.style, f.logger);
    check(editor.setTarget(f.owner) && editor.selectBone(f.childId),
          "the Bone editor selects a bone for display commands");
    QString error;
    check(editor.setBoneLocked(f.childId, true, &error), "the outliner can lock a bone");
    auto rows = editor.boneRows();
    check(rows.size() == 2 && rows.at(1).locked && rows.at(1).displayEditable,
          "the outliner row publishes lock state");
    check(!editor.setBoneWorldPosition(40.0f, 10.0f, &error)
          && error.contains(QStringLiteral("locked")),
          "a locked bone refuses precise rest movement");
    check(!editor.renameBone(f.childId, QStringLiteral("Locked"), &error),
          "a locked bone refuses renaming");
    f.project.commandStack().undo();
    check(!editor.boneRows().at(1).locked,
          "undo restores the unlocked outliner state");
    check(editor.setBoneWorldPosition(40.0f, 10.0f, &error),
          "unlocking restores precise rest editing");
    f.project.commandStack().undo();

    check(editor.setBoneHidden(f.childId, true, &error)
          && editor.setBoneHidden(f.rootId, true, &error),
          "a bone and then its parent can be hidden");
    rows = editor.boneRows();
    check(rows.at(0).hidden && !rows.at(0).hiddenByAncestor
          && rows.at(1).hiddenByAncestor,
          "the outliner distinguishes own and inherited hidden state");
    check(!editor.setBoneLocalAngle(10.0f, &error) && error.contains(QStringLiteral("hidden")),
          "an effectively hidden bone refuses rest edits");
    f.project.commandStack().undo();
    rows = editor.boneRows();
    check(!rows.at(0).hidden && rows.at(1).hidden,
          "undoing the parent hide reveals the still-hidden child");
    f.project.commandStack().redo();
    check(editor.showAllBones(&error), "Show all restores every hidden bone in one command");
    rows = editor.boneRows();
    check(!rows.at(0).hidden && !rows.at(1).hidden && !rows.at(1).hiddenByAncestor,
          "Show all clears own and inherited hidden state");
    f.project.commandStack().undo();
    rows = editor.boneRows();
    check(rows.at(0).hidden && rows.at(1).hiddenByAncestor,
          "one undo restores the whole hidden set");
    f.project.commandStack().redo();
    check(!editor.boneRows().at(0).hidden && !editor.boneRows().at(1).hidden,
          "redo restores Show all");
    check(editor.setBoneLocked(f.childId, true, &error)
          && editor.setBoneLocked(f.rootId, true, &error),
          "two bones can be locked for the bulk action");
    check(editor.unlockAllBones(&error)
          && !editor.boneRows().at(0).locked && !editor.boneRows().at(1).locked,
          "Unlock all clears every locked bone in one command");
    f.project.commandStack().undo();
    check(editor.boneRows().at(0).locked && editor.boneRows().at(1).locked,
          "one undo restores the whole locked set");
    f.project.commandStack().redo();
    check(!editor.boneRows().at(0).locked && !editor.boneRows().at(1).locked,
          "redo restores Unlock all");
}

void testPoseEditorProtection() {
    Fixture f;
    auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
    ctrl::PoseParam param;
    param.mode = ctrl::PoseEditMode_Move;
    param.autoKey = true;
    editor->updateParam(param);
    check(editor->setTarget(f.owner) && editor->selectBone(f.childId),
          "the Pose editor selects a bone for display commands");
    QString error;
    check(editor->setBoneLocked(f.childId, true, &error), "Pose can lock a bone");
    check(!editor->selectedPoseChannels().editable && editor->selectedPoseChannels().locked,
          "the precise Pose fields become read-only for a locked bone");
    check(!editor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.5f, &error)
          && error.contains(QStringLiteral("locked")),
          "a locked Pose bone refuses a channel write");

    core::AbstractCursor cursor;
    auto down = QMouseEvent(QEvent::MouseButtonPress, f.screen(QVector2D(29.0f, 10.0f)),
                            f.screen(QVector2D(29.0f, 10.0f)), Qt::LeftButton,
                            Qt::LeftButton, Qt::NoModifier);
    cursor.setMousePress(&down, f.camera);
    editor->updateCursor(f.camera, cursor);
    auto move = QMouseEvent(QEvent::MouseMove, f.screen(QVector2D(30.0f, 15.0f)),
                            f.screen(QVector2D(30.0f, 15.0f)), Qt::NoButton,
                            Qt::LeftButton, Qt::NoModifier);
    cursor.setMouseMove(&move, f.camera);
    editor->updateCursor(f.camera, cursor);
    auto up = QMouseEvent(QEvent::MouseButtonRelease, f.screen(QVector2D(30.0f, 15.0f)),
                          f.screen(QVector2D(30.0f, 15.0f)), Qt::LeftButton,
                          Qt::NoButton, Qt::NoModifier);
    cursor.setMouseRelease(&up, f.camera);
    editor->updateCursor(f.camera, cursor);
    check(f.skeleton->slotFor(f.childId, core::Skeleton::Channel_Rotate) < 0,
          "the canvas cannot pick or transform a locked bone");

    check(editor->selectBone(f.childId), "the outliner reselects the locked bone");
    f.project.commandStack().undo();
    check(editor->selectedPoseChannels().editable
          && editor->setSelectedPoseChannel(core::Skeleton::Channel_Rotate, 0.5f, &error),
          "undoing the lock restores Pose channel editing");
    check(editor->setBoneHidden(f.childId, true, &error)
          && !editor->selectedPoseChannels().editable
          && editor->selectedPoseChannels().hidden,
          "hiding the selected bone also makes its Pose fields read-only");
}

void testFocusAndRender() {
    Fixture f;
    ctrl::bone::Focuser focuser;
    focuser.setTopBones(f.skeleton->topBones());
    focuser.setFocusConnector(true);
    focuser.setTargetMatrix(QMatrix4x4());
    const QVector2D childPoint(f.screen(QVector2D(30.0f, 10.0f)));
    check(focuser.update(f.camera, childPoint) == f.child,
          "a visible unlocked bone is canvas-focusable");
    f.skeleton->setBoneDisplayState(f.childId, {false, true});
    check(focuser.update(f.camera, childPoint) == nullptr,
          "a locked bone is not canvas-focusable");
    f.skeleton->setBoneDisplayState(f.childId, {true, false});
    check(focuser.update(f.camera, childPoint) == nullptr,
          "a hidden bone is not canvas-focusable");
    f.skeleton->setBoneDisplayState(f.childId, {false, false});

    theme::Colors::activate(true, theme::kDefaultAccent);
    core::RenderInfo info;
    info.camera = f.camera;
    const QColor background(32, 32, 32);
    QImage visible(100, 100, QImage::Format_ARGB32_Premultiplied);
    visible.fill(background);
    {
        QPainter painter(&visible);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.renderBones(f.skeleton->topBones());
    }
    f.skeleton->setBoneDisplayState(f.childId, {false, false});
    f.skeleton->setBoneDisplayState(f.rootId, {true, false});
    QImage hiddenRoot(100, 100, QImage::Format_ARGB32_Premultiplied);
    hiddenRoot.fill(background);
    {
        QPainter painter(&hiddenRoot);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.renderBones(f.skeleton->topBones());
    }
    check(isUniform(hiddenRoot, background),
          "a hidden root removes its whole rig overlay");
    f.skeleton->setBoneDisplayState(f.rootId, {false, false});
    f.skeleton->setBoneDisplayState(f.childId, {true, false});
    QImage hiddenChild(100, 100, QImage::Format_ARGB32_Premultiplied);
    hiddenChild.fill(background);
    {
        QPainter painter(&hiddenChild);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.renderBones(f.skeleton->topBones());
    }
    check(hiddenChild != hiddenRoot && hiddenChild != visible,
          "hiding one bone removes only that branch of the overlay");
}

void testHideUnselected() {
    {
        Fixture f;
        ctrl::BoneEditor editor(f.project, f.style, f.logger);
        check(editor.setTarget(f.owner) && editor.selectBone(f.childId),
              "Bone mode selects one bone to isolate");
        QString error;
        check(editor.hideUnselectedBones(&error)
              && f.skeleton->boneDisplayState(f.rootId).hidden
              && !f.skeleton->boneDisplayState(f.childId).hidden,
              "the selected child stays visible while its parent is hidden");
    }
    {
        Fixture f;
        ctrl::BoneEditor editor(f.project, f.style, f.logger);
        check(editor.setTarget(f.owner) && editor.selectBone(f.rootId),
              "Bone mode selects the root to isolate");
        QString error;
        check(editor.hideUnselectedBones(&error)
              && !f.skeleton->boneDisplayState(f.rootId).hidden
              && f.skeleton->boneDisplayState(f.childId).hidden,
              "Hide unselected hides every other stable bone id");
        f.project.commandStack().undo();
        check(!f.skeleton->boneDisplayState(f.childId).hidden,
              "one undo restores the whole hidden set");
    }
    {
        Fixture f;
        auto* control = new core::Bone2();
        control->setWorldPos(QVector2D(10.0f, 50.0f), nullptr);
        control->updateWorldTransform();
        f.skeleton->topBones().push_back(control);
        auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
        check(editor->setTarget(f.owner) && editor->selectBone(f.rootId)
              && editor->selectBone(f.childId, true),
              "Pose mode builds an ordered two-bone selection");
        QString error;
        check(editor->hideUnselectedBones(&error)
              && !f.skeleton->boneDisplayState(f.rootId).hidden
              && !f.skeleton->boneDisplayState(f.childId).hidden
              && f.skeleton->boneDisplayState(control->boneId()).hidden,
              "Pose Hide unselected preserves the whole multi-selection");
        f.project.commandStack().undo();
        check(!f.skeleton->boneDisplayState(control->boneId()).hidden,
              "one undo restores the Pose hidden set");
    }
}

void testCommandsOutliveEditor() {
    {
        Fixture f;
        {
            ctrl::BoneEditor editor(f.project, f.style, f.logger);
            check(editor.setTarget(f.owner) && editor.selectBone(f.childId),
                  "a short-lived Bone editor authors a display command");
            QString error;
            check(editor.setBoneHidden(f.childId, true, &error),
                  "the display command executes before the editor is destroyed");
        }
        check(f.skeleton->boneDisplayState(f.childId).hidden,
              "the display command survives its editor");
        f.project.commandStack().undo();
        check(!f.skeleton->boneDisplayState(f.childId).hidden,
              "undo after BoneEditor destruction still replays the display command");
        f.project.commandStack().redo();
        check(f.skeleton->boneDisplayState(f.childId).hidden,
              "redo after BoneEditor destruction still replays the display command");
    }
    {
        Fixture f;
        {
            ctrl::BoneEditor editor(f.project, f.style, f.logger);
            check(editor.setTarget(f.owner), "a short-lived Bone editor opens the rig");
            QString error;
            check(editor.duplicateRigVariant(&error),
                  "a variant-library command carries an editor listener");
        }
        check(f.skeleton->variantCount() == 2,
              "the variant command survives its editor");
        f.project.commandStack().undo();
        check(f.skeleton->variantCount() == 1,
              "undo after BoneEditor destruction still replays the variant command");
        f.project.commandStack().redo();
        check(f.skeleton->variantCount() == 2,
              "redo after BoneEditor destruction still replays the variant command");
    }
    {
        Fixture f;
        {
            auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
            check(editor->setTarget(f.owner) && editor->selectBone(f.childId),
                  "a short-lived Pose editor authors a display command");
            QString error;
            check(editor->setBoneLocked(f.childId, true, &error),
                  "the Pose display command executes before editor destruction");
        }
        check(f.skeleton->boneDisplayState(f.childId).locked,
              "the Pose display command survives its editor");
        f.project.commandStack().undo();
        check(!f.skeleton->boneDisplayState(f.childId).locked,
              "undo after PoseEditor destruction still replays the display command");
        f.project.commandStack().redo();
        check(f.skeleton->boneDisplayState(f.childId).locked,
              "redo after PoseEditor destruction still replays the display command");
    }
    {
        Fixture f;
        {
            auto editor = std::make_unique<ctrl::PoseEditor>(f.project, f.logger);
            check(editor->setTarget(f.owner), "a short-lived Pose editor opens the rig");
            QString error;
            check(editor->savePosePreset(QStringLiteral("Locked pose"), &error),
                  "a preset command carries an editor listener");
        }
        check(f.skeleton->posePresetIndex(QStringLiteral("Locked pose")) >= 0,
              "the preset command survives its editor");
        f.project.commandStack().undo();
        check(f.skeleton->posePresets().isEmpty(),
              "undo after PoseEditor destruction still replays the preset command");
        f.project.commandStack().redo();
        check(f.skeleton->posePresetIndex(QStringLiteral("Locked pose")) >= 0,
              "redo after PoseEditor destruction still replays the preset command");
    }
}

void testDriverRouting() {
    Fixture f;
    ctrl::DriverResources resources;
    ctrl::Driver driver(f.project, resources, f.style, f.logger);
    driver.setTool(ctrl::ToolType_Bone);
    driver.setSelection(f.owner, {f.owner});
    check(driver.selectBone(f.childId) && driver.setBoneLocked(f.childId, true),
          "the Driver routes a Bone-tool lock command");
    driver.setTool(ctrl::ToolType_Pose);
    driver.setSelection(f.owner, {f.owner});
    check(driver.poseEditor() && driver.poseEditor()->selectBone(f.childId)
          && driver.poseEditor()->selectedPoseChannels().locked,
          "Pose sees the same persistent locked state");
    check(driver.setBoneLocked(f.childId, false)
          && driver.poseEditor()->selectedPoseChannels().editable,
          "the Driver routes an unlock through the Pose tool too");
    check(driver.setBoneHidden(f.childId, true) && driver.showAllBones()
          && !driver.poseEditor()->selectedPoseChannels().hidden,
          "the Driver routes Show all through the Pose tool");
    check(driver.setBoneLocked(f.childId, true) && driver.unlockAllBones()
          && driver.poseEditor()->selectedPoseChannels().editable,
          "the Driver routes Unlock all through the Pose tool");
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestBoneDisplay : public QObject {
    Q_OBJECT

private slots:
    void coreStateAndRoundTrip() { testCoreStateAndRoundTrip(); }
    void boneEditorCommandsAndProtection() { testBoneEditorCommandsAndProtection(); }
    void poseEditorProtection() { testPoseEditorProtection(); }
    void focusAndRender() { testFocusAndRender(); }
    void hideUnselected() { testHideUnselected(); }
    void commandsOutliveEditor() { testCommandsOutliveEditor(); }
    void driverRouting() { testDriverRouting(); }
};

QTEST_MAIN(TestBoneDisplay)

#include "bone_display.moc"
