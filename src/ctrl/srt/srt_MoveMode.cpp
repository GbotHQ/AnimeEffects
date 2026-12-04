#include "util/MathUtil.h"
#include "cmnd/ScopedMacro.h"
#include "core/Constant.h"
#include "core/TimeKeyExpans.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/srt/srt_ContentBounds.h"
#include "ctrl/srt/srt_MoveMode.h"

#include "core/Skeleton.h"
#include "core/TimeKeyBlender.h"
#include "core/MeshKey.h"
#include "core/ImageKey.h"

using namespace core;

namespace ctrl::srt {

MoveMode::MoveMode(Project& aProject, ObjectNode& aTarget, KeyOwner& aKeyOwner):
        mProject(aProject),
        mTarget(aTarget),
        mKeyOwner(aKeyOwner),
        mSRTParam(),
        mSymbol(),
        mFocus(FocusType_TERM, QVector2D()),
        mDragging(false),
        mMoveRef(),
        mRotateRef(),
        mScaleRef(),
        mPivotRef(),
        mSuspend(),
        mBaseVec(),
        mBaseValue(),
        mBasePos(),
        mBaseCentroid(),
        mBaseWorldPos(),
        mBasePivotWorld(),
        mBasePivotOffset(),
        mBasePivotPos(),
        mBasePivotCentroid(),
        mBaseWorldSRInv(),
        mBaseParentInv(),
        mBaseRotate(),
        mRotateVec(),
        mRotateAccum() {
        XC_PTR_ASSERT(mTarget.timeLine());
    }

    void MoveMode::updateParam(const SRTParam& aParam) {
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

    bool MoveMode::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
        auto& keyParentMtx = mKeyOwner.parentMtx;

        bool mod = false;

        // update symbol
        const QMatrix4x4 contentWorld = keyParentMtx * mKeyOwner.localCSRTMatrix();
        const bool pivotModifier = aCursor.modifiers().testFlag(Qt::AltModifier);
        mSymbol.build(contentWorld, contentBounds(), symbolPivotWorld(), aCamera);

        if (aCursor.emitsLeftPressedEvent()) {
            mFocus = mSymbol.findFocus(aCursor.screenPos(), pivotModifier);
            auto focusVector = aCamera.toWorldVector(mFocus.second);
            if (mFocus.first != FocusType_TERM) {
                mDragging = true;
                mSuspend.construct(mProject);
                mMoveRef = nullptr;
                mRotateRef = nullptr;
                mScaleRef = nullptr;
                mPivotRef = nullptr;

                if (mFocus.first == FocusType_Scale || mFocus.first == FocusType_ScaleX ||
                    mFocus.first == FocusType_ScaleY) {
                    auto keyWorldPos = mSymbol.pivotWorld();
                    mBaseVec = mKeyOwner.scale.scale();

                    const QVector2D vec = aCursor.worldPos() - keyWorldPos;
                    const float length = QVector2D::dotProduct(vec, focusVector);
                    mBaseValue = std::max(Constant::normalizable(), length);
                } else if (mFocus.first == srt::FocusType_Rotate) {
                    mBaseRotate = mKeyOwner.rotate.rotate();
                    mRotateVec = aCursor.worldPos() - mSymbol.pivotWorld();
                    mRotateAccum = 0.0f;
                } else if (mFocus.first == srt::FocusType_Trans) {
                    mBasePos = mKeyOwner.move.pos();
                    mBaseCentroid = mKeyOwner.move.centroid();
                    mBaseWorldPos = aCursor.worldPos();
                } else if (mFocus.first == srt::FocusType_Pivot) {
                    mBasePivotWorld = mSymbol.pivotWorld();
                    mBasePivotOffset = mBasePivotWorld - aCursor.worldPos();
                    mBasePivotPos = mKeyOwner.move.pos();
                    mBasePivotCentroid = mKeyOwner.move.centroid();
                    mBaseParentInv = mKeyOwner.invParentMtx;
                    bool invertible = false;
                    mBaseWorldSRInv = (keyParentMtx * mKeyOwner.localSRMatrix()).inverted(&invertible);
                    if (!invertible) {
                        mDragging = false;
                        mFocus.first = FocusType_TERM;
                        mSuspend.destruct();
                        return true;
                    }
                }
                mod = true;
            }
        } else if (aCursor.emitsLeftDraggedEvent()) {
            auto focusVector = aCamera.toWorldVector(mFocus.second);

            auto keyWorldPos = mSymbol.pivotWorld();

            if (mFocus.first == srt::FocusType_Pivot) {
                assignPivot(aCursor.worldPos());
            } else if (mFocus.first == srt::FocusType_Trans) {
                // ABSOLUTE FROM THE PRESS, not a delta per sample. The value is
                // press position + the whole cursor displacement, so the result
                // is the same whether the frame loop delivered one sample or
                // thirty.
                auto moveData = mKeyOwner.move;
                const QVector2D worldDelta = aCursor.worldPos() - mBaseWorldPos;
                moveData.setPos(
                    mBasePos
                    + (mKeyOwner.invParentSRMtx.map(QVector3D(worldDelta))).toVector2D()
                );
                moveData.setCentroid(mBaseCentroid);
                assignMove(moveData);
                mKeyOwner.move = moveData;
            } else if (mFocus.first == srt::FocusType_Rotate) {
                // The angle is press-to-current; only the unwrap is accumulated,
                // and it is gesture state rather than the rotated key.
                auto rotData = mKeyOwner.rotate;
                auto vec = aCursor.worldPos() - mSymbol.pivotWorld();
                const float length = vec.length();
                if (length > 1.0f) {
                    mRotateAccum += util::MathUtil::getAngleDifferenceRad(mRotateVec, vec);
                    mRotateVec = vec.normalized();
                }
                rotData.setRotate(mBaseRotate + mRotateAccum);
                assignRotate(rotData);
                mKeyOwner.rotate = rotData;
            } else if (mFocus.first == srt::FocusType_Scale) {
                auto scaleData = mKeyOwner.scale;
                const QVector2D vec = aCursor.worldPos() - keyWorldPos;
                const float length = QVector2D::dotProduct(vec, focusVector);
                scaleData.setScaleX(mBaseVec.x() * (length / mBaseValue));
                scaleData.setScaleY(mBaseVec.y() * (length / mBaseValue));
                assignScale(scaleData);
                mKeyOwner.scale = scaleData;
            } else if (mFocus.first == srt::FocusType_ScaleX) {
                auto scaleData = mKeyOwner.scale;
                const QVector2D vec = aCursor.worldPos() - keyWorldPos;
                const float length = QVector2D::dotProduct(vec, focusVector);
                scaleData.setScaleX(mBaseVec.x() * (length / mBaseValue));
                assignScale(scaleData);
                mKeyOwner.scale = scaleData;
            } else if (mFocus.first == srt::FocusType_ScaleY) {
                auto scaleData = mKeyOwner.scale;
                const QVector2D vec = aCursor.worldPos() - keyWorldPos;
                const float length = QVector2D::dotProduct(vec, focusVector);
                scaleData.setScaleY(mBaseVec.y() * (length / mBaseValue));
                assignScale(scaleData);
                mKeyOwner.scale = scaleData;
            }

            if (mFocus.first != srt::FocusType_TERM) {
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
        mSymbol.draw(aInfo, aPainter, mFocus.first, grayOut);
    }

    void MoveMode::clearState() {
        mDragging = false;
        mMoveRef = nullptr;
        mRotateRef = nullptr;
        mScaleRef = nullptr;
        mPivotRef = nullptr;
        mFocus.first = FocusType_TERM;
        mSuspend.destruct();
    }

    void MoveMode::setAssignNotifier(
        cmnd::ScopedMacro& aMacro, TimeKeyType aKeyType, bool aPushKey, bool aBaseValue
    ) {
        auto notifyType = aPushKey ? TimeLineEvent::Type_PushKey : TimeLineEvent::Type_ChangeKeyValue;
        const int frame = mProject.animator().currentFrame().get();

        auto notifier = new TimeLineUtil::Notifier(mProject);
        notifier->event().setType(notifyType);
        if (aBaseValue) {
            notifier->event().pushBaseValueTarget(mTarget, aKeyType);
        } else {
            for (int component = 0; component < core::propertyChannelCount(aKeyType); ++component) {
                notifier->event().pushTarget(
                    mTarget, TimeKeyPos(*mTarget.timeLine(), aKeyType, frame, component)
                );
            }
        }
        aMacro.grabListener(notifier);
    }

    void MoveMode::notifyAssignModification(TimeKeyType aKeyType, bool aBaseValue) {
        const int frame = mProject.animator().currentFrame().get();

        // singleshot notify
        TimeLineEvent event;
        event.setType(TimeLineEvent::Type_ChangeKeyValue);
        if (aBaseValue) {
            event.pushBaseValueTarget(mTarget, aKeyType);
        } else {
            for (int component = 0; component < core::propertyChannelCount(aKeyType); ++component) {
                event.pushTarget(mTarget, TimeKeyPos(*mTarget.timeLine(), aKeyType, frame, component));
            }
        }
        mProject.onTimeLineModified(event, false);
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
        const int editFrame = mKeyOwner.moveTarget == KeyTarget::BaseValue
            ? TimeLine::kBaseValueIndex : frame;

        if (mPivotRef && stack.isModifiable(mPivotRef)) {
            mPivotRef->modifyValue(centroidMove, positionMove);
            notifyAssignModification(TimeKeyType_Move,
                                     mKeyOwner.moveTarget == KeyTarget::BaseValue);
        } else {
            cmnd::ScopedMacro macro(stack, CmndName::tr("update transform pivot"));
            setAssignNotifier(macro, TimeKeyType_Move,
                              mKeyOwner.moveTarget == KeyTarget::NewKey,
                              mKeyOwner.moveTarget == KeyTarget::BaseValue);
            const bool createsKeys = mKeyOwner.moveTarget == KeyTarget::NewKey;
            core::ChannelKey* ownedKeys[4] = {};
            if (createsKeys) {
                mKeyOwner.pushOwningMoveKey(stack, timeLine, frame, ownedKeys);
            }
            mPivotRef = new CentroidMover(timeLine, centroidMove, positionMove,
                                          editFrame, mSRTParam.adjustPosition,
                                          createsKeys ? ownedKeys : nullptr);
            stack.push(mPivotRef);
        }

        mKeyOwner.move.setCentroid(newCentroid);
        mKeyOwner.move.setPos(newPosition);
        mKeyOwner.updatePosture(timeLine.current());
    }

    void MoveMode::assignMove(MoveKey::Data& aNewData) {
        const int frame = mProject.animator().currentFrame().get();
        TimeLine& timeLine = *mTarget.timeLine();
        cmnd::Stack& stack = mProject.commandStack();

        AssignMoveTrackCommand::Channels channels;
        for (int c = 0; c < 4; ++c) {
            channels.track[c] = mKeyOwner.moveTracks[c];
            if (!channels.track[c]) {
                return;
            }
        }
        const QVector2D pos = aNewData.pos();
        const QVector2D centroid = aNewData.centroid();

        const bool appendKeys =
            (mSRTParam.necessarilyRotate && mKeyOwner.rotateTarget == KeyTarget::NewKey)
            || (mSRTParam.necessarilyScale && mKeyOwner.scaleTarget == KeyTarget::NewKey);

        if (mKeyOwner.moveTarget == KeyTarget::BaseValue) {
            if (mMoveRef && stack.isModifiable(mMoveRef)) {
                mMoveRef->modifyValue(pos, centroid);
                notifyAssignModification(TimeKeyType_Move, true);
            } else {
                cmnd::ScopedMacro macro(stack, CmndName::tr("update a move key"));
                setAssignNotifier(macro, TimeKeyType_Move, false, true);
                // A checked Rotate/Scale box still creates that key on the same
                // gesture, exactly as the legacy move write did.
                if (mSRTParam.necessarilyRotate) {
                    mKeyOwner.pushOwningRotateKey(stack, timeLine, frame);
                }
                if (mSRTParam.necessarilyScale) {
                    mKeyOwner.pushOwningScaleKey(stack, timeLine, frame);
                }
                mMoveRef = new AssignMoveTrackCommand(channels, pos, centroid);
                stack.push(mMoveRef);
            }
            return;
        }

        for (int c = 0; c < 4; ++c) {
            channels.key[c] = timeLine.channelKey(TimeKeyType_Move, c, frame);
        }
        bool allKeys = true;
        for (int c = 0; c < 4; ++c) {
            allKeys = allKeys && channels.key[c];
        }
        if (!appendKeys && mMoveRef && stack.isModifiable(mMoveRef) && allKeys) {
            mMoveRef->modifyValue(pos, centroid);
            notifyAssignModification(TimeKeyType_Move, false);
            return;
        }

        cmnd::ScopedMacro macro(stack, CmndName::tr("update a move key"));
        setAssignNotifier(
            macro, TimeKeyType_Move,
            mKeyOwner.moveTarget == KeyTarget::NewKey || appendKeys, false
        );
        core::ChannelKey* ownedKeys[4] = {};
        mKeyOwner.pushOwningMoveKey(stack, timeLine, frame, ownedKeys);
        if (mSRTParam.necessarilyRotate) {
            mKeyOwner.pushOwningRotateKey(stack, timeLine, frame);
        }
        if (mSRTParam.necessarilyScale) {
            mKeyOwner.pushOwningScaleKey(stack, timeLine, frame);
        }

        for (int c = 0; c < 4; ++c) {
            channels.key[c] = ownedKeys[c] ? ownedKeys[c]
                                           : timeLine.channelKey(TimeKeyType_Move, c, frame);
        }
        mMoveRef = nullptr;
        allKeys = true;
        for (int c = 0; c < 4; ++c) {
            allKeys = allKeys && channels.key[c];
        }
        if (allKeys) {
            mMoveRef = new AssignMoveTrackCommand(channels, pos, centroid);
            stack.push(mMoveRef);
        }
    }

    void MoveMode::assignRotate(RotateKey::Data& aNewData) {
        const int frame = mProject.animator().currentFrame().get();
        TimeLine& timeLine = *mTarget.timeLine();
        cmnd::Stack& stack = mProject.commandStack();
        ChannelTrack* track = mKeyOwner.rotateTrack;
        if (!track) {
            return;
        }

        const bool appendKeys =
            (mSRTParam.necessarilyMove && mKeyOwner.moveTarget == KeyTarget::NewKey)
            || (mSRTParam.necessarilyScale && mKeyOwner.scaleTarget == KeyTarget::NewKey);

        if (mKeyOwner.rotateTarget == KeyTarget::BaseValue) {
            if (mRotateRef && stack.isModifiable(mRotateRef)) {
                mRotateRef->modifyValue(aNewData.rotate());
                notifyAssignModification(TimeKeyType_Rotate, true);
            } else {
                cmnd::ScopedMacro macro(stack, CmndName::tr("update a rotation key"));
                setAssignNotifier(macro, TimeKeyType_Rotate, false, true);
                mRotateRef = new AssignChannelCommand(*track, nullptr, aNewData.rotate());
                stack.push(mRotateRef);
            }
            return;
        }

        if (!appendKeys && mRotateRef && stack.isModifiable(mRotateRef)
            && timeLine.hasChannelKey(TimeKeyType_Rotate, 0, frame)) {
            mRotateRef->modifyValue(aNewData.rotate());
            notifyAssignModification(TimeKeyType_Rotate, false);
            return;
        }

        cmnd::ScopedMacro macro(stack, CmndName::tr("update a rotation key"));
        setAssignNotifier(
            macro, TimeKeyType_Rotate,
            mKeyOwner.rotateTarget == KeyTarget::NewKey || appendKeys, false
        );
        ChannelKey* ownedKey = mKeyOwner.pushOwningRotateKey(stack, timeLine, frame);
        if (mSRTParam.necessarilyMove) {
            mKeyOwner.pushOwningMoveKey(stack, timeLine, frame);
        }
        if (mSRTParam.necessarilyScale) {
            mKeyOwner.pushOwningScaleKey(stack, timeLine, frame);
        }

        mRotateRef = nullptr;
        ChannelKey* key = ownedKey ? ownedKey : timeLine.channelKey(TimeKeyType_Rotate, 0, frame);
        if (key) {
            mRotateRef = new AssignChannelCommand(*track, key, aNewData.rotate());
            stack.push(mRotateRef);
        }
    }

    void MoveMode::assignScale(ScaleKey::Data& aNewData) {
        const int frame = mProject.animator().currentFrame().get();
        TimeLine& timeLine = *mTarget.timeLine();
        cmnd::Stack& stack = mProject.commandStack();
        ChannelTrack* xTrack = mKeyOwner.scaleTracks[0];
        ChannelTrack* yTrack = mKeyOwner.scaleTracks[1];
        if (!xTrack || !yTrack) {
            return;
        }
        const QVector2D value = aNewData.scale();

        const bool appendKeys =
            (mSRTParam.necessarilyMove && mKeyOwner.moveTarget == KeyTarget::NewKey)
            || (mSRTParam.necessarilyRotate && mKeyOwner.rotateTarget == KeyTarget::NewKey);

        if (mKeyOwner.scaleTarget == KeyTarget::BaseValue) {
            if (mScaleRef && stack.isModifiable(mScaleRef)) {
                mScaleRef->modifyValue(value);
                notifyAssignModification(TimeKeyType_Scale, true);
            } else {
                cmnd::ScopedMacro macro(stack, CmndName::tr("update a scale key"));
                setAssignNotifier(macro, TimeKeyType_Scale, false, true);
                mScaleRef = new AssignScaleTrackCommand(*xTrack, nullptr, *yTrack, nullptr, value);
                stack.push(mScaleRef);
            }
            return;
        }

        ChannelKey* xKey = timeLine.channelKey(TimeKeyType_Scale, 0, frame);
        ChannelKey* yKey = timeLine.channelKey(TimeKeyType_Scale, 1, frame);
        if (!appendKeys && mScaleRef && stack.isModifiable(mScaleRef) && xKey && yKey) {
            mScaleRef->modifyValue(value);
            notifyAssignModification(TimeKeyType_Scale, false);
            return;
        }

        cmnd::ScopedMacro macro(stack, CmndName::tr("update a scale key"));
        setAssignNotifier(
            macro, TimeKeyType_Scale,
            mKeyOwner.scaleTarget == KeyTarget::NewKey || appendKeys, false
        );
        ChannelKey* ownedKeys[2] = {};
        mKeyOwner.pushOwningScaleKey(stack, timeLine, frame, ownedKeys);
        if (mSRTParam.necessarilyMove) {
            mKeyOwner.pushOwningMoveKey(stack, timeLine, frame);
        }
        if (mSRTParam.necessarilyRotate) {
            mKeyOwner.pushOwningRotateKey(stack, timeLine, frame);
        }

        xKey = ownedKeys[0] ? ownedKeys[0] : timeLine.channelKey(TimeKeyType_Scale, 0, frame);
        yKey = ownedKeys[1] ? ownedKeys[1] : timeLine.channelKey(TimeKeyType_Scale, 1, frame);
        mScaleRef = nullptr;
        if (xKey && yKey) {
            mScaleRef = new AssignScaleTrackCommand(*xTrack, xKey, *yTrack, yKey, value);
            stack.push(mScaleRef);
        }
    }

} // namespace ctrl::srt
