#ifndef CTRL_SRT_MOVEMODE_H
#define CTRL_SRT_MOVEMODE_H

#include "util/PlacePointer.h"
#include "cmnd/ScopedMacro.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "ctrl/ScopedModifier.h"
#include "ctrl/srt/srt_ValueCommands.h"
#include "ctrl/srt/srt_IMode.h"
#include "ctrl/srt/srt_KeyOwner.h"
#include "ctrl/srt/srt_Symbol.h"

namespace ctrl {
namespace srt {

    //-------------------------------------------------------------------------------------------------
    class MoveMode: public IMode {
    public:
        MoveMode(core::Project& aProject, core::ObjectNode& aTarget, KeyOwner& aKey);
        virtual void updateParam(const SRTParam&);
        virtual bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&);
        virtual void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter);
        bool isEditing() const override { return mDragging; }

    private:
        void clearState();
        void assignMove(core::MoveKey::Data& aNewData);
        void assignRotate(core::RotateKey::Data& aNewData);
        void assignScale(core::ScaleKey::Data& aNewData);

        void setAssignNotifier(cmnd::ScopedMacro& aMacro, core::TimeKeyType aKeyType, bool aPushKey,
                               bool aBaseValue);
        void notifyAssignModification(core::TimeKeyType aKeyType, bool aBaseValue);

        core::Project& mProject;
        core::ObjectNode& mTarget;
        KeyOwner& mKeyOwner;
        SRTParam mSRTParam;

        Symbol mSymbol;
        Symbol::FocusData mFocus;
        bool mDragging = false;
        AssignMoveTrackCommand* mMoveRef;
        AssignChannelCommand* mRotateRef;
        AssignScaleTrackCommand* mScaleRef;
        util::PlacePointer<ScopedModifier> mSuspend;
        // Gesture-local state captured at the press. The value written on every
        // sample is a function of THIS and the current cursor, never of the
        // document the previous sample wrote - a drag must not depend on how
        // many samples the frame loop happened to deliver.
        QVector2D mBaseVec;
        float mBaseValue;
        QVector2D mBasePos;
        QVector2D mBaseCentroid;
        QVector2D mBaseWorldPos;
        float mBaseRotate;
        // The rotation's unwrap lives here, not in the rotated key: the angle
        // itself is press->current, and only the number of turns must survive
        // crossing the +/-pi seam.
        QVector2D mRotateVec;
        float mRotateAccum;
    };

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_MOVEMODE_H
