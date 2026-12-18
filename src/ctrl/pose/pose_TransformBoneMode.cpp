#include <algorithm>
#include <cmath>
#include <QHash>
#include <QSet>
#include "util/MathUtil.h"
#include "util/CollDetect.h"
#include "cmnd/ScopedMacro.h"
#include "core/Constant.h"
#include "core/KeyingPolicy.h"
#include "core/Skeleton.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/pose/pose_SkeletonCommand.h"
#include "ctrl/pose/pose_TransformBoneMode.h"
#include "ctrl/pose/pose_Selection.h"
#include "ctrl/bone/bone_Renderer.h"

using namespace core;

namespace ctrl {
namespace pose {

namespace {
    constexpr float kGizmoHalfWidthPx = 26.0f;
    constexpr float kGizmoHalfHeightPx = 18.0f;

    core::Bone2* findBone(const QList<core::Bone2*>& aTops, int aBoneId) {
        for (core::Bone2* top : aTops) {
            for (core::Bone2::Iterator itr(top); itr.hasNext();) {
                core::Bone2* bone = itr.next();
                if (bone->boneId() == aBoneId) {
                    return bone;
                }
            }
        }
        return nullptr;
    }

    float clampRatio(float aRatio) {
        if (!std::isfinite(aRatio)) return 1.0f;
        return std::max(0.01f, std::min(100.0f, aRatio));
    }
}

TransformBoneMode::TransformBoneMode(Project& aProject, const Target& aTarget,
                                     KeyOwner& aKey, UILogger& aUILogger):
    mProject(aProject),
    mTarget(*aTarget.node),
    mTargetMtx(aTarget.mtx),
    mTargetInvMtx(aTarget.invMtx),
    mKeyOwner(aKey),
    mUILogger(aUILogger),
    mFocuser(),
    mGesture(mProject.commandStack()),
    mSymbol(),
    mHoverFocus(srt::FocusType_TERM),
    mPressedFocus(srt::FocusType_TERM),
    mSymbolValid(false),
    mDragging(false),
    mDrag(Drag_None),
    mAxisMode(Axis_Uniform),
    mTargets(),
    mBaseRotates(),
    mBaseScales(),
    mBaseTranslates(),
    mPressWorldPositions(),
    mInvLinear(),
    mPressPos(),
    mPivotWorld(),
    mPressWorldVec(),
    mPressCenter(),
    mPressDir(1.0f, 0.0f),
    mMoveOffset(),
    mAxisX(1.0f, 0.0f),
    mAxisY(0.0f, 1.0f) {
    XC_PTR_ASSERT(mKeyOwner.key);
    mFocuser.setTopBones(mKeyOwner.key->data().topBones());
    mFocuser.setFocusConnector(true);
    mFocuser.setTargetMatrix(mTargetMtx);
}

bool TransformBoneMode::buildSymbol(const CameraInfo& aCamera) {
    Bone2* primary = mFocuser.selectingBone();
    if (!primary) {
        mSymbolValid = false;
        return false;
    }

    const QVector2D localPos = primary->worldPos();
    const QVector2D pivotWorld = mTargetMtx.map(QVector3D(localPos)).toVector2D();
    const QVector2D localAxis(std::cos(primary->worldAngle()), std::sin(primary->worldAngle()));
    const QVector3D originW = mTargetMtx.map(QVector3D(localPos));
    const QVector3D axisW = mTargetMtx.map(QVector3D(localPos + localAxis));
    const QVector2D axisDirW = (axisW - originW).toVector2D();
    const float angleDeg = std::isfinite(axisDirW.x()) && std::isfinite(axisDirW.y())
        ? util::MathUtil::getDegreeFromRadian(std::atan2(axisDirW.y(), axisDirW.x())) : 0.0f;

    // Constant screen footprint, independent of bone scale and camera zoom.
    const QPointF pivotScreen = aCamera.toScreenPos(pivotWorld).toPointF();
    const QVector2D worldPlusX =
        QVector2D(aCamera.toWorldPos(pivotScreen + QPointF(kGizmoHalfWidthPx, 0.0))) - pivotWorld;
    const QVector2D worldPlusY =
        QVector2D(aCamera.toWorldPos(pivotScreen + QPointF(0.0, kGizmoHalfHeightPx))) - pivotWorld;
    const float halfW = std::max(worldPlusX.length(), 1.0e-4f);
    const float halfH = std::max(worldPlusY.length(), 1.0e-4f);

    QMatrix4x4 contentWorld;
    contentWorld.translate(pivotWorld.x(), pivotWorld.y());
    contentWorld.rotate(angleDeg, 0.0f, 0.0f, 1.0f);
    mSymbol.build(contentWorld, QRectF(-halfW, -halfH, 2.0f * halfW, 2.0f * halfH),
                  pivotWorld, aCamera);
    mSymbolValid = true;
    return true;
}

void TransformBoneMode::clearPress() {
    mDragging = false;
    mDrag = Drag_None;
    mPressedFocus = srt::FocusType_TERM;
    mTargets.clear();
    mBaseRotates.clear();
    mBaseScales.clear();
    mBaseTranslates.clear();
    mPressWorldPositions.clear();
    mInvLinear.clear();
}

QVector<Bone2*> TransformBoneMode::collectTargets(bool aAllowIkTransfer) const {
    QVector<Bone2*> resolved;
    if (!mKeyOwner.skeleton) {
        return resolved;
    }
    const TimeInfo time = mProject.currentTimeInfo();
    for (Bone2* selected : mFocuser.selectingBones()) {
        if (!selected || selected->isHidden() || selected->isLocked()) {
            continue;
        }
        Bone2* target = selected;
        if (aAllowIkTransfer) {
            const Bone2* effector = mKeyOwner.skeleton->ikEffectorFor(selected->boneId(), time);
            if (effector && effector->ikTargetBoneId() > 0) {
                if (Bone2* mapped = findBone(mKeyOwner.key->data().topBones(), effector->ikTargetBoneId())) {
                    target = mapped;
                }
            }
        } else if (mKeyOwner.skeleton->isIkDriven(selected->boneId(), time)) {
            continue;
        }
        if (target->isHidden() || target->isLocked()) {
            continue;
        }
        if (!resolved.contains(target)) {
            resolved.push_back(target);
        }
    }
    return resolved;
}

void TransformBoneMode::applyValues(const QVector<float>& aValues,
                                    const QVector<int>& aChannels,
                                    const char* aMacroName) {
    if (!mKeyOwner.skeleton || mTargets.isEmpty() || aValues.isEmpty() || aChannels.isEmpty()) {
        return;
    }
    const bool continuing = mGesture.continues();
    const int frame = mProject.animator().currentFrame().get();

    if (continuing) {
        mGesture.command()->modifyValues(aValues);
    } else {
        QVector<SkeletonPoseCommand::Edit> edits;
        edits.reserve(mTargets.size() * aChannels.size());
        bool createsKey = false;
        const int channelCount = aChannels.size();
        int valueIndex = 0;
        for (Bone2* bone : mTargets) {
            const bool writesKey = keying::createsKeyOnEdit(
                *mKeyOwner.skeleton, bone->boneId(), aChannels.first(), channelCount, autoKey()
            );
            for (int channel : aChannels) {
                if (valueIndex >= aValues.size()) {
                    break;
                }
                edits.push_back(SkeletonPoseCommand::capture(
                    *mKeyOwner.skeleton, *bone, frame, channel, aValues.at(valueIndex++), writesKey
                ));
                createsKey = createsKey || (writesKey && !edits.last().hadKey);
            }
        }
        mGesture.begin(CmndName::tr(aMacroName), [&](cmnd::ScopedMacro& macro) -> PoseCommand* {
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

void TransformBoneMode::beginBoneRotate(const AbstractCursor& aCursor, Bone2* aPressed) {
    if (!aPressed || !aPressed->parent()) {
        return;
    }
    if (mKeyOwner.skeleton
        && mKeyOwner.skeleton->isIkDriven(aPressed->boneId(), mProject.currentTimeInfo())) {
        mUILogger.pushLog(
            UILog::tr("Pose Editor : this bone is driven by IK; pose its target instead."),
            UILogType_Warn
        );
        return;
    }
    const QVector2D center = aPressed->parent()->worldPos();
    const QVector2D tail = aPressed->worldPos();
    const util::Segment2D seg(center, tail - center);
    const QVector2D cursorPos = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
    const QVector2D grabbed = util::CollDetect::getPosOnLine(seg, cursorPos);
    const QVector2D direction = grabbed - center;
    if (direction.lengthSquared() < Constant::normalizable()) {
        return;
    }
    mMoveOffset = cursorPos - grabbed;
    mPressCenter = center;
    mPressDir = direction.normalized();

    mTargets.clear();
    mBaseRotates.clear();
    const TimeInfo time = mProject.currentTimeInfo();
    for (Bone2* bone : mFocuser.selectingBones()) {
        if (!bone || bone->isHidden() || bone->isLocked()
            || (mKeyOwner.skeleton && mKeyOwner.skeleton->isIkDriven(bone->boneId(), time))) {
            continue;
        }
        mTargets.push_back(bone);
        mBaseRotates.push_back(bone->rotate());
    }
    if (!mTargets.isEmpty()) {
        mDrag = Drag_BoneRotate;
        mDragging = true;
    }
}

void TransformBoneMode::beginTranslate(const AbstractCursor& aCursor) {
    mTargets = collectTargets(true);
    if (mTargets.isEmpty()) {
        return;
    }
    mInvLinear.clear();
    mPressWorldPositions.clear();
    for (Bone2* bone : mTargets) {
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
    mDrag = Drag_Translate;
    mDragging = true;
}

void TransformBoneMode::beginRotate(const AbstractCursor& aCursor) {
    mTargets = collectTargets(false);
    if (mTargets.isEmpty()) {
        return;
    }
    Bone2* primary = mFocuser.selectingBone();
    if (!primary || !mTargets.contains(primary)) {
        primary = mTargets.first();
    }
    mPivotWorld = primary->worldPos();
    mPressPos = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
    mPressWorldVec = mPressPos - mPivotWorld;
    if (mPressWorldVec.lengthSquared() < Constant::normalizable()) {
        return;
    }
    mBaseRotates.clear();
    for (Bone2* bone : mTargets) {
        mBaseRotates.push_back(bone->rotate());
    }
    mDrag = Drag_Rotate;
    mDragging = true;
}

void TransformBoneMode::beginScale(const CameraInfo&, const AbstractCursor& aCursor,
                                   srt::FocusType aFocus) {
    mTargets = collectTargets(false);
    if (mTargets.isEmpty()) {
        return;
    }
    Bone2* primary = mFocuser.selectingBone();
    if (!primary || !mTargets.contains(primary)) {
        primary = mTargets.first();
    }
    mPivotWorld = primary->worldPos();
    mPressPos = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
    mPressWorldVec = mPressPos - mPivotWorld;
    if (mPressWorldVec.lengthSquared() < Constant::normalizable()) {
        return;
    }
    const Linear2& linear = primary->worldLinear();
    QVector2D axis = linear.map(QVector2D(1.0f, 0.0f));
    QVector2D perp = linear.map(QVector2D(0.0f, 1.0f));
    if (axis.lengthSquared() < Constant::normalizable()) {
        axis = QVector2D(std::cos(primary->worldAngle()), std::sin(primary->worldAngle()));
    }
    if (perp.lengthSquared() < Constant::normalizable()) {
        perp = QVector2D(-axis.y(), axis.x());
    }
    mAxisX = axis.normalized();
    mAxisY = perp.normalized();
    mAxisMode = (aFocus == srt::FocusType_ScaleX) ? Axis_X
               : (aFocus == srt::FocusType_ScaleY) ? Axis_Y : Axis_Uniform;
    mBaseScales.clear();
    for (Bone2* bone : mTargets) {
        mBaseScales.push_back(bone->scale());
    }
    mDrag = Drag_Scale;
    mDragging = true;
}

void TransformBoneMode::updateBoneRotate(const CameraInfo&, const AbstractCursor& aCursor) {
    if (mTargets.isEmpty()) {
        return;
    }
    const QVector2D cursorPos = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
    const QVector2D direction = cursorPos - mPressCenter - mMoveOffset;
    if (direction.lengthSquared() < Constant::normalizable()) {
        return;
    }
    const float delta = util::MathUtil::getAngleDifferenceRad(
        mPressDir, direction.normalized()
    );
    QVector<float> values;
    values.reserve(mTargets.size());
    for (float base : mBaseRotates) {
        values.push_back(base + delta);
    }
    applyValues(values, {Skeleton::Channel_Rotate}, "rotate bones");
}

void TransformBoneMode::updateRotate(const CameraInfo&, const AbstractCursor& aCursor) {
    if (mTargets.isEmpty()) {
        return;
    }
    const QVector2D cursorLocal = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
    const QVector2D current = cursorLocal - mPivotWorld;
    if (current.lengthSquared() < Constant::normalizable()) {
        return;
    }
    const float delta = util::MathUtil::getAngleDifferenceRad(
        mPressWorldVec.normalized(), current.normalized()
    );
    QVector<float> values;
    values.reserve(mTargets.size());
    for (float base : mBaseRotates) {
        values.push_back(base + delta);
    }
    applyValues(values, {Skeleton::Channel_Rotate}, "rotate bones");
}

void TransformBoneMode::updateTranslate(const CameraInfo&, const AbstractCursor& aCursor) {
    if (mTargets.isEmpty()) {
        return;
    }
    const QVector2D cursorPos = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
    const QVector2D delta = cursorPos - mPressPos;
    if (delta.lengthSquared() < Constant::normalizable() * 0.01f) {
        return;
    }
    // Same parent-first solve as TranslateBoneMode: selected ancestors move the
    // whole subtree, and selected descendants receive only the remaining delta.
    QHash<const Bone2*, int> targetIndices;
    for (int i = 0; i < mTargets.size(); ++i) {
        targetIndices.insert(mTargets.at(i), i);
    }
    QVector<QVector2D> nexts(mTargets.size());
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
            const QVector2D desired = mPressWorldPositions.at(index) + delta;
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
    QVector<float> values;
    values.reserve(mTargets.size() * 2);
    for (const QVector2D& translate : nexts) {
        values.push_back(translate.x());
        values.push_back(translate.y());
    }
    applyValues(values, {Skeleton::Channel_TranslateX, Skeleton::Channel_TranslateY}, "move bones");
}

void TransformBoneMode::updateScale(const CameraInfo&, const AbstractCursor& aCursor) {
    if (mTargets.isEmpty()) {
        return;
    }
    const QVector2D cursorLocal = mTargetInvMtx.map(QVector3D(aCursor.worldPos())).toVector2D();
    const QVector2D current = cursorLocal - mPivotWorld;
    const float pressX = QVector2D::dotProduct(mPressWorldVec, mAxisX);
    const float pressY = QVector2D::dotProduct(mPressWorldVec, mAxisY);
    const float nowX = QVector2D::dotProduct(current, mAxisX);
    const float nowY = QVector2D::dotProduct(current, mAxisY);
    const float ratioX = std::fabs(pressX) > 1.0e-4f ? nowX / pressX : 1.0f;
    const float ratioY = std::fabs(pressY) > 1.0e-4f ? nowY / pressY : 1.0f;
    float factorX = ratioX;
    float factorY = ratioY;
    if (mAxisMode == Axis_X) {
        factorY = 1.0f;
    } else if (mAxisMode == Axis_Y) {
        factorX = 1.0f;
    }
    factorX = clampRatio(factorX);
    factorY = clampRatio(factorY);

    QVector<float> values;
    values.reserve(mTargets.size() * 2);
    for (const QVector2D& base : mBaseScales) {
        const float sx = std::max(Constant::scaleMin(), std::min(Constant::scaleMax(), base.x() * factorX));
        const float sy = std::max(Constant::scaleMin(), std::min(Constant::scaleMax(), base.y() * factorY));
        values.push_back(sx);
        values.push_back(sy);
    }
    applyValues(values, {Skeleton::Channel_ScaleX, Skeleton::Channel_ScaleY}, "scale bones");
}

bool TransformBoneMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
    auto focus = mFocuser.update(aCamera, aCursor.screenPos());
    bool updated = mFocuser.focusChanged();
    const bool additive = aCursor.modifiers() & Qt::ControlModifier;

    buildSymbol(aCamera);
    const auto symbolFocusAt = [&](const QVector2D& aScreenPos) -> srt::FocusType {
        if (!mSymbolValid)
            return srt::FocusType_TERM;
        const srt::FocusType hit = mSymbol.findFocus(aScreenPos, false).first;
        // A direct hit on a bone stays the pose gesture (drag = bend); the
        // interior translation handle is the empty area of the SRT box.
        if (hit == srt::FocusType_Trans && focus && mFocuser.isDirectHit())
            return srt::FocusType_TERM;
        return hit;
    };
    if (!mDragging && mSymbolValid) {
        const srt::FocusType hover = symbolFocusAt(aCursor.screenPos());
        if (hover != mHoverFocus) {
            mHoverFocus = hover;
            updated = true;
        }
    }

    if (aCursor.emitsLeftPressedEvent()) {
        mGesture.end();
        clearPress();
        const bool hasSelection = !mFocuser.selectingBones().isEmpty();
        if (hasSelection && mSymbolValid) {
            const srt::FocusType symbolHit = symbolFocusAt(aCursor.screenPos());
            mPressedFocus = symbolHit;
            if (symbolHit == srt::FocusType_Rotate) {
                beginRotate(aCursor);
            } else if (symbolHit == srt::FocusType_Trans) {
                beginTranslate(aCursor);
            } else if (symbolHit == srt::FocusType_Scale
                       || symbolHit == srt::FocusType_ScaleX
                       || symbolHit == srt::FocusType_ScaleY) {
                beginScale(aCamera, aCursor, symbolHit);
            }
        }
        if (!mDragging) {
            Bone2* pressed = selectPoseBone(mFocuser, focus, additive);
            if (pressed) {
                // Begin the bone rotation after selecting so the press checks
                // the bone just picked, not the previous selection.
                beginBoneRotate(aCursor, pressed);
            }
            buildSymbol(aCamera);
            if (mSymbolValid) {
                mHoverFocus = symbolFocusAt(aCursor.screenPos());
            } else {
                mHoverFocus = srt::FocusType_TERM;
            }
        }
        updated = true;
    } else if (aCursor.emitsLeftDraggedEvent()) {
        if (mDragging) {
            switch (mDrag) {
            case Drag_BoneRotate: updateBoneRotate(aCamera, aCursor); break;
            case Drag_Translate: updateTranslate(aCamera, aCursor); break;
            case Drag_Rotate: updateRotate(aCamera, aCursor); break;
            case Drag_Scale: updateScale(aCamera, aCursor); break;
            default: break;
            }
        }
        updated = true;
    } else if (aCursor.emitsLeftReleasedEvent()) {
        mGesture.end();
        clearPress();
        buildSymbol(aCamera);
        if (mSymbolValid) {
            mHoverFocus = mSymbol.findFocus(aCursor.screenPos(), false).first;
        } else {
            mHoverFocus = srt::FocusType_TERM;
        }
        updated = true;
    }

    return updated;
}

void TransformBoneMode::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
    bone::Renderer renderer(aPainter, aInfo);
    renderer.setAntialiasing(true);
    renderer.setFocusConnector(true);
    renderer.setTargetMatrix(mTargetMtx);
    renderer.setConstraintsVisible(constraintsVisible());
    renderer.renderBones(mKeyOwner.key->data().topBones());

    buildSymbol(aInfo.camera);
    if (mSymbolValid) {
        const srt::FocusType focus = mPressedFocus != srt::FocusType_TERM
            ? mPressedFocus : mHoverFocus;
        mSymbol.draw(aInfo, aPainter, focus, false, true);
    }
}

Qt::CursorShape TransformBoneMode::cursorShape() const {
    if (mSymbolValid) {
        const srt::FocusType focus = mPressedFocus != srt::FocusType_TERM
            ? mPressedFocus : mHoverFocus;
        if (focus != srt::FocusType_TERM) {
            return mSymbol.cursorShape(focus);
        }
    }
    return Qt::ArrowCursor;
}

QCursor TransformBoneMode::cursor() const {
    const srt::FocusType focus = mPressedFocus != srt::FocusType_TERM
        ? mPressedFocus : mHoverFocus;
    if (mSymbolValid && focus == srt::FocusType_Rotate) {
        return srt::rotationCursor();
    }
    return QCursor(cursorShape());
}

} // namespace pose
} // namespace ctrl
