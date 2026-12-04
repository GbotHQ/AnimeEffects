#include <algorithm>
#include "util/MathUtil.h"
#include "cmnd/ScopedMacro.h"
#include "core/Constant.h"
#include "core/KeyingPolicy.h"
#include "core/Skeleton.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/pose/pose_SkeletonCommand.h"
#include "ctrl/pose/pose_ScaleBoneMode.h"
#include "ctrl/bone/bone_Renderer.h"

using namespace core;

namespace ctrl {
namespace pose {

    namespace {
        QVector2D normalizedOr(const QVector2D& aVec, float aAngle) {
            if (aVec.lengthSquared() >= Constant::normalizable()) {
                return aVec.normalized();
            }
            return util::MathUtil::getVectorFromPolarCoord(1.0f, aAngle);
        }
    } // namespace

    ScaleBoneMode::ScaleBoneMode(Project& aProject, const Target& aTarget, KeyOwner& aKey, UILogger& aUILogger):
        mProject(aProject),
        mTarget(*aTarget.node),
        mTargetMtx(aTarget.mtx),
        mTargetInvMtx(aTarget.invMtx),
        mKeyOwner(aKey),
        mUILogger(aUILogger),
        mFocuser(),
        mGesture(mProject.commandStack()),
        mPressPos(),
        mPressedBone(nullptr),
        mTargets(),
        mBaseScales(),
        mAlongUnits(),
        mAcrossUnits(),
        mAxis(1.0f, 0.0f),
        mPerp(0.0f, 1.0f) {
        XC_PTR_ASSERT(mKeyOwner.key);
        mFocuser.setTopBones(mKeyOwner.key->data().topBones());
        mFocuser.setFocusConnector(true);
        mFocuser.setTargetMatrix(mTargetMtx);
    }

    bool ScaleBoneMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
        auto focus = mFocuser.update(aCamera, aCursor.screenPos());
        bool updated = mFocuser.focusChanged();
        const bool additive = aCursor.modifiers() & Qt::ControlModifier;

        if (aCursor.emitsLeftPressedEvent()) {
            mGesture.end();
            mPressedBone = selectPoseBone(mFocuser, focus, additive);
            mTargets.clear();
            mBaseScales.clear();
            mAlongUnits.clear();
            mAcrossUnits.clear();

            if (mPressedBone) {
                if (mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(mPressedBone->boneId(), mProject.currentTimeInfo())) {
                    mUILogger.pushLog(
                        UILog::tr("Pose Editor : this bone is driven by IK; pose its target instead."),
                        UILogType_Warn
                    );
                    mPressedBone = nullptr;
                } else {
                    const Linear2& linear = mPressedBone->worldLinear();
                    mAxis = normalizedOr(linear.map(QVector2D(1.0f, 0.0f)), mPressedBone->worldAngle());
                    mPerp = normalizedOr(
                        linear.map(QVector2D(0.0f, 1.0f)), mPressedBone->worldAngle() + 0.5f * M_PI
                    );

                    for (Bone2* bone : mFocuser.selectingBones()) {
                        if (bone->isHidden() || bone->isLocked()
                            || (mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(bone->boneId(), mProject.currentTimeInfo()))) {
                            continue;
                        }
                        const Bone2* rest = mKeyOwner.skeleton
                            ? mKeyOwner.skeleton->findBone(bone->boneId()) : nullptr;
                        const float length = rest ? rest->localPos().length() : 1.0f;
                        const float alongUnit = std::max(length, Constant::normalizable());
                        float thickness = 0.0f;
                        if (rest) {
                            thickness = std::max(rest->range(0).x(), rest->range(1).x());
                        }
                        mTargets.push_back(bone);
                        mBaseScales.push_back(bone->scale());
                        mAlongUnits.push_back(alongUnit);
                        mAcrossUnits.push_back(std::max(thickness, alongUnit * 0.25f));
                    }
                    mPressPos = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
                }
            }
            updated = true;
        } else if (aCursor.emitsLeftDraggedEvent()) {
            if (mPressedBone && !mTargets.isEmpty()) {
                const QVector2D cursorPos =
                    mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
                const QVector2D delta = cursorPos - mPressPos;
                const float along = QVector2D::dotProduct(delta, mAxis);
                const float across = QVector2D::dotProduct(delta, mPerp);
                QVector<QVector2D> nexts;
                nexts.reserve(mTargets.size());
                for (int i = 0; i < mTargets.size(); ++i) {
                    QVector2D next(
                        mBaseScales.at(i).x() + along / mAlongUnits.at(i),
                        mBaseScales.at(i).y() + across / mAcrossUnits.at(i)
                    );
                    next.setX(std::max(Constant::scaleMin(), std::min(Constant::scaleMax(), next.x())));
                    next.setY(std::max(Constant::scaleMin(), std::min(Constant::scaleMax(), next.y())));
                    nexts.push_back(next);
                }
                scaleBones(nexts);
            }
            updated = true;
        } else if (aCursor.emitsLeftReleasedEvent()) {
            mGesture.end();
            mPressedBone = nullptr;
            mTargets.clear();
            mBaseScales.clear();
            mAlongUnits.clear();
            mAcrossUnits.clear();
            updated = true;
        }

        return updated;
    }

    void ScaleBoneMode::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
        bone::Renderer renderer(aPainter, aInfo);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setTargetMatrix(mTargetMtx);
        renderer.setConstraintsVisible(constraintsVisible());

        renderer.renderBones(mKeyOwner.key->data().topBones());
    }

    void ScaleBoneMode::scaleBones(const QVector<QVector2D>& aScales) {
        if (!mKeyOwner.skeleton || aScales.size() != mTargets.size()) {
            return;
        }
        const int frame = mProject.animator().currentFrame().get();
        QVector<float> values;
        values.reserve(mTargets.size() * 2);
        for (const QVector2D& scale : aScales) {
            values.push_back(scale.x());
            values.push_back(scale.y());
        }

        const bool continuing = mGesture.continues();
        if (continuing) {
            mGesture.command()->modifyValues(values);
        } else {
            QVector<SkeletonPoseCommand::Edit> edits;
            edits.reserve(mTargets.size() * 2);
            bool createsKey = false;
            for (int i = 0; i < mTargets.size(); ++i) {
                const QVector2D& scale = aScales.at(i);
                const bool writesKey = keying::createsKeyOnEdit(
                    *mKeyOwner.skeleton, mTargets.at(i)->boneId(),
                    Skeleton::Channel_ScaleX, 2, autoKey()
                );
                edits.push_back(SkeletonPoseCommand::capture(
                    *mKeyOwner.skeleton, *mTargets.at(i), frame,
                    Skeleton::Channel_ScaleX, scale.x(), writesKey
                ));
                edits.push_back(SkeletonPoseCommand::capture(
                    *mKeyOwner.skeleton, *mTargets.at(i), frame,
                    Skeleton::Channel_ScaleY, scale.y(), writesKey
                ));
                createsKey = createsKey || (writesKey && !edits.at(edits.size() - 2).hadKey);
                createsKey = createsKey || (writesKey && !edits.last().hadKey);
            }
            mGesture.begin(CmndName::tr("scale bones"), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
                auto notifier = new TimeLineUtil::Notifier(mProject);
                notifier->event().setType(createsKey ? TimeLineEvent::Type_PushKey
                                                    : TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushTarget(mTarget, TimeKeyType_Pose, frame);
                macro.grabListener(notifier);
                return new SkeletonPoseCommand(*mKeyOwner.skeleton, frame, edits);
            });
        }

        mKeyOwner.skeleton->samplePose(mProject.currentTimeInfo(), mKeyOwner.key->data());
        if (continuing) {
            TimeLineEvent event;
            event.setType(TimeLineEvent::Type_ChangeKeyValue);
            event.pushTarget(mTarget, TimeKeyType_Pose, frame);
            mProject.onTimeLineModified(event, false);
        }
    }

} // namespace pose
} // namespace ctrl
