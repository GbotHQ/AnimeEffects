// Opacity reaches the PIXELS: the 50% layer is half-blended, 0% draws nothing,
// and a folder's opacity changes what its children composite.
//
// opacity_world.cpp pins the product the renderer multiplies its present alpha
// by; this gate proves that product is the one in the fragment output. It builds
// a real folder/layer document with a white 64x64 image, renders the layer
// through core::LayerNode::prerender/render (the draw the viewport performs)
// into its own FBO, and measures the brightest pixel over an opaque mid-grey
// background:
//
//   [0] the control: opacity 100% is white;
//   [1] a 50% layer is the stated blend (halfway between the layer and the
//       background), not the opaque frame;
//   [2] 0% is the background exactly - the fix must not clamp to opaque;
//   [3] a 50% FOLDER halves a 100% child (the folder has no draw of its own);
//   [4] nested opacities multiply (folder 50% x layer 50% = 25%).
//
// Needs a real GL context; the suite runs it on a display (the `display` class,
// tests/support/headless-x.sh, which asserts the device it got).
// harness: Qt Test (QTEST_MAIN over an offscreen GL context)
#include <QApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "XCAssert.h"
#include "core/ClippingFrame.h"
#include "core/DestinationTexturizer.h"
#include "core/FilterFrame.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/LayerNode.h"
#include "core/Project.h"
#include "core/RenderInfo.h"
#include "core/TimeCacheAccessor.h"
#include "core/TimeCacheLock.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeLine.h"
#include "gl/Framebuffer.h"
#include "gl/Global.h"
#include "gl/Texture.h"
#include "gl/Util.h"
#include "gl/VertexArrayObject.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/prop/prop_KeyAccessor.h"
#include "img/ResourceNode.h"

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

class NullAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

// A SOLID WHITE image: the layer's own colour, so the pixel measures the
// opacity blend and nothing else.
void fillSolidResource(img::ResourceNode& aResource, const QSize& aSize) {
    const size_t bytes = size_t(aSize.width()) * size_t(aSize.height()) * 4;
    uint8* pixels = new uint8[bytes];
    std::fill(pixels, pixels + bytes, uint8(255));
    aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestOpacityPixels: public QObject {
    Q_OBJECT

private:
    struct Scene {
        NullAnimator animator;
        core::Project project;
        core::FolderNode* root = nullptr;
        core::FolderNode* group = nullptr;
        core::LayerNode* layer = nullptr;

        Scene(): project(QString(), animator, nullptr) {
            project.attribute().setImageSize(QSize(128, 128));
            project.attribute().setFrameRange(util::Range(0, 1));
            project.attribute().setFps(24);

            auto* resource = new img::ResourceNode(QStringLiteral("opacity-art"));
            fillSolidResource(*resource, QSize(64, 64));
            project.resourceHolder().pushImageTree(*resource, QStringLiteral("opacity.png"));

            root = new core::FolderNode(QStringLiteral("root"));
            project.objectTree().grabTopNode(root);
            group = new core::FolderNode(QStringLiteral("group"));
            root->children().pushBack(group);
            layer = new core::LayerNode(QStringLiteral("layer"), project.objectTree().shaderHolder());
            group->children().pushBack(layer);
            layer->setDefaultImage(resource->handle());
        }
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
        }

        // Render the layer at the current blended state and return its brightest
        // pixel: the interior of the solid quad, so the background (uniform 128)
        // cannot be mistaken for ink and the blend value is the strongest sample.
        int render(core::FolderNode& aGroup, core::LayerNode& aLayer, const core::TimeInfo& aTime) {
            auto& ggl = gl::Global::functions();

            mClipping->clearTexture();
            mClipping->resetClippingId();
            mTexturizer->clearTexture();
            mFilters->clearAll();

            mFbo->bind();
            gl::Util::setViewportAsActualPixels(mSize);
            gl::Util::clearColorBuffer(0.5f, 0.5f, 0.5f, 1.0f);
            gl::Util::resetRenderState();

            core::CameraInfo camera;
            camera.setDevicePixelRatio(1.0);
            camera.setScreenSize(mSize);
            camera.setImageSize(QSize(128, 128));
            camera.setCenter(QVector2D(64.0f, 64.0f));
            camera.setScale(1.0f);
            camera.setFlip(false);

            core::RenderInfo info;
            info.camera = camera;
            info.time = aTime;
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

            core::TimeCacheLock cacheLock;
            core::TimeCacheAccessor accessor(*aGroup.parent(), cacheLock, aTime, false);
            aLayer.prerender(info, accessor);
            aLayer.render(info, accessor);
            ggl.glFinish();

            const int w = mSize.width();
            const int h = mSize.height();
            std::vector<uint8_t> raw(size_t(w) * 4 * size_t(h), 0);
            ggl.glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
            mFbo->release();

            int maxRed = -1;
            for (int yy = 0; yy < h; ++yy) {
                for (int xx = 0; xx < w; ++xx) {
                    const uint8_t* q = raw.data() + (size_t(yy) * size_t(w) + size_t(xx)) * 4;
                    maxRed = std::max(maxRed, int(q[0]));
                }
            }
            return maxRed;
        }

    private:
        QSize mSize;
        QScopedPointer<core::ClippingFrame> mClipping;
        QScopedPointer<core::FilterFrame> mFilters;
        QScopedPointer<core::DestinationTexturizer> mTexturizer;
        QScopedPointer<gl::Texture> mTexture;
        QScopedPointer<gl::Framebuffer> mFbo;
    };

    static bool nearByte(int aValue, int aExpected, int aTolerance = 2) {
        return std::abs(aValue - aExpected) <= aTolerance;
    }

    static bool nearly(float a, float b) { return std::fabs(a - b) <= 1e-4f; }

    int render() {
        // A fresh blend for each opacity edit: the same invalidation the app runs
        // on a timeline event (TimeKeyBlender::clearCaches).
        core::TimeKeyBlender blender(*mScene->root, false);
        blender.clearCaches(mScene->root);
        return mTarget->render(*mScene->group, *mScene->layer, mTime);
    }

    void expectRed(int aExpected, const char* aWhat) {
        const int measured = render();
        if (!nearByte(measured, aExpected))
            std::printf("  measured red=%d, expected %d\n", measured, aExpected);
        QVERIFY2(nearByte(measured, aExpected), aWhat);
    }

    static constexpr int kBackground = 128;
    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
    std::unique_ptr<Scene> mScene;
    std::unique_ptr<RenderTarget> mTarget;
    core::TimeInfo mTime;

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

        mScene.reset(new Scene());
        mTime = mScene->project.currentTimeInfo();
        mTime.frame = core::Frame(0);
        mTarget.reset(new RenderTarget(QSize(128, 128)));
    }

    void cleanupTestCase() {
        // The document owns GL textures and meshes: release it while the
        // context is still current.
        mTarget.reset();
        mScene.reset();
        mDefaultVao.reset();
        mContext.doneCurrent();
    }

    void controlIsOpaque() {
        // [0] CONTROL: the layer at 100% is white.
        mScene->layer->setDefaultOpacity(1.0f);
        mScene->group->setDefaultOpacity(1.0f);
        expectRed(255, "[0] a 100% layer is opaque white");
    }

    void halfIsHalf() {
        // [1] 50% layer: half the layer over the background, i.e. 191 (not 255).
        mScene->layer->setDefaultOpacity(0.5f);
        mScene->group->setDefaultOpacity(1.0f);
        expectRed(191, "[1] a 50% layer is the half blend, not opaque");
    }

    void zeroIsInvisible() {
        // [2] 0%: the background exactly - invisible, not clamped to opaque.
        mScene->layer->setDefaultOpacity(0.0f);
        mScene->group->setDefaultOpacity(1.0f);
        expectRed(kBackground, "[2] a 0% layer draws nothing");
    }

    void folderAffectsChild() {
        // [3] A folder has no draw of its own: its opacity reaches the child.
        mScene->layer->setDefaultOpacity(1.0f);
        mScene->group->setDefaultOpacity(0.5f);
        expectRed(191, "[3] a 50% folder halves its 100% child");
    }

    void imageOffsetPreviewWritesBothStores() {
        // The offset has TWO stores: the property channels playback samples and
        // the base ImageKey's payload. A live scrub moves both, and one undo puts
        // both back (KeyAccessor::previewImageOffset's own command).
        core::TimeLine& line = *mScene->layer->timeLine();
        auto* baseKey = static_cast<core::ImageKey*>(
            line.baseValue(core::TimeKeyType_Image)
        );
        QVERIFY2(baseKey != nullptr, "[5] the layer's base ImageKey exists");
        const QVector2D beforeKey = baseKey->data().imageOffset();
        const float beforeChannel = line.channelBaseValue(core::TimeKeyType_Image, 0);

        gui::prop::KeyAccessor accessor;
        accessor.setProject(&mScene->project);
        accessor.setTarget(mScene->layer);
        accessor.previewImageOffset(0, -10.0f);
        QVERIFY2(nearly(line.channelBaseValue(core::TimeKeyType_Image, 0), -10.0f),
                 "[5] the live offset reaches the property channel");
        QVERIFY2(nearly(baseKey->data().imageOffset().x(), -10.0f),
                 "[5] and the ImageKey payload");
        accessor.endLivePreview();

        mScene->project.commandStack().undo();
        QVERIFY2(nearly(line.channelBaseValue(core::TimeKeyType_Image, 0), beforeChannel),
                 "[5] one undo restores the channel");
        QVERIFY2(nearly(baseKey->data().imageOffset().x(), beforeKey.x()),
                 "[5] and the payload");
        QVERIFY2(nearly(baseKey->data().imageOffset().y(), beforeKey.y()),
                 "[5] the payload's other component came back too");
        mScene->project.commandStack().redo();
        QVERIFY2(nearly(baseKey->data().imageOffset().x(), -10.0f),
                 "[5] redo applies the live offset again");
    }

    void nestedOpacitiesMultiply() {
        // [4] Nested opacities multiply: 0.5 x 0.5 = 0.25 over the background.
        mScene->layer->setDefaultOpacity(0.5f);
        mScene->group->setDefaultOpacity(0.5f);
        const int quarter = int(std::lround(0.25 * 255.0 + 0.75 * double(kBackground)));
        expectRed(quarter, "[4] nested opacities multiply (25%)");
    }
};

QTEST_MAIN(TestOpacityPixels)
#include "opacity_pixels.moc"
