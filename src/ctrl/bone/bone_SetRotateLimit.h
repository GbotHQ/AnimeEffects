#ifndef CTRL_BONE_SETROTATELIMIT_H
#define CTRL_BONE_SETROTATELIMIT_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

    // One bone's hard rotation limit. A slider drag rewrites the SAME command
    // through modify() while the stack still holds it as modifiable, so a whole
    // drag is one undo step; any other command in between opens a new one.
    class SetRotateLimit: public cmnd::Stable {
        core::Skeleton& mSkeleton;
        int mBoneId;
        bool mOldEnabled;
        float mOldMin;
        float mOldMax;
        bool mNewEnabled;
        float mNewMin;
        float mNewMax;
        bool mDone;

        void apply(bool aEnabled, float aMin, float aMax) {
            if (core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                bone->setRotateLimit(aEnabled, aMin, aMax);
                mSkeleton.touch();
            }
        }

    public:
        SetRotateLimit(
            core::Skeleton& aSkeleton, int aBoneId, bool aEnabled, float aMin, float aMax
        ):
            mSkeleton(aSkeleton),
            mBoneId(aBoneId),
            mOldEnabled(false),
            mOldMin(-3.14159265f),
            mOldMax(3.14159265f),
            mNewEnabled(aEnabled),
            mNewMin(aMin),
            mNewMax(aMax),
            mDone(false) {}

        void modify(bool aEnabled, float aMin, float aMax) {
            mNewEnabled = aEnabled;
            mNewMin = aMin;
            mNewMax = aMax;
            if (mDone) {
                redo();
            }
        }

        void exec() override {
            if (const core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                mOldEnabled = bone->hasRotateLimit();
                mOldMin = bone->rotateLimitMin();
                mOldMax = bone->rotateLimitMax();
            }
            redo();
        }

        void undo() override {
            apply(mOldEnabled, mOldMin, mOldMax);
            mDone = false;
        }

        void redo() override {
            apply(mNewEnabled, mNewMin, mNewMax);
            mDone = true;
        }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_SETROTATELIMIT_H
