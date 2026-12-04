#include "util/CollDetect.h"
#include "util/MathUtil.h"
#include "cmnd/ScopedMacro.h"
#include "core/Constant.h"
#include "core/KeyingPolicy.h"
#include "core/Skeleton.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/pose/pose_SkeletonCommand.h"
#include "ctrl/pose/pose_TransBoneMode.h"
#include "ctrl/bone/bone_Renderer.h"

using namespace core;

namespace ctrl {
namespace pose {

    TransBoneMode::TransBoneMode(Project& aProject, const Target& aTarget, KeyOwner& aKey, UILogger& aUILogger):
        mProject(aProject),
        mTarget(*aTarget.node),
        mTargetMtx(aTarget.mtx),
        mTargetInvMtx(aTarget.invMtx),
        mKeyOwner(aKey),
        mUILogger(aUILogger),
        mFocuser(),
        mGesture(mProject.commandStack()),
        mPressedBone(),
        mTargets(),
        mBaseRotates(),
        mPressCenter(),
        mPressDir(1.0f, 0.0f),
        mMoveOffset() {
        XC_PTR_ASSERT(mKeyOwner.key);
        mFocuser.setTopBones(mKeyOwner.key->data().topBones());
        mFocuser.setFocusConnector(true);
        mFocuser.setTargetMatrix(mTargetMtx);
    }

    bool TransBoneMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
        auto focus = mFocuser.update(aCamera, aCursor.screenPos());
        bool updated = mFocuser.focusChanged();
        const bool additive = aCursor.modifiers() & Qt::ControlModifier;

        if (aCursor.emitsLeftPressedEvent()) {
            mGesture.end();
            mPressedBone = selectPoseBone(mFocuser, focus, additive);
            mTargets.clear();
            mBaseRotates.clear();

            if (mPressedBone && mPressedBone->parent()) {
                if (mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(mPressedBone->boneId(), mProject.currentTimeInfo())) {
                    mUILogger.pushLog(
                        UILog::tr("Pose Editor : this bone is driven by IK; pose its target instead."),
                        UILogType_Warn
                    );
                    mPressedBone = nullptr;
                } else {
                    const QVector2D center = mPressedBone->parent()->worldPos();
                    const QVector2D tail = mPressedBone->worldPos();
                    const util::Segment2D seg(center, tail - center);
                    const QVector2D cursorPos =
                        mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
                    const QVector2D grabbed = util::CollDetect::getPosOnLine(seg, cursorPos);
                    const QVector2D direction = grabbed - center;
                    if (direction.lengthSquared() >= Constant::normalizable()) {
                        mMoveOffset = cursorPos - grabbed;
                        mPressCenter = center;
                        mPressDir = direction.normalized();
                        for (Bone2* bone : mFocuser.selectingBones()) {
                            if (bone->isHidden() || bone->isLocked()
                                || (mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(bone->boneId(), mProject.currentTimeInfo()))) {
                                continue;
                            }
                            mTargets.push_back(bone);
                            mBaseRotates.push_back(bone->rotate());
                        }
                    } else {
                        mPressedBone = nullptr;
                    }
                }
            }
            updated = true;
        } else if (aCursor.emitsLeftDraggedEvent()) {
            if (mPressedBone && !mTargets.isEmpty()) {
                const QVector2D cursorPos =
                    mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
                const QVector2D direction = cursorPos - mPressCenter - mMoveOffset;
                if (direction.lengthSquared() >= Constant::normalizable()) {
                    const float delta = util::MathUtil::getAngleDifferenceRad(
                        mPressDir, direction.normalized()
                    );
                    QVector<float> nexts;
                    nexts.reserve(mBaseRotates.size());
                    for (float base : mBaseRotates) {
                        nexts.push_back(base + delta);
                    }
                    rotateBones(nexts);
                }
            }
            updated = true;
        } else if (aCursor.emitsLeftReleasedEvent()) {
            mGesture.end();
            mPressedBone = nullptr;
            mTargets.clear();
            mBaseRotates.clear();
            updated = true;
        }

        return updated;
    }

    void TransBoneMode::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
        bone::Renderer renderer(aPainter, aInfo);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setTargetMatrix(mTargetMtx);
        renderer.setConstraintsVisible(constraintsVisible());

        renderer.renderBones(mKeyOwner.key->data().topBones());
    }

    void TransBoneMode::rotateBones(const QVector<float>& aNexts) {
        if (aNexts.size() != mTargets.size()) {
            return;
        }
        const int frame = mProject.animator().currentFrame().get();

        if (mKeyOwner.skeleton) {
            QVector<SkeletonPoseCommand::Edit> edits;
            edits.reserve(mTargets.size());
            bool createsKey = false;
            for (int i = 0; i < mTargets.size(); ++i) {
                const bool writesKey = keying::createsKeyOnEdit(
                    *mKeyOwner.skeleton, mTargets.at(i)->boneId(),
                    Skeleton::Channel_Rotate, 1, autoKey()
                );
                edits.push_back(SkeletonPoseCommand::capture(
                    *mKeyOwner.skeleton, *mTargets.at(i), frame,
                    Skeleton::Channel_Rotate, aNexts.at(i), writesKey
                ));
                createsKey = createsKey || (writesKey && !edits.last().hadKey);
            }

            if (mGesture.continues()) {
                mGesture.command()->modifyValues(aNexts);
                TimeLineEvent event;
                event.setType(TimeLineEvent::Type_ChangeKeyValue);
                event.pushTarget(mTarget, TimeKeyType_Pose, frame);
                mProject.onTimeLineModified(event, false);
            } else {
                mGesture.begin(CmndName::tr("rotate bones"), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
                    auto notifier = new TimeLineUtil::Notifier(mProject);
                    notifier->event().setType(createsKey ? TimeLineEvent::Type_PushKey
                                                        : TimeLineEvent::Type_ChangeKeyValue);
                    notifier->event().pushTarget(mTarget, TimeKeyType_Pose, frame);
                    macro.grabListener(notifier);
                    return new SkeletonPoseCommand(*mKeyOwner.skeleton, frame, edits);
                });
            }
            mKeyOwner.skeleton->samplePose(mProject.currentTimeInfo(), mKeyOwner.key->data());
            return;
        }

        cmnd::Stack& stack = mProject.commandStack();
        TimeLine& timeLine = *mTarget.timeLine();
        if (mGesture.continues()) {
            mGesture.command()->modifyValues(aNexts);
            TimeLineEvent event;
            event.setType(TimeLineEvent::Type_ChangeKeyValue);
            event.pushTarget(mTarget, TimeKeyType_Pose, frame);
            mProject.onTimeLineModified(event, false);
        } else {
            mGesture.begin(CmndName::tr("rotate bones of a posing key"), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
                auto notifier = new TimeLineUtil::Notifier(mProject);
                notifier->event().setType(
                    mKeyOwner.owns() ? TimeLineEvent::Type_PushKey : TimeLineEvent::Type_ChangeKeyValue
                );
                notifier->event().pushTarget(mTarget, TimeKeyType_Pose, frame);
                macro.grabListener(notifier);
                if (mKeyOwner.owns()) {
                    mKeyOwner.pushOwnsKey(stack, timeLine, frame);
                }
                return new RotateBoneSet(mTargets, aNexts);
            });
        }
    }

} // namespace pose
} // namespace ctrl
