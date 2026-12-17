#ifndef CTRL_POSE_SKELETONVARIANTCOMMAND_H
#define CTRL_POSE_SKELETONVARIANTCOMMAND_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"
#include "util/Easing.h"

namespace ctrl {
namespace pose {

class SkeletonVariantCommand: public cmnd::Stable {
public:
    SkeletonVariantCommand(core::Skeleton& aSkeleton, int aFrame, int aVariantId):
        mSkeleton(aSkeleton), mFrame(aFrame), mVariantId(aVariantId), mHadKey(false),
        mPrevious(0.0f), mPreviousEasing(util::Easing::defaultParam()) {
        if (const core::ChannelKey* key = mSkeleton.variantTrack().keyAt(aFrame)) {
            mHadKey = true;
            mPrevious = key->value();
            mPreviousEasing = key->easing();
        }
    }

    void exec() override { redo(); }

    void undo() override {
        core::ChannelTrack& track = mSkeleton.variantTrack();
        if (mHadKey) {
            if (core::ChannelKey* key = track.keyAt(mFrame)) {
                key->setValue(mPrevious);
                key->easing() = mPreviousEasing;
            } else {
                track.insertKey(mFrame, mPrevious, mPreviousEasing);
            }
        } else if (track.hasKey(mFrame)) {
            track.removeKey(mFrame);
        }
        mSkeleton.touch();
    }

    void redo() override {
        core::ChannelTrack& track = mSkeleton.variantTrack();
        if (core::ChannelKey* key = track.keyAt(mFrame)) {
            key->setValue(float(mVariantId));
        } else {
            track.insertKey(mFrame, float(mVariantId));
        }
        mSkeleton.touch();
    }

private:
    core::Skeleton& mSkeleton;
    int mFrame;
    int mVariantId;
    bool mHadKey;
    float mPrevious;
    util::Easing::Param mPreviousEasing;
};

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_SKELETONVARIANTCOMMAND_H
