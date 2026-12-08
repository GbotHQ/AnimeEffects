// A per-bone SCALE reaches the pixels through the real viewport path.
//
// The rigidity limit is the point: a dual quaternion cannot carry a scale, so a
// scaled pose takes the matrix (linear blend) skinning variation instead. This
// gate builds a one-layer rig, renders it through ctrl::Driver::renderGL - the
// same call MainDisplayWidget::paintGL makes - and checks:
//
//   1. the unscaled render contains the layer's ink;
//   2. a Scale X key of 2 widens the rendered ink, and leaves its height alone
//      (x stretch, not a uniform blow-up);
//   3. while the key is authored, the frame's palette reports hasScale() - the
//      flag MeshTransformer switches variations on;
//   4. removing the key restores the ORIGINAL bytes exactly: the dual-quaternion
//      path is selected again and nothing about the scaled frame leaked into
//      the influence cache or the palette.
//
// Needs a live GL context; the suite runs it offscreen with a context of its own
// (the `headless` class), or use scripts/gui/gpu_headless.sh by hand.
// harness: Qt Test (a QApplication and an offscreen GL context), ONE case on
// purpose: every check renders the next frame of one driver/scene (scale, IK
// weight, variant), so each reads the previous state.
#include <QTest>

#include <QApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "XC.h"
#include "XCAssert.h"
#include "cmnd/Stack.h"
#include "core/ClippingFrame.h"
#include "core/DestinationTexturizer.h"
#include "core/FilterFrame.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/LayerNode.h"
#include "core/Project.h"
#include "core/RenderInfo.h"
#include "core/Skeleton.h"
#include "core/TimeInfo.h"
#include "core/TimeLine.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/UILogger.h"
#include "gl/Framebuffer.h"
#include "gl/Global.h"
#include "gl/Texture.h"
#include "gl/VertexArrayObject.h"
#include "gl/Util.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/theme/Colors.h"
#include "img/ResourceNode.h"

// Project.cpp references this GUI entry point; this gate never loads a .aemus.

namespace {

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


[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

class NullAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

class NullStyle: public ctrl::GraphicStyle {
public:
    QFont font() const override { return QFont(); }
    QRect boundingRect(const QString&) const override { return QRect(0, 0, 10, 10); }
    QIcon icon(const QString&) const override { return QIcon(); }
};

class NullLogger: public ctrl::UILogger {
public:
    void pushLog(const QString&, ctrl::UILogType) override {}
};

void fillSolidResource(img::ResourceNode& aResource, const QSize& aSize) {
    const size_t bytes = size_t(aSize.width()) * aSize.height() * 4;
    uint8* pixels = new uint8[bytes];
    std::fill(pixels, pixels + bytes, uint8(255));
    aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
}

core::BoneShape makeShape(const QVector2D& aStart, const QVector2D& aDir) {
    core::BoneShape shape;
    shape.setSegment(util::Segment2D(aStart, aDir));
    shape.setRadius(QVector2D(100.0f, 100.0f), QVector2D(100.0f, 100.0f));
    QPolygonF polygon;
    polygon << QPointF(-8, -8) << QPointF(72, -8) << QPointF(72, 72) << QPointF(-8, 72);
    shape.setPolygon(polygon);
    return shape;
}

struct Scene {
    NullAnimator animator;
    core::Project project;
    core::FolderNode* owner = nullptr;
    core::LayerNode* layer = nullptr;
    core::Skeleton* skeleton = nullptr;
    core::Bone2* rootBone = nullptr;
    core::Bone2* bone = nullptr;
    core::Bone2* ikTarget = nullptr;

    Scene(): project(QString(), animator, nullptr) {
        project.attribute().setImageSize(QSize(256, 256));
        project.attribute().setFrameRange(util::Range(0, 1));
        project.attribute().setFps(24);

        auto* resource = new img::ResourceNode(QStringLiteral("bone-scale-art"));
        auto* root = new core::FolderNode(QStringLiteral("root"));
        project.objectTree().grabTopNode(root);
        owner = new core::FolderNode(QStringLiteral("owner"));
        root->children().pushBack(owner);
        layer = new core::LayerNode(QStringLiteral("layer"), project.objectTree().shaderHolder());
        owner->children().pushBack(layer);

        skeleton = &owner->timeLine()->ensureSkeleton();
        rootBone = new core::Bone2();
        rootBone->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
        skeleton->topBones().push_back(rootBone);
        rootBone->updateWorldTransform();
        bone = new core::Bone2();
        rootBone->children().pushBack(bone);
        // The bone's frame is the skinning frame: it points along +X, the same
        // direction the envelope's segment runs, so Scale X stretches the image
        // horizontally. (A shape may be authored away from the bone, but a gate
        // about the scale direction must not also test that mismatch.)
        bone->setWorldPos(QVector2D(64.0f, 0.0f), rootBone);
        bone->setRange(0, QVector2D(100.0f, 100.0f));
        bone->setRange(1, QVector2D(100.0f, 100.0f));
        bone->setShape(makeShape(QVector2D(0.0f, 0.0f), QVector2D(64.0f, 0.0f)));
        bone->updateWorldTransform();
        // A control bone in its own branch, present before the influence field
        // is built: adding a top bone later would change the palette's order
        // relative to the map's index list.
        ikTarget = new core::Bone2();
        ikTarget->setWorldPos(QVector2D(64.0f, 64.0f), nullptr);
        skeleton->topBones().push_back(ikTarget);
        ikTarget->updateWorldTransform();
        skeleton->setBindFrame(0);

        fillSolidResource(*resource, QSize(64, 64));
        project.resourceHolder().pushImageTree(*resource, QStringLiteral("bone_scale.png"));
        auto* image = new core::ImageKey();
        image->setImage(resource->handle());
        image->resetGridMesh(16);
        layer->timeLine()->adoptKey(core::TimeKeyType_Image, 0, image);

        // The influence field is derived; build it for the whole subtree now so
        // the first render already has a map (the app does this on load/edit).
        skeleton->resetCaches(project, *owner, project.currentTimeInfo());
    }
};

// The render fixture: the framebuffer half of RenderInfo, mirroring the viewport.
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

struct InkBox {
    int left = 0, top = 0, right = -1, bottom = -1;
    bool isEmpty() const { return right < left || bottom < top; }
    int width() const { return right - left + 1; }
    int height() const { return bottom - top + 1; }
};

// The layer paints white over the theme's recessed floor; any pixel that is
// not that floor is ink. The tolerance is 0: the fill is a constant colour and
// the floor is a constant colour, so a blended edge is still clearly not the
// floor and a clean background is exactly it.
InkBox inkBox(const std::vector<uint8_t>& aPixels, const QSize& aSize) {
    const QColor floor = theme::Colors::dark().recessed;
    const uint8_t fr = uint8_t(floor.red());
    const uint8_t fg = uint8_t(floor.green());
    const uint8_t fb = uint8_t(floor.blue());
    InkBox box;
    for (int y = 0; y < aSize.height(); ++y) {
        const uint8_t* row = aPixels.data() + size_t(y) * size_t(aSize.width()) * 4;
        for (int x = 0; x < aSize.width(); ++x) {
            const uint8_t* px = row + size_t(x) * 4;
            if (px[0] == fr && px[1] == fg && px[2] == fb) {
                continue;
            }
            if (box.isEmpty()) {
                box = InkBox{x, y, x, y};
            } else {
                box.left = std::min(box.left, x);
                box.top = std::min(box.top, y);
                box.right = std::max(box.right, x);
                box.bottom = std::max(box.bottom, y);
            }
        }
    }
    return box;
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestBoneScaleRender : public QObject {
    Q_OBJECT

private slots:
    void scaleReachesThePixels() {


    // The production code hard-requires a registered QOpenGLWidget for mesh
    // buffers and DeviceInfo; this one is never presented.
    QSurfaceFormat format;
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
    QSurfaceFormat::setDefaultFormat(format);
    QOffscreenSurface surface;
    surface.setFormat(format);
    surface.create();
    QOpenGLContext context;
    context.setFormat(format);
    if (!surface.isValid() || !context.create() || !context.makeCurrent(&surface)) {
        std::printf("FAIL  no GL context\n");
        QFAIL("no GL context");
    }
    auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&context);
    if (!funcs || !funcs->initializeOpenGLFunctions()) {
        std::printf("FAIL  GL functions init\n");
        QFAIL("GL functions init");
    }
    gl::Global::setContext(context, surface);
    gl::Global::setFunctions(*funcs);
    // A core profile has no default VAO; the viewport keeps one bound for its
    // lifetime, and the render path assumes it (render_probe does the same).
    QScopedPointer<gl::VertexArrayObject> defaultVao(new gl::VertexArrayObject());
    defaultVao->bind();

    Scene scene;
    ctrl::DriverResources resources;
    NullStyle style;
    NullLogger logger;
    ctrl::Driver driver(scene.project, resources, style, logger);

    const QSize size = scene.project.attribute().imageSize();
    RenderTarget target(size);
    const auto renderFrame = [&]() {
        driver.updateFrame();
        driver.frameTick();
        driver.flushPendingBlend();
        return target.render(scene.project, driver, 0);
    };

    const std::vector<uint8_t> base = renderFrame();
    const InkBox baseBox = inkBox(base, size);
    check(!baseBox.isEmpty(), "the unscaled rig renders the layer");
    check(baseBox.width() > 8 && baseBox.height() > 8, "the unscaled ink has a real extent");

    check(!scene.owner->timeLine()->current().posePalette().hasScale(),
          "an unscaled pose takes the rigid palette");

    // Scale X 2 on the bone that owns the envelope.
    core::ChannelTrack& scaleX = scene.skeleton->ensureTrack(
        scene.bone->boneId(), core::Skeleton::Channel_ScaleX
    );
    scaleX.insertKey(0, 2.0f);
    scene.skeleton->touch();

    const std::vector<uint8_t> scaled = renderFrame();
    const InkBox scaledBox = inkBox(scaled, size);
    check(scene.owner->timeLine()->current().posePalette().hasScale(),
          "a scaled pose switches the palette to the matrix form");
    check(!scaledBox.isEmpty(), "the scaled rig still renders the layer");

    // The ink is a solid 64x64 square stretched along X about the rig origin.
    // The stretch factor is the bone's x scale where its envelope reaches full
    // weight, so assert the direction and the extent, not a single pixel.
    check(scaledBox.width() >= baseBox.width() + baseBox.width() / 2,
          "Scale X 2 widens the rendered ink");
    check(std::abs(scaledBox.height() - baseBox.height()) <= baseBox.height() / 4,
          "Scale X leaves the rendered height alone");

    // The pixels actually differ in the stretched area.
    size_t changed = 0;
    for (size_t i = 0; i < base.size(); i += 4) {
        if (base[i] != scaled[i] || base[i + 1] != scaled[i + 1] || base[i + 2] != scaled[i + 2]) {
            ++changed;
        }
    }
    check(changed > size_t(size.width()) * 4, "the scale changes the frame's pixels");

    // Removing the key returns to the rigid path, byte for byte.
    scaleX.removeKey(0);
    scene.skeleton->touch();
    const std::vector<uint8_t> restored = renderFrame();
    check(restored == base, "removing the scale key restores the unscaled frame exactly");
    check(!scene.owner->timeLine()->current().posePalette().hasScale(),
          "the palette is rigid again");

    // IK IS EVALUATION, NOT A CHANNEL: a target the bone's own segment can reach
    // turns the deformed art, and clearing the constraint renders the original
    // frame byte-for-byte again.
    scene.bone->setIkConstraint(scene.ikTarget->boneId(), 2);
    const std::vector<uint8_t> aimed = renderFrame();
    const InkBox aimedBox = inkBox(aimed, size);
    check(!aimedBox.isEmpty(), "the IK-aimed rig still renders the layer");
    check(aimed != base, "an IK constraint changes the rendered frame");
    check(aimedBox.height() > baseBox.height() + baseBox.height() / 4,
          "the aimed bone rotates the art out of its flat footprint");

    core::ChannelTrack& ikWeight = scene.skeleton->ensureTrack(
        scene.bone->boneId(), core::Skeleton::Channel_IkWeight
    );
    ikWeight.setBaseValue(0.0f);
    const std::vector<uint8_t> fkWeight = renderFrame();
    check(fkWeight == base, "IK weight zero renders the exact FK frame");
    ikWeight.setBaseValue(0.5f);
    const std::vector<uint8_t> halfWeight = renderFrame();
    check(halfWeight != base && halfWeight != aimed,
          "a partial IK weight renders a real blend between FK and IK");
    ikWeight.setBaseValue(1.0f);
    const std::vector<uint8_t> fullWeight = renderFrame();
    check(fullWeight == aimed, "IK weight one renders the full solved frame exactly");
    scene.skeleton->removeTrack(scene.bone->boneId(), core::Skeleton::Channel_IkWeight);

    scene.bone->setIkConstraint(0, 0);
    const std::vector<uint8_t> released = renderFrame();
    check(released == base, "clearing the IK constraint restores the frame exactly");

    // A named rest variant is real render data, not only a panel label. Rotate
    // its rest frame, then author one shared Scale X channel: base stretches the
    // art horizontally, the variant vertically. The cache refresh must land
    // before the blend, and returning to base must be byte-exact.
    core::BoneKey::Data turned = scene.skeleton->rest();
    turned.topBones().at(0)->setLocalGeometry(QVector2D(0.0f, 0.0f), 1.57079632679f);
    turned.topBones().at(0)->updateWorldTransform();
    check(scene.skeleton->insertVariant(1, QStringLiteral("Turned"), turned),
          "a turned rest variant is authored");
    scene.skeleton->ensureTrack(
        scene.bone->boneId(), core::Skeleton::Channel_ScaleX
    ).setBaseValue(2.0f);
    scene.skeleton->variantTrack().setBaseValue(float(scene.skeleton->variantId(0)));
    const std::vector<uint8_t> stretchedBase = renderFrame();
    const InkBox stretchedBaseBox = inkBox(stretchedBase, size);
    scene.skeleton->variantTrack().setBaseValue(float(scene.skeleton->variantId(1)));
    const std::vector<uint8_t> turnedFrame = renderFrame();
    const InkBox turnedBox = inkBox(turnedFrame, size);
    check(scene.skeleton->cacheVariant() == 1,
          "the runtime variant refreshes the influence cache before rendering");
    check(!turnedBox.isEmpty() && turnedBox.height() >= stretchedBaseBox.width() - 8,
          "the selected variant maps the shared scale along its own rest frame");
    check(turnedFrame != stretchedBase, "the variant changes the rendered frame");
    scene.skeleton->variantTrack().setBaseValue(float(scene.skeleton->variantId(0)));
    const std::vector<uint8_t> baseAgain = renderFrame();
    check(baseAgain == stretchedBase, "returning to the base variant restores the frame exactly");
    }
};

QTEST_MAIN(TestBoneScaleRender)
#include "bone_scale_render.moc"
