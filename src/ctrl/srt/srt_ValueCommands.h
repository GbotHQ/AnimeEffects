#ifndef CTRL_SRT_VALUECOMMANDS_H
#define CTRL_SRT_VALUECOMMANDS_H

#include <QVector2D>
#include "cmnd/Stable.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"

namespace ctrl {
namespace srt {

// ONE TRACK-BACKED TRANSFORM CHANNEL'S VALUE, rewritten by every drag step.
// A null key means the channel is unkeyed at the playhead and the command owns
// the track's BASE VALUE; both shapes capture and restore the same way.
class AssignChannelCommand: public cmnd::Stable {
public:
    AssignChannelCommand(
        core::ChannelTrack& aTrack, core::ChannelKey* aKey, float aValue
    ):
        mTrack(aTrack), mKey(aKey), mPrev(), mNext(aValue), mDone(false) {}

    void modifyValue(float aValue) {
        mNext = aValue;
        if (mDone)
            redo();
    }

    void exec() override {
        mPrev = mKey ? mKey->value() : mTrack.baseValue();
        redo();
    }
    void undo() override {
        write(mPrev);
        mDone = false;
    }
    void redo() override {
        write(mNext);
        mDone = true;
    }

private:
    void write(float aValue) {
        const float value = mTrack.clamp(mTrack.quantize(aValue));
        if (mKey)
            mKey->setValue(value);
        else
            mTrack.setBaseValue(value);
    }

    core::ChannelTrack& mTrack;
    core::ChannelKey* mKey;
    float mPrev;
    float mNext;
    bool mDone;
};

// A whole SCALE property's two channel writes, rewritten by every drag step.
// Null keys mean both channels write their base values.
class AssignScaleTrackCommand: public cmnd::Stable {
public:
    AssignScaleTrackCommand(
        core::ChannelTrack& aXTrack, core::ChannelKey* aXKey,
        core::ChannelTrack& aYTrack, core::ChannelKey* aYKey, const QVector2D& aValue
    ):
        mXTrack(aXTrack), mYTrack(aYTrack), mXKey(aXKey), mYKey(aYKey),
        mPrev(), mNext(aValue), mDone(false) {}

    void modifyValue(const QVector2D& aValue) {
        mNext = aValue;
        if (mDone)
            redo();
    }

    void exec() override {
        mPrev = current();
        redo();
    }
    void undo() override {
        write(mPrev);
        mDone = false;
    }
    void redo() override {
        write(mNext);
        mDone = true;
    }

private:
    QVector2D current() const {
        return QVector2D(
            mXKey ? mXKey->value() : mXTrack.baseValue(),
            mYKey ? mYKey->value() : mYTrack.baseValue()
        );
    }
    void write(const QVector2D& aValue) {
        if (mXKey) {
            mXKey->setValue(mXTrack.clamp(mXTrack.quantize(aValue.x())));
            mYKey->setValue(mYTrack.clamp(mYTrack.quantize(aValue.y())));
        } else {
            mXTrack.setBaseValue(aValue.x());
            mYTrack.setBaseValue(aValue.y());
        }
    }

    core::ChannelTrack& mXTrack;
    core::ChannelTrack& mYTrack;
    core::ChannelKey* mXKey;
    core::ChannelKey* mYKey;
    QVector2D mPrev;
    QVector2D mNext;
    bool mDone;
};

// A whole MOVE property: position X/Y and centroid X/Y, rewritten by every drag
// step. The state (spline mode) is untouched by a transform drag.
class AssignMoveTrackCommand: public cmnd::Stable {
public:
    struct Channels {
        core::ChannelTrack* track[4] = {};
        core::ChannelKey* key[4] = {};
    };

    AssignMoveTrackCommand(
        const Channels& aChannels, const QVector2D& aPos, const QVector2D& aCentroid
    ):
        mChannels(aChannels), mPrevPos(), mPrevCentroid(),
        mNextPos(aPos), mNextCentroid(aCentroid), mDone(false) {}

    void modifyValue(const QVector2D& aPos, const QVector2D& aCentroid) {
        mNextPos = aPos;
        mNextCentroid = aCentroid;
        if (mDone)
            redo();
    }

    void exec() override {
        mPrevPos = currentPos();
        mPrevCentroid = currentCentroid();
        redo();
    }
    void undo() override {
        write(mPrevPos, mPrevCentroid);
        mDone = false;
    }
    void redo() override {
        write(mNextPos, mNextCentroid);
        mDone = true;
    }

private:
    QVector2D currentPos() const {
        return QVector2D(
            mChannels.key[0] ? mChannels.key[0]->value() : mChannels.track[0]->baseValue(),
            mChannels.key[1] ? mChannels.key[1]->value() : mChannels.track[1]->baseValue()
        );
    }
    QVector2D currentCentroid() const {
        return QVector2D(
            mChannels.key[2] ? mChannels.key[2]->value() : mChannels.track[2]->baseValue(),
            mChannels.key[3] ? mChannels.key[3]->value() : mChannels.track[3]->baseValue()
        );
    }
    void write(const QVector2D& aPos, const QVector2D& aCentroid) {
        const float values[4] = { aPos.x(), aPos.y(), aCentroid.x(), aCentroid.y() };
        for (int c = 0; c < 4; ++c) {
            if (!mChannels.track[c]) {
                continue;
            }
            if (mChannels.key[c]) {
                mChannels.key[c]->setValue(
                    mChannels.track[c]->clamp(mChannels.track[c]->quantize(values[c]))
                );
            } else {
                mChannels.track[c]->setBaseValue(values[c]);
            }
        }
    }

    Channels mChannels;
    QVector2D mPrevPos;
    QVector2D mPrevCentroid;
    QVector2D mNextPos;
    QVector2D mNextCentroid;
    bool mDone;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_VALUECOMMANDS_H
