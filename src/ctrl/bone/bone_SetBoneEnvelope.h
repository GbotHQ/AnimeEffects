#ifndef CTRL_BONE_SETBONEENVELOPE_H
#define CTRL_BONE_SETBONEENVELOPE_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

    // One numeric edit of a rest bone's two envelope radii. Width is the fan's
    // horizontal radius; height is its vertical radius at that end.
    class SetBoneEnvelope: public cmnd::Stable {
        core::Skeleton& mSkeleton;
        int mBoneId;
        QVector2D mOldStart;
        QVector2D mOldEnd;
        QVector2D mNewStart;
        QVector2D mNewEnd;
        bool mDone;

        void apply(const QVector2D& aStart, const QVector2D& aEnd) {
            if (core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                bone->setRange(0, aStart);
                bone->setRange(1, aEnd);
                mSkeleton.touch();
            }
        }

    public:
        SetBoneEnvelope(
            core::Skeleton& aSkeleton, int aBoneId,
            const QVector2D& aNewStart, const QVector2D& aNewEnd
        ):
            mSkeleton(aSkeleton), mBoneId(aBoneId), mOldStart(), mOldEnd(),
            mNewStart(aNewStart), mNewEnd(aNewEnd), mDone(false) {}

        void modify(const QVector2D& aNewStart, const QVector2D& aNewEnd) {
            mNewStart = aNewStart;
            mNewEnd = aNewEnd;
            if (mDone) {
                redo();
            }
        }

        void exec() override {
            if (const core::Bone2* bone = mSkeleton.findBone(mBoneId)) {
                mOldStart = bone->range(0);
                mOldEnd = bone->range(1);
            }
            redo();
        }

        void undo() override {
            apply(mOldStart, mOldEnd);
            mDone = false;
        }

        void redo() override {
            apply(mNewStart, mNewEnd);
            mDone = true;
        }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_SETBONEENVELOPE_H
