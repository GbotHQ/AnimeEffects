#ifndef CTRL_BONE_DELETEMODE_H
#define CTRL_BONE_DELETEMODE_H

#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/BoneKey.h"
#include "ctrl/bone/bone_IMode.h"
#include "ctrl/bone/bone_KeyOwner.h"
#include "ctrl/bone/bone_Target.h"
#include "ctrl/bone/bone_Focuser.h"

namespace ctrl {
namespace bone {

    class DeleteMode: public IMode {
    public:
        DeleteMode(core::Project& aProject, const Target& aTarget, KeyOwner& aKey);
        bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        Focuser* focuser() override { return &mFocuser; }

    private:
        void deleteBone(core::Bone2& aBone);

        core::Project& mProject;
        core::ObjectNode& mTarget;
        KeyOwner& mKeyOwner;
        QMatrix4x4 mTargetMtx;
        QMatrix4x4 mTargetInvMtx;
        Focuser mFocuser;
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_DELETEMODE_H
