// General local affine foundation (Stage 1).
//
// Covers the canonical runtime local affine (T(pos) * Linear2 A * T(centroid)
// with A = R(theta) * S(sx, sy) * Sh(k)), the Shear channel/storage/blender/
// format/Inspector/graph/timeline/clipboard path, the audit's pre-existing
// blockers (PropertyTrack base-value copy, clearCaches base targets, clipboard
// unknown-type guard) and SRT shear math/pivot/pick/render.
//
// harness: Qt Test (QApplication; offscreen, no window. The inspector QML
// model, clipboard and the offscreen GL render/pick gate need a
// QGuiApplication; the GL gate makes its own offscreen context).
#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QScopedPointer>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTest>
#include <QVector2D>
#include <QVersionNumber>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "XCAssert.h"
#include "XCReport.h"
#include "cmnd/BasicCommands.h"
#include "cmnd/Stack.h"
#include "core/AbstractCursor.h"
#include "core/CameraInfo.h"
#include "core/ChannelKey.h"
#include "core/ChannelSpec.h"
#include "core/ChannelTrack.h"
#include "core/BoneKeyUpdater.h"
#include "core/ClippingFrame.h"
#include "core/Constant.h"
#include "core/Deserializer.h"
#include "core/DestinationTexturizer.h"
#include "core/FolderNode.h"
#include "core/FormatVersion.h"
#include "core/ImageKey.h"
#include "core/KeyEasing.h"
#include "core/KeyProportional.h"
#include "core/LayerNode.h"
#include "core/Linear2.h"
#include "core/MoveKey.h"
#include "core/ObjectTree.h"
#include "core/Project.h"
#include "core/PropertyTrack.h"
#include "core/RenderInfo.h"
#include "core/RotateKey.h"
#include "core/SRTExpans.h"
#include "core/ScaleKey.h"
#include "core/ScenePicker.h"
#include "core/Serializer.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyPos.h"
#include "core/TimeKeyType.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
#include "core/FFDKey.h"
#include "core/FilterFrame.h"
#include "core/MeshKey.h"
#include "ctrl/Driver.h"
#include "ctrl/GraphEditor.h"
#include "ctrl/DriverResources.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/ProjectLoader.h"
#include "ctrl/ProjectSaver.h"
#include "ctrl/SRTEditor.h"
#include "ctrl/TimeLineEditor.h"
#include "ctrl/TreeActions.h"
#include "ctrl/UILogger.h"
#include "ctrl/graph/graph_Channel.h"
#include "ctrl/graph/graph_Curve.h"
#include "ctrl/proportional/prop_Keys.h"
#include "ctrl/srt/srt_ContentBounds.h"
#include "ctrl/srt/srt_MovePosition.h"
#include "ctrl/srt/srt_Symbol.h"
#include "ctrl/srt/srt_TargetRoots.h"
#include "ctrl/time/time_BodyModel.h"
#include "ctrl/TimeLineRow.h"
#include "gl/DeviceInfo.h"
#include "gl/Framebuffer.h"
#include "gl/Global.h"
#include "gl/Texture.h"
#include "gl/Util.h"
#include "gl/VertexArrayObject.h"
#include "gui/ViaPoint.h"
#include "gui/qml/InspectorRowModel.h"
#include "gui/qml/InspectorViewModel.h"
#include "gui/theme/Colors.h"
#include "gui/theme/Graph.h"
#include "gui/AudioPlaybackWidget.h"
#include "img/ResourceNode.h"
#include "util/Easing.h"
#include "util/IDSolver.h"
#include "util/IProgressReporter.h"
#include "util/Range.h"
#include "util/StreamReader.h"
#include "util/StreamWriter.h"
#include "util/TreeUtil.h"
#include "util/MathUtil.h"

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

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

bool nearf(float aLhs, float aRhs, float aEps = 1e-4f) {
    return std::fabs(aLhs - aRhs) <= aEps;
}

bool nearVec(const QVector2D& aLhs, const QVector2D& aRhs, float aEps = 0.01f) {
    return (aLhs - aRhs).length() <= aEps;
}

class TestAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return mFrame; }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
    void setFrame(int aFrame) { mFrame = core::Frame(aFrame); }

private:
    core::Frame mFrame;
};

class TestLogger: public ctrl::UILogger {
public:
    void pushLog(const QString&, ctrl::UILogType) override {}
};

class NullReporter: public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

class NullStyle: public ctrl::GraphicStyle {
public:
    QFont font() const override { return QFont(); }
    QRect boundingRect(const QString&) const override { return QRect(0, 0, 10, 10); }
    QIcon icon(const QString&) const override { return QIcon(); }
};

std::string serializeTimeline(const core::TimeLine& aLine) {
    std::ostringstream bytes;
    util::StreamWriter writer(bytes);
    core::Serializer out(writer);
    if (!aLine.serialize(out)) {
        return std::string();
    }
    return bytes.str();
}

bool deserializeTimeline(
    const std::string& aBytes, core::TimeLine& aLine, const QVersionNumber& aVersion
) {
    std::istringstream input(aBytes);
    util::LEStreamReader reader(input);
    util::IDSolver<void*> solver;
    NullReporter reporter;
    gl::DeviceInfo device;
    core::Deserializer in(
        reader, solver, aBytes.size() + 1, aVersion, device, reporter, 0
    );
    return aLine.deserialize(in);
}

// ---------------------------------------------------------------------------
// Offscreen GL helpers for the render/pick gate, matching scene_picker.
// ---------------------------------------------------------------------------
class ProbeGL {
public:
    bool init(QApplication& aApp) {
        QSurfaceFormat format;
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        format.setProfile(QSurfaceFormat::CoreProfile);
        mSurface.setFormat(format);
        mSurface.create();
        if (!mSurface.isValid()) {
            std::fprintf(stderr, "FATAL: offscreen surface could not be created\n");
            return false;
        }
        mContext.setFormat(format);
        if (!mContext.create()) {
            std::fprintf(stderr, "FATAL: OpenGL context could not be created offscreen\n");
            return false;
        }
        if (!mContext.makeCurrent(&mSurface)) {
            std::fprintf(stderr, "FATAL: offscreen context could not be made current\n");
            return false;
        }
        auto* functions = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&mContext);
        if (!functions || !functions->initializeOpenGLFunctions()) {
            std::fprintf(stderr, "FATAL: failed to get the core profile functions\n");
            return false;
        }
        gl::Global::setContext(mContext, mSurface);
        gl::Global::setFunctions(*functions);
        mDeviceInfo.load();
        gl::DeviceInfo::setInstance(&mDeviceInfo);
        mDefaultVao.reset(new gl::VertexArrayObject());
        mDefaultVao->bind();
        aApp.processEvents();
        return true;
    }

private:
    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    gl::DeviceInfo mDeviceInfo;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
};

class RenderTarget {
public:
    explicit RenderTarget(const QSize& aSize): mSize(aSize) {
        mClipping.reset(new core::ClippingFrame());
        mClipping->resize(aSize);
        mFilters.reset(new core::FilterFrame());
        mFilters->resize(aSize);
        mTexturizer.reset(new core::DestinationTexturizer());
        mTexturizer->resize(aSize);
        mTexture.reset(new gl::Texture());
        mTexture->create(aSize);
        mTexture->setFilter(GL_LINEAR, GL_LINEAR);
        mTexture->setWrap(GL_CLAMP_TO_EDGE);
        mFbo.reset(new gl::Framebuffer());
        mFbo->setColorAttachment(0, mTexture->id());
        XC_ASSERT(mFbo->isComplete());
    }

    std::vector<uint8_t> render(core::Project& aProject, ctrl::Driver& aDriver, int aFrame) {
        auto& ggl = gl::Global::functions();

        mClipping->clearTexture();
        mClipping->resetClippingId();
        mTexturizer->clearTexture();
        mFilters->clearAll();

        mFbo->bind();
        gl::Util::setViewportAsActualPixels(mSize);

        const QColor floor = theme::Colors::dark().recessed;
        gl::Util::clearColorBuffer(floor.redF(), floor.greenF(), floor.blueF(), 1.0f);
        gl::Util::resetRenderState();

        core::TimeInfo time = aProject.currentTimeInfo();
        time.frame = core::Frame(aFrame);

        core::CameraInfo camera;
        camera.setDevicePixelRatio(1.0);
        camera.setScreenSize(mSize);
        camera.setImageSize(aProject.attribute().imageSize());
        camera.setCenter(QVector2D(mSize.width() * 0.5f, mSize.height() * 0.5f));
        camera.setScale(1.0f);
        camera.setFlip(false);

        core::RenderInfo info;
        info.camera = camera;
        info.time = time;
        info.framebuffer = mFbo->id();
        info.dest = mTexture->id();
        info.isGrid = false;
        info.nonPosed = false;
        info.originMesh = false;
        info.clippingId = 0;
        info.clippingFrame = mClipping.data();
        info.destTexturizer = mTexturizer.data();
        info.filterFrame = mFilters.data();
        info.opacityScale = 1.0f;

        aDriver.renderGL(info, nullptr);
        ggl.glFinish();

        const int w = mSize.width();
        const int h = mSize.height();
        const size_t stride = size_t(w) * 4;
        std::vector<uint8_t> raw(stride * size_t(h), 0);
        ggl.glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
        mFbo->release();

        std::vector<uint8_t> topDown(raw.size(), 0);
        for (int y = 0; y < h; ++y) {
            std::memcpy(topDown.data() + size_t(y) * stride,
                        raw.data() + size_t(h - 1 - y) * stride, stride);
        }
        return topDown;
    }

private:
    QSize mSize;
    QScopedPointer<core::ClippingFrame> mClipping;
    QScopedPointer<core::FilterFrame> mFilters;
    QScopedPointer<core::DestinationTexturizer> mTexturizer;
    QScopedPointer<gl::Texture> mTexture;
    QScopedPointer<gl::Framebuffer> mFbo;
};

int countNonFloor(const std::vector<uint8_t>& aPixels, const QSize& aSize) {
    const QColor floor = theme::Colors::dark().recessed;
    int count = 0;
    for (int i = 0; i + 2 < int(aPixels.size()); i += 4) {
        if (aPixels[size_t(i)] != uint8_t(floor.red())
            || aPixels[size_t(i + 1)] != uint8_t(floor.green())
            || aPixels[size_t(i + 2)] != uint8_t(floor.blue())) {
            ++count;
        }
    }
    (void)aSize;
    return count;
}

// Minimal SRT fixture for shear pivot/matrix checks (mirrors srt_keys).
struct SrtFixture {
    TestAnimator animator;
    core::Project project;
    core::FolderNode* folder = nullptr;
    ctrl::SRTEditor* editor = nullptr;
    TestLogger logger;
    core::CameraInfo camera;
    core::AbstractCursor cursor;

    explicit SrtFixture(int aFrame = 10): project(QStringLiteral("transform_affine.anie"), animator, nullptr) {
        animator.setFrame(aFrame);
        camera.reset(QSize(800, 600), 1.0, QSize(800, 600), QPoint(0, 0));
        folder = new core::FolderNode(QStringLiteral("folder"));
        folder->setInitialRect(QRect(-100, -100, 200, 200));
        folder->setDefaultPosture(QVector2D(100.0f, 200.0f));
        editor = new ctrl::SRTEditor(project, logger);
    }
    ~SrtFixture() {
        delete editor;
        delete folder;
    }
};

} // namespace

class TestTransformAffine: public QObject {
    Q_OBJECT

    std::unique_ptr<ProbeGL> mProbe;

private slots:
    void initTestCase() {
        mProbe = std::make_unique<ProbeGL>();
        QVERIFY2(mProbe->init(*qobject_cast<QApplication*>(QCoreApplication::instance())),
                 "the offscreen GL context and gl::Global functions are ready");
    }

    void cleanupTestCase() {
        mProbe.reset();
    }

    // -----------------------------------------------------------------------
    // 1. Canonical Linear2 / composition / inverse / decomposition / guards.
    // -----------------------------------------------------------------------
    void linear2AffineMath() {
        using namespace core;

        // A = R(theta) * S(sx, sy) * Sh(k): check the closed form against the
        // explicit matrix product and the SRTExpans local matrix.
        const float theta = 0.6f;
        const QVector2D scale(1.5f, -0.75f); // negative sy: a reflection
        const float shear = 0.4f;
        const Linear2 A = Linear2::fromRotateScaleShear(theta, scale, shear);
        const Linear2 expected = Linear2::rotation(theta) * Linear2::scaling(scale) * Linear2::shear(shear);
        check(nearf(A.xx, expected.xx, 1e-6f) && nearf(A.xy, expected.xy, 1e-6f)
                  && nearf(A.yx, expected.yx, 1e-6f) && nearf(A.yy, expected.yy, 1e-6f),
              "fromRotateScaleShear equals R*S*Sh");

        SRTExpans expans;
        expans.setPos(QVector2D(12.0f, -4.0f));
        expans.setRotate(theta);
        expans.setScale(scale);
        expans.setShear(shear);
        expans.setCentroid(QVector2D(3.0f, -2.0f));
        const QMatrix4x4 local = expans.localCSRTMatrix();
        check(nearf(local(0, 0), A.xx, 1e-4f) && nearf(local(0, 1), A.xy, 1e-4f)
                  && nearf(local(1, 0), A.yx, 1e-4f) && nearf(local(1, 1), A.yy, 1e-4f),
              "localCSRTMatrix carries the canonical A");
        const QVector2D p(5.0f, 7.0f);
        const QVector2D mapped = local.map(QVector3D(p, 0.0f)).toVector2D();
        const QVector2D formula = QVector2D(12.0f, -4.0f) + A.map(p + QVector2D(3.0f, -2.0f));
        check(nearVec(mapped, formula, 1e-3f),
              "T(pos) * A * T(centroid) maps content points exactly like the formula");
        const Linear2 linear = expans.linear();
        check(nearf(linear.xx, A.xx, 1e-6f) && nearf(linear.xy, A.xy, 1e-6f)
                  && nearf(linear.yx, A.yx, 1e-6f) && nearf(linear.yy, A.yy, 1e-6f),
              "SRTExpans::linear() exposes the full A");

        // Inverse: invertible matrices including reflections and composition.
        const Linear2 product = A * Linear2::fromRotateScaleShear(-0.2f, QVector2D(0.8f, 2.0f), -0.3f);
        for (const Linear2& matrix : { A, product, Linear2(0.0f, 2.0f, 1.0f, 0.0f) }) {
            Linear2 inv;
            check(matrix.isInvertible(), "an invertible matrix passes the guard");
            check(matrix.inverted(inv), "invertible matrix inverts");
            const Linear2 id = matrix * inv;
            check(nearf(id.xx, 1.0f, 1e-4f) && nearf(id.xy, 0.0f, 1e-4f)
                      && nearf(id.yx, 0.0f, 1e-4f) && nearf(id.yy, 1.0f, 1e-4f),
                  "A * A^-1 is the identity");
        }

        // Relative guard: uniformly tiny remains invertible, ill-conditioned is refused.
        Linear2 small(1.0e-7f, 0.0f, 0.0f, 1.0e-7f);
        Linear2 inverse;
        check(small.isInvertible() && small.inverted(inverse), "relative guard accepts a uniformly tiny matrix");
        check(nearf(inverse.xx, 1.0e7f, 1.0f) && nearf(inverse.yy, 1.0e7f, 1.0f),
              "the tiny matrix inverse is A^-1");
        Linear2 nearSingular(1.0f, 0.0f, 0.0f, 1.0e-9f);
        check(!nearSingular.isInvertible() && !nearSingular.inverted(inverse),
              "relative guard rejects an ill-conditioned matrix");
        Linear2 zero(0.0f, 0.0f, 0.0f, 1.0f);
        check(!zero.isInvertible() && !zero.inverted(inverse), "a zero column is singular");
        Linear2 nonFinite(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 1.0f);
        check(!nonFinite.isInvertible() && !nonFinite.inverted(inverse), "a non-finite matrix is refused");

        // Double inverse helper (translation gesture's shared guard).
        double out[4] = {0, 0, 0, 0};
        check(invertLinear2(1.0e-7, 0.0, 0.0, 1.0e-7, out), "invertLinear2 uses the relative guard");
        check(nearf(float(out[0]), 1.0e7f, 1.0f), "invertLinear2 returns the double inverse");
        check(!invertLinear2(1.0, 0.0, 0.0, 1.0e-9, out), "invertLinear2 rejects ill-conditioned");

        // Canonical decomposition: sx > 0, signed sy (reflection), round trip.
        Linear2::Decomposition dec;
        check(A.decomposeCanonical(dec), "a reflection matrix decomposes canonically");
        check(dec.scale.x() > 0.0f, "canonical sx is positive");
        check(dec.scale.y() < 0.0f, "negative sy carries the reflection");
        const Linear2 recomposed = Linear2::compose(dec);
        check(nearf(recomposed.xx, A.xx, 1e-4f) && nearf(recomposed.xy, A.xy, 1e-4f)
                  && nearf(recomposed.yx, A.yx, 1e-4f) && nearf(recomposed.yy, A.yy, 1e-4f),
              "compose(decompose(A)) round-trips a reflection");
        check(!zero.decomposeCanonical(dec), "a singular matrix does not decompose");
        const Linear2 negativeX = Linear2::fromRotateScaleShear(0.2f, QVector2D(-2.0f, 3.0f), 0.15f);
        Linear2::Decomposition negDec;
        check(negativeX.decomposeCanonical(negDec), "negative sx decomposes canonically");
        check(negDec.scale.x() > 0.0f && negDec.scale.y() < 0.0f,
              "negative sx becomes positive sx + negative sy (reflection)");
        const Linear2 negBack = Linear2::compose(negDec);
        check(nearf(negBack.xx, negativeX.xx, 1e-4f) && nearf(negBack.xy, negativeX.xy, 1e-4f)
                  && nearf(negBack.yx, negativeX.yx, 1e-4f) && nearf(negBack.yy, negativeX.yy, 1e-4f),
              "negative-scale canonical form recomposes the same matrix");

        // Affine matrix4 inverse uses the same guard (pivot/world math).
        QMatrix4x4 affine = expans.localCSRTMatrix();
        QMatrix4x4 affineInv;
        check(invertAffineMatrix4(affine, affineInv), "an affine matrix4 inverts");
        const QMatrix4x4 identity = affine * affineInv;
        check(nearf(identity(0, 0), 1.0f, 1e-4f) && nearf(identity(0, 3), 0.0f, 1e-3f)
                  && nearf(identity(1, 1), 1.0f, 1e-4f) && nearf(identity(1, 3), 0.0f, 1e-3f),
              "M * M^-1 is identity for the affine 4x4");
        QMatrix4x4 singular = QMatrix4x4();
        singular.setColumn(0, QVector4D(0, 0, 0, 0));
        check(!invertAffineMatrix4(singular, affineInv), "singular affine matrix4 is refused");

        // Group affine identity: H * T(pos) * A * T(c) = T(H(pos)) * (H_lin A) * T(c).
        const Linear2 Hlin = Linear2::fromRotateScaleShear(-0.3f, QVector2D(0.9f, 1.4f), 0.5f);
        const QVector2D Ht(7.0f, -3.0f);
        const QVector2D pos(11.0f, -2.0f);
        const QVector2D c(1.5f, 2.5f);
        const QVector2D lhs = Ht + Hlin.map(pos + A.map(p + c));
        const QVector2D posPrime = Ht + Hlin.map(pos);
        const Linear2 APrime = Hlin * A;
        const QVector2D rhs = posPrime + APrime.map(p + c);
        check(nearVec(lhs, rhs, 1e-3f),
              "pos' = H(pos), A' = H_lin A, centroid unchanged composes as H * L");
    }

    // -----------------------------------------------------------------------
    // 2. Legacy shear==0 matrix path is bit-identical.
    // -----------------------------------------------------------------------
    void legacyIdentityMatrixExact() {
        core::SRTExpans expans;
        expans.setPos(QVector2D(100.0f, 200.0f));
        expans.setRotate(0.7f);
        expans.setScale(QVector2D(1.25f, 0.5f));
        expans.setShear(0.0f);
        expans.setCentroid(QVector2D(3.0f, -4.0f));

        QMatrix4x4 expectedSR;
        expectedSR.rotate(util::MathUtil::getDegreeFromRadian(0.7f), QVector3D(0.0f, 0.0f, 1.0f));
        expectedSR.scale(QVector3D(1.25f, 0.5f, 1.0f));
        const QMatrix4x4 actualSR = expans.localSRMatrix();
        auto sameBits = [](const QMatrix4x4& a, const QMatrix4x4& b) {
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 4; ++r) {
                    const float av = a(r, c);
                    const float bv = b(r, c);
                    if (std::memcmp(&av, &bv, sizeof(float)) != 0) return false;
                }
            }
            return true;
        };
        check(sameBits(actualSR, expectedSR),
              "shear==0 localSRMatrix takes the exact legacy two-call path bit-for-bit");
        const QMatrix4x4 staticSR = core::SRTExpans::getLocalSRMatrix(0.7f, QVector2D(1.25f, 0.5f), 0.0f);
        check(sameBits(staticSR, expectedSR),
              "static getLocalSRMatrix with shear==0 takes the same path");
        check(sameBits(staticSR, core::SRTExpans::getLocalSRMatrix(0.7f, QVector2D(1.25f, 0.5f))),
              "the two-argument overload is the same legacy path");

        QMatrix4x4 expectedSRT;
        expectedSRT.translate(QVector3D(100.0f, 200.0f, 0.0f));
        expectedSRT.rotate(util::MathUtil::getDegreeFromRadian(0.7f), QVector3D(0.0f, 0.0f, 1.0f));
        expectedSRT.scale(QVector3D(1.25f, 0.5f, 1.0f));
        check(sameBits(expans.localSRTMatrix(), expectedSRT),
              "shear==0 localSRTMatrix takes the legacy path bit-for-bit");
        QMatrix4x4 expectedCSRT = expectedSRT;
        expectedCSRT.translate(3.0f, -4.0f);
        check(sameBits(expans.localCSRTMatrix(), expectedCSRT),
              "shear==0 localCSRTMatrix takes the legacy path bit-for-bit");

        // An explicit Shear key sampling 0 also takes the legacy path: the
        // explicit-key frame and the no-key frame are byte-identical.
        TestAnimator animator;
        animator.setFrame(0);
        core::Project project(QStringLiteral("identity.anie"), animator, nullptr);
        auto* top = new core::FolderNode(QStringLiteral("top"));
        project.objectTree().grabTopNode(top);
        auto* node = new core::FolderNode(QStringLiteral("node"));
        top->children().pushBack(node);
        node->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 50.0f);
        node->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.3f);
        node->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.5f);
        node->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.75f);
        node->timeLine()->channelTrack(core::TimeKeyType_Shear, 0)->insertKey(0, 0.0f);
        core::TimeKeyBlender blender(project.objectTree());
        blender.updateCurrents(top, project.currentTimeInfo());

        core::SRTExpans withoutKey;
        withoutKey.setPos(QVector2D(50.0f, 0.0f));
        withoutKey.setRotate(0.3f);
        withoutKey.setScale(QVector2D(1.5f, 0.75f));
        check(sameBits(node->timeLine()->current().srt().localSRMatrix(), withoutKey.localSRMatrix())
                  && node->timeLine()->current().srt().shear() == 0.0f,
              "an explicit zero Shear key samples the legacy matrix bit-for-bit");
    }

    // -----------------------------------------------------------------------
    // 3. Shear channel metadata, storage and serialization/format.
    // -----------------------------------------------------------------------
    void shearChannelAndStorage() {
        using namespace core;
        check(propertyChannelCount(TimeKeyType_Shear) == 1, "Shear has one scalar channel");
        const ChannelSpec spec = channelSpec(TimeKeyType_Shear, 0);
        check(spec.valid && spec.graphable, "Shear channel 0 is a valid graphable channel");
        check(spec.interpolation == ChannelInterpolation::Eased, "Shear interpolates eased");
        check(spec.defaultValue == 0.0f, "Shear defaults to 0");
        check(std::isfinite(spec.minValue) && std::isfinite(spec.maxValue)
                  && spec.minValue < 0.0f && spec.maxValue > 0.0f,
              "Shear has a finite symmetric range");
        check(!channelSpec(TimeKeyType_Shear, 1).valid, "Shear has no second channel");
        check(easingComponentCount(TimeKeyType_Shear) == 1, "Shear has one graphable easing component");
        check(easingStorageCount(TimeKeyType_Shear) == 1, "Shear stores one easing param");
        check(TimeLine::storageModel(TimeKeyType_Shear) == TimeLine::StorageModel::ChannelTracks,
              "Shear is channel-track backed");
        check(TimeLine::getTimeKeyName(TimeKeyType_Shear) == QStringLiteral("Shear"),
              "Shear's serialized token is Shear");
        check(TimeLine::getTimeKeyType(QStringLiteral("Shear")) == TimeKeyType_Shear,
              "Shear round-trips through the token reader");
        check(TimeLine::getTimeKeyDisplayName(TimeKeyType_Shear) == QStringLiteral("Shear"),
              "Shear's display name is Shear");
        int scaleOrder = -1;
        int shearOrder = -1;
        for (int i = 0; i < TimeKeyType_TERM; ++i) {
            const TimeKeyType type = TimeLine::getTimeKeyTypeInOrderOfOperations(i);
            if (type == TimeKeyType_Scale) scaleOrder = i;
            if (type == TimeKeyType_Shear) shearOrder = i;
        }
        check(scaleOrder >= 0 && shearOrder == scaleOrder + 1,
              "Shear follows Scale in the timeline/graph order of operations");

        // Legacy layout/easing/proportional counts are frozen.
        check(propertyChannelCount(TimeKeyType_Move) == 4, "Move still has 4 channels");
        check(propertyChannelCount(TimeKeyType_Rotate) == 1, "Rotate still has 1 channel");
        check(propertyChannelCount(TimeKeyType_Scale) == 2, "Scale still has 2 channels");
        check(easingComponentCount(TimeKeyType_Move) == 2, "Move still has 2 easing components");
        check(easingComponentCount(TimeKeyType_Rotate) == 1, "Rotate still has 1 easing component");
        check(easingComponentCount(TimeKeyType_Scale) == 2, "Scale still has 2 easing components");
        check(KeyProportional::kMaxComponents == 5, "proportional capacity stays 5");

        // Property track default/hasAuthoredData.
        TimeLine line;
        PropertyTrack* shearProp = line.property(TimeKeyType_Shear);
        check(shearProp != nullptr && shearProp->type() == TimeKeyType_Shear,
              "every TimeLine owns a Shear PropertyTrack");
        check(shearProp->channelCount() == 1 && shearProp->channel(0) != nullptr,
              "the Shear property has one channel");
        check(line.channelBaseValue(TimeKeyType_Shear, 0) == 0.0f,
              "a fresh Shear base is 0");
        check(!shearProp->hasAuthoredData(), "an unauthored Shear is not authored data");
        check(!line.hasChannelKeys(TimeKeyType_Shear, 0), "a fresh Shear has no keys");
        check(line.isEmpty(TimeKeyType_Shear), "a fresh Shear property is empty (no keys/state)");
        line.setChannelBaseValue(TimeKeyType_Shear, 0, 0.25f);
        check(!line.canLinkFrame(TimeKeyType_Shear, 0),
              "a single-channel Shear has no Link/Separate property key");
        check(shearProp->hasAuthoredData(), "a non-zero Shear base is authored data");
        check(line.isEmpty(TimeKeyType_Shear),
              "a base-only Shear still has no explicit keys (isEmpty stays true)");
        check(line.channelBaseValue(TimeKeyType_Shear, 0) == 0.25f, "Shear base stores its value");

        // A float outside the finite range clamps to the channel range.
        line.setChannelBaseValue(TimeKeyType_Shear, 0, 1.0e12f);
        check(line.channelBaseValue(TimeKeyType_Shear, 0) == Constant::shearMax(),
              "Shear clamps to its finite maximum");

        // Authored shear keys: base, value/easing/linked/proportional ids round-trip.
        TimeLine authored;
        ChannelTrack& authoredTrack = *authored.channelTrack(TimeKeyType_Shear, 0);
        authoredTrack.setBaseValue(0.3f);
        util::Easing::Param custom;
        custom.type = util::Easing::Type_Custom;
        custom.range = util::Easing::Range_Out;
        custom.weight = 0.4f;
        custom.cubicBezier = {0.1f, 0.2f, 0.7f, 0.8f};
        ChannelKey& k0 = authoredTrack.insertKey(0, 0.1f, custom);
        k0.setLinked(false);
        ChannelKey& k5 = authoredTrack.insertKey(5, 0.5f);
        ChannelKey& k10 = authoredTrack.insertKey(10, 0.7f);
        KeyProportional state;
        state.leftId = k0.id();
        state.rightId = k10.id();
        state.timeValid = true;
        state.timeWeight = 0.375f;
        state.valueValid[0] = true;
        state.valueWeight[0] = 0.25f;
        k5.setProportionalState(state);
        const std::string bytes = serializeTimeline(authored);
        check(!bytes.empty(), "an authored Shear timeline serializes");
        check(bytes.find("Shear") != std::string::npos, "the 0.31 block writes a Shear TimeMap_ block");

        TimeLine loaded;
        check(deserializeTimeline(bytes, loaded, QVersionNumber(0, AE_PROJECT_FORMAT_MINOR_VERSION)),
              "the 0.31 Shear timeline deserializes");
        check(nearf(loaded.channelBaseValue(TimeKeyType_Shear, 0), 0.3f), "Shear base survives 0.31");
        const ChannelTrack* loadedTrack = loaded.channelTrack(TimeKeyType_Shear, 0);
        check(loadedTrack && loadedTrack->keyCount() == 3, "all three Shear keys survive 0.31");
        if (loadedTrack) {
            const ChannelKey* l0 = loadedTrack->keyAt(0);
            const ChannelKey* l5 = loadedTrack->keyAt(5);
            const ChannelKey* l10 = loadedTrack->keyAt(10);
            check(l0 && l5 && l10, "the Shear keys sit on their frames");
            if (l0 && l5 && l10) {
                check(nearf(l0->value(), 0.1f) && nearf(l5->value(), 0.5f) && nearf(l10->value(), 0.7f),
                      "Shear key values survive");
                check(l0->easing() == custom, "Shear key easing survives (including the cubic and range)");
                check(!l0->linked() && l5->linked(), "Shear linked bits survive");
                check(l0->id() == k0.id() && l5->id() == k5.id() && l10->id() == k10.id(),
                      "Shear stable ids survive");
                check(l5->isProportional() && l5->proportionalState()
                          && l5->proportionalState()->leftId == k0.id()
                          && l5->proportionalState()->rightId == k10.id()
                          && l5->proportionalState()->timeValid
                          && nearf(l5->proportionalState()->timeWeight, 0.375f)
                          && l5->proportionalState()->valueValid[0]
                          && nearf(l5->proportionalState()->valueWeight[0], 0.25f),
                      "Shear proportional state survives with the 5-entry layout");
            }
        }

        // No authored Shear -> no Shear block in the bytes.
        const std::string plainBytes = serializeTimeline(TimeLine());
        check(plainBytes.find("Shear") == std::string::npos,
              "a Timeline with no authored Shear omits the Shear block");
        TimeLine onlyRotate;
        onlyRotate.setChannelBaseValue(TimeKeyType_Rotate, 0, 0.5f);
        const std::string rotateBytes = serializeTimeline(onlyRotate);
        check(rotateBytes.find("Shear") == std::string::npos,
              "a 0.31 file without authored shear writes no Shear block");

        // A 0.30 file (no Shear block) loads with default 0 and no keys.
        TimeLine oldLoaded;
        check(deserializeTimeline(rotateBytes, oldLoaded, QVersionNumber(0, 30)),
              "a 0.30 timeline byte stream still loads");
        check(oldLoaded.property(TimeKeyType_Shear) != nullptr, "a 0.30 load allocates the Shear property");
        check(oldLoaded.channelBaseValue(TimeKeyType_Shear, 0) == 0.0f
                  && !oldLoaded.hasChannelKeys(TimeKeyType_Shear, 0),
              "a 0.30 load defaults Shear to base 0 and no keys");
        check(nearf(oldLoaded.channelBaseValue(TimeKeyType_Rotate, 0), 0.5f),
              "a 0.30 timeline's existing Rotate survives");

        // Malformed 0.31 Shear block (invalid component for a 1-channel property) is rejected.
        {
            std::ostringstream badBytes;
            util::StreamWriter writer(badBytes);
            Serializer out(writer);
            auto linePos = out.beginBlock({'T', 'i', 'm', 'e', 'L', 'i', 'n', 'e'});
            out.write(1);
            auto mapPos = out.beginBlock({'T', 'i', 'm', 'e', 'M', 'a', 'p', '_'});
            out.write(QStringLiteral("Shear"));
            out.write(true); // channel tracks
            out.write(2);    // channel count
            out.write(1);    // invalid component for Shear (only component 0 exists)
            out.endBlock(mapPos);
            out.endBlock(linePos);
            TimeLine bad;
            check(!deserializeTimeline(badBytes.str(), bad, QVersionNumber(0, AE_PROJECT_FORMAT_MINOR_VERSION)),
                  "a malformed 0.31 Shear channel component is rejected");
        }

        // Format version is 0.31 and a newer header is rejected cleanly by the
        // same header gate that makes a 0.30 reader reject a 0.31 file.
        check(AE_PROJECT_FORMAT_MINOR_VERSION == 31, "the format minor is 0.31");
        QTemporaryDir dir;
        check(dir.isValid(), "a temp dir exists for the header rejection check");
        {
            const QString path = dir.filePath(QStringLiteral("future.anie"));
            QFile file(path);
            check(file.open(QIODevice::WriteOnly), "a future-version header file opens");
            QByteArray header;
            header.append("ANIMFX", 6);
            header.append(char(0xff));
            header.append(char(0x00));
            auto appendLe32 = [&header](std::uint32_t aValue) {
                header.append(char(aValue & 0xff));
                header.append(char((aValue >> 8) & 0xff));
                header.append(char((aValue >> 16) & 0xff));
                header.append(char((aValue >> 24) & 0xff));
            };
            appendLe32(0);
            appendLe32(32); // newer than this build's 31
            header.append(QByteArray(16, '\0'));
            file.write(header);
            file.close();

            TestAnimator animator;
            core::Project project(QString(), animator, nullptr);
            NullReporter reporter;
            gl::DeviceInfo device;
            ctrl::ProjectLoader loader;
            check(!loader.load(path, project, device, reporter),
                  "a newer-minor file is refused at the header");
            const QString log = loader.log().join(QStringLiteral(" / "));
            check(log.contains(QStringLiteral("new version of AnimeEffects")),
                  "the header rejection names the new-version reason");
            check(log.contains(QStringLiteral("Failed to read header")),
                  "the header rejection happens before any body parse");
        }

        // A full 0.31 project save/load carries a Shear base value.
        {
            const QString path = dir.filePath(QStringLiteral("shear-project.anie"));
            TestAnimator animator;
            core::Project project(QString(), animator, nullptr);
            auto* top = new core::FolderNode(QStringLiteral("top"));
            project.objectTree().grabTopNode(top);
            auto* child = new core::FolderNode(QStringLiteral("child"));
            top->children().pushBack(child);
            child->timeLine()->setChannelBaseValue(TimeKeyType_Move, 0, 33.0f);
            child->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 0.375f);
            ctrl::ProjectSaver saver;
            check(saver.save(path, project), "a 0.31 project with shear saves");
            QFile file(path);
            check(file.open(QIODevice::ReadOnly), "the saved project opens");
            const QByteArray saved = file.readAll();
            file.close();
            auto readLe32 = [&saved](int aAt) {
                const auto* p = reinterpret_cast<const unsigned char*>(saved.constData() + aAt);
                return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8)
                    | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
            };
            check(readLe32(12) == 31, "the saved project header is format 0.31");

            TestAnimator loadAnimator;
            core::Project loadedProject(path, loadAnimator, nullptr);
            NullReporter reporter;
            gl::DeviceInfo device;
            device.vender = "test";
            device.renderer = "test";
            device.version = "5";
            device.maxTextureSize = 16384;
            device.maxRenderBufferSize = 16384;
            ctrl::ProjectLoader loader;
            check(loader.load(path, loadedProject, device, reporter),
                  "the 0.31 project with shear reloads");
            core::ObjectNode* loadedRoot = loadedProject.objectTree().topNode();
            core::ObjectNode* loadedChild = loadedRoot ? loadedRoot->children().front() : nullptr;
            check(loadedChild && loadedChild->timeLine(), "the child folder reloaded");
            if (loadedChild && loadedChild->timeLine()) {
                check(nearf(loadedChild->timeLine()->channelBaseValue(TimeKeyType_Move, 0), 33.0f),
                      "the child's Move base survives the 0.31 project round trip");
                check(nearf(loadedChild->timeLine()->channelBaseValue(TimeKeyType_Shear, 0), 0.375f),
                      "the child's Shear base survives the 0.31 project round trip");
            }
        }
    }

    // -----------------------------------------------------------------------
    // 4. Blender, cache flags, parent animation, bone updater.
    // -----------------------------------------------------------------------
    void shearBlenderAndCache() {
        using namespace core;
        TestAnimator animator;
        animator.setFrame(0);
        Project project(QStringLiteral("blender.anie"), animator, nullptr);
        auto* top = new FolderNode(QStringLiteral("top"));
        project.objectTree().grabTopNode(top);
        auto* parent = new FolderNode(QStringLiteral("parent"));
        top->children().pushBack(parent);
        auto* child = new FolderNode(QStringLiteral("child"));
        parent->children().pushBack(child);
        parent->timeLine()->setChannelBaseValue(TimeKeyType_Move, 0, 10.0f);
        parent->timeLine()->setChannelBaseValue(TimeKeyType_Move, 1, 20.0f);
        parent->timeLine()->setChannelBaseValue(TimeKeyType_Rotate, 0, 0.4f);
        parent->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 0, 1.5f);
        parent->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 1, 0.8f);
        parent->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 0.5f);
        child->timeLine()->setChannelBaseValue(TimeKeyType_Move, 0, 5.0f);
        child->timeLine()->setChannelBaseValue(TimeKeyType_Move, 1, 6.0f);

        TimeInfo time;
        time.frame = Frame(0);
        time.frameRange = util::Range(0, 10);
        time.fps = 24;
        TimeKeyBlender blender(project.objectTree());
        blender.updateCurrents(top, time);
        check(nearf(parent->timeLine()->current().srt().shear(), 0.5f),
              "the blender samples the Shear base value");
        const QVector2D parentPoint = parent->timeLine()->current().srt().localCSRTMatrix()
            .map(QVector3D(20.0f, 30.0f, 0.0f)).toVector2D();
        const Linear2 parentA = parent->timeLine()->current().srt().linear();
        const QVector2D expectedParentPoint =
            QVector2D(10.0f, 20.0f) + parentA.map(QVector2D(20.0f, 30.0f));
        check(nearVec(parentPoint, expectedParentPoint, 0.01f),
              "parent localCSRT includes Shear");

        // Parent's shear is inherited in the child's world matrix.
        const QVector2D childPoint = child->timeLine()->current().srt().worldCSRTMatrix()
            .map(QVector3D(1.0f, 1.0f, 0.0f)).toVector2D();
        const QVector2D expectedChildPoint =
            parent->timeLine()->current().srt().localCSRTMatrix()
                .map(QVector3D(5.0f + 1.0f, 6.0f + 1.0f, 0.0f)).toVector2D();
        check(nearVec(childPoint, expectedChildPoint, 0.02f),
              "a child inherits the parent's authored shear through the hierarchy");

        // Static getLocalSRMatrix also samples Shear.
        const QMatrix4x4 staticSR = TimeKeyBlender::getLocalSRMatrix(*parent, time);
        check(nearf(staticSR(0, 1), parent->timeLine()->current().srt().localSRMatrix()(0, 1), 1e-4f)
                  && nearf(staticSR(1, 1), parent->timeLine()->current().srt().localSRMatrix()(1, 1), 1e-4f),
              "TimeKeyBlender::getLocalSRMatrix samples Shear");

        // Animated parent Shear updates the child, and the Shear key cache is
        // part of the parent-cache validation.
        ChannelTrack& parentShear = *parent->timeLine()->channelTrack(TimeKeyType_Shear, 0);
        parentShear.insertKey(0, 0.0f);
        parentShear.insertKey(10, 1.0f);
        child->timeLine()->working().clearCaches();
        parent->timeLine()->working().clearCaches();
        time.frame = Frame(5);
        TimeKeyBlender::getWorldCSRTMatrix(*child, time);
        check(nearf(parent->timeLine()->working().srt().shear(), 0.5f),
              "an animated parent Shear samples at the playhead");
        const QVector2D animatedChildPoint = child->timeLine()->working().srt().worldCSRTMatrix()
            .map(QVector3D(1.0f, 1.0f, 0.0f)).toVector2D();
        const QMatrix4x4 expectedWorld = parent->timeLine()->working().srt().localCSRTMatrix();
        check(nearVec(animatedChildPoint, expectedWorld.map(QVector3D(6.0f, 7.0f, 0.0f)).toVector2D(), 0.02f),
              "the child's world matrix follows the animated parent Shear");

        // Simulate a stale parent cache that carries Move/Rotate/Scale for the
        // frame but NOT Shear: the child blend must re-blend the parent.
        parent->timeLine()->working().clearCaches();
        parent->timeLine()->working().setKeyCache(TimeKeyType_Move, Frame(5));
        parent->timeLine()->working().setKeyCache(TimeKeyType_Rotate, Frame(5));
        parent->timeLine()->working().setKeyCache(TimeKeyType_Scale, Frame(5));
        parent->timeLine()->working().srt().setShear(0.0f);
        child->timeLine()->working().clearCaches();
        TimeKeyBlender::getWorldCSRTMatrix(*child, time);
        check(nearf(parent->timeLine()->working().srt().shear(), 0.5f),
              "a parent cached without Shear is re-blended for the child");

        // Base shear edit: clearCaches(event) clears baseValueTargets too, and
        // updateCurrents picks the new base value.
        parent->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 0.25f);
        parentShear.removeKey(0);
        parentShear.removeKey(10);
        TimeLineEvent event;
        event.setType(TimeLineEvent::Type_ChangeKeyValue);
        event.pushBaseValueTarget(*parent, TimeKeyType_Shear);
        parent->timeLine()->working().setMasterCache(Frame(5));
        blender.clearCaches(event);
        check(!parent->timeLine()->working().hasMasterCache(Frame(5)),
              "clearCaches(event) clears a Shear base-value target's master cache");
        blender.updateCurrents(top, time);
        check(nearf(parent->timeLine()->current().srt().shear(), 0.25f),
              "a base Shear edit re-blends to the new value");
        check(keyAffectsToInfluenceMap(TimeKeyType_Shear),
              "BoneKeyUpdater treats Shear as affecting the influence map");
    }

    // -----------------------------------------------------------------------
    // 5. Graph/timeline lane/theme integration.
    // -----------------------------------------------------------------------
    void shearGraphTimelineAndTheme() {
        using namespace core;
        TestAnimator animator;
        animator.setFrame(0);
        Project project(QStringLiteral("graph.anie"), animator, nullptr);
        FolderNode node(QStringLiteral("node"));
        node.timeLine()->channelTrack(TimeKeyType_Shear, 0)->insertKey(0, 0.0f);
        node.timeLine()->channelTrack(TimeKeyType_Shear, 0)->insertKey(10, 2.0f);

        const QVector<ctrl::graph::Channel> channels =
            ctrl::graph::Channel::channelsOf(TimeKeyType_Shear);
        check(channels.size() == 1 && channels.first().type() == TimeKeyType_Shear
                  && channels.first().component() == 0,
              "Shear publishes one graph channel");
        check(ctrl::graph::Channel::componentCount(TimeKeyType_Shear) == 1,
              "Shear's graph component count is 1");
        check(ctrl::graph::Channel::graphableTypes().contains(TimeKeyType_Shear),
              "Shear appears in graphableTypes");
        check(channels.first().name() == QStringLiteral("Shear"),
              "the Shear channel is named Shear");
        check(channels.first().isInterpolated(), "the Shear channel is interpolated");

        // Curve sampling equals the real blender at a midpoint.
        TimeInfo time;
        time.frame = Frame(5);
        time.frameRange = util::Range(0, 10);
        time.fps = 24;
        TimeKeyBlender blender(node, false);
        blender.updateCurrents(&node, time);
        ctrl::graph::Curve curve(*node.timeLine(), channels.first());
        check(nearf(curve.sample(Frame(5)), node.timeLine()->current().srt().shear(), 1e-4f)
                  && nearf(curve.sample(Frame(5)), 1.0f, 1e-3f),
              "the Shear graph curve equals playback's blended value (midpoint 1.0)");

        // Channel::value/writeValue read/write the key.
        const QVector<const TimeKey*> keys = curve.keys();
        check(keys.size() == 2, "the Shear curve holds the two keys");
        if (keys.size() == 2) {
            check(nearf(channels.first().value(*keys.first()), 0.0f),
                  "Channel::value reads the Shear key");
            check(channels.first().writeValue(*const_cast<TimeKey*>(keys.first()), 0.5f),
                  "Channel::writeValue writes a ChannelKey");
            check(nearf(node.timeLine()->channelKey(TimeKeyType_Shear, 0, 0)->value(), 0.5f),
                  "the Shear key value is updated by the graph channel write");
        }

        // The GraphEditor's insert-key path handles a channel-tracked Shear
        // curve through the generic channel branch.
        {
            Project graphProject(QStringLiteral("graph-insert.anie"), animator, nullptr);
            FolderNode graphNode(QStringLiteral("graph-node"));
            ChannelTrack& graphTrack = *graphNode.timeLine()->channelTrack(TimeKeyType_Shear, 0);
            graphTrack.insertKey(0, 0.0f);
            graphTrack.insertKey(10, 2.0f);
            TestLogger graphLogger;
            ctrl::GraphEditor editor(graphProject, graphLogger);
            editor.setTargets({&graphNode});
            core::CameraInfo graphCamera;
            graphCamera.setScreenSize(QSize(800, 600));
            ctrl::graph::Scaler graphScale = editor.scale();
            graphScale.setRect(ctrl::GraphEditor::panelRect(graphCamera.screenSize()));
            const core::Frame insertFrame(5);
            const ctrl::graph::Curve graphCurve(
                *graphNode.timeLine(), ctrl::graph::Channel(TimeKeyType_Shear, 0)
            );
            const float insertValue = graphCurve.sample(insertFrame);
            const QPoint insertPoint(
                graphScale.pixelX(insertFrame), graphScale.pixelY(insertValue)
            );
            check(editor.insertKeyAt(graphCamera, insertPoint),
                  "the graph editor inserts a key on a Shear curve");
            const ChannelKey* inserted = graphNode.timeLine()->channelKey(TimeKeyType_Shear, 0, 5);
            check(inserted && nearf(inserted->value(), insertValue, 1e-3f),
                  "the inserted Shear key is seeded from the curve's played value");
            graphProject.commandStack().undo();
            check(!graphNode.timeLine()->hasChannelKey(TimeKeyType_Shear, 0, 5),
                  "one undo removes the graph-inserted Shear key");
            editor.setTargets({});
        }

        // Timeline lane/model and theme hue.
        check(node.timeLine()->channelLanes(TimeKeyType_Shear).size() == 1,
              "a keyed Shear property has one timeline lane");
        theme::Colors::activate(true, theme::kDefaultAccent);
        const theme::Colors& colors = theme::Colors::current();
        check(theme::keyTypeColor(colors, TimeKeyType_Shear) == colors.shearKey,
              "keyTypeColor maps Shear to the Shear token");
        check(colors.shearKey.isValid() && colors.shearKey != colors.baseKey,
              "the Shear key color is a distinct token");
        check(theme::Graph::from(colors).keyColor(TimeKeyType_Shear) == colors.shearKey,
              "the graph theme uses the Shear key hue");
        check(theme::Graph::from(colors).channelColor(TimeKeyType_Shear, 0) == colors.shearKey,
              "the Shear channel hue is the Shear token");

        ctrl::TimeLineRow row(
            &node, QRect(0, 0, 800, ctrl::TimeLineRow::kHeight), false, false
        );
        ctrl::time::Inks inks;
        const ctrl::time::Lines lines = ctrl::time::buildLines(
            QVector<ctrl::TimeLineRow>{ row }, QRect(0, 0, 800, 60), QRect(0, 0, 800, 60), inks
        );
        bool labelFound = false;
        for (const ctrl::time::Lane& lane : lines.lanes) {
            for (const ctrl::time::Label& label : lane.labels) {
                if (label.text == QStringLiteral("Shear")) {
                    labelFound = true;
                    check(label.ink.alpha() < 255 && label.ink.alpha() > 0,
                          "the Shear lane label uses the channel hue with its alpha");
                }
            }
        }
        check(labelFound, "the timeline lane model labels Shear");
    }

    // -----------------------------------------------------------------------
    // 6. Clipboard and duplicate/base-value fixes.
    // -----------------------------------------------------------------------
    void clipboardAndDuplicateFixes() {
        using namespace core;
        TestAnimator animator;
        animator.setFrame(5);
        Project project(QStringLiteral("clipboard.anie"), animator, nullptr);
        auto* top = new FolderNode(QStringLiteral("top"));
        project.objectTree().grabTopNode(top);
        auto* node = new FolderNode(QStringLiteral("node"));
        top->children().pushBack(node);

        // Shear key clipboard round trip through the real reader/paster.
        util::Easing::Param custom;
        custom.type = util::Easing::Type_Custom;
        custom.range = util::Easing::Range_Out;
        custom.weight = 0.7f;
        custom.cubicBezier = {0.2f, 0.1f, 0.8f, 0.9f};
        const QJsonObject easing = ctrl::TimeLineEditor::easingToJson(custom);
        QJsonObject shearKey;
        shearKey[QStringLiteral("Type")] = QStringLiteral("Shear");
        shearKey[QStringLiteral("Frame")] = 7;
        shearKey[QStringLiteral("Component")] = 0;
        shearKey[QStringLiteral("Value")] = 0.45;
        shearKey[QStringLiteral("Linked")] = false;
        shearKey[QStringLiteral("Proportional")] = false;
        shearKey[QStringLiteral("eType")] = easing[QStringLiteral("eType")];
        shearKey[QStringLiteral("eRange")] = easing[QStringLiteral("eRange")];
        shearKey[QStringLiteral("eWeight")] = easing[QStringLiteral("eWeight")];
        shearKey[QStringLiteral("eEasings")] = QJsonArray{easing};
        QJsonObject payload;
        payload[QStringLiteral("TargetsSize")] = 1;
        payload[QStringLiteral("Keys")] = QJsonArray{shearKey};
        QGuiApplication::clipboard()->setText(
            QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))
        );
        QList<TimeKey*> readKeys = ctrl::TimeLineEditor::getTypesFromCb(project.pointee(), node);
        check(readKeys.size() == 1, "the Shear clipboard payload reads one key");
        if (!readKeys.isEmpty()) {
            auto* key = dynamic_cast<ChannelKey*>(readKeys.first());
            check(key && key->type() == TimeKeyType_Shear && key->component() == 0,
                  "the clipboard key is a Shear channel key");
            if (key) {
                check(key->frame() == 7 && nearf(key->value(), 0.45f),
                      "the Shear key frame and value survive the clipboard");
                check(!key->linked(), "the Shear linked flag survives the clipboard");
                check(key->easing() == custom, "the Shear easing survives the clipboard");
            }
        }
        qDeleteAll(readKeys);

        // Paste onto the node, then undo removes it.
        QJsonObject pasteKey = shearKey;
        pasteKey[QStringLiteral("Frame")] = 3;
        QJsonObject pastePayload;
        pastePayload[QStringLiteral("TargetsSize")] = 1;
        pastePayload[QStringLiteral("Keys")] = QJsonArray{pasteKey};
        QGuiApplication::clipboard()->setText(
            QString::fromUtf8(QJsonDocument(pastePayload).toJson(QJsonDocument::Compact))
        );
        const QString pasteResult = ctrl::TimeLineEditor::pasteCbKeys(*node, project.pointee(), false);
        check(pasteResult.contains(QStringLiteral("Successfully pasted [1]")),
              "the Shear clipboard key pastes");
        const ChannelKey* pasted = node->timeLine()->channelKey(TimeKeyType_Shear, 0, 3);
        check(pasted && nearf(pasted->value(), 0.45f), "the pasted Shear key lands at its frame");
        project.commandStack().undo();
        check(!node->timeLine()->hasChannelKey(TimeKeyType_Shear, 0, 3),
              "one undo removes the pasted Shear key");

        // Unknown/future type token: refused without constructing TERM and
        // named safely in the paste error message.
        check(TimeLine::getTimeKeyName(TimeKeyType_TERM) == QStringLiteral("Unknown")
                  && TimeLine::getTimeKeyName(static_cast<TimeKeyType>(999)) == QStringLiteral("Unknown"),
              "unknown key type names are safe");
        QJsonObject unknownKey;
        unknownKey[QStringLiteral("Type")] = QStringLiteral("FutureAffine");
        unknownKey[QStringLiteral("Frame")] = 4;
        unknownKey[QStringLiteral("Component")] = 0;
        unknownKey[QStringLiteral("Value")] = 1.0;
        QJsonObject unknownPayload;
        unknownPayload[QStringLiteral("TargetsSize")] = 1;
        unknownPayload[QStringLiteral("Keys")] = QJsonArray{unknownKey};
        QGuiApplication::clipboard()->setText(
            QString::fromUtf8(QJsonDocument(unknownPayload).toJson(QJsonDocument::Compact))
        );
        QList<TimeKey*> unknownRead = ctrl::TimeLineEditor::getTypesFromCb(project.pointee(), node);
        check(unknownRead.isEmpty(), "an unknown clipboard key type is refused");
        qDeleteAll(unknownRead);
        const QString unknownPaste = ctrl::TimeLineEditor::pasteCbKeys(*node, project.pointee(), false);
        check(unknownPaste.contains(QStringLiteral("Unknown")),
              "unknown clipboard type errors name Unknown safely");
        check(!node->timeLine()->hasChannelKey(TimeKeyType_Shear, 0, 4),
              "an unknown clipboard key creates no timeline key");

        // Duplicating a node copies static channel base values (including Shear)
        // and keys.
        auto* source = new FolderNode(QStringLiteral("source"));
        top->children().pushBack(source);
        source->timeLine()->setChannelBaseValue(TimeKeyType_Move, 0, 11.0f);
        source->timeLine()->setChannelBaseValue(TimeKeyType_Move, 1, 22.0f);
        source->timeLine()->setChannelBaseValue(TimeKeyType_Rotate, 0, 0.4f);
        source->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 0, 1.2f);
        source->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 1, 0.7f);
        source->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 0.35f);
        ChannelKey& sourceShear = source->timeLine()->channelTrack(TimeKeyType_Shear, 0)->insertKey(3, 0.6f);
        core::ObjectNode* copy = ctrl::tree::duplicateNode(project, *source);
        check(copy != nullptr && copy != source, "duplicateNode returns the copy");
        if (copy && copy->timeLine()) {
            check(nearf(copy->timeLine()->channelBaseValue(TimeKeyType_Move, 0), 11.0f)
                      && nearf(copy->timeLine()->channelBaseValue(TimeKeyType_Move, 1), 22.0f),
                  "the duplicate copies static Move base values");
            check(nearf(copy->timeLine()->channelBaseValue(TimeKeyType_Rotate, 0), 0.4f),
                  "the duplicate copies the static Rotate base");
            check(nearf(copy->timeLine()->channelBaseValue(TimeKeyType_Scale, 0), 1.2f)
                      && nearf(copy->timeLine()->channelBaseValue(TimeKeyType_Scale, 1), 0.7f),
                  "the duplicate copies static Scale base values");
            check(nearf(copy->timeLine()->channelBaseValue(TimeKeyType_Shear, 0), 0.35f),
                  "the duplicate copies the static Shear base");
            const ChannelKey* copyShear = copy->timeLine()->channelKey(TimeKeyType_Shear, 0, 3);
            check(copyShear && nearf(copyShear->value(), 0.6f)
                      && copyShear->id() != sourceShear.id(),
                  "the duplicate copies the Shear key with a fresh id");
        }
        check(project.commandStack().undo().size() > 0, "duplicate is one undo step");
        check(top->children().size() == 2, "undo removes the duplicate (top + source remain)");
        (void)node;
        (void)top;
    }

    // -----------------------------------------------------------------------
    // 7. Inspector scalar Shear + key/easing/live preview/undo + TreeActions.
    // -----------------------------------------------------------------------
    void shearInspectorAndTreeActions() {
        using namespace core;
        theme::Colors::activate(true, theme::kDefaultAccent);
        TestAnimator animator;
        animator.setFrame(10);
        Project project(QStringLiteral("inspector.anie"), animator, nullptr);
        project.attribute().setFrameRange(util::Range(0, 30));
        project.attribute().setFps(24);
        FolderNode folder(QStringLiteral("folder"));
        gui::InspectorViewModel inspector(nullptr);
        inspector.setProject(&project);
        inspector.setTarget(&folder);
        TimeLine& line = *folder.timeLine();

        check(inspector.shear() != nullptr, "the inspector exposes a Shear row");
        check(inspector.shear()->kind() == QStringLiteral("shear"), "the row kind is shear");
        check(inspector.shear()->label() == QStringLiteral("Shear"), "the row label is Shear");
        check(inspector.shear()->visible(), "the Shear row is visible for a folder");
        check(inspector.shear()->keyState() == QStringLiteral("static"),
              "a fresh Shear row is static");
        check(inspector.shear()->shear() == 0.0,
              "a fresh Shear row reads 0");
        check(inspector.shear()->keyColor()
                  == theme::keyTypeColor(theme::Colors::current(), TimeKeyType_Shear),
              "the Shear row dot uses the Shear theme color");
        check(inspector.shearTooltip().contains(QStringLiteral("dimensionless"))
                  && inspector.shearTooltip().contains(QStringLiteral("No canvas shear handle")),
              "the Shear tooltip states the dimensionless convention and the missing gizmo");

        // Static edit: base value, no key, one undo.
        inspector.shear()->setShear(0.25);
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.25f),
              "the inspector writes the static Shear base");
        check(!line.hasChannelKeys(TimeKeyType_Shear, 0),
              "a static Shear edit creates no key");
        project.commandStack().undo();
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.0f),
              "one undo restores the Shear base");
        project.commandStack().redo();
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.25f),
              "redo restores the Shear base edit");

        // Live preview: document updates per step and the whole scrub is one undo.
        project.commandStack().clear();
        line.setChannelBaseValue(TimeKeyType_Shear, 0, 0.0f);
        inspector.refresh();
        int liveEvents = 0;
        int baseEvents = 0;
        auto slot = project.onTimeLineModified.connect(
            [&](TimeLineEvent& aEvent, bool aUndone) {
                if (aUndone) return;
                ++liveEvents;
                for (const TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
                    if (target.node == &folder && target.pos.type() == TimeKeyType_Shear)
                        ++baseEvents;
                }
            }
        );
        inspector.shear()->previewValue(0, 0.4);
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.4f),
              "the first Shear preview step moves the document");
        inspector.shear()->previewValue(0, 0.7);
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.7f),
              "a later Shear preview step moves it again");
        check(liveEvents >= 2 && baseEvents == liveEvents,
              "every live Shear preview announces the Shear base target");
        inspector.shear()->setShear(0.7);
        project.onTimeLineModified.disconnect(slot);
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.7f),
              "the Shear release keeps the last previewed value");
        check(project.commandStack().undo().size() > 0, "the Shear scrub is one undo step");
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.0f),
              "one undo restores the pre-scrub Shear base");
        check(project.commandStack().undo().isEmpty(),
              "the Shear scrub has no second undo step");
        project.commandStack().redo();
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.7f),
              "redo reapplies the Shear scrub");

        // Auto-key creates a Shear key seeded from the played value.
        project.commandStack().clear();
        line.setChannelBaseValue(TimeKeyType_Shear, 0, 0.15f);
        inspector.refresh();
        inspector.accessor().setAutoKey(true);
        inspector.shear()->setShear(0.5);
        const ChannelKey* autoKey = line.channelKey(TimeKeyType_Shear, 0, 10);
        check(autoKey && nearf(autoKey->value(), 0.5f),
              "auto-key creates a Shear key at the playhead with the new value");
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.15f),
              "auto-key leaves the static Shear base untouched");
        check(inspector.shear()->keyState() == QStringLiteral("keyed"),
              "the row reads keyed after auto-key");
        inspector.accessor().setAutoKey(false);
        project.commandStack().undo();
        check(!line.hasChannelKeys(TimeKeyType_Shear, 0),
              "undo removes the auto-created Shear key");
        check(nearf(line.channelBaseValue(TimeKeyType_Shear, 0), 0.15f),
              "undo restores the Shear base");

        // Auto-key live preview creates the key on the first scrub step and one
        // undo removes it.
        project.commandStack().clear();
        line.channelTrack(TimeKeyType_Shear, 0)->clearKeys();
        line.setChannelBaseValue(TimeKeyType_Shear, 0, 0.0f);
        inspector.refresh();
        inspector.accessor().setAutoKey(true);
        inspector.shear()->previewValue(0, 0.35);
        check(line.channelKey(TimeKeyType_Shear, 0, 10) != nullptr,
              "an auto-key Shear preview creates the key on the first step");
        inspector.shear()->previewValue(0, 0.6);
        inspector.shear()->setShear(0.6);
        check(line.channelKey(TimeKeyType_Shear, 0, 10)
                  && nearf(line.channelKey(TimeKeyType_Shear, 0, 10)->value(), 0.6f),
              "the auto-key Shear preview commits its last value");
        inspector.accessor().setAutoKey(false);
        project.commandStack().undo();
        check(!line.hasChannelKeys(TimeKeyType_Shear, 0),
              "one undo removes the key created by the Shear preview");

        // Animated Shear: row reads the blended value, editing keys the playhead,
        // and easing/key state/identity are preserved.
        project.commandStack().clear();
        line.setChannelBaseValue(TimeKeyType_Shear, 0, 0.0f);
        ChannelTrack& track = *line.channelTrack(TimeKeyType_Shear, 0);
        track.clearKeys();
        ChannelKey* shearKey0 = &track.insertKey(0, 0.0f);
        ChannelKey* shearKey20 = &track.insertKey(20, 2.0f);
        animator.setFrame(10);
        {
            TimeKeyBlender direct(folder, false);
            direct.updateCurrents(&folder, project.currentTimeInfo());
        }
        inspector.refresh();
        check(nearf(float(inspector.shear()->shear()), line.current().srt().shear(), 1e-3f),
              "the animated Shear row reads the blended value");
        check(nearf(line.current().srt().shear(), 1.0f, 1e-3f),
              "the Shear base curve plays 1.0 at frame 10");

        inspector.shear()->setShear(0.75);
        const ChannelKey* created = line.channelKey(TimeKeyType_Shear, 0, 10);
        check(created && nearf(created->value(), 0.75f),
              "editing an animated Shear creates a key at the playhead");
        check(line.channelKey(TimeKeyType_Shear, 0, 0) == shearKey0
                  && line.channelKey(TimeKeyType_Shear, 0, 20) == shearKey20,
              "the surrounding Shear keys keep their identity");
        project.commandStack().undo();
        check(!line.hasChannelKey(TimeKeyType_Shear, 0, 10),
              "one undo removes the created playhead Shear key");

        // Existing key: value edit preserves id/easing/linked/proportional state.
        track.clearKeys();
        util::Easing::Param existingEasing;
        existingEasing.type = util::Easing::Type_Custom;
        existingEasing.range = util::Easing::Range_Out;
        existingEasing.weight = 0.6f;
        existingEasing.cubicBezier = {0.15f, 0.25f, 0.75f, 0.85f};
        ChannelKey* existing0 = &track.insertKey(0, 0.0f, existingEasing);
        existing0->setLinked(false);
        KeyProportional prop;
        prop.timeValid = true;
        prop.timeWeight = 0.3f;
        prop.valueValid[0] = true;
        prop.valueWeight[0] = 0.25f;
        existing0->setProportionalState(prop);
        project.commandStack().clear();
        animator.setFrame(0);
        {
            TimeKeyBlender direct(folder, false);
            direct.updateCurrents(&folder, project.currentTimeInfo());
        }
        inspector.refresh();
        const int existingId = existing0->id();
        inspector.shear()->setShear(0.5);
        check(line.channelKey(TimeKeyType_Shear, 0, 0)->id() == existingId,
              "editing an existing Shear key preserves its stable id");
        check(nearf(line.channelKey(TimeKeyType_Shear, 0, 0)->value(), 0.5f),
              "the existing Shear key takes the new value");
        check(line.channelKey(TimeKeyType_Shear, 0, 0)->easing() == existingEasing,
              "editing an existing Shear key preserves its easing");
        check(!line.channelKey(TimeKeyType_Shear, 0, 0)->linked(),
              "editing an existing Shear key preserves its linked bit");
        check(line.channelKey(TimeKeyType_Shear, 0, 0)->isProportional()
                  && line.channelKey(TimeKeyType_Shear, 0, 0)->proportionalState()->valueValid[0]
                  && nearf(line.channelKey(TimeKeyType_Shear, 0, 0)->proportionalState()->valueWeight[0], 0.25f),
              "editing an existing Shear key preserves its proportional state");

        // Easing edit through the accessor (key/easing/undo).
        project.commandStack().clear();
        util::Easing::Param easingNext;
        easingNext.type = util::Easing::Type_Cubic;
        easingNext.range = util::Easing::Range_In;
        inspector.accessor().assignShearEasing(easingNext);
        check(line.channelKey(TimeKeyType_Shear, 0, 0)->easing() == easingNext,
              "assignShearEasing writes the key's easing");
        project.commandStack().undo();
        check(line.channelKey(TimeKeyType_Shear, 0, 0)->easing() == existingEasing,
              "one undo restores the Shear key easing");

        // Split/linked non-clobber: a linked:=false Scale key and a Move key at
        // the playhead are untouched by a Shear edit.
        animator.setFrame(0);
        project.commandStack().clear();
        {
            ChannelKey& scaleX = line.channelTrack(TimeKeyType_Scale, 0)->insertKey(0, 1.75f);
            scaleX.setLinked(false);
            ChannelKey& moveX = line.channelTrack(TimeKeyType_Move, 0)->insertKey(0, 42.0f);
            moveX.setLinked(false);
        }
        inspector.refresh();
        inspector.shear()->setShear(0.9);
        const ChannelKey* scaleAfter = line.channelKey(TimeKeyType_Scale, 0, 0);
        const ChannelKey* moveAfter = line.channelKey(TimeKeyType_Move, 0, 0);
        check(scaleAfter && nearf(scaleAfter->value(), 1.75f) && !scaleAfter->linked(),
              "a Shear edit does not clobber a split Scale key");
        check(moveAfter && nearf(moveAfter->value(), 42.0f) && !moveAfter->linked(),
              "a Shear edit does not clobber a split Move key");

        // Proportional ValueReflow works on the Shear channel (single component).
        {
            TimeLine propLine;
            ChannelTrack& propTrack = *propLine.channelTrack(TimeKeyType_Shear, 0);
            auto& a = propTrack.insertKey(0, 0.0f);
            auto& m = propTrack.insertKey(5, 0.5f);
            auto& b = propTrack.insertKey(10, 2.0f);
            ctrl::proportional::rebase(m, ctrl::proportional::findBounds(
                propLine.channelMap(TimeKeyType_Shear, 0), m));
            check(m.isProportional() && m.proportionalState()->valueValid[0]
                      && nearf(m.proportionalState()->valueWeight[0], 0.25f),
                  "a Shear proportional key stores its value weight");
            ctrl::proportional::ValueReflow reflow;
            reflow.capture(propLine, TimeKeyType_Shear, {});
            b.setValue(4.0f);
            reflow.apply();
            check(nearf(m.value(), 1.0f, 1e-3f),
                  "a Shear proportional key follows its bound by its stored weight");
            reflow.restore();
            check(nearf(m.value(), 0.5f, 1e-3f), "restore brings the Shear proportional value back");
            (void)a;
        }

        // Add keys at playhead creates a Shear key seeded from the current value.
        {
            TestAnimator keyAnimator;
            keyAnimator.setFrame(4);
            Project keyProject(QStringLiteral("addkeys.anie"), keyAnimator, nullptr);
            auto* keyTop = new FolderNode(QStringLiteral("top"));
            keyProject.objectTree().grabTopNode(keyTop);
            auto* keyNode = new FolderNode(QStringLiteral("node"));
            keyTop->children().pushBack(keyNode);
            keyNode->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 0.45f);
            {
                TimeKeyBlender direct(*keyNode, false);
                direct.updateCurrents(keyNode, keyProject.currentTimeInfo());
            }
            ctrl::tree::addKeysAtPlayhead(keyProject, *keyNode);
            const ChannelKey* added = keyNode->timeLine()->channelKey(TimeKeyType_Shear, 0, 4);
            check(added && nearf(added->value(), 0.45f),
                  "Add keys at playhead seeds a Shear key from the current Shear");
            keyProject.commandStack().undo();
            check(!keyNode->timeLine()->hasChannelKey(TimeKeyType_Shear, 0, 4),
                  "one undo removes the added Shear key");
        }
    }

    // -----------------------------------------------------------------------
    // 8. SRT sheared symbol, pivot and translation-slice regression.
    // -----------------------------------------------------------------------
    void srtShearSymbolPivotAndTranslation() {
        using namespace core;
        SrtFixture f;
        TimeLine& line = *f.folder->timeLine();
        line.setChannelBaseValue(TimeKeyType_Shear, 0, 0.5f);
        line.setChannelBaseValue(TimeKeyType_Rotate, 0, 0.3f);
        line.setChannelBaseValue(TimeKeyType_Scale, 0, 1.4f);
        line.setChannelBaseValue(TimeKeyType_Scale, 1, 0.8f);
        line.setChannelBaseValue(TimeKeyType_Move, 2, 15.0f);
        line.setChannelBaseValue(TimeKeyType_Move, 3, -10.0f);

        ctrl::SRTParam param;
        f.editor->updateParam(param);
        f.editor->setTarget(f.folder);

        const auto contentOrigin = [&line]() {
            const QVector2D pos(
                line.channelBaseValue(TimeKeyType_Move, 0),
                line.channelBaseValue(TimeKeyType_Move, 1)
            );
            const QVector2D centroid(
                line.channelBaseValue(TimeKeyType_Move, 2),
                line.channelBaseValue(TimeKeyType_Move, 3)
            );
            const QMatrix4x4 sr = SRTExpans::getLocalSRMatrix(
                line.channelBaseValue(TimeKeyType_Rotate, 0),
                QVector2D(
                    line.channelBaseValue(TimeKeyType_Scale, 0),
                    line.channelBaseValue(TimeKeyType_Scale, 1)
                ),
                line.channelBaseValue(TimeKeyType_Shear, 0)
            );
            return pos + sr.map(QVector3D(centroid, 0.0f)).toVector2D();
        };

        // Alt pivot drag with authored shear keeps the content origin still.
        const QVector2D beforeOrigin = contentOrigin();
        const QVector2D beforePos(
            line.channelBaseValue(TimeKeyType_Move, 0),
            line.channelBaseValue(TimeKeyType_Move, 1)
        );
        const QVector2D beforeCentroid(
            line.channelBaseValue(TimeKeyType_Move, 2),
            line.channelBaseValue(TimeKeyType_Move, 3)
        );
        QPointF p = f.camera.toScreenPos(QVector2D(100.0f, 200.0f)).toPointF();
        {
            QMouseEvent press(QEvent::MouseButtonPress, p, p, p, Qt::LeftButton,
                              Qt::LeftButton, Qt::AltModifier);
            f.cursor.setMousePress(&press, f.camera);
            f.editor->updateCursor(f.camera, f.cursor);
            p += QPointF(32.0f, 0.0f);
            QMouseEvent move(QEvent::MouseMove, p, p, p, Qt::NoButton, Qt::LeftButton,
                             Qt::AltModifier);
            f.cursor.setMouseMove(&move, f.camera);
            f.editor->updateCursor(f.camera, f.cursor);
            QMouseEvent release(QEvent::MouseButtonRelease, p, p, p, Qt::LeftButton,
                                Qt::NoButton, Qt::AltModifier);
            f.cursor.setMouseRelease(&release, f.camera);
            f.editor->updateCursor(f.camera, f.cursor);
        }
        const QVector2D afterPos(
            line.channelBaseValue(TimeKeyType_Move, 0),
            line.channelBaseValue(TimeKeyType_Move, 1)
        );
        const QVector2D afterCentroid(
            line.channelBaseValue(TimeKeyType_Move, 2),
            line.channelBaseValue(TimeKeyType_Move, 3)
        );
        check((afterCentroid - beforeCentroid).length() > 1.0f,
              "Alt pivot with shear changes the authored centroid");
        check((contentOrigin() - beforeOrigin).length() < 0.05f,
              "Alt pivot with shear keeps the content origin still");
        f.project.commandStack().undo();
        check(nearVec(QVector2D(line.channelBaseValue(TimeKeyType_Move, 0),
                                line.channelBaseValue(TimeKeyType_Move, 1)),
                      beforePos, 0.001f),
              "one undo restores the sheared pivot position");
        check(nearVec(QVector2D(line.channelBaseValue(TimeKeyType_Move, 2),
                                line.channelBaseValue(TimeKeyType_Move, 3)),
                      beforeCentroid, 0.001f),
              "one undo restores the sheared pivot centroid");

        // Sheared symbol: corners, center and rotation knob follow the parallelogram.
        SRTExpans expans;
        expans.setPos(QVector2D(100.0f, 200.0f));
        expans.setRotate(0.3f);
        expans.setScale(QVector2D(1.4f, 0.8f));
        expans.setShear(0.5f);
        expans.setCentroid(QVector2D(15.0f, -10.0f));
        const QRectF rect(-100.0, -100.0, 200.0, 200.0);
        ctrl::srt::Symbol symbol;
        symbol.build(expans.localCSRTMatrix(), rect, QVector2D(100.0f, 200.0f), f.camera);
        const QMatrix4x4 m = expans.localCSRTMatrix();
        const auto screenOf = [&](const QPointF& aWorld) {
            return f.camera.toScreenPos(m.map(QVector3D(float(aWorld.x()), float(aWorld.y()), 0.0f)))
                .toVector2D();
        };
        const QVector2D p0 = screenOf(rect.topLeft());
        const QVector2D p1 = screenOf(rect.topRight());
        const QVector2D p2 = screenOf(rect.bottomRight());
        const QVector2D p3 = screenOf(rect.bottomLeft());
        const QVector2D center = (p0 + p1 + p2 + p3) / 4.0f;
        check(!nearf(p0.y(), p1.y(), 0.5f), "the sheared top edge is not axis-aligned");
        check(symbol.findFocus(p0).first == ctrl::srt::FocusType_Scale,
              "a sheared top-left corner is a Scale handle");
        check(symbol.findFocus(p1).first == ctrl::srt::FocusType_Scale,
              "a sheared top-right corner is a Scale handle");
        check(symbol.findFocus(p2).first == ctrl::srt::FocusType_Scale,
              "a sheared bottom-right corner is a Scale handle");
        check(symbol.findFocus(p3).first == ctrl::srt::FocusType_Scale,
              "a sheared bottom-left corner is a Scale handle");
        check(symbol.findFocus(center).first == ctrl::srt::FocusType_Trans,
              "the sheared parallelogram interior/center is Move");
        const QVector2D topMid = (p0 + p1) * 0.5f;
        const QVector2D outward = (topMid - center).normalized();
        const QVector2D knob = topMid + outward * 18.0f;
        check(symbol.findFocus(knob).first == ctrl::srt::FocusType_Rotate,
              "the rotation knob follows the sheared content top edge");
        // Every sheared edge midpoint is still a focusable resize handle.
        for (int i = 0; i < 4; ++i) {
            const QVector2D a = i == 0 ? p0 : i == 1 ? p1 : i == 2 ? p2 : p3;
            const QVector2D b = i == 0 ? p1 : i == 1 ? p2 : i == 2 ? p3 : p0;
            const QVector2D edgeMid = (a + b) * 0.5f;
            const ctrl::srt::FocusType focus = symbol.findFocus(edgeMid).first;
            check(focus == ctrl::srt::FocusType_ScaleX
                      || focus == ctrl::srt::FocusType_ScaleY,
                  "a sheared edge midpoint is an axis resize handle");
        }

        // Translation slice regression with an authored-shear parent: the world
        // delta maps through the parent's full linear inverse.
        {
            TestAnimator animator;
            animator.setFrame(0);
            Project project(QStringLiteral("translate.anie"), animator, nullptr);
            auto* top = new FolderNode(QStringLiteral("top"));
            project.objectTree().grabTopNode(top);
            auto* parent = new FolderNode(QStringLiteral("parent"));
            top->children().pushBack(parent);
            auto* child = new FolderNode(QStringLiteral("child"));
            parent->children().pushBack(child);
            parent->timeLine()->setChannelBaseValue(TimeKeyType_Rotate, 0, 0.4f);
            parent->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 0, 2.0f);
            parent->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 1, 0.7f);
            parent->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 0.6f);
            child->timeLine()->setChannelBaseValue(TimeKeyType_Move, 0, 30.0f);
            child->timeLine()->setChannelBaseValue(TimeKeyType_Move, 1, 40.0f);
            child->timeLine()->setChannelBaseValue(TimeKeyType_Move, 2, 5.0f);
            child->timeLine()->setChannelBaseValue(TimeKeyType_Move, 3, -3.0f);
            TimeKeyBlender blender(project.objectTree());
            blender.updateCurrents(top, project.currentTimeInfo());

            const QMatrix4x4 parentMtx = child->timeLine()->current().srt().parentMatrix();
            const Linear2 parentLin(
                parentMtx(0, 0), parentMtx(0, 1), parentMtx(1, 0), parentMtx(1, 1)
            );
            Linear2 parentInv;
            check(parentLin.inverted(parentInv), "the sheared parent linear inverts");
            const QVector2D delta(25.0f, -14.0f);
            const QVector2D expectedLocal = parentInv.map(delta);
            const QVector2D beforePos(
                child->timeLine()->channelBaseValue(TimeKeyType_Move, 0),
                child->timeLine()->channelBaseValue(TimeKeyType_Move, 1)
            );
            const QVector2D beforeCentroid(
                child->timeLine()->channelBaseValue(TimeKeyType_Move, 2),
                child->timeLine()->channelBaseValue(TimeKeyType_Move, 3)
            );
            const QVector2D beforeWorld = child->timeLine()->current().srt().worldCSRTMatrix()
                .map(QVector3D(12.0f, -7.0f, 0.0f)).toVector2D();

            ctrl::srt::MovePositionGesture gesture;
            ctrl::SRTParam srtParam;
            TestLogger logger;
            const QVector2D pressWorld(100.0f, 100.0f);
            check(gesture.begin(project, srtParam, {child}, pressWorld, false, &logger),
                  "the translation gesture starts under a sheared parent");
            check(gesture.drag(pressWorld + delta), "the translation gesture moves under a sheared parent");
            gesture.end();

            const QVector2D afterPos(
                child->timeLine()->channelBaseValue(TimeKeyType_Move, 0),
                child->timeLine()->channelBaseValue(TimeKeyType_Move, 1)
            );
            check(nearVec(afterPos, beforePos + expectedLocal, 0.02f),
                  "the local position delta is P_linear^-1 * worldDelta under authored shear");
            check(nearVec(QVector2D(child->timeLine()->channelBaseValue(TimeKeyType_Move, 2),
                                    child->timeLine()->channelBaseValue(TimeKeyType_Move, 3)),
                          beforeCentroid, 0.0001f),
                  "translation leaves the centroid untouched under shear");
            blender.updateCurrents(top, project.currentTimeInfo());
            const QVector2D afterWorld = child->timeLine()->current().srt().worldCSRTMatrix()
                .map(QVector3D(12.0f, -7.0f, 0.0f)).toVector2D();
            check(nearVec(afterWorld - beforeWorld, delta, 0.03f),
                  "a content point moves by the world delta through a sheared parent");
        }
    }

    // -----------------------------------------------------------------------
    // 8b. Content/group bounds follow FFD-deformed vertices.
    // -----------------------------------------------------------------------
    void ffdBoundsFollowDeformedContent() {
        using namespace core;
        TestAnimator animator;
        animator.setFrame(5);
        Project project(QStringLiteral("ffd_bounds.anie"), animator, nullptr);
        project.attribute().setFrameRange(util::Range(0, 20));
        project.attribute().setFps(24);
        auto* top = new FolderNode(QStringLiteral("top"));
        project.objectTree().grabTopNode(top);

        TimeInfo time;
        time.frame = Frame(5);
        time.frameRange = util::Range(0, 20);
        time.fps = 24;
        TimeKeyBlender blender(*top, false);

        // Mesh-key root: raw triangle (0,0)-(100,0)-(0,60) with origin (10,20).
        auto* meshRoot = new FolderNode(QStringLiteral("mesh-root"));
        meshRoot->setDefaultPosture(QVector2D(100.0f, 100.0f));
        top->children().pushBack(meshRoot);
        auto* mesh = new MeshKey();
        meshRoot->timeLine()->adoptKey(TimeKeyType_Mesh, 0, mesh);
        {
            QVector<QVector2D> tri;
            tri << QVector2D(0, 0) << QVector2D(100, 0) << QVector2D(0, 60);
            QVector<MeshVtx*> refs(3, nullptr);
            MeshFace* face = nullptr;
            project.commandStack().push(mesh->createTrianglePusher(tri, refs, &face));
            mesh->updateVtxIndices();
            mesh->updateGLAttribute();
            mesh->data().setOriginOffset(QVector2D(10.0f, 20.0f));
        }
        blender.updateCurrents(top, time);
        const ctrl::srt::ContentBounds meshRest = ctrl::srt::contentBoundsForNode(*meshRoot);
        check(meshRest.valid && std::abs(meshRest.rect.x() - 10.0) < 0.01
                  && std::abs(meshRest.rect.y() - 20.0) < 0.01
                  && std::abs(meshRest.rect.width() - 100.0) < 0.01
                  && std::abs(meshRest.rect.height() - 60.0) < 0.01,
              "mesh-key rest bounds use the mesh geometry plus origin offset");

        const auto addFfd = [&](core::ObjectNode& aNode, core::TimeKey* aParent,
                                int aFrame, float aShiftX) {
            QVector<gl::Vector3> pos;
            const gl::Vector3 base[3] = { {0, 0, 0}, {100, 0, 0}, {0, 60, 0} };
            for (const gl::Vector3& p : base) {
                pos.push_back({ p.x + aShiftX, p.y, 0.0f });
            }
            auto* key = new FFDKey();
            key->data().allocAndWrite(pos.data(), pos.size());
            key->data().easing(0) = util::Easing::defaultParam();
            aParent->children().pushBack(key);
            check(aNode.timeLine()->adoptKey(TimeKeyType_FFD, aFrame, key),
                  "FFD key adopts at its frame");
        };
        addFfd(*meshRoot, mesh, 0, 0.0f);
        addFfd(*meshRoot, mesh, 10, 100.0f);
        blender.updateCurrents(top, time); // frame 5 is halfway -> +50 on x
        const ctrl::srt::ContentBounds meshDeformed = ctrl::srt::contentBoundsForNode(*meshRoot);
        check(meshDeformed.valid
                  && std::abs(meshDeformed.rect.x() - 60.0) < 0.5
                  && std::abs(meshDeformed.rect.y() - 20.0) < 0.01
                  && std::abs(meshDeformed.rect.width() - 100.0) < 0.5
                  && std::abs(meshDeformed.rect.height() - 60.0) < 0.01,
              QStringLiteral("mesh-key bounds follow the blended FFD vertices (got %1,%2 %3x%4)")
                  .arg(meshDeformed.rect.x()).arg(meshDeformed.rect.y())
                  .arg(meshDeformed.rect.width()).arg(meshDeformed.rect.height())
                  .toUtf8().constData());

        // A group union includes the deformed root extent, not its rest mesh.
        auto* other = new FolderNode(QStringLiteral("other"));
        other->setDefaultPosture(QVector2D(300.0f, 100.0f));
        other->setInitialRect(QRect(-50, -25, 100, 50));
        top->children().pushBack(other);
        blender.updateCurrents(top, time);
        const ctrl::srt::WorldBounds group = ctrl::srt::groupContentBounds({ meshRoot, other });
        // meshRoot world content x 160..260, y 120..180; other x 250..350, y 75..125.
        check(group.valid && std::abs(group.rect.left() - 160.0) < 0.5
                  && std::abs(group.rect.right() - 350.0) < 0.5
                  && std::abs(group.rect.top() - 75.0) < 0.5
                  && std::abs(group.rect.bottom() - 180.0) < 0.5,
              QStringLiteral("group bounds use the FFD-deformed world extent (got %1,%2 %3x%4)")
                  .arg(group.rect.x()).arg(group.rect.y())
                  .arg(group.rect.width()).arg(group.rect.height())
                  .toUtf8().constData());

        // Image-key root: FFD-deformed grid vertices replace the raw image rect.
        animator.setFrame(0);
        auto* imageRoot = new FolderNode(QStringLiteral("image-root"));
        top->children().pushBack(imageRoot);
        std::vector<std::unique_ptr<img::ResourceNode>> resources;
        resources.emplace_back(new img::ResourceNode(QStringLiteral("bounds-art")));
        img::ResourceNode* resource = resources.back().get();
        const int bytes = 64 * 64 * 4;
        auto* pixels = new uint8[size_t(bytes)];
        for (int i = 0; i < bytes; ++i) pixels[i] = 255;
        resource->updateHandle(XCMemBlock(pixels, bytes), QRect(0, 0, 64, 64));
        auto* image = new ImageKey();
        image->setImage(resource->handle());
        image->resetGridMesh(16);
        image->setImageOffset(QVector2D(-32.0f, -32.0f));
        imageRoot->timeLine()->adoptKey(TimeKeyType_Image, 0, image);
        time.frame = Frame(0);
        blender.updateCurrents(top, time);
        const ctrl::srt::ContentBounds imageRest = ctrl::srt::contentBoundsForNode(*imageRoot);
        check(imageRest.valid
                  && std::abs(imageRest.rect.x() + 32.0) < 0.01
                  && std::abs(imageRest.rect.y() + 32.0) < 0.01
                  && std::abs(imageRest.rect.width() - 64.0) < 0.01
                  && std::abs(imageRest.rect.height() - 64.0) < 0.01,
              "image rest bounds are the image rect plus image offset");

        const LayerMesh* grid = imageRoot->timeLine()->current().ffdMesh();
        check(grid && grid->vertexCount() > 0, "the image grid mesh is blended");
        QVector<gl::Vector3> shiftedGrid;
        for (int i = 0; i < grid->vertexCount(); ++i) {
            const gl::Vector3 p = imageRoot->timeLine()->current().ffd().positions()[i];
            shiftedGrid.push_back({ p.x + 40.0f, p.y - 10.0f, 0.0f });
        }
        auto* imageFfd = new FFDKey();
        imageFfd->data().allocAndWrite(shiftedGrid.data(), shiftedGrid.size());
        imageFfd->data().easing(0) = util::Easing::defaultParam();
        image->children().pushBack(imageFfd);
        check(imageRoot->timeLine()->adoptKey(TimeKeyType_FFD, 0, imageFfd),
              "the image FFD key adopts");
        blender.updateCurrents(top, time);
        const ctrl::srt::ContentBounds imageDeformed =
            ctrl::srt::contentBoundsForNode(*imageRoot);
        const QVector2D offset = grid->originOffset();
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (const gl::Vector3& p : shiftedGrid) {
            minX = std::min(minX, p.x + offset.x());
            minY = std::min(minY, p.y + offset.y());
            maxX = std::max(maxX, p.x + offset.x());
            maxY = std::max(maxY, p.y + offset.y());
        }
        check(imageDeformed.valid
                  && std::abs(imageDeformed.rect.left() - double(minX)) < 0.05
                  && std::abs(imageDeformed.rect.top() - double(minY)) < 0.05
                  && std::abs(imageDeformed.rect.right() - double(maxX)) < 0.05
                  && std::abs(imageDeformed.rect.bottom() - double(maxY)) < 0.05,
              "image FFD bounds are the deformed grid vertex bbox plus offset");
        check(imageDeformed.rect.center().x() > imageRest.rect.center().x() + 20.0
                  && imageDeformed.rect.center().y() < imageRest.rect.center().y() - 5.0,
              "the image bounds visibly follow the FFD deformation");
    }

    // -----------------------------------------------------------------------
    // 9. Render/pick with authored Shear (offscreen GL).
    // -----------------------------------------------------------------------
    void renderAndPickShear() {
        using namespace core;
        theme::Colors::activate(true, theme::kDefaultAccent);
        TestAnimator animator;
        animator.setFrame(0);
        Project project(QStringLiteral("render.anie"), animator, nullptr);
        project.attribute().setImageSize(QSize(128, 128));
        project.attribute().setFrameRange(util::Range(0, 0));
        project.attribute().setFps(24);
        auto* top = new FolderNode(QStringLiteral("doc"));
        project.objectTree().grabTopNode(top);
        auto& shaders = project.objectTree().shaderHolder();
        shaders.reserveShaders(img::BlendMode_Normal, false);
        shaders.reserveShaders(img::BlendMode_Normal, true);
        shaders.reserveClipperShaders();
        shaders.reserveGridShader();

        std::vector<std::unique_ptr<img::ResourceNode>> resources;
        resources.emplace_back(new img::ResourceNode(QStringLiteral("shear-art")));
        img::ResourceNode* resource = resources.back().get();
        const int bytes = 64 * 64 * 4;
        auto* pixels = new uint8[size_t(bytes)];
        for (int i = 0; i < bytes; i += 4) {
            pixels[i + 0] = 255;
            pixels[i + 1] = 255;
            pixels[i + 2] = 255;
            pixels[i + 3] = 255;
        }
        resource->updateHandle(XCMemBlock(pixels, bytes), QRect(0, 0, 64, 64));

        auto* layer = new LayerNode(QStringLiteral("layer"), shaders);
        top->children().pushBack(layer);
        auto* image = new ImageKey();
        image->setImage(resource->handle());
        image->resetGridMesh(16);
        layer->timeLine()->adoptKey(TimeKeyType_Image, 0, image);
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Move, 0, 0.0f);
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Move, 1, 0.0f);

        ctrl::DriverResources driverResources;
        NullStyle style;
        TestLogger logger;
        ctrl::Driver driver(project, driverResources, style, logger);
        const QSize size(128, 128);
        RenderTarget target(size);
        const auto renderFrame = [&]() {
            driver.updateFrame();
            driver.frameTick();
            driver.flushPendingBlend();
            return target.render(project, driver, 0);
        };

        const std::vector<uint8_t> base = renderFrame();
        check(countNonFloor(base, size) > 1000, "the sheared fixture renders its layer");
        check(layer->timeLine()->current().srt().shear() == 0.0f,
              "the base frame has shear 0");

        // Explicit zero Shear key -> bit-identical frame to no key.
        ChannelTrack& shearTrack = *layer->timeLine()->channelTrack(TimeKeyType_Shear, 0);
        shearTrack.insertKey(0, 0.0f);
        const std::vector<uint8_t> explicitZero = renderFrame();
        check(explicitZero == base,
              "an explicit zero Shear key renders bit-identical to the legacy frame");
        shearTrack.removeKey(0);

        // Authored non-zero Shear changes the rendered pixels.
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 1.0f);
        const std::vector<uint8_t> sheared = renderFrame();
        check(layer->timeLine()->current().srt().shear() == 1.0f,
              "the renderer's expansion carries the authored shear");
        size_t changed = 0;
        for (size_t i = 0; i < base.size() && i < sheared.size(); i += 4) {
            if (base[i] != sheared[i] || base[i + 1] != sheared[i + 1]
                || base[i + 2] != sheared[i + 2] || base[i + 3] != sheared[i + 3]) {
                ++changed;
            }
        }
        check(changed > 500, "non-zero Shear changes the rendered frame's pixels");
        check(countNonFloor(sheared, size) > 1000, "the sheared layer still renders ink");

        // Reflection (negative scaleY) renders (culling is disabled).
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 0.0f);
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 0, 1.0f);
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 1, -1.0f);
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Move, 1, 128.0f);
        const std::vector<uint8_t> reflected = renderFrame();
        check(countNonFloor(reflected, size) > 1000, "a reflected layer still renders ink");
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Scale, 1, 1.0f);
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Move, 1, 0.0f);

        // Pick follows the sheared silhouette (rendered, not a CPU rect).
        layer->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 1.0f);
        driver.updateFrame();
        driver.flushPendingBlend();
        RenderInfo info;
        info.time = project.currentTimeInfo();
        info.camera.reset(QSize(128, 128), 1.0, QSize(128, 128), QPoint(0, 0));
        ScenePicker picker;
        ObjectNode* shearedHit = picker.pick(project, info, QPoint(100, 60));
        ObjectNode* shearedMiss = picker.pick(project, info, QPoint(10, 60));
        check(shearedHit == layer, "the picker hits the sheared silhouette outside the rest rect");
        check(shearedMiss == nullptr, "the picker misses the rest-rect corner the shear moved away");

        layer->timeLine()->setChannelBaseValue(TimeKeyType_Shear, 0, 0.0f);
        driver.updateFrame();
        driver.flushPendingBlend();
        ObjectNode* restHit = picker.pick(project, info, QPoint(10, 60));
        ObjectNode* restMiss = picker.pick(project, info, QPoint(100, 60));
        check(restHit == layer, "without shear the picker hits the rest-rect corner");
        check(restMiss == nullptr, "without shear the sheared-only point is empty");
    }
};

QTEST_MAIN(TestTransformAffine)
#include "transform_affine.moc"
