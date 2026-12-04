#ifndef CTRL_POSE_ROTATEBONES_H
#define CTRL_POSE_ROTATEBONES_H

#include "cmnd/Stable.h"
#include "core/Bone2.h"
#include "ctrl/pose/pose_PoseCommand.h"

namespace ctrl {
namespace pose {

    class RotateBones: public PoseCommand {
        core::Bone2* mRootTarget;
        QVector<float> mPrevs;
        QVector<float> mNexts;
        bool mDone;

    public:
        RotateBones(core::Bone2* aRootTarget, const QVector<float>& aNexts);
        void modifyValue(const QVector<float>& aNexts);
        void modifyValue(float aNext) override { modifyValue(QVector<float>{ aNext }); }
        void modifyValues(const QVector<float>& aNexts) override { modifyValue(aNexts); }
        void exec() override;
        void undo() override;
        void redo() override;
    };

    class RotateBoneSet: public PoseCommand {
        QVector<core::Bone2*> mTargets;
        QVector<float> mPrevs;
        QVector<float> mNexts;
        bool mDone;

    public:
        RotateBoneSet(const QVector<core::Bone2*>& aTargets, const QVector<float>& aNexts);
        void modifyValue(const QVector<float>& aNexts);
        void modifyValue(float aNext) override { modifyValue(QVector<float>{ aNext }); }
        void modifyValues(const QVector<float>& aNexts) override { modifyValue(aNexts); }
        void exec() override;
        void undo() override;
        void redo() override;
    };

    class RotateAllBones: public PoseCommand {
        QList<core::Bone2*>& mTopBones;
        QVector<float> mPrevs;
        QVector<float> mNexts;
        bool mDone;

    public:
        RotateAllBones(QList<core::Bone2*>& aTopBones, const QVector<float>& aNexts);
        void modifyValue(const QVector<float>& aNexts);
        void modifyValue(float aNext) override { modifyValue(QVector<float>{ aNext }); }
        void modifyValues(const QVector<float>& aNexts) override { modifyValue(aNexts); }
        void exec() override;
        void undo() override;
        void redo() override;
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_ROTATEBONES_H
