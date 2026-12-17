#ifndef CORE_KEYINGPOLICY_H
#define CORE_KEYINGPOLICY_H

#include "core/Skeleton.h"
#include "core/TimeLine.h"

namespace core {
namespace keying {

inline bool hasKeysInChannels(
    const TimeLine& aTimeLine, TimeKeyType aType, int aFirstComponent, int aComponentCount
) {
    for (int component = aFirstComponent; component < aFirstComponent + aComponentCount;
         ++component) {
        if (aTimeLine.hasChannelKeys(aType, component)) {
            return true;
        }
    }
    return false;
}

inline bool hasKeysInChannels(
    const Skeleton& aSkeleton, int aBoneId, int aFirstComponent, int aComponentCount
) {
    const Skeleton::BoneChannels* channels = aSkeleton.channels(aBoneId);
    for (int component = aFirstComponent; component < aFirstComponent + aComponentCount;
         ++component) {
        const ChannelTrack* track = channels ? channels->track(component) : nullptr;
        if (track && !track->isEmpty()) {
            return true;
        }
    }
    return false;
}

// A value edit writes the playhead when the artist asked for auto-keying, when
// this gesture explicitly forces a key, or when the edited channel range is
// already animated. A completely static range keeps editing its base value.
inline bool createsKeyOnEdit(
    const TimeLine& aTimeLine, TimeKeyType aType, int aFirstComponent, int aComponentCount,
    bool aAutoKey, bool aForceKey = false
) {
    return aAutoKey || aForceKey
        || hasKeysInChannels(aTimeLine, aType, aFirstComponent, aComponentCount);
}

inline bool createsKeyOnEdit(
    const Skeleton& aSkeleton, int aBoneId, int aFirstComponent, int aComponentCount,
    bool aAutoKey, bool aForceKey = false
) {
    return aAutoKey || aForceKey
        || hasKeysInChannels(aSkeleton, aBoneId, aFirstComponent, aComponentCount);
}

} // namespace keying
} // namespace core

#endif // CORE_KEYINGPOLICY_H
