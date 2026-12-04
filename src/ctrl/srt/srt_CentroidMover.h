#ifndef CTRL_SRT_CENTROIDMOVER_H
#define CTRL_SRT_CENTROIDMOVER_H

#include <QVector2D>
#include "cmnd/Stable.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/TimeLine.h"

namespace ctrl {
namespace srt {

    // One centroid drag's whole value write: position X/Y and centroid X/Y of a
    // track-backed Move property. A null key means that channel writes its base
    // value. The command is rewritten in place on every drag sample, so the
    // gesture stays one undo entry, and each rewrite is absolute from the values
    // captured at exec.
    class CentroidMover: public cmnd::Stable {
    public:
        CentroidMover(
            core::TimeLine& aLine,
            const QVector2D& aCentroidMove,
            const QVector2D& aPositionMove,
            int aFrame,
            bool aAdjustPos,
            core::ChannelKey** aKeys = nullptr
        );

        void modifyValue(const QVector2D& aCentroidMove, const QVector2D& aPositionMove);

        void exec() override;
        void undo() override;
        void redo() override;

    private:
        void write(const QVector2D& aPosition, const QVector2D& aCentroid);

        core::ChannelTrack* mTracks[4] = {};
        core::ChannelKey* mKeys[4] = {};
        QVector2D mCentroidMove;
        QVector2D mPositionMove;
        QVector2D mPrevPosition;
        QVector2D mPrevCentroid;
        int mFrame;
        bool mAdjustPos;
        bool mDone;
    };

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_CENTROIDMOVER_H
