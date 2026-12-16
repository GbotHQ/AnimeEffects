#include <algorithm>
#include <cmath>
#include "util/MathUtil.h"
#include "cmnd/ScopedMacro.h"
#include "core/Constant.h"
#include "core/Linear2.h"
#include "core/TimeKeyExpans.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_ContentBounds.h"
#include "ctrl/srt/srt_MoveMode.h"

#include "core/Skeleton.h"
#include "core/TimeKeyBlender.h"
#include "core/MeshKey.h"
#include "core/ImageKey.h"

using namespace core;

namespace ctrl::srt {

namespace {
bool samePivotValue(float aLhs, float aRhs) {
    if (aLhs == aRhs) return true;
    const double scale = std::max(1.0, std::max(double(std::fabs(aLhs)), double(std::fabs(aRhs))));
    return std::fabs(double(aLhs) - double(aRhs)) <= 1.0e-6 * scale;
}
bool samePivotVec(const QVector2D& aLhs, const QVector2D& aRhs) {
    return samePivotValue(aLhs.x(), aRhs.x()) && samePivotValue(aLhs.y(), aRhs.y());
}
} // namespace

MoveMode::MoveMode(Project& aProject, ObjectNode& aTarget, KeyOwner& aKeyOwner, UILogger* aUILogger):
        mProject(aProject),
        mTarget(aTarget),
        mKeyOwner(aKeyOwner),
        mUILogger(aUILogger),
        mSRTParam(),
        mTranslate(),
        mAffine(),
        mAffineContext(),
        mAxisPointer(),
        mSymbol(),
        mFocus(FocusType_TERM, QVector2D()),
        mDragging(false),
        mNeedsReset(false),
        mPivotRef(),
        mSuspend(),
        mBasePos(),
        mBaseCentroid(),
        mBaseWorldPos(),
        mBasePivotWorld(),
        mBasePivotOffset(),
        mBasePivotPos(),
        mBasePivotCentroid(),
        mBaseWorldSRInv(),
        mBaseParentInv(),
        mAffinePivotWorld(),
        mAffinePressWorld(),
        mAffineRotateVec(),
        mAffineRotateAccum(),
        mAffineScaleFocus(),
        mAffineScaleBase(),
        mAffineAxis(),
        mAffineWarned() {
        XC_PTR_ASSERT(mTarget.timeLine());
    }

    MoveMode::~MoveMode() {
        clearState();
    }

    void MoveMode::updateParam(const SRTParam& aParam) {
        // The press captures the policy; a change arriving mid-drag must not
        // alter the in-flight gesture. SRTEditor defers the rebuild until the
        // release as well.
        if (mDragging) {
            return;
        }
        mSRTParam = aParam;
    }

    QVector2D MoveMode::symbolPivotWorld() const {
        return mKeyOwner.parentMtx.map(QVector3D(mKeyOwner.move.pos())).toVector2D();
    }

    Qt::CursorShape MoveMode::cursorShape() const {
        if (mFocus.first == FocusType_Pivot) return Qt::CrossCursor;
        return mSymbol.cursorShape(mFocus.first);
    }

    QCursor MoveMode::cursor() const {
        if (mFocus.first == FocusType_Rotate) {
            return rotationCursor();
        }
        return QCursor(cursorShape());
    }

    QRectF MoveMode::contentBounds() const {
        const ContentBounds bounds = contentBoundsForNode(mTarget);
        if (bounds.valid && bounds.rect.width() > 0.0f && bounds.rect.height() > 0.0f) {
            return bounds.rect;
        }
        QSize size = mProject.attribute().imageSize();
        if (!size.isValid()) {
            size = QSize(200, 200);
        }
        return QRectF(-size.width() * 0.5f, -size.height() * 0.5f,
                      size.width(), size.height());
    }

    void MoveMode::warnAffineOnce() {
        if (mAffineWarned || !mUILogger) {
            return;
        }
        mAffineWarned = true;
        mUILogger->pushLog(
            UILog::tr("SRT Editor : ") + UILog::tr(
                "The selected transform is singular or outside the valid range and was skipped."
            ),
            UILogType_Warn
        );
    }

    bool MoveMode::beginAffinePress(
        const CameraInfo& aCamera, const AbstractCursor& aCursor
    ) {
        AffineBase base;
        base.pos = mKeyOwner.move.pos();
        base.centroid = mKeyOwner.move.centroid();
        base.rotate = mKeyOwner.rotate.rotate();
        base.scale = mKeyOwner.scale.scale();
        base.shear = mKeyOwner.shear;
        if (!setupAffineSolve(base, mKeyOwner.parentMtx, mAffineContext)) {
            warnAffineOnce();
            return false;
        }
        mAffinePivotWorld = symbolPivotWorld();
        mAffinePressWorld = aCursor.worldPos();
        if (mFocus.first == FocusType_Rotate) {
            mAffineRotateVec = mAffinePressWorld - mAffinePivotWorld;
            mAffineRotateAccum = 0.0f;
        } else if (mFocus.first == FocusType_Scale) {
            mAffineScaleFocus = aCamera.toWorldVector(mFocus.second);
            if (!std::isfinite(mAffineScaleFocus.x()) || !std::isfinite(mAffineScaleFocus.y())
                || mAffineScaleFocus.length() <= 1.0e-6f) {
                warnAffineOnce();
                return false;
            }
            const float projection = QVector2D::dotProduct(
                mAffinePressWorld - mAffinePivotWorld, mAffineScaleFocus
            );
            if (!std::isfinite(projection) || projection <= 1.0e-6f) {
                warnAffineOnce();
                return false;
            }
            mAffineScaleBase = projection;
        } else if (mFocus.first == FocusType_ScaleX || mFocus.first == FocusType_ScaleY) {
            mAffineAxis = (mFocus.first == FocusType_ScaleX) ? 0 : 1;
            if (!setupAxisPointer(
                    mAffineContext, mAffineAxis, mAffinePivotWorld,
                    mAffinePressWorld, mAxisPointer)) {
                warnAffineOnce();
                return false;
            }
        } else {
            return false;
        }
        const int frame = mProject.animator().currentFrame().get();
        if (!mAffine.begin(mProject, mTarget, mKeyOwner, mSRTParam, frame)) {
            warnAffineOnce();
            return false;
        }
        return true;
    }

    bool MoveMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
        auto& keyParentMtx = mKeyOwner.parentMtx;

        bool mod = false;

        // update symbol
        const QMatrix4x4 contentWorld = keyParentMtx * mKeyOwner.localCSRTMatrix();
        const bool pivotModifier = aCursor.modifiers().testFlag(Qt::AltModifier);
        mSymbol.build(contentWorld, contentBounds(), symbolPivotWorld(), aCamera);

        if (aCursor.emitsLeftPressedEvent()) {
            mFocus = mSymbol.findFocus(aCursor.screenPos(), pivotModifier);
            if (mFocus.first != FocusType_TERM) {
                mDragging = true;
                mSuspend.construct(mProject);
                mAffineWarned = false;
                mPivotRef = nullptr;

                if (mFocus.first == FocusType_Scale || mFocus.first == FocusType_ScaleX ||
                    mFocus.first == FocusType_ScaleY ||
                    mFocus.first == FocusType_Rotate) {
                    if (!beginAffinePress(aCamera, aCursor)) {
                        mAffine.end();
                        mDragging = false;
                        mFocus.first = FocusType_TERM;
                        mSuspend.destruct();
                        return true;
                    }
                } else if (mFocus.first == srt::FocusType_Trans) {
                    mBasePos = mKeyOwner.move.pos();
                    mBaseCentroid = mKeyOwner.move.centroid();
                    mBaseWorldPos = aCursor.worldPos();
                    // The shared channel-aware translation gesture: absolute
                    // from press, X/Y position channels only, centroid untouched.
                    // Forced-key flags are snapshotted with the press so a keying
                    // toggle mid-drag cannot retroactively change what the
                    // gesture commits on its first sample.
                    const bool forceRotateAtPress = mSRTParam.necessarilyRotate;
                    const bool forceScaleAtPress = mSRTParam.necessarilyScale;
                    const bool started = mTranslate.begin(
                        mProject, mSRTParam, QVector<core::ObjectNode*>() << &mTarget,
                        aCursor.worldPos(), false, mUILogger,
                        [this, forceRotateAtPress, forceScaleAtPress](
                            cmnd::Stack& aStack, core::TimeLine& aLine, int aFrame,
                            core::TimeLineEvent& aEvent, bool& aAnyKeyCreated) {
                            if (forceRotateAtPress) {
                                if (core::ChannelKey* key =
                                        mKeyOwner.pushOwningRotateKey(aStack, aLine, aFrame)) {
                                    aAnyKeyCreated = true;
                                    aEvent.pushTarget(
                                        mTarget,
                                        core::TimeKeyPos(
                                            aLine, core::TimeKeyType_Rotate, aFrame, 0
                                        )
                                    );
                                    (void)key;
                                }
                            }
                            if (forceScaleAtPress) {
                                core::ChannelKey* keys[2] = {};
                                mKeyOwner.pushOwningScaleKey(aStack, aLine, aFrame, keys);
                                for (int c = 0; c < 2; ++c) {
                                    if (keys[c]) {
                                        aAnyKeyCreated = true;
                                        aEvent.pushTarget(
                                            mTarget,
                                            core::TimeKeyPos(
                                                aLine, core::TimeKeyType_Scale, aFrame, c
                                            )
                                        );
                                    }
                                }
                            }
                        }
                    );
                    if (!started) {
                        mDragging = false;
                        mFocus.first = FocusType_TERM;
                        mSuspend.destruct();
                        return true;
                    }
                } else if (mFocus.first == srt::FocusType_Pivot) {
                    mBasePivotWorld = mSymbol.pivotWorld();
                    mBasePivotOffset = mBasePivotWorld - aCursor.worldPos();
                    mBasePivotPos = mKeyOwner.move.pos();
                    mBasePivotCentroid = mKeyOwner.move.centroid();
                    mBaseParentInv = mKeyOwner.invParentMtx;
                    const bool invertible = invertAffineMatrix4(
                        keyParentMtx * mKeyOwner.localSRMatrix(), mBaseWorldSRInv
                    );
                    if (!invertible) {
                        mDragging = false;
                        mFocus.first = FocusType_TERM;
                        mSuspend.destruct();
                        return true;
                    }
                    mPivotEvents.begin(&mProject);
                    mPivotMacro = nullptr;
                    mPivotActive = true;
                }
                mod = true;
            }
        } else if (aCursor.emitsLeftDraggedEvent()) {
            if (mFocus.first == srt::FocusType_Pivot) {
                assignPivot(aCursor.worldPos());
            } else if (mFocus.first == srt::FocusType_Trans) {
                mTranslate.drag(aCursor.worldPos());
                if (mTranslate.isAborted()) {
                    // An undo/redo took the command slot mid-drag. The document
                    // already reverted; rebuild this mode from it instead of
                    // leaving the stale preview/gizmo/key state on screen.
                    mNeedsReset = true;
                    clearState();
                } else {
                    mKeyOwner.move.setPos(mTranslate.positionFor(&mTarget));
                    mKeyOwner.move.setCentroid(mBaseCentroid);
                    // The shared position writer may have created X/Y Move keys.
                    // Keep the legacy KeyOwner state truthful so a later forced-key
                    // rotation/scale or pivot gesture in this same mode does not try
                    // to create/push the Move property through the old 4-channel path.
                    const int frame = mTranslate.pinnedFrame();
                    if (mTarget.timeLine()->channelKey(core::TimeKeyType_Move, 0, frame)
                        || mTarget.timeLine()->channelKey(core::TimeKeyType_Move, 1, frame)) {
                        mKeyOwner.moveTarget = srt::KeyTarget::ExistingKey;
                    }
                }
            } else if (mFocus.first == srt::FocusType_Rotate ||
                       mFocus.first == srt::FocusType_Scale ||
                       mFocus.first == srt::FocusType_ScaleX ||
                       mFocus.first == srt::FocusType_ScaleY) {
                AffineSolved solved;
                bool solvedOk = false;
                if (mFocus.first == srt::FocusType_Rotate) {
                    const QVector2D vec = aCursor.worldPos() - mAffinePivotWorld;
                    if (vec.length() > aCamera.toWorldLength(1.0f)) {
                        mAffineRotateAccum +=
                            util::MathUtil::getAngleDifferenceRad(mAffineRotateVec, vec);
                        mAffineRotateVec = vec.normalized();
                    }
                    solvedOk = solveWorldRotation(
                        mAffineContext, double(mAffineRotateAccum), solved
                    );
                } else if (mFocus.first == srt::FocusType_Scale) {
                    const QVector2D vec = aCursor.worldPos() - mAffinePivotWorld;
                    const double projection = double(QVector2D::dotProduct(
                        vec, mAffineScaleFocus
                    ));
                    const double factor = projection / double(mAffineScaleBase);
                    if (std::isfinite(factor) && mAffineScaleBase > 0.0f) {
                        solvedOk = solveUniformScale(mAffineContext, factor, solved);
                    }
                } else {
                    double factor = 0.0;
                    if (axisPointerFactor(
                            mAffineContext, mAxisPointer, mAffinePivotWorld,
                            aCursor.worldPos(), factor)) {
                        solvedOk = solveAxisScale(
                            mAffineContext, mAffineAxis, factor, solved
                        );
                    }
                }
                if (!solvedOk) {
                    warnAffineOnce();
                } else {
                    const auto result = mAffine.apply(solved.values, solved.activeMask);
                    if (result == AffineChannelGesture::Result::Aborted) {
                        mNeedsReset = true;
                    } else if (result == AffineChannelGesture::Result::Rejected) {
                        warnAffineOnce();
                    } else {
                        // Preview and gizmo read the solved affine every sample.
                        // pos/centroid stay untouched: H(pos) == pos for q=P(pos).
                        mKeyOwner.rotate.setRotate(solved.values.rotate);
                        mKeyOwner.scale.setScale(solved.values.scale);
                        mKeyOwner.shear = solved.values.shear;
                    }
                }
            }

            if (mNeedsReset) {
                clearState();
                mod = true;
            } else if (mFocus.first != srt::FocusType_TERM) {
                mod = true;
            }
        } else if (aCursor.emitsLeftReleasedEvent()) {
            clearState();
            mod = true;
        } else {
            srt::FocusType prev = mFocus.first;
            mFocus = mSymbol.findFocus(aCursor.screenPos(), pivotModifier);
            mod = mFocus.first != prev;
        }

        return mod;
    }

    void MoveMode::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
        const QMatrix4x4 contentWorld = mKeyOwner.parentMtx * mKeyOwner.localCSRTMatrix();
        mSymbol.build(contentWorld, contentBounds(), symbolPivotWorld(), aInfo.camera);
        bool grayOut = false;
        {
            const auto& aLine = mTarget.timeLine();
            if ( aLine->current().bone().isUnderOfBinding() || aLine->working().bone().isUnderOfBinding()) {
                grayOut = true;
            }
        }
        grayOut = grayOut || mTranslate.isSkipped(&mTarget);
        mSymbol.draw(aInfo, aPainter, mFocus.first, grayOut);
    }

    void MoveMode::clearState() {
        finalizePivot();
        mDragging = false;
        mPivotRef = nullptr;
        mFocus.first = FocusType_TERM;
        mAffine.end();
        mTranslate.end();
        mSuspend.destruct();
    }

    void MoveMode::finalizePivot() {
        if (!mPivotActive) {
            mPivotEvents.discard();
            mPivotMacro = nullptr;
            return;
        }
        mPivotActive = false;
        const bool netZero = samePivotVec(mKeyOwner.move.pos(), mBasePivotPos)
            && samePivotVec(mKeyOwner.move.centroid(), mBasePivotCentroid);
        bool discarded = false;
        if (mPivotRef && mPivotMacro && netZero) {
            discarded = mProject.commandStack().discardLastEdit(mPivotMacro);
        }
        if (discarded) {
            mPivotEvents.discard();
            mPivotRef = nullptr;
            mKeyOwner.move.setPos(mBasePivotPos);
            mKeyOwner.move.setCentroid(mBasePivotCentroid);
            mKeyOwner.updatePosture(mTarget.timeLine()->current());
        } else if (mPivotRef || !mPivotEvents.isEmpty()) {
            mPivotEvents.flush();
        } else {
            mPivotEvents.discard();
        }
        mPivotMacro = nullptr;
    }

    void MoveMode::assignPivot(const QVector2D& aWorldPos) {
        const QVector2D targetWorld = aWorldPos + mBasePivotOffset;
        const QVector2D baseLocal = mBaseWorldSRInv.map(QVector3D(mBasePivotWorld)).toVector2D();
        const QVector2D targetLocal = mBaseWorldSRInv.map(QVector3D(targetWorld)).toVector2D();
        const QVector2D centroidMove = targetLocal - baseLocal;
        const QVector2D baseParent = mBaseParentInv.map(QVector3D(mBasePivotWorld)).toVector2D();
        const QVector2D targetParent = mBaseParentInv.map(QVector3D(targetWorld)).toVector2D();
        const QVector2D positionMove = targetParent - baseParent;
        const QVector2D newCentroid = mBasePivotCentroid - centroidMove;
        const QVector2D newPosition = mBasePivotPos
            + (mSRTParam.adjustPosition ? positionMove : QVector2D());

        TimeLine& timeLine = *mTarget.timeLine();
        cmnd::Stack& stack = mProject.commandStack();
        const int frame = mProject.animator().currentFrame().get();
        const bool usesKeys =
            timeLine.hasAnyChannelKey(TimeKeyType_Move, frame)
            || mKeyOwner.moveTarget != KeyTarget::BaseValue
            || mKeyOwner.centroidTarget != KeyTarget::BaseValue;
        const int editFrame = usesKeys ? frame : TimeLine::kBaseValueIndex;

        const auto notifyMoveChannels = [&]() {
            TimeLineEvent event;
            event.setType(TimeLineEvent::Type_ChangeKeyValue);
            bool anyBase = false;
            for (int c = 0; c < 4; ++c) {
                if (timeLine.channelKey(TimeKeyType_Move, c, frame)) {
                    event.pushTarget(
                        mTarget, TimeKeyPos(timeLine, TimeKeyType_Move, frame, c)
                    );
                } else {
                    anyBase = true;
                }
            }
            if (anyBase) event.pushBaseValueTarget(mTarget, TimeKeyType_Move);
            mPivotEvents.push(event);
        };

        if (mPivotRef && !stack.isModifiable(mPivotRef)) {
            mNeedsReset = true;
            return;
        }
        if (mPivotRef) {
            mPivotRef->modifyValue(centroidMove, positionMove);
            notifyMoveChannels();
        } else {
            bool createsKey = false;
            if (usesKeys) {
                for (int c = 0; c < 4; ++c) {
                    const KeyTarget pairTarget = c < 2
                        ? mKeyOwner.moveTarget : mKeyOwner.centroidTarget;
                    if (pairTarget == KeyTarget::NewKey
                        && !timeLine.channelKey(TimeKeyType_Move, c, frame)) {
                        createsKey = true;
                        break;
                    }
                }
            }
            TimeLineEvent firstEvent;
            {
                cmnd::ScopedMacro macro(stack, CmndName::tr("update transform pivot"));
                core::ChannelKey* ownedKeys[4] = {};
                if (usesKeys) {
                    mKeyOwner.pushOwningMoveKey(stack, timeLine, frame, ownedKeys);
                }
                TimeLineEvent event;
                event.setType(
                    createsKey ? TimeLineEvent::Type_PushKey
                               : TimeLineEvent::Type_ChangeKeyValue
                );
                bool anyBase = false;
                for (int c = 0; c < 4; ++c) {
                    if (ownedKeys[c]) {
                        event.pushTarget(
                            mTarget, TimeKeyPos(timeLine, TimeKeyType_Move, frame, c)
                        );
                    } else {
                        anyBase = true;
                    }
                }
                if (anyBase) event.pushBaseValueTarget(mTarget, TimeKeyType_Move);
                firstEvent = event;
                auto* notifier = new TimeLineUtil::Notifier(mProject, false);
                notifier->event() = event;
                macro.grabListener(notifier);
                mPivotRef = new CentroidMover(timeLine, centroidMove, positionMove,
                                              editFrame, mSRTParam.adjustPosition,
                                              usesKeys ? ownedKeys : nullptr);
                stack.push(mPivotRef);
            }
            mPivotMacro = stack.lastCommand();
            mPivotEvents.push(firstEvent);
        }

        mKeyOwner.move.setCentroid(newCentroid);
        mKeyOwner.move.setPos(newPosition);
        mKeyOwner.updatePosture(timeLine.current());
    }

} // namespace ctrl::srt
