// Gate for the shared brush model (ctrl/Brush.h): the falloff every target
// deposits with, the stroke sampler that turns cursor samples into spaced
// stamps with interpolated pressure, and the ADAPTER the size/hardness drag is -
// brush-core's `brush::Dial` opened in this app's unit, with this app's range.
// Headless: no widgets, no GL, no project.
//
// Why this is a gate rather than a detail of one tool: every painting context
// (raster masks, the FFD mesh warp, bone influence / weight painting, pose
// erasing) reads these functions, so a change here changes all of them - and
// the defect that motivated the sampler is invisible in a single-stamp test
// (stamping once per drag event left fast strokes as dots). The drag's LAW is
// no longer this file's and is no longer pinned here: it is brush-core's
// (include/brush/dial.h, pinned by that library's tests/tst_dial.cpp), because a
// copy of it in each app is what drifted twice. What stays is the mapping this
// tree performs - a radius in content pixels onto the dial's document-unit
// diameter, and ctrl/BrushLimits.h's radius range onto its diameter limits.
// harness: Catch2 v3 (no application object: the shared brush model is Qt-Core
// only), one TEST_CASE per section of the contract (falloff, spacing, pressure,
// edges, the dial adapter).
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

TEST_CASE("the size/hardness drag: this app's unit and range over brush-core's dial") {
        // -------------------------------------------------- [5] the dial adapter
        // THE LAW IS NOT THIS FILE'S ANY MORE. The Alt+right size/hardness drag is brush-core's
        // `brush::Dial` (include/brush/dial.h there: the direction, the two rates, the
        // per-movement dead band, the travel clamps, the additive model and the unit rule), and
        // the library's own `tests/tst_dial.cpp` pins every one of those cases with its numbers.
        // Repeating them here would be a second copy of the law, which is the thing this
        // refactor exists to delete - a copy that drifts is exactly what happened twice before.
        //
        // What is THIS application's, and what these two assertions pin, is the mapping
        // ctrl::BrushDrag performs: the radius is a CONTENT (world) length and the dial's unit is
        // a DIAMETER, so the gesture is opened with `Units::document(zoom)` and `2 * radius` in,
        // and `diameterPixels / 2` comes back out; and the radius range is handed over as the
        // dial's DIAMETER limits, not as its diameter range read from the radius numbers.
        {
            using ctrl::BrushDrag;
            using ctrl::kBrushRadiusMax;
            using ctrl::kBrushRadiusMin;

            // THE UNIT: a radius is a length, so the dial divides the screen travel by the zoom.
            // Hand-computed: 2 px of screen diameter per screen point is the rate, so 100 screen
            // points right ask for +200 screen px of diameter; at zoom 2 those are 100 content px
            // of diameter, i.e. +50 of radius, from 100 -> 150. (Opening the dial in screen units
            // would give 100 + 200/2 = 200: the screen change applied raw, which is the wrong
            // answer for a document length, and it is what this assertion catches.)
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 2.0, 100.0, 0.5);
                drag.move(QPointF(100.0, 0.0));
                std::printf(
                    "MEASURED zoom 2, 100 screen px right: radius=%.4f (hand-computed 150)\n",
                    drag.radius()
                );
                check(
                    nearly(drag.radius(), 150.0),
                    "at zoom 2 a 100px drag buys +50 of radius (its 200px of screen diameter is 100px of content diameter, halved)"
                );
                check(nearly(drag.hardness(), 0.5), "and the level is not a length, so the zoom never enters it");
            }

            // THE RANGE: this tree's RADIUS bounds are the dial's DIAMETER limits (2 * radius),
            // so a drag reaches radius kBrushRadiusMax with (max - start) screen px of travel at
            // zoom 1 and stops there. Handed over as diameters unmultiplied, the same drag would
            // stop at half the radius (1250), which is the other way this mapping can be wrong.
            {
                BrushDrag drag;
                drag.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
                drag.move(QPointF(kBrushRadiusMax - 100.0, 0.0));
                std::printf(
                    "MEASURED range max: radius=%.4f (field maximum %.1f, minimum %.1f)\n",
                    drag.radius(), kBrushRadiusMax, kBrushRadiusMin
                );
                check(
                    nearly(drag.radius(), kBrushRadiusMax),
                    "the drag reaches the field's own radius maximum, because the range was handed over as a diameter range"
                );
                drag.move(QPointF(kBrushRadiusMax + 2000.0, 0.0));
                check(
                    nearly(drag.radius(), kBrushRadiusMax),
                    "and travel past it is discarded where it is applied, so the radius holds"
                );
                drag.move(QPointF(-4000.0, 0.0));
                check(
                    nearly(drag.radius(), kBrushRadiusMin),
                    "the same range's floor is the field's radius minimum"
                );
            }

            // The centre and the readout are still this app's half of the split: origin() is the
            // press for the whole gesture and cursor() follows the hand, whatever the values do.
            {
                BrushDrag drag;
                const QPointF press(120.0, 90.0);
                drag.begin(press, 1.0, 50.0, 0.5);
                drag.move(press + QPointF(0.0, -200.0));
                check(drag.origin() == press, "the dial's centre stays on the press point");
                check(drag.cursor() == press + QPointF(0.0, -200.0), "and the pointer is where the readout goes");
                drag.end();
                check(nearly(drag.startRadius(), 50.0) && nearly(drag.startHardness(), 0.5),
                      "a released drag still has the press's pair for the host's Escape restore");
                check(nearly(drag.hardness(), 0.0),
                      "and keeps the value the drag reached (200px up from 0.5 is the floor, exactly)");
            }
        }
}

int main(int argc, char** argv) {
    return Catch::Session().run(argc, argv);
}

