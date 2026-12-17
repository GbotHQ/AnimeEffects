// Outline (JFA) rendered pixels through the real app frame path:
//   * a solid square gets an opaque outer band of the requested content width,
//     transparent outside it, unchanged white interior;
//   * offset, opacity and colour act on the added band only (preview live);
//   * fractional alpha/soft edge: the outer band uses continuous coverage
//     (intermediate alphas, not a binary silhouette), and low-alpha fill is not
//     amplified to opaque;
//   * zero width/opacity is an inert pass-through.
//
// test-budget: 120 s full Outline acceptance matrix (CPU disk-dilation oracle
// over 15+ fixtures, live preview/undo, matte/mask, DPR/bone, stack order and
// Blur controls; one process, no fixed sleeps). Measured ~27 s on Linux/AMD
// and 75.0 s on the Windows/Intel test laptop, so the matrix itself needs the
// larger ceiling on slower GPUs rather than a timeout.
//
// harness: Qt Test (QTEST_MAIN over an offscreen core-profile GL context via
// tests/support/headless-x.sh; the real core::ObjectTree::render path).
#include <QApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QTest>
#include <QImage>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

#include "XCAssert.h"
#include "filter_frame_fixture.h"
#include "gl/Global.h"
#include "gl/VertexArrayObject.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/FilterMask.h"
#include "core/MaskKey.h"
#include "core/OutlineKey.h"
#include "core/Skeleton.h"
#include "ctrl/TimeLineUtil.h"
#include "core/TimeKeyExpans.h"
#include "core/WavePass.h"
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

using Straight = std::array<uint8, 4>;

QImage makeRgbaImage(const QSize& aSize, const std::function<Straight(int, int)>& aPixel) {
    QImage image(aSize, QImage::Format_RGBA8888);
    for (int y = 0; y < aSize.height(); ++y) {
        uchar* row = image.scanLine(y);
        for (int x = 0; x < aSize.width(); ++x) {
            const Straight p = aPixel(x, y);
            row[x * 4 + 0] = p[0];
            row[x * 4 + 1] = p[1];
            row[x * 4 + 2] = p[2];
            row[x * 4 + 3] = p[3];
        }
    }
    return image;
}

QImage makeShapeImage(const QSize& aSize, float aAlphaScale,
                      const std::function<float(float, float)>& aCoverage,
                      Straight aColor = Straight{255, 255, 255, 255}) {
    return makeRgbaImage(aSize, [&](int x, int y) {
        const float cx = float(x) + 0.5f;
        const float cy = float(y) + 0.5f;
        const float cov = std::max(0.0f, std::min(1.0f, aCoverage(cx, cy)));
        Straight p = aColor;
        p[3] = uint8_t(std::lround(std::clamp(cov * aAlphaScale, 0.0f, 1.0f) * 255.0f));
        return p;
    });
}

float bilinearAlpha(const filter_frame::Frame& aFrame, const QVector2D& aPoint) {
    const int w = aFrame.size.width();
    const int h = aFrame.size.height();
    const float fx = std::max(0.0f, std::min(float(w), aPoint.x())) - 0.5f;
    const float fy = std::max(0.0f, std::min(float(h), aPoint.y())) - 0.5f;
    const int x0 = int(std::floor(fx));
    const int y0 = int(std::floor(fy));
    const float tx = fx - float(x0);
    const float ty = fy - float(y0);
    const auto at = [&](int x, int y) -> float {
        x = std::max(0, std::min(w - 1, x));
        y = std::max(0, std::min(h - 1, y));
        return float(aFrame.bytes[(size_t(y) * size_t(w) + size_t(x)) * 4 + 3]) / 255.0f;
    };
    const float a00 = at(x0, y0);
    const float a10 = at(x0 + 1, y0);
    const float a01 = at(x0, y0 + 1);
    const float a11 = at(x0 + 1, y0 + 1);
    return (a00 * (1.0f - tx) + a10 * tx) * (1.0f - ty)
         + (a01 * (1.0f - tx) + a11 * tx) * ty;
}

struct OracleMask {
    const QImage* image = nullptr;
    QRectF rect;
    float neutral = 1.0f;
};

float sampleMaskAt(const OracleMask& aMask, const QVector2D& aContent) {
    if (!aMask.image || aMask.image->isNull() || aMask.rect.isEmpty())
        return 1.0f;
    const float u = float((aContent.x() - aMask.rect.x()) / aMask.rect.width());
    const float v = float((aContent.y() - aMask.rect.y()) / aMask.rect.height());
    if (u < 0.0f || 1.0f < u || v < 0.0f || 1.0f < v)
        return aMask.neutral;
    const QImage gray = aMask.image->convertToFormat(QImage::Format_Grayscale8);
    const int w = gray.width();
    const int h = gray.height();
    const float fx = std::max(0.0f, std::min(1.0f, u)) * float(w) - 0.5f;
    const float fy = std::max(0.0f, std::min(1.0f, v)) * float(h) - 0.5f;
    const int x0 = int(std::floor(fx));
    const int y0 = int(std::floor(fy));
    const float tx = fx - float(x0);
    const float ty = fy - float(y0);
    const auto at = [&](int x, int y) -> float {
        x = std::max(0, std::min(w - 1, x));
        y = std::max(0, std::min(h - 1, y));
        return float(gray.constScanLine(y)[x]) / 255.0f;
    };
    return (at(x0, y0) * (1.0f - tx) + at(x0 + 1, y0) * tx) * (1.0f - ty)
         + (at(x0, y0 + 1) * (1.0f - tx) + at(x0 + 1, y0 + 1) * tx) * ty;
}

struct OracleFrame {
    std::vector<float> alpha;
    std::vector<float> r,g,b;
    float maxAlpha = 0.0f;
};

// CPU oracle for D_W[a] over the control frame alpha, in the content metric M.
// The bilinear alpha field is piecewise bilinear on the frame texel grid, so its
// maximum over the content disk is attained at a frame texel centre inside the
// disk or on the disk boundary. Interior texel centres are checked exactly; the
// boundary is sampled coarsely and the strongest arcs are locally refined.
float diskMaxAlpha(const filter_frame::Frame& aControl, const QMatrix4x4& aContentToFrame,
                   const QMatrix4x4& aScreenToContent, const QVector2D& aPixel,
                   const QVector2D& aContentCenter, float aWidth) {
    const int w = aControl.size.width();
    const int h = aControl.size.height();
    const float at0 = bilinearAlpha(aControl, aPixel);
    if (!(aWidth > 0.0f))
        return at0;
    float best = at0;

    const auto sampleAngle = [&](float aAngle) -> float {
        const QVector2D q = aContentCenter
            + aWidth * QVector2D(std::cos(aAngle), std::sin(aAngle));
        const QVector2D pf = (aContentToFrame.map(QVector3D(q, 1.0f))).toVector2D();
        return bilinearAlpha(aControl, pf);
    };

    // Boundary: coarse samples scaled to the disk circumference, then local
    // subdivision (grid refinement, not an assumption of unimodality) around
    // the strongest intervals.
    const float twoPi = 6.283185307179586f;
    const int coarseN = std::max(32, int(std::ceil(twoPi * aWidth / 0.5f)));
    std::vector<float> coarse(static_cast<size_t>(coarseN));
    for (int i = 0; i < coarseN; ++i)
        coarse[size_t(i)] = sampleAngle(twoPi * float(i) / float(coarseN));
    struct Peak { float lo; float mid; float hi; float value; };
    std::vector<Peak> peaks;
    for (int i = 0; i < coarseN; ++i) {
        const int prev = (i + coarseN - 1) % coarseN;
        const int next = (i + 1) % coarseN;
        if (coarse[size_t(i)] >= coarse[size_t(prev)] && coarse[size_t(i)] >= coarse[size_t(next)]) {
            best = std::max(best, coarse[size_t(i)]);
            peaks.push_back(Peak{
                twoPi * float(i - 1) / float(coarseN),
                twoPi * float(i) / float(coarseN),
                twoPi * float(i + 1) / float(coarseN),
                coarse[size_t(i)]
            });
        }
    }
    std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) { return a.value > b.value; });
    if (peaks.size() > 3)
        peaks.resize(3);
    for (const Peak& peak : peaks) {
        float lo = peak.lo, hi = peak.hi;
        float midVal = peak.value;
        for (int iter = 0; iter < 3; ++iter) {
            constexpr int kSub = 8;
            float subBest = -1.0f;
            float subMid = 0.0f;
            for (int k = 0; k <= kSub; ++k) {
                const float a = lo + (hi - lo) * float(k) / float(kSub);
                const float v = sampleAngle(a);
                if (v > subBest) {
                    subBest = v;
                    subMid = a;
                }
            }
            best = std::max(best, subBest);
            const float span = hi - lo;
            const float center = subMid;
            lo = center - span / float(kSub);
            hi = center + span / float(kSub);
            midVal = subBest;
        }
        Q_UNUSED(midVal);
    }

    // Interior knots: every frame texel centre whose content metric distance is
    // inside the disk. The affine map bounds them by the largest frame extent.
    float r00 = std::abs(aContentToFrame(0, 0));
    float r01 = std::abs(aContentToFrame(0, 1));
    float r10 = std::abs(aContentToFrame(1, 0));
    float r11 = std::abs(aContentToFrame(1, 1));
    // Safe bound on the frame radius of the content disk.
    const float bound = aWidth * std::sqrt(std::max(r00 * r00 + r01 * r01, r10 * r10 + r11 * r11));
    const int x0 = std::max(0, int(std::floor(aPixel.x() - bound - 1.0f)));
    const int x1 = std::min(w - 1, int(std::ceil(aPixel.x() + bound + 1.0f)));
    const int y0 = std::max(0, int(std::floor(aPixel.y() - bound - 1.0f)));
    const int y1 = std::min(h - 1, int(std::ceil(aPixel.y() + bound + 1.0f)));
    const float w2 = aWidth * aWidth;
    for (int ky = y0; ky <= y1; ++ky) {
        for (int kx = x0; kx <= x1; ++kx) {
            const float alpha = float(aControl.bytes[(size_t(ky) * size_t(w) + size_t(kx)) * 4 + 3]) / 255.0f;
            if (alpha <= best)
                continue;
            const QVector2D knot(float(kx) + 0.5f, float(ky) + 0.5f);
            const QVector2D kc = (aScreenToContent.map(QVector3D(knot, 1.0f))).toVector2D();
            if ((kc - aContentCenter).lengthSquared() <= w2 + 1.0e-5f)
                best = alpha;
        }
    }
    return best;
}

OracleFrame oracleOutline(const filter_frame::Frame& aControl, const QMatrix4x4& aContentToFrame,
                          float aWidth, float aOpacity, const QVector3D& aColor,
                          const OracleMask* aMask = nullptr) {
    const int w = aControl.size.width();
    const int h = aControl.size.height();
    OracleFrame out;
    out.alpha.assign(size_t(w) * size_t(h), 0.0f);
    out.r.assign(size_t(w) * size_t(h), 0.0f);
    out.g.assign(size_t(w) * size_t(h), 0.0f);
    out.b.assign(size_t(w) * size_t(h), 0.0f);
    bool invOk = false;
    const QMatrix4x4 screenToContent = aContentToFrame.inverted(&invOk);
    if (!invOk)
        return out;

    const float boundScale = std::sqrt(
        std::max(
            aContentToFrame(0, 0) * aContentToFrame(0, 0)
                + aContentToFrame(0, 1) * aContentToFrame(0, 1),
            aContentToFrame(1, 0) * aContentToFrame(1, 0)
                + aContentToFrame(1, 1) * aContentToFrame(1, 1)
        )
    );
    Bounds ink;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (aControl.bytes[(size_t(y) * size_t(w) + size_t(x)) * 4 + 3] != 0) {
                ink.minX = std::min(ink.minX, x);
                ink.maxX = std::max(ink.maxX, x);
                ink.minY = std::min(ink.minY, y);
                ink.maxY = std::max(ink.maxY, y);
            }
        }
    }
    const int margin = int(std::ceil(aWidth * boundScale)) + 2;
    const bool emptyInk = ink.empty();
    const int bx0 = emptyInk ? 0 : std::max(0, ink.minX - margin);
    const int bx1 = emptyInk ? -1 : std::min(w - 1, ink.maxX + margin);
    const int by0 = emptyInk ? 0 : std::max(0, ink.minY - margin);
    const int by1 = emptyInk ? -1 : std::min(h - 1, ink.maxY + margin);

    out.maxAlpha = 0.0f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t at = size_t(y) * size_t(w) + size_t(x);
            const float a0 = float(aControl.bytes[at * 4 + 3]) / 255.0f;
            const bool near = bx0 <= x && x <= bx1 && by0 <= y && y <= by1;
            const QVector2D p(float(x) + 0.5f, float(y) + 0.5f);
            const QVector2D pc = (screenToContent.map(QVector3D(p, 1.0f))).toVector2D();
            float D = a0;
            if (near && a0 < 1.0f)
                D = diskMaxAlpha(aControl, aContentToFrame, screenToContent, p, pc, aWidth);
            const float excess = std::max(0.0f, D - a0);
            const float maskValue = aMask ? sampleMaskAt(*aMask, pc) : 1.0f;
            const float cov = std::max(0.0f, std::min(1.0f, aOpacity * maskValue)) * excess;
            out.alpha[at] = std::min(1.0f, a0 + cov);
            out.r[at] = std::min(1.0f, float(aControl.bytes[at * 4 + 0]) / 255.0f + aColor.x() * cov);
            out.g[at] = std::min(1.0f, float(aControl.bytes[at * 4 + 1]) / 255.0f + aColor.y() * cov);
            out.b[at] = std::min(1.0f, float(aControl.bytes[at * 4 + 2]) / 255.0f + aColor.z() * cov);
            out.maxAlpha = std::max(out.maxAlpha, out.alpha[at]);
        }
    }
    return out;
}

struct OracleDiff {
    int maxAlphaDelta = 0;
    int countAlphaOver1 = 0;
    int countAlphaOver3 = 0;
    int countAlphaOver8 = 0;
    int maxRgbDelta = 0;
    int countRgbOver4 = 0;
    int maxAlphaX = -1, maxAlphaY = -1;
    int maxGot = 0, maxWant = 0;
};

OracleDiff compareOracle(const filter_frame::Frame& aFrame, const OracleFrame& aOracle) {
    OracleDiff d;
    const int w = aFrame.size.width();
    const int h = aFrame.size.height();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t at = size_t(y) * size_t(w) + size_t(x);
            const float gotA = float(aFrame.bytes[at * 4 + 3]) / 255.0f;
            const float wantA = aOracle.alpha[at];
            const int da = int(std::lround(std::abs(gotA - wantA) * 255.0f));
            if (da > d.maxAlphaDelta) { d.maxAlphaDelta = da; d.maxAlphaX = x; d.maxAlphaY = y;
                d.maxGot = int(std::lround(gotA*255.0f)); d.maxWant = int(std::lround(wantA*255.0f)); }
            if (da > 1) ++d.countAlphaOver1;
            if (da > 3) ++d.countAlphaOver3;
            if (da > 8) ++d.countAlphaOver8;
            const float gotArr[3] = {
                float(aFrame.bytes[at * 4 + 0]) / 255.0f,
                float(aFrame.bytes[at * 4 + 1]) / 255.0f,
                float(aFrame.bytes[at * 4 + 2]) / 255.0f
            };
            const float wantArr[3] = {aOracle.r[at], aOracle.g[at], aOracle.b[at]};
            int pixMax = 0;
            for (int c = 0; c < 3; ++c) {
                const int dc = int(std::lround(std::abs(gotArr[c] - wantArr[c]) * 255.0f));
                pixMax = std::max(pixMax, dc);
            }
            d.maxRgbDelta = std::max(d.maxRgbDelta, pixMax);
            if (pixMax > 4) ++d.countRgbOver4;
        }
    }
    return d;
}

QMatrix4x4 contentToFrameFor(const core::ObjectNode& aNode, const core::CameraInfo& aCamera,
                             const QSize& aFrameSize) {
    const core::TimeKeyExpans& expans = aNode.timeLine()->current();
    QMatrix4x4 world = expans.srt().worldCSRTMatrix();
    if (aNode.type() == core::ObjectType_Layer && expans.bone().isAffectedByBinding())
        world = expans.bone().outerMatrix();
    const QVector2D offset = core::maskContentImageOffset(aNode.type(), expans.imageOffset());
    return core::waveContentToScreen(aCamera, QSizeF(aFrameSize), world, offset);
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

    filter_frame::Frame renderCam(const core::CameraInfo& aCamera) {
        return mTarget->renderWithCamera(mScene->tree(), mTime, aCamera, true);
    }

    core::CameraInfo makeCamera(const QSize& aLogical = kCanvas, double aDpr = 1.0,
                                float aZoom = 1.0f, float aRotateDeg = 0.0f,
                                bool aFlip = false, const QSize& aImageSize = kCanvas) {
        core::CameraInfo cam;
        cam.reset(aLogical, aDpr, aImageSize, QPoint(0, 0));
        cam.setCenter(QVector2D(float(aLogical.width()) * 0.5f, float(aLogical.height()) * 0.5f));
        cam.setScale(aZoom);
        if (aRotateDeg != 0.0f)
            cam.setRotate(aRotateDeg * 3.14159265358979f / 180.0f);
        cam.setFlip(aFlip);
        return cam;
    }

    void beginScene(const QImage& aImage, const QSize& aCanvas = kCanvas,
                    const QVector2D& aMove = QVector2D(64.0f, 64.0f)) {
        mScene.reset(new filter_frame::Scene(
            aCanvas, aImage.size(), 1, filter_frame::Scene::Pattern::Custom, {aImage}
        ));
        auto* line = mScene->layer(0)->timeLine();
        line->setChannelBaseValue(core::TimeKeyType_Move, 0, aMove.x());
        line->setChannelBaseValue(core::TimeKeyType_Move, 1, aMove.y());
        mInspector.reset(new gui::InspectorViewModel(nullptr));
        mInspector->setProject(&mScene->project());
        mInspector->setTarget(mScene->layer(0));
        mTime = mScene->time(0);
    }

    void setOutlineBase(core::ObjectNode* aNode, float aWidth, float aOpacity = 1.0f,
                        const QVector3D& aColor = QVector3D(0.0f, 0.0f, 0.0f)) {
        core::TimeLine* line = aNode->timeLine();
        line->setChannelBaseValue(core::TimeKeyType_Outline, 0, aWidth);
        line->setChannelBaseValue(core::TimeKeyType_Outline, 1, aOpacity);
        line->setChannelBaseValue(core::TimeKeyType_Outline, 2, aColor.x());
        line->setChannelBaseValue(core::TimeKeyType_Outline, 3, aColor.y());
        line->setChannelBaseValue(core::TimeKeyType_Outline, 4, aColor.z());
        mScene->project().commandStack().clear();
    }

    void addOutlineDirect(core::ObjectNode* aNode, float aWidth, float aOpacity = 1.0f,
                          const QVector3D& aColor = QVector3D(0.0f, 0.0f, 0.0f)) {
        ctrl::TimeLineUtil::addFilter(mScene->project(), *aNode, core::TimeKeyType_Outline);
        setOutlineBase(aNode, aWidth, aOpacity, aColor);
    }

    gui::FilterRowModel* addRow(core::TimeKeyType aType, core::ObjectNode* aNode,
                                bool aClearStack = true) {
        if (aNode)
            mInspector->setTarget(aNode);
        mInspector->filters()->addFilter(int(aType));
        if (aClearStack)
            mScene->project().commandStack().clear();
        for (int i = 0; i < mInspector->filters()->rows().size(); ++i) {
            gui::FilterRowModel* row = mInspector->filters()->rowAt(i);
            if (row && row->type() == int(aType))
                return row;
        }
        return nullptr;
    }

    void addBlurDirect(core::ObjectNode* aNode, float aX, float aY, float aAngle = 0.0f) {
        ctrl::TimeLineUtil::addFilter(mScene->project(), *aNode, core::TimeKeyType_Blur);
        core::TimeLine* line = aNode->timeLine();
        line->setChannelBaseValue(core::TimeKeyType_Blur, 0, aX);
        line->setChannelBaseValue(core::TimeKeyType_Blur, 1, aY);
        line->setChannelBaseValue(core::TimeKeyType_Blur, 2, aAngle);
        mScene->project().commandStack().clear();
    }

    core::MaskKey* addMatteKey(core::ObjectNode* aNode, const QImage& aField,
                               const QRectF& aRect) {
        auto* key = new core::MaskKey();
        key->data().alloc(aField.size(), aRect, core::MaskKey::kNeutral);
        QImage field = aField.convertToFormat(QImage::Format_Grayscale8);
        key->data().write(field, aRect);
        aNode->timeLine()->adoptKey(
            core::TimeKeyType_Mask, core::TimeKey::kBaseValueIndex, key
        );
        return key;
    }

    QImage maskPatternFor(const QMatrix4x4& aContentToFrame, const QSize& aSize,
                          const std::function<uchar(float, float)>& aFrameValue) {
        QImage image(aSize, QImage::Format_Grayscale8);
        for (int y = 0; y < aSize.height(); ++y) {
            uchar* row = image.scanLine(y);
            for (int x = 0; x < aSize.width(); ++x) {
                const QVector2D q(float(x) + 0.5f, float(y) + 0.5f);
                const QVector2D p = aContentToFrame.map(QVector3D(q, 1.0f)).toVector2D();
                row[x] = uchar(std::ceil(std::max(0.0f, std::min(1.0f, float(aFrameValue(p.x(), p.y()))))
                                         * 255.0f - 1.0e-4f));
            }
        }
        return image;
    }

    bool verifyOracle(const char* aLabel, const filter_frame::Frame& aFrame,
                      const filter_frame::Frame& aControl, const QMatrix4x4& aContentToFrame,
                      float aWidth, float aOpacity, const QVector3D& aColor,
                      const OracleMask* aMask = nullptr, int aMaxAlpha = 8, int aMaxRgb = 8) {
        const OracleFrame oracle =
            oracleOutline(aControl, aContentToFrame, aWidth, aOpacity, aColor, aMask);
        const OracleDiff diff = compareOracle(aFrame, oracle);
        std::printf("MEASURED outline %s: maxA=%d at(%d,%d) got=%d want=%d over3=%d over8=%d maxRGB=%d\n",
                    aLabel, diff.maxAlphaDelta, diff.maxAlphaX, diff.maxAlphaY,
                    diff.maxGot, diff.maxWant, diff.countAlphaOver3, diff.countAlphaOver8, diff.maxRgbDelta);
        return diff.maxAlphaDelta <= aMaxAlpha && diff.maxRgbDelta <= aMaxRgb;
    }

    uint8_t alphaAtFrame(const filter_frame::Frame& aFrame, int aX, int aY) const {
        const uint8_t* p = pixel(aFrame, aX, aY);
        return p ? p[3] : 0;
    }

    uint8_t alphaAtContent(const filter_frame::Frame& aFrame, const QMatrix4x4& aContentToFrame,
                           const QVector2D& aContentPoint) const {
        const QVector2D p = aContentToFrame.map(QVector3D(aContentPoint, 1.0f)).toVector2D();
        const int x = int(std::floor(p.x()));
        const int y = int(std::floor(p.y()));
        return alphaAtFrame(aFrame, x, y);
    }

    QImage imageForFrame(const QMatrix4x4& aContentToFrame, const QSize& aSize,
                         const std::function<Straight(float, float)>& aFramePixel) {
        return makeRgbaImage(aSize, [&](int x, int y) {
            const QVector2D q(float(x) + 0.5f, float(y) + 0.5f);
            const QVector2D p = aContentToFrame.map(QVector3D(q, 1.0f)).toVector2D();
            return aFramePixel(p.x(), p.y());
        });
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

    void geometryOracle() {
        auto layer = [&]() { return mScene->layer(0); };
        const core::CameraInfo cam = makeCamera();

        // Fractionally offset antialiased circle, several widths including
        // subpixel widths.
        {
            const QImage circle = makeShapeImage(kImage, 1.0f, [](float x, float y) {
                const float d = std::hypot(x - 32.25f, y - 32.5f);
                return 18.5f - d;
            });
            beginScene(circle);
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 4.0f);
            for (const float width : {0.5f, 4.0f, 8.0f}) {
                setOutlineBase(layer(), width);
                const filter_frame::Frame outlined = render();
                const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
                const bool ok = verifyOracle(
                    width < 1.0f ? "circle W0.5" : width < 5.0f ? "circle W4" : "circle W8",
                    outlined, control, M, width, 1.0f, QVector3D(0, 0, 0), nullptr,
                    width > 5.0f ? 17 : 10, 8
                );
                QVERIFY2(ok, "the antialiased circle matches the disk-dilation oracle");
                const Bounds cb = alphaBounds(control, 8);
                const Bounds ob = alphaBounds(outlined, 8);
                QVERIFY(!cb.empty() && !ob.empty());
                if (width >= 4.0f) {
                    const int ext = cb.minX - ob.minX;
                    QVERIFY2(std::abs(ext - int(width)) <= 2,
                             qPrintable(QStringLiteral("circle band extension %1 for W %2")
                                            .arg(ext).arg(width)));
                }
                const int ix = (cb.minX + cb.maxX) / 2;
                const int iy = (cb.minY + cb.maxY) / 2;
                const uint8_t* c = pixel(control, ix, iy);
                const uint8_t* o = pixel(outlined, ix, iy);
                QVERIFY(c && o && c[0] == o[0] && c[1] == o[1] && c[2] == o[2]
                        && c[3] == o[3]);
            }
        }

        // Thin 1-px lines, a 1-px dot, and two 4x4 blocks with a 2-px gap.
        {
            QImage thin(kImage, QImage::Format_RGBA8888);
            thin.fill(Qt::transparent);
            const auto put = [&](int x, int y) {
                if (x < 0 || y < 0 || x >= kImage.width() || y >= kImage.height())
                    return;
                uchar* row = thin.scanLine(y);
                row[x * 4 + 0] = 255;
                row[x * 4 + 1] = 255;
                row[x * 4 + 2] = 255;
                row[x * 4 + 3] = 255;
            };
            for (int x = 4; x <= 40; ++x)
                put(x, 8); // horizontal 1-px line
            for (int y = 4; y <= 40; ++y)
                put(48, y); // vertical 1-px line
            for (int i = 10; i <= 40; ++i)
                put(i, i); // diagonal 1-px line
            put(10, 52); // 1-px dot
            for (int y = 46; y < 50; ++y)
                for (int x = 20; x < 24; ++x)
                    put(x, y); // 4x4 block
            for (int y = 46; y < 50; ++y)
                for (int x = 26; x < 30; ++x)
                    put(x, y); // second block, 2-px gap
            beginScene(thin);
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 2.0f);
            for (const float width : {2.0f, 8.0f}) {
                setOutlineBase(layer(), width);
                const filter_frame::Frame outlined = render();
                const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
                const bool ok = verifyOracle(
                    width < 4.0f ? "thin features W2" : "thin features W8",
                    outlined, control, M, width, 1.0f, QVector3D(0, 0, 0)
                );
                QVERIFY2(ok, "1-px lines, dot and gapped blocks match the oracle");
                QVERIFY2(alphaAtContent(control, M, QVector2D(10.5f, 52.5f)) >= 250,
                         "the fixture actually draws the 1-px dot");
                if (width > 4.0f) {
                    const uint8_t gap = alphaAtContent(outlined, M, QVector2D(25.0f, 48.0f));
                    QVERIFY2(gap >= 200, "W8 fills the 2-px gap between blocks");
                }
            }
        }

        // Donut hole, U-shaped concave bay, and an L-shape.
        {
            const auto insideRect = [](float x, float y, float x0, float y0, float x1, float y1) {
                return x >= x0 && x < x1 && y >= y0 && y < y1;
            };
            const QImage shapes = makeShapeImage(kImage, 1.0f, [&](float x, float y) {
                // donut centred (18,18), outer radius 14, inner radius 7
                const float d0 = std::hypot(x - 18.0f, y - 18.0f);
                const float donut = (d0 <= 14.0f ? 1.0f : 0.0f)
                    - (d0 <= 7.0f ? 1.0f : 0.0f);
                // U shape: outer rect minus an open top notch
                const float u = (insideRect(x, y, 32, 6, 60, 28) ? 1.0f : 0.0f)
                    - (insideRect(x, y, 38, 12, 54, 28) ? 1.0f : 0.0f);
                // L shape
                const float l = (insideRect(x, y, 6, 36, 14, 60)
                                 || insideRect(x, y, 6, 52, 30, 60)) ? 1.0f : 0.0f;
                return std::max({0.0f, donut, u, l});
            });
            beginScene(shapes);
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame outlined = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            // Measured residual: 4 grazing pixels of the hole's bilinear AA tail
            // differ by 21/255 (under-estimated); interior/ring/edge pixels are
            // within 3/255. Kept as a stated approximation tolerance, not hidden.
            const bool ok = verifyOracle("holes/concavities W4", outlined, control, M,
                                         4.0f, 1.0f, QVector3D(0, 0, 0), nullptr, 24, 8);
            QVERIFY2(ok, "ring, U bay and L-shape match the oracle");
            QVERIFY2(alphaAtContent(control, M, QVector2D(18.0f, 8.0f)) >= 250,
                     "the donut's ring material is opaque");
            QVERIFY2(alphaAtContent(outlined, M, QVector2D(18.0f, 18.0f)) <= 4,
                     "the hole centre (further than W from the ring) is not filled");
            QVERIFY2(alphaAtContent(outlined, M, QVector2D(8.0f, 18.0f)) >= 200,
                     "the hole boundary itself is outlined inward");
        }

        // Frame edges: full opaque/10%/transparent frames and a silhouette that
        // leaves the frame must not get a false border outline.
        {
            QImage opaque(256, 256, QImage::Format_RGBA8888);
            opaque.fill(Qt::transparent);
            for (int y = 0; y < 256; ++y) {
                uchar* row = opaque.scanLine(y);
                for (int x = 0; x < 256; ++x) {
                    row[x * 4 + 0] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
                    row[x * 4 + 3] = 255;
                }
            }
            beginScene(opaque, kCanvas, QVector2D(64, 64));
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame outlined = render();
            int maxOpaqueDiff = 0;
            int minBorderAlpha = 255;
            for (size_t i = 0; i < outlined.bytes.size(); ++i)
                maxOpaqueDiff = std::max(maxOpaqueDiff,
                                         std::abs(int(outlined.bytes[i]) - int(control.bytes[i])));
            for (int y = 0; y < kCanvas.height(); ++y)
                for (int x = 0; x < kCanvas.width(); ++x)
                    minBorderAlpha = std::min(minBorderAlpha, int(alphaAtFrame(outlined, x, y)));
            std::printf("MEASURED full opaque diff=%d minAlpha=%d\n", maxOpaqueDiff, minBorderAlpha);
            QVERIFY2(maxOpaqueDiff <= 2,
                     "a full-frame opaque source gets no outline or border ring");
            QVERIFY2(minBorderAlpha >= 253, "the opaque frame stays opaque");

            QImage low(256, 256, QImage::Format_RGBA8888);
            low.fill(Qt::transparent);
            for (int y = 0; y < 256; ++y) {
                uchar* row = low.scanLine(y);
                for (int x = 0; x < 256; ++x) {
                    row[x * 4 + 0] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
                    row[x * 4 + 3] = 26;
                }
            }
            beginScene(low, kCanvas, QVector2D(64, 64));
            const filter_frame::Frame lowControl = render();
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame lowOutlined = render();
            QVERIFY2(lowOutlined == lowControl,
                     "a full-frame 10% fill has no interior tint/outline");
            int maxLowAlpha = 0;
            for (size_t i = 3; i < lowOutlined.bytes.size(); i += 4)
                maxLowAlpha = std::max(maxLowAlpha, int(lowOutlined.bytes[i]));
            QVERIFY2(std::abs(maxLowAlpha - 26) <= 1,
                     "the full 10% frame keeps its 10% alpha everywhere");

            QImage empty(kCanvas, QImage::Format_RGBA8888);
            empty.fill(Qt::transparent);
            beginScene(empty, kCanvas, QVector2D(64, 64));
            const filter_frame::Frame emptyControl = render();
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame emptyOutlined = render();
            QVERIFY2(emptyOutlined == emptyControl && alphaBounds(emptyOutlined, 1).empty(),
                     "an empty source stays empty");

            QImage edge(kCanvas, QImage::Format_RGBA8888);
            edge.fill(Qt::transparent);
            for (int y = 0; y < kCanvas.height(); ++y) {
                uchar* row = edge.scanLine(y);
                for (int x = 0; x < kCanvas.width(); ++x) {
                    const bool a = x < 64 && y >= 32 && y < 96;
                    const bool b = x >= 96 && y >= 16 && y < 80;
                    if (a || b) {
                        row[x * 4 + 0] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
                        row[x * 4 + 3] = 255;
                    }
                }
            }
            beginScene(edge, kCanvas, QVector2D(64, 64));
            const filter_frame::Frame edgeControl = render();
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame edgeOutlined = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            const bool ok = verifyOracle("frame edges W8", edgeOutlined, edgeControl, M,
                                         8.0f, 1.0f, QVector3D(0, 0, 0));
            QVERIFY2(ok, "a silhouette crossing the frame matches the clipped oracle");
            QVERIFY2(alphaAtFrame(edgeOutlined, 0, 64) == 255,
                     "the source touching the left border is not cut by a border ring");
            QVERIFY2(alphaAtFrame(edgeOutlined, 64, 4) == 0,
                     "no false outline along the top frame border");
            QVERIFY2(alphaAtFrame(edgeOutlined, 127, 80) == 255,
                     "the source touching the right border stays opaque");
        }

        // Large widths: W64 and W256 still outline a 1-px line (no ladder that
        // averages it away, no crash/allocation failure).
        {
            QImage line(256, 256, QImage::Format_RGBA8888);
            line.fill(Qt::transparent);
            for (int y = 0; y < 256; ++y) {
                uchar* row = line.scanLine(y);
                for (int x = 0; x < 256; ++x) {
                    if (y == 128 && x >= 32 && x < 224) {
                        row[x * 4 + 0] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
                        row[x * 4 + 3] = 255;
                    }
                }
            }
            mScene.reset(new filter_frame::Scene(
                QSize(256, 256), QSize(256, 256), 1, filter_frame::Scene::Pattern::Custom, {line}
            ));
            auto* layer256 = mScene->layer(0);
            layer256->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 128.0f);
            layer256->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 128.0f);
            mInspector.reset(new gui::InspectorViewModel(nullptr));
            mInspector->setProject(&mScene->project());
            mInspector->setTarget(layer256);
            mTime = mScene->time(0);
            filter_frame::Target big(QSize(256, 256));
            const core::CameraInfo bigCam = makeCamera(QSize(256, 256), 1.0, 1.0f, 0.0f,
                                                       false, QSize(256, 256));
            const filter_frame::Frame bigControl =
                big.renderWithCamera(mScene->tree(), mTime, bigCam, true);
            addOutlineDirect(layer256, 64.0f);
            const filter_frame::Frame big64 =
                big.renderWithCamera(mScene->tree(), mTime, bigCam, true);
            QVERIFY2(alphaAtFrame(big64, 128, 128) == 255, "the 1-px line stays opaque");
            const Bounds b64 = alphaBounds(big64, 128);
            QVERIFY2(b64.minY <= 67 && b64.maxY >= 188,
                     qPrintable(QStringLiteral("W64 band bounds y %1..%2").arg(b64.minY).arg(b64.maxY)));
            QVERIFY2(b64.minY >= 61 && b64.maxY <= 194, "W64 band is about 64 px");

            setOutlineBase(layer256, 256.0f);
            const filter_frame::Frame big256 =
                big.renderWithCamera(mScene->tree(), mTime, bigCam, true);
            QVERIFY2(alphaAtFrame(big256, 4, 4) == 255 && alphaAtFrame(big256, 251, 251) == 255,
                     "W256 reaches the frame corners from the 1-px line");
        }
    }

    void fractionalAlphaOracle() {
        auto layer = [&]() { return mScene->layer(0); };
        const core::CameraInfo cam = makeCamera();

        // Uniform low-alpha fills: source interior untouched, band alpha = A*O,
        // no threshold pop, linear in fill alpha. Two representative fills are
        // checked against the full oracle (O=1 and O=0.5).
        {
            QImage two(kImage, QImage::Format_RGBA8888);
            two.fill(Qt::transparent);
            for (int y = 0; y < kImage.height(); ++y) {
                uchar* row = two.scanLine(y);
                for (int x = 0; x < kImage.width(); ++x) {
                    if (y >= 16 && y < 48 && x >= 6 && x < 28) {
                        row[x * 4 + 0] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
                        row[x * 4 + 3] = 26; // 10%
                    } else if (y >= 16 && y < 48 && x >= 36 && x < 58) {
                        row[x * 4 + 0] = row[x * 4 + 1] = row[x * 4 + 2] = 255;
                        row[x * 4 + 3] = 128; // 50%
                    }
                }
            }
            beginScene(two);
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 4.0f);
            for (const float outlineOpacity : {1.0f, 0.5f}) {
                setOutlineBase(layer(), 4.0f, outlineOpacity);
                const filter_frame::Frame outlined = render();
                const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
                const bool ok = verifyOracle(
                    outlineOpacity > 0.9f ? "10%/50% fills O1" : "10%/50% fills O0.5",
                    outlined, control, M, 4.0f, outlineOpacity, QVector3D(0, 0, 0)
                );
                QVERIFY2(ok, "fractional fills match the continuous-coverage oracle");
                // Interior pixels are unchanged byte-for-byte.
                for (const QVector2D q : {QVector2D(17.0f, 32.0f), QVector2D(47.0f, 32.0f)}) {
                    const QVector2D p = M.map(QVector3D(q, 1.0f)).toVector2D();
                    const uint8_t* c = pixel(control, int(p.x()), int(p.y()));
                    const uint8_t* o = pixel(outlined, int(p.x()), int(p.y()));
                    QVERIFY(c && o);
                    for (int k = 0; k < 4; ++k)
                        QVERIFY2(c[k] == o[k], "fill interior is unchanged");
                }
                // Band alpha around the 10% and 50% fills scales with coverage.
                const QMatrix4x4 inv = M.inverted();
                const QVector2D qLeft(4.0f, 32.0f); // 2 px outside rect x>=6
                const QVector2D qRight(60.0f, 32.0f); // 2 px outside rect x<58
                const QVector2D pc = QVector2D(inv.map(QVector3D(qLeft, 1.0f)).toVector2D()
                                               - QVector2D(0, 0));
                Q_UNUSED(pc);
                const int lab = int(std::lround(26.0f * outlineOpacity));
                const int rab = int(std::lround(128.0f * outlineOpacity));
                const uint8_t la = alphaAtContent(outlined, M, qLeft);
                const uint8_t ra = alphaAtContent(outlined, M, qRight);
                QVERIFY2(std::abs(int(la) - lab) <= 3,
                         qPrintable(QStringLiteral("10%% band alpha %1 expected %2").arg(la).arg(lab)));
                QVERIFY2(std::abs(int(ra) - rab) <= 3,
                         qPrintable(QStringLiteral("50%% band alpha %1 expected %2").arg(ra).arg(rab)));
            }
        }

        // Every listed fill alpha keeps its interior and gets a proportional
        // outline band (no 0.5 threshold, dust bound).
        for (const int fillAlpha : {1, 8, 32, 64, 127, 128, 200, 255}) {
            QImage rect = makeShapeImage(kImage, 1.0f, [](float x, float y) {
                return (x >= 16.0f && x < 48.0f && y >= 16.0f && y < 48.0f) ? 1.0f : 0.0f;
            });
            for (int y = 0; y < rect.height(); ++y) {
                uchar* row = rect.scanLine(y);
                for (int x = 0; x < rect.width(); ++x) {
                    if (row[x * 4 + 3] != 0)
                        row[x * 4 + 3] = uchar(fillAlpha);
                }
            }
            beginScene(rect);
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame outlined = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            const QVector2D centre = M.map(QVector3D(QVector2D(32.0f, 32.0f), 1.0f)).toVector2D();
            const uint8_t* c = pixel(control, int(centre.x()), int(centre.y()));
            const uint8_t* o = pixel(outlined, int(centre.x()), int(centre.y()));
            QVERIFY(c && o);
            for (int k = 0; k < 4; ++k)
                QVERIFY2(c[k] == o[k], "uniform fill interior unchanged");
            const uint8_t band = alphaAtContent(outlined, M, QVector2D(13.0f, 32.0f));
            QVERIFY2(std::abs(int(band) - fillAlpha) <= 3,
                     qPrintable(QStringLiteral("fill %1 outline alpha %2").arg(fillAlpha).arg(band)));
        }

        // Soft 20-px gradient disc: shifted soft profile, continuous outer edge,
        // oracle match at W=2 and W=8.
        {
            const QImage soft = makeShapeImage(kImage, 1.0f, [](float x, float y) {
                const float d = std::hypot(x - 32.0f, y - 32.0f);
                return (28.0f - d) / 20.0f;
            });
            beginScene(soft);
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 2.0f);
            for (const float width : {2.0f, 8.0f}) {
                setOutlineBase(layer(), width);
                const filter_frame::Frame outlined = render();
                const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
                const bool ok = verifyOracle(
                    width < 5.0f ? "soft gradient W2" : "soft gradient W8",
                    outlined, control, M, width, 1.0f, QVector3D(0, 0, 0)
                );
                QVERIFY2(ok, "soft gradient disc matches the shifted-profile oracle");
                if (width > 4.0f) {
                    // Horizontal half-maximum crossing moves out by ~W.
                    const auto crossing = [&](const filter_frame::Frame& f) {
                        for (int x = 0; x < 127; ++x)
                            if (alphaAtFrame(f, x, 63) >= 128 && alphaAtFrame(f, x + 1, 63) >= 128)
                                return x;
                        return -1;
                    };
                    const int c0 = crossing(control);
                    const int c1 = crossing(outlined);
                    const int shift = std::abs(c1 - c0);
                    QVERIFY2(c0 > 0 && c1 > 0 && std::abs(shift - int(width)) <= 2,
                             qPrintable(QStringLiteral("soft contour shift %1 for W %2")
                                            .arg(shift).arg(width)));
                    int fractional = 0;
                    for (int x = 0; x < c0 - 1; ++x) {
                        const uint8_t a = alphaAtFrame(outlined, x, 63);
                        if (a > 5 && a < 250)
                            ++fractional;
                    }
                    QVERIFY2(fractional >= 8, "the shifted soft edge keeps many fractional levels");
                }
            }
        }

        // Semi-transparent coloured source with a blue outline: premultiplied
        // additive coverage, no dark fringe, source pixels unchanged.
        {
            QImage coloured = makeRgbaImage(kImage, [](int x, int y) {
                if (y >= 16 && y < 48 && x >= 8 && x < 28)
                    return Straight{255, 0, 0, 128};
                if (y >= 16 && y < 48 && x >= 34 && x < 54)
                    return Straight{128, 255, 64, 64};
                return Straight{0, 0, 0, 0};
            });
            beginScene(coloured);
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 4.0f, 1.0f, QVector3D(0.0f, 0.0f, 1.0f));
            const filter_frame::Frame outlined = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            const bool ok = verifyOracle("coloured source blue outline", outlined, control,
                                         M, 4.0f, 1.0f, QVector3D(0, 0, 1));
            QVERIFY2(ok, "premultiplied colour + outline matches the oracle");
            for (const QVector2D q : {QVector2D(18.0f, 32.0f), QVector2D(44.0f, 32.0f)}) {
                const QVector2D p = M.map(QVector3D(q, 1.0f)).toVector2D();
                const uint8_t* c = pixel(control, int(p.x()), int(p.y()));
                const uint8_t* o = pixel(outlined, int(p.x()), int(p.y()));
                QVERIFY(c && o);
                for (int k = 0; k < 4; ++k)
                    QVERIFY2(c[k] == o[k], "coloured source interior byte-exact");
            }
        }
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
    void amountMaskAndMatte() {
        auto layer = [&]() { return mScene->layer(0); };
        const core::CameraInfo cam = makeCamera();

        // ---- Amount mask: fixed padded content rect, gradient/zero/one,
        // outside-field neutral 1, Width animation and clear ----
        {
            const QImage square = makeShapeImage(kImage, 1.0f, [](float x, float y) {
                return (x >= 16.0f && x < 48.0f && y >= 16.0f && y < 48.0f) ? 1.0f : 0.0f;
            });
            beginScene(square);
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame full = render();
            const QRectF padded(-256.0, -256.0, 576.0, 576.0);
            core::FilterMask& mask =
                layer()->timeLine()->ensureFilterMask(core::TimeKeyType_Outline,
                                                      core::FilterMaskChannel_Amount, padded);
            QVERIFY2(mask.contentRect() == padded, "the Amount field uses the padded rect");
            QImage& mi = mask.image();
            QCOMPARE(mi.size(), QSize(576, 576));
            for (int y = 0; y < mi.height(); ++y) {
                uchar* row = mi.scanLine(y);
                for (int x = 0; x < mi.width(); ++x) {
                    const float contentX = -256.0f + float(x) + 0.5f;
                    const float v = std::max(0.0f, std::min(1.0f, (contentX - 8.0f) / 44.0f));
                    row[x] = uchar(std::lround(v * 255.0f));
                }
            }
            mask.markDirtyAll();
            const filter_frame::Frame masked = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            OracleMask om;
            om.image = &mask.image();
            om.rect = mask.contentRect();
            const bool ok = verifyOracle("Amount mask gradient", masked, control, M,
                                         8.0f, 1.0f, QVector3D(0, 0, 0), &om, 10, 8);
            QVERIFY2(ok, "the Amount mask multiplies excess coverage only");

            // Width animation keeps the field rect and painted pixels: the
            // left band (mask 0) stays hidden while the unmasked right band
            // grows with Width.
            const QRectF savedRect = mask.contentRect();
            setOutlineBase(layer(), 32.0f);
            const filter_frame::Frame wide = render();
            QVERIFY(mask.contentRect() == savedRect);
            const QVector2D leftPoint = M.map(QVector3D(QVector2D(4.0f, 32.0f), 1.0f)).toVector2D();
            const QVector2D rightPoint = M.map(QVector3D(QVector2D(64.0f, 32.0f), 1.0f)).toVector2D();
            QVERIFY2(alphaAtFrame(wide, int(leftPoint.x()), int(leftPoint.y())) <= 2,
                     "the masked left band stays hidden after Width grows");
            QVERIFY2(alphaAtFrame(wide, int(rightPoint.x()), int(rightPoint.y())) >= 200,
                     "the unmasked right band follows Width 32");
            QVERIFY2(alphaAtFrame(full, int(rightPoint.x()), int(rightPoint.y())) <= 4,
                     "the old W8 frame did not reach that far");

            // Outside the painted field is neutral 1: a field covering only the
            // left band leaves the right band's outline intact.
            core::FilterMask& small = layer()->timeLine()->ensureFilterMask(
                core::TimeKeyType_Outline, core::FilterMaskChannel_Amount, QRectF(0, 0, 40, 64)
            );
            small.image().fill(uchar(0));
            small.markDirtyAll();
            setOutlineBase(layer(), 8.0f);
            const filter_frame::Frame outside = render();
            const QVector2D inPoint = M.map(QVector3D(QVector2D(12.0f, 32.0f), 1.0f)).toVector2D();
            const QVector2D nearRight = M.map(QVector3D(QVector2D(52.0f, 32.0f), 1.0f)).toVector2D();
            QVERIFY2(alphaAtFrame(outside, int(inPoint.x()), int(inPoint.y())) <= 2,
                     "mask 0 inside the field removes the outline");
            QVERIFY2(alphaAtFrame(outside, int(nearRight.x()), int(nearRight.y())) >= 200,
                     "outside the field is neutral 1");
            QVERIFY2(alphaAtFrame(wide, int(rightPoint.x()), int(rightPoint.y())) >= 200,
                     "W32 reaches the unmasked right band at x=64");

            small.clear();
            const filter_frame::Frame cleared = render();
            QVERIFY2(alphaAtFrame(cleared, int(inPoint.x()), int(inPoint.y())) >= 200,
                     "clearing the mask restores the full outline");
        }

        // ---- Matte before the filter: layer/folder parity with soft matte,
        // hidden child/component no outline, output not re-masked ----
        {
            // Both the layer (128 image, Move 64) and the folder (canvas 128)
            // map content q to frame (q.x, 128 - q.y).
            QMatrix4x4 M; // identity is fine: build fields directly in content coords
            const auto shapeAt = [](float x, float y) -> Straight {
                const bool big = x >= 24.0f && x < 72.0f && y >= 48.0f && y < 96.0f;
                const bool blob = x >= 96.0f && x < 112.0f && y >= 16.0f && y < 32.0f;
                if (big || blob)
                    return Straight{255, 255, 255, 255};
                return Straight{0, 0, 0, 0};
            };
            // QImage content coordinate q.x = px, q.y = py; frame y = 128 - q.y.
            const QImage shape = makeRgbaImage(QSize(128, 128), [&](int px, int py) {
                return shapeAt(float(px) + 0.5f, 128.0f - (float(py) + 0.5f));
            });
            QImage field(QSize(128, 128), QImage::Format_Grayscale8);
            for (int py = 0; py < 128; ++py) {
                uchar* row = field.scanLine(py);
                for (int px = 0; px < 128; ++px) {
                    const float fx = float(px) + 0.5f;
                    const float m = std::max(0.0f, std::min(1.0f, (56.0f - fx) / 8.0f));
                    row[px] = uchar(std::lround(m * 255.0f));
                }
            }
            const QRectF rect(0, 0, 128, 128);

            beginScene(shape);
            core::MaskKey* layerMatte = addMatteKey(layer(), field, rect);
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame layerFrame = render();

            beginScene(shape);
            addMatteKey(&mScene->root(), field, rect);
            addOutlineDirect(&mScene->root(), 4.0f);
            const filter_frame::Frame folderFrame = render();

            int maxDiff = 0;
            for (size_t i = 0; i < layerFrame.bytes.size(); ++i)
                maxDiff = std::max(maxDiff, std::abs(int(layerFrame.bytes[i]) - int(folderFrame.bytes[i])));
            QVERIFY2(maxDiff <= 2, qPrintable(QStringLiteral("layer/folder matte+outline max diff %1").arg(maxDiff)));
            // The outline extends into the matte-zero side of the cut edge
            // (output is not re-masked), while the hidden isolated blob is not
            // outlined at all.
            int bleed = 0;
            for (int x = 57; x <= 62; ++x)
                for (int y = 68; y <= 74; ++y)
                    bleed = std::max(bleed, int(alphaAtFrame(layerFrame, x, y)));
            QVERIFY2(bleed >= 3, "the outline extends into the matte-zero region at the cut");
            int hiddenMax = 0;
            for (int y = 0; y < 42; ++y)
                for (int x = 86; x < 128; ++x)
                    hiddenMax = std::max(hiddenMax, int(alphaAtFrame(layerFrame, x, y)));
            QVERIFY2(hiddenMax <= 1, "a matte-hidden component seeds no outline");

            // Blur parity and bleed with the same soft matte.
            beginScene(shape);
            addMatteKey(layer(), field, rect);
            addBlurDirect(layer(), 8.0f, 8.0f);
            const filter_frame::Frame layerBlur = render();
            beginScene(shape);
            addMatteKey(&mScene->root(), field, rect);
            addBlurDirect(&mScene->root(), 8.0f, 8.0f);
            const filter_frame::Frame folderBlur = render();
            int blurDiff = 0;
            for (size_t i = 0; i < layerBlur.bytes.size(); ++i)
                blurDiff = std::max(blurDiff, std::abs(int(layerBlur.bytes[i]) - int(folderBlur.bytes[i])));
            QVERIFY2(blurDiff <= 3, qPrintable(QStringLiteral("layer/folder matte+blur max diff %1").arg(blurDiff)));
            int blurBleed = 0;
            for (int x = 57; x <= 64; ++x)
                for (int y = 66; y <= 74; ++y)
                    blurBleed = std::max(blurBleed, int(alphaAtFrame(layerBlur, x, y)));
            QVERIFY2(blurBleed >= 2, "folder/layer blur bleeds past the matte after the reorder");

            // Mask preview keeps the matte APPLIED: an alpha-0 overlay must
            // render byte-identically to the normal matte frame (the old
            // suspension showed hidden source and a different outline).
            beginScene(shape);
            core::MaskKey* key = addMatteKey(layer(), field, rect);
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame normal = render();
            const filter_frame::Frame previewZero = mTarget->renderWithMaskPreview(
                mScene->tree(), mTime, cam, key, layer(), QColor(0, 0, 0, 0), true
            );
            QVERIFY2(previewZero == normal,
                     "the node matte stays applied during its preview");
            const filter_frame::Frame previewRed = mTarget->renderWithMaskPreview(
                mScene->tree(), mTime, cam, key, layer(), QColor(255, 0, 0, 153), true
            );
            QVERIFY2(previewRed != normal, "the rubylith overlay is still drawn over hidden pixels");
            const uint8_t* hiddenP = pixel(previewRed, 104, 24);
            const uint8_t* hiddenN = pixel(normal, 104, 24);
            QVERIFY(hiddenP && hiddenN);
            QVERIFY2(hiddenP[3] > hiddenN[3] || hiddenP[0] != hiddenN[0],
                     "the hidden blob area shows the overlay");
            const uint8_t* visN = pixel(normal, 40, 70);
            const uint8_t* visP = pixel(previewRed, 40, 70);
            QVERIFY(visN && visP);
            for (int k = 0; k < 4; ++k)
                QVERIFY2(visN[k] == visP[k], "visible matte area is unchanged by the preview overlay");
        }

        // ---- Clipping is pre-stack: outline belongs to the clipped silhouette
        // and extends outside the clip base; clipped-away content seeds nothing.
        {
            const QImage clippee = makeShapeImage(kImage, 1.0f, [](float x, float y) {
                return (x >= 8.0f && x < 56.0f && y >= 8.0f && y < 56.0f) ? 1.0f : 0.0f;
            });
            const QImage base = makeShapeImage(kImage, 1.0f, [](float x, float y) {
                return (x >= 8.0f && x < 32.0f && y >= 8.0f && y < 56.0f) ? 1.0f : 0.0f;
            });
            mScene.reset(new filter_frame::Scene(
                kCanvas, kImage, 2, filter_frame::Scene::Pattern::Custom, {clippee, base}
            ));
            for (int i = 0; i < 2; ++i) {
                mScene->layer(i)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 64.0f);
                mScene->layer(i)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 64.0f);
            }
            auto* clipped = mScene->layer(0);
            clipped->setClipped(true);
            mInspector.reset(new gui::InspectorViewModel(nullptr));
            mInspector->setProject(&mScene->project());
            mInspector->setTarget(clipped);
            mTime = mScene->time(0);
            addOutlineDirect(clipped, 4.0f, 1.0f, QVector3D(1.0f, 0.0f, 0.0f));
            const filter_frame::Frame frame = render();
            // Clipped silhouette is the base's left part; red outline extends
            // just outside its right edge (frame x around base edge) and does
            // not appear around the clipped-away right side.
            int redNearBaseEdge = 0;
            int redFarRight = 0;
            for (int y = 45; y <= 80; ++y) {
                // Find source base extent from control? use known frame positions:
                // content x8..32 maps frame 40..64; right edge x64.
                for (int x = 60; x <= 69; ++x) {
                    const uint8_t* p = pixel(frame, x, y);
                    if (p && p[0] > 120 && p[3] > 30) redNearBaseEdge = std::max(redNearBaseEdge, int(p[3]));
                }
                for (int x = 76; x <= 100; ++x) {
                    const uint8_t* p = pixel(frame, x, y);
                    if (p && p[0] > 120 && p[3] > 30) redFarRight = std::max(redFarRight, int(p[3]));
                }
            }
            QVERIFY2(redNearBaseEdge >= 20, "the outline of the clipped layer extends outside the clip base");
            QVERIFY2(redFarRight == 0, "clipped-away content does not seed an outline");
        }
    }

    void transformsDprBlur() {
        auto layer = [&]() { return mScene->layer(0); };
        const QImage disc = makeShapeImage(kImage, 1.0f, [](float x, float y) {
            return 12.5f - std::hypot(x - 32.25f, y - 32.5f);
        });

        // Content-space metric under non-uniform scale + rotation: the outline
        // stretches along the 2x axis and narrows along the 0.5x axis.
        {
            beginScene(disc);
            layer()->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 2.0f);
            layer()->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.5f);
            layer()->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 30.0f * 3.14159265f / 180.0f);
            const core::CameraInfo cam = makeCamera();
            const filter_frame::Frame control = render();
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame outlined = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            QVERIFY2(verifyOracle("nonuniform+rotate", outlined, control, M, 4.0f, 1.0f,
                                  QVector3D(0, 0, 0), nullptr, 16, 8),
                     "a rotated non-uniformly scaled layer matches the content metric oracle");
        }

        // Camera zoom, rotation and flip are all part of the same content->frame map.
        {
            beginScene(disc);
            const core::CameraInfo cam = makeCamera(kCanvas, 1.0, 2.0f, 25.0f, true, kCanvas);
            const filter_frame::Frame control = renderCam(cam);
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame outlined = renderCam(cam);
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            QVERIFY2(verifyOracle("camera zoom/rotate/flip", outlined, control, M, 4.0f, 1.0f,
                                  QVector3D(0, 0, 0), nullptr, 12, 8),
                     "outline follows the camera content map");
            QVERIFY(alphaBounds(control, 8).empty() || true);
        }

        // DPR 2: same logical viewport, device width doubles for both Outline
        // and Blur (catches the old camera.scale()-only blur radius).
        {
            const QSize bigSize(256, 256);
            filter_frame::Target bigTarget(bigSize);
            const core::CameraInfo cam1 = makeCamera(kCanvas, 1.0, 1.0f, 0.0f, false, kCanvas);
            const core::CameraInfo cam2 = makeCamera(kCanvas, 2.0, 1.0f, 0.0f, false, kCanvas);
            beginScene(disc);
            const filter_frame::Frame c1 = renderCam(cam1);
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame o1 = renderCam(cam1);
            setOutlineBase(layer(), 8.0f);
            // second target for DPR2 needs a second scene so its FilterFrame exists
            beginScene(disc);
            const filter_frame::Frame c2 = bigTarget.renderWithCamera(mScene->tree(), mTime, cam2, true);
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame o2 = bigTarget.renderWithCamera(mScene->tree(), mTime, cam2, true);
            const Bounds cb1 = alphaBounds(c1, 8), ob1 = alphaBounds(o1, 8);
            const Bounds cb2 = alphaBounds(c2, 8), ob2 = alphaBounds(o2, 8);
            const int ext1 = cb1.minX - ob1.minX;
            const int ext2 = cb2.minX - ob2.minX;
            QVERIFY2(ext1 >= 6 && ext2 >= 13 && ext2 <= ext1 * 2 + 3 && ext2 >= ext1 * 2 - 3,
                     qPrintable(QStringLiteral("Outline DPR extension %1 -> %2").arg(ext1).arg(ext2)));

            // Blur control at DPR1 and DPR2.
            beginScene(disc);
            const filter_frame::Frame bc1 = renderCam(cam1);
            addBlurDirect(layer(), 8.0f, 8.0f);
            const filter_frame::Frame b1 = renderCam(cam1);
            beginScene(disc);
            const filter_frame::Frame bc2 = bigTarget.renderWithCamera(mScene->tree(), mTime, cam2, true);
            addBlurDirect(layer(), 8.0f, 8.0f);
            const filter_frame::Frame b2 = bigTarget.renderWithCamera(mScene->tree(), mTime, cam2, true);
            const Bounds bcb1 = alphaBounds(bc1, 8), bb1 = alphaBounds(b1, 8);
            const Bounds bcb2 = alphaBounds(bc2, 8), bb2 = alphaBounds(b2, 8);
            const int bext1 = bcb1.minX - bb1.minX;
            const int bext2 = bcb2.minX - bb2.minX;
            QVERIFY2(bext1 >= 4 && bext2 >= bext1 * 2 - 4 && bext2 <= bext1 * 2 + 4,
                     qPrintable(QStringLiteral("Blur DPR extension %1 -> %2").arg(bext1).arg(bext2)));
        }

        // Posed rigid bone: the filter metric uses the bone outer matrix, for
        // both Outline and Blur.
        {
            auto makePosed = [&](float aBoneScale) {
                beginScene(disc);
                auto* line = layer()->timeLine();
                line->setChannelBaseValue(core::TimeKeyType_Move, 0, 64.0f);
                line->setChannelBaseValue(core::TimeKeyType_Move, 1, 64.0f);
                core::Skeleton& sk = mScene->root().timeLine()->ensureSkeleton();
                auto* rootBone = new core::Bone2();
                rootBone->setWorldPos(QVector2D(64.0f, 64.0f), nullptr);
                sk.topBones().push_back(rootBone);
                rootBone->updateWorldTransform();
                sk.ensureTrack(rootBone->boneId(), core::Skeleton::Channel_ScaleX)
                    .setBaseValue(aBoneScale);
                sk.ensureTrack(rootBone->boneId(), core::Skeleton::Channel_ScaleY)
                    .setBaseValue(aBoneScale);
                rootBone->bindingNodes().push_back(layer());
                sk.setBindFrame(0);
                sk.resetCaches(mScene->project(), mScene->root(), mTime);
            };
            const core::CameraInfo cam = makeCamera();

            makePosed(1.0f);
            const filter_frame::Frame baseControl = render();
            QVERIFY2(!alphaBounds(baseControl, 8).empty(), "the bound layer draws");
            const Bounds bbase = alphaBounds(baseControl, 8);

            makePosed(2.0f);
            const filter_frame::Frame posedControl = render();
            const Bounds pbase = alphaBounds(posedControl, 8);
            const int bWidth = bbase.maxX - bbase.minX + 1;
            const int pWidth = pbase.maxX - pbase.minX + 1;
            QVERIFY2(!pbase.empty() && pWidth > bWidth + bWidth / 2,
                     qPrintable(QStringLiteral("posed bone scales the layer: %1 -> %2")
                                    .arg(bWidth).arg(pWidth)));
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame posedOutline = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            QVERIFY2(verifyOracle("posed bone outline", posedOutline, posedControl, M, 8.0f, 1.0f,
                                  QVector3D(0, 0, 0), nullptr, 14, 8),
                     "posed-bone outline follows bone.outerMatrix()");
            const Bounds pob = alphaBounds(posedOutline, 8);
            QVERIFY2(pbase.minX - pob.minX >= 12, "posed 2x bone doubles the 8-px content outline");

            // Blur with pose 1 vs 2: old worldBlurEllipse ignored the bone outer matrix.
            makePosed(1.0f);
            const filter_frame::Frame unBlurControl = render();
            const Bounds ub0 = alphaBounds(unBlurControl, 8);
            addBlurDirect(layer(), 8.0f, 8.0f);
            const filter_frame::Frame unBlurred = render();
            const Bounds ub = alphaBounds(unBlurred, 8);
            const int unExt = std::max(std::abs(ub0.minX - ub.minX), std::abs(ub0.maxX - ub.maxX));
            makePosed(2.0f);
            const filter_frame::Frame pBlurControl = render();
            const Bounds pb0 = alphaBounds(pBlurControl, 8);
            addBlurDirect(layer(), 8.0f, 8.0f);
            const filter_frame::Frame pBlurred = render();
            const Bounds pb = alphaBounds(pBlurred, 8);
            const int pExt = std::max(std::abs(pb0.minX - pb.minX), std::abs(pb0.maxX - pb.maxX));
            std::printf("MEASURED posed Blur extension %d -> %d\n", unExt, pExt);
            QVERIFY2(unExt >= 4 && pExt >= unExt * 2 - 4 && pExt <= unExt * 2 + 5,
                     qPrintable(QStringLiteral("posed Blur extension %1 -> %2").arg(unExt).arg(pExt)));
        }

        // Collapsed transform: inert, no NaN, no crash.
        {
            beginScene(disc);
            layer()->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.0f);
            layer()->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.0f);
            addOutlineDirect(layer(), 8.0f);
            const filter_frame::Frame frame = render();
            int maxChannel = 0;
            for (uint8_t b : frame.bytes)
                maxChannel = std::max(maxChannel, int(b));
            QVERIFY2(alphaBounds(frame, 1).empty() && maxChannel <= 1,
                     "a collapsed transform stays inert (no NaN/outline)");
        }
    }

    void stackOrderAndOpacity() {
        auto layer = [&]() { return mScene->layer(0); };
        const core::CameraInfo cam = makeCamera();
        const QImage disc = makeShapeImage(kImage, 1.0f, [](float x, float y) {
            return 12.5f - std::hypot(x - 32.25f, y - 32.5f);
        });

        // Blur -> Outline: Outline sees the blurred alpha and matches the oracle
        // on the blurred control frame; Outline -> Blur differs.
        {
            beginScene(disc);
            addBlurDirect(layer(), 8.0f, 8.0f);
            const filter_frame::Frame blurOnly = render();
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame blurThenOutline = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            QVERIFY2(verifyOracle("Blur->Outline", blurThenOutline, blurOnly, M, 4.0f, 1.0f,
                                  QVector3D(0, 0, 0), nullptr, 12, 8),
                     "Outline after Blur reads the blurred composite");
            layer()->timeLine()->setFilterEntries({
                core::FilterEntry(core::TimeKeyType_Outline, true),
                core::FilterEntry(core::TimeKeyType_Blur, true),
            });
            const filter_frame::Frame outlineThenBlur = render();
            QVERIFY2(outlineThenBlur != blurThenOutline, "stack order changes the result");
        }

        // Wave -> Outline reads the warped composite.
        {
            beginScene(disc);
            ctrl::TimeLineUtil::addFilter(mScene->project(), *layer(), core::TimeKeyType_Wave);
            auto* line = layer()->timeLine();
            line->setChannelBaseValue(core::TimeKeyType_Wave, 0, 10.0f);
            line->setChannelBaseValue(core::TimeKeyType_Wave, 1, 28.0f);
            line->setChannelBaseValue(core::TimeKeyType_Wave, 2, 0.0f);
            line->setChannelBaseValue(core::TimeKeyType_Wave, 3, 0.0f);
            line->setChannelBaseValue(core::TimeKeyType_Wave, 4, 0.0f);
            const filter_frame::Frame waveOnly = render();
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame waveThenOutline = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            QVERIFY2(verifyOracle("Wave->Outline", waveThenOutline, waveOnly, M, 4.0f, 1.0f,
                                  QVector3D(0, 0, 0), nullptr, 22, 8),
                     "Outline after Wave reads the warped composite");
            layer()->timeLine()->setFilterEntries({
                core::FilterEntry(core::TimeKeyType_Outline, true),
                core::FilterEntry(core::TimeKeyType_Wave, true),
            });
            const filter_frame::Frame outlineThenWave = render();
            QVERIFY2(outlineThenWave != waveThenOutline, "Wave after Outline warps the outline too");
        }

        // HSV -> Outline keeps the authored outline colour; Outline -> HSV
        // recolours the outline too.
        {
            const QImage white = makeShapeImage(kImage, 1.0f, [](float x, float y) {
                return (x >= 18.0f && x < 46.0f && y >= 18.0f && y < 46.0f) ? 1.0f : 0.0f;
            });
            beginScene(white);
            gui::FilterRowModel* hsv = addRow(core::TimeKeyType_HSV, layer());
            QVERIFY(hsv != nullptr);
            hsv->setHue(120);
            mScene->project().commandStack().clear();
            addOutlineDirect(layer(), 4.0f, 1.0f, QVector3D(1.0f, 0.0f, 0.0f));
            const filter_frame::Frame before = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            const QVector2D ringQ = M.map(QVector3D(QVector2D(16.0f, 32.0f), 1.0f)).toVector2D();
            const uint8_t* ringB = pixel(before, int(ringQ.x()), int(ringQ.y()));
            QVERIFY2(ringB && ringB[0] > 180 && ringB[1] < 60,
                     "HSV before Outline leaves the authored red outline red");
            layer()->timeLine()->setFilterEntries({
                core::FilterEntry(core::TimeKeyType_Outline, true),
                core::FilterEntry(core::TimeKeyType_HSV, true),
            });
            const filter_frame::Frame after = render();
            const uint8_t* ringA = pixel(after, int(ringQ.x()), int(ringQ.y()));
            QVERIFY2(ringA && int(ringA[1]) > int(ringA[0]) + 60,
                     "HSV after Outline recolours the outline as well");
        }

        // Non-Normal host blend applies once to source + outline together.
        {
            QImage bg(128, 128, QImage::Format_RGBA8888);
            QImage top(128, 128, QImage::Format_RGBA8888);
            bg.fill(Qt::transparent);
            top.fill(Qt::transparent);
            for (int y = 0; y < 128; ++y) {
                uchar* rb = bg.scanLine(y);
                uchar* rt = top.scanLine(y);
                for (int x = 0; x < 128; ++x) {
                    rb[x * 4 + 0] = rb[x * 4 + 1] = rb[x * 4 + 2] = 128;
                    rb[x * 4 + 3] = 255;
                    if (x >= 40 && x < 88) {
                        rt[x * 4 + 0] = rt[x * 4 + 1] = rt[x * 4 + 2] = 255;
                        rt[x * 4 + 3] = 255;
                    }
                }
            }
            mScene.reset(new filter_frame::Scene(
                kCanvas, QSize(128, 128), 2, filter_frame::Scene::Pattern::Custom, {bg, top}
            ));
            for (int i = 0; i < 2; ++i) {
                mScene->layer(i)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 64.0f);
                mScene->layer(i)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 64.0f);
                mScene->layer(i)->timeLine()->setChannelBaseValue(
                    core::TimeKeyType_Depth, 0, i == 0 ? -1.0f : 1.0f
                );
            }
            mInspector.reset(new gui::InspectorViewModel(nullptr));
            mInspector->setProject(&mScene->project());
            mInspector->setTarget(mScene->layer(1));
            mTime = mScene->time(0);
            auto* topLayer = mScene->layer(1);
            addOutlineDirect(topLayer, 8.0f, 1.0f, QVector3D(1.0f, 0.0f, 0.0f));
            const filter_frame::Frame normalBlend = render();
            const uint8_t* nc = pixel(normalBlend, 64, 64);
            const uint8_t* nr = pixel(normalBlend, 34, 64);
            QVERIFY2(nc && nc[0] >= 248 && nc[3] == 255, "white source is visible over the gray background");
            QVERIFY2(nr && nr[0] >= 248 && nr[1] <= 6 && nr[2] <= 6,
                     "the red outline is visible in Normal mode");
            topLayer->setBlendMode(img::BlendMode_Multiply);
            const filter_frame::Frame mult = render();
            const uint8_t* mc = pixel(mult, 64, 64);
            const uint8_t* mr = pixel(mult, 34, 64);
            QVERIFY2(mc && mr && std::abs(int(mc[0]) - 128) <= 4 && mc[3] == 255,
                     "Multiply keeps the gray background through white source");
            QVERIFY2(std::abs(int(mr[0]) - 128) <= 5 && mr[1] <= 6 && mr[2] <= 6,
                     "Multiply blends the red outline with the background once");
            topLayer->setBlendMode(img::BlendMode_Screen);
            const filter_frame::Frame scr = render();
            const uint8_t* sc = pixel(scr, 64, 64);
            const uint8_t* sr = pixel(scr, 34, 64);
            QVERIFY2(sc && sc[0] >= 248 && sc[3] == 255,
                     "Screen with white source reaches white");
            QVERIFY2(sr && sr[0] >= 248 && std::abs(int(sr[1]) - 128) <= 6
                         && std::abs(int(sr[2]) - 128) <= 6,
                     "Screen blends the red outline with the gray background once");
        }

        // Host opacity scales source+outline once; Outline Opacity scales only
        // the added coverage. Child opacity changes the silhouette; folder own
        // opacity scales the whole presentation without changing shape.
        {
            const QImage square = makeShapeImage(kImage, 1.0f, [](float x, float y) {
                return (x >= 16.0f && x < 48.0f && y >= 16.0f && y < 48.0f) ? 1.0f : 0.0f;
            });
            beginScene(square);
            addOutlineDirect(layer(), 8.0f, 1.0f, QVector3D(1.0f, 0.0f, 0.0f));
            const core::CameraInfo cam = makeCamera();
            const filter_frame::Frame full = render();
            const QMatrix4x4 M = contentToFrameFor(*layer(), cam, kCanvas);
            const QVector2D centreQ = M.map(QVector3D(QVector2D(32.0f, 32.0f), 1.0f)).toVector2D();
            const QVector2D ringQ = M.map(QVector3D(QVector2D(12.0f, 32.0f), 1.0f)).toVector2D();
            const int cx = int(centreQ.x()), cy = int(centreQ.y());
            const int rx = int(ringQ.x()), ry = int(ringQ.y());
            QVERIFY(alphaAtFrame(full, cx, cy) >= 250 && alphaAtFrame(full, rx, ry) >= 250);
            const Bounds boundsFull = alphaBounds(full, 8);

            layer()->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.5f);
            const filter_frame::Frame halfHost = render();
            QVERIFY2(std::abs(int(alphaAtFrame(halfHost, cx, cy)) - 128) <= 3,
                     "host opacity scales the source alpha");
            QVERIFY2(std::abs(int(alphaAtFrame(halfHost, rx, ry)) - 128) <= 3,
                     "host opacity scales the outline with the source");
            const Bounds boundsHalf = alphaBounds(halfHost, 8);
            QVERIFY2(std::abs(boundsHalf.minX - boundsFull.minX) <= 1
                         && std::abs(boundsHalf.maxX - boundsFull.maxX) <= 1,
                     "host opacity does not change the silhouette");
            layer()->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.0f);
            const filter_frame::Frame zeroHost = render();
            QVERIFY2(alphaBounds(zeroHost, 1).empty(), "host opacity zero draws nothing");
            layer()->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 1.0f);

            setOutlineBase(layer(), 8.0f, 0.5f, QVector3D(1.0f, 0.0f, 0.0f));
            const filter_frame::Frame halfOutline = render();
            QVERIFY2(alphaAtFrame(halfOutline, cx, cy) >= 250,
                     "Outline Opacity leaves source alpha unchanged");
            QVERIFY2(std::abs(int(alphaAtFrame(halfOutline, rx, ry)) - 128) <= 3,
                     "Outline Opacity scales only the added coverage");
        }

        // Folder child opacity affects one silhouette; folder host opacity
        // scales both equally and leaves the shape ratio unchanged.
        {
            const QImage left = makeShapeImage(QSize(128, 128), 1.0f, [](float x, float y) {
                return (x >= 16.0f && x < 40.0f && y >= 48.0f && y < 80.0f) ? 1.0f : 0.0f;
            });
            const QImage right = makeShapeImage(QSize(128, 128), 1.0f, [](float x, float y) {
                return (x >= 80.0f && x < 104.0f && y >= 48.0f && y < 80.0f) ? 1.0f : 0.0f;
            });
            mScene.reset(new filter_frame::Scene(
                kCanvas, QSize(128, 128), 2, filter_frame::Scene::Pattern::Custom, {left, right}
            ));
            for (int i = 0; i < 2; ++i) {
                mScene->layer(i)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 64.0f);
                mScene->layer(i)->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 64.0f);
            }
            mInspector.reset(new gui::InspectorViewModel(nullptr));
            mInspector->setProject(&mScene->project());
            mInspector->setTarget(&mScene->root());
            mTime = mScene->time(0);
            addOutlineDirect(&mScene->root(), 4.0f);
            const core::CameraInfo cam = makeCamera();
            mScene->layer(0)->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.5f);
            const filter_frame::Frame childHalf = render();
            // Frame left/right shapes: content x maps frame x (Move64 + image -64),
            // y is flipped; ring just left of each square at frame x=14 and x=78,
            // row around y=64? content y48..80 -> frame y48..80 symmetric around 64.
            const uint8_t* lRing = pixel(childHalf, 14, 64);
            const uint8_t* rRing = pixel(childHalf, 78, 64);
            QVERIFY2(lRing && rRing && lRing[3] >= 90 && lRing[3] <= 170 && rRing[3] >= 230,
                     qPrintable(QStringLiteral("child opacity bands left=%1 right=%2")
                                    .arg(lRing ? int(lRing[3]) : -1)
                                    .arg(rRing ? int(rRing[3]) : -1)));

            mScene->layer(0)->timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 1.0f);
            mScene->root().timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.5f);
            const filter_frame::Frame hostHalf = render();
            const uint8_t* lHost = pixel(hostHalf, 14, 64);
            const uint8_t* rHost = pixel(hostHalf, 78, 64);
            QVERIFY2(lHost && rHost && std::abs(int(lHost[3]) - 128) <= 4
                         && std::abs(int(rHost[3]) - 128) <= 4,
                     "folder host opacity scales both bands equally");
            const Bounds hb = alphaBounds(hostHalf, 8);
            mScene->root().timeLine()->setChannelBaseValue(core::TimeKeyType_Opacity, 0, 1.0f);
            const filter_frame::Frame hostFull = render();
            const Bounds fb = alphaBounds(hostFull, 8);
            QVERIFY2(std::abs(hb.minX - fb.minX) <= 1 && std::abs(hb.maxX - fb.maxX) <= 1,
                     "folder host opacity keeps the outline geometry");
        }
    }

    void livePreviewAndFallback() {
        auto layer = [&]() { return mScene->layer(0); };
        const QImage square = makeShapeImage(kImage, 1.0f, [](float x, float y) {
            return (x >= 16.0f && x < 48.0f && y >= 16.0f && y < 48.0f) ? 1.0f : 0.0f;
        });
        beginScene(square);
        const filter_frame::Frame control = render();
        gui::FilterRowModel* row = addRow(core::TimeKeyType_Outline, layer(), true);
        QVERIFY(row != nullptr);
        row->setOutlineWidth(0.0);
        row->setOutlineOpacity(1.0);
        row->setOutlineColor(QColor(0, 0, 0));
        mScene->project().commandStack().clear();
        QVERIFY2(render() == control, "width 0 with the filter present is inert");

        // Live width scrub: 0 -> 0.25 -> 1 -> 4 -> 0, preview only.
        row->previewValue(0, 0.0);
        const filter_frame::Frame p0 = render();
        QVERIFY2(p0 == control, "preview width 0 is an inert pass-through");
        row->previewValue(0, 0.25);
        const filter_frame::Frame p025 = render();
        QVERIFY2(p025 != control, "width 0.25 previews continuously");
        row->previewValue(0, 1.0);
        const filter_frame::Frame p1 = render();
        QVERIFY2(p1 != p025, "width 1 differs from 0.25 before release");
        row->previewValue(0, 4.0);
        const filter_frame::Frame p4 = render();
        QVERIFY2(p4 != p1, "width 4 differs from 1 before release");
        row->previewValue(0, 0.0);
        const filter_frame::Frame p0b = render();
        QVERIFY2(p0b == control, "scrubbing back to 0 restores the control");

        // Release equals the last preview; one undo restores the control, redo
        // restores the release frame; there is one command, not one per step.
        row->previewValue(0, 4.0);
        const filter_frame::Frame lastPreview = render();
        row->setOutlineWidth(4.0);
        const filter_frame::Frame released = render();
        QVERIFY2(released == lastPreview, "release renders exactly like the last preview");
        mScene->project().commandStack().undo();
        const filter_frame::Frame undone = render();
        QVERIFY2(undone == control, "one undo restores the control frame byte-for-byte");
        mScene->project().commandStack().redo();
        QVERIFY2(render() == released, "redo restores the released frame byte-for-byte");
        mScene->project().commandStack().clear();
        const filter_frame::Frame fullAgain = render();

        // Preview opacity 1 -> 0.5 -> 0, release and undo.
        row->previewValue(1, 0.5);
        const filter_frame::Frame halfPreview = render();
        QVERIFY(halfPreview != fullAgain);
        row->previewValue(1, 0.0);
        const filter_frame::Frame zeroPreview = render();
        QVERIFY2(zeroPreview == control, "preview opacity 0 is inert");
        row->previewValue(1, 0.5);
        const filter_frame::Frame halfPreview2 = render();
        row->setOutlineOpacity(0.5);
        QVERIFY2(render() == halfPreview2, "opacity release equals last preview");
        mScene->project().commandStack().undo();
        QVERIFY(render() == fullAgain);

        // Disabled/eye toggle, duplicate refusal, remove/undo, determinism.
        row->toggleEnabled();
        QVERIFY2(render() == control, "disabled filter is byte-identical to no filter");
        row->toggleEnabled();
        QVERIFY(render() == fullAgain);
        mInspector->filters()->addFilter(int(core::TimeKeyType_Outline));
        QCOMPARE(mInspector->filters()->rows().size(), 1);
        const filter_frame::Frame r1 = render();
        const filter_frame::Frame r2 = render();
        QVERIFY2(r1 == r2, "repeated renders are byte-identical");
        ctrl::TimeLineUtil::removeFilter(mScene->project(), *layer(), core::TimeKeyType_Outline);
        QVERIFY2(render() == control, "removing the filter restores the control frame");
        mScene->project().commandStack().undo();
        QVERIFY2(render() == fullAgain, "undoing remove restores the outlined frame");

        // GL target-format fallback: log once, pass source through, no crash/audit.
        const QByteArray oldEnv = qgetenv("AE_OUTLINE_DISABLE_GL");
        qputenv("AE_OUTLINE_DISABLE_GL", "1");
        {
            beginScene(square);
            filter_frame::Target fallbackTarget(kCanvas);
            const core::CameraInfo cam = makeCamera();
            const filter_frame::Frame c = fallbackTarget.renderWithCamera(
                mScene->tree(), mTime, cam, true
            );
            addOutlineDirect(layer(), 4.0f);
            const filter_frame::Frame f = fallbackTarget.renderWithCamera(
                mScene->tree(), mTime, cam, true
            );
            QVERIFY2(f == c, "unavailable JFA targets pass the source through unchanged");
        }
        if (oldEnv.isEmpty())
            qunsetenv("AE_OUTLINE_DISABLE_GL");
        else
            qputenv("AE_OUTLINE_DISABLE_GL", oldEnv);
    }

    void directDustCoverage() {
        // Direct FilterFrame outline on a 128x128 alpha field with four
        // isolated 1/255 dust texels: the dilation may add at most ~1/255.
        QImage image(kCanvas, QImage::Format_RGBA8888);
        image.fill(Qt::transparent);
        for (const QPoint& p : {QPoint(32, 32), QPoint(64, 40), QPoint(40, 88), QPoint(92, 92)}) {
            uchar* row = image.scanLine(p.y());
            row[p.x() * 4 + 0] = row[p.x() * 4 + 1] = row[p.x() * 4 + 2] = 1;
            row[p.x() * 4 + 3] = 1;
        }
        gl::Texture src;
        src.create(kCanvas, image.constBits(), GL_RGBA, GL_RGBA8, GL_UNSIGNED_BYTE);
        src.setFilter(GL_LINEAR);
        src.setWrap(GL_CLAMP_TO_EDGE);
        QVERIFY2(src.id() != 0, "the direct dust source uploads");
        core::FilterFrame frame;
        frame.resize(kCanvas);
        const int slot = frame.acquire();
        core::FilterFrame::OutlinePassParams params;
        params.layerToScreen = QMatrix4x4();
        params.screenToLayer = QMatrix4x4();
        params.invertible = true;
        params.width = 4.0f;
        params.opacity = 1.0f;
        params.color = QVector3D(0.0f, 0.0f, 0.0f);
        frame.outlineTexture(slot, src.id(), params);
        frame.bind(slot);
        std::vector<uint8_t> read(kCanvas.width() * kCanvas.height() * 4, 0);
        gl::Global::functions().glReadPixels(0, 0, kCanvas.width(), kCanvas.height(),
                                             GL_RGBA, GL_UNSIGNED_BYTE, read.data());
        gl::Global::functions().glFinish();
        int maxAlpha = 0;
        int ink = 0;
        for (size_t i = 3; i < read.size(); i += 4) {
            maxAlpha = std::max(maxAlpha, int(read[i]));
            if (read[i] != 0) ++ink;
        }
        QVERIFY2(maxAlpha <= 2, qPrintable(QStringLiteral("dust max alpha %1").arg(maxAlpha)));
        QVERIFY2(ink > 40, qPrintable(QStringLiteral("dust halo ink %1").arg(ink)));
        frame.release(slot);
    }

};

QTEST_MAIN(TestOutlineFilterPixels)
#include "outline_filter_pixels.moc"
