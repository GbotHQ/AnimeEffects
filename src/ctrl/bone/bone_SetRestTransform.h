#ifndef CTRL_BONE_SETRESTTRANSFORM_H
#define CTRL_BONE_SETRESTTRANSFORM_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

    // One rest-bone geometry edit, stored as the exact local values that were
    // derived from the panel's world fields. Undo/redo never re-derives from a
    // parent that may have changed in the meantime.
    class SetRestTransform: public cmnd::Stable {
        core::Skeleton& mSkeleton;
        int mBoneId;
        QVector2D mOldPos;
        float mOldAngle;
        QVector2D mNewPos;
        float mNewAngle;
        bool mDone;

        void apply(const QVector2D& aPos, float aAngle) {
            if (core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                bone->setLocalGeometry(aPos, aAngle);
                bone->updateWorldTransform();
                mSkeleton.touch();
            }
        }

    public:
        SetRestTransform(
            core::Skeleton& aSkeleton, int aBoneId,
            const QVector2D& aNewPos, float aNewAngle
        ):
            mSkeleton(aSkeleton), mBoneId(aBoneId), mOldPos(), mOldAngle(0.0f),
            mNewPos(aNewPos), mNewAngle(aNewAngle), mDone(false) {}

        void modify(const QVector2D& aNewPos, float aNewAngle) {
            mNewPos = aNewPos;
            mNewAngle = aNewAngle;
            if (mDone) {
                redo();
            }
        }

        void exec() override {
            if (const core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                mOldPos = bone->localPos();
                mOldAngle = bone->localAngle();
            }
            redo();
        }

        void undo() override {
            apply(mOldPos, mOldAngle);
            mDone = false;
        }

        void redo() override {
            apply(mNewPos, mNewAngle);
            mDone = true;
        }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_SETRESTTRANSFORM_H
