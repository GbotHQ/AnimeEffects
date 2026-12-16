// Outline (JFA) rendered pixels through the real app frame path:
//   * a solid square gets an opaque outer band of the requested content width,
//     transparent outside it, unchanged white interior;
//   * offset, opacity and colour act on the added band only (preview live);
//   * fractional alpha/soft edge: the outer band uses continuous coverage
//     (intermediate alphas, not a binary silhouette), and low-alpha fill is not
//     amplified to opaque;
//   * zero width/opacity is an inert pass-through.
//
// harness: Qt Test (QTEST_MAIN over an offscreen core-profile GL context via
// tests/support/headless-x.sh; the real core::ObjectTree::render path).
#include <QApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QTest>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

#include "XCAssert.h"
#include "filter_frame_fixture.h"
#include "gl/Global.h"
#include "gl/VertexArrayObject.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/ViaPoint.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorViewModel.h"

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace gui {
img::ResourceNode* ViaPoint::requireOneResource() { return nullptr; }
}

namespace {

constexpr QSize kCanvas(128, 128);
constexpr QSize kImage(64, 64);

struct Bounds {
    int minX = 1 << 20, minY = 1 << 20, maxX = -1, maxY = -1;
    bool empty() const { return maxX < minX || maxY < minY; }
};

Bounds alphaBounds(const filter_frame::Frame& aFrame, int aThreshold = 8) {
    Bounds b;
    for (int y = 0; y < aFrame.size.height(); ++y) {
        for (int x = 0; x < aFrame.size.width(); ++x) {
            const size_t at = (size_t(y) * size_t(aFrame.size.width()) + size_t(x)) * 4;
            if (aFrame.bytes[at + 3] >= aThreshold) {
                b.minX = std::min(b.minX, x);
                b.maxX = std::max(b.maxX, x);
                b.minY = std::min(b.minY, y);
                b.maxY = std::max(b.maxY, y);
            }
        }
    }
    return b;
}

const uint8_t* pixel(const filter_frame::Frame& aFrame, int aX, int aY) {
    if (aX < 0 || aY < 0 || aX >= aFrame.size.width() || aY >= aFrame.size.height())
        return nullptr;
    return &aFrame.bytes[(size_t(aY) * size_t(aFrame.size.width()) + size_t(aX)) * 4];
}

} // namespace

class TestOutlineFilterPixels: public QObject {
    Q_OBJECT

private:
    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
    std::unique_ptr<filter_frame::Scene> mScene;
    std::unique_ptr<gui::InspectorViewModel> mInspector;
    std::unique_ptr<filter_frame::Target> mTarget;
    core::TimeInfo mTime;

    filter_frame::Frame render() { return mTarget->render(mScene->tree(), mTime, kCanvas, true); }

    gui::FilterRowModel* addOutline() {
        mInspector->filters()->addFilter(int(core::TimeKeyType_Outline));
        mScene->project().commandStack().clear();
        for (int i = 0; i < mInspector->filters()->rows().size(); ++i) {
            gui::FilterRowModel* row = mInspector->filters()->rowAt(i);
            if (row && row->type() == int(core::TimeKeyType_Outline)) return row;
        }
        return nullptr;
    }

private slots:
    void initTestCase() {
        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        QSurfaceFormat::setDefaultFormat(format);
        mSurface.setFormat(format);
        mSurface.create();
        mContext.setFormat(format);
        QVERIFY2(mSurface.isValid(), "the offscreen surface is valid");
        QVERIFY2(mContext.create(), "a GL context is created");
        QVERIFY2(mContext.makeCurrent(&mSurface), "the GL context is current");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&mContext);
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "the GL functions initialize");
        gl::Global::setContext(mContext, mSurface);
        gl::Global::setFunctions(*funcs);
        mDefaultVao.reset(new gl::VertexArrayObject());
        mDefaultVao->bind();
        mTarget.reset(new filter_frame::Target(kCanvas));
    }

    void cleanupTestCase() {
        mInspector.reset();
        mTarget.reset();
        mScene.reset();
        mDefaultVao.reset();
        mContext.doneCurrent();
    }

    void solidSilhouetteOutline() {
        mScene.reset(new filter_frame::Scene(kCanvas, kImage, 1));
        mScene->layer(0)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 64.0f);
        mScene->layer(0)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 64.0f);
        mInspector.reset(new gui::InspectorViewModel(nullptr));
        mInspector->setProject(&mScene->project());
        mInspector->setTarget(mScene->layer(0));
        mTime = mScene->time(0);

        const filter_frame::Frame control = render();
        std::printf("current pos=%f,%f\n", mScene->layer(0)->timeLine()->current().srt().pos().x(),
                    mScene->layer(0)->timeLine()->current().srt().pos().y());
        const Bounds base = alphaBounds(control);
        std::printf("solid bounds: %d..%d x %d..%d\n", base.minX, base.maxX, base.minY, base.maxY);
        QVERIFY2(!base.empty(), "the fixture draws the solid layer");
        const int midX = (base.minX + base.maxX) / 2;
        const int midY = (base.minY + base.maxY) / 2;
        const uint8_t* inside = pixel(control, midX, midY);
        QVERIFY2(inside && inside[0] > 240 && inside[3] > 240, "the solid interior is white");

        gui::FilterRowModel* row = addOutline();
        QVERIFY2(row && row->kind() == QStringLiteral("outline"), "the Outline card opens");
        QVERIFY2(row->summary() == QStringLiteral("Outer · 8 content px · 100%"),
                 qPrintable(QStringLiteral("preset summary: %1").arg(row->summary())));

        // Default width 8: band extends past the source on every side.
        const filter_frame::Frame outlined = render();
        const Bounds with8 = alphaBounds(outlined);
        QVERIFY2(!with8.empty(), "the outlined frame has pixels");
        const int leftExt = base.minX - with8.minX;
        const int rightExt = with8.maxX - base.maxX;
        const int topExt = base.minY - with8.minY;
        const int bottomExt = with8.maxY - base.maxY;
        if (leftExt < 6 || rightExt < 6 || topExt < 6 || bottomExt < 6) {
            QFAIL(qPrintable(QStringLiteral("8 px outline extensions L%1 R%2 T%3 B%4")
                                 .arg(leftExt).arg(rightExt).arg(topExt).arg(bottomExt)));
        }
        QVERIFY2(leftExt <= 11 && rightExt <= 11 && topExt <= 11 && bottomExt <= 11,
                 "the band is about 8 px, not far wider");

        const uint8_t* ringLeft = pixel(outlined, base.minX - 4, midY);
        QVERIFY2(ringLeft && ringLeft[3] > 220 && ringLeft[0] < 35 && ringLeft[1] < 35
                     && ringLeft[2] < 35,
                 "4 px outside the silhouette is opaque black");
        const uint8_t* farLeft = pixel(outlined, base.minX - 12, midY);
        QVERIFY2(farLeft && farLeft[3] < 10, "12 px outside the silhouette stays transparent");
        const uint8_t* insideAfter = pixel(outlined, midX, midY);
        QVERIFY2(insideAfter && insideAfter[0] > 240 && insideAfter[1] > 240
                     && insideAfter[2] > 240 && insideAfter[3] > 240,
                 "the source interior is unchanged by the outer outline");

        // Live width scrub: preview changes the band before release.
        row->previewValue(0, 16.0);
        const filter_frame::Frame wider = render();
        const Bounds with16 = alphaBounds(wider);
        QVERIFY2(base.minX - with16.minX > leftExt + 4,
                 "previewing width 16 widens the band while dragging");
        const uint8_t* ring16 = pixel(wider, base.minX - 12, midY);
        QVERIFY2(ring16 && ring16[3] > 220 && ring16[0] < 35, "the 16 px band reaches 12 px out");
        row->previewValue(0, 8.0);

        // Opacity acts on the added band only; zero opacity is an inert pass-through.
        row->setOutlineOpacity(0.5);
        const filter_frame::Frame half = render();
        const uint8_t* halfRing = pixel(half, base.minX - 4, midY);
        QVERIFY2(halfRing && halfRing[3] > 90 && halfRing[3] < 170,
                 "50% opacity makes the band semi-transparent");
        const uint8_t* halfInside = pixel(half, midX, midY);
        QVERIFY2(halfInside && halfInside[0] > 240 && halfInside[3] > 240,
                 "opacity does not alter the source pixels");
        row->setOutlineOpacity(0.0);
        const filter_frame::Frame zeroOpacity = render();
        QVERIFY2(zeroOpacity == control, "zero opacity is a byte-identical pass-through");

        // Colour tints only the added coverage.
        row->setOutlineOpacity(1.0);
        row->setOutlineColor(QColor::fromRgbF(1.0f, 0.0f, 0.0f));
        const filter_frame::Frame red = render();
        const uint8_t* redRing = pixel(red, base.minX - 4, midY);
        QVERIFY2(redRing && redRing[0] > 220 && redRing[1] < 35 && redRing[2] < 35
                     && redRing[3] > 220,
                 "the red outline band is red and opaque");
        const uint8_t* redInside = pixel(red, midX, midY);
        QVERIFY2(redInside && redInside[0] > 240 && redInside[1] > 240 && redInside[2] > 240,
                 "the source interior remains white under a red outline");

        // Width 0 is inert too.
        row->setOutlineWidth(0.0);
        const filter_frame::Frame zeroWidth = render();
        QVERIFY2(zeroWidth == control, "zero width is a byte-identical pass-through");
    }

    void scaledTransformsAndFolderParity() {
        // Content-space width scales with the node transform and stretches under
        // non-uniform scale; a folder's outline wraps its whole composite.
        mScene.reset(new filter_frame::Scene(kCanvas, kImage, 1));
        auto* layer = mScene->layer(0);
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 64.0f);
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 64.0f);
        mInspector.reset(new gui::InspectorViewModel(nullptr));
        mInspector->setProject(&mScene->project());
        mInspector->setTarget(layer);
        mTime = mScene->time(0);

        const filter_frame::Frame control = render();
        const Bounds base = alphaBounds(control);
        QVERIFY2(!base.empty(), "the unscaled layer draws");
        gui::FilterRowModel* row = addOutline();
        QVERIFY(row != nullptr);

        // Uniform scale 1.5: a 64 px square becomes 96 px; width 8 -> 12 px.
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.5f);
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 1.5f);
        const filter_frame::Frame scaledOutline = render();
        const Bounds scaledBase = alphaBounds(control); // wrong document? use new base below
        Q_UNUSED(scaledBase);
        // Control without outline for the scaled document: temporarily disable.
        row->toggleEnabled();
        const filter_frame::Frame scaledControl = render();
        const Bounds sb = alphaBounds(scaledControl);
        QVERIFY2(!sb.empty(), "the scaled source draws");
        row->toggleEnabled();
        const filter_frame::Frame so = render();
        const Bounds sbounds = alphaBounds(so);
        const int extL = sb.minX - sbounds.minX;
        const int extR = sbounds.maxX - sb.maxX;
        QVERIFY2(extL >= 10 && extL <= 14 && extR >= 10 && extR <= 14,
                 qPrintable(QStringLiteral("1.5x scale maps 8 content px to ~12: L%1 R%2")
                                .arg(extL).arg(extR)));

        // Non-uniform scale: x extent doubles relative to y.
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.5f);
        layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.75f);
        row->toggleEnabled();
        const filter_frame::Frame anisoControl = render();
        const Bounds ab = alphaBounds(anisoControl);
        row->toggleEnabled();
        const filter_frame::Frame aniso = render();
        const Bounds abo = alphaBounds(aniso);
        const int ax = ab.minX - abo.minX;
        const int ay = ab.minY - abo.minY;
        QVERIFY2(ax >= 10 && ax <= 14 && ay >= 4 && ay <= 8,
                 qPrintable(QStringLiteral("non-uniform scale stretches content outline: X%1 Y%2")
                                .arg(ax).arg(ay)));

        // Folder parity: the same Outline on the root folder wraps the composite.
        mScene.reset(new filter_frame::Scene(kCanvas, kImage, 1));
        mScene->layer(0)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 64.0f);
        mScene->layer(0)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 64.0f);
        mInspector.reset(new gui::InspectorViewModel(nullptr));
        mInspector->setProject(&mScene->project());
        mInspector->setTarget(&mScene->root());
        mTime = mScene->time(0);
        const filter_frame::Frame folderControl = render();
        const Bounds fb = alphaBounds(folderControl);
        QVERIFY2(!fb.empty(), "the folder composite draws");
        gui::FilterRowModel* folderRow = addOutline();
        QVERIFY(folderRow != nullptr);
        const filter_frame::Frame folderOutlined = render();
        const Bounds fo = alphaBounds(folderOutlined);
        QVERIFY2(!fo.empty(), "the outlined folder has pixels");
        const int fl = fb.minX - fo.minX;
        const int fr = fo.maxX - fb.maxX;
        const int ft = fb.minY - fo.minY;
        const int fbm = fo.maxY - fb.maxY;
        QVERIFY2(fl >= 6 && fl <= 11 && fr >= 6 && fr <= 11 && ft >= 6 && ft <= 11
                     && fbm >= 6 && fbm <= 11,
                 qPrintable(QStringLiteral("folder outline extensions L%1 R%2 T%3 B%4")
                                .arg(fl).arg(fr).arg(ft).arg(fbm)));
        const int cx = (fb.minX + fb.maxX) / 2;
        const int cy = (fb.minY + fb.maxY) / 2;
        const uint8_t* corePixel = pixel(folderOutlined, cx, cy);
        QVERIFY2(corePixel && corePixel[0] > 240 && corePixel[1] > 240 && corePixel[2] > 240
                     && corePixel[3] > 240,
                 "the folder interior is unchanged");
    }

    void fractionalAlphaSoftEdge() {
        mScene.reset(new filter_frame::Scene(kCanvas, kImage, 1, filter_frame::Scene::Pattern::SoftEdge));
        mScene->layer(0)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 64.0f);
        mScene->layer(0)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 64.0f);
        mInspector.reset(new gui::InspectorViewModel(nullptr));
        mInspector->setProject(&mScene->project());
        mInspector->setTarget(mScene->layer(0));
        mTime = mScene->time(0);

        const filter_frame::Frame control = render();
        // Find the opaque interior edge and verify the source actually has a soft ramp.
        int midY = 64;
        int firstOpaque = -1;
        int firstNonZero = -1;
        int intermediateBefore = 0;
        for (int x = 0; x < kCanvas.width(); ++x) {
            const uint8_t* p = pixel(control, x, midY);
            if (!p) continue;
            if (p[3] > 0 && firstNonZero < 0) firstNonZero = x;
            if (p[3] >= 10 && p[3] <= 245) ++intermediateBefore;
            if (p[3] > 250) {
                firstOpaque = x;
                break;
            }
        }
        QVERIFY2(firstNonZero >= 0 && firstOpaque > firstNonZero + 4,
                 "the fixture renders a soft alpha ramp from transparent to opaque");
        QVERIFY2(intermediateBefore >= 4, "the source edge carries fractional alpha pixels");

        gui::FilterRowModel* row = addOutline();
        QVERIFY(row != nullptr);
        row->setOutlineWidth(8.0);
        row->setOutlineColor(QColor::fromRgbF(0.0f, 0.0f, 0.0f));
        const filter_frame::Frame outlined = render();

        const Bounds source = alphaBounds(control, 1);
        const Bounds result = alphaBounds(outlined, 1);
        QVERIFY2(source.minX - result.minX >= 3,
                 "the outline extends outside the soft silhouette");
        // The outer band is continuous, not a binary cropped silhouette: several
        // distinct intermediate alpha values appear along the scanline outside
        // the original support.
        int intermediateOutside = 0;
        bool sawFractionalOutside = false;
        for (int x = std::max(0, source.minX - 10); x < source.minX; ++x) {
            const uint8_t* p = pixel(outlined, x, midY);
            if (!p) continue;
            if (p[3] > 2 && p[3] < 252) {
                ++intermediateOutside;
                if (p[3] > 8 && p[3] < 200) sawFractionalOutside = true;
            }
        }
        QVERIFY2(sawFractionalOutside && intermediateOutside >= 3,
                 "the outline over a soft edge has fractional alpha coverage");
        // Far outside the width there is no halo.
        const uint8_t* beyond = pixel(outlined, source.minX - 12, midY);
        QVERIFY2(beyond && beyond[3] < 8, "the soft-edge outline stays bounded by its width");
        // Deep interior remains opaque white.
        const uint8_t* core = pixel(outlined, 64, midY);
        QVERIFY2(core && core[0] > 240 && core[1] > 240 && core[2] > 240 && core[3] > 240,
                 "the opaque interior is unchanged");
    }
};

QTEST_MAIN(TestOutlineFilterPixels)
#include "outline_filter_pixels.moc"
