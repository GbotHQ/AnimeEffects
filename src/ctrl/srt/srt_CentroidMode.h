#ifndef CTRL_SRT_CENTROIDMODE_H
#define CTRL_SRT_CENTROIDMODE_H

#include "core/Project.h"
#include "core/ObjectNode.h"
#include "ctrl/srt/srt_IMode.h"
#include "ctrl/srt/srt_KeyOwner.h"
#include "ctrl/srt/srt_CentroidMover.h"
#include "ctrl/srt/srt_GestureEvents.h"

namespace ctrl {
namespace srt {

    //-------------------------------------------------------------------------------------------------
    class CentroidMode: public IMode {
    public:
        CentroidMode(core::Project& aProject, core::ObjectNode& aTarget, KeyOwner& aKey);
        ~CentroidMode() override;
        virtual void updateParam(const SRTParam&);
        virtual bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&);
        virtual void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter);
        bool isEditing() const override { return mMoving; }
        bool wantsReset() const override { return mNeedsReset; }

    private:
        void moveCentroid(const QVector2D& aNewCentroid, const QVector2D& aNewPosition);
        void finishCentroid();
        QVector2D getWorldSymbolPos() const;
        core::Project& mProject;
        core::ObjectNode& mTarget;
        KeyOwner& mKeyOwner;

        bool mFocusing;
        bool mMoving;
        bool mNeedsReset = false;
        QVector2D mBaseVec;
        QVector2D mBasePosition;
        QVector2D mBaseCentroid;
        CentroidMover* mCommandRef;
        const cmnd::Base* mMacro = nullptr;
        GestureEventQueue mEvents;
        QVector2D mPressPos;
        QVector2D mPressCentroid;
        QVector2D mLastCentroidMove;
        QVector2D mLastPositionMove;
        bool mAdjustPosition;
    };

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_CENTROIDMODE_H
