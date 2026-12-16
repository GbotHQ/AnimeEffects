#include "gui/export/ExportPreview.h"

#include <QDir>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_4_0_Core>
#include <QThread>
#include <QUrl>
#include <QVariantMap>
#include <QtMath>

#include <algorithm>
#include <cmath>

#include <QFileInfo>

#include "core/Animator.h"
#include "core/Project.h"
#include "ctrl/ProjectLoader.h"
#include "ctrl/export/ExportPreviewFrames.h"
#include "ctrl/export/ExportRenderer.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "gui/export/ExportQueue.h"
#include "gui/export/ExportQueueStore.h"
#include "gui/export/ExportWorkerGl.h"
#include "media/GifEncoder.h"
#include "media/VideoEncoder.h" // fitImage, FitMode
#include "util/IProgressReporter.h"

namespace gui {

namespace {

// The thumbnail budget, in device pixels. A strip tile is at most ~200 logical
// px, which is 400 on a 2x display; 480 keeps a little room for a lone large
// still without making a huge document allocate a huge target.
constexpr int kPreviewMaxOrigin = 480;

QString sizeKey(const QSize& aSize) {
    return QStringLiteral("%1x%2").arg(aSize.width()).arg(aSize.height());
}

class PreviewAnimator : public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

class PreviewReporter : public util::IProgressReporter {
public:
    explicit PreviewReporter(std::atomic<bool>& aCancel) : mCancel(aCancel) {}
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override {
        return mCancel.load(std::memory_order_relaxed);
    }

private:
    std::atomic<bool>& mCancel;
};

// The exact rule EncoderSink uses, so a preview's margins are the file's.
QImage fitPreview(const QImage& aImage, const QSize& aTarget, media::FitMode aFit,
                  const QColor& aFill) {
    if (aImage.size() == aTarget) return aImage;
    if (aFit == media::FitMode::None) {
        return aImage.scaled(aTarget, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return media::fitImage(aImage, aTarget, aFit, aFill);
}

} // namespace

ExportPreview::ExportPreview(QObject* aParent) : QObject(aParent) {
    mTempDir.setAutoRemove(true);
}

ExportPreview::~ExportPreview() {
    mHasPending = false;
    if (mCancel) mCancel->store(true);
    if (mThread) {
        mThread->wait();
        delete mThread;
        mThread = nullptr;
    }
    if (mWorkerSurface) {
        delete mWorkerSurface;
        mWorkerSurface = nullptr;
    }
}

bool ExportPreview::available() const {
    return mProject != nullptr && mTempDir.isValid();
}

void ExportPreview::setQueue(ExportQueue* aQueue) {
    if (mQueue == aQueue) return;
    if (mQueue) QObject::disconnect(mQueue.data(), nullptr, this, nullptr);
    mQueue = aQueue;
    if (mQueue) {
        connect(mQueue.data(), &ExportQueue::currentChanged, this, [this]() {
            if (mQueue && mQueue->running()) stopNow();
        });
    }
}

void ExportPreview::request(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest& aRequest) {
    if (!available()) return;
    // The export queue's worker uses the same shared textures; only one may render.
    if (mQueue && mQueue->running()) return;

    // A plan that cannot run has no pixels to preview. The page states the reason
    // in the field and the footer; a second copy in the strip is noise.
    if (!aPlan.ok()) {
        ++mGeneration;
        mHasPending = false;
        mSignature.clear();
        if (mCancel) mCancel->store(true);
        if (!mFrames.isEmpty()) {
            mFrames.clear();
            emit framesChanged();
        }
        if (mSampleCount != 0 || mAspect != 1.0) {
            mSampleCount = 0;
            mAspect = 1.0;
            emit shapeChanged();
        }
        setError(QString());
        return;
    }

    const int sourceFps = aRequest.sourceFps > 0
                              ? aRequest.sourceFps
                              : std::max(1, mProject->attribute().fps());
    const int outputFrames = ctrl::exporting::ExportRenderer::outputFrameCount(aPlan, sourceFps);
    if (outputFrames <= 0) {
        ++mGeneration;
        mHasPending = false;
        mSignature.clear();
        if (mCancel) mCancel->store(true);
        if (!mFrames.isEmpty()) {
            mFrames.clear();
            emit framesChanged();
        }
        mSampleCount = 0;
        emit shapeChanged();
        setError(QString());
        return;
    }

    // First/middle/last OF THE OUTPUT. The rule lives in ExportPreviewFrames.h
    // so the gate can prove the samples follow the plan's selection; the strip's
    // captions then name the selected PROJECT frame each one shows.
    const QList<int> sampleFrames = ctrl::exporting::previewOutputFrames(outputFrames);

    // The visual signature: everything that changes the sample pixels. A name,
    // a folder, an overwrite policy or a preference edit leaves it untouched and
    // does not restart the renderer while the user types.
    QStringList signatureParts;
    signatureParts << aPlan.error << QString::number(int(aPlan.artifact)) << sizeKey(aPlan.size)
                   << sizeKey(aPlan.renderSize) << QString::number(aPlan.fps)
                   << QString::number(aPlan.alphaEnabled ? 1 : 0)
                   << QString::number(int(aPlan.config.fit))
                   << QString::number(uint(aRequest.viewportBackground.rgba()));
    // A GIF's samples go through the palette/dither the file will use, so those
    // settings change the pixels and belong to the signature (a loop count does
    // not).
    if (aPlan.gifPath) {
        signatureParts << aPlan.config.encOptions.value(QStringLiteral("palette"))
                       << QString::number(aRequest.gifDither)
                       << QString::number(aRequest.gifPaletteMode)
                       << aRequest.gifPalettePath;
    }
    for (int frame : aPlan.selection.indices()) signatureParts << QString::number(frame);
    for (int frame : sampleFrames) signatureParts << QString::number(frame);
    const QString signature = signatureParts.join(QLatin1Char('/'));

    const qreal aspect = aPlan.size.height() > 0
                             ? qreal(aPlan.size.width()) / aPlan.size.height()
                             : 1.0;
    if (mSampleCount != sampleFrames.size() || !qFuzzyCompare(mAspect, aspect)) {
        mSampleCount = sampleFrames.size();
        mAspect = aspect;
        emit shapeChanged();
    }

    if (signature == mSignature && !mFrames.isEmpty() && mErrorText.isEmpty()) return;

    Job job;
    job.plan = aPlan;
    job.request = aRequest;
    job.sourceFps = sourceFps;
    job.outputFrames = sampleFrames;
    job.signature = signature;
    job.generation = ++mGeneration;
    job.snapshotPath = QDir(mTempDir.path()).filePath(
        QStringLiteral("preview-project-%1.anie").arg(job.generation));
    QString snapshotError;
    if (!exportstore::saveProjectSnapshot(job.snapshotPath, *mProject, &snapshotError)) {
        mHasPending = false;
        mSignature.clear();
        if (!mFrames.isEmpty()) {
            mFrames.clear();
            emit framesChanged();
        }
        setError(tr("The preview could not snapshot the document. (%1)").arg(snapshotError));
        return;
    }
    mSignature = signature;
    setError(QString());
    cleanupSnapshots();

    mPending = job;
    mHasPending = true;

    if (mThread) {
        // The newest request wins. The frame boundary is the safe point: a GL
        // frame is not interruptible, and a 480 px render is short.
        if (mCancel) mCancel->store(true);
        return;
    }
    startNext();
}

void ExportPreview::stopNow() {
    mHasPending = false;
    // A stop is not a request to continue: a result that arrives after it must
    // not replace the frames, and a later identical plan must be able to render.
    ++mGeneration;
    mSignature.clear();
    if (mThread && mCancel) mCancel->store(true);
    if (mThread) mThread->wait();
    cleanupSnapshots();
}

void ExportPreview::cleanupSnapshots() {
    if (!mTempDir.isValid()) return;
    QDir dir(mTempDir.path());
    const QString keepCurrent =
        QStringLiteral("preview-project-%1.anie").arg(mGeneration);
    const QString keepPending = mHasPending
                                    ? QStringLiteral("preview-project-%1.anie")
                                          .arg(mPending.generation)
                                    : QString();
    for (const QString& name : dir.entryList({QStringLiteral("preview-project-*.anie")},
                                             QDir::Files)) {
        if (name == keepCurrent || name == keepPending) continue;
        dir.remove(name);
    }
}

void ExportPreview::startNext() {
    if (!mHasPending || !mProject) return;
    Job job = mPending;
    mHasPending = false;

    QOffscreenSurface* surface = nullptr;
    QOpenGLContext* context = nullptr;
    QString glError;
    if (!worker_gl::createIndependent(&surface, &context, &glError)) {
        mSignature.clear();
        if (!mFrames.isEmpty()) {
            mFrames.clear();
            emit framesChanged();
        }
        setError(glError);
        return;
    }
    mWorkerSurface = surface;

    mCancel = std::make_shared<std::atomic<bool>>(false);
    mResult = std::make_shared<Result>();
    mResult->generation = job.generation;
    const auto cancel = mCancel;
    const auto result = mResult;
    const QString directory = mTempDir.path();

    QThread* thread = QThread::create(
        [job, directory, cancel, result, context, surface]() {
            renderJob(job, directory, *cancel, *result, context, surface);
        });
    thread->setObjectName(QStringLiteral("ae-export-preview"));
    mThread = thread;
    context->moveToThread(thread);
    connect(thread, &QThread::finished, this, &ExportPreview::onThreadFinished);
    emit renderingChanged();
    thread->start();
}

void ExportPreview::onThreadFinished() {
    if (mThread) {
        mThread->deleteLater();
        mThread = nullptr;
    }
    if (mWorkerSurface) {
        delete mWorkerSurface;
        mWorkerSurface = nullptr;
    }
    emit renderingChanged();

    const auto result = mResult;
    mResult.reset();
    mCancel.reset();

    // A result from a plan the form has already left is not this page's answer.
    if (result && result->generation == mGeneration) {
        const bool hadFrames = !mFrames.isEmpty();
        mFrames = result->frames;
        setError(result->error);
        if (hadFrames || !mFrames.isEmpty()) emit framesChanged();
        if (!result->error.isEmpty() || mFrames.isEmpty()) {
            // Let the same plan try again: a failure is not a signature.
            mSignature.clear();
        } else {
            // Drop the previous generation's files; QML has already decoded the
            // ones on screen, so removing them cannot blank the new strip.
            const QString prefix = QStringLiteral("preview-%1-").arg(result->generation);
            QDir dir(mTempDir.path());
            for (const QString& name :
                 dir.entryList({QStringLiteral("preview-*.png")}, QDir::Files)) {
                if (!name.startsWith(prefix)) dir.remove(name);
            }
        }
    }

    cleanupSnapshots();
    if (mHasPending) startNext();
}

void ExportPreview::setError(const QString& aText) {
    if (mErrorText == aText) return;
    mErrorText = aText;
    emit errorTextChanged();
}

void ExportPreview::renderJob(const Job& aJob, const QString& aDirectory,
                              std::atomic<bool>& aCancel, Result& aResult,
                              QOpenGLContext* aContext, QOffscreenSurface* aSurface) {
    if (aJob.snapshotPath.isEmpty()) {
        aResult.error = tr("The preview has no document snapshot to render.");
        delete aContext;
        return;
    }
    if (!aContext || !aSurface) {
        aResult.error = tr("The preview could not create a GL context.");
        delete aContext;
        return;
    }

    QOpenGLFunctions_4_0_Core functions;
    QString glError;
    if (!worker_gl::makeCurrent(aContext, aSurface, &functions, &glError)) {
        aResult.error = glError;
        delete aContext;
        return;
    }

    gl::Global::setFunctions(functions);
    gl::Global::setContext(*aContext, *aSurface);
    gl::DeviceInfo deviceInfo;
    deviceInfo.load();
    gl::DeviceInfo::setInstance(&deviceInfo);
    {
        PreviewAnimator animator;
        core::Project project(aJob.snapshotPath, animator, nullptr);
        PreviewReporter reporter(aCancel);
        ctrl::ProjectLoader loader;
        const bool loaded = loader.load(aJob.snapshotPath, project, deviceInfo, reporter);
        if (!loaded) {
            if (!aCancel.load()) {
                const QString detail = loader.log().join(QLatin1Char('\n'));
                aResult.error = detail.isEmpty()
                                    ? tr("The preview could not open its document snapshot.")
                                    : tr("The preview could not open its document snapshot. (%1)")
                                          .arg(detail);
            }
        } else if (!aCancel.load()) {
        ctrl::exporting::ExportRenderer renderer;
        ctrl::exporting::ExportError error;
        if (renderer.beginPreview(aJob.plan, aJob.request, &project, kPreviewMaxOrigin, &error)) {
            const QSize renderedSize = renderer.renderSize();
            const QSize planRender = aJob.plan.renderSize.isValid()
                                         ? aJob.plan.renderSize
                                         : aJob.plan.size;
            // The final artifact's size at the preview's scale. For a Free or Max
            // rule the render IS the artifact; an Exact rule pads/crops to a
            // different size, and the preview must show those margins.
            QSize finalSize = renderedSize;
            if (aJob.plan.size != planRender && !planRender.isEmpty()) {
                const double scale =
                    double(std::max(renderedSize.width(), renderedSize.height()))
                    / double(std::max(planRender.width(), planRender.height()));
                finalSize = QSize(std::max(1, qRound(aJob.plan.size.width() * scale)),
                                  std::max(1, qRound(aJob.plan.size.height() * scale)));
            }
            const QColor fill =
                aJob.plan.alphaEnabled ? QColor() : aJob.request.viewportBackground;

            QDir dir(aDirectory);
            QVector<QImage> images;
            QVector<int> projectFrames;
            for (int index : aJob.outputFrames) {
                if (aCancel.load()) break;
                QImage image;
                ctrl::exporting::ExportError renderError;
                if (!renderer.render(index, &image, &renderError)) {
                    aResult.error = renderError.message;
                    break;
                }
                images.append(fitPreview(image, finalSize, aJob.plan.config.fit, fill));
                projectFrames.append(
                    ctrl::exporting::previewProjectFrame(aJob.plan, aJob.sourceFps, index));
            }

            // A GIF's file is the palette-mapped image, not the render: show the
            // mapping (Global: one table from these samples; Local: each frame's
            // own). The strip's header states the palette is sampled.
            if (aJob.plan.gifPath && !images.isEmpty()) {
                media::GifEncoder::Config gif;
                gif.fps = std::max(1, aJob.plan.fps);
                gif.transparent = aJob.plan.alphaEnabled;
                bool hasPalette = false;
                const int palette =
                    aJob.plan.config.encOptions.value(QStringLiteral("palette")).toInt(&hasPalette);
                gif.maxColours = hasPalette ? std::clamp(palette, 2, 256) : 256;
                gif.paletteMode = aJob.request.gifPaletteMode == 1
                                      ? media::GifEncoder::PaletteMode::Local
                                      : media::GifEncoder::PaletteMode::Global;
                gif.palettePath = aJob.request.gifPalettePath;
                gif.dither = aJob.request.gifDither == 0
                                 ? media::GifEncoder::DitherMode::None
                                 : (aJob.request.gifDither == 2
                                        ? media::GifEncoder::DitherMode::Ordered
                                        : media::GifEncoder::DitherMode::Diffusion);
                for (int i = 0; i < images.size(); ++i) {
                    const QImage mapped = media::GifEncoder::previewFrame(images, i, gif);
                    if (!mapped.isNull()) images[i] = mapped;
                }
            }

            for (int i = 0; i < images.size() && aResult.error.isEmpty(); ++i) {
                const QString path = dir.filePath(QStringLiteral("preview-%1-%2.png")
                                                      .arg(aJob.generation)
                                                      .arg(aJob.outputFrames.at(i)));
                if (!images.at(i).save(path, "PNG")) {
                    aResult.error = tr("The preview could not write its image.");
                    break;
                }
                QVariantMap entry;
                entry.insert(QStringLiteral("url"), QUrl::fromLocalFile(path));
                entry.insert(QStringLiteral("caption"),
                             tr("Frame %1").arg(projectFrames.at(i)));
                entry.insert(QStringLiteral("frame"), projectFrames.at(i));
                aResult.frames << entry;
            }
            renderer.end();
        } else {
            aResult.error = error.message;
        }
        }
    }
    gl::DeviceInfo::setInstance(nullptr);
    gl::Global::clearContext();
    gl::Global::clearFunctions();
    aContext->doneCurrent();
    delete aContext;
}

} // namespace gui
