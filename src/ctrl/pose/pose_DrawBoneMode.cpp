#include "util/CollDetect.h"
#include "util/TreeUtil.h"
#include "cmnd/ScopedMacro.h"
#include "core/Skeleton.h"
#include "core/KeyingPolicy.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/pose/pose_DrawBoneMode.h"
#include "ctrl/pose/pose_SkeletonCommand.h"
#include "ctrl/pose/pose_BoneDynamics.h"
#include "ctrl/bone/bone_Renderer.h"

using namespace core;

namespace ctrl {
namespace pose {

    DrawBoneMode::DrawBoneMode(Project& aProject, const Target& aTarget, KeyOwner& aKey):
        mProject(aProject),
        mTarget(*aTarget.node),
        mTargetMtx(aTarget.mtx),
        mTargetInvMtx(aTarget.invMtx),
        mKeyOwner(aKey),
        mFocuser(),
        mGesture(mProject.commandStack()),
        mPressedBone(nullptr),
        mPullPos(),
        mPullOffset(),
        mPullPosRate(),
        mPullWeight(0.0f) {
        XC_PTR_ASSERT(mKeyOwner.key);
        mFocuser.setTopBones(mKeyOwner.key->data().topBones());
        mFocuser.setFocusConnector(true);
        mFocuser.setTargetMatrix(mTargetMtx);
    }

    void DrawBoneMode::updateParam(const PoseParam& aParam) {
        IMode::updateParam(aParam);
        mPullWeight = aParam.diWeight;
    }

    bool DrawBoneMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
        auto focus = mFocuser.update(aCamera, aCursor.screenPos());
        bool updated = mFocuser.focusChanged();
        const bool additive = aCursor.modifiers() & Qt::ControlModifier;

        if (aCursor.emitsLeftPressedEvent()) {
            mGesture.end();
            mPressedBone = selectPoseBone(mFocuser, focus, additive);
            if (mPressedBone && mPressedBone->parent()) {
                const QVector2D center = mPressedBone->parent()->worldPos();
                const QVector2D tail = mPressedBone->worldPos();
                const util::Segment2D seg(center, tail - center);

                const QVector2D cursorPos = (mTargetInvMtx.map(QVector3D(aCursor.worldPos()))).toVector2D();
                mPullPos = util::CollDetect::getPosOnLine(seg, cursorPos);
                mPullOffset = cursorPos - mPullPos;
                mPullPosRate = (mPullPos - seg.start).length() / seg.dir.length();
            }
            updated = true;
        } else if (aCursor.emitsLeftDraggedEvent()) {
            if (mPressedBone && mPressedBone->parent()) {
                const QVector2D cursorPos = (mTargetInvMtx.map(QVector3D(aCursor.worldPos()))).toVector2D();

                auto nextPos = (cursorPos - mPullOffset);
                auto pull = nextPos - mPullPos;
                mPullPos = nextPos;
                pullBone(*mPressedBone, pull, mPullPosRate);
            }
            updated = true;
        } else if (aCursor.emitsLeftReleasedEvent()) {
            mGesture.end();
            mPressedBone = nullptr;
            updated = true;
        }

        return updated;
    }

    void DrawBoneMode::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
        bone::Renderer renderer(aPainter, aInfo);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setTargetMatrix(mTargetMtx);
        renderer.setConstraintsVisible(constraintsVisible());

        renderer.renderBones(mKeyOwner.key->data().topBones());
    }

    void DrawBoneMode::pullBone(Bone2& aTarget, const QVector2D& aPull, float aPullPosRate) {
        auto& targetRoot = util::TreeUtil::getTreeRoot<Bone2>(aTarget);
        BoneDynamics dynamics(targetRoot);
        dynamics.setConduction(1.0f - mPullWeight);
        {
            RigidBone* rigidTarget = nullptr;
            RigidBone::Iterator itr(&dynamics.rigidTopBone());
            while (itr.hasNext()) {
                auto rigidBone = itr.next();
                if (rigidBone->ptr == &aTarget) {
                    rigidTarget = rigidBone;
                    break;
                }
            }
            if (rigidTarget) {
                for (int i = 0; i < 16; ++i) {
                    dynamics.pullBone(*rigidTarget, aPull / 16.0f, aPullPosRate);
                }
            }
        }

        // get next rotation values, and the bones they belong to in the same
        // pre-order the legacy command walks
        QVector<float> nextRots;
        QVector<Bone2*> bones;
        {
            auto diffs = dynamics.rotationDifferences();
            Bone2::Iterator itr(&targetRoot);

            for (auto diff : diffs) {
                if (!itr.hasNext())
                    break;
                Bone2* bone = itr.next();
                // An IK-driven bone's rotation is solved from its target; a
                // channel written here would be overridden on the next sample.
                if (bone->isHidden() || bone->isLocked()
                    || (mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(bone->boneId(), mProject.currentTimeInfo()))) {
                    continue;
                }
                bones.push_back(bone);
                nextRots.push_back(bone->rotate() + diff);
            }
        }

        // create a command
        {
            cmnd::Stack& stack = mProject.commandStack();
            TimeLine& timeLine = *mTarget.timeLine();
            const int frame = mProject.animator().currentFrame().get();

            if (mKeyOwner.skeleton) {
                // The edit set is the WHOLE rig, not only the bones this sample
                // moved: a later sample can move a different subset, and a command
                // whose edits change between samples would rewrite the wrong bone
                // (modifyValues maps by index). Keying the whole pose is the legacy
                // RotateBones shape; undo still takes the whole gesture back.
                QVector<SkeletonPoseCommand::Edit> edits;
                QVector<float> values;
                bool createsKey = false;
                for (int i = 0; i < bones.size() && i < nextRots.size(); ++i) {
                    const bool writesKey = keying::createsKeyOnEdit(
                        *mKeyOwner.skeleton, bones.at(i)->boneId(),
                        Skeleton::Channel_Rotate, 1, autoKey()
                    );
                    edits.push_back(SkeletonPoseCommand::capture(
                        *mKeyOwner.skeleton, *bones.at(i), frame,
                        Skeleton::Channel_Rotate, nextRots.at(i), writesKey
                    ));
                    createsKey = createsKey || (writesKey && !edits.last().hadKey);
                    values.push_back(nextRots.at(i));
                }
                if (edits.isEmpty()) {
                    return;
                }

                const auto applyScratch = [&]() {
                    for (int i = 0; i < bones.size() && i < nextRots.size(); ++i) {
                        bones.at(i)->setRotate(nextRots.at(i));
                        bones.at(i)->updateWorldTransform();
                    }
                };

                if (mGesture.continues()) {
                    mGesture.command()->modifyValues(values);
                    applyScratch();
                    TimeLineEvent event;
                    event.setType(TimeLineEvent::Type_ChangeKeyValue);
                    event.pushTarget(mTarget, TimeKeyType_Pose, frame);
                    mProject.onTimeLineModified(event, false);
                } else {
                    mGesture.begin(CmndName::tr("Pull bones"), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
                        auto notifier = new TimeLineUtil::Notifier(mProject);
                        notifier->event().setType(createsKey ? TimeLineEvent::Type_PushKey
                                                            : TimeLineEvent::Type_ChangeKeyValue);
                        notifier->event().pushTarget(mTarget, TimeKeyType_Pose, frame);
                        macro.grabListener(notifier);
                        (void)stack;
                        return new SkeletonPoseCommand(*mKeyOwner.skeleton, frame, edits);
                    });
                    applyScratch();
                }
                return;
            }

            // modify
            if (mGesture.continues()) {
                mGesture.command()->modifyValues(nextRots);

                // notify
                TimeLineEvent event;
                event.setType(TimeLineEvent::Type_ChangeKeyValue);
                event.pushTarget(mTarget, TimeKeyType_Pose, frame);
                mProject.onTimeLineModified(event, false);
            } else {
                mGesture.begin(CmndName::tr("Pull bones of a pose key"), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
                    // set notifier
                    {
                        auto notifier = new TimeLineUtil::Notifier(mProject);
                        notifier->event().setType(
                            mKeyOwner.owns() ? TimeLineEvent::Type_PushKey : TimeLineEvent::Type_ChangeKeyValue
                        );
                        notifier->event().pushTarget(mTarget, TimeKeyType_Pose, frame);
                        macro.grabListener(notifier);
                    }
                    // push key command
                    if (mKeyOwner.owns()) {
                        mKeyOwner.pushOwnsKey(stack, timeLine, frame);
                    }

                    // push command
                    return new RotateBones(&targetRoot, nextRots);
                });
            }
        }
    }

} // namespace pose
} // namespace ctrl
