#ifndef CTRL_POSE_ERASEPOSEMODE_H
#define CTRL_POSE_ERASEPOSEMODE_H

#include <QMatrix4x4>
#include "cmnd/Gesture.h"
#include "util/Circle.h"
#include "ctrl/Brush.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/BoneKey.h"
#include "core/AbstractCursor.h"
#include "ctrl/bone/bone_Focuser.h"
#include "ctrl/pose/pose_IMode.h"
#include "ctrl/pose/pose_KeyOwner.h"
#include "ctrl/pose/pose_PoseCommand.h"
#include "ctrl/pose/pose_RotateBones.h"
#include "ctrl/pose/pose_Target.h"

namespace ctrl {
namespace pose {

    class ErasePoseMode: public IMode {
    public:
        ErasePoseMode(core::Project& aProject, const Target& aTarget, KeyOwner& aKey);
        void updateParam(const PoseParam&) override;
        bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        bool isEditing() const override { return mGesture.continues(); }

    private:
        void updatePaint(const BrushStamp& aStamp);

        core::Project& mProject;
        core::ObjectNode& mTarget;
        QMatrix4x4 mTargetMtx;
        QMatrix4x4 mTargetInvMtx;
        KeyOwner& mKeyOwner;
        cmnd::Gesture<PoseCommand> mGesture;
        util::Circle mBrush;
        PoseParam mParam;
        BrushStroke mStroke;
        QVector2D mCursorPos;
        bool mCursorValid = false;
        bool mIsBrushDrawing;
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_ERASEPOSEMODE_H
