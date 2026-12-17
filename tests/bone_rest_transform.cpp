// Precise rest-bone transforms through the real BoneEditor: world Position X/Y,
// local Rotation, one-command scrubs and exact local-value undo after the editor
// has closed.
//
// harness: Qt Test (QApplication: a QWidget-based editor is constructed), one slot:
// the scenario edits one project/editor in order, so the order is a real dependency.
#include <QApplication>
#include <QTest>
#include <cmath>
#include <cstdio>

#include "XCAssert.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/Skeleton.h"
#include "ctrl/BoneEditor.h"
#include "ctrl/BoneParam.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/UILogger.h"
#include "util/MathUtil.h"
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
    void pushLog(const QString&, ctrl::UILogType) override {}
};
class NullStyle: public ctrl::GraphicStyle {
public:
    QFont font() const override { return QFont(); }
    QRect boundingRect(const QString&) const override { return QRect(0, 0, 10, 10); }
    QIcon icon(const QString&) const override { return QIcon(); }
};
} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestBoneRestTransform : public QObject {
    Q_OBJECT

private slots:
    void restTransformContract() {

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
        child->updateWorldTransform();
        auto* tip = new core::Bone2();
        tip->setWorldPos(QVector2D(30.0f, 10.0f), child);
        child->children().pushBack(tip);
        root->updateWorldTransform();

        int timelineEvents = 0;
        auto eventSlot = project.onTimeLineModified.connect(
            [&](core::TimeLineEvent&, bool) { ++timelineEvents; }
        );
        (void)eventSlot;

        TestLogger logger;
        NullStyle style;
        ctrl::BoneEditor editor(project, style, logger);
        check(editor.setTarget(owner), "the Bone editor targets the rest rig");
        check(editor.selectBone(child->boneId()), "the child rest bone is selected");
        const ctrl::BoneEditor::RestTransformState initial = editor.selectedRestTransform();
        check(initial.hasBone && (initial.worldPos - QVector2D(20.0f, 10.0f)).length() < 1.0e-4f
              && std::abs(initial.localAngleDeg) < 1.0e-4f,
              "the precise fields expose world position and local rotation");

        QString error;
        check(editor.setBoneWorldPosition(30.0f, 5.0f, &error),
              "a world Position edit is accepted");
        check((child->worldPos() - QVector2D(30.0f, 5.0f)).length() < 1.0e-4f,
              "and the rest joint lands at the requested world position");
        check(std::abs(child->localPos().x() - std::sqrt(20.0f * 20.0f + 5.0f * 5.0f)) < 1.0e-4f
              && std::abs(child->localPos().y()) < 1.0e-4f,
              "the command stores the derived polar local geometry");
        project.commandStack().undo();
        check((child->localPos() - QVector2D(10.0f, 0.0f)).length() < 1.0e-6f
              && std::abs(child->localAngle()) < 1.0e-6f,
              "undo restores the exact previous local values");
        project.commandStack().redo();
        check((child->worldPos() - QVector2D(30.0f, 5.0f)).length() < 1.0e-4f,
              "redo restores the requested world position");

        const float angleBeforeScrub = child->localAngle();
        check(editor.setBoneLocalAngle(30.0f, &error)
              && editor.setBoneLocalAngle(40.0f, &error)
              && editor.setBoneLocalAngle(50.0f, &error),
              "a Rotation scrub rewrites one rest-transform command");
        check(std::abs(util::MathUtil::getDegreeFromRadian(child->localAngle()) - 50.0f) < 1.0e-4f,
              "and the final angle reaches the document");
        editor.setTarget(nullptr);
        project.commandStack().undo();
        check(std::abs(child->localAngle() - angleBeforeScrub) < 1.0e-6f,
              "one undo after the editor closes restores the pre-scrub angle");
        project.commandStack().redo();
        check(std::abs(util::MathUtil::getDegreeFromRadian(child->localAngle()) - 50.0f) < 1.0e-4f,
              "redo restores the scrubbed angle");

        check(editor.setTarget(owner) && editor.selectBone(root->boneId()),
              "the root rest bone is selected");
        check(editor.setBoneLocalAngle(25.0f, &error), "the root gets a local rest angle");
        check(editor.setBoneWorldPosition(100.0f, 80.0f, &error),
              "a root world Position edit preserves its angle");
        check((root->worldPos() - QVector2D(100.0f, 80.0f)).length() < 1.0e-4f
              && std::abs(util::MathUtil::getDegreeFromRadian(root->localAngle()) - 25.0f) < 1.0e-4f,
              "and does not reset root orientation");
        check(!editor.setBoneWorldPosition(std::nanf(""), 1.0f, &error) && !error.isEmpty(),
              "a non-finite position is refused");
        check(timelineEvents > 0, "rest transform edits announce cache-rebuilding bone events");
        check(skeleton.authoredTrackCount() == 0,
              "rest transforms author no animation channels");
    }
};

QTEST_GUILESS_MAIN(TestBoneRestTransform)
#include "bone_rest_transform.moc"
