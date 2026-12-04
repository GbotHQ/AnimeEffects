#ifndef CTRL_BONE_KEYOWNER_H
#define CTRL_BONE_KEYOWNER_H

#include "cmnd/Stack.h"
#include "core/TimeLine.h"
#include "core/BoneKey.h"

namespace core {
class Skeleton;
}

namespace ctrl {
namespace bone {

    struct KeyOwner {
        KeyOwner(): key(), ownsKey(), skeleton() {}

        explicit operator bool() const { return key; }
        bool owns() const { return ownsKey; }
        void pushOwnsKey(cmnd::Stack& aStack, core::TimeLine& aLine, int aFrame);
        void deleteOwnsKey();

        core::BoneKey* key;
        bool ownsKey;
        // The rest rig whose restKey() `key` names, when the timeline has one.
        // Weight actions use its own influence walk and its bind frame.
        core::Skeleton* skeleton;
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_KEYOWNER_H
