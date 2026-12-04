#ifndef CTRL_BONE_SETCOPYROTATION_H
#define CTRL_BONE_SETCOPYROTATION_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

    // One bone's copy-rotation ("follow") link. A slider drag rewrites this same
    // command while the stack holds it as modifiable, so one drag is one undo.
    class SetCopyRotation: public cmnd::Stable {
        core::Skeleton& mSkeleton;
        int mBoneId;
        int mOldTarget;
        float mOldWeight;
        float mOldOffset;
        int mNewTarget;
        float mNewWeight;
        float mNewOffset;
        bool mDone;

        void apply(int aTarget, float aWeight, float aOffset) {
            if (core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                bone->setCopyRotation(aTarget, aWeight, aOffset);
                mSkeleton.touch();
            }
        }

    public:
        SetCopyRotation(
            core::Skeleton& aSkeleton, int aBoneId, int aTargetBoneId, float aWeight, float aOffset
        ):
            mSkeleton(aSkeleton),
            mBoneId(aBoneId),
            mOldTarget(0),
            mOldWeight(1.0f),
            mOldOffset(0.0f),
            mNewTarget(aTargetBoneId),
            mNewWeight(aWeight),
            mNewOffset(aOffset),
            mDone(false) {}

        void modify(int aTarget, float aWeight, float aOffset) {
            mNewTarget = aTarget;
            mNewWeight = aWeight;
            mNewOffset = aOffset;
            if (mDone) {
                redo();
            }
        }

        void exec() override {
            if (const core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                mOldTarget = bone->copyRotationTargetBoneId();
                mOldWeight = bone->copyRotationWeight();
                mOldOffset = bone->copyRotationOffset();
            }
            redo();
        }

        void undo() override {
            apply(mOldTarget, mOldWeight, mOldOffset);
            mDone = false;
        }

        void redo() override {
            apply(mNewTarget, mNewWeight, mNewOffset);
            mDone = true;
        }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_SETCOPYROTATION_H
