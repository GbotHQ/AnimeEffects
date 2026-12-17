#ifndef CTRL_BONE_SETBONEDISPLAY_H
#define CTRL_BONE_SETBONEDISPLAY_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

// One undoable change to a bone's persistent outliner/display state. The state is
// keyed by stable bone id on the Skeleton, so every rest variant shares it.
class SetBoneDisplay: public cmnd::Stable {
public:
    SetBoneDisplay(
        core::Skeleton& aSkeleton, int aBoneId, const core::Skeleton::BoneDisplayState& aState
    ):
        mSkeleton(aSkeleton),
        mBoneId(aBoneId),
        mOldState(aSkeleton.boneDisplayState(aBoneId)),
        mNewState(aState) {}

    void exec() override { redo(); }
    void undo() override {
        mSkeleton.setBoneDisplayState(mBoneId, mOldState);
    }
    void redo() override {
        mSkeleton.setBoneDisplayState(mBoneId, mNewState);
    }

private:
    core::Skeleton& mSkeleton;
    int mBoneId;
    core::Skeleton::BoneDisplayState mOldState;
    core::Skeleton::BoneDisplayState mNewState;
};

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_SETBONEDISPLAY_H
