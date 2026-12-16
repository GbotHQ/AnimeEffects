#ifndef CTRL_SRT_KEYOWNER_H
#define CTRL_SRT_KEYOWNER_H

#include "cmnd/Stack.h"
#include "core/TimeLine.h"
#include "core/MoveKey.h"
#include "core/RotateKey.h"
#include "core/ScaleKey.h"
namespace core {
class TimeKeyExpans;
}

namespace ctrl {
namespace srt {

    // What one SRT property writes when the gesture changes it. Move, Rotate and
    // Scale live in channel tracks now; they differ only in whether the playhead
    // already has a key, whether the gesture must create one, or whether the
    // unkeyed base value is the target.
    enum class KeyTarget {
        ExistingKey,
        NewKey,
        BaseValue
    };

    struct KeyOwner {
        // The gesture's live preview, seeded when the tool is targeted and
        // advanced by the modes. It is not a TimeKey: no frame, no lane, no
        // ownership. The document is written through the tracks.
        core::MoveKey::Data move;
        core::RotateKey::Data rotate;
        core::ScaleKey::Data scale;
        // Dimensionless k in A = R(theta) * S(sx, sy) * Sh(k). Previewed and
        // used by the local SRT/CSRT matrices so authored shear reaches the
        // gizmo and the pivot math exactly as the renderer sees it.
        float shear = 0.0f;

        // Move has two independent channel pairs: graphable position X/Y and
        // hidden centroid X/Y. A pure translation can key position without
        // centroid, so their targets must not be one all-or-nothing flag.
        KeyTarget moveTarget = KeyTarget::BaseValue;
        KeyTarget centroidTarget = KeyTarget::BaseValue;
        KeyTarget rotateTarget = KeyTarget::BaseValue;
        KeyTarget scaleTarget = KeyTarget::BaseValue;
        KeyTarget shearTarget = KeyTarget::BaseValue;

        core::ChannelTrack* moveTracks[4] = {};
        core::ChannelTrack* rotateTrack = nullptr;
        core::ChannelTrack* scaleTracks[2] = {};
        core::ChannelTrack* shearTrack = nullptr;

        explicit operator bool() const {
            return moveTracks[0] && moveTracks[1] && moveTracks[2] && moveTracks[3]
                && rotateTrack && scaleTracks[0] && scaleTracks[1] && shearTrack;
        }

        // Create the keys a NewKey target asked for. The preview's current value
        // is the seed; after this the target is ExistingKey and every later
        // sample rewrites the key.
        void pushOwningMoveKey(
            cmnd::Stack& aStack, core::TimeLine& aLine, int aFrame,
            core::ChannelKey** aKeys = nullptr,
            bool aPosition = true, bool aCentroid = true
        );
        core::ChannelKey* pushOwningRotateKey(cmnd::Stack& aStack, core::TimeLine& aLine, int aFrame);
        void pushOwningScaleKey(
            cmnd::Stack& aStack, core::TimeLine& aLine, int aFrame,
            core::ChannelKey** aKeys = nullptr
        );
        core::ChannelKey* pushOwningShearKey(cmnd::Stack& aStack, core::TimeLine& aLine, int aFrame);

        bool updatePosture(const core::TimeKeyExpans& aExpans);

        QMatrix4x4 localSRMatrix() const;
        QMatrix4x4 localSRTMatrix() const;
    QMatrix4x4 localCSRTMatrix() const;

        QMatrix4x4 parentMtx;
        QMatrix4x4 invParentMtx;
        QMatrix4x4 invParentSRMtx;
        bool isBound = false;
        bool hasInv = false;
    };

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_KEYOWNER_H
