#include <algorithm>
#include "cmnd/ScopedMacro.h"
#include "core/Skeleton.h"
#include "ctrl/CmndName.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/bone/bone_IkMode.h"
#include "ctrl/bone/bone_Renderer.h"
#include "ctrl/bone/bone_SetIkConstraint.h"

using namespace core;

namespace ctrl {
namespace bone {

    namespace {
        constexpr int kMaxChain = 8;

        QString modeName() { return UILog::tr("Bone Editor : "); }
    } // namespace

    IkMode::IkMode(Project& aProject, const Target& aTarget, KeyOwner& aKey, UILogger& aUILogger):
        mProject(aProject),
        mTarget(*aTarget.node),
        mTargetMtx(aTarget.mtx),
        mTargetInvMtx(aTarget.invMtx),
        mKeyOwner(aKey),
        mUILogger(aUILogger),
        mFocuser(),
        mEffectorId(0),
        mChainLength(2) {
        XC_PTR_ASSERT(mKeyOwner.key);
        mFocuser.setTopBones(mKeyOwner.key->data().topBones());
        mFocuser.setFocusConnector(true);
        mFocuser.setTargetMatrix(mTargetMtx);
    }

    void IkMode::updateParam(const BoneParam& aParam) {
        mChainLength = std::max(1, std::min(aParam.ikChainLength, kMaxChain));
    }

    bool IkMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
        auto focus = mFocuser.update(aCamera, aCursor.screenPos());
        bool updated = mFocuser.focusChanged();

        if (aCursor.emitsRightPressedEvent()) {
            if (focus) {
                clear(*focus);
            }
            mEffectorId = 0;
            mFocuser.clearSelection();
            return true;
        }

        if (aCursor.emitsLeftPressedEvent()) {
            if (!focus) {
                mEffectorId = 0;
                mFocuser.clearSelection();
                return true;
            }
            if (mEffectorId == 0) {
                startChain(*focus);
            } else if (focus->boneId() == mEffectorId) {
                mUILogger.pushLog(modeName() + UILog::tr("IK: cancelled."), UILogType_Info);
                mEffectorId = 0;
                mFocuser.clearSelection();
            } else if (Bone2* effector = mKeyOwner.skeleton
                           ? mKeyOwner.skeleton->findBone(mEffectorId) : nullptr) {
                assign(*effector, *focus);
                mEffectorId = 0;
                mFocuser.clearSelection();
            } else {
                mEffectorId = 0;
                mFocuser.clearSelection();
            }
            return true;
        }

        return updated;
    }

    void IkMode::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
        bone::Renderer renderer(aPainter, aInfo);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setTargetMatrix(mTargetMtx);
        renderer.setConstraintsVisible(constraintsVisible());

        renderer.renderBones(mKeyOwner.key->data().topBones());
    }

    void IkMode::startChain(Bone2& aEffector) {
        mEffectorId = aEffector.boneId();
        mFocuser.select(aEffector);
        mUILogger.pushLog(
            modeName() + UILog::tr("IK: now click the target bone (chain %1).")
                             .arg(mChainLength),
            UILogType_Info
        );
    }

    void IkMode::assign(Bone2& aEffector, Bone2& aTarget) {
        if (!mKeyOwner.skeleton) {
            mUILogger.pushLog(
                modeName() + UILog::tr("IK needs a rest rig; this layer still uses a legacy bone key."),
                UILogType_Warn
            );
            return;
        }
        if (!mKeyOwner.skeleton->ikTargetIsValid(aEffector, aTarget, mChainLength)) {
            mUILogger.pushLog(
                modeName() + UILog::tr(
                    "IK: the target must be a bone outside the chain and outside the effector's subtree."
                ),
                UILogType_Warn
            );
            return;
        }
        pushConstraint(
            aEffector.boneId(), aTarget.boneId(), mChainLength,
            CmndName::tr("assign an IK target")
        );
        mUILogger.pushLog(
            modeName() + UILog::tr("IK: %1 follows %2 (chain %3).")
                             .arg(boneLabel(aEffector), boneLabel(aTarget))
                             .arg(mChainLength),
            UILogType_Info
        );
    }

    void IkMode::clear(Bone2& aBone) {
        if (!aBone.hasIkConstraint()) {
            mUILogger.pushLog(
                modeName() + UILog::tr("IK: %1 has no constraint.").arg(boneLabel(aBone)),
                UILogType_Info
            );
            return;
        }
        pushConstraint(aBone.boneId(), 0, 0, CmndName::tr("clear an IK target"));
        mUILogger.pushLog(
            modeName() + UILog::tr("IK: %1 is back on FK.").arg(boneLabel(aBone)),
            UILogType_Info
        );
    }

    void IkMode::pushConstraint(
        int aBoneId, int aTargetBoneId, int aChainLength, const QString& aName
    ) {
        cmnd::Stack& stack = mProject.commandStack();
        cmnd::ScopedMacro macro(stack, aName);

        // An IK assignment is an evaluation change, not an envelope or mesh
        // change: a Pose event repaints and re-samples without rebuilding the
        // influence maps.
        auto notifier = new TimeLineUtil::Notifier(mProject);
        notifier->event().setType(TimeLineEvent::Type_ChangeKeyValue);
        notifier->event().pushTarget(
            mTarget, TimeKeyType_Pose, mProject.animator().currentFrame().get()
        );
        macro.grabListener(notifier);

        stack.push(new SetIkConstraint(*mKeyOwner.skeleton, aBoneId, aTargetBoneId, aChainLength));
    }

    QString IkMode::boneLabel(const Bone2& aBone) const {
        if (!mKeyOwner.skeleton) {
            return QString();
        }
        int index = 0;
        for (const Bone2* top : mKeyOwner.skeleton->rest().topBones()) {
            for (Bone2::ConstIterator itr(top); itr.hasNext();) {
                const Bone2* bone = itr.next();
                if (bone == &aBone) {
                    return UILog::tr("Bone %1").arg(index + 1);
                }
                ++index;
            }
        }
        return QString();
    }

} // namespace bone
} // namespace ctrl
