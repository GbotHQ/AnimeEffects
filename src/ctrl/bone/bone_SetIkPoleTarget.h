#ifndef CTRL_BONE_SETIKPOLETARGET_H
#define CTRL_BONE_SETIKPOLETARGET_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

class SetIkPoleTarget: public cmnd::Stable {
    core::Skeleton& mSkeleton;
    int mBoneId;
    int mOldTarget;
    int mNewTarget;

    void apply(int aTarget) {
        if (core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
            bone->setIkPoleTarget(aTarget);
            mSkeleton.touch();
        }
    }

public:
    SetIkPoleTarget(core::Skeleton& aSkeleton, int aBoneId, int aTargetBoneId):
        mSkeleton(aSkeleton), mBoneId(aBoneId), mOldTarget(0), mNewTarget(aTargetBoneId) {
        if (const core::Bone2* bone = aSkeleton.findBone(aBoneId)) {
            mOldTarget = bone->ikPoleTargetBoneId();
        }
    }

    void exec() override { redo(); }
    void undo() override { apply(mOldTarget); }
    void redo() override { apply(mNewTarget); }
};

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_SETIKPOLETARGET_H
