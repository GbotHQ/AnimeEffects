#ifndef CTRL_PROP_PROPERTYTYPES_H
#define CTRL_PROP_PROPERTYTYPES_H

#include <QString>
#include <QVector>

#include "core/TimeKeyType.h"

namespace core {
class ObjectNode;
class TimeLine;
}

namespace ctrl {
namespace prop {

// The Inspector's property families. The list is the coverage contract: every
// Inspector row and every filter lane resolves to one of these, and the
// coverage guard tests that a handler exists for each.
enum class PropertyId {
    Move,
    Rotate,
    Scale,
    Shear,
    Depth,
    Opacity,
    ImageOffset,
    ImagePayload,
    Hsv,
    Blur,
    Wave,
    Outline,
    Pose,
    Ffd,
    Mask,
    FilterStack,
    Blend,
    Clipped,
};

// The discrete step-held fields the Inspector writes. A state field is not a
// graph channel: it lives on the property's StateTrack and is placed by the
// same rule for every family (key at the playhead when the track carries state
// keys, otherwise the base state).
enum class StateFieldId {
    MoveSmooth,
    HsvAbsolute,
    BlurDirectional,
    WaveSpeed,
    WaveCrest,
    WaveDualAngle,
    WaveDualScale,
    WaveRipple,
    WaveTimeOffset,
};

struct PropertyTarget {
    core::ObjectNode* node = nullptr;
    core::TimeLine* line = nullptr;
};

// What a row's target loop found: how many selected targets support the row
// and how many are ignored because the node lacks the capability.
struct PropertyScope {
    int support = 0;
    int ignored = 0;
};

struct KeyStateCounts {
    int staticCount = 0;
    int animatedCount = 0;
    int keyedCount = 0;
    int supported = 0;

    bool uniform() const {
        int kinds = 0;
        if (staticCount > 0) ++kinds;
        if (animatedCount > 0) ++kinds;
        if (keyedCount > 0) ++kinds;
        return kinds <= 1;
    }
};

} // namespace prop
} // namespace ctrl

#endif // CTRL_PROP_PROPERTYTYPES_H
