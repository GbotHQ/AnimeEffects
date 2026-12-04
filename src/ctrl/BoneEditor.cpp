#include "core/TimeKeyExpans.h"
#include "core/TimeKeyGatherer.h"
#include "core/Skeleton.h"
#include "ctrl/BoneEditor.h"
#include "ctrl/bone/bone_WeightTargets.h"
#include "ctrl/bone/bone_CreateMode.h"
#include "ctrl/bone/bone_DeleteMode.h"
#include "ctrl/bone/bone_MoveJointMode.h"
#include "ctrl/bone/bone_BindNodesMode.h"
#include "ctrl/bone/bone_InfluenceMode.h"
#include "ctrl/bone/bone_PaintInflMode.h"
#include "ctrl/bone/bone_PaintWeightsMode.h"
#include "ctrl/bone/bone_GeoBuilder.h"
#include "ctrl/bone/bone_IkMode.h"
#include "ctrl/bone/bone_RenameBone.h"
#include "ctrl/bone/bone_ReparentBone.h"
#include "ctrl/bone/bone_SetCopyRotation.h"
#include "ctrl/bone/bone_Notifier.h"
#include "ctrl/bone/bone_DuplicateBone.h"
#include "ctrl/bone/bone_RigVariantCommands.h"
#include "ctrl/bone/bone_SetIkPoleTarget.h"
#include "ctrl/bone/bone_SetBoneEnvelope.h"
#include "ctrl/bone/bone_SetRestTransform.h"
#include "ctrl/bone/bone_SetIkConstraint.h"
#include "ctrl/bone/bone_SetBoneDisplay.h"
#include "cmnd/BasicCommands.h"
#include "util/TreeUtil.h"
#include "ctrl/bone/bone_SetRotateLimit.h"
#include "ctrl/TimeLineUtil.h"
#include "util/MathUtil.h"
#include "cmnd/ScopedMacro.h"
#include "ctrl/CmndName.h"
#include "ctrl/bone/bone_Focuser.h"
#include <QHash>

using namespace core;

namespace ctrl {

namespace {

// Refresh the outliner on the command's own execution, undo and redo. A name is
// not a pose or an envelope, so no timeline event is needed - but an undo from
// the menu must still rebuild the list, and this is the one hook that sees it.
class BoneListRefresh: public cmnd::Listener {
public:
    BoneListRefresh(util::LifeLink& aLife, std::function<void()> aFn):
        mValid(), mFn(std::move(aFn)) { mValid = aLife; }
    void onExecuted() override { if (mValid.isLinking()) mFn(); }
    void onUndone() override { if (mValid.isLinking()) mFn(); }
    void onRedone() override { if (mValid.isLinking()) mFn(); }

private:
    util::LifeLink::Node mValid;
    std::function<void()> mFn;
};

class RigVariantRefresh: public cmnd::Listener {
public:
    RigVariantRefresh(util::LifeLink& aLife, std::function<void()> aFn):
        mValid(), mFn(std::move(aFn)) { mValid = aLife; }
    void onExecuted() override { if (mValid.isLinking()) mFn(); }
    void onUndone() override { if (mValid.isLinking()) mFn(); }
    void onRedone() override { if (mValid.isLinking()) mFn(); }

private:
    util::LifeLink::Node mValid;
    std::function<void()> mFn;
};

} // namespace

BoneEditor::BoneEditor(Project& aProject, GraphicStyle& aStyle, UILogger& aUILogger):
    mProject(aProject),
    mGraphicStyle(aStyle),
    mUILogger(aUILogger),
    mParam(),
    mCurrent(),
    mTarget(),
    mKeyOwner(),
    mSelectedBoneId(0),
    mRotateLimitCommand(nullptr),
    mCopyRotationCommand(nullptr),
    mRestPositionCommand(nullptr),
    mRestPositionBoneId(0),
    mRestAngleCommand(nullptr),
    mRestAngleBoneId(0),
    mEnvelopeCommand(nullptr),
    mEnvelopeBoneId(0) {}

BoneEditor::~BoneEditor() { finalize(); }

bool BoneEditor::setTarget(core::ObjectNode* aTarget) {
    finalize();
    // A new target is a new rig: the previous selection's scope does not carry
    // over unless the host re-applies it (it does, right after this call).
    mPaintSelection.clear();
    mSelectedBoneId = 0;
    mRotateLimitCommand = nullptr;
    mCopyRotationCommand = nullptr;
    mRestPositionCommand = nullptr;
    mRestPositionBoneId = 0;
    mRestAngleCommand = nullptr;
    mRestAngleBoneId = 0;
    mEnvelopeCommand = nullptr;
    mEnvelopeBoneId = 0;

    if (!aTarget || !aTarget->timeLine())
        return false;

    mTarget.node = aTarget;
    QString message;
    resetCurrentTarget(&message);

    if (!message.isEmpty()) {
        mUILogger.pushLog(UILog::tr("Bone Editor : ") + message, UILogType_Warn);
    }

    return mTarget && mKeyOwner;
}

void BoneEditor::setPaintSelection(const QVector<core::ObjectNode*>& aSelection) {
    mPaintSelection = aSelection;
    if (mCurrent) {
        mCurrent->setPaintSelection(mPaintSelection);
    }
    notifyWeightsState();
    // The socket action's availability is derived from this selection.
    notifyBoneList();
}

bool BoneEditor::retainsTargetFor(const QVector<core::ObjectNode*>& aSelection) const {
    if (!mTarget.node || !mKeyOwner.key || mKeyOwner.owns() || aSelection.isEmpty()) {
        return false;
    }
    // Entering the Bone tool on a layer with no rig allocates an EMPTY skeleton
    // as the editing surface. It is not a rig yet: a later multi-selection that
    // also names another rig must not be swallowed by this transient, or the
    // "no common rig" refusal never runs (the legacy path marked it ownsKey).
    if (mKeyOwner.skeleton && mKeyOwner.skeleton->isEmpty()) {
        return false;
    }
    const core::TimeInfo time = mProject.currentTimeInfo();
    for (core::ObjectNode* node : aSelection) {
        if (!node) {
            continue;
        }
        // The nearest OWNER, not merely the subtree: a layer under a nested
        // BoneKey belongs to that rig and must switch the editor there.
        if (node == mTarget.node || bone::rigOwnerOf(*node, time) == mTarget.node) {
            return true;
        }
    }
    return false;
}

void BoneEditor::updateParam(const BoneParam& aParam) {
    const BoneParam prev = mParam;
    mParam = aParam;

    if (prev.mode != mParam.mode) {
        resetCurrentTarget();
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

bool BoneEditor::updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) {
    if (!mCurrent) {
        return false;
    }
    const bool updated = mCurrent->updateCursor(aCamera, aCursor);
    // The mode's focuser is the canvas selection; mirror it into the outliner.
    // The mode may clear its highlight on release, so this keeps the last bone
    // the user pointed at rather than following every transient state.
    if (bone::Focuser* focuser = mCurrent->focuser()) {
        if (const core::Bone2* bone = focuser->selectingBone()) {
            if (bone->boneId() != mSelectedBoneId) {
                mSelectedBoneId = bone->boneId();
                emit onBoneListChanged();
            }
        }
    }
    return updated;
}

void BoneEditor::updateEvent(EventType aType) {
    // A tree restructure can destroy a selected node (delete/undo). The
    // selection vector is raw pointers, so drop it BEFORE the mode reset reads
    // it; the tree re-announces the pruned selection after its rebuild, and the
    // host re-applies it.
    if (aType == EventType_Tree) {
        mPaintSelection.clear();
        // A restructured tree can delete the bone the limit command names; let the
        // next edit open a fresh command rather than rewriting a dead one.
        mRotateLimitCommand = nullptr;
        mCopyRotationCommand = nullptr;
        mRestPositionCommand = nullptr;
        mRestPositionBoneId = 0;
        mRestAngleCommand = nullptr;
        mRestAngleBoneId = 0;
        mEnvelopeCommand = nullptr;
        mEnvelopeBoneId = 0;
    }
    // resetCurrentTarget rebuilds the mode and notifies once; a second notify
    // here only made the host re-read the same state.
    resetCurrentTarget();
}

QVector<BoneEditor::BoneRow> BoneEditor::boneRows() const {
    QVector<BoneRow> rows;
    if (!mKeyOwner.key) {
        return rows;
    }
    QHash<int, core::Bone2*> bonesById;
    for (core::Bone2* top : mKeyOwner.key->data().topBones()) {
        for (core::Bone2::Iterator itr(top); itr.hasNext();) {
            core::Bone2* bone = itr.next();
            bonesById.insert(bone->boneId(), bone);
        }
    }
    const auto walk = [&](core::Bone2& aBone, int aDepth, bool aHiddenByParent,
                          auto&& aSelf) -> void {
        BoneRow row;
        row.id = aBone.boneId();
        row.name = mKeyOwner.skeleton
            ? mKeyOwner.skeleton->boneLabel(row.id)
            : QStringLiteral("Bone %1").arg(rows.size() + 1);
        row.depth = aDepth;
        row.selected = row.id == mSelectedBoneId;
        row.ikDriven = mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(row.id);
        row.hasIkTarget = aBone.hasIkConstraint();
        row.ikChainLength = aBone.ikChainLength();
        row.ikWeight = aBone.ikWeightRuntime();
        row.hiddenByAncestor = aHiddenByParent;
        row.displayEditable = mKeyOwner.skeleton != nullptr;
        if (mKeyOwner.skeleton) {
            const auto display = mKeyOwner.skeleton->boneDisplayState(row.id);
            row.hidden = display.hidden;
            row.locked = display.locked;
        }
        if (row.hasIkTarget) {
            const core::Bone2* target = bonesById.value(aBone.ikTargetBoneId());
            row.ikUnreachable = !target || !aBone.ikTargetReachable(*target);
        }
        rows.push_back(row);
        const bool childHidden = aHiddenByParent || row.hidden;
        for (core::Bone2* child : aBone.children()) {
            aSelf(*child, aDepth + 1, childHidden, aSelf);
        }
    };
    for (core::Bone2* top : mKeyOwner.key->data().topBones()) {
        walk(*top, 0, false, walk);
    }
    return rows;
}

bool BoneEditor::selectBone(int aBoneId) {
    if (!mKeyOwner.key) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton
        ? mKeyOwner.skeleton->findBone(aBoneId) : nullptr;
    if (!bone) {
        return false;
    }
    mSelectedBoneId = aBoneId;
    if (mCurrent) {
        if (bone::Focuser* focuser = mCurrent->focuser()) {
            focuser->select(*bone);
        }
    }
    emit onBoneListChanged();
    notifyWeightsState();
    return true;
}

bool BoneEditor::renameBone(int aBoneId, const QString& aName, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("Naming a bone needs a rest rig.");
        }
        return false;
    }
    if (!ensureEditableBone(aBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(aBoneId);
    if (!bone) {
        if (aError) {
            *aError = UILog::tr("The bone is no longer in this rig.");
        }
        return false;
    }
    const QString name = aName.trimmed();
    if (name.size() > 64) {
        if (aError) {
            *aError = UILog::tr("A bone name can be at most 64 characters.");
        }
        return false;
    }
    if (name == bone->name()) {
        return true;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("rename a bone"));
    macro.grabListener(new BoneListRefresh(mValidity, [this]() { notifyBoneList(); }));
    stack.push(new bone::RenameBone(*mKeyOwner.skeleton, aBoneId, name));
    return true;
}

bool BoneEditor::ensureEditableBone(int aBoneId, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) *aError = UILog::tr("This bone needs a rest rig.");
        return false;
    }
    const core::Bone2* bone = mKeyOwner.skeleton->findBone(aBoneId);
    if (!bone) {
        if (aError) *aError = UILog::tr("The bone is no longer in this rig.");
        return false;
    }
    if (bone->isLocked()) {
        if (aError) *aError = UILog::tr("This bone is locked. Unlock it in the rig outliner first.");
        return false;
    }
    if (bone->isHidden()) {
        if (aError) *aError = UILog::tr("This bone is hidden. Show it in the rig outliner first.");
        return false;
    }
    return true;
}

bool BoneEditor::commitBoneDisplay(
    int aBoneId, const core::Skeleton::BoneDisplayState& aState, QString* aError
) {
    if (!mKeyOwner.skeleton || !mKeyOwner.skeleton->findBone(aBoneId)) {
        if (aError) *aError = UILog::tr("The bone is no longer in this rig.");
        return false;
    }
    if (mKeyOwner.skeleton->boneDisplayState(aBoneId).hidden == aState.hidden
        && mKeyOwner.skeleton->boneDisplayState(aBoneId).locked == aState.locked) {
        return true;
    }
    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("set bone display state"));
    macro.grabListener(new BoneListRefresh(mValidity, [this]() { resetCurrentTarget(); }));
    stack.push(new bone::SetBoneDisplay(*mKeyOwner.skeleton, aBoneId, aState));
    return true;
}

bool BoneEditor::setBoneHidden(int aBoneId, bool aHidden, QString* aError) {
    auto state = mKeyOwner.skeleton
        ? mKeyOwner.skeleton->boneDisplayState(aBoneId) : core::Skeleton::BoneDisplayState();
    state.hidden = aHidden;
    return commitBoneDisplay(aBoneId, state, aError);
}

bool BoneEditor::setBoneLocked(int aBoneId, bool aLocked, QString* aError) {
    auto state = mKeyOwner.skeleton
        ? mKeyOwner.skeleton->boneDisplayState(aBoneId) : core::Skeleton::BoneDisplayState();
    state.locked = aLocked;
    return commitBoneDisplay(aBoneId, state, aError);
}

bool BoneEditor::commitAllBoneDisplay(bool aShow, bool aUnlock, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) *aError = UILog::tr("This layer has no rest rig.");
        return false;
    }
    QVector<core::Skeleton::BoneDisplayState> changes;
    QVector<int> ids;
    const QList<int> targets = aShow ? mKeyOwner.skeleton->hiddenBoneIds()
                                     : mKeyOwner.skeleton->lockedBoneIds();
    for (int boneId : targets) {
        auto state = mKeyOwner.skeleton->boneDisplayState(boneId);
        if (aShow) state.hidden = false;
        if (aUnlock) state.locked = false;
        ids.push_back(boneId);
        changes.push_back(state);
    }
    if (changes.isEmpty()) {
        return true;
    }
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("set bone display state"));
    macro.grabListener(new BoneListRefresh(mValidity, [this]() { resetCurrentTarget(); }));
    for (int i = 0; i < changes.size(); ++i) {
        mProject.commandStack().push(
            new bone::SetBoneDisplay(*mKeyOwner.skeleton, ids.at(i), changes.at(i))
        );
    }
    return true;
}

bool BoneEditor::showAllBones(QString* aError) {
    return commitAllBoneDisplay(true, false, aError);
}

bool BoneEditor::unlockAllBones(QString* aError) {
    return commitAllBoneDisplay(false, true, aError);
}

bool BoneEditor::hideUnselectedBones(QString* aError) {
    if (!mKeyOwner.skeleton || mSelectedBoneId <= 0) {
        if (aError) *aError = UILog::tr("Select a bone first.");
        return false;
    }
    QVector<int> ids;
    QVector<core::Skeleton::BoneDisplayState> changes;
    for (int boneId : mKeyOwner.skeleton->boneIds()) {
        if (boneId == mSelectedBoneId) continue;
        auto state = mKeyOwner.skeleton->boneDisplayState(boneId);
        if (!state.hidden) {
            state.hidden = true;
            ids.push_back(boneId);
            changes.push_back(state);
        }
    }
    if (changes.isEmpty()) return true;
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("set bone display state"));
    macro.grabListener(new BoneListRefresh(mValidity, [this]() { resetCurrentTarget(); }));
    for (int i = 0; i < changes.size(); ++i) {
        mProject.commandStack().push(
            new bone::SetBoneDisplay(*mKeyOwner.skeleton, ids.at(i), changes.at(i))
        );
    }
    return true;
}

BoneEditor::RestTransformState BoneEditor::selectedRestTransform() const {
    RestTransformState state;
    if (!mKeyOwner.skeleton || mSelectedBoneId <= 0) {
        return state;
    }
    const core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        return state;
    }
    state.hasBone = true;
    state.worldPos = bone->worldPos();
    state.localAngleDeg = util::MathUtil::getDegreeFromRadian(bone->localAngle());
    return state;
}

bool BoneEditor::setBoneWorldPosition(float aX, float aY, QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) *aError = UILog::tr("The bone is no longer in this rig.");
        return false;
    }
    if (!std::isfinite(aX) || !std::isfinite(aY)) {
        if (aError) *aError = UILog::tr("Bone position must be finite.");
        return false;
    }
    const QVector2D world(aX, aY);
    QVector2D localPos = world;
    float localAngle = bone->localAngle();
    if (const core::Bone2* parent = bone->parent()) {
        const QVector2D dir = world - parent->worldPos();
        localPos = QVector2D(dir.length(), 0.0f);
        localAngle = util::MathUtil::getAngleDifferenceRad(
            parent->worldAngle(), util::MathUtil::getAngleRad(dir)
        ) - bone->rotate();
    }
    return commitRestTransform(localPos, localAngle, true, aError);
}

bool BoneEditor::setBoneLocalAngle(float aDegrees, QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) *aError = UILog::tr("The bone is no longer in this rig.");
        return false;
    }
    if (!std::isfinite(aDegrees)) {
        if (aError) *aError = UILog::tr("Bone rotation must be finite.");
        return false;
    }
    const float degrees = std::max(-360.0f, std::min(360.0f, aDegrees));
    return commitRestTransform(
        bone->localPos(), util::MathUtil::getRadianFromDegree(degrees), false, aError
    );
}

bool BoneEditor::commitRestTransform(
    const QVector2D& aLocalPos, float aLocalAngle, bool aPosition, QString* aError
) {
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) *aError = UILog::tr("The bone is no longer in this rig.");
        return false;
    }
    if (bone->localPos() == aLocalPos && bone->localAngle() == aLocalAngle) {
        return true;
    }
    cmnd::Stack& stack = mProject.commandStack();
    bone::SetRestTransform*& command = aPosition ? mRestPositionCommand : mRestAngleCommand;
    int& commandBoneId = aPosition ? mRestPositionBoneId : mRestAngleBoneId;
    const auto notify = [&] {
        bone::Notifier notifier(
            mProject, *mTarget.node, *mKeyOwner.key, TimeLineEvent::Type_ChangeKeyValue
        );
        notifier.notify();
    };

    if (command && commandBoneId == mSelectedBoneId && stack.isModifiable(command)) {
        command->modify(aLocalPos, aLocalAngle);
        notify();
        notifyBoneList();
        return true;
    }

    cmnd::ScopedMacro macro(
        stack, CmndName::tr(aPosition ? "set bone position" : "set bone rotation")
    );
    macro.grabListener(new bone::Notifier(
        mProject, *mTarget.node, *mKeyOwner.key, TimeLineEvent::Type_ChangeKeyValue
    ));
    command = new bone::SetRestTransform(
        *mKeyOwner.skeleton, mSelectedBoneId, aLocalPos, aLocalAngle
    );
    commandBoneId = mSelectedBoneId;
    stack.push(command);
    notifyBoneList();
    return true;
}

BoneEditor::EnvelopeState BoneEditor::selectedBoneEnvelope() const {
    EnvelopeState state;
    if (!mKeyOwner.skeleton || mSelectedBoneId <= 0) {
        return state;
    }
    const core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        return state;
    }
    state.hasBone = true;
    state.hasEnvelope = bone->parent() != nullptr;
    state.start = bone->range(0);
    state.end = bone->range(1);
    return state;
}

bool BoneEditor::setBoneEnvelope(int aEnd, int aComponent, float aValue, QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) *aError = UILog::tr("The bone is no longer in this rig.");
        return false;
    }
    if (!bone->parent()) {
        if (aError) *aError = UILog::tr("A parentless control bone has no influence envelope.");
        return false;
    }
    if (aEnd < 0 || aEnd > 1 || aComponent < 0 || aComponent > 1) {
        if (aError) *aError = UILog::tr("That envelope field cannot be edited.");
        return false;
    }
    if (!std::isfinite(aValue)) {
        if (aError) *aError = UILog::tr("Bone envelope size must be finite.");
        return false;
    }
    QVector2D start = bone->range(0);
    QVector2D end = bone->range(1);
    QVector2D& range = aEnd == 0 ? start : end;
    if (aComponent == 0) {
        range.setX(std::max(0.0f, std::min(100000.0f, aValue)));
    } else {
        range.setY(std::max(0.0f, std::min(100000.0f, aValue)));
    }
    return commitBoneEnvelope(start, end, aError);
}

bool BoneEditor::commitBoneEnvelope(const QVector2D& aStart, const QVector2D& aEnd, QString* aError) {
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) *aError = UILog::tr("The bone is no longer in this rig.");
        return false;
    }
    if (bone->range(0) == aStart && bone->range(1) == aEnd) {
        return true;
    }
    cmnd::Stack& stack = mProject.commandStack();
    const auto notify = [&] {
        bone::Notifier notifier(
            mProject, *mTarget.node, *mKeyOwner.key, TimeLineEvent::Type_ChangeKeyValue
        );
        notifier.notify();
    };
    if (mEnvelopeCommand && mEnvelopeBoneId == mSelectedBoneId
        && stack.isModifiable(mEnvelopeCommand)) {
        mEnvelopeCommand->modify(aStart, aEnd);
        notify();
        notifyBoneList();
        return true;
    }
    cmnd::ScopedMacro macro(stack, CmndName::tr("set bone envelope"));
    macro.grabListener(new bone::Notifier(
        mProject, *mTarget.node, *mKeyOwner.key, TimeLineEvent::Type_ChangeKeyValue
    ));
    mEnvelopeCommand = new bone::SetBoneEnvelope(
        *mKeyOwner.skeleton, mSelectedBoneId, aStart, aEnd
    );
    mEnvelopeBoneId = mSelectedBoneId;
    stack.push(mEnvelopeCommand);
    notifyBoneList();
    return true;
}

BoneEditor::RotateLimitState BoneEditor::selectedRotateLimit() const {
    RotateLimitState state;
    if (!mKeyOwner.skeleton || mSelectedBoneId <= 0) {
        return state;
    }
    const core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        return state;
    }
    state.hasBone = true;
    state.enabled = bone->hasRotateLimit();
    state.minDeg = util::MathUtil::getDegreeFromRadian(bone->rotateLimitMin());
    state.maxDeg = util::MathUtil::getDegreeFromRadian(bone->rotateLimitMax());
    return state;
}

bool BoneEditor::setRotateLimit(bool aEnabled, float aMinDeg, float aMaxDeg, QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    const float minDeg = std::max(-360.0f, std::min(360.0f, aMinDeg));
    const float maxDeg = std::max(-360.0f, std::min(360.0f, aMaxDeg));
    const float radMin = util::MathUtil::getRadianFromDegree(std::min(minDeg, maxDeg));
    const float radMax = util::MathUtil::getRadianFromDegree(std::max(minDeg, maxDeg));

    cmnd::Stack& stack = mProject.commandStack();
    if (mRotateLimitCommand && stack.isModifiable(mRotateLimitCommand)) {
        mRotateLimitCommand->modify(aEnabled, radMin, radMax);
        return true;
    }

    cmnd::ScopedMacro macro(stack, CmndName::tr("set a bone rotation limit"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget.node, TimeKeyType_Pose, mProject.animator().currentFrame().get()
    );
    macro.grabListener(notifier);
    auto* command = new bone::SetRotateLimit(
        *mKeyOwner.skeleton, mSelectedBoneId, aEnabled, radMin, radMax
    );
    stack.push(command);
    mRotateLimitCommand = command;
    return true;
}

BoneEditor::CopyRotationState BoneEditor::selectedCopyRotation() const {
    CopyRotationState state;
    if (!mKeyOwner.skeleton || mSelectedBoneId <= 0) {
        return state;
    }
    const core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        return state;
    }
    state.hasBone = true;
    state.targetBoneId = bone->copyRotationTargetBoneId();
    state.weight = bone->copyRotationWeight();
    state.offsetDeg = util::MathUtil::getDegreeFromRadian(bone->copyRotationOffset());
    return state;
}

bool BoneEditor::setCopyRotation(
    int aTargetBoneId, float aWeight, float aOffsetDeg, QString* aError
) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) {
            *aError = UILog::tr("The bone is no longer in this rig.");
        }
        return false;
    }
    if (aTargetBoneId > 0) {
        const core::Bone2* target = mKeyOwner.skeleton->findBone(aTargetBoneId);
        if (!target || !mKeyOwner.skeleton->copyRotationTargetIsValid(*bone, *target)) {
            if (aError) {
                *aError = UILog::tr(
                    "A follow target must be outside this bone's subtree and outside a follow cycle."
                );
            }
            return false;
        }
    }
    const float weight = std::max(0.0f, std::min(1.0f, aWeight));
    const float offsetDeg = std::max(-360.0f, std::min(360.0f, aOffsetDeg));
    const float offsetRad = util::MathUtil::getRadianFromDegree(offsetDeg);

    cmnd::Stack& stack = mProject.commandStack();
    if (mCopyRotationCommand && stack.isModifiable(mCopyRotationCommand)) {
        mCopyRotationCommand->modify(aTargetBoneId, weight, offsetRad);
        return true;
    }

    cmnd::ScopedMacro macro(stack, CmndName::tr("set a bone to follow another"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget.node, TimeKeyType_Pose, mProject.animator().currentFrame().get()
    );
    macro.grabListener(notifier);
    auto* command = new bone::SetCopyRotation(
        *mKeyOwner.skeleton, mSelectedBoneId, aTargetBoneId, weight, offsetRad
    );
    stack.push(command);
    mCopyRotationCommand = command;
    return true;
}

BoneEditor::IkState BoneEditor::selectedIk() const {
    IkState state;
    if (!mKeyOwner.skeleton || mSelectedBoneId <= 0) {
        return state;
    }
    const core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        return state;
    }
    state.hasBone = true;
    state.hasConstraint = bone->hasIkConstraint();
    state.targetBoneId = bone->ikTargetBoneId();
    state.chainLength = bone->ikChainLength();
    return state;
}

bool BoneEditor::setIkConstraint(int aTargetBoneId, int aChainLength, QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) {
            *aError = UILog::tr("The bone is no longer in this rig.");
        }
        return false;
    }
    const int chain = aTargetBoneId > 0 ? std::max(1, std::min(8, aChainLength)) : 0;
    if (aTargetBoneId > 0) {
        const core::Bone2* target = mKeyOwner.skeleton->findBone(aTargetBoneId);
        if (!target || !mKeyOwner.skeleton->ikTargetIsValid(*bone, *target, chain)) {
            if (aError) {
                *aError = UILog::tr(
                    "An IK target must be outside the prospective chain and the effector's subtree."
                );
            }
            return false;
        }
    }
    if (bone->ikTargetBoneId() == aTargetBoneId && bone->ikChainLength() == chain) {
        return true;
    }
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("set an IK target"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget.node, TimeKeyType_Pose, mProject.animator().currentFrame().get()
    );
    macro.grabListener(notifier);
    mProject.commandStack().push(
        new bone::SetIkConstraint(*mKeyOwner.skeleton, mSelectedBoneId, aTargetBoneId, chain)
    );
    resetCurrentTarget();
    return true;
}

BoneEditor::IkPoleState BoneEditor::selectedIkPole() const {
    IkPoleState state;
    if (!mKeyOwner.skeleton || mSelectedBoneId <= 0) {
        return state;
    }
    const core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        return state;
    }
    state.hasBone = true;
    state.hasConstraint = bone->hasIkConstraint();
    state.targetBoneId = bone->ikPoleTargetBoneId();
    return state;
}

bool BoneEditor::setIkPoleTarget(int aTargetBoneId, QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) {
            *aError = UILog::tr("The bone is no longer in this rig.");
        }
        return false;
    }
    if (aTargetBoneId > 0) {
        if (!bone->hasIkConstraint()) {
            if (aError) {
                *aError = UILog::tr("Assign an IK target before choosing a pole.");
            }
            return false;
        }
        const core::Bone2* target = mKeyOwner.skeleton->findBone(aTargetBoneId);
        if (!target || !mKeyOwner.skeleton->ikPoleTargetIsValid(*bone, *target)) {
            if (aError) {
                *aError = UILog::tr(
                    "An IK pole must be outside the chain and effector subtree, and different from the target."
                );
            }
            return false;
        }
    }
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("set an IK pole target"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget.node, TimeKeyType_Pose, mProject.animator().currentFrame().get()
    );
    macro.grabListener(notifier);
    mProject.commandStack().push(
        new bone::SetIkPoleTarget(*mKeyOwner.skeleton, mSelectedBoneId, aTargetBoneId)
    );
    return true;
}

BoneEditor::BoneParentState BoneEditor::selectedBoneParent() const {
    BoneParentState state;
    if (!mKeyOwner.skeleton || mSelectedBoneId <= 0) {
        return state;
    }
    const core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        return state;
    }
    state.hasBone = true;
    state.parentBoneId = bone->parent() ? bone->parent()->boneId() : 0;
    return state;
}

bool BoneEditor::setBoneParent(int aParentBoneId, QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) {
            *aError = UILog::tr("The bone is no longer in this rig.");
        }
        return false;
    }
    core::Bone2* parent = aParentBoneId > 0
        ? mKeyOwner.skeleton->findBone(aParentBoneId) : nullptr;
    if (aParentBoneId > 0 && !parent) {
        if (aError) {
            *aError = UILog::tr("The parent bone is no longer in this rig.");
        }
        return false;
    }
    if (!mKeyOwner.skeleton->reparentTargetIsValid(*bone, parent)) {
        if (aError) {
            *aError = UILog::tr("A bone cannot be reparented under itself or its own subtree.");
        }
        return false;
    }
    const int currentParent = bone->parent() ? bone->parent()->boneId() : 0;
    if (currentParent == aParentBoneId) {
        return true;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("reparent a bone"));
    macro.grabListener(new bone::Notifier(
        mProject, *mTarget.node, *mKeyOwner.key, TimeLineEvent::Type_ChangeKeyValue
    ));
    stack.push(new bone::ReparentBone(*mKeyOwner.skeleton, mSelectedBoneId, aParentBoneId));
    return true;
}

bool BoneEditor::socketSelectionToBone(QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) {
            *aError = UILog::tr("The bone is no longer in this rig.");
        }
        return false;
    }
    if (mPaintSelection.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("Select the layers to socket first.");
        }
        return false;
    }

    QVector<core::ObjectNode*> accepted;
    for (core::ObjectNode* node : mPaintSelection) {
        if (!node || !node->timeLine() || node == mTarget.node) {
            continue;
        }
        // The owner and its ancestors carry the rig itself: binding them to one
        // of the rig's bones would make the rig follow its own hand.
        if (util::TreeUtil::leftContainsRight(*node, *mTarget.node)) {
            continue;
        }
        if (bone->isBinding(*node) || accepted.contains(node)) {
            continue;
        }
        accepted.push_back(node);
    }
    if (accepted.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("Nothing to socket: the selection is the rig, its ancestors, or already bound.");
        }
        return false;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("socket the selection to a bone"));
    macro.grabListener(new bone::Notifier(
        mProject, *mTarget.node, *mKeyOwner.key, TimeLineEvent::Type_ChangeKeyValue
    ));
    for (core::ObjectNode* node : accepted) {
        stack.push(new cmnd::PushBackList<ObjectNode*>(&bone->bindingNodes(), node));
    }
    return true;
}

bool BoneEditor::duplicateSelectedBone(QString* aError) {
    if (!ensureEditableBone(mSelectedBoneId, aError)) {
        return false;
    }
    core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId);
    if (!bone) {
        if (aError) {
            *aError = UILog::tr("The bone is no longer in this rig.");
        }
        return false;
    }

    // The command is collected by the open macro and executes when the macro
    // closes, so the copy is read AFTER this scope (the same order Duplicate
    // layer uses).
    auto* command = new bone::DuplicateBone(*mKeyOwner.skeleton, *bone);
    {
        cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("duplicate a bone"));
        macro.grabListener(new bone::Notifier(
            mProject, *mTarget.node, *mKeyOwner.key, TimeLineEvent::Type_ChangeKeyValue
        ));
        mProject.commandStack().push(command);
    }
    core::Bone2* copy = command->copy();
    if (!copy) {
        if (aError) {
            *aError = UILog::tr("The bone could not be duplicated.");
        }
        return false;
    }
    mSelectedBoneId = copy->boneId();
    if (mCurrent) {
        if (bone::Focuser* focuser = mCurrent->focuser()) {
            focuser->select(*copy);
        }
    }
    notifyBoneList();
    return true;
}

QStringList BoneEditor::rigVariantNames() const {
    return mKeyOwner.skeleton && !mKeyOwner.skeleton->isEmpty()
        ? mKeyOwner.skeleton->variantNames()
        : QStringList();
}

int BoneEditor::authoringRigVariant() const {
    return mKeyOwner.skeleton ? mKeyOwner.skeleton->authoringVariant() : -1;
}

bool BoneEditor::selectRigVariant(int aIndex, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("This layer has no rest rig.");
        }
        return false;
    }
    if (!mKeyOwner.skeleton->setAuthoringVariant(aIndex)) {
        if (aError) {
            *aError = UILog::tr("That rig variant is no longer available.");
        }
        return false;
    }
    mCurrent.reset();
    mSelectedBoneId = 0;
    resetCurrentTarget();
    return true;
}

bool BoneEditor::duplicateRigVariant(QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("This layer has no rest rig.");
        }
        return false;
    }
    if (mKeyOwner.skeleton->variantCount() >= 256) {
        if (aError) {
            *aError = UILog::tr("A rig can have at most 256 variants.");
        }
        return false;
    }
    const int index = mKeyOwner.skeleton->authoringVariant() + 1;
    const QString source = mKeyOwner.skeleton->variantName(index - 1);
    QString name = source + QStringLiteral(" copy");
    for (int suffix = 2; mKeyOwner.skeleton->variantNames().contains(name); ++suffix) {
        name = source + QStringLiteral(" copy %1").arg(suffix);
    }
    if (128 < name.size()) {
        if (aError) {
            *aError = UILog::tr("The variant name is too long.");
        }
        return false;
    }
    const int id = mKeyOwner.skeleton->allocateVariantId();
    if (id <= 0) {
        if (aError) {
            *aError = UILog::tr("The rig has exhausted its variant identifiers.");
        }
        return false;
    }
    const core::BoneKey::Data rest = mKeyOwner.skeleton->rest();
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("duplicate a rig variant"));
    auto* notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget.node, TimeKeyType_Bone, mProject.animator().currentFrame().get()
    );
    macro.grabListener(notifier);
    macro.grabListener(new RigVariantRefresh(mValidity, [this]() { refreshRigVariants(); }));
    mProject.commandStack().push(
        new bone::AddRigVariant(*mKeyOwner.skeleton, index, id, name, rest)
    );
    return true;
}

bool BoneEditor::removeRigVariant(QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("This layer has no rest rig.");
        }
        return false;
    }
    const int index = mKeyOwner.skeleton->authoringVariant();
    if (index <= 0) {
        if (aError) {
            *aError = UILog::tr("The base rig variant cannot be removed.");
        }
        return false;
    }
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("remove a rig variant"));
    auto* notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget.node, TimeKeyType_Bone, mProject.animator().currentFrame().get()
    );
    macro.grabListener(notifier);
    macro.grabListener(new RigVariantRefresh(mValidity, [this]() { refreshRigVariants(); }));
    mProject.commandStack().push(new bone::RemoveRigVariant(*mKeyOwner.skeleton, index));
    return true;
}

bool BoneEditor::renameRigVariant(const QString& aName, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("This layer has no rest rig.");
        }
        return false;
    }
    const QString name = aName.trimmed();
    if (name.isEmpty() || 128 < name.size()) {
        if (aError) {
            *aError = UILog::tr("Enter a variant name of 1 to 128 characters.");
        }
        return false;
    }
    const int index = mKeyOwner.skeleton->authoringVariant();
    if (mKeyOwner.skeleton->variantNames().contains(name)) {
        if (aError) {
            *aError = UILog::tr("That rig variant name is already in use.");
        }
        return false;
    }
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("rename a rig variant"));
    macro.grabListener(new BoneListRefresh(mValidity, [this]() { notifyBoneList(); }));
    mProject.commandStack().push(new bone::RenameRigVariant(*mKeyOwner.skeleton, index, name));
    return true;
}

void BoneEditor::refreshRigVariants() {
    if (!mTarget.node || !mKeyOwner.skeleton) {
        return;
    }
    mCurrent.reset();
    mSelectedBoneId = 0;
    resetCurrentTarget();
}

void BoneEditor::notifyBoneList() { emit onBoneListChanged(); }

QVector<core::Skeleton::ValidationIssue> BoneEditor::validationIssues() const {
    return mKeyOwner.skeleton ? mKeyOwner.skeleton->validationIssues()
                              : QVector<core::Skeleton::ValidationIssue>();
}

bool BoneEditor::hasRestRig() const {
    return mKeyOwner.skeleton && !mKeyOwner.skeleton->isEmpty();
}

bool BoneEditor::isLegacyMultiRig() const {
    return mKeyOwner.key && !mKeyOwner.skeleton && mTarget.node && mTarget.node->timeLine()
        && mTarget.node->timeLine()->map(TimeKeyType_Bone).size() > 1;
}

int BoneEditor::legacyBoneKeyCount() const {
    return isLegacyMultiRig() ? mTarget.node->timeLine()->map(TimeKeyType_Bone).size() : 0;
}

void BoneEditor::flushPendingWork() {
    if (mCurrent) {
        mCurrent->flushPendingWork();
    }
}

bone::WeightState BoneEditor::weightsState() const {
    return mCurrent ? mCurrent->weightState() : bone::WeightState();
}

bool BoneEditor::bakeWeights(bool aReplace, QString* aError) {
    return mCurrent && mCurrent->bakeWeights(aReplace, aError);
}

bool BoneEditor::revertWeights(QString* aError) { return mCurrent && mCurrent->revertWeights(aError); }

bool BoneEditor::clearWeights(QString* aError) { return mCurrent && mCurrent->clearWeights(aError); }

bool BoneEditor::pruneWeights(QString* aError) { return mCurrent && mCurrent->pruneWeights(aError); }

void BoneEditor::notifyWeightsState() { onWeightsStateChanged(); }

void BoneEditor::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
#if 0
    if (mKeyOwner.key)
    {
        bone::GeoBuilder builder(mKeyOwner.key->data().topBones());


        const QColor color[4] = {
            QColor(255, 0, 0, 255),
            QColor(0, 255, 0, 255),
            QColor(0, 0, 255, 255),
            QColor(0, 0,   0, 255) };
        int colorIndex = 0;

        for (auto& infl : builder.influence())
        {
            QPolygonF drawInfl = infl;
            for (int i = 0; i < drawInfl.count(); ++i)
            {
                drawInfl[i] = aInfo.camera.toScreenPos(drawInfl[i]);
            }

            const QBrush brush(color[colorIndex]);
            aPainter.setBrush(brush);
            aPainter.setPen(QPen(brush, 2, Qt::SolidLine));

            //if (colorIndex == 2) qDebug() << drawInfl;
            aPainter.drawPolyline(drawInfl);
            colorIndex = (colorIndex + 1) % 4;
        }
    }
#endif

    if (mCurrent) {
        mCurrent->setConstraintsVisible(mParam.showConstraints);
        return mCurrent->renderQt(aInfo, aPainter);
    }
}

void BoneEditor::finalize() {
    mCurrent.reset();
    mRestPositionCommand = nullptr;
    mRestPositionBoneId = 0;
    mRestAngleCommand = nullptr;
    mRestAngleBoneId = 0;
    mEnvelopeCommand = nullptr;
    mEnvelopeBoneId = 0;
    mKeyOwner.deleteOwnsKey();
    mTarget.clear();
}

void BoneEditor::resetCurrentTarget(QString* aMessage) {
    mCurrent.reset();
    mKeyOwner.deleteOwnsKey();

    // read srt matrix
    if (mTarget) {
        XC_PTR_ASSERT(mTarget->timeLine());

        bool success = false;
        mTarget.mtx = mTarget->timeLine()->current().srt().worldCSRTMatrix();
        mTarget.invMtx = mTarget.mtx.inverted(&success);
        if (!success) {
            mTarget.node = nullptr;
            if (aMessage) {
                *aMessage = UILog::tr("An object with invalid pose was given.");
            }
        }
    }

    if (mTarget) {
        initializeKey(*mTarget->timeLine());
        createMode();
    }

    // A recreated mode has an empty focuser; re-apply the outliner's selection so
    // the canvas highlight and the row agree.
    if (mCurrent && mSelectedBoneId && mKeyOwner.skeleton) {
        if (core::Bone2* bone = mKeyOwner.skeleton->findBone(mSelectedBoneId)) {
            if (bone::Focuser* focuser = mCurrent->focuser()) {
                focuser->select(*bone);
            }
        }
    }
    notifyWeightsState();
    notifyBoneList();
}

void BoneEditor::createMode() {
    mCurrent.reset();

    if (!mTarget || !mKeyOwner.key)
        return;

    switch (mParam.mode) {
    case BoneEditMode_Create:
        mCurrent.reset(new bone::CreateMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_Delete:
        mCurrent.reset(new bone::DeleteMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_MoveJoint:
        mCurrent.reset(new bone::MoveJointMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_BindNodes:
        mCurrent.reset(new bone::BindNodesMode(mProject, mTarget, mKeyOwner, mGraphicStyle));
        break;

    case BoneEditMode_Influence:
        mCurrent.reset(new bone::InfluenceMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_PaintInfl:
    case BoneEditMode_EraseInfl:
        // One envelope brush. The old EraseInfl enum value is kept only because
        // the mode index is persisted; Ctrl (or the +/- row) is the direction.
        mCurrent.reset(new bone::PaintInflMode(mProject, mTarget, mKeyOwner));
        break;

    case BoneEditMode_PaintWeights:
        mCurrent.reset(new bone::PaintWeightsMode(
            mProject, mTarget, mKeyOwner, mUILogger, [this]() { notifyWeightsState(); }
        ));
        break;

    case BoneEditMode_Ik:
        mCurrent.reset(new bone::IkMode(mProject, mTarget, mKeyOwner, mUILogger));
        break;

    default:
        break;
    }
    if (mCurrent) {
        mCurrent->updateParam(mParam);
        // The selection may outlive the mode (a frame or key rebuilt it); the
        // authored-weight mode must start on the same scope the panel showed.
        mCurrent->setPaintSelection(mPaintSelection);
    }
}

void BoneEditor::initializeKey(TimeLine& aLine) {
    // The rest rig is not keyed. Editing a bone never creates a timeline key.
    if (Skeleton* skeleton = aLine.skeleton()) {
        mKeyOwner.key = &skeleton->restKey();
        // The rest key is not a timeline key, but the bone modes read its frame
        // as the mesh frame their bake/paint operate on. That frame is the rig's
        // bind frame, not wherever the playhead happens to be.
        mKeyOwner.key->setFrame(skeleton->bindFrame());
        mKeyOwner.ownsKey = false;
        mKeyOwner.skeleton = skeleton;
        skeleton->updateRestRuntimeState(mProject.currentTimeInfo());
        return;
    }

    mKeyOwner.skeleton = nullptr;

    const TimeLine::MapType& map = aLine.map(TimeKeyType_Bone);
    const int frame = mProject.animator().currentFrame().get();

    if (map.contains(frame)) {
        mKeyOwner.key = static_cast<BoneKey*>(map.value(frame));
        XC_PTR_ASSERT(mKeyOwner.key);
        mKeyOwner.ownsKey = false;
        return;
    }

    // A legacy multi-rig file (several BoneKeys) has no rest key. Edit the rig
    // that is in force at the playhead instead of allocating an empty one: the
    // old path made a one-bone skeleton from this frame onward.
    if (const TimeKey* active = TimeKeyGatherer::findLastKey(map, Frame(frame))) {
        TIMEKEY_PTR_TYPE_ASSERT(active, Bone);
        mKeyOwner.key = const_cast<BoneKey*>(static_cast<const BoneKey*>(active));
        mKeyOwner.ownsKey = false;
        return;
    }

    // No rig on this node yet. A new empty skeleton is invisible and does not
    // serialize until its first bone exists; the first edit command fills it.
    Skeleton& skeleton = aLine.ensureSkeleton();
    if (skeleton.topBones().isEmpty()) {
        skeleton.setBindFrame(frame);
    }
    mKeyOwner.key = &skeleton.restKey();
    mKeyOwner.key->setFrame(skeleton.bindFrame());
    mKeyOwner.ownsKey = false;
    mKeyOwner.skeleton = &skeleton;
}

} // namespace ctrl
