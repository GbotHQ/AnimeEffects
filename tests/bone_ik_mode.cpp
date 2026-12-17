// IK authoring through the real BoneEditor/IkMode: two clicks set the effector
// and its target, a right click clears it, and the shared validity predicate
// refuses a target inside the chain or the effector's subtree. The command is
// one undo step and restores the previous pair.
//
// harness: Qt Test (QApplication: the real BoneEditor is a QWidget-driven editor),
// one slot: the clicks, undo/redo and the legacy-rig check all continue one project,
// so their order is a real dependency.
#include <QApplication>
#include <QTest>
#include <QMouseEvent>
#include <cmath>
#include <cstdio>
#include <memory>

#include "XCAssert.h"
#include "cmnd/BasicCommands.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/Skeleton.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/BoneEditor.h"
#include "ctrl/BoneParam.h"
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
                  Qt::MouseButtons aButtons) {
    return QMouseEvent(aType, aPos, aPos, aPos, aButton, aButtons, Qt::NoModifier);
}

void click(ctrl::BoneEditor& aEditor, core::AbstractCursor& aCursor, const core::CameraInfo& aCamera,
           const QPointF& aPos, Qt::MouseButton aButton) {
    auto press = mouse(QEvent::MouseButtonPress, aPos, aButton, aButton);
    aCursor.setMousePress(&press, aCamera);
    aEditor.updateCursor(aCamera, aCursor);
    auto release = mouse(QEvent::MouseButtonRelease, aPos, aButton, Qt::NoButton);
    aCursor.setMouseRelease(&release, aCamera);
    aEditor.updateCursor(aCamera, aCursor);
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestBoneIkMode : public QObject {
    Q_OBJECT

private slots:
    void ikAuthoringContract() {

        NullAnimator animator;
        core::Project project(QString(), animator, nullptr);
        auto* owner = new core::FolderNode(QStringLiteral("owner"));
        project.objectTree().grabTopNode(owner);

        core::Skeleton& skeleton = owner->timeLine()->ensureSkeleton();
        skeleton.setBindFrame(0);
        auto* root = new core::Bone2();
        root->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
        root->updateWorldTransform();
        skeleton.topBones().push_back(root);
        auto* child = new core::Bone2();
        child->setWorldPos(QVector2D(20.0f, 0.0f), root);
        root->children().pushBack(child);
        root->updateWorldTransform();
        auto* tip = new core::Bone2();
        tip->setWorldPos(QVector2D(40.0f, 0.0f), child);
        child->children().pushBack(tip);
        root->updateWorldTransform();

        auto* target = new core::Bone2();
        target->setWorldPos(QVector2D(30.0f, 30.0f), nullptr);
        skeleton.topBones().push_back(target);
        target->updateWorldTransform();

        TestLogger logger;
        NullStyle style;
        ctrl::BoneEditor editor(project, style, logger);
        check(editor.setTarget(owner), "the bone editor targets the rest rig");
        check(editor.hasRestRig() && !editor.isLegacyMultiRig(),
              "the editor distinguishes a rest rig from legacy multi-pose data");
        check(editor.validationIssues().isEmpty(), "a fresh valid rig has no health issues");
        ctrl::BoneParam param;
        param.mode = ctrl::BoneEditMode_Ik;
        param.ikChainLength = 2;
        editor.updateParam(param);
        check(!skeleton.ikTargetIsValid(*child, *root, 2),
              "prospective chain validation rejects an ancestor even before assignment");

        core::CameraInfo camera;
        camera.reset(QSize(100, 100), 1.0, QSize(100, 100), QPoint(0, 0));
        const QMatrix4x4 targetMtx = owner->timeLine()->current().srt().worldCSRTMatrix();
        const auto screen = [&](const QVector2D& aWorld) {
            return camera.toScreenPos(targetMtx.map(QVector3D(aWorld, 0.0f)).toVector2D()).toPointF();
        };
        core::AbstractCursor cursor;

        // Click the child's connector, then the target bone's joint.
        click(editor, cursor, camera, screen(QVector2D(10.0f, 0.0f)), Qt::LeftButton);
        check(child->ikTargetBoneId() == 0, "the first click only picks the effector");
        click(editor, cursor, camera, screen(QVector2D(30.0f, 30.0f)), Qt::LeftButton);
        check(child->ikTargetBoneId() == target->boneId(), "the second click sets the target");
        check(child->ikChainLength() == 2, "the panel's chain length is written");
        check(!child->ikTargetReachable(*target), "the current target is beyond the chain's reach");
        target->setWorldPos(QVector2D(10.0f, 0.0f), nullptr);
        target->updateWorldTransform();
        check(child->ikTargetReachable(*target), "a target inside the chain radius is reachable");
        target->setWorldPos(QVector2D(100.0f, 0.0f), nullptr);
        target->updateWorldTransform();
        check(!child->ikTargetReachable(*target), "moving the target out of range is reported");
        target->setWorldPos(QVector2D(30.0f, 30.0f), nullptr);
        target->updateWorldTransform();

        project.commandStack().undo();
        check(child->ikTargetBoneId() == 0 && child->ikChainLength() == 0,
              "one undo removes the constraint");
        project.commandStack().redo();
        check(child->ikTargetBoneId() == target->boneId() && child->ikChainLength() == 2,
              "redo restores the constraint");

        // A right click on the effector clears it.
        click(editor, cursor, camera, screen(QVector2D(10.0f, 0.0f)), Qt::RightButton);
        check(child->ikTargetBoneId() == 0, "a right click clears the bone's constraint");
        project.commandStack().undo();
        check(child->ikTargetBoneId() == target->boneId(), "undo restores the cleared constraint");
        // Leave the stack on the restored constraint: redoing the clear would make
        // the next checks start from "no constraint", not from the previous target.

        // The tip is a descendant of the effector: refused by the shared predicate.
        const int logsBefore = logger.logs.size();
        click(editor, cursor, camera, screen(QVector2D(10.0f, 0.0f)), Qt::LeftButton);
        click(editor, cursor, camera, screen(QVector2D(40.0f, 0.0f)), Qt::LeftButton);
        check(logger.logs.size() > logsBefore, "an invalid target is reported");
        check(child->ikTargetBoneId() == target->boneId(),
              "an invalid target leaves the previous constraint alone");

        // The chain member is refused too: click the root as the target.
        click(editor, cursor, camera, screen(QVector2D(10.0f, 0.0f)), Qt::LeftButton);
        click(editor, cursor, camera, screen(QVector2D(0.0f, 0.0f)), Qt::LeftButton);
        check(child->ikTargetBoneId() == target->boneId(),
              "a chain member is not accepted as a target");

        // ---- the rig outliner: rows, selection, rename (one undo step) ----
        child->setIkConstraint(target->boneId(), 2);
        {
            const QVector<ctrl::BoneEditor::BoneRow> rows = editor.boneRows();
            check(rows.size() == 4, "the outliner lists the whole rig");
            check(rows.at(0).id == root->boneId() && rows.at(0).depth == 0
                  && rows.at(2).id == tip->boneId() && rows.at(2).depth == 2,
                  "the rows are pre-order with their depth");
            check(rows.at(1).id == child->boneId() && rows.at(1).ikDriven,
                  "the IK-driven bone is flagged");
            check(rows.at(1).ikUnreachable,
                  "and an out-of-reach target is flagged on its effector row");
            check(!rows.at(1).name.isEmpty(), "an unnamed bone falls back to a number");

            QString error;
            check(editor.selectBone(child->boneId()), "the outliner selects a bone");
            check(editor.selectedBoneId() == child->boneId(), "the selection is the bone");
            const ctrl::BoneEditor::IkState ik = editor.selectedIk();
            check(ik.hasBone && ik.hasConstraint && ik.targetBoneId == target->boneId()
                  && ik.chainLength == 2,
                  "the selected IK state is available to the precise chooser");
            check(editor.setIkConstraint(target->boneId(), 3), "the chooser can change chain length");
            check(child->ikChainLength() == 3, "and the document carries it");
            project.commandStack().undo();
            check(child->ikChainLength() == 2, "one undo restores the old chain length");
            project.commandStack().redo();
            check(child->ikChainLength() == 3, "redo restores the chosen length");
            check(editor.setIkConstraint(target->boneId(), 2), "the original chain length is restored");
            check(editor.selectBone(tip->boneId())
                  && !editor.setIkConstraint(root->boneId(), 3, &error)
                  && !error.isEmpty(),
                  "the chooser refuses a target inside the prospective chain");
            check(editor.selectBone(child->boneId()), "the effector is selected again");
            check(editor.setIkConstraint(0, 0), "the chooser can clear an IK target");
            check(!child->hasIkConstraint(), "and the document returns to FK");
            project.commandStack().undo();
            check(child->ikTargetBoneId() == target->boneId() && child->ikChainLength() == 2,
                  "one undo restores the cleared IK assignment");
            project.commandStack().redo();
            check(!child->hasIkConstraint(), "redo clears it again");
            project.commandStack().undo();
            check(child->ikTargetBoneId() == target->boneId(), "the assignment is restored for later checks");
            const QVector<ctrl::BoneEditor::BoneRow> selectedRows = editor.boneRows();
            check(selectedRows.at(1).selected, "the row reports the selection");

            check(editor.renameBone(child->boneId(), QStringLiteral("  Thigh  "), &error),
                  "a name is trimmed and accepted");
            check(child->name() == QStringLiteral("Thigh"), "the bone carries the authored name");
            check(skeleton.boneLabel(child->boneId()) == QStringLiteral("Thigh"),
                  "the label is the authored name");
            check(editor.boneRows().at(1).name == QStringLiteral("Thigh"),
                  "the outliner row shows the name");
            project.commandStack().undo();
            check(child->name().isEmpty(), "undo removes the name");
            project.commandStack().redo();
            check(child->name() == QStringLiteral("Thigh"), "redo restores it");

            check(!editor.renameBone(child->boneId(), QString(80, QLatin1Char('x')), &error),
                  "an over-long name is refused");
            check(!error.isEmpty(), "and the refusal is explained");
            check(editor.renameBone(child->boneId(), QString(), &error)
                  && child->name().isEmpty(),
                  "an empty name clears the authored name");
            project.commandStack().undo();
            check(child->name() == QStringLiteral("Thigh"), "undo restores the previous name");

            check(!editor.renameBone(999999, QStringLiteral("gone"), &error),
                  "renaming a bone outside the rig is refused");
        }

        // ---- IK pole: choose the bend branch, one undo step --------------------
        {
            auto* pole = new core::Bone2();
            pole->setWorldPos(QVector2D(30.0f, -30.0f), nullptr);
            skeleton.topBones().push_back(pole);
            pole->updateWorldTransform();
            check(editor.selectBone(child->boneId()), "select the IK effector for its pole");
            ctrl::BoneEditor::IkPoleState poleState = editor.selectedIkPole();
            check(poleState.hasBone && poleState.hasConstraint && poleState.targetBoneId == 0,
                  "a constrained bone starts with no pole");
            QString error;
            check(editor.setIkPoleTarget(pole->boneId(), &error), "a sibling pole is accepted");
            check(child->ikPoleTargetBoneId() == pole->boneId(), "the document carries the pole");
            check(editor.selectedIkPole().targetBoneId == pole->boneId(), "and the panel reads it");
            project.commandStack().undo();
            check(child->ikPoleTargetBoneId() == 0, "one undo clears the pole");
            project.commandStack().redo();
            check(child->ikPoleTargetBoneId() == pole->boneId(), "redo restores it");
            check(!editor.setIkPoleTarget(target->boneId(), &error),
                  "the IK target cannot also be the pole");
            check(!editor.setIkPoleTarget(root->boneId(), &error),
                  "a chain member cannot be the pole");
            check(!editor.setIkPoleTarget(tip->boneId(), &error),
                  "an effector descendant cannot be the pole");
            check(child->ikPoleTargetBoneId() == pole->boneId(),
                  "invalid poles leave the previous target alone");
            check(editor.setIkPoleTarget(0, &error), "the pole can be cleared");
        }

        // ---- the rotation limit: degrees at the editor, radians in the document ----
        {
            check(editor.selectBone(child->boneId()), "select the bone for the limit");
            ctrl::BoneEditor::RotateLimitState limit = editor.selectedRotateLimit();
            check(limit.hasBone && !limit.enabled, "a fresh bone has no limit");

            QString error;
            check(editor.setRotateLimit(true, -30.0f, 45.0f, &error),
                  "the panel's degrees are accepted");
            limit = editor.selectedRotateLimit();
            check(limit.enabled && std::abs(limit.minDeg + 30.0f) < 1e-3f
                  && std::abs(limit.maxDeg - 45.0f) < 1e-3f,
                  "the state round-trips in degrees");
            check(child->hasRotateLimit()
                  && std::abs(child->rotateLimitMin() + 0.5235988f) < 1e-4f
                  && std::abs(child->rotateLimitMax() - 0.7853982f) < 1e-4f,
                  "the document stores radians");

            // A slider drag rewrites the same command, so one undo takes the session.
            check(editor.setRotateLimit(true, -60.0f, 30.0f, &error),
                  "a second slider step is accepted");
            check(std::abs(child->rotateLimitMin() + 1.0471976f) < 1e-4f,
                  "and rewrites the limit");
            project.commandStack().undo();
            check(!child->hasRotateLimit(), "one undo takes the whole slider session off");
            project.commandStack().redo();
            check(child->hasRotateLimit()
                  && std::abs(child->rotateLimitMin() + 1.0471976f) < 1e-4f,
                  "redo restores the final range");

            // A swapped pair is normalized, and a wide one clamps to +/-360.
            check(editor.setRotateLimit(true, 60.0f, -30.0f, &error), "a swapped pair is accepted");
            limit = editor.selectedRotateLimit();
            check(std::abs(limit.minDeg + 30.0f) < 1e-3f && std::abs(limit.maxDeg - 60.0f) < 1e-3f,
                  "and normalized low-to-high");
            check(editor.setRotateLimit(true, -900.0f, 900.0f, &error), "an out-of-range pair is accepted");
            limit = editor.selectedRotateLimit();
            check(std::abs(limit.minDeg + 360.0f) < 1e-3f && std::abs(limit.maxDeg - 360.0f) < 1e-3f,
                  "and clamped to the range the panel can show");

            check(editor.setRotateLimit(false, -30.0f, 45.0f, &error), "the limit can be turned off");
            check(!child->hasRotateLimit(), "and the bone reports no limit");
        }

        // ---- copy rotation: world follow, one command per session, no cycles ----
        {
            check(editor.selectBone(child->boneId()), "select the bone for the follow link");
            ctrl::BoneEditor::CopyRotationState copy = editor.selectedCopyRotation();
            check(copy.hasBone && copy.targetBoneId == 0 && std::abs(copy.weight - 1.0f) < 1e-6f,
                  "a fresh bone has no follow link");

            QString error;
            check(editor.setCopyRotation(target->boneId(), 0.5f, 30.0f, &error),
                  "a sibling target is accepted");
            copy = editor.selectedCopyRotation();
            check(copy.targetBoneId == target->boneId() && std::abs(copy.weight - 0.5f) < 1e-6f
                  && std::abs(copy.offsetDeg - 30.0f) < 1e-3f,
                  "the state round-trips id, weight and degrees");
            check(child->hasCopyRotation()
                  && std::abs(child->copyRotationOffset() - 0.5235988f) < 1e-4f,
                  "the document stores the offset in radians");

            check(editor.setCopyRotation(target->boneId(), 0.25f, 10.0f, &error),
                  "a slider step is accepted");
            check(std::abs(child->copyRotationWeight() - 0.25f) < 1e-6f, "and rewrites the link");
            project.commandStack().undo();
            check(!child->hasCopyRotation(), "one undo takes the whole follow session off");
            project.commandStack().redo();
            check(child->hasCopyRotation()
                  && std::abs(child->copyRotationWeight() - 0.25f) < 1e-6f,
                  "redo restores the final link");

            check(!editor.setCopyRotation(tip->boneId(), 1.0f, 0.0f, &error),
                  "a descendant is refused as a target");
            check(child->copyRotationTargetBoneId() == target->boneId(),
                  "and the previous link stays");

            target->setCopyRotation(child->boneId(), 1.0f, 0.0f);
            check(!editor.setCopyRotation(target->boneId(), 1.0f, 0.0f, &error),
                  "a target whose own chain reaches the bone is refused");
            target->setCopyRotation(0, 1.0f, 0.0f);

            check(editor.setCopyRotation(target->boneId(), 2.0f, 900.0f, &error),
                  "weight and offset are clamped, not refused");
            check(std::abs(child->copyRotationWeight() - 1.0f) < 1e-6f
                  && std::abs(editor.selectedCopyRotation().offsetDeg - 360.0f) < 1e-3f,
                  "the clamp is weight 1 and 360 degrees");

            check(editor.setCopyRotation(0, 1.0f, 0.0f, &error), "the link can be cleared");
            check(!child->hasCopyRotation(), "and the bone reports none");
        }

        // ---- reparent: the world rest transform does not move; undo restores ----
        {
            check(editor.selectBone(child->boneId()), "select the bone to reparent");
            ctrl::BoneEditor::BoneParentState parent = editor.selectedBoneParent();
            check(parent.hasBone && parent.parentBoneId == root->boneId(),
                  "the parent chooser names the rest parent");

            const QVector2D worldBefore = child->worldPos();
            QString error;
            check(editor.setBoneParent(target->boneId(), &error),
                  "the bone is reparented under a sibling top bone");
            check(child->parent() == target, "the new parent is the target bone");
            check((child->worldPos() - worldBefore).length() < 1.0e-4f,
                  "the world rest position is preserved");
            check(editor.selectedBoneParent().parentBoneId == target->boneId(),
                  "the chooser sees the new parent");
            bool rowFound = false;
            for (const ctrl::BoneEditor::BoneRow& row : editor.boneRows()) {
                if (row.id == child->boneId()) {
                    rowFound = row.depth == 1;
                }
            }
            check(rowFound, "the outliner shows the new depth");

            check(!editor.setBoneParent(tip->boneId(), &error),
                  "a descendant is refused as a parent");
            check(child->parent() == target, "and the reparent is untouched");

            project.commandStack().undo();
            check(child->parent() == root, "one undo restores the old parent");
            check((child->worldPos() - worldBefore).length() < 1.0e-4f,
                  "and the world position is still the same");
            project.commandStack().redo();
            check(child->parent() == target, "redo reapplies the reparent");

            check(editor.setBoneParent(0, &error), "the bone can be cleared to the top level");
            check(child->parent() == nullptr, "and has no parent");
            check((child->worldPos() - worldBefore).length() < 1.0e-4f,
                  "the top-level move also preserves the world position");
            project.commandStack().undo();
            check(child->parent() == target, "undo restores the parent again");
        }

        // ---- the cross-rig socket: bind the tree selection to the selected bone ----
        {
            auto* prop = new core::FolderNode(QStringLiteral("prop"));
            owner->children().pushBack(prop);
            editor.setPaintSelection(QVector<core::ObjectNode*>{prop});
            check(editor.selectBone(child->boneId()), "select the bone that drives the socket");
            QString error;
            check(editor.socketSelectionToBone(&error), "the selected layer is socketed to the bone");
            check(child->isBinding(*prop), "the bone's binding list holds the layer");
            project.commandStack().undo();
            check(!child->isBinding(*prop), "undo removes the socket");
            project.commandStack().redo();
            check(child->isBinding(*prop), "redo restores it");
            check(!editor.socketSelectionToBone(&error), "an already-bound selection is refused");
            check(!error.isEmpty(), "and explained");
            editor.setPaintSelection(QVector<core::ObjectNode*>{owner});
            check(!editor.socketSelectionToBone(&error), "the rig owner cannot be socketed to its own bone");
            editor.setPaintSelection({});
            check(!editor.socketSelectionToBone(&error), "an empty selection is refused");
        }

        // ---- duplicate the selected bone's subtree -------------------------------
        {
            // An internal follow link on the copy's child must be remapped to the
            // copy, not left pointing at the source's ancestor.
            tip->setCopyRotation(child->boneId(), 1.0f, 0.0f);
            tip->setIkPoleTarget(child->boneId());
            check(editor.selectBone(child->boneId()), "select the bone to duplicate");
            const int before = skeleton.boneCount();
            const QVector2D worldBefore = child->worldPos();
            const core::Bone2* oldParent = child->parent();
            QString error;
            check(editor.duplicateSelectedBone(&error), "the selected bone duplicates");
            check(skeleton.boneCount() == before + 2, "the whole subtree is copied");
            check(editor.selectedBoneId() != child->boneId(), "the selection moves to the copy");
            core::Bone2* copy = skeleton.findBone(editor.selectedBoneId());
            check(copy != nullptr, "the copy is in the rig");
            check(copy && copy->parent() == oldParent, "the copy keeps the source's parent");
            check(copy && (copy->worldPos() - worldBefore).length() < 1e-4f,
                  "the copy starts at the source's rest position");
            check(copy && copy->children().size() == child->children().size(),
                  "and carries the same child count");
            if (copy && !copy->children().empty()) {
                const core::Bone2* copiedTip = *copy->children().begin();
                check(copiedTip && copiedTip->copyRotationTargetBoneId() == copy->boneId(),
                      "an internal follow target is remapped to the copy");
                check(copiedTip && copiedTip->ikPoleTargetBoneId() == copy->boneId(),
                      "an internal IK pole target is remapped to the copy");
            }
            check(!skeleton.channels(copy ? copy->boneId() : -1),
                  "the copy starts with no animation channels");

            project.commandStack().undo();
            check(skeleton.boneCount() == before, "undo removes the copy");
            project.commandStack().redo();
            check(skeleton.boneCount() == before + 2, "redo restores it");
            tip->setCopyRotation(0, 1.0f, 0.0f);
            tip->setIkPoleTarget(0);
        }

        // ---- named rest variants: duplicate, rename, select and remove -----------
        {
            QStringList baseOnly;
            baseOnly << QStringLiteral("Base");
            check(editor.rigVariantNames() == baseOnly,
                  "a fresh rig exposes its permanent base variant");
            QString error;
            check(!editor.removeRigVariant(&error), "the base variant cannot be removed");
            check(!error.isEmpty(), "and the refusal is explained");

            check(editor.duplicateRigVariant(&error), "the active rest tree can be duplicated");
            check(skeleton.variantCount() == 2, "the library now has two variants");
            const int duplicatedId = skeleton.variantId(1);
            check(editor.authoringRigVariant() == 1, "the duplicate opens for authoring");
            check(editor.rigVariantNames().at(1) == QStringLiteral("Base copy"),
                  "the duplicate gets a unique readable name");
            check(skeleton.findBone(child->boneId()) != nullptr,
                  "the duplicate keeps the stable bone ids");

            const QVector2D baseWorld = skeleton.variantKey(0).data().topBones().at(0)->worldPos();
            skeleton.rest().topBones().at(0)->setWorldPos(QVector2D(100.0f, 50.0f), nullptr);
            skeleton.rest().topBones().at(0)->updateWorldTransform();
            check(editor.selectRigVariant(0, &error), "the base variant can be opened");
            check((skeleton.rest().topBones().at(0)->worldPos() - baseWorld).length() < 1e-4f,
                  "opening base restores its own geometry");
            check(editor.selectRigVariant(1, &error), "and the edited variant can be reopened");
            check(skeleton.rest().topBones().at(0)->worldPos().x() == 100.0f,
                  "the variant keeps its independent rest geometry");

            check(editor.renameRigVariant(QStringLiteral("  Wide  "), &error),
                  "a variant can be renamed");
            check(skeleton.variantName(1) == QStringLiteral("Wide"), "the name is trimmed");
            project.commandStack().undo();
            check(skeleton.variantName(1) == QStringLiteral("Base copy"), "undo restores the name");
            project.commandStack().redo();
            check(skeleton.variantName(1) == QStringLiteral("Wide"), "redo restores the rename");
            check(!editor.renameRigVariant(QStringLiteral("Base"), &error),
                  "a duplicate variant name is refused");

            check(editor.selectRigVariant(0, &error), "open base before removing another variant");
            check(!editor.removeRigVariant(&error), "base removal is still refused");
            check(editor.selectRigVariant(1, &error), "open the variant to remove");
            check(editor.removeRigVariant(&error), "the non-base variant is removed");
            check(skeleton.variantCount() == 1 && editor.authoringRigVariant() == 0,
                  "removal returns authoring to base");
            project.commandStack().undo();
            check(skeleton.variantCount() == 2 && skeleton.variantName(1) == QStringLiteral("Wide"),
                  "undo restores the detached variant and its name");
            check(skeleton.variantId(1) == duplicatedId,
                  "undo restores the same stable variant id");
            check(editor.authoringRigVariant() == 1, "undo restores the open variant");
            project.commandStack().redo();
            check(skeleton.variantCount() == 1, "redo removes it again");
        }

        {
            auto* legacyOwner = new core::FolderNode(QStringLiteral("legacy owner"));
            core::TimeLine& legacyLine = *legacyOwner->timeLine();
            for (int frame : {0, 10}) {
                auto* key = new core::BoneKey();
                key->setFrame(frame);
                auto* bone = new core::Bone2();
                bone->setWorldPos(QVector2D(float(frame), 0.0f), nullptr);
                key->data().topBones().push_back(bone);
                bone->updateWorldTransform();
                project.commandStack().push(new cmnd::GrabNewObject<core::BoneKey>(key));
                project.commandStack().push(
                    legacyLine.createPusher(core::TimeKeyType_Bone, frame, key)
                );
            }
            check(editor.setTarget(legacyOwner), "the editor can inspect a legacy multi-pose rig");
            check(editor.isLegacyMultiRig() && editor.legacyBoneKeyCount() == 2,
                  "legacy multi-pose state names both BoneKeys");
            check(!editor.hasRestRig() && editor.validationIssues().isEmpty(),
                  "legacy guidance is not mistaken for a broken rest rig");
            editor.setTarget(nullptr);
            delete legacyOwner;
        }
    }
};

QTEST_GUILESS_MAIN(TestBoneIkMode)
#include "bone_ik_mode.moc"
