#ifndef CTRL_POSE_ROTATEBONE
#define CTRL_POSE_ROTATEBONE

#include "cmnd/Stable.h"
#include "core/Bone2.h"
#include "ctrl/pose/pose_PoseCommand.h"

namespace ctrl {
namespace pose {

    class RotateBone: public PoseCommand {
        core::Bone2* mTarget;
        float mPrev;
        float mNext;
        bool mDone;

    public:
        RotateBone(core::Bone2* aTarget, float aNext): mTarget(aTarget), mPrev(), mNext(aNext), mDone(false) {}

        void modifyValue(float aNext) override {
            mNext = aNext;
            if (mDone)
                redo();
        }

        void modifyValues(const QVector<float>& aValues) override {
            if (!aValues.isEmpty())
                modifyValue(aValues.first());
        }

        void exec() override {
            mPrev = mTarget->rotate();
            redo();
        }

        void undo() override {
            mTarget->setRotate(mPrev);
            mTarget->updateWorldTransform();
            mDone = false;
        }

        void redo() override {
            mTarget->setRotate(mNext);
            mTarget->updateWorldTransform();
            mDone = true;
        }
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_ROTATEBONE
