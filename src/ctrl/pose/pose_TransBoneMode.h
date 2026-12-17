#ifndef CTRL_POSE_TRANSBONEMODE_H
#define CTRL_POSE_TRANSBONEMODE_H

#include <QMatrix4x4>
#include "cmnd/Gesture.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/BoneKey.h"
#include "core/AbstractCursor.h"
#include "ctrl/UILogger.h"
#include "ctrl/bone/bone_Focuser.h"
#include "ctrl/pose/pose_IMode.h"
#include "ctrl/pose/pose_KeyOwner.h"
#include "ctrl/pose/pose_PoseCommand.h"
#include "ctrl/pose/pose_RotateBone.h"
#include "ctrl/pose/pose_RotateBones.h"
#include "ctrl/pose/pose_Selection.h"
#include "ctrl/pose/pose_Target.h"

namespace ctrl {
namespace pose {

    class TransBoneMode: public IMode {
    public:
        TransBoneMode(core::Project& aProject, const Target& aTarget, KeyOwner& aKey, UILogger& aUILogger);
        bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        bool isEditing() const override { return mGesture.continues(); }
        bone::Focuser* focuser() override { return &mFocuser; }

    private:
        void rotateBones(const QVector<float>& aNexts);

        core::Project& mProject;
        core::ObjectNode& mTarget;
        QMatrix4x4 mTargetMtx;
        QMatrix4x4 mTargetInvMtx;
        KeyOwner& mKeyOwner;
        UILogger& mUILogger;
        bone::Focuser mFocuser;
        cmnd::Gesture<PoseCommand> mGesture;
        core::Bone2* mPressedBone;
        QVector<core::Bone2*> mTargets;
        QVector<float> mBaseRotates;
        QVector2D mPressCenter;
        QVector2D mPressDir;
        QVector2D mMoveOffset;
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_TRANSBONEMODE_H
