#ifndef CTRL_POSE_TRANSLATEBONEMODE_H
#define CTRL_POSE_TRANSLATEBONEMODE_H

#include <QMatrix4x4>
#include "cmnd/Gesture.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/AbstractCursor.h"
#include "core/Linear2.h"
#include "ctrl/bone/bone_Focuser.h"
#include "ctrl/pose/pose_Selection.h"
#include "ctrl/pose/pose_IMode.h"
#include "ctrl/pose/pose_KeyOwner.h"
#include "ctrl/pose/pose_PoseCommand.h"
#include "ctrl/pose/pose_Target.h"

namespace ctrl {
namespace pose {

    // Per-bone translation: the joint (and every joint below it) follows the
    // drag, written to the bone's Position X/Y channels.
    //
    // This is the gesture a CONTROL bone needs. A parentless bone's tail does not
    // move when it rotates - only its children do - so an IK target bone can only
    // be animated by translating it; rotating a hip root, by contrast, is how a
    // whole rig turns. Two gestures, not one mode guessing which the user meant.
    //
    // AN IK-DRIVEN BONE IS A HANDLE: pressing it translates its constraint's
    // TARGET bone instead, so the hand follows the cursor and the chain re-solves.
    // The channels written are the target's, which is the animation a control
    // bone's Position rows are for.
    class TranslateBoneMode: public IMode {
    public:
        TranslateBoneMode(core::Project& aProject, const Target& aTarget, KeyOwner& aKey);
        bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        bool isEditing() const override { return mGesture.continues(); }
        bone::Focuser* focuser() override { return &mFocuser; }

    private:
        void translateBones(const QVector<QVector2D>& aTranslates);
        QVector<QVector2D> translationsForDelta(const QVector2D& aDelta) const;

        core::Project& mProject;
        core::ObjectNode& mTarget;
        QMatrix4x4 mTargetMtx;
        QMatrix4x4 mTargetInvMtx;
        KeyOwner& mKeyOwner;
        bone::Focuser mFocuser;
        cmnd::Gesture<PoseCommand> mGesture;

        // Press state, in the target space. Each selected origin keeps the same
        // world displacement, including when both an ancestor and descendant are
        // selected; local channels are solved parent-first to avoid double motion.
        // A child's translate passes through its OWN world linear part, while a
        // root's translate is already in world space.
        QVector2D mPressPos;
        core::Bone2* mPressedBone = nullptr;
        QVector<core::Bone2*> mTargets;
        QVector<QVector2D> mPressWorldPositions;
        QVector<core::Linear2> mInvLinear;
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_TRANSLATEBONEMODE_H
