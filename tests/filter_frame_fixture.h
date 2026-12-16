// The document and frame target that TWO harnesses share:
//
//   tests/filter_live_pixels.cpp  the GATE: a filter field's scrub changes the
//                                rendered frame while the drag moves;
//   tests/live_step_cost.cpp      the TOOL: what one such step costs.
//
// One fixture, because the gate's oracle and the tool's numbers must describe the
// same frame: a doc comment that quotes a cost and a gate that renders a
// different scene is exactly how a measurement stops meaning anything.
//
// Both callers own the GL bootstrap (a core-profile context made current with
// gl::Global installed) before they build a Scene; nothing here creates one.
#ifndef AE_TESTS_FILTER_FRAME_FIXTURE_H
#define AE_TESTS_FILTER_FRAME_FIXTURE_H

#include <QImage>
#include <QSize>
#include <QVector2D>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/Animator.h"
#include "core/CameraInfo.h"
#include "core/ClippingFrame.h"
#include "core/DestinationTexturizer.h"
#include "core/FilterFrame.h"
#include "core/FolderNode.h"
#include "core/LayerNode.h"
#include "core/ObjectTree.h"
#include "core/Project.h"
#include "core/RenderInfo.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeLine.h"
#include "gl/Framebuffer.h"
#include "gl/Global.h"
#include "gl/Texture.h"
#include "gl/Util.h"
#include "img/ResourceNode.h"

namespace filter_frame {

// An animator that answers a frame the harness sets: the row models read
// `project.animator().currentFrame()` to decide which key they edit.
class Animator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(mFrame); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
    void setFrame(int aFrame) { mFrame = aFrame; }

private:
    int mFrame = 0;
};

// One frame read back from the app's render path.
struct Frame {
    QSize size;
    std::vector<uint8_t> bytes;

    bool operator==(const Frame& aOther) const {
        return size == aOther.size && bytes == aOther.bytes;
    }
    // How many pixels differ at all.
    int differingPixels(const Frame& aOther) const {
        if (size != aOther.size || bytes.size() != aOther.bytes.size())
            return -1;
        int count = 0;
        for (size_t i = 0; i + 3 < bytes.size(); i += 4) {
            if (bytes[i] != aOther.bytes[i] || bytes[i + 1] != aOther.bytes[i + 1]
                || bytes[i + 2] != aOther.bytes[i + 2] || bytes[i + 3] != aOther.bytes[i + 3]) {
                ++count;
            }
        }
        return count;
    }
    // Pixels whose alpha is not zero, i.e. "the fixture drew something".
    int inkPixels() const {
        int count = 0;
        for (size_t i = 3; i < bytes.size(); i += 4) {
            if (bytes[i] != 0)
                ++count;
        }
        return count;
    }
};

// The document: a folder holding `aLayerCount` image layers, each a square of
// `aImageSize`, laid out a little apart inside a `aCanvas` image size. A solid
// square (the default) makes a deformation visible as a moved EDGE, which is what
// the filter/silhouette harnesses want.
//
// A field that displaces a SAMPLE instead of a silhouette - the wave's speed,
// crest, dual-wave angle/scale - is INVISIBLE in uniform white: every displaced
// sample reads the same texel, so only the edge band can differ. MEASURED
// 2026-12-09 on the solid fill: a crest step changed 0 pixels, a ripple->sway
// switch 41, while the same steps on a striped image change thousands. So the
// pattern is a parameter, not a second fixture.
class Scene {
public:
    enum class Pattern {
        Solid,  // white: a moved EDGE (the silhouette)
        Stripes, // white/black diagonal bands: a moved SAMPLE (the interior)
        SoftEdge, // white with a 16 px alpha ramp on every side (fractional alpha)
        Custom    // straight-RGBA QImages supplied by the caller
    };

    Scene(const QSize& aCanvas, const QSize& aImageSize, int aLayerCount,
          Pattern aPattern = Pattern::Solid, const QVector<QImage>& aCustomImages = {})
        : mProject(QStringLiteral("filter_frame.anie"), mAnimator, nullptr) {
        mProject.attribute().setImageSize(aCanvas);
        mProject.attribute().setFrameRange(util::Range(0, 4));
        mProject.attribute().setFps(24);

        mRoot = new core::FolderNode(QStringLiteral("root"));
        mProject.objectTree().grabTopNode(mRoot);
        for (int i = 0; i < aLayerCount; ++i) {
            auto* resource = new img::ResourceNode(QStringLiteral("filter-frame-%1").arg(i));
            if (aPattern == Pattern::Stripes)
                fillStripes(*resource, aImageSize);
            else if (aPattern == Pattern::SoftEdge)
                fillSoftEdge(*resource, aImageSize);
            else if (aPattern == Pattern::Custom)
                fillCustom(*resource, aCustomImages.value(i));
            else
                fillSolid(*resource, aImageSize);
            mProject.resourceHolder().pushImageTree(
                *resource, QStringLiteral("filter-frame-%1.png").arg(i)
            );
            auto* layer = new core::LayerNode(
                QStringLiteral("layer %1").arg(i), mProject.objectTree().shaderHolder()
            );
            layer->setDefaultImage(resource->handle());
            // Overlapping on purpose: a composite of DISJOINT layers would not
            // exercise the isolation the composite cost is about.
            layer->setDefaultPosture(QVector2D(float(i) * 96.0f, float(i) * 64.0f));
            mRoot->children().pushBack(layer);
            mLayers.append(layer);
        }
    }

    core::Project& project() { return mProject; }
    core::ObjectTree& tree() { return mProject.objectTree(); }
    core::FolderNode& root() { return *mRoot; }
    core::LayerNode* layer(int aIndex) {
        return (0 <= aIndex && aIndex < mLayers.size()) ? mLayers.at(aIndex) : nullptr;
    }
    Animator& animator() { return mAnimator; }

    core::TimeInfo time(int aFrame) {
        core::TimeInfo info = mProject.currentTimeInfo();
        info.frame = core::Frame(aFrame);
        return info;
    }

private:
    static void fillSolid(img::ResourceNode& aResource, const QSize& aSize) {
        const size_t bytes = size_t(aSize.width()) * size_t(aSize.height()) * 4;
        uint8* pixels = new uint8[bytes];
        std::fill(pixels, pixels + bytes, uint8(255));
        aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
    }

    // Opaque white/black diagonal bands, 6 texels wide along the diagonal: dense
    // enough that a 1-2 px displacement changes a sampled band, and still a square
    // silhouette so the edge-band behaviour of the solid fill is kept.
    static void fillStripes(img::ResourceNode& aResource, const QSize& aSize) {
        const size_t bytes = size_t(aSize.width()) * size_t(aSize.height()) * 4;
        uint8* pixels = new uint8[bytes];
        for (int y = 0; y < aSize.height(); ++y) {
            for (int x = 0; x < aSize.width(); ++x) {
                const bool light = ((x + y) / 6) % 2 == 0;
                uint8* at = pixels + (size_t(y) * size_t(aSize.width()) + size_t(x)) * 4;
                at[0] = at[1] = at[2] = light ? uint8(255) : uint8(0);
                at[3] = 255;
            }
        }
        aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
    }

    // A caller's straight-RGBA image. The renderer premultiplies on upload
    // (img::Util::makeTextureUpload), so the fixture must hold STRAIGHT RGBA
    // just like the PSD/ImageKey path does. A null QImage is transparent.
    static void fillCustom(img::ResourceNode& aResource, const QImage& aImage) {
        QImage image = aImage.isNull()
            ? QImage(QSize(1, 1), QImage::Format_RGBA8888)
            : aImage.convertToFormat(QImage::Format_RGBA8888);
        if (aImage.isNull())
            image.fill(Qt::transparent);
        const size_t bytes = size_t(image.width()) * size_t(image.height()) * 4;
        uint8* pixels = new uint8[bytes];
        for (int y = 0; y < image.height(); ++y) {
            std::memcpy(
                pixels + size_t(y) * size_t(image.width()) * 4,
                image.constScanLine(y), size_t(image.width()) * 4
            );
        }
        aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), image.size()));
    }

    // Straight RGB, alpha 0 on the edges and opaque in the middle: a soft
    // silhouette with many fractional alphas.
    static void fillSoftEdge(img::ResourceNode& aResource, const QSize& aSize) {
        const size_t bytes = size_t(aSize.width()) * size_t(aSize.height()) * 4;
        uint8* pixels = new uint8[bytes];
        const int ramp = 16;
        for (int y = 0; y < aSize.height(); ++y) {
            for (int x = 0; x < aSize.width(); ++x) {
                const int edge = std::min(std::min(x, aSize.width() - 1 - x),
                                          std::min(y, aSize.height() - 1 - y));
                const int a = std::min(255, edge * 255 / ramp);
                uint8* at = pixels + (size_t(y) * size_t(aSize.width()) + size_t(x)) * 4;
                at[0] = at[1] = at[2] = uint8(255);
                at[3] = uint8(a);
            }
        }
        aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
    }

    // Declared before the project: the project holds the animator by reference.
    Animator mAnimator;
    core::Project mProject;
    core::FolderNode* mRoot = nullptr;
    QVector<core::LayerNode*> mLayers;
};

// The viewport's own frame target: the clipping, filter and texturizer frames
// plus the texture the tree renders into (tools/verify_blur's fixture, without
// the tool).
class Target {
public:
    explicit Target(const QSize& aSize) : mSize(aSize) {
        mClipping.reset(new core::ClippingFrame());
        mClipping->resize(aSize);
        mFilters.reset(new core::FilterFrame());
        mFilters->resize(aSize);
        mTexturizer.reset(new core::DestinationTexturizer());
        mTexturizer->resize(aSize);
        mTexture.reset(new gl::Texture());
        mTexture->create(aSize);
        mTexture->setFilter(GL_LINEAR);
        mTexture->setWrap(GL_CLAMP_TO_EDGE);
        mFbo.reset(new gl::Framebuffer());
        mFbo->setColorAttachment(0, mTexture->id());
    }

    const QSize& size() const { return mSize; }

    // The frame the app draws: core::ObjectTree::render with a camera fitted to
    // the canvas, a GPU wait so the number is the frame's own, then a read-back.
    Frame render(core::ObjectTree& aTree, const core::TimeInfo& aTime, const QSize& aImageSize) {
        draw(aTree, aTime, aImageSize);
        auto& ggl = gl::Global::functions();
        const int w = mSize.width();
        const int h = mSize.height();
        Frame frame;
        frame.size = mSize;
        frame.bytes.assign(size_t(w) * 4 * size_t(h), 0);
        ggl.glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, frame.bytes.data());
        mFbo->release();
        return frame;
    }

    Frame render(core::ObjectTree& aTree, const core::TimeInfo& aTime, const QSize& aImageSize,
                 bool aFlush) {
        if (aFlush)
            flushBlend(*aTree.topNode(), aTime);
        return render(aTree, aTime, aImageSize);
    }

    // A caller-supplied camera (zoom/rotation/flip/DPR). The target's own size
    // is the FRAME size in device pixels, so a DPR 2 viewport is a 2x target
    // with a camera whose logical screen is targetSize / dpr.
    Frame renderWithCamera(core::ObjectTree& aTree, const core::TimeInfo& aTime,
                           const core::CameraInfo& aCamera, bool aFlush = false) {
        if (aFlush)
            flushBlend(*aTree.topNode(), aTime);
        draw(aTree, aTime, &aCamera);
        auto& ggl = gl::Global::functions();
        const int w = mSize.width();
        const int h = mSize.height();
        Frame frame;
        frame.size = mSize;
        frame.bytes.assign(size_t(w) * 4 * size_t(h), 0);
        ggl.glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, frame.bytes.data());
        mFbo->release();
        return frame;
    }

    // A render with the Mask tool's node-matte preview set, to pin that the
    // matte stays APPLIED while it is painted (the preview only overlays).
    Frame renderWithMaskPreview(core::ObjectTree& aTree, const core::TimeInfo& aTime,
                                const core::CameraInfo& aCamera,
                                const core::MaskKey* aPreviewKey,
                                const core::ObjectNode* aPreviewTarget,
                                const QColor& aPreviewColor, bool aFlush = true) {
        if (aFlush)
            flushBlend(*aTree.topNode(), aTime);
        draw(aTree, aTime, &aCamera, aPreviewKey, aPreviewTarget, aPreviewColor);
        auto& ggl = gl::Global::functions();
        const int w = mSize.width();
        const int h = mSize.height();
        Frame frame;
        frame.size = mSize;
        frame.bytes.assign(size_t(w) * 4 * size_t(h), 0);
        ggl.glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, frame.bytes.data());
        mFbo->release();
        return frame;
    }

    // The same frame WITHOUT the read-back: what a repaint costs. The read-back
    // is a harness-only cost (the app pays it only with AE_FRAME_STATS), and at
    // 3840x2160 it is 33 MB of transfer - measuring it would make the frame look
    // many times dearer than the user's.
    void renderOnly(core::ObjectTree& aTree, const core::TimeInfo& aTime, const QSize& aImageSize) {
        draw(aTree, aTime, aImageSize);
        mFbo->release();
    }

    // The driver's flushPendingBlend for one event: the cache reset, then the
    // re-blend. Without it a frame samples the previous values; with it, the
    // frame pays what a live step pays.
    static void flushBlend(core::ObjectNode& aRoot, const core::TimeInfo& aTime) {
        core::TimeKeyBlender blender(aRoot, false);
        blender.clearCaches(&aRoot);
        blender.updateCurrents(&aRoot, aTime);
    }

private:
    void draw(core::ObjectTree& aTree, const core::TimeInfo& aTime, const QSize& aImageSize) {
        core::CameraInfo camera;
        camera.reset(mSize, 1.0, aImageSize, QPoint(0, 0));
        draw(aTree, aTime, &camera);
    }

    void draw(core::ObjectTree& aTree, const core::TimeInfo& aTime,
              const core::CameraInfo* aCameraOverride,
              const core::MaskKey* aPreviewKey = nullptr,
              const core::ObjectNode* aPreviewTarget = nullptr,
              const QColor& aPreviewColor = QColor()) {
        auto& ggl = gl::Global::functions();

        mClipping->clearTexture();
        mClipping->resetClippingId();
        mTexturizer->clearTexture();
        mFilters->clearAll();

        mFbo->bind();
        gl::Util::setViewportAsActualPixels(mSize);
        gl::Util::clearColorBuffer(0.0f, 0.0f, 0.0f, 0.0f);
        gl::Util::resetRenderState();

        XC_ASSERT(aCameraOverride);
        core::CameraInfo camera = *aCameraOverride;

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
        info.maskPreviewKey = aPreviewKey;
        info.maskPreviewTarget = aPreviewTarget;
        info.maskPreviewColor = aPreviewColor;

        aTree.render(info, false);
        ggl.glFinish();
    }

    QSize mSize;
    QScopedPointer<core::ClippingFrame> mClipping;
    QScopedPointer<core::FilterFrame> mFilters;
    QScopedPointer<core::DestinationTexturizer> mTexturizer;
    QScopedPointer<gl::Texture> mTexture;
    QScopedPointer<gl::Framebuffer> mFbo;
};

} // namespace filter_frame

#endif // AE_TESTS_FILTER_FRAME_FIXTURE_H
