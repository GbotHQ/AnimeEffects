#ifndef CTRL_BONE_RENAMEBONE_H
#define CTRL_BONE_RENAMEBONE_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

    // Rename one rest bone. One undo step; an empty name returns the bone to the
    // pre-order fallback the UI shows as "Bone N".
    class RenameBone: public cmnd::Stable {
        core::Skeleton& mSkeleton;
        int mBoneId;
        QString mOldName;
        QString mNewName;
        bool mDone;

        void apply(const QString& aName) {
            if (core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                bone->setName(aName);
                mSkeleton.touch();
            }
        }

    public:
        RenameBone(core::Skeleton& aSkeleton, int aBoneId, const QString& aName):
            mSkeleton(aSkeleton), mBoneId(aBoneId), mOldName(), mNewName(aName), mDone(false) {
            if (const core::Bone2* bone = aSkeleton.findBone(aBoneId)) {
                mOldName = bone->name();
            }
        }

        void exec() override { redo(); }

        void undo() override {
            apply(mOldName);
            mDone = false;
        }

        void redo() override {
            apply(mNewName);
            mDone = true;
        }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_RENAMEBONE_H
