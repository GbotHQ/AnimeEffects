#ifndef CTRL_SRT_MOVEMODE_H
#define CTRL_SRT_MOVEMODE_H

#include "util/PlacePointer.h"
#include "cmnd/ScopedMacro.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "ctrl/ScopedModifier.h"
#include "ctrl/srt/srt_CentroidMover.h"
#include "ctrl/srt/srt_IMode.h"
#include "ctrl/srt/srt_KeyOwner.h"
#include "ctrl/srt/srt_Symbol.h"
#include "ctrl/srt/srt_MovePosition.h"
#include "ctrl/srt/srt_AffineSolve.h"
#include "ctrl/srt/srt_AffineGesture.h"
#include "ctrl/srt/srt_GestureEvents.h"

namespace ctrl {
namespace srt {

    //-------------------------------------------------------------------------------------------------
    class MoveMode: public IMode {
    public:
        MoveMode(core::Project& aProject, core::ObjectNode& aTarget, KeyOwner& aKey,
                 UILogger* aUILogger = nullptr);
        ~MoveMode() override;
        void updateParam(const SRTParam&) override;
        bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        bool isEditing() const override { return mDragging; }
        bool wantsReset() const override { return mNeedsReset; }
        Qt::CursorShape cursorShape() const override;
        QCursor cursor() const override;

    private:
        void clearState();
        void assignPivot(const QVector2D& aWorldPos);
        void finalizePivot();
        QVector2D symbolPivotWorld() const;
        void warnAffineOnce();
        QRectF contentBounds() const;
        bool beginAffinePress(const core::CameraInfo& aCamera,
                              const core::AbstractCursor& aCursor);

        core::Project& mProject;
        core::ObjectNode& mTarget;
        KeyOwner& mKeyOwner;
        UILogger* mUILogger;
        SRTParam mSRTParam;
        MovePositionGesture mTranslate;
        AffineChannelGesture mAffine;
        AffineSolveContext mAffineContext;
        AxisPointer mAxisPointer;

        Symbol mSymbol;
        Symbol::FocusData mFocus;
        bool mDragging = false;
        bool mNeedsReset = false;
        CentroidMover* mPivotRef;
        const cmnd::Base* mPivotMacro = nullptr;
        GestureEventQueue mPivotEvents;
        bool mPivotActive = false;
        util::PlacePointer<ScopedModifier> mSuspend;
        // Gesture-local state captured at the press. The value written on every
        // sample is a function of THIS and the current cursor, never of the
        // document the previous sample wrote - a drag must not depend on how
        // many samples the frame loop happened to deliver.
        QVector2D mBasePos;
        QVector2D mBaseCentroid;
        QVector2D mBaseWorldPos;
        QVector2D mBasePivotWorld;
        QVector2D mBasePivotOffset;
        QVector2D mBasePivotPos;
        QVector2D mBasePivotCentroid;
        QMatrix4x4 mBaseWorldSRInv;
        QMatrix4x4 mBaseParentInv;

        // Exact affine gesture snapshot (single target only).
        QVector2D mAffinePivotWorld;
        QVector2D mAffinePressWorld;
        QVector2D mAffineRotateVec;
        float mAffineRotateAccum = 0.0f;
        QVector2D mAffineScaleFocus;
        float mAffineScaleBase = 0.0f;
        int mAffineAxis = 0;
        bool mAffineWarned = false;
    };

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_MOVEMODE_H
