#include <QHash>
#include <QSet>
#include "util/MathUtil.h"
#include "cmnd/ScopedMacro.h"
#include "core/Constant.h"
#include "core/KeyingPolicy.h"
#include "core/Skeleton.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/pose/pose_SkeletonCommand.h"
#include "ctrl/pose/pose_TranslateBoneMode.h"
#include "ctrl/bone/bone_Renderer.h"

using namespace core;

namespace ctrl {
namespace pose {

    namespace {
        Bone2* findPoseBone(Bone2& aTop, int aBoneId) {
            Bone2::Iterator itr(&aTop);
            while (itr.hasNext()) {
                Bone2* bone = itr.next();
                if (bone->boneId() == aBoneId) {
                    return bone;
                }
            }
            return nullptr;
        }

        Bone2* findPoseBone(const QList<Bone2*>& aTops, int aBoneId) {
            for (Bone2* top : aTops) {
                if (Bone2* bone = findPoseBone(*top, aBoneId)) {
                    return bone;
                }
            }
            return nullptr;
        }
    } // namespace

    TranslateBoneMode::TranslateBoneMode(Project& aProject, const Target& aTarget, KeyOwner& aKey):
        mProject(aProject),
        mTarget(*aTarget.node),
        mTargetMtx(aTarget.mtx),
        mTargetInvMtx(aTarget.invMtx),
        mKeyOwner(aKey),
        mFocuser(),
        mGesture(mProject.commandStack()),
        mPressPos(),
        mPressedBone(nullptr),
        mTargets(),
        mPressWorldPositions(),
        mInvLinear() {
        XC_PTR_ASSERT(mKeyOwner.key);
        mFocuser.setTopBones(mKeyOwner.key->data().topBones());
        mFocuser.setFocusConnector(true);
        mFocuser.setTargetMatrix(mTargetMtx);
    }

    bool TranslateBoneMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
        auto focus = mFocuser.update(aCamera, aCursor.screenPos());
        bool updated = mFocuser.focusChanged();
        const bool additive = aCursor.modifiers() & Qt::ControlModifier;

        if (aCursor.emitsLeftPressedEvent()) {
            mGesture.end();
            mPressedBone = selectPoseBone(mFocuser, focus, additive);
            mTargets.clear();
            mPressWorldPositions.clear();
            mInvLinear.clear();

            if (mPressedBone) {
                QVector<Bone2*> resolved;
                for (Bone2* selected : mFocuser.selectingBones()) {
                    if (selected->isHidden() || selected->isLocked()) {
                        continue;
                    }
                    Bone2* dragBone = selected;
                    if (mKeyOwner.skeleton) {
                        const Bone2* effector = mKeyOwner.skeleton->ikEffectorFor(selected->boneId(), mProject.currentTimeInfo());
                        if (effector && effector->ikTargetBoneId() > 0) {
                            if (Bone2* target = findPoseBone(
                                    mKeyOwner.key->data().topBones(), effector->ikTargetBoneId())) {
                                dragBone = target;
                            }
                        }
                    }
                    if (!resolved.contains(dragBone) && !dragBone->isHidden() && !dragBone->isLocked()) {
                        resolved.push_back(dragBone);
                    }
                }

                for (Bone2* bone : resolved) {
                    mTargets.push_back(bone);
                    mPressWorldPositions.push_back(bone->worldPos());
                    if (bone->parent()) {
                        Linear2 inverse;
                        if (bone->worldLinear().inverted(inverse)) {
                            mInvLinear.push_back(inverse);
                        } else {
                            mInvLinear.push_back(Linear2::rotation(-bone->worldAngle()));
                        }
                    } else {
                        mInvLinear.push_back(Linear2());
                    }
                }
                mPressPos = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
            }
            updated = true;
        } else if (aCursor.emitsLeftDraggedEvent()) {
            if (mPressedBone && !mTargets.isEmpty()) {
                const QVector2D cursorPos =
                    mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
                translateBones(translationsForDelta(cursorPos - mPressPos));
            }
            updated = true;
        } else if (aCursor.emitsLeftReleasedEvent()) {
            mGesture.end();
            mPressedBone = nullptr;
            mTargets.clear();
            mPressWorldPositions.clear();
            mInvLinear.clear();
            updated = true;
        }

        return updated;
    }

    QVector<QVector2D> TranslateBoneMode::translationsForDelta(const QVector2D& aDelta) const {
        QVector<QVector2D> nexts(mTargets.size());
        if (mTargets.isEmpty()) {
            return nexts;
        }
        QHash<const Bone2*, int> targetIndices;
        for (int i = 0; i < mTargets.size(); ++i) {
            targetIndices.insert(mTargets.at(i), i);
        }
        QHash<const Bone2*, QVector2D> finalWorld;
        QSet<const Bone2*> visited;

        const auto place = [&](auto&& aSelf, Bone2* aBone) -> void {
            if (visited.contains(aBone)) {
                return;
            }
            visited.insert(aBone);
            if (aBone->parent()) {
                aSelf(aSelf, aBone->parent());
            }

            QVector2D translate = aBone->translate();
            const auto itr = targetIndices.constFind(aBone);
            if (itr != targetIndices.constEnd()) {
                const int index = itr.value();
                const QVector2D desired = mPressWorldPositions.at(index) + aDelta;
                if (aBone->parent()) {
                    const QVector2D parentWorld = finalWorld.value(aBone->parent());
                    translate = mInvLinear.at(index).map(desired - parentWorld) - aBone->localPos();
                    nexts[index] = translate;
                    finalWorld.insert(aBone, parentWorld + aBone->worldLinear().map(
                        aBone->localPos() + translate
                    ));
                    return;
                }
                translate = desired - aBone->localPos();
                nexts[index] = translate;
                finalWorld.insert(aBone, aBone->localPos() + translate);
                return;
            }

            if (aBone->parent()) {
                finalWorld.insert(aBone, finalWorld.value(aBone->parent()) + aBone->worldLinear().map(
                    aBone->localPos() + translate
                ));
            } else {
                finalWorld.insert(aBone, aBone->localPos() + translate);
            }
        };

        for (Bone2* top : mKeyOwner.key->data().topBones()) {
            for (Bone2::Iterator itr(top); itr.hasNext();) {
                place(place, itr.next());
            }
        }
        return nexts;
    }

    void TranslateBoneMode::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
        bone::Renderer renderer(aPainter, aInfo);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setTargetMatrix(mTargetMtx);
        renderer.setConstraintsVisible(constraintsVisible());

        renderer.renderBones(mKeyOwner.key->data().topBones());
    }

    void TranslateBoneMode::translateBones(const QVector<QVector2D>& aTranslates) {
        if (!mKeyOwner.skeleton || aTranslates.size() != mTargets.size()) {
            return;
        }
        const int frame = mProject.animator().currentFrame().get();
        QVector<float> values;
        values.reserve(mTargets.size() * 2);
        for (const QVector2D& translate : aTranslates) {
            values.push_back(translate.x());
            values.push_back(translate.y());
        }

        const bool continuing = mGesture.continues();
        if (continuing) {
            mGesture.command()->modifyValues(values);
        } else {
            QVector<SkeletonPoseCommand::Edit> edits;
            edits.reserve(mTargets.size() * 2);
            bool createsKey = false;
            for (int i = 0; i < mTargets.size(); ++i) {
                const QVector2D& translate = aTranslates.at(i);
                const bool writesKey = keying::createsKeyOnEdit(
                    *mKeyOwner.skeleton, mTargets.at(i)->boneId(),
                    Skeleton::Channel_TranslateX, 2, autoKey()
                );
                edits.push_back(SkeletonPoseCommand::capture(
                    *mKeyOwner.skeleton, *mTargets.at(i), frame,
                    Skeleton::Channel_TranslateX, translate.x(), writesKey
                ));
                edits.push_back(SkeletonPoseCommand::capture(
                    *mKeyOwner.skeleton, *mTargets.at(i), frame,
                    Skeleton::Channel_TranslateY, translate.y(), writesKey
                ));
                createsKey = createsKey || (writesKey && !edits.at(edits.size() - 2).hadKey);
                createsKey = createsKey || (writesKey && !edits.last().hadKey);
            }
            mGesture.begin(CmndName::tr("move bones"), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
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
