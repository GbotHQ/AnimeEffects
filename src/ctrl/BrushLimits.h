#ifndef CTRL_BRUSHLIMITS_H
#define CTRL_BRUSHLIMITS_H

#include <algorithm>
#include <cmath>

namespace ctrl {

// THE BRUSH'S SIZE RANGE, in content (world) pixels of RADIUS - one number, so the panel's
// field, the keyboard's notches, the Alt drag's clamp and the dial's source cannot disagree
// about how large a brush may be.
//
// 1000 was the old shared number and it stopped making sense on the documents this app is
// used for: a 4K plate is 3840 px wide, so a 2000 px diameter is half of it and cannot block
// in a region in one or two strokes. 2500 is a 5000 px DIAMETER, which is Photoshop's own
// limit - the number photocraft records as paint::MAX_BRUSH_SIZE and the one Mica
// (core/brush_limits.h) and Sunder now offer. This tree stores the RADIUS
// (core::BrushParam::radius), so half of it: the diameter is the name the other two use.
//
// Tests/tool_view_model.cpp pins the field's value and the [ ] notch clamp against it.
inline constexpr double kBrushRadiusMin = 1.0;
inline constexpr double kBrushRadiusMax = 2500.0;

// The clamp every path that takes a radius goes through, so a NaN cannot poison the brush
// (it would make every falloff comparison false and draw nothing) and a write that is out of
// range lands on the field's own end.
inline double clampBrushRadius(double aRadius) {
    if (!std::isfinite(aRadius)) {
        return kBrushRadiusMin;
    }
    return std::clamp(aRadius, kBrushRadiusMin, kBrushRadiusMax);
}

} // namespace ctrl

#endif // CTRL_BRUSHLIMITS_H
