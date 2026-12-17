#ifndef CTRL_POSE_SCALEBONEMODE_H
#define CTRL_POSE_SCALEBONEMODE_H

#include <QMatrix4x4>
#include "cmnd/Gesture.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/AbstractCursor.h"
#include "ctrl/UILogger.h"
#include "ctrl/bone/bone_Focuser.h"
#include "ctrl/pose/pose_Selection.h"
#include "ctrl/pose/pose_IMode.h"
#include "ctrl/pose/pose_KeyOwner.h"
#include "ctrl/pose/pose_PoseCommand.h"
#include "ctrl/pose/pose_Target.h"

namespace ctrl {
namespace pose {

    // Per-bone squash and stretch.
    //
    // A drag is measured in the pressed bone's own frame: along the bone it
    // stretches (Scale X), across it squashes (Scale Y). One rest length of
    // along-drag changes Scale X by one; one envelope radius of across-drag
    // changes Scale Y by one, so the handle is proportional to the bone's own
    // body rather than to the canvas. The frame axes and both reference lengths
    // are frozen at the press: a scale that moves its own gizmo would make the
    // gesture chase itself.
    class ScaleBoneMode: public IMode {
    public:
        ScaleBoneMode(core::Project& aProject, const Target& aTarget, KeyOwner& aKey, ctrl::UILogger& aUILogger);
        bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        bool isEditing() const override { return mGesture.continues(); }
        bone::Focuser* focuser() override { return &mFocuser; }

    private:
        void scaleBones(const QVector<QVector2D>& aScales);

        core::Project& mProject;
        core::ObjectNode& mTarget;
        QMatrix4x4 mTargetMtx;
        QMatrix4x4 mTargetInvMtx;
        KeyOwner& mKeyOwner;
        ctrl::UILogger& mUILogger;
        bone::Focuser mFocuser;
        cmnd::Gesture<PoseCommand> mGesture;

        // Press state, in the target space.
        QVector2D mPressPos;
        core::Bone2* mPressedBone = nullptr;
        QVector<core::Bone2*> mTargets;
        QVector<QVector2D> mBaseScales;
        QVector<float> mAlongUnits;
        QVector<float> mAcrossUnits;
        QVector2D mAxis;
        QVector2D mPerp;
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_SCALEBONEMODE_H
