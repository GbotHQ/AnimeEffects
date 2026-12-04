#include "ctrl/srt/srt_CentroidMover.h"

using namespace core;

namespace ctrl {
namespace srt {

    CentroidMover::CentroidMover(
        TimeLine& aLine,
        const QVector2D& aCentroidMove,
        const QVector2D& aPositionMove,
        int aFrame,
        bool aAdjustPos,
        ChannelKey** aKeys
    ):
        mTracks(),
        mKeys(),
        mCentroidMove(aCentroidMove),
        mPositionMove(aPositionMove),
        mPrevPosition(),
        mPrevCentroid(),
        mFrame(aFrame),
        mAdjustPos(aAdjustPos),
        mDone() {
        for (int c = 0; c < 4; ++c) {
            mTracks[c] = aLine.channelTrack(TimeKeyType_Move, c);
            if (aKeys) {
                mKeys[c] = aKeys[c];
            } else if (mFrame != TimeLine::kBaseValueIndex) {
                mKeys[c] = aLine.channelKey(TimeKeyType_Move, c, mFrame);
            }
        }
    }

    void CentroidMover::modifyValue(
        const QVector2D& aCentroidMove, const QVector2D& aPositionMove
    ) {
        mCentroidMove = aCentroidMove;
        mPositionMove = aPositionMove;

        // Every drag sample rewrites the same command. The write must happen here
        // too, or a centroid gesture only lands its first sample.
        if (mDone) {
            redo();
        }
    }

    void CentroidMover::exec() {
        const auto current = [this](int aComponent) {
            if (mKeys[aComponent]) {
                return mKeys[aComponent]->value();
            }
            return mTracks[aComponent] ? mTracks[aComponent]->baseValue() : 0.0f;
        };
        mPrevPosition = QVector2D(current(0), current(1));
        mPrevCentroid = QVector2D(current(2), current(3));
        redo();
    }

    void CentroidMover::undo() {
        write(mPrevPosition, mPrevCentroid);
        mDone = false;
    }

    void CentroidMover::redo() {
        const QVector2D pos = mAdjustPos ? mPrevPosition + mPositionMove : mPrevPosition;
        const QVector2D centroid = mPrevCentroid - mCentroidMove;
        write(pos, centroid);
        mDone = true;
    }

    void CentroidMover::write(const QVector2D& aPosition, const QVector2D& aCentroid) {
        const float values[4] = { aPosition.x(), aPosition.y(), aCentroid.x(), aCentroid.y() };
        for (int c = 0; c < 4; ++c) {
            if (!mTracks[c]) {
                continue;
            }
            if (mKeys[c]) {
                mKeys[c]->setValue(mTracks[c]->clamp(mTracks[c]->quantize(values[c])));
            } else {
                mTracks[c]->setBaseValue(values[c]);
            }
        }
    }

} // namespace srt
} // namespace ctrl
