#ifndef CTRL_POSE_KEYOWNER_H
#define CTRL_POSE_KEYOWNER_H

#include "cmnd/Stack.h"
#include "core/TimeLine.h"
#include "core/PoseKey.h"

namespace ctrl {
namespace pose {

    struct KeyOwner {
        KeyOwner(): key(), ownsKey(), parent(), skeleton() {}

        explicit operator bool() const { return key; }
        bool owns() const { return ownsKey; }
        void pushOwnsKey(cmnd::Stack& aStack, core::TimeLine& aLine, int aFrame);
        void deleteOwnsKey();

        core::PoseKey* key;
        bool ownsKey;
        core::TimeKey* parent;
        // The rest rig this pose edits, when the timeline has one. The PoseKey is
        // then a scratch snapshot for focus/render; the document write goes to
        // the skeleton's per-bone channel tracks.
        core::Skeleton* skeleton;
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_KEYOWNER_H
