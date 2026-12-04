#ifndef CTRL_POSE_PRESETCOMMANDS_H
#define CTRL_POSE_PRESETCOMMANDS_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace pose {

// The pose preset LIBRARY edits. They change document data but no channel; the
// editor's listener refreshes the panel on execute/undo/redo. Applying a preset
// is a SkeletonPoseCommand (the values are captured into its edits, so deleting
// the preset afterwards does not break the apply's undo).

class AddPosePreset: public cmnd::Stable {
    core::Skeleton& mSkeleton;
    core::Skeleton::PosePreset mPreset;
    bool mDone;

public:
    AddPosePreset(core::Skeleton& aSkeleton, core::Skeleton::PosePreset aPreset):
        mSkeleton(aSkeleton), mPreset(std::move(aPreset)), mDone(false) {}

    void exec() override { redo(); }

    void undo() override {
        const int index = mSkeleton.posePresetIndex(mPreset.name);
        if (index >= 0) {
            mSkeleton.removePosePreset(index);
        }
        mDone = false;
    }

    void redo() override {
        if (mSkeleton.addPosePreset(mPreset)) {
            mDone = true;
        }
    }
};

class ReplacePosePreset: public cmnd::Stable {
    core::Skeleton& mSkeleton;
    int mIndex;
    core::Skeleton::PosePreset mOld;
    core::Skeleton::PosePreset mNew;
    bool mDone;

public:
    ReplacePosePreset(
        core::Skeleton& aSkeleton, int aIndex, core::Skeleton::PosePreset aPreset
    ):
        mSkeleton(aSkeleton), mIndex(aIndex), mOld(), mNew(std::move(aPreset)), mDone(false) {}

    void exec() override {
        if (mIndex >= 0 && mIndex < mSkeleton.posePresets().size()) {
            mOld = mSkeleton.posePresets().at(mIndex);
        }
        redo();
    }

    void undo() override {
        if (mSkeleton.replacePosePreset(mIndex, mOld)) {
            mDone = false;
        }
    }

    void redo() override {
        if (mSkeleton.replacePosePreset(mIndex, mNew)) {
            mDone = true;
        }
    }
};

class RemovePosePreset: public cmnd::Stable {
    core::Skeleton& mSkeleton;
    core::Skeleton::PosePreset mPreset;
    int mIndex;
    bool mDone;

public:
    RemovePosePreset(core::Skeleton& aSkeleton, int aIndex):
        mSkeleton(aSkeleton), mPreset(), mIndex(aIndex), mDone(false) {}

    void exec() override {
        if (mIndex < 0 || mIndex >= mSkeleton.posePresets().size()) {
            mPreset = core::Skeleton::PosePreset();
            return;
        }
        mPreset = mSkeleton.posePresets().at(mIndex);
        redo();
    }

    void undo() override {
        if (mSkeleton.insertPosePreset(mIndex, mPreset)) {
            mDone = false;
        }
    }

    void redo() override {
        if (mIndex >= 0 && mIndex < mSkeleton.posePresets().size()
            && mSkeleton.posePresets().at(mIndex).name == mPreset.name) {
            mSkeleton.removePosePreset(mIndex);
        } else {
            const int index = mSkeleton.posePresetIndex(mPreset.name);
            if (index >= 0) {
                mSkeleton.removePosePreset(index);
            }
        }
        mDone = true;
    }
};

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_PRESETCOMMANDS_H
