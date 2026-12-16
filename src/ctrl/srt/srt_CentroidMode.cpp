#include <algorithm>
#include <cmath>
#include "cmnd/ScopedMacro.h"
#include "core/Linear2.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/srt/srt_CentroidMode.h"

namespace {
static const float kTransRange = 3.0f;
static const float kCrossRadius = 30.0f;
static const float kCrossSub = 8.0f;
} // namespace

using namespace core;

namespace ctrl {
namespace srt {

namespace {
bool sameCentroidValue(float aLhs, float aRhs) {
    if (aLhs == aRhs) return true;
    const double scale = std::max(1.0, std::max(double(std::fabs(aLhs)), double(std::fabs(aRhs))));
    return std::fabs(double(aLhs) - double(aRhs)) <= 1.0e-6 * scale;
}
bool sameCentroidVec(const QVector2D& aLhs, const QVector2D& aRhs) {
    return sameCentroidValue(aLhs.x(), aRhs.x()) && sameCentroidValue(aLhs.y(), aRhs.y());
}
} // namespace

    CentroidMode::CentroidMode(Project& aProject, ObjectNode& aTarget, KeyOwner& aKeyOwner):
        mProject(aProject),
        mTarget(aTarget),
        mKeyOwner(aKeyOwner),
        mFocusing(),
        mMoving(),
        mBaseVec(),
        mBasePosition(),
        mBaseCentroid(),
        mCommandRef(),
        mAdjustPosition() {
        XC_PTR_ASSERT(mTarget.timeLine());
    }

    CentroidMode::~CentroidMode() {
        finishCentroid();
    }

    void CentroidMode::updateParam(const SRTParam& aParam) { mAdjustPosition = aParam.adjustPosition; }

    bool CentroidMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
        auto parentMtx = mKeyOwner.parentMtx;
        auto worldSRMtx = mKeyOwner.parentMtx * mKeyOwner.localSRMatrix();
        QMatrix4x4 parentInvMtx;
        QMatrix4x4 worldSRInvMtx;
        const bool hasParentInv = invertAffineMatrix4(parentMtx, parentInvMtx);
        const bool hasWorldInv = invertAffineMatrix4(worldSRMtx, worldSRInvMtx);

        auto curPos = aCursor.worldPos();
        auto center = getWorldSymbolPos();
        const bool prevFocus = mFocusing;
        mFocusing = aCamera.toScreenLength((center - curPos).length()) <= kCrossRadius;
        bool mod = (prevFocus != mFocusing);

        if (aCursor.emitsLeftPressedEvent()) {
            if (mFocusing && hasParentInv && hasWorldInv) {
                mMoving = true;
                mBaseVec = center - curPos;
                mBaseCentroid = (worldSRInvMtx.map(QVector3D(center))).toVector2D();
                mBasePosition = (parentInvMtx.map(QVector3D(center))).toVector2D();
                mCommandRef = nullptr;
                mMacro = nullptr;
                mPressPos = mKeyOwner.move.pos();
                mPressCentroid = mKeyOwner.move.centroid();
                mLastCentroidMove = QVector2D();
                mLastPositionMove = QVector2D();
                mEvents.begin(&mProject);
            }
            mod = true;
        } else if (aCursor.emitsLeftDraggedEvent()) {
            if (mMoving && hasParentInv && hasWorldInv) {
                auto newCentroid = (worldSRInvMtx.map(QVector3D(curPos + mBaseVec))).toVector2D();
                auto newPosition = (parentInvMtx.map(QVector3D(curPos + mBaseVec))).toVector2D();
                moveCentroid(newCentroid, newPosition);
                if (mNeedsReset) {
                    finishCentroid();
                    mMoving = false;
                    mCommandRef = nullptr;
                    return true;
                }
                mKeyOwner.move.setCentroid(newCentroid);
                mKeyOwner.move.setPos(newPosition);
                mKeyOwner.updatePosture(mTarget.timeLine()->current());
            }
            mod = true;
        } else if (aCursor.emitsLeftReleasedEvent()) {
            finishCentroid();
            mCommandRef = nullptr;
            mMoving = false;
            mod = true;
        }

        return mod;
    }

    void CentroidMode::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
        const QColor idleColor(100, 100, 255, 255);
        const QColor focusColor(255, 255, 255, 255);
        const QBrush brush((mFocusing || mMoving) ? focusColor : idleColor);
        const QPointF c = aInfo.camera.toScreenPos(getWorldSymbolPos().toPointF());
        const QPointF h(kCrossRadius, 0.0f);
        const QPointF v(0.0f, kCrossRadius);
        const QPointF hs(kCrossSub, 0.0f);
        const QPointF vs(0.0f, kCrossSub);

        aPainter.setPen(QPen(brush, 1.5f, Qt::SolidLine));
        aPainter.setBrush(brush);
        aPainter.drawEllipse(c, kTransRange, kTransRange);

        aPainter.setPen(QPen(brush, 1.5f, Qt::DashLine));
        aPainter.drawLine(c - h, c - hs);
        aPainter.drawLine(c + h, c + hs);
        aPainter.drawLine(c - v, c - vs);
        aPainter.drawLine(c + v, c + vs);
    }

    void CentroidMode::moveCentroid(const QVector2D& aNewCentroid, const QVector2D& aNewPosition) {
        XC_PTR_ASSERT(mTarget.timeLine());

        cmnd::Stack& stack = mProject.commandStack();
        const int frame = mProject.animator().currentFrame().get();
        TimeLine& line = *mTarget.timeLine();
        const bool usesKeys =
            line.hasAnyChannelKey(TimeKeyType_Move, frame)
            || mKeyOwner.moveTarget != KeyTarget::BaseValue
            || mKeyOwner.centroidTarget != KeyTarget::BaseValue;
        // A static transform has no key at the playhead: the edit belongs to the
        // BASE VALUE, exactly as it does in MoveMode and the inspector.
        const int editFrame = usesKeys ? frame : TimeLine::kBaseValueIndex;
        auto centroidMove = aNewCentroid - mBaseCentroid;
        auto positionMove = aNewPosition - mBasePosition;
        mLastCentroidMove = centroidMove;
        mLastPositionMove = positionMove;

        if (mCommandRef && !mProject.commandStack().isModifiable(mCommandRef)) {
            mNeedsReset = true;
            return;
        }
        const auto notifyMoveChannels = [&]() {
            TimeLineEvent event;
            event.setType(TimeLineEvent::Type_ChangeKeyValue);
            bool anyBase = false;
            for (int component = 0; component < 4; ++component) {
                if (line.channelKey(TimeKeyType_Move, component, frame)) {
                    event.pushTarget(
                        mTarget, TimeKeyPos(line, TimeKeyType_Move, frame, component)
                    );
                } else {
                    anyBase = true;
                }
            }
            if (anyBase) event.pushBaseValueTarget(mTarget, TimeKeyType_Move);
            mEvents.push(event);
        };

        if (mCommandRef) {
            // modify command
            mCommandRef->modifyValue(centroidMove, positionMove);
            notifyMoveChannels();
        } else {
            bool createsKey = false;
            if (usesKeys) {
                for (int c = 0; c < 4; ++c) {
                    const KeyTarget pairTarget = c < 2
                        ? mKeyOwner.moveTarget : mKeyOwner.centroidTarget;
                    if (pairTarget == KeyTarget::NewKey
                        && !line.channelKey(TimeKeyType_Move, c, frame)) {
                        createsKey = true;
                        break;
                    }
                }
            }
            TimeLineEvent firstEvent;
            {
                cmnd::ScopedMacro macro(stack, CmndName::tr("update centroid of a moving key"));
                core::ChannelKey* ownedKeys[4] = {};
                if (usesKeys) {
                    mKeyOwner.pushOwningMoveKey(stack, line, frame, ownedKeys);
                }

                // set notifier from the channels that actually become keys
                auto notifier = new TimeLineUtil::Notifier(mProject, false);
                TimeLineEvent event;
                event.setType(
                    createsKey ? TimeLineEvent::Type_PushKey
                               : TimeLineEvent::Type_ChangeKeyValue
                );
                bool anyBase = false;
                for (int component = 0; component < 4; ++component) {
                    if (ownedKeys[component]) {
                        event.pushTarget(
                            mTarget, TimeKeyPos(line, TimeKeyType_Move, frame, component)
                        );
                    } else {
                        anyBase = true;
                    }
                }
                if (anyBase) event.pushBaseValueTarget(mTarget, TimeKeyType_Move);
                firstEvent = event;
                notifier->event() = event;
                macro.grabListener(notifier);

                // create move command
                mCommandRef = new CentroidMover(
                    line, centroidMove, positionMove, editFrame, mAdjustPosition,
                    usesKeys ? ownedKeys : nullptr
                );
                stack.push(mCommandRef);
            }
            mMacro = stack.lastCommand();
            mEvents.push(firstEvent);
        }
    }

    void CentroidMode::finishCentroid() {
        if (!mMoving) {
            mEvents.discard();
            mMacro = nullptr;
            mCommandRef = nullptr;
            return;
        }
        const bool netZero =
            sameCentroidVec(mLastCentroidMove, QVector2D())
            && (!mAdjustPosition || sameCentroidVec(mLastPositionMove, QVector2D()));
        bool discarded = false;
        if (mCommandRef && mMacro && netZero) {
            discarded = mProject.commandStack().discardLastEdit(mMacro);
        }
        if (discarded) {
            mEvents.discard();
            mKeyOwner.move.setPos(mPressPos);
            mKeyOwner.move.setCentroid(mPressCentroid);
            mKeyOwner.updatePosture(mTarget.timeLine()->current());
        } else if (mCommandRef || !mEvents.isEmpty()) {
            mEvents.flush();
        } else {
            mEvents.discard();
        }
        mCommandRef = nullptr;
        mMacro = nullptr;
    }

    QVector2D CentroidMode::getWorldSymbolPos() const {
        return ((mKeyOwner.parentMtx * mKeyOwner.localSRTMatrix()).map(QVector3D())).toVector2D();
    }

} // namespace srt
} // namespace ctrl
