#ifndef CTRL_BONE_SETIKCONSTRAINT_H
#define CTRL_BONE_SETIKCONSTRAINT_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

    // One IK constraint assignment on a rest rig: the effector's target bone and
    // chain length. Undo restores the previous pair exactly (including "none"),
    // so assigning and clearing are both one step.
    class SetIkConstraint: public cmnd::Stable {
        core::Skeleton& mSkeleton;
        int mBoneId;
        int mOldTarget;
        int mOldChain;
        int mNewTarget;
        int mNewChain;

        void apply(int aTarget, int aChain) {
            if (core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                bone->setIkConstraint(aTarget, aChain);
                mSkeleton.touch();
            }
        }

    public:
        SetIkConstraint(
            core::Skeleton& aSkeleton, int aBoneId, int aTargetBoneId, int aChainLength
        ):
            mSkeleton(aSkeleton),
            mBoneId(aBoneId),
            mOldTarget(0),
            mOldChain(0),
            mNewTarget(aTargetBoneId),
            mNewChain(aChainLength) {
            if (const core::Bone2* bone = aSkeleton.findBone(aBoneId)) {
                mOldTarget = bone->ikTargetBoneId();
                mOldChain = bone->ikChainLength();
            }
        }

        void exec() override { redo(); }

        void undo() override { apply(mOldTarget, mOldChain); }

        void redo() override { apply(mNewTarget, mNewChain); }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_SETIKCONSTRAINT_H
