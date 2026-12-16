#include "core/TimeKeyExpans.h"
#include "core/KeyingPolicy.h"
#include "core/MoveStateKey.h"
#include "core/PropertyTrack.h"
#include "ctrl/SRTEditor.h"
#include "ctrl/srt/srt_MoveMode.h"
#include "ctrl/srt/srt_CentroidMode.h"
#include "ctrl/srt/srt_GroupTransformMode.h"
#include "ctrl/srt/srt_MovePosition.h"
#include "ctrl/srt/srt_TargetRoots.h"

using namespace core;

namespace ctrl {


//-----------------------------------------------------------------------------------
SRTEditor::SRTEditor(Project& aProject, UILogger& aUILogger):
    mProject(aProject), mLifeLink(), mUILogger(aUILogger), mParam(), mTarget(), mRoots(),
    mIsGroup(false), mResetPending(false), mKeyOwner(), mCurrent() {}

SRTEditor::~SRTEditor() { finalize(); }

bool SRTEditor::initializeKey(TimeLine& aLine, QString* aMessage) {
    TimeKeyExpans& current = aLine.current();
    const int frame = mProject.animator().currentFrame().get();

    // THE THREE SRT PROPERTIES ARE CHANNEL TRACKS. The tool used to carry a
    // second storage path for the legacy typed-key maps; every file is migrated
    // on load and the maps are empty for these types, so that path was
    // unreachable. Pin the assumption here: a storage model change must be a
    // compile error, not a silently inert tool.
    static_assert(
        TimeLine::usesChannelTracks(TimeKeyType_Move)
            && TimeLine::usesChannelTracks(TimeKeyType_Rotate)
            && TimeLine::usesChannelTracks(TimeKeyType_Scale)
            && TimeLine::usesChannelTracks(TimeKeyType_Shear),
        "the SRT editor writes channel tracks"
    );

    mKeyOwner.isBound = aLine.current().bone().isUnderOfBinding()
        || aLine.working().bone().isUnderOfBinding();
    if (mKeyOwner.isBound) {
        if (aMessage) {
            *aMessage = UILog::tr("The transformed object has one or more bones bound to it, SRT keys may not work as expected.");
            mUILogger.pushLog(UILog::tr("SRT Editor : ") + *aMessage, UILogType_Warn);
        }
    }

    // move: position X/Y plus the hidden centroid X/Y. The two pairs are
    // separate key-target decisions: a pure translation may key position while
    // centroid remains static, and pivot/centroid gestures must not treat an
    // existing X/Y key as "all four already exist".
    {
        const ChannelKey* keys[4] = {};
        for (int c = 0; c < 4; ++c) {
            mKeyOwner.moveTracks[c] = aLine.channelTrack(TimeKeyType_Move, c);
            keys[c] = aLine.channelKey(TimeKeyType_Move, c, frame);
        }
        const bool posAtFrame = keys[0] && keys[1];
        const bool centroidAtFrame = keys[2] && keys[3];

        if (posAtFrame) {
            mKeyOwner.moveTarget = srt::KeyTarget::ExistingKey;
        } else if (keying::createsKeyOnEdit(
                       aLine, TimeKeyType_Move, 0, 2, mParam.autoKey, mParam.necessarilyMove
                   )) {
            mKeyOwner.moveTarget = srt::KeyTarget::NewKey;
        } else {
            mKeyOwner.moveTarget = srt::KeyTarget::BaseValue;
        }

        if (centroidAtFrame) {
            mKeyOwner.centroidTarget = srt::KeyTarget::ExistingKey;
        } else if (keying::createsKeyOnEdit(
                       aLine, TimeKeyType_Move, 2, 2, mParam.autoKey, mParam.necessarilyMove
                   )) {
            mKeyOwner.centroidTarget = srt::KeyTarget::NewKey;
        } else {
            mKeyOwner.centroidTarget = srt::KeyTarget::BaseValue;
        }

        QVector2D pos = current.srt().pos();
        QVector2D centroid = current.srt().centroid();
        if (posAtFrame) {
            pos = QVector2D(keys[0]->value(), keys[1]->value());
        } else if (mKeyOwner.moveTarget == srt::KeyTarget::BaseValue
                   || !keying::hasKeysInChannels(aLine, TimeKeyType_Move, 0, 2)) {
            pos = QVector2D(
                aLine.channelBaseValue(TimeKeyType_Move, 0),
                aLine.channelBaseValue(TimeKeyType_Move, 1)
            );
        }
        if (centroidAtFrame) {
            centroid = QVector2D(keys[2]->value(), keys[3]->value());
        } else if (mKeyOwner.centroidTarget == srt::KeyTarget::BaseValue
                   || !keying::hasKeysInChannels(aLine, TimeKeyType_Move, 2, 2)) {
            centroid = QVector2D(
                aLine.channelBaseValue(TimeKeyType_Move, 2),
                aLine.channelBaseValue(TimeKeyType_Move, 3)
            );
        }
        mKeyOwner.move.setPos(pos);
        mKeyOwner.move.setCentroid(centroid);

        if (const PropertyTrack* prop = aLine.property(TimeKeyType_Move)) {
            if (const auto* state = static_cast<const MoveStateKey*>(
                    prop->state().sampleState(frame)
                )) {
                mKeyOwner.move.setSpline(state->spline());
            }
        }
    }

    // rotate
    {
        mKeyOwner.rotateTrack = aLine.channelTrack(TimeKeyType_Rotate, 0);
        const ChannelKey* key = aLine.channelKey(TimeKeyType_Rotate, 0, frame);

        if (key) {
            mKeyOwner.rotateTarget = srt::KeyTarget::ExistingKey;
        } else if (keying::createsKeyOnEdit(
                       aLine, TimeKeyType_Rotate, 0, 1, mParam.autoKey, mParam.necessarilyRotate
                   )) {
            mKeyOwner.rotateTarget = srt::KeyTarget::NewKey;
        } else {
            mKeyOwner.rotateTarget = srt::KeyTarget::BaseValue;
        }

        float value = current.srt().rotate();
        if (key) {
            value = key->value();
        } else if ((mKeyOwner.rotateTarget == srt::KeyTarget::BaseValue
                    || !keying::hasKeysInChannels(aLine, TimeKeyType_Rotate, 0, 1))
                   && mKeyOwner.rotateTrack) {
            value = mKeyOwner.rotateTrack->baseValue();
        }
        mKeyOwner.rotate.setRotate(value);
    }

    // scale
    {
        mKeyOwner.scaleTracks[0] = aLine.channelTrack(TimeKeyType_Scale, 0);
        mKeyOwner.scaleTracks[1] = aLine.channelTrack(TimeKeyType_Scale, 1);
        const ChannelKey* x = aLine.channelKey(TimeKeyType_Scale, 0, frame);
        const ChannelKey* y = aLine.channelKey(TimeKeyType_Scale, 1, frame);
        const bool atFrame = x && y;

        if (atFrame) {
            mKeyOwner.scaleTarget = srt::KeyTarget::ExistingKey;
        } else if (keying::createsKeyOnEdit(
                       aLine, TimeKeyType_Scale, 0, 2, mParam.autoKey, mParam.necessarilyScale
                   )) {
            mKeyOwner.scaleTarget = srt::KeyTarget::NewKey;
        } else {
            mKeyOwner.scaleTarget = srt::KeyTarget::BaseValue;
        }

        QVector2D value = current.srt().scale();
        if (atFrame) {
            value = QVector2D(x->value(), y->value());
        } else if (mKeyOwner.scaleTarget == srt::KeyTarget::BaseValue
                   || !keying::hasKeysInChannels(aLine, TimeKeyType_Scale, 0, 2)) {
            value = QVector2D(
                aLine.channelBaseValue(TimeKeyType_Scale, 0),
                aLine.channelBaseValue(TimeKeyType_Scale, 1)
            );
        }
        mKeyOwner.scale.setScale(value);
    }

    // shear: one scalar channel, read for preview/matrices. It has no SRT
    // gesture handle in this stage (the Inspector edits it), but the KeyOwner
    // carries the authored value and its key target so the gizmo/pivot math
    // sees the full local affine.
    {
        mKeyOwner.shearTrack = aLine.channelTrack(TimeKeyType_Shear, 0);
        const ChannelKey* key = aLine.channelKey(TimeKeyType_Shear, 0, frame);
        if (key) {
            mKeyOwner.shearTarget = srt::KeyTarget::ExistingKey;
        } else if (mKeyOwner.shearTrack
                   && keying::createsKeyOnEdit(
                       aLine, TimeKeyType_Shear, 0, 1, mParam.autoKey, false
                   )) {
            mKeyOwner.shearTarget = srt::KeyTarget::NewKey;
        } else {
            mKeyOwner.shearTarget = srt::KeyTarget::BaseValue;
        }
        float value = current.srt().shear();
        if (key) {
            value = key->value();
        } else if (mKeyOwner.shearTarget == srt::KeyTarget::BaseValue
                   || !keying::hasKeysInChannels(aLine, TimeKeyType_Shear, 0, 1)) {
            value = mKeyOwner.shearTrack ? mKeyOwner.shearTrack->baseValue() : 0.0f;
        }
        mKeyOwner.shear = value;
    }

    // check validity
    XC_ASSERT(mKeyOwner);

    // setup matrix
    if (!mKeyOwner.updatePosture(current)) {
        // A failed initialization must not leave a stale KeyOwner behind for
        // createMode() to wrap around a mode that cannot transform anything.
        mKeyOwner = srt::KeyOwner();
        if (aMessage) {
            *aMessage = UILog::tr("An object with invalid posture was given.");
        }
        return false;
    }

    return true;
}

void SRTEditor::finalize() {
    mCurrent.reset();
    mKeyOwner = srt::KeyOwner();
    mTarget = nullptr;
    mRoots.clear();
    mGroupSkipLogged.clear();
    mIsGroup = false;
    mResetPending = false;
    mHasGroupPivotOverride = false;
    mGroupPivotWorld = QVector2D();
}

void SRTEditor::createMode() {
    mCurrent.reset();

    if (mIsGroup) {
        // Multiple roots use the exact group Transform mode on the affine
        // foundation. Move Centroid is refused instead of pretending a per-node
        // centroid edit is a group operation.
        if (mParam.mode != 0) {
            return;
        }
        int skipped = 0;
        int boundCount = 0;
        int singularCount = 0;
        QVector<int> skipState;
        for (core::ObjectNode* root : mRoots) {
            bool bound = false;
            bool singular = false;
            const bool skip = !root || !root->timeLine()
                || srt::movePositionRootIsSkipped(*root->timeLine(), true, &bound, &singular);
            skipState.push_back(skip ? (1 + (bound ? 1 : 0) + (singular ? 2 : 0)) : 0);
            if (skip) {
                ++skipped;
                if (bound) {
                    ++boundCount;
                }
                if (singular) {
                    ++singularCount;
                }
            }
        }
        if (skipped > 0 && skipState != mGroupSkipLogged) {
            // One warning per new target set / skip-state change, never per
            // frame reset or drag sample.
            mUILogger.pushLog(
                UILog::tr("SRT Editor : ") + UILog::tr(
                    "Skipped %1 of %2 selected layers (%3 bound to bones, %4 with an invalid transform)."
                ).arg(skipped).arg(mRoots.size()).arg(boundCount).arg(singularCount),
                UILogType_Warn
            );
        }
        mGroupSkipLogged = skipped > 0 ? skipState : QVector<int>();
        mCurrent.reset(new srt::GroupTransformMode(
            mProject, mRoots, mParam, mUILogger,
            mHasGroupPivotOverride, mGroupPivotWorld,
            [this](const QVector2D& aWorld) {
                mHasGroupPivotOverride = true;
                mGroupPivotWorld = aWorld;
            }
        ));
        if (mCurrent) {
            mCurrent->updateParam(mParam);
        }
        return;
    }

    if (!mTarget || !mKeyOwner)
        return;

    const int mode = mParam.mode;
    switch (mode) {
    case 0:
        mCurrent.reset(new srt::MoveMode(mProject, *mTarget, mKeyOwner, &mUILogger));
        break;
    case 1:
        mCurrent.reset(new srt::CentroidMode(mProject, *mTarget, mKeyOwner));
        break;
    default:
        break;
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

bool SRTEditor::setTarget(ObjectNode* aTarget) {
    return setSelection(aTarget, QVector<core::ObjectNode*>());
}

bool SRTEditor::setSelection(
    ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
) {
    const bool selectionEmpty = aSelection.isEmpty() && !aRepresent;
    const QVector<core::ObjectNode*> roots = srt::targetRoots(aRepresent, aSelection);

    if (roots.isEmpty()) {
        finalize();
        if (selectionEmpty) {
            // Clearing the selection is a normal "no target", not an error: it
            // paints no ban mark.
            return true;
        }
        mUILogger.pushLog(
            UILog::tr("SRT Editor : ") + UILog::tr("No transformable object is selected."),
            UILogType_Warn
        );
        return false;
    }

    // THE SAME SELECTION SAID TWICE IS NOT A NEW SCOPE. A Type_PushKey rebuilds
    // ObjectTreeModel's rows, MainWindow re-announces the unchanged selection,
    // and rebuilding here would delete the mode holding the active drag's press
    // snapshot. A tree restructure clears the target set first (EventType_Tree),
    // so its re-announcement does rebuild.
    if (mCurrent && roots == mRoots) {
        return true;
    }

    finalize();
    mRoots = roots;
    mIsGroup = roots.size() >= 2;

    if (mIsGroup) {
        if (mParam.mode != 0) {
            mUILogger.pushLog(
                UILog::tr("SRT Editor : ")
                    + UILog::tr("Move Centroid is not available for multiple layers."),
                UILogType_Warn
            );
            return false;
        }
        createMode();
        return mCurrent != nullptr;
    }

    mTarget = roots.first();
    QString message;
    if (!initializeKey(*mTarget->timeLine(), &message)) {
        // Failed initializeKey clears the state; nothing stale may survive.
        mTarget = nullptr;
        mRoots.clear();
        mKeyOwner = srt::KeyOwner();
        mCurrent.reset();
        mIsGroup = false;
        if (!message.isEmpty()) {
            mUILogger.pushLog(UILog::tr("SRT Editor : ") + message, UILogType_Warn);
        }
        return false;
    }
    createMode();
    return mCurrent && mKeyOwner;
}

void SRTEditor::updateParam(const SRTParam& aParam) {
    const SRTParam prev = mParam;
    mParam = aParam;

    const bool keyingChanged =
        prev.mode != mParam.mode
        || prev.autoKey != mParam.autoKey
        || prev.necessarilyMove != mParam.necessarilyMove
        || prev.necessarilyRotate != mParam.necessarilyRotate
        || prev.necessarilyScale != mParam.necessarilyScale
        || prev.adjustPosition != mParam.adjustPosition;

    // A param toggle during a drag must not delete the mode holding the press
    // snapshot, and the in-flight gesture must keep the param it started with.
    // Store the new param and rebuild once the gesture ends.
    const bool frozenDuringDrag = keyingChanged && mCurrent && mCurrent->isEditing();
    if (keyingChanged) {
        if (frozenDuringDrag) {
            mResetPending = true;
        } else {
            resetCurrentTarget();
        }
    }

    if (mCurrent && !frozenDuringDrag) {
        mCurrent->updateParam(mParam);
    }
}

bool SRTEditor::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
    if (!mCurrent) {
        return false;
    }
    bool mod = mCurrent->updateCursor(aCamera, aCursor);
    if (mCurrent && mCurrent->wantsReset()) {
        mResetPending = false;
        resetCurrentTarget();
        return true;
    }
    if (mResetPending && mCurrent && !mCurrent->isEditing()) {
        mResetPending = false;
        resetCurrentTarget();
        mod = true;
    }
    return mod;
}

Qt::CursorShape SRTEditor::cursorShape() const {
    return mCurrent ? mCurrent->cursorShape() : Qt::ArrowCursor;
}

QCursor SRTEditor::cursor() const {
    return mCurrent ? mCurrent->cursor() : QCursor(Qt::ArrowCursor);
}

void SRTEditor::updateEvent(EventType aType) {
    if (aType == EventType_Tree) {
        // A restructure may have deleted a selected node. Drop every raw root
        // before anything dereferences it; the tree's re-announcement rebuilds
        // the surviving selection.
        finalize();
        return;
    }
    // THE DRAG'S OWN KEY EVENT IS NOT NEWS. Every sample's command announces a
    // TimeKey change; the driver forwards it here. Resetting the target deletes
    // the mode that holds the press anchor, so the next sample finds no focus
    // and the gizmo snaps back - the reported "SRT and most gizmos rubber-band".
    // A drag in flight is exactly the state where the event came from us.
    if (mCurrent && mCurrent->isEditing()) return;
    resetCurrentTarget();
}

void SRTEditor::resetCurrentTarget() {
    const QVector<core::ObjectNode*> roots = mRoots;
    const bool group = mIsGroup;
    mCurrent.reset();
    mKeyOwner = srt::KeyOwner();
    mTarget = nullptr;

    if (roots.isEmpty()) {
        return;
    }
    if (group) {
        if (mParam.mode != 0) {
            return;
        }
        createMode();
        return;
    }
    mTarget = roots.first();
    QString message;
    if (!initializeKey(*mTarget->timeLine(), &message)) {
        mTarget = nullptr;
        mRoots.clear();
        mKeyOwner = srt::KeyOwner();
        mCurrent.reset();
        mIsGroup = false;
        if (!message.isEmpty()) {
            mUILogger.pushLog(UILog::tr("SRT Editor : ") + message, UILogType_Warn);
        }
        return;
    }
    createMode();
}

void SRTEditor::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
    if (mCurrent) {
        return mCurrent->renderQt(aInfo, aPainter);
    }
}

} // namespace ctrl
