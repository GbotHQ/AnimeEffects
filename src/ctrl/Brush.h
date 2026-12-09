#ifndef CTRL_BRUSH_H
#define CTRL_BRUSH_H

#include <QPointF>
#include <QVector2D>
#include <algorithm>
#include <cmath>
#include <functional>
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

// THE SIZE/HARDNESS DRAG, decided in one place: the Alt drag over the viewport. It lives here for
// the same reason the stroke does - every painting context shares one brush, so one gesture must
// mean one thing - and the widget only calls begin/move/end and forwards what the values are.
//
// THE RULES ARE PHOTOCRAFT'S, from craft-libs
// `crates/ui-canvas/src/canvas_controls/brush/resize.rs` and photocraft
// `crates/ui-egui/src/tools/brush_resize.rs`, which is where the gesture is defined for the three
// applications. AnimeEffects follows them instead of keeping rules of its own:
//
//   * DIRECTION: right makes the diameter bigger, DOWN MAKES THE LEVEL HARDER (up = softer). That
//     is Photoshop's own reading of the gesture ("moving right makes the diameter bigger and down
//     makes the level harder") and it is the one this tree had inverted - the same hand hardened a
//     brush here and softened one in the other two.
//   * NO SLOP: the FIRST movement applies. A press that never moves changes nothing, because there
//     is no travel to apply - there is no dead zone to cross. (The 4px house slop that used to be
//     here lost the first 4px of every drag, which is not what the gesture does anywhere else.)
//   * RATES, MEASURED FROM THE PRESS: diameter = startDiameter + 2 * dx / zoom, and
//     level = startLevel + dy / 400 (0.25 percentage points per screen point). Both offsets are
//     measured from the PRESS POINT in SCREEN pixels, so a value is a function of how far the hand
//     is from the press and not of a chain of increments; the size term divides by the view's zoom
//     because one screen pixel is `zoom` content pixels, while the level term does not, because a
//     level is not a length. This tree stores the brush's RADIUS (core::BrushParam::radius), so the
//     same law reads `radius = startRadius + travel / zoom` - 2px of diameter being 1px of radius -
//     and the diameter is only the name the reference gives it.
//   * THE AXIS IS DECIDED PER MOVEMENT, WITH A DEAD BAND: `2|dy| <= |dx|` moves the diameter only,
//     `|dy| > 3|dx|` moves the hardness only, and anything between moves NEITHER. A diagonal hand
//     therefore changes nothing rather than both values, and because the band is a test on the
//     MOVEMENT, turning mid-gesture takes effect on that very sample. (The old rule picked a
//     dominant axis with no dead band, so a 45-degree wobble moved one value and no gesture could
//     ever be still.)
//   * TRAVEL PAST A CLAMP IS DISCARDED, AND THE UNROUNDED TRAVEL CARRIES INTO THE NEXT MOVEMENT:
//     each value has its own travel accumulator, in screen pixels, that stops at the value's own
//     limit - so overshooting does not accumulate (coming back has to unwind the overshoot first)
//     and nothing is rounded on the way through. The panel and the HUD round for DISPLAY; the value
//     under the hand stays a double until it reaches the brush.
//   * A RELEASE COMMITS, ESCAPE PUTS THE PRESS'S VALUES BACK. The gesture writes the brush as it
//     runs (the panel, the preview and the readout must follow), so a cancel is a RESTORE of
//     startRadius()/startHardness(), which this struct remembers and the host applies.
//
// THE CENTRE IS THE PRESS POINT FOR THE WHOLE GESTURE. A resize is a DIAL, not a follower: the
// preview disc (ctrl::paintBrushTip) and the tool's own hard-core ring stay at origin() where the
// gesture began - the disc grows in place - while only the numeric readout travels with the pointer
// (cursor()). All three trees pin it: Sunder's `CanvasWindow::updateBrushResize` says "Mica parity:
// the preview stays centred on the point where the gesture started for the whole gesture. The
// pointer only drives the size/hardness and the HUD". That is the ONE rule they share; their
// NUMBERS are not photocraft's (MEASURED in the local checkouts: Mica `core/brush_gesture.h` -
// deadzone 6, 1.5 diameter px and 0.006 of the level per logical px, no axis dead band - and
// Sunder `render/brush_stroke.h`, the same three numbers), which is why the rates above cite
// photocraft and this paragraph does not. A ring that chased the hand turned the disc into a second
// cursor and hid the point the size applies at.
struct BrushDrag {
    // 2px of DIAMETER per screen point, and 1/400 of the level (0.25 percentage points) per screen
    // point, both measured from the press.
    static constexpr double kDiameterPerScreenPx = 2.0;
    static constexpr double kLevelPerScreenPx = 1.0 / 400.0;

    // The per-movement dead band, as slopes: `2|dy| <= |dx|` is the diameter's move (0.5) and
    // `|dy| > 3|dx|` the hardness's (3.0). Between the two the movement changes nothing.
    static constexpr double kSizeAxisSlope = 0.5;
    static constexpr double kHardnessAxisSlope = 3.0;

    enum class Axis { None, Size, Hardness };

    // has the gesture changed anything yet? A press with no movement has not, which is what makes
    // an un-slid Alt+right press a click (the Alt+left eyedropper defers its sample to the release
    // for the same reason).
    bool latched() const { return mAxis != Axis::None; }
    // THE DIAL'S CENTRE: the press point, for the whole gesture. The preview disc and the tool's
    // hard-core ring are drawn here whatever the pointer does (see the block comment above):
    // a resize grows the brush in place, it does not move it.
    QPointF origin() const { return mOrigin; }

    // aZoom is the view's scale (screen px per content px), aRadiusMin/aRadiusMax the range the
    // brush's own field offers: the travel that would leave it is discarded, so the gesture clamps
    // where the panel clamps. The START values are what a cancel restores. Both ends DEFAULT to
    // the brush's own limits (ctrl/BrushLimits.h), so a caller that has no field to read - a test,
    // or a gesture started before the panel is up - clamps where the field would.
    void begin(
        const QPointF& aPos, double aZoom, double aStartRadius, double aStartHardness,
        double aRadiusMin = kBrushRadiusMin, double aRadiusMax = kBrushRadiusMax
    ) {
        mOrigin = aPos;
        mCursor = aPos;
        mLast = aPos;
        mAxis = Axis::None;
        mActive = true;
        mZoom = (aZoom > 0.0) ? aZoom : 1.0;
        mStartRadius = aStartRadius;
        mStartHardness = aStartHardness;
        mRadiusMin = aRadiusMin;
        mRadiusMax = aRadiusMax;
        mSizeTravel = 0.0;
        mHardnessTravel = 0.0;
        // the travel each value's OWN clamp allows, in screen pixels (see the rules above)
        mSizeMinTravel = (aRadiusMin - aStartRadius) * mZoom;
        mSizeMaxTravel = (aRadiusMax - aStartRadius) * mZoom;
        mHardnessMinTravel = (0.0 - aStartHardness) / kLevelPerScreenPx;
        mHardnessMaxTravel = (1.0 - aStartHardness) / kLevelPerScreenPx;
    }

    // One pointer sample. True when this movement moved a value (a movement inside the dead band,
    // and a repeated position, move neither). No slop: the first movement is applied in full.
    bool move(const QPointF& aPos) {
        if (!mActive)
            return false;

        mCursor = aPos;
        const double dx = double(aPos.x() - mLast.x());
        const double dy = double(aPos.y() - mLast.y());
        mLast = aPos;
        if (dx == 0.0 && dy == 0.0)
            return false;

        const double adx = std::fabs(dx);
        const double ady = std::fabs(dy);
        if (ady <= kSizeAxisSlope * adx) {
            mAxis = Axis::Size;
            // screen travel in, screen travel out: the zoom enters only where the value is read
            mSizeTravel = std::min(std::max(mSizeTravel + dx, mSizeMinTravel), mSizeMaxTravel);
            return dx != 0.0;
        }
        if (ady > kHardnessAxisSlope * adx) {
            mAxis = Axis::Hardness;
            // DOWN IS HARDER: screen y grows downwards, so dy is positive downwards and the level
            // rises with it, exactly as the reference states it.
            mHardnessTravel =
                std::min(std::max(mHardnessTravel + dy, mHardnessMinTravel), mHardnessMaxTravel);
            return dy != 0.0;
        }
        mAxis = Axis::None;
        return false;
    }

    void end() {
        mActive = false;
        mAxis = Axis::None;
    }

    bool isActive() const { return mActive; }
    Axis axis() const { return mAxis; }
    // where the POINTER is now - NOT where the ring is drawn. It exists to place the numeric
    // readout beside the hand; the disc and the core ring stay on origin().
    QPointF cursor() const { return mCursor; }

    // THE VALUES UNDER THE HAND: unrounded, derived from the press's start values and the travel
    // the dead band and the clamps allowed. Clamped once more against floating-point drift.
    double radius() const {
        const double value = mStartRadius + mSizeTravel / mZoom;
        return std::min(std::max(value, mRadiusMin), mRadiusMax);
    }
    double hardness() const {
        const double value = mStartHardness + mHardnessTravel * kLevelPerScreenPx;
        return std::min(std::max(value, 0.0), 1.0);
    }
    // what ESCAPE puts back
    double startRadius() const { return mStartRadius; }
    double startHardness() const { return mStartHardness; }

private:
    QPointF mOrigin; // the press point: the centre, and where every offset is measured from
    QPointF mLast;   // the previous sample: the movement's own delta comes from here
    QPointF mCursor; // the latest position: where the readout goes
    Axis mAxis = Axis::None;
    bool mActive = false;
    double mZoom = 1.0;
    double mStartRadius = 1.0;
    double mStartHardness = 0.5;
    double mRadiusMin = kBrushRadiusMin;
    double mRadiusMax = kBrushRadiusMax;
    // screen pixels from the press, per value, clamped to the value's own range
    double mSizeTravel = 0.0;
    double mHardnessTravel = 0.0;
    double mSizeMinTravel = 0.0;
    double mSizeMaxTravel = 0.0;
    double mHardnessMinTravel = 0.0;
    double mHardnessMaxTravel = 0.0;
};

} // namespace ctrl

#endif // CTRL_BRUSH_H
