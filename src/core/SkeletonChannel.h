#ifndef CORE_SKELETONCHANNEL_H
#define CORE_SKELETONCHANNEL_H

namespace core {

// Semantic per-bone channel identities. Kept separate from Skeleton so widget-free
// UI models can address a channel without pulling in the whole document/rig type.
enum SkeletonChannel {
    SkeletonChannel_Rotate = 0,
    SkeletonChannel_TranslateX,
    SkeletonChannel_TranslateY,
    SkeletonChannel_ScaleX,
    SkeletonChannel_ScaleY,
    SkeletonChannel_IkWeight,
    SkeletonChannel_TERM
};

} // namespace core

#endif // CORE_SKELETONCHANNEL_H
