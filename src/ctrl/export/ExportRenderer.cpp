#include "ctrl/export/ExportRenderer.h"

#include <QCoreApplication>
#include <QOpenGLFramebufferObject>

#include <algorithm>
#include <cmath>
#include <list>
#include <memory>

#include "core/ClippingFrame.h"
#include "core/DestinationTexturizer.h"
#include "core/FilterFrame.h"
#include "core/Project.h"
#include "core/TimeInfo.h"
#include "core/VirtualTexture.h"
#include "gl/EasyTextureDrawer.h"
#include "gl/Global.h"
#include "gl/Util.h"
#include "gl/VertexArrayObject.h"
#include "util/SelectArgs.h"

namespace ctrl {
namespace exporting {
namespace {

} // namespace

struct ExportRenderer::Impl {
    typedef std::unique_ptr<QOpenGLFramebufferObject> FramebufferPtr;
    typedef std::list<FramebufferPtr> FramebufferList;

    core::Project* project = nullptr;
    QList<int> selectedFrames;
    int outputFrames = 0;
    int sourceFps = 24;
    int outputFps = 24;
    bool resample = true;
    core::TimeInfo originTimeInfo;
    QColor background;
    // The art's own size, and the (possibly reduced) size it is rendered at.
    // A full export uses the same size for both; a preview scales the origin
    // down so the target is a thumbnail, not a project-sized buffer.
    QSize nativeSize;
    QSize originSize;
    double originScale = 1.0;

    FramebufferList framebuffers;
    // A Core profile requires a bound vertex array object for EVERY draw, and
    // the transform-feedback pass that poses each mesh is a draw like any
    // other. The canvas happens to keep one bound for its own lifetime, which
    // is why an export launched from the running app worked — and why every
    // headless caller silently wrote blank files at 0% ink with no GL error to
    // show for it. An export must not depend on ambient GL state it does not
    // own, so it owns this one and gives the previous binding back.
    QScopedPointer<gl::VertexArrayObject> exportVAO;
    GLint previousVAO = 0;

    QScopedPointer<core::ClippingFrame> clippingFrame;
    QScopedPointer<core::FilterFrame> filterFrame;
    QScopedPointer<core::DestinationTexturizer> destinationTexturizer;
    gl::EasyTextureDrawer textureDrawer;

    void clearBackground() {
        // An invalid colour is the transparent export's clear. An opaque export
        // forces alpha 1: an alpha-less artifact has no plane for a translucent
        // background, and the viewport paints the colour opaque whatever the
        // picker's own alpha is.
        if (background.isValid()) {
            gl::Util::clearColorBuffer(background.redF(), background.greenF(),
                                       background.blueF(), 1.0f);
        } else {
            gl::Util::clearColorBuffer(0.0, 0.0, 0.0, 0.0);
        }
    }

    void destroyFramebuffers() {
        for (auto& fbo : framebuffers) fbo.reset();
        framebuffers.clear();
    }

    void releaseVAO() {
        if (exportVAO) {
            // Give the previous binding back BEFORE deleting our own: deleting a
            // bound VAO leaves the binding at 0, and a canvas that bound its VAO
            // once at initializeGL would then be drawing with none — turning a
            // completed export into a broken interactive view.
            gl::Global::functions().glBindVertexArray((GLuint)previousVAO);
            exportVAO.reset();
        }
    }

    void createFramebuffers(const QSize& aOriginSize, const QSize& aExportSize) {
        destroyFramebuffers();
        framebuffers.emplace_back(FramebufferPtr(new QOpenGLFramebufferObject(aOriginSize)));
        if (aOriginSize != aExportSize) {
            static const int kMaxCount = 3;
            QSize size = aOriginSize;
            for (int i = 0; i < kMaxCount; ++i) {
                const double scaleX = aExportSize.width() / (double)size.width();
                const double scaleY = aExportSize.height() / (double)size.height();
                const double scaleMax = std::max(scaleX, scaleY);
                if (scaleMax >= 0.5 || i == kMaxCount - 1) {
                    framebuffers.emplace_back(
                        FramebufferPtr(new QOpenGLFramebufferObject(aExportSize)));
                } else {
                    size.setWidth((int)(size.width() * 0.5));
                    size.setHeight((int)(size.height() * 0.5));
                    framebuffers.emplace_back(
                        FramebufferPtr(new QOpenGLFramebufferObject(size)));
                }
            }
        }
        for (auto& fbo : framebuffers) {
            const GLuint id = fbo->texture();
            gl::Global::Functions& ggl = gl::Global::functions();
            ggl.glBindTexture(GL_TEXTURE_2D, id);
            ggl.glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            ggl.glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            ggl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            ggl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            ggl.glBindTexture(GL_TEXTURE_2D, 0);
        }
    }

    core::TimeInfo timeInfoAt(int aOutputFrame) const {
        core::TimeInfo info = originTimeInfo;
        if (selectedFrames.isEmpty()) return info;
        const int count = int(selectedFrames.size());
        if (resample) {
            // Output frame i sits at this position in the SELECTED frame list,
            // not at i in project time: with several ranges the following
            // output frame is not frame + 1. Interpolating toward the next
            // selected frame is what makes an fps conversion smooth.
            const double position =
                (double)aOutputFrame * (double)sourceFps / (double)std::max(1, outputFps);
            int base = (int)std::floor(position);
            base = std::clamp(base, 0, count - 1);
            const int next = std::min(base + 1, count - 1);
            const double frac = std::max(0.0, position - base);
            const double frame =
                (double)selectedFrames[base]
                + frac * (double)(selectedFrames[next] - selectedFrames[base]);
            info.frame = core::Frame::fromDecimal((float)frame);
        } else {
            const int index = std::clamp(aOutputFrame, 0, count - 1);
            info.frame = core::Frame(selectedFrames[index]);
        }
        return info;
    }
};

ExportRenderer::ExportRenderer() : mImpl(new Impl()) {}
ExportRenderer::~ExportRenderer() { end(); }

int ExportRenderer::outputFrameCount(const ctrl::ExportPlan& aPlan, int aSourceFps) {
    const int selected = aPlan.selection.total();
    if (selected <= 0) return 0;
    if (aPlan.artifact == ctrl::ArtifactKind::Still) return 1;
    // A sequence writes one file per selected project frame: its timing is
    // authored where it is uploaded, so resampling it in time would change the
    // set rather than the playback rate.
    if (aPlan.artifact == ctrl::ArtifactKind::Sequence) return selected;
    return resampledFrameCount(aPlan.selection, aSourceFps, aPlan.fps);
}

bool ExportRenderer::begin(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest& aRequest,
                           core::Project* aProject, ExportError* aError) {
    return beginInternal(aPlan, aRequest, aProject, 0, aError);
}

bool ExportRenderer::beginPreview(const ctrl::ExportPlan& aPlan,
                                  const ctrl::ExportRequest& aRequest, core::Project* aProject,
                                  int aMaximumOrigin, ExportError* aError) {
    return beginInternal(aPlan, aRequest, aProject, std::max(1, aMaximumOrigin), aError);
}

bool ExportRenderer::beginInternal(const ctrl::ExportPlan& aPlan,
                                   const ctrl::ExportRequest& aRequest, core::Project* aProject,
                                   int aMaximumOrigin, ExportError* aError) {
    if (mActive) end();

    if (!aPlan.ok()) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidSpec, aPlan.error, QString()};
        }
        return false;
    }
    if (!aProject) {
        if (aError) {
            *aError = ExportError{ExportError::Internal,
                                  tr("The export renderer has no project to render."), QString()};
        }
        return false;
    }
    if (aProject->attribute().imageSize().isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidSpec, tr("The project has no frame size."),
                                  QString()};
        }
        return false;
    }

    Impl& d = *mImpl;
    d.project = aProject;
    d.selectedFrames = aPlan.selection.indices();
    d.sourceFps = aRequest.sourceFps > 0 ? aRequest.sourceFps : aProject->attribute().fps();
    d.outputFps = aPlan.fps > 0 ? aPlan.fps : d.sourceFps;
    d.resample = (aPlan.artifact == ctrl::ArtifactKind::Video);
    d.outputFrames = outputFrameCount(aPlan, d.sourceFps);
    d.originTimeInfo = aProject->currentTimeInfo();
    // The plan resolved transparency; the request carries the colour the GUI
    // resolved from the theme. An invalid colour means the artifact keeps alpha.
    d.background = aPlan.alphaEnabled ? QColor() : aRequest.viewportBackground;
    d.nativeSize = aProject->attribute().imageSize();

    if (d.selectedFrames.isEmpty() || d.outputFrames <= 0) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidSpec,
                                  tr("No frames selected for export."), QString()};
        }
        return false;
    }

    gl::Global::makeCurrent();
    d.exportVAO.reset(new gl::VertexArrayObject());
    gl::Global::functions().glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &d.previousVAO);
    d.exportVAO->bind();

    if (!d.textureDrawer.init()) {
        d.releaseVAO();
        if (aError) {
            *aError = ExportError{ExportError::Internal,
                                  tr("The export renderer could not be initialized."),
                                  QStringLiteral("EasyTextureDrawer::init() failed")};
        }
        return false;
    }

    const QSize planRender =
        (aPlan.renderSize.isValid() && !aPlan.renderSize.isEmpty()) ? aPlan.renderSize
                                                                    : aPlan.size;
    // The preview's two scales. The TARGET is the plan's render size at the
    // thumbnail's resolution; the ORIGIN keeps the art's own aspect (the camera
    // can only map it uniformly), reduced so a very large document is rastered
    // at most at the thumbnail's size. The chain then stretches origin -> target
    // exactly as a full export stretches native -> render size, which is what
    // keeps an exact-size destination's padding and a Free size's stretch
    // faithful in the preview.
    double targetScale = 1.0;
    if (aMaximumOrigin > 0) {
        const int longSide = std::max(planRender.width(), planRender.height());
        if (longSide > aMaximumOrigin) targetScale = double(aMaximumOrigin) / longSide;
    }
    double originScale = 1.0;
    if (aMaximumOrigin > 0) {
        const int longSide = std::max(d.nativeSize.width(), d.nativeSize.height());
        if (longSide > aMaximumOrigin) originScale = double(aMaximumOrigin) / longSide;
    }
    d.originScale = originScale;
    d.originSize = QSize(std::max(1, qRound(d.nativeSize.width() * originScale)),
                         std::max(1, qRound(d.nativeSize.height() * originScale)));
    const QSize renderTarget(std::max(1, qRound(planRender.width() * targetScale)),
                             std::max(1, qRound(planRender.height() * targetScale)));
    d.createFramebuffers(d.originSize, renderTarget);

    d.clippingFrame.reset(new core::ClippingFrame());
    d.clippingFrame->resize(d.originSize);
    d.filterFrame.reset(new core::FilterFrame());
    d.filterFrame->resize(d.originSize);
    d.destinationTexturizer.reset(new core::DestinationTexturizer());
    d.destinationTexturizer->resize(d.originSize);

    mActive = true;
    return true;
}

bool ExportRenderer::render(int aOutputFrame, QImage* aImage, ExportError* aError) {
    if (!mActive || !aImage) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The export renderer is not running."),
                                  QString()};
        }
        return false;
    }
    Impl& d = *mImpl;
    if (aOutputFrame < 0 || aOutputFrame >= d.outputFrames) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The render frame is out of range."),
                                  QStringLiteral("frame %1 of %2")
                                      .arg(aOutputFrame)
                                      .arg(d.outputFrames)};
        }
        return false;
    }

    core::Project& project = *d.project;
    const core::TimeInfo timeInfo = d.timeInfoAt(aOutputFrame);
    // The framebuffer the camera draws into: the art's own size for an export,
    // the reduced origin for a preview (see beginPreview).
    const QSize originSize = d.originSize;

    gl::Global::makeCurrent();
    gl::Global::Functions& ggl = gl::Global::functions();

    d.clippingFrame->clearTexture();
    d.clippingFrame->resetClippingId();
    d.filterFrame->clearAll();
    d.destinationTexturizer->clearTexture();

    if (!d.framebuffers.front()->bind()) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The render target could not be bound."),
                                  QString()};
        }
        return false;
    }

    gl::Util::setViewportAsActualPixels(originSize);
    d.clearBackground();
    gl::Util::resetRenderState();

    core::RenderInfo renderInfo;
    renderInfo.camera.reset(originSize, 1.0, d.nativeSize, QPoint());
    if (d.originScale != 1.0) {
        // reset() leaves the camera at 1:1. A reduced origin must still show the
        // WHOLE art, so scale it down and re-centre on the origin's own centre.
        renderInfo.camera.setScale(d.originScale);
        renderInfo.camera.setCenter(QVector2D(originSize.width() * 0.5f,
                                              originSize.height() * 0.5f));
    }
    renderInfo.time = timeInfo;
    renderInfo.framebuffer = d.framebuffers.front()->handle();
    renderInfo.dest = d.framebuffers.front()->texture();
    renderInfo.isGrid = false;
    renderInfo.clippingId = 0;
    renderInfo.clippingFrame = d.clippingFrame.data();
    renderInfo.destTexturizer = d.destinationTexturizer.data();
    renderInfo.filterFrame = d.filterFrame.data();
    renderInfo.opacityScale = 1.0f;

    XC_ASSERT(renderInfo.framebuffer != 0);
    XC_ASSERT(renderInfo.dest != 0);

    // An export cannot wait two frames for a demand readback the way the
    // viewport can: each frame is written once. Run a demand-only pass for this
    // frame's exact camera, synchronise the paged textures, then render the
    // frame against pages that are already resident.
    if (gl::PagePool::enabled()) {
        core::RenderInfo demandInfo = renderInfo;
        demandInfo.demandOnly = true;
        core::VirtualTexture::beginFrame();
        project.objectTree().render(demandInfo, true);
        core::VirtualTexture::endFrame();
        core::VirtualTexture::synchronize();
        core::VirtualTexture::beginFrame();
    }
    project.objectTree().render(renderInfo, true);
    if (gl::PagePool::enabled()) core::VirtualTexture::endFrame();

    if (!d.framebuffers.front()->release()) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The render target could not be released."),
                                  QString()};
        }
        return false;
    }

    // The scaling chain is part of the render, not of the sink: the frames must
    // leave at the render size with the same filtering the viewport path uses.
    {
        QOpenGLFramebufferObject* prev = nullptr;
        for (auto& fbo : d.framebuffers) {
            if (prev) {
                fbo->bind();
                gl::Util::setViewportAsActualPixels(fbo->size());
                d.clearBackground();
                d.textureDrawer.draw(prev->texture());
                fbo->release();
            }
            prev = fbo.get();
        }
    }

    *aImage = d.framebuffers.back()->toImage();
    ggl.glFlush();
    return !aImage->isNull();
}

int ExportRenderer::frameCount() const { return mImpl->outputFrames; }

QSize ExportRenderer::renderSize() const {
    if (!mImpl->framebuffers.empty()) return mImpl->framebuffers.back()->size();
    return QSize();
}

void ExportRenderer::end() {
    if (!mActive) return;
    Impl& d = *mImpl;
    gl::Global::makeCurrent();
    d.destroyFramebuffers();
    d.releaseVAO();
    d.clippingFrame.reset();
    d.filterFrame.reset();
    d.destinationTexturizer.reset();
    d.project = nullptr;
    d.selectedFrames.clear();
    d.outputFrames = 0;
    d.nativeSize = QSize();
    d.originSize = QSize();
    d.originScale = 1.0;
    mActive = false;
}

} // namespace exporting
} // namespace ctrl
