// THE BRUSH RING IS ONE ITEM WITH TWO STATES (recovery ledger rows 82/83).
//
// harness: Qt Test QTEST_MAIN. QImage/QPainter pixel read-back and theme tokens; the ring
// is plain QPainter ink, so pixels are what it promises and no window, GL or project is
// needed - but it does want the GUI application for QPainter.
//
// The defect: every painting tool drew the footprint (radius) AND the hard core
// (radius * hardness) at the same time, so the cursor was two concentric rings whose
// relationship the artist had to know before it meant anything. The product rule, which
// Mica and Sunder already implement, is that the FOOTPRINT is the cursor and the HARDNESS
// is shown only while the Alt+right size/hardness dial is running - never both.
//
// This gate paints through ctrl::paintBrushRing on a raster canvas and measures WHERE the
// ink is, from the pixels:
//
//   [1] AT REST exactly one ring, at the painted diameter: ink in a band around the
//       footprint radius, and NONE around radius * hardness.
//   [2] WHILE THE DIAL RUNS exactly one ring, at radius * hardness, and none at the
//       footprint - the ring switched, it did not double.
//   [3] THE TOOL PATH READS THE ONE FACT. The same assertions go through
//       ctrl::bone::Renderer::renderBrush, the cursor the bone/paint and pose/erase tools
//       draw (a RenderInfo with brushDial set is the only thing that differs), so a tool
//       that stopped reading core::RenderInfo::brushDial, or that started drawing both
//       rings again, fails here rather than on the canvas.
//   [4] a ring under one screen pixel draws nothing: a 0.4 px ellipse is a dot over the
//       artwork, not a footprint (the rule the four legacy draws already carried).
//
// The four painting tools all call that one function; this gate drives it through a real
// renderer plus the pure function, rather than constructing four editors (each needs a
// project, a target and a frame), and the MAPPING from the published fact to a ring is the
// whole of what a tool could get wrong.
//
// THE TWO STATES AS PICTURES. AE_CURSOR_RING_SHOT=<dir> writes brush-ring-states.png (the
// footprint at rest and the hard core while the dial runs, on one canvas), which is the
// review capture committed under docs/review/shots/. It is the SAME drawing the gate
// measures, so the picture cannot drift from the assertion.
//
//   ctest -R '^brush_ring$'
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QTest>
#include <cmath>
#include <cstdio>

#include "XCAssert.h"
#include "XCReport.h"
#include "core/CameraInfo.h"
#include "core/RenderInfo.h"
#include "ctrl/BrushRing.h"
#include "ctrl/bone/bone_Renderer.h"
#include "gui/theme/Colors.h"
#include "util/Circle.h"

class HarnessAssertHandler : public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler : public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace {

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

// Non-fatal, like the rest of the visual gates: one wrong measurement still reports the rest.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

constexpr int kWidth = 320;
constexpr int kHeight = 240;
const QPointF kCentre(160.0, 120.0);
// Screen radius of the footprint and the core, at 1:1 (core = radius * hardness).
constexpr float kRadius = 80.0f;
constexpr float kHardness = 0.5f;
constexpr float kCoreRadius = kRadius * kHardness;
// A band is +-2 px around a radius: a 1.2 px pen, antialiased, covers that.
constexpr float kBand = 2.5f;
// Ink is "more than the background": the ringing ink is translucent (180/255 at rest), so
// this is a coverage threshold, not an equality test.
constexpr int kInkAlpha = 40;

QImage emptyCanvas() {
    QImage image(kWidth, kHeight, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    return image;
}

// Pixels whose distance from the centre falls in [aInner, aOuter] and that carry ink.
int inkBetween(const QImage& aImage, float aInner, float aOuter) {
    int count = 0;
    for (int y = 0; y < aImage.height(); ++y) {
        for (int x = 0; x < aImage.width(); ++x) {
            const float dx = float(x) + 0.5f - float(kCentre.x());
            const float dy = float(y) + 0.5f - float(kCentre.y());
            const float d = std::hypot(dx, dy);
            if (d < aInner || d > aOuter)
                continue;
            if (qAlpha(aImage.pixel(x, y)) >= kInkAlpha)
                ++count;
        }
    }
    return count;
}

// The count in a ring band of +- kBand around aRadius.
int inkAt(const QImage& aImage, float aRadius) {
    return inkBetween(aImage, aRadius - kBand, aRadius + kBand);
}

// Everything an artist could read as a ring, i.e. the two bands the rows are about.
int footprintInk(const QImage& aImage) { return inkAt(aImage, kRadius); }
int coreInk(const QImage& aImage) { return inkAt(aImage, kCoreRadius); }

// A circumference of ~2*pi*r px, covered by a 1.2 px pen: a real ring is hundreds of ink
// pixels at these radii, and a missing one is zero. 60 is a tenth of the smaller ring.
constexpr int kMinRingPixels = 60;

QImage paintThroughThePointer(
    float aRadius, float aHardness, bool aDial, bool aDotted = false, bool aSmooth = false
) {
    QImage image = emptyCanvas();
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    ctrl::paintBrushRing(painter, kCentre, aRadius, aHardness, aDial, false, aDotted, aSmooth);
    painter.end();
    return image;
}

} // namespace

class TestBrushRing : public QObject {
    Q_OBJECT

    core::CameraInfo mCamera;
    core::RenderInfo mInfo;

    // The tool path: the cursor ctrl::bone::Renderer draws for the bone/paint and pose/erase
    // tools, whose only input that differs between the states is core::RenderInfo::brushDial.
    QImage paintThroughTheTool(bool aDial) {
        mInfo.brushDial = aDial;
        mInfo.cursorVisible = true;
        QImage image = emptyCanvas();
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        ctrl::bone::Renderer renderer(painter, mInfo);
        renderer.setAntialiasing(true);
        renderer.renderBrush(util::Circle(QVector2D(kCentre), kRadius), false, kHardness);
        painter.end();
        return image;
    }

private slots:
    void initTestCase() {
        theme::Colors::activate(true, theme::kDefaultAccent);
        // 1:1, so a screen radius is the radius the tool asked for.
        mCamera.reset(QSize(kWidth, kHeight), 1.0, QSize(0, 0), QPoint(0, 0));
        mInfo.camera = mCamera;
        check(
            std::abs(mCamera.toScreenLength(kRadius) - kRadius) < 1.0e-4f,
            QStringLiteral("the 1:1 camera must map a radius to itself, or every measurement below"
                           " is about the camera and not the ring")
        );
    }

    // [the mapping] The one fact -> the one state. This is what a tool reads.
    void theDialFactSelectsTheState() {
        check(
            ctrl::brushRingState(false) == ctrl::BrushRingState::Footprint,
            QStringLiteral("at rest the ring is the footprint")
        );
        check(
            ctrl::brushRingState(true) == ctrl::BrushRingState::Core,
            QStringLiteral("while the dial runs the ring is the hard core")
        );
    }

    // [1] AT REST: one ring, at the painted diameter.
    void atRestOnlyTheFootprintIsDrawn() {
        const QImage image = paintThroughThePointer(kRadius, kHardness, false);
        const int footprint = footprintInk(image);
        const int core = coreInk(image);
        std::printf(
            "MEASURED at-rest footprint=%d core=%d\n", footprint, core
        );
        check(
            footprint >= kMinRingPixels,
            QStringLiteral("the footprint ring must be drawn at rest (that is the brush's size)")
        );
        check(
            core == 0,
            QStringLiteral("NO hard-core ring at rest: the second ring is the reported defect")
        );
        // and it is a ring, not a disc: nothing between the centre and the footprint
        const int inside = inkBetween(image, 4.0f, kRadius - kBand - 1.0f);
        std::printf("MEASURED at-rest inside=%d\n", inside);
        check(inside == 0, QStringLiteral("the ring must not fill its own footprint"));
    }

    // [2] WHILE THE DIAL RUNS: one ring, at radius * hardness.
    void whileTheDialRunsOnlyTheHardCoreIsDrawn() {
        const QImage image = paintThroughThePointer(kRadius, kHardness, true);
        const int footprint = footprintInk(image);
        const int core = coreInk(image);
        std::printf("MEASURED dial footprint=%d core=%d\n", footprint, core);
        check(
            core >= kMinRingPixels,
            QStringLiteral("the hard core must be drawn while the size/hardness dial runs")
        );
        check(
            footprint == 0,
            QStringLiteral("the footprint ring is REPLACED by the core, not added to it: the two"
                           " rings must never be visible together")
        );
    }

    // [3] THE TOOL PATH: the same two states through ctrl::bone::Renderer::renderBrush, whose
    // ring state comes from core::RenderInfo::brushDial and from nothing else.
    void theToolCursorFollowsThePublishedFact() {
        const QImage rest = paintThroughTheTool(false);
        const QImage dial = paintThroughTheTool(true);
        std::printf(
            "MEASURED tool rest footprint=%d core=%d | dial footprint=%d core=%d\n",
            footprintInk(rest), coreInk(rest), footprintInk(dial), coreInk(dial)
        );
        check(
            footprintInk(rest) >= kMinRingPixels && coreInk(rest) == 0,
            QStringLiteral("at rest the tool draws the footprint and only the footprint")
        );
        check(
            coreInk(dial) >= kMinRingPixels && footprintInk(dial) == 0,
            QStringLiteral("with brushDial set the tool draws the hard core and only the core")
        );
    }

    // A ring is cursor feedback for a viewport whose pointer is actually inside it. Exporters,
    // headless renders and a pointer parked over a dock have cursorVisible false: drawing the
    // ring then leaves it at the last/default position (measured at the document origin).
    void theRingNeedsALiveCursor() {
        core::RenderInfo info;
        info.camera = mCamera;
        info.cursorVisible = false;
        QImage image = emptyCanvas();
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.renderBrush(util::Circle(QVector2D(kCentre), kRadius), false, kHardness);
        painter.end();
        check(image == emptyCanvas(), QStringLiteral("no ring is drawn without a live viewport cursor"));
    }

    // [3b] THE SMOOTH STATE IS A DASHED RING: a pen stroke that is relaxing the FFD
    // field reads differently from the solid deform ring and the dotted eraser, while
    // keeping the same footprint diameter.
    void theSmoothRingIsDashed() {
        const QImage solid = paintThroughThePointer(kRadius, kHardness, false);
        const QImage dotted = paintThroughThePointer(kRadius, kHardness, false, true, false);
        const QImage smooth = paintThroughThePointer(kRadius, kHardness, false, false, true);
        const int solidInk = footprintInk(solid);
        const int dottedInk = footprintInk(dotted);
        const int smoothInk = footprintInk(smooth);
        std::printf(
            "MEASURED ring styles solid=%d dotted=%d smooth=%d\n", solidInk, dottedInk, smoothInk
        );
        check(smoothInk >= kMinRingPixels,
              QStringLiteral("the smooth ring is still a visible circumference"));
        check(smoothInk < solidInk * 0.95f,
              QStringLiteral("the smooth ring has gaps (dashed, not solid)"));
        check(smoothInk > solidInk * 0.25f,
              QStringLiteral("and it is a dash, not the sparser dotted eraser"));
        check(smoothInk > dottedInk,
              QStringLiteral("the dashed smooth ring carries more ink than the dotted eraser"));
    }

    // [4] A ring below a screen pixel is a dot over the artwork, not a footprint.
    void aSubPixelRingDrawsNothing() {
        const QImage image = paintThroughThePointer(0.4f, kHardness, false);
        int ink = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                if (qAlpha(image.pixel(x, y)) >= kInkAlpha)
                    ++ink;
            }
        }
        std::printf("MEASURED subpixel ink=%d\n", ink);
        check(ink == 0, QStringLiteral("a sub-pixel radius draws no ring at all"));
    }

    // THE REVIEW CAPTURES (AE_CURSOR_RING_SHOT=<dir>): the two states on one sheet, from the
    // same painter path the assertions above measure.
    void writesTheReviewCaptures() {
        const QByteArray dir = qgetenv("AE_CURSOR_RING_SHOT");
        if (dir.isEmpty())
            QSKIP("AE_CURSOR_RING_SHOT is not set: nothing to write");
        const QDir out(QString::fromLocal8Bit(dir));
        if (!out.exists() && !QDir().mkpath(out.path()))
            QFAIL("the capture directory could not be created");

        const int size = 360;
        const QPointF centre(size * 0.5, size * 0.5);
        const float radius = 90.0f;
        const float hardness = 0.5f;
        // One sheet, two cells: the footprint at rest (left) and the hard core while the dial
        // runs (right), over the viewport's own mid tone so the translucent ring reads.
        QImage sheet(size * 2, size, QImage::Format_ARGB32_Premultiplied);
        sheet.fill(QColor(38, 38, 44));
        {
            QPainter painter(&sheet);
            painter.setRenderHint(QPainter::Antialiasing);
            ctrl::paintBrushRing(painter, centre, radius, hardness, false);
            painter.setPen(QPen(QColor(80, 80, 90), 1.0));
            painter.drawLine(size, 0, size, size);
            ctrl::paintBrushRing(
                painter, centre + QPointF(size, 0.0), radius, hardness, true
            );
        }
        check(sheet.width() == size * 2, QStringLiteral("the review sheet is one canvas"));
        if (!sheet.save(out.filePath(QStringLiteral("brush-ring-states.png"))))
            QFAIL("the review capture could not be written");
        std::printf(
            "MEASURED wrote %s\n",
            qPrintable(out.filePath(QStringLiteral("brush-ring-states.png")))
        );
    }

    // The dial's core is radius * hardness, measured at a second hardness so the radius is
    // not a coincidence of one number.
    void theCoreRadiusIsRadiusTimesHardness() {
        const QImage image = paintThroughThePointer(kRadius, 0.25f, true);
        const int atQuarter = inkAt(image, kRadius * 0.25f);
        const int atHalf = inkAt(image, kRadius * kHardness);
        std::printf("MEASURED hard-0.25 quarter=%d half=%d\n", atQuarter, atHalf);
        check(atQuarter >= kMinRingPixels, QStringLiteral("the core sits at a quarter of the radius"));
        check(atHalf == 0, QStringLiteral("and nowhere else"));
    }
};

QTEST_MAIN(TestBrushRing)
#include "brush_ring.moc"
