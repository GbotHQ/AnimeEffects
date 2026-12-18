#include "util/CollDetect.h"
#include "util/MathUtil.h"
#include "cmnd/ScopedMacro.h"
#include "core/Constant.h"
#include "core/KeyingPolicy.h"
#include "core/Skeleton.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/pose/pose_ErasePoseMode.h"
#include "ctrl/pose/pose_SkeletonCommand.h"
#include "ctrl/bone/bone_Renderer.h"

using namespace core;

namespace ctrl {
namespace pose {

    ErasePoseMode::ErasePoseMode(Project& aProject, const Target& aTarget, KeyOwner& aKey):
        mProject(aProject),
        mTarget(*aTarget.node),
        mTargetMtx(aTarget.mtx),
        mTargetInvMtx(aTarget.invMtx),
        mKeyOwner(aKey),
        mGesture(mProject.commandStack()),
        mBrush(),
        mParam(),
        mStroke(),
        mCursorPos(),
        mIsBrushDrawing() {
        XC_PTR_ASSERT(mKeyOwner.key);
    }

    void ErasePoseMode::updateParam(const PoseParam& aParam) {
        IMode::updateParam(aParam);
        // the shared influence brush (ctrl/Brush.h): a pose erase is a stamp like
        // any other, with the pen's pressure and the brush hardness
        mParam = aParam;
        mParam.brush.erase = true;
        mBrush.setRadius(aParam.brush.radius);
    }

    bool ErasePoseMode::updateCursor(const CameraInfo&, const AbstractCursor& aCursor) {
        mCursorPos = aCursor.worldPos();
        mCursorValid = true;
        mBrush.setCenter(mCursorPos);
        mBrush.setRadius(mParam.brush.radius);

        if (aCursor.emitsLeftPressedEvent()) {
            mIsBrushDrawing = true;
            mGesture.end();
            mStroke.begin(mParam.brush, mCursorPos, aCursor.pressure(), [this](const BrushStamp& aStamp) {
                updatePaint(aStamp);
            });
        } else if (aCursor.emitsLeftDraggedEvent()) {
            mStroke.move(mCursorPos, aCursor.pressure());
        } else if (aCursor.emitsLeftReleasedEvent()) {
            mStroke.end();
            mIsBrushDrawing = false;
            mGesture.end();
        }

        return true;
    }

    void ErasePoseMode::updatePaint(const BrushStamp& aStamp) {
        cmnd::Stack& stack = mProject.commandStack();
        TimeLine& timeLine = *mTarget.timeLine();
        const int frame = mProject.animator().currentFrame().get();
        auto& topBones = mKeyOwner.key->data().topBones();

        QVector<float> nextRots;
        QVector<Bone2*> bones;
        {
            for (auto topBone : topBones) {
                Bone2::Iterator itr(topBone);
                while (itr.hasNext()) {
                    auto ptr = itr.next();
                    if (ptr->isHidden() || ptr->isLocked()
                        || (mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(ptr->boneId(), mProject.currentTimeInfo()))) {
                        continue;
                    }
                    auto worldPos = mTargetMtx.map(QVector3D(ptr->worldPos()));
                    // the shared falloff at this stamp: the core erases hardest and
                    // the band fades out, instead of a hard disc with one rate
                    const float distance = (worldPos.toVector2D() - aStamp.center).length();
                    const float weight =
                        aStamp.amount * brushFalloff(distance, aStamp.radius, aStamp.hardness);
                    bones.push_back(ptr);
                    nextRots.push_back(ptr->rotate() * (1.0f - weight));
                }
            }
        }

        if (mKeyOwner.skeleton) {
            // Stable edit set: every bone, as the legacy RotateAllBones command
            // writes the whole pose. See DrawBoneMode for why a filtered set is
            // unsafe across a drag.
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
                mGesture.begin(CmndName::tr("erase a pose"), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
                    auto notifier = new TimeLineUtil::Notifier(mProject);
                    notifier->event().setType(createsKey ? TimeLineEvent::Type_PushKey
                                                        : TimeLineEvent::Type_ChangeKeyValue);
                    notifier->event().pushTarget(mTarget, TimeKeyType_Pose, frame);
                    macro.grabListener(notifier);
                    (void)stack;
                    (void)timeLine;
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
            mGesture.begin(CmndName::tr("erase a pose"), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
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
                return new RotateAllBones(topBones, nextRots);
            });
        }
    }

    void ErasePoseMode::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
        bone::Renderer renderer(aPainter, aInfo);
        renderer.setAntialiasing(true);
        // renderer.setFocusConnector(true);
        renderer.setTargetMatrix(mTargetMtx);
        renderer.setConstraintsVisible(constraintsVisible());

        renderer.renderBones(mKeyOwner.key->data().topBones());

        if (mCursorValid)
            renderer.renderBrush(mBrush, mIsBrushDrawing, mParam.brush.hardness, mParam.brush.erase);
    }

} // namespace pose
} // namespace ctrl
