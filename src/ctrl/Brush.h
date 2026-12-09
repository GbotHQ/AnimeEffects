#ifndef CTRL_BRUSH_H
#define CTRL_BRUSH_H

#include <QPointF>
#include <QVector2D>
#include <algorithm>
#include <cmath>
#include <functional>
#include <brush/dial.h>
#include "ctrl/BrushLimits.h"
#include "util/NonCopyable.h"

namespace ctrl {

// THE one brush model. Every painting context in the application shares it, so
// "size 40, hardness 60%" means the same thing whether it is painting a raster
// mask, warping FFD vertices, widening bone influence or erasing a pose - and a
// fix to the stroke (spacing, pressure ramps, the falloff) lands everywhere at
// once instead of in one tool and not the others.
//
// WHAT IS SHARED AND WHAT IS NOT. The stroke (where the stamps go), the falloff
// (what one stamp weighs at a distance) and the parameter names are shared. The
// EFFECT of a stamp is the target's: a raster target deposits alpha, the FFD
// target displaces vertices, an influence target adds weight. That is why the
// stamp carries an AMOUNT and a distance falloff and nothing else - a target that
// mixed those up would be the only thing that could disagree.
struct BrushParam {
    float radius = 100.0f;   // content (world) pixels
    float hardness = 0.5f;   // 0..1: the fraction of the radius at full strength
    float opacity = 1.0f;    // 0..1: the cap ONE stroke may reach (build-up is off)
    float flow = 1.0f;       // 0..1: what one stamp deposits
    bool pressureSize = false; // a tablet pen's pressure scales the radius
    bool pressureFlow = true;  // a tablet pen's pressure scales the amount
    float spacing = 0.125f;    // distance between stamps, as a fraction of the radius

    // the brush's erase mode: the same stamp, deposited the other way
    bool erase = false;

    // The step actually walked between stamps, in content pixels. Floored so a
    // hairline brush cannot ask for thousands of stamps per pixel of travel.
    float stampStep() const { return std::max(radius * spacing, 0.5f); }
};

// One stamp: the target applies brushFalloff() per element it covers and
// multiplies by `amount`; `erase` says which way to deposit it.
struct BrushStamp {
    QVector2D center;   // content (world) pixels
    QVector2D delta;    // travel since the previous stamp: what a WARPING target moves
                        // a point by, so a spaced stroke conserves its displacement
    float radius = 0.0f; // content pixels, pressure already applied
    float hardness = 0.0f;
    float amount = 0.0f; // flow * pressure, 0..1 (the falloff is NOT folded in)
    bool erase = false;
};

// The shared falloff, and the ONLY definition of what hardness means:
// Photoshop's model - a flat CORE of radius*hardness at full strength and a
// smoothstep band from there to the rim. hardness 1 leaves a hard edge (any
// antialiasing is the target's own filtering), hardness 0 a fully feathered disc.
// A distance at or past the rim weighs nothing.
inline float brushFalloff(float aDistance, float aRadius, float aHardness) {
    if (aRadius <= 0.0f || aDistance >= aRadius)
        return 0.0f;
    const float hardness = std::min(std::max(aHardness, 0.0f), 1.0f);
    const float core = aRadius * hardness;
    if (aDistance <= core)
        return 1.0f;
    // core < distance < radius, and core < radius here, so the divisor is positive
    const float t = (aRadius - aDistance) / (aRadius - core); // 1 at the core, 0 at the rim
    return t * t * (3.0f - 2.0f * t);
}

// Turns cursor samples into a spaced stream of stamps. Without this every tool
// stamped once per drag EVENT, so a fast stroke came out as dots - the defect the
// FFD brush has carried since it was written.
//
// begin() stamps once at the press point; move() walks the segment from the last
// stamp position in BrushParam::stampStep() steps, interpolating the pen pressure
// between the two samples so a pressure ramp is a ramp and not two steps; end()
// closes the stroke and emits nothing more.
class BrushStroke: private util::NonCopyable {
public:
    using Sink = std::function<void(const BrushStamp&)>;

    void begin(const BrushParam& aParam, const QVector2D& aPos, float aPressure, Sink aSink);
    void move(const QVector2D& aPos, float aPressure);
    void end();

    bool isActive() const { return mActive; }
    // how many stamps the current stroke has emitted (the gates read it)
    int stampCount() const { return mStampCount; }

private:
    // (`emit` is Qt's keyword macro, so the internal stamp emitter is named out)
    void stampAt(const QVector2D& aPos, float aPressure);

    BrushParam mParam;
    Sink mSink;
    QVector2D mLastPos;
    QVector2D mLastStampPos;
    float mLastPressure = 1.0f;
    // distance from mLastPos to the next stamp that is due
    float mNextStamp = 0.0f;
    bool mActive = false;
    int mStampCount = 0;
};

// THE SIZE/HARDNESS DRAG: brush-core's dial, this tree's unit. It lives here for the same
// reason the stroke does - every painting context shares one brush, so one gesture must mean one
// thing - and the widget only calls begin/move/end and forwards what the values are.
//
// THE LAW IS NOT HERE ANY MORE. The Alt+right size/hardness drag was copied into three
// applications and drifted twice; brush-core 0.2 owns it now. `brush/dial.h` carries the rules
// with their numbers, the reference they were reversed from (craft-libs
// `crates/ui-canvas/src/canvas_controls/brush/resize.rs` and photocraft
// `crates/ui-egui/src/tools/brush_resize.rs`), the per-movement axis with its dead band, the
// travel clamps, the unit rule and the additive model - and the library's own `tests/tst_dial.cpp`
// pins every case. Do not restate them here: if the law changes it changes in the library, and
// Mica, Sunder and this application follow. What is AnimeEffects', and all this struct keeps, is
// the MAPPING:
//
//   * THE UNIT. This tree stores the brush's RADIUS in CONTENT (world) pixels
//     (core::BrushParam::radius), so the dial is opened with `Units::document(zoom)` at the press
//     and its DIAMETER is twice the radius: `DialValues{2.0 * startRadius, hardness}` in,
//     `diameterPixels / 2` out. A radius is a length, so the screen travel is divided by the
//     view's zoom - one screen pixel buys the same apparent change at every zoom - while a
//     hardness is not a length and never sees it. The radius/diameter naming is the whole of the
//     difference; there is no second rate.
//   * THE RANGE is this tree's own (ctrl/BrushLimits.h), handed to the dial as its DIAMETER
//     limits (`2 * kBrushRadiusMin .. 2 * kBrushRadiusMax`, or the field's range when the panel
//     offers another), so travel past the field's end is discarded where it is applied and the
//     gesture stops where the panel stops. Both ends DEFAULT to the field's limits, so a caller
//     with no field to read - a test, or a press before the panel is up - clamps where the field
//     would.
//   * THE CENTRE IS THE PRESS POINT FOR THE WHOLE GESTURE. A resize is a DIAL, not a follower:
//     the preview disc (ctrl::paintBrushTip) and the tool's own hard-core ring stay at origin()
//     where the gesture began - the disc grows in place - while only the numeric readout travels
//     with the pointer (cursor()). All three trees pin it: Sunder's
//     `CanvasWindow::updateBrushResize` says "Mica parity: the preview stays centred on the point
//     where the gesture started for the whole gesture". A ring that chased the hand turned the
//     disc into a second cursor and hid the point the size applies at.
//   * A RELEASE COMMITS, ESCAPE PUTS THE PRESS'S VALUES BACK. The gesture writes the brush as it
//     runs (the panel, the preview and the readout must follow), so a cancel is a RESTORE of
//     startRadius()/startHardness() - which the dial keeps - applied by the host; end() is the
//     release that commits the value the drag reached.
//
// THE AXIS IS THIS MOVEMENT'S, not the gesture's: a repeated sample, a movement inside the dead
// band and a movement whose travel the clamp discarded all report None, so move()'s answer and
// latched() say what the sample just did rather than where the gesture has been. Two details
// come from the dial rather than from the copy this replaces: a movement whose travel the clamp
// discarded reports that it changed NOTHING (the copy reported a change it had not made), and a
// press value that is not a number becomes the range floor instead of carrying a NaN into the
// brush.
struct BrushDrag {
    enum class Axis { None, Size, Hardness };

    // did the LAST sample move a value? Not a latch: a dead-band movement, a repeated sample and
    // a movement the clamp discarded all clear it, which is what makes an un-slid Alt+right press
    // a click (the Alt+left eyedropper defers its sample to the release for the same reason).
    bool latched() const { return mAxis != Axis::None; }
    // THE DIAL'S CENTRE: the press point, for the whole gesture. The preview disc and the tool's
    // hard-core ring are drawn here whatever the pointer does (see the block comment above).
    QPointF origin() const { return toPointF(mDial.pressPoint()); }

    // aZoom is the view's scale (screen px per content px), which the dial needs because the
    // unit is a property of the GESTURE, not of a movement; aRadiusMin/aRadiusMax are the range
    // the brush's own field offers (see above). The START values are what a cancel restores.
    void begin(
        const QPointF& aPos, double aZoom, double aStartRadius, double aStartHardness,
        double aRadiusMin = kBrushRadiusMin, double aRadiusMax = kBrushRadiusMax
    ) {
        mAxis = Axis::None;
        // The dial's limits are this tree's range in the dial's unit: a DIAMETER is what it
        // travels, a hardness is already the 0..1 fraction both sides use.
        brush::DialLimits limits;
        limits.diameterMin = 2.0 * aRadiusMin;
        limits.diameterMax = 2.0 * aRadiusMax;
        limits.hardnessMin = 0.0;
        limits.hardnessMax = 1.0;
        mDial.pressed(
            brush::Vec2{aPos.x(), aPos.y()},
            brush::DialValues{2.0 * aStartRadius, aStartHardness},
            brush::Dial::Units::document(aZoom), limits
        );
    }

    // One pointer sample. True when this movement moved a value (a movement inside the dead band,
    // a repeated position and a movement the clamp discarded move neither). No slop: the first
    // movement is applied in full.
    bool move(const QPointF& aPos) {
        const brush::Dial::Step step = mDial.moved(brush::Vec2{aPos.x(), aPos.y()});
        // This movement's axis, not the previous one's (and not the dial's own, which keeps
        // reporting the axis a clamp made inert).
        mAxis = step.sizeChanged       ? Axis::Size
                : step.hardnessChanged ? Axis::Hardness
                                       : Axis::None;
        return step.changed();
    }

    // The release: the value the drag reached is committed and the gesture ends.
    void end() {
        mDial.released();
        mAxis = Axis::None;
    }

    bool isActive() const { return mDial.active(); }
    Axis axis() const { return mAxis; }
    // where the POINTER is now - NOT where the ring is drawn. It exists to place the numeric
    // readout beside the hand; the disc and the core ring stay on origin().
    QPointF cursor() const { return toPointF(mDial.pointer()); }

    // THE VALUES UNDER THE HAND, unrounded: the radius in content pixels (the dial's diameter
    // halved - the naming difference above, nothing more) and the hardness as 0..1.
    double radius() const { return mDial.values().diameterPixels / 2.0; }
    double hardness() const { return mDial.values().hardness; }
    // what ESCAPE puts back
    double startRadius() const { return mDial.startValues().diameterPixels / 2.0; }
    double startHardness() const { return mDial.startValues().hardness; }

private:
    static QPointF toPointF(brush::Vec2 aPoint) { return QPointF(aPoint.x, aPoint.y); }

    brush::Dial mDial;
    Axis mAxis = Axis::None;
};

} // namespace ctrl

#endif // CTRL_BRUSH_H
