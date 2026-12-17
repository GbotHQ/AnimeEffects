#ifndef CTRL_BONE_IKMODE_H
#define CTRL_BONE_IKMODE_H

#include "core/Project.h"
#include "ctrl/UILogger.h"
#include "ctrl/bone/bone_Focuser.h"
#include "ctrl/bone/bone_IMode.h"
#include "ctrl/bone/bone_KeyOwner.h"
#include "ctrl/bone/bone_Target.h"

namespace ctrl {
namespace bone {

    // Author an IK constraint with two clicks: first the EFFECTOR (the bone
    // whose tail is driven), then the TARGET bone. A click on the effector again
    // cancels; a right click on any bone clears that bone's constraint. The chain
    // length (1 = aim, 2..n = bend) comes from the panel's field.
    //
    // The validity rule is Skeleton::ikTargetIsValid, the same one the solver
    // applies, so the mode cannot author a constraint the solve would ignore.
    class IkMode: public IMode {
    public:
        IkMode(core::Project& aProject, const Target& aTarget, KeyOwner& aKey, UILogger& aUILogger);
        bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        Focuser* focuser() override { return &mFocuser; }
        void updateParam(const BoneParam& aParam) override;

    private:
        void startChain(core::Bone2& aEffector);
        void assign(core::Bone2& aEffector, core::Bone2& aTarget);
        void clear(core::Bone2& aBone);
        void pushConstraint(
            int aBoneId, int aTargetBoneId, int aChainLength, const QString& aName
        );
        QString boneLabel(const core::Bone2& aBone) const;

        core::Project& mProject;
        core::ObjectNode& mTarget;
        QMatrix4x4 mTargetMtx;
        QMatrix4x4 mTargetInvMtx;
        KeyOwner& mKeyOwner;
        UILogger& mUILogger;
        bone::Focuser mFocuser;
        // 0 = no effector chosen yet; the next left click names one.
        int mEffectorId;
        int mChainLength;
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_IKMODE_H
