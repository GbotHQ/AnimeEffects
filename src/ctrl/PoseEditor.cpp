#include "core/TimeKeyExpans.h"
#include "core/KeyingPolicy.h"
#include "core/Skeleton.h"
#include "core/ObjectNodeUtil.h"
#include "ctrl/PoseEditor.h"
#include "ctrl/bone/bone_Focuser.h"
#include "ctrl/bone/bone_Renderer.h"
#include "ctrl/bone/bone_SetBoneDisplay.h"
#include "ctrl/pose/pose_TransBoneMode.h"
#include "ctrl/pose/pose_DrawBoneMode.h"
#include "ctrl/pose/pose_ErasePoseMode.h"
#include "ctrl/pose/pose_ScaleBoneMode.h"
#include "ctrl/pose/pose_PresetCommands.h"
#include "ctrl/pose/pose_SkeletonCommand.h"
#include "ctrl/pose/pose_SkeletonVariantCommand.h"
#include "ctrl/TimeLineUtil.h"
#include "cmnd/ScopedMacro.h"
#include "ctrl/CmndName.h"
#include "ctrl/pose/pose_TranslateBoneMode.h"
#include "ctrl/pose/pose_TransformBoneMode.h"
#include "util/MathUtil.h"
#include <algorithm>
#include <cmath>

using namespace core;

namespace ctrl {

namespace {

// A rig-library or display command changed through exec, undo or redo: the
// panel's rows/state are stale until the host re-reads them.
class PoseRefresh: public cmnd::Listener {
public:
    PoseRefresh(util::LifeLink& aLife, std::function<void()> aFn):
        mValid(), mFn(std::move(aFn)) { mValid = aLife; }
    void onExecuted() override { if (mValid.isLinking()) mFn(); }
    void onUndone() override { if (mValid.isLinking()) mFn(); }
    void onRedone() override { if (mValid.isLinking()) mFn(); }

private:
    util::LifeLink::Node mValid;
    std::function<void()> mFn;
};

} // namespace

PoseEditor::PoseEditor(Project& aProject, UILogger& aUILogger):
    mProject(aProject), mUILogger(aUILogger), mParam(), mTarget(), mKeyOwner(), mCurrent() {}

PoseEditor::~PoseEditor() { finalize(); }

bool PoseEditor::setTarget(core::ObjectNode* aTarget) {
    finalize();
    mSelectedBoneId = 0;
    mSelectedBoneIds.clear();
    mPoseClipboard.clear();

    if (!aTarget || !aTarget->timeLine())
        return false;

    mTarget.node = aTarget;
    QString message;
    resetCurrentTarget(&message);

    if (!message.isEmpty()) {
        mUILogger.pushLog(UILog::tr("Pose Editor : ") + message, UILogType_Warn);
    }
    notifyPosePresets();

    return mTarget && mKeyOwner;
}

void PoseEditor::updateParam(const PoseParam& aParam) {
    const PoseParam prev = mParam;
    mParam = aParam;

    if (prev.mode != mParam.mode
        || prev.autoKey != mParam.autoKey
        || prev.onionSkin != mParam.onionSkin
        || prev.onionSkinBefore != mParam.onionSkinBefore
        || prev.onionSkinAfter != mParam.onionSkinAfter) {
        invalidateOnionCache();
        resetCurrentTarget();
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

bool PoseEditor::updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) {
    bool updated = false;
    if (mCurrent) {
        updated = mCurrent->updateCursor(aCamera, aCursor);
        if (mCurrent->focuser()) {
            syncSelectionFromFocuser();
        }
    }
    return updated;
}

Qt::CursorShape PoseEditor::cursorShape() const {
    return mCurrent ? mCurrent->cursorShape() : Qt::ArrowCursor;
}

QCursor PoseEditor::cursor() const {
    return mCurrent ? mCurrent->cursor() : QCursor(Qt::ArrowCursor);
}

void PoseEditor::updateEvent(EventType aType) {
    if (mUpdating > 0) {
        return;
    }
    if (aType == EventType_Tree) {
        finalize();
        onBoneListChanged();
        return;
    }
    invalidateOnionCache();
    // An open drag's OWN key announcement can arrive here as a TimeKey event. The
    // mode is the object making that call; resetting the target would delete it
    // while its method is still running, and the next sample would find a fresh
    // mode with no press. Driver::updateCursor's mOnUpdating scope already keeps
    // the common path out; this covers an announcement from outside it (an undo
    // during the press, a deferred listener). Frames, tree edits and resources
    // still reset.
    if (aType == EventType_TimeKey && mCurrent && mCurrent->isEditing()) {
        return;
    }
    resetCurrentTarget();
}

void PoseEditor::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
    if (mTarget && mKeyOwner.key && mCurrent) {
        renderOnionSkin(aInfo, aPainter);
        mCurrent->setConstraintsVisible(mParam.showConstraints);
        mCurrent->renderQt(aInfo, aPainter);
    }
}

void PoseEditor::invalidateOnionCache() {
    mOnionCache = OnionCache();
}

void PoseEditor::renderOnionSkin(const RenderInfo& aInfo, QPainter& aPainter) {
    if (!mParam.onionSkin || !mKeyOwner.skeleton) {
        return;
    }
    const int before = std::max(0, std::min(5, mParam.onionSkinBefore));
    const int after = std::max(0, std::min(5, mParam.onionSkinAfter));
    if (before == 0 && after == 0) {
        return;
    }
    const TimeInfo currentTime = mProject.currentTimeInfo();
    const float currentFrame = currentTime.frame.getDecimal();
    const bool cacheValid = mOnionCache.revision == mKeyOwner.skeleton->revision()
        && mOnionCache.frame == currentFrame
        && mOnionCache.rangeMin == currentTime.frameRange.min()
        && mOnionCache.rangeMax == currentTime.frameRange.max()
        && mOnionCache.before == before && mOnionCache.after == after;

    if (!cacheValid) {
        mOnionCache = OnionCache();
        mOnionCache.revision = mKeyOwner.skeleton->revision();
        mOnionCache.frame = currentFrame;
        mOnionCache.rangeMin = currentTime.frameRange.min();
        mOnionCache.rangeMax = currentTime.frameRange.max();
        mOnionCache.before = before;
        mOnionCache.after = after;

        const auto addGhost = [&](int aOffset, int aDistance, int aSteps) {
            TimeInfo ghostTime = currentTime;
            ghostTime.frame = currentTime.frame.added(aOffset);
            if (!ghostTime.frameRange.contains(ghostTime.frame.getDecimal())) {
                return;
            }
            auto ghost = std::make_unique<PoseKey::Data>();
            mKeyOwner.skeleton->samplePose(ghostTime, *ghost);
            const float fade = 1.0f - float(aDistance - 1) / float(std::max(1, aSteps - 1));
            mOnionCache.ghosts.push_back(OnionGhost{
                std::move(ghost), 0.16f + 0.28f * fade
            });
        };
        for (int distance = before; distance >= 1; --distance) {
            addGhost(-distance, distance, before);
        }
        for (int distance = after; distance >= 1; --distance) {
            addGhost(distance, distance, after);
        }
        // Ghost sampling updates the Skeleton's runtime variant. Restore the
        // current scratch before the active mode or the viewport reads it.
        mKeyOwner.skeleton->samplePose(currentTime, mKeyOwner.key->data());
    }

    for (const OnionGhost& ghost : mOnionCache.ghosts) {
        bone::Renderer renderer(aPainter, aInfo);
        renderer.setAntialiasing(true);
        renderer.setShadow(true);
        renderer.setShadowOpacity(ghost.opacity);
        renderer.setTargetMatrix(mTarget.mtx);
        renderer.setFocusConnector(false);
        renderer.setConstraintsVisible(false);
        renderer.renderBones(ghost.pose->topBones());
    }
}

void PoseEditor::finalize() {
    invalidateOnionCache();
    mCurrent.reset();
    mChannelCommand = nullptr;
    mChannelCommandBoneId = 0;
    mChannelCommandChannel = -1;
    mKeyOwner.deleteOwnsKey();
    mTarget.clear();
}

void PoseEditor::resetCurrentTarget(QString* aMessage) {
    invalidateOnionCache();
    mCurrent.reset();
    mChannelCommand = nullptr;
    mChannelCommandBoneId = 0;
    mChannelCommandChannel = -1;
    mKeyOwner.deleteOwnsKey();

    // read srt matrix
    if (mTarget) {
        XC_PTR_ASSERT(mTarget->timeLine());
        auto& current = mTarget->timeLine()->current();

        bool success = false;

        if (current.bone().isAffectedByBinding()) {
            mTarget.mtx = current.bone().worldCSRTMatrix();
        } else {
            mTarget.mtx = current.srt().worldCSRTMatrix();
        }

        mTarget.invMtx = mTarget.mtx.inverted(&success);
        if (!success) {
            mTarget.node = nullptr;
            if (aMessage) {
                *aMessage = UILog::tr("An object with invalid posture was given.");
            }
        }
    }

    if (mTarget) {
        if (initializeKey(*mTarget->timeLine())) {
            switch (mParam.mode) {
            case PoseEditMode_Move:
                mCurrent.reset(new pose::TransBoneMode(mProject, mTarget, mKeyOwner, mUILogger));
                break;

            case PoseEditMode_Draw:
                mCurrent.reset(new pose::DrawBoneMode(mProject, mTarget, mKeyOwner));
                break;

            case PoseEditMode_Erase:
                mCurrent.reset(new pose::ErasePoseMode(mProject, mTarget, mKeyOwner));
                break;

            case PoseEditMode_Scale:
                // A scale is not representable in a legacy PoseKey (its Bone2
                // payload has no scale field and the old pipeline is closed to
                // new channels). The rest rig is the one document that carries it.
                if (mKeyOwner.skeleton) {
                    mCurrent.reset(new pose::ScaleBoneMode(mProject, mTarget, mKeyOwner, mUILogger));
                } else if (aMessage) {
                    *aMessage = UILog::tr(
                        "Scaling a pose needs a rest rig; this layer still uses a legacy bone key."
                    );
                }
                break;

            case PoseEditMode_Translate:
                // The legacy PoseKey pipeline had no translate channel either;
                // the rest rig's per-bone Position channels are the document.
                if (mKeyOwner.skeleton) {
                    mCurrent.reset(new pose::TranslateBoneMode(mProject, mTarget, mKeyOwner));
                } else if (aMessage) {
                    *aMessage = UILog::tr(
                        "Moving a pose needs a rest rig; this layer still uses a legacy bone key."
                    );
                }
                break;

            case PoseEditMode_Transform:
                if (mKeyOwner.skeleton) {
                    mCurrent.reset(new pose::TransformBoneMode(
                        mProject, mTarget, mKeyOwner, mUILogger
                    ));
                } else {
                    // A legacy bone key can only rotate; keep the historical
                    // bend gesture instead of refusing the tool outright.
                    mCurrent.reset(new pose::TransBoneMode(
                        mProject, mTarget, mKeyOwner, mUILogger
                    ));
                }
                break;

            default:
                break;
            }
            if (mCurrent) {
                mCurrent->updateParam(mParam);
                QVector<int> surviving;
                for (int boneId : mSelectedBoneIds) {
                    if (findPoseBone(boneId)) {
                        surviving.push_back(boneId);
                    }
                }
                mSelectedBoneIds = surviving;
                if (!mSelectedBoneIds.contains(mSelectedBoneId)) {
                    mSelectedBoneId = mSelectedBoneIds.isEmpty() ? 0 : mSelectedBoneIds.last();
                }
                applySelectionToFocuser();
            }
        } else {
            if (aMessage) {
                *aMessage = UILog::tr("There are no bones in the selected layer that can be posed.");
            }
        }
    }
    if (!mCurrent) {
        mSelectedBoneId = 0;
        mSelectedBoneIds.clear();
    }
    onBoneListChanged();
}

bool PoseEditor::initializeKey(TimeLine& aLine) {
    // A rest rig has no PoseKey. The scratch PoseKey is the focus/render copy of
    // the sampled channels; the document write is SkeletonPoseCommand.
    if (Skeleton* skeleton = aLine.skeleton()) {
        if (!mKeyOwner.key || !mKeyOwner.ownsKey) {
            mKeyOwner.key = new PoseKey();
            mKeyOwner.ownsKey = true;
        }
        mKeyOwner.skeleton = skeleton;
        mKeyOwner.parent = nullptr;
        const core::TimeInfo time = mProject.currentTimeInfo();
        skeleton->setAuthoringVariant(skeleton->variantIndexAt(time));
        skeleton->samplePose(time, mKeyOwner.key->data());
        return true;
    }

    mKeyOwner.skeleton = nullptr;
    const TimeLine::MapType& map = aLine.map(TimeKeyType_Pose);
    TimeKeyExpans& current = aLine.current();
    const int frame = mProject.animator().currentFrame().get();

    if (map.contains(frame)) {
        // a key is exists
        mKeyOwner.key = static_cast<PoseKey*>(map.value(frame));
        XC_PTR_ASSERT(mKeyOwner.key);
        mKeyOwner.ownsKey = false;
        mKeyOwner.parent = mKeyOwner.key->parent();
        return true;
    }
    if (current.bone().areaKey()) {
        // create new key
        mKeyOwner.key = new PoseKey();
        mKeyOwner.ownsKey = true;
        mKeyOwner.parent = current.bone().areaKey();

        if (current.bone().areaKey() == current.poseParent()) {
            // copy blended pose
            mKeyOwner.key->data() = current.pose();
        } else {
            // create from original bones
            mKeyOwner.key->data().createBonesBy(*current.bone().areaKey());
        }
        const util::Easing::Param aParam = util::Easing::defaultParam();
        mKeyOwner.key->data().easing(0) = aParam;
        return true;
    }

    return false;
}

core::Bone2* PoseEditor::findPoseBone(int aBoneId) const {
    if (!mKeyOwner.key) {
        return nullptr;
    }
    for (core::Bone2* top : mKeyOwner.key->data().topBones()) {
        for (core::Bone2::Iterator itr(top); itr.hasNext();) {
            core::Bone2* bone = itr.next();
            if (bone->boneId() == aBoneId) {
                return bone;
            }
        }
    }
    return nullptr;
}

void PoseEditor::applySelectionToFocuser() {
    if (!mCurrent || !mCurrent->focuser()) {
        return;
    }
    bone::Focuser* focuser = mCurrent->focuser();
    focuser->clearSelection();
    for (int boneId : mSelectedBoneIds) {
        if (core::Bone2* bone = findPoseBone(boneId)) {
            focuser->select(*bone);
        }
    }
}

void PoseEditor::syncSelectionFromFocuser() {
    if (!mCurrent || !mCurrent->focuser()) {
        return;
    }
    QVector<int> ids;
    for (const core::Bone2* bone : mCurrent->focuser()->selectingBones()) {
        ids.push_back(bone->boneId());
    }
    const int primary = ids.isEmpty() ? 0 : ids.last();
    if (ids == mSelectedBoneIds && primary == mSelectedBoneId) {
        return;
    }
    mSelectedBoneIds = ids;
    mSelectedBoneId = primary;
    onBoneListChanged();
}

QVector<PoseEditor::BoneRow> PoseEditor::boneRows() const {
    QVector<BoneRow> rows;
    if (!mKeyOwner.key) {
        return rows;
    }
    const core::TimeInfo time = mProject.currentTimeInfo();
    const auto walk = [&](core::Bone2& aBone, int aDepth, bool aHiddenByParent,
                          auto&& aSelf) -> void {
        BoneRow row;
        row.id = aBone.boneId();
        row.name = mKeyOwner.skeleton
            ? mKeyOwner.skeleton->boneLabel(row.id)
            : QStringLiteral("Bone %1").arg(rows.size() + 1);
        row.depth = aDepth;
        row.selected = mSelectedBoneIds.contains(row.id);
        row.ikDriven = mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(row.id, time);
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
            const core::Bone2* target = findPoseBone(aBone.ikTargetBoneId());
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

bool PoseEditor::selectBone(int aBoneId, bool aAdditive) {
    core::Bone2* selected = findPoseBone(aBoneId);
    if (!selected) {
        return false;
    }
    if (aAdditive) {
        if (mSelectedBoneIds.contains(aBoneId)) {
            mSelectedBoneIds.removeAll(aBoneId);
            if (mSelectedBoneId == aBoneId) {
                mSelectedBoneId = mSelectedBoneIds.isEmpty() ? 0 : mSelectedBoneIds.last();
            }
        } else {
            mSelectedBoneIds.push_back(aBoneId);
            mSelectedBoneId = aBoneId;
        }
    } else {
        mSelectedBoneIds = {aBoneId};
        mSelectedBoneId = aBoneId;
    }
    applySelectionToFocuser();
    onBoneListChanged();
    return true;
}

bool PoseEditor::selectBoneRange(int aBoneId, bool aAdditive) {
    const QVector<BoneRow> rows = boneRows();
    int targetIndex = -1;
    int anchorIndex = -1;
    for (int i = 0; i < rows.size(); ++i) {
        if (rows.at(i).id == aBoneId) {
            targetIndex = i;
        }
        if (rows.at(i).id == mSelectedBoneId) {
            anchorIndex = i;
        }
    }
    if (targetIndex < 0) {
        return false;
    }
    if (anchorIndex < 0) {
        return selectBone(aBoneId, aAdditive);
    }

    QVector<int> next = aAdditive ? mSelectedBoneIds : QVector<int>();
    const int first = std::min(anchorIndex, targetIndex);
    const int last = std::max(anchorIndex, targetIndex);
    for (int i = first; i <= last; ++i) {
        if (!next.contains(rows.at(i).id)) {
            next.push_back(rows.at(i).id);
        }
    }
    next.removeAll(aBoneId);
    next.push_back(aBoneId);
    mSelectedBoneIds = next;
    mSelectedBoneId = aBoneId;
    applySelectionToFocuser();
    onBoneListChanged();
    return true;
}

bool PoseEditor::commitBoneDisplay(
    int aBoneId, const core::Skeleton::BoneDisplayState& aState, QString* aError
) {
    if (!mKeyOwner.skeleton || !findPoseBone(aBoneId)) {
        if (aError) *aError = UILog::tr("The bone is no longer in this rig.");
        return false;
    }
    const auto previous = mKeyOwner.skeleton->boneDisplayState(aBoneId);
    if (previous.hidden == aState.hidden && previous.locked == aState.locked) {
        return true;
    }
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("set bone display state"));
    macro.grabListener(new PoseRefresh(mValidity, [this]() { resetCurrentTarget(); }));
    mProject.commandStack().push(
        new bone::SetBoneDisplay(*mKeyOwner.skeleton, aBoneId, aState)
    );
    return true;
}

bool PoseEditor::setBoneHidden(int aBoneId, bool aHidden, QString* aError) {
    auto state = mKeyOwner.skeleton
        ? mKeyOwner.skeleton->boneDisplayState(aBoneId) : core::Skeleton::BoneDisplayState();
    state.hidden = aHidden;
    return commitBoneDisplay(aBoneId, state, aError);
}

bool PoseEditor::setBoneLocked(int aBoneId, bool aLocked, QString* aError) {
    auto state = mKeyOwner.skeleton
        ? mKeyOwner.skeleton->boneDisplayState(aBoneId) : core::Skeleton::BoneDisplayState();
    state.locked = aLocked;
    return commitBoneDisplay(aBoneId, state, aError);
}

bool PoseEditor::commitAllBoneDisplay(bool aShow, bool aUnlock, QString* aError) {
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
    macro.grabListener(new PoseRefresh(mValidity, [this]() { resetCurrentTarget(); }));
    for (int i = 0; i < changes.size(); ++i) {
        mProject.commandStack().push(
            new bone::SetBoneDisplay(*mKeyOwner.skeleton, ids.at(i), changes.at(i))
        );
    }
    return true;
}

bool PoseEditor::showAllBones(QString* aError) {
    return commitAllBoneDisplay(true, false, aError);
}

bool PoseEditor::unlockAllBones(QString* aError) {
    return commitAllBoneDisplay(false, true, aError);
}

bool PoseEditor::hideUnselectedBones(QString* aError) {
    if (!mKeyOwner.skeleton || mSelectedBoneIds.isEmpty()) {
        if (aError) *aError = UILog::tr("Select a bone first.");
        return false;
    }
    QVector<int> ids;
    QVector<core::Skeleton::BoneDisplayState> changes;
    for (int boneId : mKeyOwner.skeleton->boneIds()) {
        if (mSelectedBoneIds.contains(boneId)) continue;
        auto state = mKeyOwner.skeleton->boneDisplayState(boneId);
        if (!state.hidden) {
            state.hidden = true;
            ids.push_back(boneId);
            changes.push_back(state);
        }
    }
    if (changes.isEmpty()) return true;
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("set bone display state"));
    macro.grabListener(new PoseRefresh(mValidity, [this]() { resetCurrentTarget(); }));
    for (int i = 0; i < changes.size(); ++i) {
        mProject.commandStack().push(
            new bone::SetBoneDisplay(*mKeyOwner.skeleton, ids.at(i), changes.at(i))
        );
    }
    return true;
}

PoseEditor::PoseChannelState PoseEditor::selectedPoseChannels() const {
    PoseChannelState state;
    core::Bone2* bone = findPoseBone(mSelectedBoneId);
    if (!bone) {
        return state;
    }
    state.hasBone = true;
    state.supportsTransform = mKeyOwner.skeleton != nullptr;
    const core::TimeInfo time = mProject.currentTimeInfo();
    state.ikDriven = mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(bone->boneId(), time);
    state.hasIkConstraint = bone->hasIkConstraint();
    state.ikWeight = bone->ikWeightRuntime();
    state.hidden = bone->isHidden();
    state.locked = bone->isLocked();
    state.editable = state.supportsTransform && !state.ikDriven && !state.hidden && !state.locked;
    state.rotateDeg = util::MathUtil::getDegreeFromRadian(bone->rotate());
    state.translate = bone->translate();
    state.scale = bone->scale();
    return state;
}

bool PoseEditor::setSelectedPoseChannel(int aChannel, float aValue, QString* aError) {
    struct UpdatingGuard {
        int& count;
        explicit UpdatingGuard(int& aCount): count(aCount) { ++count; }
        ~UpdatingGuard() { --count; }
    } guard(mUpdating);

    core::Bone2* bone = findPoseBone(mSelectedBoneId);
    if (!bone) {
        if (aError) *aError = UILog::tr("Select a bone first.");
        return false;
    }
    if (!mKeyOwner.skeleton) {
        if (aError) *aError = UILog::tr("Precise pose fields need a rest rig.");
        return false;
    }
    const core::TimeInfo time = mProject.currentTimeInfo();
    const bool ikDriven = mKeyOwner.skeleton->isIkDriven(bone->boneId(), time);
    const bool weightEdit = aChannel == core::Skeleton::Channel_IkWeight;
    if (weightEdit && !bone->hasIkConstraint()) {
        if (aError) *aError = UILog::tr("Assign an IK constraint before editing its weight.");
        return false;
    }
    if (ikDriven && !weightEdit) {
        if (aError) {
            *aError = UILog::tr("This bone is driven by IK. Pose its target or control bone instead.");
        }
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
    const core::ChannelSpec spec = core::Skeleton::channelSpecFor(aChannel);
    if (!spec.valid) {
        if (aError) *aError = UILog::tr("That bone channel cannot be edited.");
        return false;
    }
    const float value = std::max(spec.minValue, std::min(spec.maxValue, aValue));
    const int frame = mProject.animator().currentFrame().get();
    cmnd::Stack& stack = mProject.commandStack();
    int firstChannel = aChannel;
    int channelCount = 1;
    if (aChannel == core::Skeleton::Channel_TranslateX
        || aChannel == core::Skeleton::Channel_TranslateY) {
        firstChannel = core::Skeleton::Channel_TranslateX;
        channelCount = 2;
    } else if (aChannel == core::Skeleton::Channel_ScaleX
               || aChannel == core::Skeleton::Channel_ScaleY) {
        firstChannel = core::Skeleton::Channel_ScaleX;
        channelCount = 2;
    }
    const bool writesKey = keying::createsKeyOnEdit(
        *mKeyOwner.skeleton, bone->boneId(), firstChannel, channelCount, mParam.autoKey
    );

    if (mChannelCommand && stack.isModifiable(mChannelCommand)
        && mChannelCommandBoneId == bone->boneId()
        && mChannelCommandChannel == aChannel) {
        mChannelCommand->modifyValue(value);
    } else {
        cmnd::ScopedMacro macro(stack, CmndName::tr("set a bone pose channel"));
        const auto edit = pose::SkeletonPoseCommand::capture(
            *mKeyOwner.skeleton, *bone, frame, aChannel, value, writesKey
        );
        auto* notifier = new TimeLineUtil::Notifier(mProject);
        notifier->event().setType(
            edit.writesKey && !edit.hadKey ? TimeLineEvent::Type_PushKey
                                           : TimeLineEvent::Type_ChangeKeyValue
        );
        notifier->event().pushTarget(*mTarget.node, TimeKeyType_Pose, frame);
        macro.grabListener(notifier);
        mChannelCommand = new pose::SkeletonPoseCommand(
            *mKeyOwner.skeleton, frame, QVector<pose::SkeletonPoseCommand::Edit>{ edit }
        );
        mChannelCommandBoneId = bone->boneId();
        mChannelCommandChannel = aChannel;
        stack.push(mChannelCommand);
    }

    mKeyOwner.skeleton->samplePose(mProject.currentTimeInfo(), mKeyOwner.key->data());
    onBoneListChanged();
    return true;
}

QStringList PoseEditor::posePresetNames() const {
    QStringList names;
    if (mKeyOwner.skeleton) {
        for (const core::Skeleton::PosePreset& preset : mKeyOwner.skeleton->posePresets()) {
            names << preset.name;
        }
    }
    return names;
}

bool PoseEditor::applyPosePreset(int aIndex, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("Pose presets need a rest rig.");
        }
        return false;
    }
    if (aIndex < 0 || aIndex >= mKeyOwner.skeleton->posePresets().size()) {
        if (aError) {
            *aError = UILog::tr("Select a pose preset first.");
        }
        return false;
    }
    const core::Skeleton::PosePreset preset = mKeyOwner.skeleton->posePresets().at(aIndex);
    const int frame = mProject.animator().currentFrame().get();

    QVector<pose::SkeletonPoseCommand::Edit> edits;
    for (auto itr = preset.bones.constBegin(); itr != preset.bones.constEnd(); ++itr) {
        const core::Bone2* bone = mKeyOwner.skeleton->findBone(itr.key());
        if (!bone || bone->isHidden() || bone->isLocked()) {
            continue;
        }
        const core::Skeleton::PoseValue& value = itr.value();
        edits.push_back(pose::SkeletonPoseCommand::capture(
            *mKeyOwner.skeleton, *bone, frame, core::Skeleton::Channel_Rotate, value.rotate
        ));
        edits.push_back(pose::SkeletonPoseCommand::capture(
            *mKeyOwner.skeleton, *bone, frame, core::Skeleton::Channel_TranslateX, value.translate.x()
        ));
        edits.push_back(pose::SkeletonPoseCommand::capture(
            *mKeyOwner.skeleton, *bone, frame, core::Skeleton::Channel_TranslateY, value.translate.y()
        ));
        edits.push_back(pose::SkeletonPoseCommand::capture(
            *mKeyOwner.skeleton, *bone, frame, core::Skeleton::Channel_ScaleX, value.scale.x()
        ));
        edits.push_back(pose::SkeletonPoseCommand::capture(
            *mKeyOwner.skeleton, *bone, frame, core::Skeleton::Channel_ScaleY, value.scale.y()
        ));
        if (bone->hasIkConstraint()) {
            edits.push_back(pose::SkeletonPoseCommand::capture(
                *mKeyOwner.skeleton, *bone, frame, core::Skeleton::Channel_IkWeight, value.ikWeight
            ));
        }
    }
    if (edits.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("The pose preset names no bone in this rig.");
        }
        return false;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("apply a pose preset"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget.node, TimeKeyType_Pose, mProject.animator().currentFrame().get()
    );
    macro.grabListener(notifier);
    stack.push(new pose::SkeletonPoseCommand(*mKeyOwner.skeleton, frame, edits));
    return true;
}

bool PoseEditor::savePosePreset(const QString& aName, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("Pose presets need a rest rig.");
        }
        return false;
    }
    const QString name = aName.trimmed();
    if (name.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("Name the pose first.");
        }
        return false;
    }
    if (name.size() > 64) {
        if (aError) {
            *aError = UILog::tr("A pose name can be at most 64 characters.");
        }
        return false;
    }
    if (mKeyOwner.skeleton->posePresetIndex(name) >= 0) {
        if (aError) {
            *aError = UILog::tr("A pose with that name already exists.");
        }
        return false;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("save a pose preset"));
    macro.grabListener(new PoseRefresh(mValidity, [this]() { notifyPosePresets(); }));
    stack.push(new pose::AddPosePreset(
        *mKeyOwner.skeleton,
        mKeyOwner.skeleton->capturePosePreset(name, mProject.currentTimeInfo())
    ));
    return true;
}

bool PoseEditor::deletePosePreset(int aIndex, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("Pose presets need a rest rig.");
        }
        return false;
    }
    if (aIndex < 0 || aIndex >= mKeyOwner.skeleton->posePresets().size()) {
        if (aError) {
            *aError = UILog::tr("Select a pose preset first.");
        }
        return false;
    }
    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("delete a pose preset"));
    macro.grabListener(new PoseRefresh(mValidity, [this]() { notifyPosePresets(); }));
    stack.push(new pose::RemovePosePreset(*mKeyOwner.skeleton, aIndex));
    return true;
}

bool PoseEditor::updatePosePreset(int aIndex, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("Pose presets need a rest rig.");
        }
        return false;
    }
    if (aIndex < 0 || aIndex >= mKeyOwner.skeleton->posePresets().size()) {
        if (aError) {
            *aError = UILog::tr("Select a pose preset first.");
        }
        return false;
    }
    const QString name = mKeyOwner.skeleton->posePresets().at(aIndex).name;
    core::Skeleton::PosePreset updated =
        mKeyOwner.skeleton->capturePosePreset(name, mProject.currentTimeInfo());

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("update a pose preset"));
    macro.grabListener(new PoseRefresh(mValidity, [this]() { notifyPosePresets(); }));
    stack.push(new pose::ReplacePosePreset(*mKeyOwner.skeleton, aIndex, updated));
    return true;
}

bool PoseEditor::keyWholePose(QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("A whole-pose key needs a rest rig.");
        }
        return false;
    }
    const QVector<int> authored = mKeyOwner.skeleton->authoredSlots();
    if (authored.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("This rig has no animated channels to key yet.");
        }
        return false;
    }
    const core::TimeInfo time = mProject.currentTimeInfo();
    const int frame = time.frame.get();

    QVector<pose::SkeletonPoseCommand::Edit> edits;
    for (int slot : authored) {
        const core::ChannelTrack* track = mKeyOwner.skeleton->trackAtSlot(slot);
        const int boneId = mKeyOwner.skeleton->slotBoneId(slot);
        const int channel = mKeyOwner.skeleton->slotChannel(slot);
        const core::Bone2* bone = mKeyOwner.skeleton->findBone(boneId);
        if (!track || !bone || bone->isHidden() || bone->isLocked() || channel < 0) {
            continue;
        }
        edits.push_back(pose::SkeletonPoseCommand::capture(
            *mKeyOwner.skeleton, *bone, frame, channel, track->sample(time)
        ));
    }
    if (edits.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("This rig has no animated channels to key yet.");
        }
        return false;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("key the whole pose"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(*mTarget.node, TimeKeyType_Pose, frame);
    macro.grabListener(notifier);
    stack.push(new pose::SkeletonPoseCommand(*mKeyOwner.skeleton, frame, edits));
    return true;
}

bool PoseEditor::resetPoseAtPlayhead(QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("Resetting a pose needs a rest rig.");
        }
        return false;
    }
    const QVector<int> authored = mKeyOwner.skeleton->authoredSlots();
    if (authored.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("This rig has no animated channels to reset.");
        }
        return false;
    }
    const core::TimeInfo time = mProject.currentTimeInfo();
    const int frame = time.frame.get();

    QVector<pose::SkeletonPoseCommand::Edit> edits;
    for (int slot : authored) {
        const int boneId = mKeyOwner.skeleton->slotBoneId(slot);
        const int channel = mKeyOwner.skeleton->slotChannel(slot);
        const core::Bone2* bone = mKeyOwner.skeleton->findBone(boneId);
        if (!bone || bone->isHidden() || bone->isLocked() || channel < 0) {
            continue;
        }
        float value = 0.0f;
        if (channel == core::Skeleton::Channel_Rotate) {
            // The rest pose of an unauthored rotation channel is the rest bone's
            // own rotate (the legacy rest offset is real data).
            value = bone->rotate();
        } else if (channel == core::Skeleton::Channel_ScaleX
                   || channel == core::Skeleton::Channel_ScaleY
                   || channel == core::Skeleton::Channel_IkWeight) {
            value = 1.0f;
        }
        edits.push_back(pose::SkeletonPoseCommand::capture(
            *mKeyOwner.skeleton, *bone, frame, channel, value
        ));
    }
    if (edits.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("This rig has no animated channels to reset.");
        }
        return false;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("reset the pose"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(*mTarget.node, TimeKeyType_Pose, frame);
    macro.grabListener(notifier);
    stack.push(new pose::SkeletonPoseCommand(*mKeyOwner.skeleton, frame, edits));
    return true;
}

QVector<int> PoseEditor::editablePoseIds() const {
    QVector<int> ids = mSelectedBoneIds;
    if (ids.isEmpty()) {
        for (const BoneRow& row : boneRows()) {
            ids.push_back(row.id);
        }
    }
    QVector<int> editable;
    const core::TimeInfo time = mProject.currentTimeInfo();
    for (int boneId : ids) {
        core::Bone2* bone = findPoseBone(boneId);
        if (bone && mKeyOwner.skeleton && !mKeyOwner.skeleton->isIkDriven(boneId, time)
            && !bone->isHidden() && !bone->isLocked()) {
            editable.push_back(boneId);
        }
    }
    return editable;
}

bool PoseEditor::canCopyPose() const {
    return mKeyOwner.skeleton && !editablePoseIds().isEmpty();
}

bool PoseEditor::canPastePose() const {
    if (!mKeyOwner.skeleton || mPoseClipboard.isEmpty()) {
        return false;
    }
    const core::TimeInfo time = mProject.currentTimeInfo();
    if (mSelectedBoneIds.isEmpty()) {
        for (auto itr = mPoseClipboard.constBegin(); itr != mPoseClipboard.constEnd(); ++itr) {
            const core::Bone2* bone = findPoseBone(itr.key());
            if (bone && !mKeyOwner.skeleton->isIkDriven(itr.key(), time)
                && !bone->isHidden() && !bone->isLocked()) {
                return true;
            }
        }
        return false;
    }
    for (int boneId : mSelectedBoneIds) {
        const core::Bone2* bone = findPoseBone(boneId);
        if (mPoseClipboard.contains(boneId) && bone
            && !mKeyOwner.skeleton->isIkDriven(boneId, time)
            && !bone->isHidden() && !bone->isLocked()) {
            return true;
        }
    }
    return false;
}

bool PoseEditor::copyPose(QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("Copying a pose needs a rest rig.");
        }
        return false;
    }
    const QVector<int> ids = editablePoseIds();
    if (ids.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("Select an editable bone to copy a pose.");
        }
        return false;
    }
    mPoseClipboard.clear();
    for (int boneId : ids) {
        core::Bone2* bone = findPoseBone(boneId);
        if (!bone) {
            continue;
        }
        core::Skeleton::PoseValue value;
        value.rotate = bone->rotate();
        value.translate = bone->translate();
        value.scale = bone->scale();
        value.ikWeight = bone->ikWeightRuntime();
        if (!std::isfinite(value.rotate) || !std::isfinite(value.translate.x())
            || !std::isfinite(value.translate.y()) || !std::isfinite(value.scale.x())
            || !std::isfinite(value.scale.y()) || !std::isfinite(value.ikWeight)) {
            continue;
        }
        mPoseClipboard.insert(boneId, value);
    }
    if (mPoseClipboard.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("The selected pose contains no editable finite transforms.");
        }
        return false;
    }
    onBoneListChanged();
    return true;
}

bool PoseEditor::pastePose(QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("Pasting a pose needs a rest rig.");
        }
        return false;
    }
    if (mPoseClipboard.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("Copy a pose first.");
        }
        return false;
    }
    const QVector<int> scope = editablePoseIds();
    const int frame = mProject.animator().currentFrame().get();
    QVector<pose::SkeletonPoseCommand::Edit> edits;
    bool createsKey = false;
    for (int boneId : scope) {
        auto itr = mPoseClipboard.constFind(boneId);
        if (itr == mPoseClipboard.constEnd()) {
            continue;
        }
        core::Bone2* bone = findPoseBone(boneId);
        if (!bone) {
            continue;
        }
        const core::Skeleton::PoseValue& value = itr.value();
        const auto add = [&](int aChannel, float aValue) {
            auto edit = pose::SkeletonPoseCommand::capture(
                *mKeyOwner.skeleton, *bone, frame, aChannel, aValue
            );
            createsKey = createsKey || !edit.hadKey;
            edits.push_back(edit);
        };
        add(core::Skeleton::Channel_Rotate, value.rotate);
        add(core::Skeleton::Channel_TranslateX, value.translate.x());
        add(core::Skeleton::Channel_TranslateY, value.translate.y());
        add(core::Skeleton::Channel_ScaleX, value.scale.x());
        add(core::Skeleton::Channel_ScaleY, value.scale.y());
        if (bone->hasIkConstraint()) {
            add(core::Skeleton::Channel_IkWeight, value.ikWeight);
        }
    }
    if (edits.isEmpty()) {
        if (aError) {
            *aError = UILog::tr("The copied pose names no editable bone in the current selection.");
        }
        return false;
    }

    cmnd::Stack& stack = mProject.commandStack();
    cmnd::ScopedMacro macro(stack, CmndName::tr("paste a pose"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(createsKey ? TimeLineEvent::Type_PushKey
                                        : TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(*mTarget.node, TimeKeyType_Pose, frame);
    macro.grabListener(notifier);
    stack.push(new pose::SkeletonPoseCommand(*mKeyOwner.skeleton, frame, edits));
    mChannelCommand = nullptr;
    mChannelCommandBoneId = 0;
    mChannelCommandChannel = -1;
    mKeyOwner.skeleton->samplePose(mProject.currentTimeInfo(), mKeyOwner.key->data());
    onBoneListChanged();
    return true;
}

QStringList PoseEditor::rigVariantNames() const {
    return mKeyOwner.skeleton && !mKeyOwner.skeleton->isEmpty()
        ? mKeyOwner.skeleton->variantNames()
        : QStringList();
}

int PoseEditor::currentRigVariant() const {
    return mKeyOwner.skeleton
        ? mKeyOwner.skeleton->variantIndexAt(mProject.currentTimeInfo())
        : -1;
}

bool PoseEditor::keyRigVariant(int aIndex, QString* aError) {
    if (!mKeyOwner.skeleton) {
        if (aError) {
            *aError = UILog::tr("This layer has no rest rig.");
        }
        return false;
    }
    if (aIndex < 0 || aIndex >= mKeyOwner.skeleton->variantCount()) {
        if (aError) {
            *aError = UILog::tr("That rig variant is no longer available.");
        }
        return false;
    }
    const int frame = mProject.animator().currentFrame().get();
    cmnd::ScopedMacro macro(mProject.commandStack(), CmndName::tr("key the rig variant"));
    auto notifier = new TimeLineUtil::Notifier(mProject);
    notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget.node,
        core::TimeKeyPos(
            *mTarget.node->timeLine(), TimeKeyType_Skeleton, frame,
            core::Skeleton::kVariantSlot
        )
    );
    macro.grabListener(notifier);
    mProject.commandStack().push(
        new pose::SkeletonVariantCommand(
            *mKeyOwner.skeleton, frame, mKeyOwner.skeleton->variantId(aIndex)
        )
    );
    resetCurrentTarget();
    return true;
}

void PoseEditor::notifyPosePresets() { emit onPosePresetsChanged(); }

} // namespace ctrl
