#include "ctrl/export/ExportJob.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QTextStream>

#include <algorithm>

#include "core/Project.h"
#include "ctrl/export/AudioTimeline.h"
#include "ctrl/export/CapController.h"
#include "ctrl/export/EncoderOptions.h"
#include "ctrl/export/EncoderSink.h"
#include "ctrl/export/ExportPlanner.h"
#include "ctrl/export/ExportRenderer.h"
#include "ctrl/export/ExportVerifier.h"
#include "ctrl/export/FrameStore.h"
#include "ctrl/export/GifSink.h"
#include "ctrl/export/OutputTransaction.h"
#include "ctrl/export/SequenceSink.h"
#include "ctrl/export/StillSink.h"
#include "ctrl/export/VideoSink.h"

namespace ctrl {
namespace exporting {
namespace {

QString artifactName(const ctrl::ExportPlan& aPlan) {
    if (aPlan.artifact == ctrl::ArtifactKind::Still) return QStringLiteral("still");
    if (aPlan.artifact == ctrl::ArtifactKind::Sequence) return QStringLiteral("sequence");
    if (aPlan.gifPath) return QStringLiteral("gif");
    return QStringLiteral("video");
}

// The container/format the artifact ACTUALLY lands in. GIF and the image
// artifacts do not carry it in plan.config.container (their branch returns
// before makeConfig), so derive it from the same facts the sink writes with.
QString producedContainer(const ctrl::ExportPlan& aPlan) {
    if (aPlan.artifact != ctrl::ArtifactKind::Video) {
        const QString suffix =
            aPlan.imageSuffix.isEmpty() ? aPlan.target.container : aPlan.imageSuffix;
        return suffix.toLower();
    }
    if (aPlan.gifPath) return QStringLiteral("gif");
    if (!aPlan.config.container.isEmpty()) return aPlan.config.container.toLower();
    if (!aPlan.target.container.isEmpty()) return aPlan.target.container.toLower();
    return ExportPlanner::artifactExtension(aPlan).toLower();
}

// The soundtrack of one encoded attempt. The mixed buffer follows the PLAN's
// frame count and rate; a fit attempt that strides the frames writes its
// survivors at fps/stride, so its video duration is frames/fps, which can differ
// from the plan's duration by the stride's ceil and integer-fps rounding. Trim
// or zero-pad the tail so the muxed audio and video end together.
QVector<float> audioForDuration(const QVector<float>& aAudio, int aChannels, int aSampleRate,
                                int aFrames, int aFps) {
    if (aAudio.isEmpty() || aChannels <= 0 || aSampleRate <= 0 || aFrames <= 0 || aFps <= 0) {
        return aAudio;
    }
    const qint64 wanted = qint64(aFrames) * aSampleRate / aFps;
    if (wanted <= 0) return QVector<float>();
    const qint64 have = aAudio.size() / aChannels;
    if (wanted == have) return aAudio;
    QVector<float> out;
    out.resize(int(wanted * aChannels));
    out.fill(0.0f);
    const qint64 copy = std::min(wanted, have);
    if (copy > 0) {
        std::copy(aAudio.cbegin(), aAudio.cbegin() + copy * aChannels, out.begin());
    }
    return out;
}

} // namespace

ExportJob::ExportJob(core::Project* aProject, ExportSpec aSpec, QObject* aParent)
    : QObject(aParent), mProject(aProject), mSpec(std::move(aSpec)) {
    qRegisterMetaType<ctrl::exporting::ExportProgress>("ctrl::exporting::ExportProgress");
    qRegisterMetaType<ctrl::exporting::ExportResult>("ctrl::exporting::ExportResult");
}

ExportJob::~ExportJob() = default;

ProjectFacts ExportJob::facts() const {
    if (mProject) {
        ProjectFacts facts;
        facts.imageSize = mProject->attribute().imageSize();
        facts.fps = mProject->attribute().fps();
        facts.frameRange = mProject->attribute().frameRange();
        return facts;
    }
    return mFacts;
}

void ExportJob::start() {
    if (mRunning) return;
    mRunning = true;
    mCanceled = false;
    mResult = ExportResult();
    mWarnings.clear();
    mLog.clear();
    mTransaction.reset();
    mElapsed.start();
    mPreviewClock.invalidate();
    mLastPreviewMs = -1000;
    emitProgress(ExportStage::Preparing, 0, 0);
    run();
    if (mRunning) {
        // run() must always conclude; a silent return here is a bug in the job,
        // not a reason to leave the caller waiting forever.
        fail(ExportError{ExportError::Internal, tr("The export stopped without a result."),
                         QString()});
    }
}

void ExportJob::cancel() { mCanceled = true; }

bool ExportJob::isCanceled() const {
    return mCanceled || (mCancelFlag && mCancelFlag->load(std::memory_order_relaxed));
}

std::unique_ptr<IEncoderSink> ExportJob::makeSink(const ctrl::ExportPlan& aPlan) {
    if (mSinkFactory) return mSinkFactory(aPlan);
    if (aPlan.artifact == ctrl::ArtifactKind::Still) {
        return std::unique_ptr<IEncoderSink>(new StillSink());
    }
    if (aPlan.artifact == ctrl::ArtifactKind::Sequence) {
        return std::unique_ptr<IEncoderSink>(new SequenceSink());
    }
    if (aPlan.gifPath) return std::unique_ptr<IEncoderSink>(new GifSink());
    return std::unique_ptr<IEncoderSink>(new VideoSink());
}

std::unique_ptr<IExportRenderer> ExportJob::makeRenderer(const ctrl::ExportPlan& aPlan) {
    if (mRendererFactory) return mRendererFactory(aPlan);
    return std::unique_ptr<IExportRenderer>(new ExportRenderer());
}

void ExportJob::emitPreview(const QImage& aFrame, const ctrl::ExportPlan& aPlan) {
    if (mPreviewSize.isEmpty() || !mPreviewSize.isValid() || aFrame.isNull()) return;
    const qint64 now = mPreviewClock.isValid() ? mPreviewClock.elapsed() : 0;
    if (mPreviewClock.isValid() && now - mLastPreviewMs < kPreviewIntervalMs) return;
    if (!mPreviewClock.isValid()) mPreviewClock.start();
    mLastPreviewMs = now;

    // The artifact's own aspect and fit, not the render frame's: an exact-size
    // destination pads the frame, and the preview must show that padding.
    const QSize artifact = aPlan.size.isEmpty() ? aFrame.size() : aPlan.size;
    if (artifact.isEmpty()) return;
    const double scale = std::min(double(mPreviewSize.width()) / double(artifact.width()),
                                  double(mPreviewSize.height()) / double(artifact.height()));
    const QSize target(std::max(1, int(std::lround(artifact.width() * scale))),
                       std::max(1, int(std::lround(artifact.height() * scale))));
    QImage preview;
    if (aPlan.config.fit == media::FitMode::None) {
        preview = aFrame.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    } else {
        const QColor fill = aPlan.alphaEnabled ? QColor() : mSpec.request.viewportBackground;
        preview = media::fitImage(aFrame, target, aPlan.config.fit, fill);
    }
    if (!preview.isNull()) emit previewFrame(preview);
}

void ExportJob::emitProgress(ExportStage aStage, int aDone, int aTotal, int aAttempt,
                             int aAttempts, int aPass, int aPasses) {
    ExportProgress progress;
    progress.stage = aStage;
    progress.framesDone = aDone;
    progress.framesTotal = aTotal;
    progress.attempt = aAttempt;
    progress.attempts = aAttempts;
    progress.pass = aPass;
    progress.passes = aPasses;
    progress.elapsedMs = mElapsed.isValid() ? mElapsed.elapsed() : 0;
    if ((aStage == ExportStage::Rendering || aStage == ExportStage::Encoding) && aDone > 0
        && aTotal > aDone) {
        progress.etaMs = progress.elapsedMs * (aTotal - aDone) / aDone;
    } else if (aStage == ExportStage::Fitting && aAttempts > aAttempt && aAttempt > 0) {
        // The fit loop's attempts are its own unit of work; its cost per attempt
        // is not constant enough to promise a time, so the count is the honest
        // progress and the ETA stays unknown.
        progress.etaMs = -1;
    }
    emit progressChanged(progress);
}

void ExportJob::appendLog(const QString& aLine) {
    if (!aLine.isEmpty()) mLog << aLine;
}

void ExportJob::writeLogFile() {
    if (mSpec.logPath.isEmpty()) return;
    const QFileInfo info(mSpec.logPath);
    if (!QDir().mkpath(info.absolutePath())) {
        mWarnings << tr("The export log could not be written to %1.").arg(mSpec.logPath);
        return;
    }
    QFile file(mSpec.logPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        mWarnings << tr("The export log could not be written to %1.").arg(mSpec.logPath);
        return;
    }
    QTextStream stream(&file);
    for (const QString& line : mLog) stream << line << '\n';
    mResult.logPath = mSpec.logPath;
}

void ExportJob::fail(const ExportError& aError) {
    mResult.status = aError.code == ExportError::Canceled ? ExportStatus::Canceled
                                                          : ExportStatus::Failed;
    mResult.error = aError;
    // A failure path that did not go through failNow() (a missing renderer,
    // an unavailable sink) must still leave no transaction temporary behind.
    if (mTransaction) mTransaction->abort();
    mResult.log = mLog.join(QLatin1Char('\n'));
    writeLogFile();
    mResult.warnings = mWarnings;
    mRunning = false;
    emitProgress(mResult.status == ExportStatus::Canceled ? ExportStage::Canceled
                                                          : ExportStage::Failed,
                 0, 0);
    emit finished(mResult);
}

void ExportJob::succeed() {
    mResult.status = ExportStatus::Ok;
    mResult.log = mLog.join(QLatin1Char('\n'));
    writeLogFile();
    mResult.warnings = mWarnings;
    mRunning = false;
    emitProgress(ExportStage::Done, mResult.files.isEmpty() ? 0 : mResult.files.first().frames,
                 0);
    emit finished(mResult);
}

void ExportJob::run() {
    const ProjectFacts projectFacts = facts();
    ExportError error;

    int exportableTracks = 0;
    for (const media::AudioMixer::Track& track : mAudioTracks) {
        if (track.enabled && !track.path.isEmpty()) ++exportableTracks;
    }
    mSpec.request.exportableAudioTracks = exportableTracks;
    mSpec.request.mute = mSpec.mute;

    ctrl::ExportPlan plan;
    if (mHasPresetPlan) {
        // The caller already planned (the legacy facade, or a form that shows
        // the plan's consequences). Fill the project facts the plan needs and
        // do not re-plan: the plan on screen IS the plan to execute.
        plan = mPresetPlan;
        mSpec.request.sourceSize = projectFacts.imageSize;
        mSpec.request.sourceFps = projectFacts.fps > 0 ? projectFacts.fps : 24;
        if (mSpec.request.fps <= 0) {
            mSpec.request.fps = plan.fps > 0 ? plan.fps : mSpec.request.sourceFps;
        }
        mSpec.request.mute = mSpec.mute;
        if (projectFacts.frameRange.min() <= projectFacts.frameRange.max()) {
            mSpec.request.playhead =
                std::clamp(mSpec.request.playhead, projectFacts.frameRange.min(),
                           projectFacts.frameRange.max());
        }
        if (!plan.ok()) {
            fail(ExportError{ExportError::InvalidSpec, plan.error, QString()});
            return;
        }
    } else if (!ExportPlanner::prepare(projectFacts, &mSpec, &plan, &error)) {
        fail(error);
        return;
    }
    mPlan = plan;

    const ctrl::ArtifactKind artifact = plan.artifact;
    const int sourceFps = mSpec.request.sourceFps > 0 ? mSpec.request.sourceFps : 24;
    const int outputFps = plan.fps > 0 ? plan.fps : sourceFps;
    int outputFrames = ExportRenderer::outputFrameCount(plan, sourceFps);
    if (outputFrames <= 0) {
        fail(ExportError{ExportError::InvalidSpec, tr("No frames selected for export."),
                         QString()});
        return;
    }
    const QSize renderSize =
        (plan.renderSize.isValid() && !plan.renderSize.isEmpty()) ? plan.renderSize : plan.size;
    const QColor background =
        plan.alphaEnabled ? QColor() : mSpec.request.viewportBackground;

    appendLog(tr("Export: %1, %2, %3").arg(plan.target.label, artifactName(plan),
                                             plan.config.container));
    for (const QString& note : plan.notes) {
        appendLog(QStringLiteral("plan: ") + note);
    }

    // ---- the output transaction -------------------------------------------
    mTransaction.reset(new OutputTransaction(
        mSpec.output, artifact, ExportPlanner::artifactExtension(plan)));
    QString transactionError;
    if (!mTransaction->prepare(&transactionError)) {
        if (mTransaction->askRequired()) {
            fail(ExportError{ExportError::OutputExists,
                             tr("The output already exists."), transactionError});
        } else {
            fail(ExportError{ExportError::InvalidOutput, transactionError, QString()});
        }
        return;
    }
    for (const QString& notice : mTransaction->notices()) {
        mWarnings << notice;
        appendLog(QStringLiteral("output: ") + notice);
    }

    const bool capped = mSpec.sizeCapBytes > 0;
    CapturePolicy capture = mSpec.output.capture;
    if ((capped || plan.twoPass) && capture == CapturePolicy::Stream) {
        // Two-pass needs the SAME frames twice. Rendering twice would be legal
        // but wastes the render and risks a document change between passes; the
        // frame store exists for exactly this.
        capture = FrameStore::bytesFor(renderSize, outputFrames) <= FrameStore::kMemoryBudget
                      ? CapturePolicy::Memory
                      : CapturePolicy::Disk;
    }
    const bool captureFrames = capture != CapturePolicy::Stream;

    // ---- renderer and sink -------------------------------------------------
    std::unique_ptr<IExportRenderer> renderer = makeRenderer(plan);
    if (!renderer) {
        fail(ExportError{ExportError::Internal, tr("The export renderer is unavailable."),
                         QString()});
        return;
    }
    if (!renderer->begin(plan, mSpec.request, mProject, &error)) {
        mTransaction->abort();
        fail(error);
        return;
    }
    if (renderer->frameCount() > 0) outputFrames = renderer->frameCount();

    // What the file actually holds. The planned values are the starting point
    // for a streaming export; a captured fit replaces them below with the
    // winning attempt's output size, frame count and rate.
    QSize producedSize = plan.size;
    int producedFrames = outputFrames;
    int producedFps = outputFps;

    FrameStore store;
    std::unique_ptr<IEncoderSink> streamSink;
    auto abortEverything = [&]() {
        if (streamSink) streamSink->abort();
        renderer->end();
        store.release();
        if (mTransaction) mTransaction->abort();
    };
    auto failNow = [&](const ExportError& aError) {
        abortEverything();
        fail(aError);
    };

    if (captureFrames) {
        if (!store.begin(capture, outputFrames, renderSize, &error)) {
            failNow(error);
            return;
        }
    } else {
        streamSink = makeSink(plan);
        if (!streamSink) {
            failNow(ExportError{ExportError::Internal, tr("The export sink is unavailable."),
                                QString()});
            return;
        }
        SinkConfig sinkConfig;
        sinkConfig.spec = mSpec;
        sinkConfig.plan = plan;
        sinkConfig.tempPath = mTransaction->tempPath();
        sinkConfig.background = background;
        sinkConfig.imageStem = mTransaction->sequenceStem();
        if (!streamSink->open(sinkConfig, &error)) {
            failNow(error);
            return;
        }
    }

    // ---- frames ------------------------------------------------------------
    for (int i = 0; i < outputFrames; ++i) {
        if (isCanceled()) {
            failNow(ExportError{ExportError::Canceled, tr("Export canceled."), QString()});
            return;
        }
        QImage image;
        if (!renderer->render(i, &image, &error)) {
            failNow(error);
            return;
        }
        emitPreview(image, plan);
        if (captureFrames) {
            if (!store.store(image, &error)) {
                failNow(error);
                return;
            }
        } else if (!streamSink->write(image, &error)) {
            failNow(error);
            return;
        }
        emitProgress(ExportStage::Rendering, i + 1, outputFrames);
    }
    renderer->end();
    if (isCanceled()) {
        failNow(ExportError{ExportError::Canceled, tr("Export canceled."), QString()});
        return;
    }

    // ---- audio -------------------------------------------------------------
    QVector<float> audio;
    int audioRate = 0;
    int audioChannels = 0;
    if (artifact == ctrl::ArtifactKind::Video && plan.audioEnabled && !mAudioTracks.isEmpty()) {
        audioRate = plan.config.audioSampleRate > 0 ? plan.config.audioSampleRate : 48000;
        audioChannels = plan.config.audioChannels > 0 ? plan.config.audioChannels : 2;
        AudioTimeline timeline(plan.selection, sourceFps, outputFps);
        QStringList audioWarnings;
        if (!timeline.mix(mAudioTracks, audioRate, audioChannels, &audio, &audioWarnings,
                          &error)) {
            failNow(error);
            return;
        }
        for (const QString& warning : audioWarnings) {
            mWarnings << warning;
            appendLog(QStringLiteral("audio: ") + warning);
        }
        if (!audioWarnings.isEmpty()) {
            appendLog(tr("Audio mixed: %1 warning(s).").arg(audioWarnings.size()));
        }
    }
    if (isCanceled()) {
        failNow(ExportError{ExportError::Canceled, tr("Export canceled."), QString()});
        return;
    }

    // ---- encode ------------------------------------------------------------
    QList<ExportFile> produced;
    if (captureFrames) {
        QString storeError;
        auto frameAt = [&](int aIndex, QImage* aImage) -> bool {
            ExportError frameError;
            if (store.frameAt(aIndex, aImage, &frameError)) return true;
            storeError = frameError.message;
            if (!frameError.detail.isEmpty()) {
                storeError += QLatin1String(": ") + frameError.detail;
            }
            return false;
        };

        QList<ExportFile> lastAttemptFiles;
        // The fit loop owns the progress STAGE ("Attempt 2 of 16"); an encode
        // inside it must not replace that with "Encoding". An uncapped export has
        // no fit loop, so there the encode reports its own stage - once for a
        // single pass, twice (and honestly twice as long) for two-pass.
        bool inFit = false;
        int passSerial = 0;
        auto encode = [&](const FitAttempt& aAttempt, qint64* aBytes, QString* aError,
                          QString* aLogNote) -> bool {
            SinkConfig baseConfig;
            baseConfig.spec = mSpec;
            baseConfig.plan = plan;
            baseConfig.plan.size = aAttempt.outputSize;
            baseConfig.plan.renderSize =
                aAttempt.artSize.isEmpty() ? renderSize : aAttempt.artSize;
            baseConfig.plan.fps = aAttempt.fps > 0 ? aAttempt.fps : plan.fps;
            baseConfig.plan.config.width = aAttempt.outputSize.width();
            baseConfig.plan.config.height = aAttempt.outputSize.height();
            baseConfig.plan.config.fps = baseConfig.plan.fps;
            if (aAttempt.quality && aAttempt.qualityValue >= 0) {
                if (aAttempt.quality->option == QLatin1String("bitrate")) {
                    // A bitrate export's knob IS the rate: writing it as an
                    // encoder option would leave the rate unchanged and every
                    // attempt identical.
                    baseConfig.plan.config.bitrate = aAttempt.qualityValue * 1000;
                } else {
                    baseConfig.plan.config.encOptions.insert(
                        aAttempt.quality->option, QString::number(aAttempt.qualityValue));
                }
            }
            baseConfig.tempPath = mTransaction->tempPath();
            baseConfig.background = background;
            baseConfig.imageStem = mTransaction->sequenceStem();
            if (plan.gifPath && aAttempt.quality && aAttempt.qualityValue > 0) {
                baseConfig.gifMaxColours = std::clamp(aAttempt.qualityValue, 2, 256);
            }
            if (plan.gifPath) baseConfig.gifDither = aAttempt.dither;

            const bool twoPass = plan.twoPass && !plan.gifPath;
            const int passCount = twoPass ? 2 : 1;
            const QString statsPath =
                twoPass
                    ? baseConfig.tempPath
                          + QStringLiteral(".pass%1.stats").arg(++passSerial)
                    : QString();

            auto emitEncoding = [&](int aPass, int aDoneThisPass) {
                if (inFit) return;
                const int total = aAttempt.frameCount * passCount;
                const int done = (aPass - 1) * aAttempt.frameCount + aDoneThisPass;
                emitProgress(ExportStage::Encoding, done, total, 0, 0, aPass, passCount);
            };

            auto writePass = [&](int aPass, ExportResult* oResult, QString* aErrorOut) -> bool {
                SinkConfig sinkConfig = baseConfig;
                sinkConfig.plan.config.pass = aPass;
                sinkConfig.plan.config.statsPath = aPass > 0 ? statsPath : QString();
                if (aPass > 0) {
                    // The statistics OPTION is per-family (x264's passlogfile,
                    // x265's own params, nothing for libvpx); the path and the
                    // pass number are only known here, so the mapping is here.
                    QString optionError;
                    ctrl::exporting::applyTwoPassStats(sinkConfig.plan.config.codec, statsPath,
                                                       aPass,
                                                       sinkConfig.plan.config.encOptions,
                                                       &optionError);
                }

                std::unique_ptr<IEncoderSink> sink = makeSink(sinkConfig.plan);
                if (!sink) {
                    if (aErrorOut) *aErrorOut = tr("The export sink is unavailable.");
                    return false;
                }
                ExportError sinkError;
                auto sinkMessage = [&]() {
                    QString message = sinkError.message;
                    if (!sinkError.detail.isEmpty()) {
                        if (!message.isEmpty()) message += QLatin1String(": ");
                        message += sinkError.detail;
                    }
                    return message;
                };
                if (!sink->open(sinkConfig, &sinkError)) {
                    if (aErrorOut) *aErrorOut = sinkMessage();
                    return false;
                }
                for (int i = 0; i < aAttempt.frameCount; ++i) {
                    // The fit loop is the one phase whose unit is a whole file: a
                    // cancel must be able to stop it between frames, not after the
                    // attempt has re-encoded everything.
                    if (isCanceled()) {
                        if (aErrorOut) *aErrorOut = tr("Export canceled.");
                        sink->abort();
                        return false;
                    }
                    QImage frame;
                    if (!aAttempt.frameAt || !aAttempt.frameAt(i, &frame)) {
                        if (aErrorOut) {
                            *aErrorOut = storeError.isEmpty()
                                             ? tr("A captured frame could not be read back.")
                                             : storeError;
                        }
                        sink->abort();
                        return false;
                    }
                    // The preview is for the file the user will get: pass 1's
                    // frames are discarded, so showing them would double the
                    // preview work for no gain.
                    if (!twoPass || aPass == 2) emitPreview(frame, sinkConfig.plan);
                    if (!sink->write(frame, &sinkError)) {
                        if (aErrorOut) *aErrorOut = sinkMessage();
                        sink->abort();
                        return false;
                    }
                    emitEncoding(std::max(1, aPass), i + 1);
                }
                if (!audio.isEmpty()) {
                    const QVector<float> attemptAudio =
                        audioForDuration(audio, audioChannels, audioRate, aAttempt.frameCount,
                                         sinkConfig.plan.fps);
                    if (!attemptAudio.isEmpty()
                        && !sink->setAudio(attemptAudio, audioChannels, audioRate, &sinkError)) {
                        if (aErrorOut) *aErrorOut = sinkMessage();
                        sink->abort();
                        return false;
                    }
                }
                ExportResult sinkResult;
                if (!sink->finish(sinkResult, &sinkError)) {
                    if (aErrorOut) *aErrorOut = sinkMessage();
                    sink->abort();
                    return false;
                }
                qint64 total = 0;
                for (const ExportFile& file : sinkResult.files) total += file.bytes;
                if (total <= 0) {
                    if (aErrorOut) *aErrorOut = tr("The encoder wrote no file.");
                    return false;
                }
                if (aLogNote) *aLogNote = sink->logNote();
                if (oResult) *oResult = sinkResult;
                return true;
            };

            ExportResult finalResult;
            if (!twoPass) {
                if (!writePass(0, &finalResult, aError)) return false;
            } else {
                // Pass 1 only writes statistics. Its own temporary file is the
                // same path pass 2 rewrites, so a failure here leaves nothing
                // that could be mistaken for a result.
                if (!writePass(1, nullptr, aError)) {
                    QFile::remove(statsPath);
                    return false;
                }
                const QFileInfo statsInfo(statsPath);
                if (!statsInfo.isFile() || statsInfo.size() <= 0) {
                    QFile::remove(statsPath);
                    if (aError) {
                        *aError = tr("The first pass wrote no statistics, so the two-pass "
                                     "encode cannot continue.");
                    }
                    return false;
                }
                appendLog(tr("Two-pass statistics: %1 bytes.").arg(statsInfo.size()));
                if (!writePass(2, &finalResult, aError)) {
                    QFile::remove(statsPath);
                    return false;
                }
                QFile::remove(statsPath);
            }

            qint64 total = 0;
            for (const ExportFile& file : finalResult.files) total += file.bytes;
            *aBytes = total;
            lastAttemptFiles = finalResult.files;
            return true;
        };

        if (capped) {
            ctrl::ExportTarget fitTarget = plan.target;
            fitTarget.caps.maxBytes = mSpec.sizeCapBytes;
            ctrl::ExportRequest fitRequest = mSpec.request;
            fitRequest.fps = plan.fps;
            fitRequest.selection = plan.selection;

            // The first attempt is already work: say so before it starts, so the
            // page never sits on the previous stage through a whole encode.
            emitProgress(ExportStage::Fitting, 0, 0, 0, CapController::kMaxAttempts);
            inFit = true;
            const ctrl::FitResult fit = CapController::run(
                fitTarget, plan, fitRequest, store.count(), frameAt, encode,
                [&](const QString& aStep, int aAttempt, int aMaxAttempts) {
                    appendLog(QStringLiteral("fit: ") + aStep);
                    emitProgress(ExportStage::Fitting, 0, 0, aAttempt, aMaxAttempts);
                },
                [&]() { return isCanceled(); },
                [&]() { mTransaction->clearTemporaryOutput(); });
            inFit = false;

            if (fit.canceled || isCanceled()) {
                failNow(ExportError{ExportError::Canceled, tr("Export canceled."), QString()});
                return;
            }
            mResult.attempts = fit.attempts;
            if (!fit.ok) {
                failNow(ExportError{ExportError::EncodeFailed,
                                    tr("The export could not meet the size limit."),
                                    fit.error});
                return;
            }
            produced = lastAttemptFiles;
            producedSize = fit.finalSize.isValid() && !fit.finalSize.isEmpty()
                               ? fit.finalSize
                               : plan.size;
            producedFrames = fit.finalFrames > 0 ? fit.finalFrames : store.count();
            producedFps = fit.finalFps > 0 ? fit.finalFps : outputFps;
            appendLog(tr("Fitted in %1 attempt(s).").arg(fit.attempts));
        } else {
            // Capture without a cap: a two-pass export for a caller that asked
            // for the frames to be held (the fit loop is the usual reason).
            FitAttempt attempt;
            attempt.frameCount = store.count();
            attempt.frameAt = frameAt;
            attempt.outputSize = plan.size;
            attempt.stride = 1;
            attempt.fps = outputFps;
            attempt.qualityValue = -1;
            attempt.phase = QStringLiteral("initial");
            qint64 bytes = 0;
            QString encodeError;
            QString logNote;
            if (!encode(attempt, &bytes, &encodeError, &logNote)) {
                if (isCanceled()) {
                    failNow(ExportError{ExportError::Canceled, tr("Export canceled."),
                                        QString()});
                } else {
                    failNow(ExportError{ExportError::EncodeFailed, encodeError, QString()});
                }
                return;
            }
            mResult.attempts = 1;
            produced = lastAttemptFiles;
            producedSize = attempt.outputSize;
            producedFrames = attempt.frameCount;
            producedFps = attempt.fps > 0 ? attempt.fps : outputFps;
        }
    } else {
        if (!audio.isEmpty()) {
            const QVector<float> streamAudio =
                audioForDuration(audio, audioChannels, audioRate, outputFrames, outputFps);
            if (!streamAudio.isEmpty()
                && !streamSink->setAudio(streamAudio, audioChannels, audioRate, &error)) {
                failNow(error);
                return;
            }
        }
        ExportResult sinkResult;
        if (!streamSink->finish(sinkResult, &error)) {
            failNow(error);
            return;
        }
        mResult.attempts = 1;
        produced = sinkResult.files;
        const QString note = streamSink->logNote();
        if (!note.isEmpty()) appendLog(QStringLiteral("encoder: ") + note);
    }

    if (produced.isEmpty()) {
        failNow(ExportError{ExportError::EncodeFailed, tr("The export produced no file."),
                            QString()});
        return;
    }

    double durationSeconds = 0.0;
    if (artifact == ctrl::ArtifactKind::Video) {
        durationSeconds = double(producedFrames) / double(std::max(1, producedFps));
    } else if (artifact == ctrl::ArtifactKind::Sequence) {
        durationSeconds = double(producedFrames) / double(std::max(1, sourceFps));
    }

    // ---- verify before it can become the result ---------------------------
    if (mSpec.output.verify) {
        emitProgress(ExportStage::Finalizing, producedFrames, producedFrames);
        VerifyExpectation expectation;
        expectation.artifact = artifact;
        expectation.size = producedSize;
        expectation.outputFrames = producedFrames;
        expectation.fps = producedFps;
        expectation.durationSeconds = durationSeconds;
        expectation.hasAudio = !audio.isEmpty();
        expectation.container = producedContainer(plan);
        expectation.imageSuffix = plan.imageSuffix;
        expectation.produced = produced;
        if (!verifyArtifact(mTransaction->tempPath(), expectation, &error)) {
            failNow(error);
            return;
        }
        appendLog(tr("Verified %1 file(s).").arg(produced.size()));
    }

    // ---- commit ------------------------------------------------------------
    QList<ExportFile> finalFiles;
    QString commitError;
    if (!mTransaction->commit(&finalFiles, &commitError)) {
        failNow(ExportError{ExportError::WriteFailed, tr("The export could not be saved."),
                            commitError});
        return;
    }
    // The transaction renames; keep the frame counts the writer reported. A
    // single-file artifact's temporary name differs from its final name, so
    // matching by file name alone lost the count; match the one file directly.
    if (finalFiles.size() == produced.size()) {
        if (finalFiles.size() == 1) {
            finalFiles.first().frames = produced.first().frames;
        } else {
            QHash<QString, int> framesByName;
            for (const ExportFile& file : produced) {
                framesByName.insert(QFileInfo(file.path).fileName(), file.frames);
            }
            for (ExportFile& file : finalFiles) {
                const auto it = framesByName.constFind(QFileInfo(file.path).fileName());
                if (it != framesByName.constEnd()) file.frames = it.value();
            }
        }
    }
    for (const QString& notice : mTransaction->notices()) {
        if (!mWarnings.contains(notice)) {
            mWarnings << notice;
            appendLog(QStringLiteral("output: ") + notice);
        }
    }

    mResult.files = finalFiles;
    mResult.durationSeconds = durationSeconds;
    for (const ExportFile& file : finalFiles) {
        appendLog(tr("Wrote %1 (%2 bytes).").arg(file.path).arg(file.bytes));
    }
    succeed();
}

} // namespace exporting
} // namespace ctrl
