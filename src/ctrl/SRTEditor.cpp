#include "core/TimeKeyExpans.h"
#include "core/KeyingPolicy.h"
#include "core/MoveStateKey.h"
#include "core/PropertyTrack.h"
#include "ctrl/SRTEditor.h"
#include "ctrl/srt/srt_MoveMode.h"
#include "ctrl/srt/srt_CentroidMode.h"

using namespace core;

namespace ctrl {


//-----------------------------------------------------------------------------------
SRTEditor::SRTEditor(Project& aProject, UILogger& aUILogger):
    mProject(aProject), mLifeLink(), mUILogger(aUILogger), mParam(), mTarget(), mKeyOwner() {}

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
            && TimeLine::usesChannelTracks(TimeKeyType_Scale),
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

    // move: position X/Y plus the hidden centroid X/Y
    {
        const ChannelKey* keys[4] = {};
        bool atFrame = true;
        for (int c = 0; c < 4; ++c) {
            mKeyOwner.moveTracks[c] = aLine.channelTrack(TimeKeyType_Move, c);
            keys[c] = aLine.channelKey(TimeKeyType_Move, c, frame);
            atFrame = atFrame && keys[c];
        }

        if (atFrame) {
            mKeyOwner.moveTarget = srt::KeyTarget::ExistingKey;
        } else if (keying::createsKeyOnEdit(
                       aLine, TimeKeyType_Move, 0, 4, mParam.autoKey, mParam.necessarilyMove
                   )) {
            mKeyOwner.moveTarget = srt::KeyTarget::NewKey;
        } else {
            mKeyOwner.moveTarget = srt::KeyTarget::BaseValue;
        }

        QVector2D pos = current.srt().pos();
        QVector2D centroid = current.srt().centroid();
        if (atFrame) {
            pos = QVector2D(keys[0]->value(), keys[1]->value());
            centroid = QVector2D(keys[2]->value(), keys[3]->value());
        } else if (mKeyOwner.moveTarget == srt::KeyTarget::BaseValue
                   || !keying::hasKeysInChannels(aLine, TimeKeyType_Move, 0, 4)) {
            pos = QVector2D(
                aLine.channelBaseValue(TimeKeyType_Move, 0),
                aLine.channelBaseValue(TimeKeyType_Move, 1)
            );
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

    // check validity
    XC_ASSERT(mKeyOwner);

    // setup matrix
    if (!mKeyOwner.updatePosture(current)) {
        if (aMessage) {
            *aMessage = UILog::tr("An object with invalid posture was given.");
        }
        return false;
    }

    return true;
}

void SRTEditor::finalize() {
    mCurrent.reset();
}

void SRTEditor::createMode() {
    mCurrent.reset();

    if (!mTarget || !mKeyOwner)
        return;

    const int mode = mParam.mode;
    switch (mode) {
    case 0:
        mCurrent.reset(new srt::MoveMode(mProject, *mTarget, mKeyOwner));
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
    finalize();

    mTarget = nullptr;

    if (aTarget && aTarget->timeLine()) {
        mTarget = aTarget;
        QString message;
        if (initializeKey(*mTarget->timeLine(), &message)) {
            createMode();
        } else {
            mTarget = nullptr;
            if (!message.isEmpty()) {
                mUILogger.pushLog(UILog::tr("SRT Editor : ") + message, UILogType_Warn);
            }
        }
    }
    return mTarget && mKeyOwner;
}

void SRTEditor::updateParam(const SRTParam& aParam) {
    const SRTParam prev = mParam;
    mParam = aParam;

    // The three create-key toggles decide whether a missing frame key is an owned
    // key or the static default, so changing one while the tool is up must rebuild
    // the key state. A mode change already rebuilt it.
    if (prev.mode != mParam.mode
        || prev.autoKey != mParam.autoKey
        || prev.necessarilyMove != mParam.necessarilyMove
        || prev.necessarilyRotate != mParam.necessarilyRotate
        || prev.necessarilyScale != mParam.necessarilyScale) {
        resetCurrentTarget();
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

bool SRTEditor::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
    return mCurrent && mCurrent->updateCursor(aCamera, aCursor);
}

Qt::CursorShape SRTEditor::cursorShape() const {
    return mCurrent ? mCurrent->cursorShape() : Qt::ArrowCursor;
}

QCursor SRTEditor::cursor() const {
    return mCurrent ? mCurrent->cursor() : QCursor(Qt::ArrowCursor);
}

void SRTEditor::updateEvent(EventType) {
    // THE DRAG'S OWN KEY EVENT IS NOT NEWS. Every sample's command announces a
    // TimeKey change; the driver forwards it here. Resetting the target deletes
    // the mode that holds the press anchor, so the next sample finds no focus
    // and the gizmo snaps back - the reported "SRT and most gizmos rubber-band".
    // A drag in flight is exactly the state where the event came from us.
    if (mCurrent && mCurrent->isEditing()) return;
    resetCurrentTarget();
}

void SRTEditor::resetCurrentTarget() {
    finalize();

    if (mTarget) {
        initializeKey(*mTarget->timeLine());
        createMode();
    }
}

void SRTEditor::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
    if (mCurrent) {
        return mCurrent->renderQt(aInfo, aPainter);
    }
}

} // namespace ctrl
