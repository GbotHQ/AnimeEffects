// Numeric influence-envelope authoring through the real BoneEditor. Width and
// height at both ends are rest data, one scrub is one command, and parentless
// control bones refuse envelope edits.
#include <QApplication>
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
#include "gui/AudioPlaybackWidget.h"

bool AudioPlaybackWidget::deserialize(const QJsonObject&, std::vector<audioConfig>*) { return false; }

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
int failures = 0;
void check(bool aOk, const char* aWhat) {
    std::printf("%s  %s\n", aOk ? "PASS" : "FAIL", aWhat);
    if (!aOk) ++failures;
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

int main(int argc, char** argv) {
    QApplication app(argc, argv);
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
    child->setWorldPos(QVector2D(30.0f, 10.0f), root);
    child->setRange(0, QVector2D(10.0f, 5.0f));
    child->setRange(1, QVector2D(20.0f, 8.0f));
    root->children().pushBack(child);
    root->updateWorldTransform();

    int timelineEvents = 0;
    auto eventSlot = project.onTimeLineModified.connect(
        [&](core::TimeLineEvent&, bool) { ++timelineEvents; }
    );
    (void)eventSlot;

    TestLogger logger;
    NullStyle style;
    ctrl::BoneEditor editor(project, style, logger);
    check(editor.setTarget(owner) && editor.selectBone(child->boneId()),
          "the Bone editor selects an envelope-bearing bone");
    const ctrl::BoneEditor::EnvelopeState initial = editor.selectedBoneEnvelope();
    check(initial.hasBone && initial.hasEnvelope
          && initial.start == QVector2D(10.0f, 5.0f)
          && initial.end == QVector2D(20.0f, 8.0f),
          "the precise fields expose both envelope ends");

    QString error;
    check(editor.setBoneEnvelope(1, 0, 30.0f, &error)
          && editor.setBoneEnvelope(1, 0, 25.0f, &error)
          && editor.setBoneEnvelope(1, 0, 28.0f, &error),
          "an End width scrub rewrites one command");
    check(std::abs(child->range(1).x() - 28.0f) < 1.0e-4f,
          "and the final width reaches the document");
    editor.setTarget(nullptr);
    project.commandStack().undo();
    check(std::abs(child->range(1).x() - 20.0f) < 1.0e-4f,
          "one undo after the editor closes restores the old width");
    project.commandStack().redo();
    check(std::abs(child->range(1).x() - 28.0f) < 1.0e-4f,
          "redo restores the scrubbed width");

    check(editor.setTarget(owner) && editor.selectBone(child->boneId()),
          "the envelope editor reopens");
    check(editor.setBoneEnvelope(0, 1, 7.0f, &error),
          "Start height is independently editable");
    check(std::abs(child->range(0).y() - 7.0f) < 1.0e-4f,
          "and does not disturb width or the other end");
    check(!editor.setBoneEnvelope(1, 0, std::nanf(""), &error) && !error.isEmpty(),
          "a non-finite envelope size is refused");
    check(editor.setBoneEnvelope(1, 1, -5.0f, &error)
          && std::abs(child->range(1).y()) < 1.0e-4f,
          "a negative envelope size clamps to zero");
    check(editor.selectBone(root->boneId())
          && !editor.selectedBoneEnvelope().hasEnvelope
          && !editor.setBoneEnvelope(0, 0, 10.0f, &error),
          "a parentless control bone has no editable envelope");
    check(timelineEvents > 0, "envelope edits announce cache-rebuilding bone events");
    check(skeleton.authoredTrackCount() == 0,
          "envelope edits author no animation channels");

    if (failures) {
        std::printf("bone_envelope_fields: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("bone_envelope_fields: all checks passed\n");
    return 0;
}
