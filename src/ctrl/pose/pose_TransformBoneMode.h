#ifndef CTRL_POSE_TRANSFORMBONEMODE_H
#define CTRL_POSE_TRANSFORMBONEMODE_H

#include <QMatrix4x4>
#include <QVector>
#include "cmnd/Gesture.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/AbstractCursor.h"
#include "core/Linear2.h"
#include "ctrl/UILogger.h"
#include "ctrl/bone/bone_Focuser.h"
#include "ctrl/pose/pose_IMode.h"
#include "ctrl/pose/pose_KeyOwner.h"
#include "ctrl/pose/pose_PoseCommand.h"
#include "ctrl/pose/pose_Target.h"
#include "ctrl/srt/srt_Symbol.h"

namespace ctrl {
namespace pose {

    // One pose transform mode: click-drag a bone rotates it; the selected bone
    // gets an SRT gizmo (inside = move, corner/edge = scale, knob = rotate).
    // Keeping the three gestures in one mode is what lets the Pose tool expose
    // one on-canvas transform instead of a row of near-identical modes.
    class TransformBoneMode: public IMode {
    public:
        TransformBoneMode(core::Project& aProject, const Target& aTarget,
                          KeyOwner& aKey, UILogger& aUILogger);
        bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        bool isEditing() const override { return mDragging; }
        bone::Focuser* focuser() override { return &mFocuser; }
        Qt::CursorShape cursorShape() const override;
        QCursor cursor() const override;

    private:
        enum DragKind { Drag_None, Drag_BoneRotate, Drag_Translate, Drag_Rotate, Drag_Scale };
        enum AxisMode { Axis_Uniform, Axis_X, Axis_Y };

        bool buildSymbol(const core::CameraInfo& aCamera);
        void clearPress();
        QVector<core::Bone2*> collectTargets(bool aAllowIkTransfer) const;
        void applyValues(const QVector<float>& aValues, const QVector<int>& aChannels,
                         const char* aMacroName);
        void updateBoneRotate(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor);
        void updateTranslate(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor);
        void updateRotate(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor);
        void updateScale(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor);
        void beginScale(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor,
                        srt::FocusType aFocus);
        void beginRotate(const core::AbstractCursor& aCursor);
        void beginTranslate(const core::AbstractCursor& aCursor);
        void beginBoneRotate(const core::AbstractCursor& aCursor, core::Bone2* aPressed);
        void renderGizmo(const core::RenderInfo& aInfo, QPainter& aPainter);

        core::Project& mProject;
        core::ObjectNode& mTarget;
        QMatrix4x4 mTargetMtx;
        QMatrix4x4 mTargetInvMtx;
        KeyOwner& mKeyOwner;
        UILogger& mUILogger;
        bone::Focuser mFocuser;
        cmnd::Gesture<PoseCommand> mGesture;
        srt::Symbol mSymbol;
        srt::FocusType mHoverFocus = srt::FocusType_TERM;
        srt::FocusType mPressedFocus = srt::FocusType_TERM;
        bool mSymbolValid = false;
        bool mDragging = false;
        DragKind mDrag = Drag_None;
        AxisMode mAxisMode = Axis_Uniform;

        QVector<core::Bone2*> mTargets;
        QVector<float> mBaseRotates;
        QVector<QVector2D> mBaseScales;
        QVector<QVector2D> mBaseTranslates;
        QVector<QVector2D> mPressWorldPositions;
        QVector<core::Linear2> mInvLinear;

        QVector2D mPressPos;
        QVector2D mPivotWorld;
        QVector2D mPressWorldVec;
        QVector2D mPressCenter;
        QVector2D mPressDir;
        QVector2D mMoveOffset;
        QVector2D mAxisX;
        QVector2D mAxisY;
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_TRANSFORMBONEMODE_H
