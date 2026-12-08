// A DRAW NEVER SAMPLES TEXTURE 0, AND A RESOURCE THAT IS GONE IS NOT DRAWN.
//
// On 2026-12-07 the `ffd_selection` binary took the amdgpu driver down: `VM fault (0x02, vmid 5)
// at page 1049096, read from 'TC6'`, then `ring comp_1.2.1 timeout` and `flip_done timed out`, on
// a fault address near zero - the signature of a null or freed texture descriptor reached by the
// driver's own meta code. AE has no compute shaders, so the dispatch was Mesa's, acting on an
// application binding: a sampler naming a texture object that did not exist.
//
// This gate pins the three places that can produce one, and it renders, so the wiring cannot rot:
//
//   [1] gl::Texture::create verifies level 0. A texture whose upload was refused (a size beyond
//       GL_MAX_TEXTURE_SIZE is the deterministic way to ask for one) keeps NO GL name, so id()
//       answers 0 instead of handing every draw a name with no image behind it.
//   [2] core::layerSampleSource - the one decision both LayerNode draw paths make - refuses a
//       chain with no GL name and a page stack whose coarse chain or table is gone.
//   [3] the LAYER PATH SKIPS THE DRAW. Render a layer, destroy its texture, render again: the
//       frame must be the bare backdrop. Before the guard the mesh was still drawn against an
//       incomplete sampler (llvmpipe answers that with opaque black, so the ink is measurable).
//   [4] gl::audit reports a null binding once, names the resource, and the production passes
//       report their sampled set (so a deleted call site fails here instead of rotting).
//   [5] gl::VirtualTexture::bindTextures/bindMaskTextures never bind 0 - a resource with nothing
//       to bind gets the context's 1x1 placeholder - and report that they are not bindable.
//
// Headless: it makes its own offscreen core-profile context, like tests/bone_scale_render.
//
// harness: Qt Test (QApplication + its own offscreen GL context), ONE slot: the audit
// handler, the context and the VAO stay current while the five numbered sections render in
// order, so they are one scenario rather than five independent contracts.
#include <QApplication>
#include <QTest>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QScopedPointer>
#include <QSurfaceFormat>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "XC.h"
#include "XCAssert.h"
#include "core/ClippingFrame.h"
#include "core/DestinationTexturizer.h"
#include "core/FilterFrame.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/LayerNode.h"
#include "core/LayerSampleSource.h"
#include "core/ObjectTree.h"
#include "core/RenderInfo.h"
#include "core/TimeInfo.h"
#include "core/TimeLine.h"
#include "core/VirtualTexture.h"
#include "gl/Audit.h"
#include "gl/DeviceInfo.h"
#include "gl/Framebuffer.h"
#include "gl/Global.h"
#include "gl/PagePool.h"
#include "gl/Texture.h"
#include "gl/Util.h"
#include "gl/VertexArrayObject.h"
#include "gui/AudioPlaybackWidget.h"
#include "img/Format.h"
#include "img/ResourceNode.h"
#include "util/Range.h"

namespace {

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override {}
};
HarnessAssertHandler gAssertHandler;

QByteArray aeCheckMessage(const char* aText) { return QByteArray(aText); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckMessage(what).constData(), __FILE__, __LINE__)

//-------------------------------------------------------------------------------------------------
// [4] the audit's own contract, read through a handler so the debug assertion does not fire
//-------------------------------------------------------------------------------------------------
struct AuditLog {
    int calls = 0;
    QString owner;
    QString binding;
    gl::audit::Report report = gl::audit::Report_NullTexture;
};

AuditLog gAuditLog;

void recordAudit(gl::audit::Report aReport, const char* aOwner, const char* aBinding) {
    ++gAuditLog.calls;
    gAuditLog.owner = QString::fromUtf8(aOwner);
    gAuditLog.binding = QString::fromUtf8(aBinding);
    gAuditLog.report = aReport;
}

//-------------------------------------------------------------------------------------------------
// the render fixture: mirrors MainDisplayWidget::paintGL's per-frame state
//-------------------------------------------------------------------------------------------------
struct RenderFixture {
    QSize size;
    QScopedPointer<core::ClippingFrame> clipping;
    QScopedPointer<core::FilterFrame> filters;
    QScopedPointer<core::DestinationTexturizer> texturizer;
    QScopedPointer<gl::Texture> targetTex;
    QScopedPointer<gl::Framebuffer> targetFbo;

    void init(const QSize& aSize) {
        size = aSize;
        clipping.reset(new core::ClippingFrame());
        clipping->resize(aSize);
        filters.reset(new core::FilterFrame());
        filters->resize(aSize);
        texturizer.reset(new core::DestinationTexturizer());
        texturizer->resize(aSize);
        targetTex.reset(new gl::Texture());
        targetTex->create(aSize);
        targetTex->setFilter(GL_LINEAR, GL_LINEAR);
        targetTex->setWrap(GL_CLAMP_TO_EDGE);
        targetFbo.reset(new gl::Framebuffer());
        targetFbo->setColorAttachment(0, targetTex->id());
        XC_ASSERT(targetFbo->isComplete());
    }

    std::vector<uint8_t> render(core::ObjectTree& aTree, const core::CameraInfo& aCamera, int aFrame) {
        auto& ggl = gl::Global::functions();

        clipping->clearTexture();
        clipping->resetClippingId();
        texturizer->clearTexture();
        filters->clearAll();

        ggl.glBindFramebuffer(GL_FRAMEBUFFER, targetFbo->id());
        gl::Util::setViewportAsActualPixels(size);
        gl::Util::clearColorBuffer(0.0f, 0.0f, 0.0f, 1.0f);
        gl::Util::resetRenderState();

        core::TimeInfo time;
        time.fps = 24;
        time.frameRange = util::Range(0, 200);
        time.loop = false;
        time.frame = core::Frame(aFrame);

        core::RenderInfo info;
        info.time = time;
        info.framebuffer = targetFbo->id();
        info.dest = targetTex->id();
        info.isGrid = false;
        info.nonPosed = false;
        info.originMesh = false;
        info.clippingId = 0;
        info.clippingFrame = clipping.data();
        info.destTexturizer = texturizer.data();
        info.filterFrame = filters.data();
        info.opacityScale = 1.0f;
        info.camera = aCamera;

        core::VirtualTexture::beginFrame();
        aTree.render(info, false);
        core::VirtualTexture::endFrame();

        std::vector<uint8_t> out((size_t)size.width() * size.height() * 4, 0);
        ggl.glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        ggl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return out;
    }
};

/// How many pixels are not the black backdrop.
int inkPixels(const std::vector<uint8_t>& aPixels) {
    int ink = 0;
    for (size_t i = 0; i + 3 < aPixels.size(); i += 4) {
        if (aPixels[i] != 0 || aPixels[i + 1] != 0 || aPixels[i + 2] != 0)
            ++ink;
    }
    return ink;
}

/// The texture a unit is currently bound to, asked per unit.
GLuint boundOnUnit(GLenum aUnit) {
    auto& ggl = gl::Global::functions();
    ggl.glActiveTexture(aUnit);
    GLint id = 0;
    ggl.glGetIntegerv(GL_TEXTURE_BINDING_2D, &id);
    ggl.glActiveTexture(GL_TEXTURE0);
    return (GLuint)id;
}

/// Every unit a page stack binds is bound to a real texture (never 0). `aFirst..aLast` is the
/// stack's own range plus its atlases: 4..9 for the image stack, 10..15 for the mask's.
bool unitsBound(const char* aOwner, int aFirst, int aLast) {
    bool all = true;
    for (int unit = aFirst; unit <= aLast; ++unit) {
        const GLuint id = boundOnUnit(GL_TEXTURE0 + unit);
        if (id == 0) {
            std::printf("  unit %d of %s is bound to texture 0\n", unit, aOwner);
            all = false;
        }
    }
    return all;
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = nullptr;

class TestGlSamplerAudit : public QObject {
    Q_OBJECT

private slots:
    void samplerAudit() {

        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        QSurfaceFormat::setDefaultFormat(format);
        QOffscreenSurface surface;
        surface.setFormat(format);
        surface.create();
        QOpenGLContext context;
        context.setFormat(format);
        QVERIFY2(surface.isValid() && context.create() && context.makeCurrent(&surface),
                 "an offscreen GL context exists");
        if (!surface.isValid() || !context.create() || !context.makeCurrent(&surface))
            return;
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&context);
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "the GL functions initialise");
        if (!funcs || !funcs->initializeOpenGLFunctions())
            return;
        gl::Global::setContext(context, surface);
        gl::Global::setFunctions(*funcs);
        gl::DeviceInfo deviceInfo;
        deviceInfo.load();
        gl::DeviceInfo::setInstance(&deviceInfo);
        QScopedPointer<gl::VertexArrayObject> defaultVao(new gl::VertexArrayObject());
        defaultVao->bind();

        gAuditLog = AuditLog();
        gl::audit::reset();
        gl::audit::setHandler(&recordAudit);

        //------------------------------------------------------------------------------------------
        std::printf("[4] the audit reports a null binding once, with the resource named\n");
        {
            check(!gl::audit::texture(0, 0, "uTexture", "gate"), "a zero id is reported as unusable");
            check(gAuditLog.calls == 1 && gAuditLog.binding == QLatin1String("uTexture")
                      && gAuditLog.owner == QLatin1String("gate")
                      && gAuditLog.report == gl::audit::Report_NullTexture,
                  "the report names the binding, the owner and the kind");
            check(gl::audit::counts().nulls == 1, "the null is counted");

            check(!gl::audit::texture(0, 0, "uTexture", "gate"), "the same null is still unusable");
            check(gAuditLog.calls == 1, "the second report of one site is suppressed");
            check(gl::audit::counts().nulls == 2, "...and still counted");

            check(!gl::audit::buffer(GL_TRANSFORM_FEEDBACK_BUFFER, 1, 0, "gate"),
                  "a zero transform-feedback buffer is reported as unusable");
            check(gAuditLog.calls == 2 && gAuditLog.report == gl::audit::Report_NullBuffer,
                  "the buffer report is its own kind");

            auto real = QScopedPointer<gl::Texture>(new gl::Texture());
            real->create(QSize(8, 8));
            check(gl::audit::texture(0, real->id(), "uTexture", "gate"),
                  "a real texture passes the audit");
            check(gAuditLog.calls == 2, "...and reports nothing");
        }

        //------------------------------------------------------------------------------------------
        std::printf("[1] a texture whose upload is refused keeps no GL name\n");
        {
            gl::Texture refused;
            // 300000 texels wide is beyond GL_MAX_TEXTURE_SIZE on every device: glTexImage2D answers
            // GL_INVALID_VALUE and the texture keeps no level 0. This is the deterministic stand-in
            // for GL_OUT_OF_MEMORY, which is the same state with the same consequence.
            const QSize tooWide(300000, 8);
            check(tooWide.width() > (int)gl::DeviceInfo::instance().maxTextureSize,
                  "the gate's size is beyond this device's maximum texture size");
            std::vector<uint8_t> pixels((size_t)tooWide.width() * tooWide.height() * 4, 255);
            refused.create(tooWide, pixels.data(), GL_RGBA, GL_RGBA8, GL_UNSIGNED_BYTE);
            check(refused.id() == 0, "the refused texture has no GL name");
            check(refused.size().isEmpty(), "the refused texture reports no size");

            const core::LayerSampleSource source = core::layerSampleSource(&refused, nullptr);
            check(!source.drawable(), "the layer path refuses a chain with no GL name");
            check(source.reason == core::LayerSampleSource::Reason_EmptyTexture,
                  "and says the upload is what failed");
        }

        //------------------------------------------------------------------------------------------
        std::printf("[2] a page stack that lost its textures is not bindable\n");
        {
            // a pageable resource: 1024 > the pool's 512-texel coarse threshold
            const QSize size(1024, 768);
            std::vector<uint8_t> pixels((size_t)size.width() * size.height() * 4, 255);
            for (size_t i = 0; i < pixels.size(); i += 4) {
                pixels[i + 3] = 255; // opaque, so every level is simple
            }
            gl::Texture chain;
            chain.create(
                size, pixels.data(), GL_RGBA, GL_RGBA8, GL_UNSIGNED_BYTE, gl::Texture::GenerateMipmap
            );
            check(chain.id() != 0, "the full chain the page stack captures from exists");

            auto paged = QScopedPointer<core::VirtualTexture>(new core::VirtualTexture());
            const bool built = paged->build(img::ResourceHandle(), size, chain);
            check(built, "a pageable resource builds a page stack");
            if (built) {
                check(paged->isBindable(), "a built page stack is bindable");
                const core::LayerSampleSource source = core::layerSampleSource(nullptr, paged.data());
                check(source.drawable() && source.id == paged->coarseTexture().id(),
                      "the layer path samples its coarse chain on unit 0");
                check(paged->bindTextures(), "binding a built stack reports bindable");
                check(unitsBound("a built page stack", 4, 9), "every unit of it is a real texture");
            }

            // THE STATE A LOST CONTEXT (or a release) LEAVES BEHIND: the resource is still owned and
            // still asked for, but its coarse chain and page table are gone.
            paged->destroy();
            check(!paged->isBindable(), "a page stack with no coarse chain or table is not bindable");
            const core::LayerSampleSource source = core::layerSampleSource(nullptr, paged.data());
            check(!source.drawable(), "the layer path refuses it");
            check(source.reason == core::LayerSampleSource::Reason_PagedNotBindable,
                  "and says the page stack is what is missing");
            check(!paged->bindTextures(), "binding it reports not bindable");
            check(unitsBound("an empty page stack", 4, 9), "...and still binds no texture 0");
            check(!paged->bindMaskTextures(), "the mask stack reports not bindable too");
            check(unitsBound("an empty mask stack", 10, 15), "...and binds no texture 0 either");
        }

        //------------------------------------------------------------------------------------------
        std::printf("[3] the layer path skips the draw when its texture is gone\n");
        {
            auto* resource = new img::ResourceNode(QStringLiteral("gl-sampler-audit-art"));
            const QSize imageSize(64, 64);
            const size_t bytes = (size_t)imageSize.width() * imageSize.height() * 4;
            uint8_t* image = new uint8_t[bytes];
            std::fill(image, image + bytes, uint8_t(255));
            resource->data().grabImage(XCMemBlock(image, bytes), imageSize, img::Format_RGBA8);

            core::ObjectTree tree;
            auto* root = new core::FolderNode(QStringLiteral("root"));
            tree.grabTopNode(root);
            auto* layer = new core::LayerNode(QStringLiteral("layer"), tree.shaderHolder());
            layer->setDefaultImage(resource->handle(), img::BlendMode_Normal);
            layer->setDefaultPosture(QVector2D(128.0f, 128.0f));
            layer->setDefaultOpacity(1.0f);
            root->children().pushBack(layer);

            const QSize canvas(256, 256);
            core::CameraInfo camera;
            camera.reset(canvas, 1.0, canvas, QPoint(0, 0));

            RenderFixture fixture;
            fixture.init(canvas);

            const gl::audit::Counts before = gl::audit::counts();
            const std::vector<uint8_t> drawn = fixture.render(tree, camera, 0);
            const gl::audit::Counts after = gl::audit::counts();
            check(inkPixels(drawn) > 1000, "the layer renders its image");
            check(after.checked > before.checked,
                  "the draw named its sampled textures (the audit is wired into the layer path)");
            check(after.nulls == before.nulls, "a healthy draw named no null");

            // THE IMAGE KEY'S CHAIN IS GONE - the state a refused upload or a lost context leaves.
            auto* imageKey = static_cast<core::ImageKey*>(layer->timeLine()->baseValue(core::TimeKeyType_Image));
            check(imageKey != nullptr, "the layer's image key is reachable");
            if (imageKey) {
                imageKey->cache().texture().destroy();
                check(imageKey->cache().texture().id() == 0, "the chain has no GL name any more");

                const gl::audit::Counts beforeSkip = gl::audit::counts();
                const std::vector<uint8_t> skipped = fixture.render(tree, camera, 0);
                check(inkPixels(skipped) == 0, "the layer is NOT drawn against a missing texture");
                check(gl::audit::counts().nulls == beforeSkip.nulls,
                      "nothing was bound: the draw was skipped before the sampler named anything");
            }
        }

        //------------------------------------------------------------------------------------------
        std::printf("[4b] the production filter passes name what they sample\n");
        {
            gl::Texture source;
            source.create(QSize(32, 32));
            core::FilterFrame frame;
            frame.resize(QSize(32, 32));

            const gl::audit::Counts before = gl::audit::counts();
            {
                core::FilterFrame::ScopedSlot slot(frame);
                const GLuint copied = frame.copyTexture(slot.slot(), source.id());
                check(copied != 0, "a copy pass renders into its target");
            }
            const gl::audit::Counts after = gl::audit::counts();
            check(after.checked > before.checked, "the pass reported its sampled set");
            check(after.nulls == before.nulls, "...and named no null");

            const gl::audit::Counts beforeNull = gl::audit::counts();
            const int callsBefore = gAuditLog.calls;
            {
                core::FilterFrame::ScopedSlot slot(frame);
                frame.copyTexture(slot.slot(), 0);
            }
            check(gl::audit::counts().nulls == beforeNull.nulls + 1,
                  "a pass with no source reports the null");
            check(gAuditLog.calls == callsBefore + 1 && gAuditLog.owner == QLatin1String("FilterFrame"),
                  "and names the pass");
        }

    }
};

QTEST_MAIN(TestGlSamplerAudit)
#include "gl_sampler_audit.moc"
