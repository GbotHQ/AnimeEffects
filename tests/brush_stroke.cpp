// Gate for the shared brush model (ctrl/Brush.h): the falloff every target
// deposits with, the stroke sampler that turns cursor samples into spaced
// stamps with interpolated pressure, and the size/hardness drag's rules.
// Headless: no widgets, no GL, no project.
//
// Why this is a gate rather than a detail of one tool: every painting context
// (raster masks, the FFD mesh warp, bone influence / weight painting, pose
// erasing) reads these functions, so a change here changes all of them - and
// the defect that motivated the sampler is invisible in a single-stamp test
// (stamping once per drag event left fast strokes as dots). The drag's rules
// are here for the same reason and one more: they are a CONVENTION shared with
// photocraft (craft-libs' brush resize and photocraft's brush_resize), and a
// convention that silently flips (the sign, the axis band, the "from the
// press" anchor) looks perfectly reasonable in the code that flipped it.
// harness: Catch2 v3 (no application object: the shared brush model is Qt-Core
// only), one TEST_CASE per section of the contract (falloff, spacing, pressure,
// edges, the size/hardness drag).
#include <QPointF>
#include <QVector2D>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdio>
#include <vector>

// Nothing here touches XCAssert, but Brush.h pulls util/NonCopyable only; the
// test needs no assert sink.
#include "ctrl/Brush.h"

namespace {

using ctrl::brushFalloff;

std::string aeCheckMessage(const char* aText) { return aText; }

#define check(ok, what)               \
    do {                              \
        INFO(aeCheckMessage(what));    \
        CHECK(static_cast<bool>(ok));  \
    } while (false)
bool nearly(float a, float b, float aEpsilon = 1.0e-5f) { return std::fabs(a - b) <= aEpsilon; }

ctrl::BrushParam makeParam(float aRadius, float aHardness, float aSpacing) {
    ctrl::BrushParam param;
    param.radius = aRadius;
    param.hardness = aHardness;
    param.spacing = aSpacing;
    param.flow = 1.0f;
    param.opacity = 1.0f;
    param.pressureSize = false;
    param.pressureFlow = true;
    return param;
}

struct Collected {
    std::vector<ctrl::BrushStamp> stamps;
    void operator()(const ctrl::BrushStamp& aStamp) { stamps.push_back(aStamp); }
};

} // namespace

TEST_CASE("the shared falloff (plateau plus smoothstep)") {
        // ------------------------------------------------------------- [1] falloff
        {
            // hardness 1: a hard disc - full strength everywhere inside, nothing at the rim
            check(brushFalloff(0.0f, 10.0f, 1.0f) == 1.0f, "hardness 1 is full strength at the centre");
            check(brushFalloff(9.999f, 10.0f, 1.0f) == 1.0f, "hardness 1 stays full strength to the rim");
            check(brushFalloff(10.0f, 10.0f, 1.0f) == 0.0f, "the rim itself weighs nothing");
            check(brushFalloff(12.0f, 10.0f, 1.0f) == 0.0f, "outside the radius weighs nothing");

            // hardness 0: a fully feathered disc - smoothstep, 1 at the centre, 0.5 at the
            // half radius (smoothstep(0.5) == 0.5), 0 at the rim
            check(brushFalloff(0.0f, 10.0f, 0.0f) == 1.0f, "hardness 0 is full strength at the centre");
            check(nearly(brushFalloff(5.0f, 10.0f, 0.0f), 0.5f), "hardness 0 is half strength at half the radius");
            check(brushFalloff(10.0f, 10.0f, 0.0f) == 0.0f, "hardness 0 ends at the rim");

            // hardness 0.5: a plateau to the half radius, then the band
            check(brushFalloff(4.0f, 10.0f, 0.5f) == 1.0f, "the core is at full strength for hardness 0.5");
            check(nearly(brushFalloff(7.5f, 10.0f, 0.5f), 0.5f), "the band's midpoint is half strength");
            check(brushFalloff(10.0f, 10.0f, 0.5f) == 0.0f, "the band ends at the rim");

            // monotone and inside [0, 1] over the whole disc
            float previous = 1.0f;
            bool monotone = true;
            bool bounded = true;
            for (int i = 0; i <= 200; ++i) {
                const float d = 0.05f * float(i);
                const float w = brushFalloff(d, 10.0f, 0.4f);
                if (w > previous + 1.0e-6f)
                    monotone = false;
                if (w < 0.0f || w > 1.0f)
                    bounded = false;
                previous = w;
            }
            check(monotone, "the falloff never rises with distance");
            check(bounded, "the falloff stays inside [0, 1]");

            // a degenerate brush deposits nothing rather than dividing by zero
            check(brushFalloff(0.0f, 0.0f, 0.5f) == 0.0f, "a zero radius weighs nothing");
            check(brushFalloff(0.0f, 10.0f, 2.0f) == 1.0f, "a hardness above 1 is clamped, not undefined");

        }
}

TEST_CASE("stroke spacing continues across events") {
        // -------------------------------------------------------------- [2] spacing
        {
            ctrl::BrushStroke stroke;
            Collected collected;
            const float radius = 10.0f;
            const float step = radius * 0.25f; // 2.5 px
            stroke.begin(makeParam(radius, 0.5f, 0.25f), QVector2D(0.0f, 0.0f), 1.0f, [&](const ctrl::BrushStamp& s) {
                collected(s);
            });
            check(collected.stamps.size() == 1, "the press point stamps immediately");
            stroke.move(QVector2D(100.0f, 0.0f), 1.0f);

            check(collected.stamps.size() >= 40, "a 100px move at a 10px radius and 0.25 spacing stamps every 2.5px");
            float maxGap = 0.0f;
            float maxOffAxis = 0.0f;
            for (size_t i = 1; i < collected.stamps.size(); ++i) {
                const QVector2D delta = collected.stamps[i].center - collected.stamps[i - 1].center;
                maxGap = std::max(maxGap, delta.length());
                maxOffAxis = std::max(maxOffAxis, std::fabs(collected.stamps[i].center.y()));
            }
            std::printf("MEASURED spacing stamps=%d maxGap=%.3f (step %.3f)\n", int(collected.stamps.size()), maxGap, step);
            check(maxGap <= step + 1.0e-3f, "no gap between stamps is larger than the step");
            check(maxOffAxis <= 1.0e-4f, "the stamps stay on the segment");
            check(nearly(collected.stamps.back().center.x(), 100.0f, step), "the last stamp lands at the end of the move");

            // consecutive moves must continue the same spacing across the event boundary
            const size_t before = collected.stamps.size();
            stroke.move(QVector2D(200.0f, 0.0f), 1.0f);
            check(collected.stamps.size() > before, "a second move keeps stamping");
            const float crossGap =
                (collected.stamps[before].center - collected.stamps[before - 1].center).length();
            check(crossGap <= step + 1.0e-3f, "the spacing carries across drag events (no gap, no double stamp)");

            stroke.end();
            const size_t atEnd = collected.stamps.size();
            stroke.move(QVector2D(300.0f, 0.0f), 1.0f);
            check(collected.stamps.size() == atEnd, "an ended stroke emits nothing");
            check(!stroke.isActive(), "end() deactivates the stroke");

        }
}

TEST_CASE("pressure ramps and the two pressure switches") {
        // ------------------------------------------------------------- [3] pressure
        {
            ctrl::BrushStroke stroke;
            Collected collected;
            stroke.begin(makeParam(20.0f, 0.5f, 0.5f), QVector2D(0.0f, 0.0f), 0.2f, [&](const ctrl::BrushStamp& s) {
                collected(s);
            });
            stroke.move(QVector2D(60.0f, 0.0f), 1.0f);

            bool rising = true;
            bool bounded = true;
            for (size_t i = 1; i < collected.stamps.size(); ++i) {
                if (collected.stamps[i].amount < collected.stamps[i - 1].amount - 1.0e-6f)
                    rising = false;
                if (collected.stamps[i].amount < 0.0f || collected.stamps[i].amount > 1.0f)
                    bounded = false;
            }
            std::printf(
                "MEASURED pressure stamps=%d amount %.3f -> %.3f\n", int(collected.stamps.size()),
                collected.stamps.empty() ? -1.0f : collected.stamps.front().amount,
                collected.stamps.empty() ? -1.0f : collected.stamps.back().amount
            );
            check(!collected.stamps.empty(), "the pressure stroke stamped");
            check(nearly(collected.stamps.front().amount, 0.2f), "the first stamp uses the press pressure");
            check(rising, "a pressure ramp raises the amount monotonically");
            check(bounded, "the amount stays inside [0, 1]");
            check(nearly(collected.stamps.back().amount, 1.0f, 0.02f), "the last stamp reaches the pen's pressure");

            // pressure drives SIZE only when asked to
            ctrl::BrushParam sized = makeParam(20.0f, 0.5f, 0.5f);
            sized.pressureSize = true;
            ctrl::BrushStroke sizedStroke;
            Collected sizedStamps;
            sizedStroke.begin(sized, QVector2D(0.0f, 0.0f), 0.25f, [&](const ctrl::BrushStamp& s) { sizedStamps(s); });
            check(nearly(sizedStamps.stamps.front().radius, 5.0f), "pressureSize scales the radius with pressure");
            check(nearly(sizedStamps.stamps.front().amount, 0.25f), "pressureFlow is independent of pressureSize");

            ctrl::BrushStroke fixedStroke;
            Collected fixed;
            ctrl::BrushParam fixedParam = makeParam(20.0f, 0.5f, 0.5f);
            fixedParam.pressureFlow = false;
            fixedStroke.begin(fixedParam, QVector2D(0.0f, 0.0f), 0.25f, [&](const ctrl::BrushStamp& s) { fixed(s); });
            check(nearly(fixed.stamps.front().amount, 1.0f), "pressureFlow off makes the amount ignore pressure");
            check(nearly(fixed.stamps.front().radius, 20.0f), "pressureSize off keeps the radius");

        }
}

TEST_CASE("zero-travel, the step floor and the erase flag") {
        // --------------------------------------------------------------- [4] edges
        {
            ctrl::BrushStroke stroke;
            Collected collected;
            stroke.begin(makeParam(10.0f, 0.5f, 0.25f), QVector2D(5.0f, 5.0f), 1.0f, [&](const ctrl::BrushStamp& s) {
                collected(s);
            });
            stroke.move(QVector2D(5.0f, 5.0f), 0.5f); // no travel
            check(collected.stamps.size() == 1, "a move with no travel stamps nothing");
            check(nearly(collected.stamps.front().amount, 1.0f), "the press stamp keeps its own pressure");

            // the step is floored, so a hairline brush cannot stamp thousands of times per pixel
            ctrl::BrushParam hairline = makeParam(0.1f, 0.5f, 0.125f);
            check(nearly(hairline.stampStep(), 0.5f), "the stamp step is floored at half a pixel");

            // erase is carried through both channels
            ctrl::BrushParam erase = makeParam(10.0f, 0.5f, 0.25f);
            erase.erase = true;
            ctrl::BrushStroke eraseStroke;
            Collected erasing;
            eraseStroke.begin(erase, QVector2D(0.0f, 0.0f), 1.0f, [&](const ctrl::BrushStamp& s) { erasing(s); });
            check(erasing.stamps.size() == 1 && erasing.stamps.front().erase, "the erase flag reaches the target");
            check(nearly(erasing.stamps.front().hardness, 0.5f), "the stamp carries the hardness");

        }
}

TEST_CASE("the size/hardness drag: photocraft's rules, measured from the press") {
        // -------------------------------------------------- [5] size/hardness drag
        // THE RULES ARE PHOTOCRAFT'S (craft-libs
        // `crates/ui-canvas/src/canvas_controls/brush/resize.rs`, photocraft
        // `crates/ui-egui/src/tools/brush_resize.rs`): right makes the diameter bigger, DOWN makes
        // the level harder, the first movement applies (no slop), both values are functions of the
        // distance from the PRESS (2px of diameter and 0.25 points of level per screen point), the
        // axis is decided per movement with a dead band (2|dy| <= |dx| size, |dy| > 3|dx|
        // hardness, between them nothing), travel past a clamp is discarded, and Escape restores
        // the press's values. This section pins every one of them.
        {
            using ctrl::BrushDrag;

            std::printf(
                "MEASURED dial diameter=%.1fpx/screen-px level=%.5f/screen-px band=%.2f..%.2f\n",
                BrushDrag::kDiameterPerScreenPx, BrushDrag::kLevelPerScreenPx,
                BrushDrag::kSizeAxisSlope, BrushDrag::kHardnessAxisSlope
            );
            check(
                nearly(double(BrushDrag::kDiameterPerScreenPx), 2.0, 1e-12),
                "the diameter rate is 2px per screen point"
            );
            check(
                nearly(double(BrushDrag::kLevelPerScreenPx), 0.0025, 1e-15),
                "the level rate is 0.25 percentage points per screen point (dy / 400)"
            );
            check(
                nearly(double(BrushDrag::kSizeAxisSlope), 0.5, 1e-12)
                    && nearly(double(BrushDrag::kHardnessAxisSlope), 3.0, 1e-12),
                "the dead band is 2|dy| <= |dx| for the size and |dy| > 3|dx| for the hardness"
            );

            // NO SLOP, AND A PRESS WITH NO MOVEMENT CHANGES NOTHING. The old rule wanted 4px of
            // travel before anything applied and then threw that travel away; the reference applies
            // the first movement in full.
            {
                BrushDrag drag;
                drag.begin(QPointF(100.0, 100.0), 1.0, 50.0, 0.5);
                check(!drag.move(QPointF(100.0, 100.0)), "a press that does not move changes nothing");
                check(nearly(drag.radius(), 50.0) && nearly(drag.hardness(), 0.5),
                      "and the values are the press's own");
                check(!drag.latched(), "the gesture has not moved");

                check(drag.move(QPointF(101.0, 100.0)), "the FIRST 1px movement applies");
                std::printf("MEASURED first 1px right: radius=%.6f\n", drag.radius());
                check(nearly(drag.radius(), 51.0), "1px right is 1px of radius at zoom 1 (2px of diameter)");
                check(nearly(drag.hardness(), 0.5), "and it moves no level");
            }

            // THE RATES, FROM THE PRESS, IN BOTH DIRECTIONS.
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                drag.move(QPointF(100.0, 0.0)); // 100px right
                std::printf("MEASURED 100px right: radius=%.4f\n", drag.radius());
                check(nearly(drag.radius(), 200.0), "100 screen px right is +100 of radius (diameter +200)");
                check(nearly(drag.hardness(), 0.5), "and the level does not move on the size axis");
                drag.move(QPointF(0.0, 0.0)); // back to the press
                check(nearly(drag.radius(), 100.0), "coming back to the press restores the start radius");

                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                drag.move(QPointF(0.0, 40.0)); // 40px DOWN
                std::printf("MEASURED 40px down: hardness=%.5f\n", drag.hardness());
                check(nearly(drag.hardness(), 0.6, 1e-12), "40px DOWN is +0.1 of the level: down = harder");
                check(nearly(drag.radius(), 100.0), "and the radius does not move on the hardness axis");
                drag.move(QPointF(0.0, -40.0)); // 80px up from the press
                std::printf("MEASURED 40px above the press: hardness=%.5f\n", drag.hardness());
                check(nearly(drag.hardness(), 0.4, 1e-12), "40px UP is -0.1: up = softer");
            }

            // THE ZOOM IS A SCREEN-TO-CONTENT CONVERSION for the size (a level is not a length).
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 0.5, 100.0, 0.5); // zoomed out: 1 screen px = 0.5 content
                drag.move(QPointF(100.0, 0.0));
                std::printf("MEASURED zoom 0.5, 100px right: radius=%.4f\n", drag.radius());
                check(nearly(drag.radius(), 300.0), "at zoom 0.5, 100 screen px is 200 content px of radius");
                drag.begin(QPointF(0.0, 0.0), 0.5, 100.0, 0.5);
                drag.move(QPointF(0.0, 40.0));
                check(nearly(drag.hardness(), 0.6, 1e-12), "the level ignores the zoom (it is not a length)");
            }

            // THE UNROUNDED VALUE CARRIES: ten 1px movements are 2.5 points, not ten roundings of a
            // quarter point (which is what the notch keys' 5-point quantisation would give).
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                for (int i = 1; i <= 10; ++i)
                    drag.move(QPointF(0.0, double(i)));
                std::printf("MEASURED ten 1px steps down: hardness=%.6f\n", drag.hardness());
                check(nearly(drag.hardness(), 0.525, 1e-12), "ten 1px steps are exactly +2.5 points");
                check(!nearly(drag.hardness(), 0.55) && !nearly(drag.hardness(), 0.5),
                      "the value is NOT quantised to whole notch steps");
            }

            // THE AXIS DEAD BAND, per MOVEMENT. 2|dy| <= |dx| is the size's, |dy| > 3|dx| the
            // hardness's, and between the two the movement changes NEITHER.
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                check(drag.move(QPointF(100.0, 10.0)), "a near-horizontal movement is the size's");
                check(nearly(drag.radius(), 200.0) && nearly(drag.hardness(), 0.5),
                      "it moves the radius and leaves the level alone");
                check(drag.axis() == BrushDrag::Axis::Size, "and it says so");

                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                check(drag.move(QPointF(10.0, 40.0)), "a near-vertical movement is the hardness's");
                check(nearly(drag.radius(), 100.0) && nearly(drag.hardness(), 0.6, 1e-12),
                      "it moves the level and leaves the radius alone");
                check(drag.axis() == BrushDrag::Axis::Hardness, "and it says so");

                // 45 degrees, and every ratio inside the band: nothing moves at all. Each point is a
                // MOVEMENT from the previous one (the gesture reads deltas), and every one of these
                // has 2|dy| > |dx| while |dy| <= 3|dx|: (10,10), (30,20), (50,30).
                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                const QPointF diagonal[] = {QPointF(10.0, 10.0), QPointF(40.0, 30.0),
                                            QPointF(90.0, 60.0)};
                bool any = false;
                for (const QPointF& p : diagonal) {
                    if (drag.move(p))
                        any = true;
                    check(nearly(drag.radius(), 100.0) && nearly(drag.hardness(), 0.5),
                          "a movement inside the dead band changes neither value");
                }
                check(!any, "and reports that it changed nothing");
                check(drag.axis() == BrushDrag::Axis::None, "the axis is None inside the band");
                check(!drag.latched(), "so the gesture still says it has moved nothing");
            }

            // A GESTURE CAN TURN: the axis is the LAST movement's, so a horizontal leg followed by a
            // vertical one changes the size and then the level - on that sample, no latch.
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                drag.move(QPointF(80.0, 0.0));
                const double afterSize = drag.radius();
                drag.move(QPointF(80.0, 40.0)); // a vertical movement from there
                std::printf(
                    "MEASURED turn: radius %.4f then hardness %.5f axis=%d\n", afterSize,
                    drag.hardness(), int(drag.axis())
                );
                check(nearly(afterSize, 180.0), "the horizontal leg moved the radius");
                check(nearly(drag.hardness(), 0.6, 1e-12), "the vertical leg moved the level, at once");
                check(nearly(drag.radius(), 180.0), "and it did not move the radius again");
                check(drag.axis() == BrushDrag::Axis::Hardness, "the axis is the last movement's");
            }

            // TRAVEL PAST A CLAMP IS DISCARDED: the level tops out at 1.0 and the overshoot does not
            // accumulate, so 20px back off the clamp is 5 points back, not 20px of unwinding first.
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.9); // 40px from the top
                drag.move(QPointF(0.0, 100.0));
                check(nearly(drag.hardness(), 1.0), "the level is clamped at 1.0");
                drag.move(QPointF(0.0, 200.0));
                check(nearly(drag.hardness(), 1.0), "and further travel past the clamp changes nothing");
                drag.move(QPointF(0.0, 180.0)); // 20px back
                std::printf("MEASURED clamp unwind 20px: hardness=%.5f\n", drag.hardness());
                check(nearly(drag.hardness(), 0.95, 1e-12),
                      "20px back off the clamp is 5 points back - the overshoot was DISCARDED");

                // the floor is the other clamp, and the radius clamps to the range the caller gives
                BrushDrag low;
                low.begin(QPointF(0.0, 0.0), 1.0, 5.0, 0.1, 1.0, 1000.0);
                low.move(QPointF(0.0, -400.0));
                check(nearly(low.hardness(), 0.0), "the level floors at 0.0 (400px up from 0.1)");
                low.move(QPointF(-400.0, -400.0));
                std::printf("MEASURED radius floor at 400px left: radius=%.4f\n", low.radius());
                check(nearly(low.radius(), 1.0), "the radius floors at the field's own minimum");
            }

            // THE CENTRE IS THE PRESS POINT, FOR THE WHOLE GESTURE. The disc and the tool's
            // hard-core ring are drawn at origin(); cursor() exists only to place the numeric
            // readout beside the hand. A pointer 200px away must not move the centre by a pixel.
            {
                BrushDrag drag;
                const QPointF press(120.0, 90.0);
                drag.begin(press, 1.0, 50.0, 0.5);
                drag.move(press + QPointF(0.0, -200.0));
                std::printf(
                    "MEASURED dial centre=(%.1f,%.1f) press=(%.1f,%.1f) pointer=(%.1f,%.1f)\n",
                    double(drag.origin().x()), double(drag.origin().y()), double(press.x()),
                    double(press.y()), double(drag.cursor().x()), double(drag.cursor().y())
                );
                check(drag.origin() == press, "with the pointer 200px away the centre is STILL the press point");
                check(drag.cursor() == press + QPointF(0.0, -200.0),
                      "and the pointer is where the readout goes");
                drag.move(press + QPointF(140.0, 60.0));
                check(drag.origin() == press, "a direction change mid-gesture does not re-anchor the centre");
            }

            // ESCAPE RESTORES, RELEASE COMMITS: the start values are kept for the whole gesture and
            // an ended drag ignores later samples.
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                drag.move(QPointF(0.0, 40.0));
                check(nearly(drag.startRadius(), 100.0) && nearly(drag.startHardness(), 0.5),
                      "the press's values are remembered while the gesture runs");
                drag.end();
                const double keptRadius = drag.radius();
                const double keptHardness = drag.hardness();
                check(nearly(keptRadius, 100.0) && nearly(keptHardness, 0.6, 1e-12),
                      "a release keeps what the drag reached");
                check(!drag.move(QPointF(0.0, 90.0)), "an ended drag ignores later movements");
                check(nearly(drag.hardness(), keptHardness), "and its values do not move");
                check(nearly(drag.startHardness(), 0.5), "a cancel still has the press's level to go back to");
            }

        }
}

int main(int argc, char** argv) {
    return Catch::Session().run(argc, argv);
}

