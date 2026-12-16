// The job's lifecycle, with a fake renderer and a fake sink.
//
// This is the gate the old engine could not have: success, cancel, a write
// failure, a verification failure and the collision policy are all states of
// the same object, and none of them is inferred from a path existing.
#include <QDir>
#include <QFile>
#include <QFileInfo>
// harness: Qt Test (the gate needs a QGuiApplication; the custom main constructs
// exactly that, not a QApplication), one slot per export outcome. Each slot
// writes its own file under the class's run directory, so the outcomes are
// independent.
#include <QTest>

#include <QGuiApplication>
#include <QImage>
#include <QRegularExpression>
#include <QTextStream>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include "ctrl/ExportTarget.h"
#include "ctrl/export/EncoderSink.h"
#include "ctrl/export/ExportJob.h"
#include "ctrl/export/ExportRenderer.h"
#include "ctrl/export/ExportVerifier.h"
#include "media/FileVerifier.h"
#include "media/GifEncoder.h"
#include "temp_util.h"

// The core library references two globals the application's main() provides and
// one GUI-side audio-loader stub (core/Project.cpp's .aemus sidecar path). These
// gates never render a project, but the linker needs the symbols.
#include "XCAssert.h"
#include "gui/AudioPlaybackWidget.h"

XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

using namespace ctrl::exporting;

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

static QString freshDir(const QString& aName) {
    const QString path = aeTestTempPath(aName);
    QDir(path).removeRecursively();
    QDir().mkpath(path);
    return path;
}

// Temporary names an export must clean up: transaction temps and two-pass stats.
static QStringList tempLeftovers(const QString& aDir) {
    QStringList out;
    const QDir dir(aDir);
    for (const QString& name : dir.entryList(QDir::AllEntries | QDir::Hidden
                                             | QDir::NoDotAndDotDot)) {
        if (name.startsWith(QStringLiteral(".ae-tmp-"))
            || name.contains(QStringLiteral(".pass"))) {
            out << name;
        }
    }
    return out;
}

class FakeRenderer : public IExportRenderer {
public:
    struct Stats {
        int rendered = 0;
        bool ended = false;
    };
    Stats* stats = nullptr;
    int frameCountValue = 4;
    int rendered = 0;
    int failAt = -1;
    int sleepMs = 0;
    bool ended = false;

    bool begin(const ctrl::ExportPlan&, const ctrl::ExportRequest&, core::Project*,
               ExportError*) override {
        return true;
    }
    bool render(int aFrame, QImage* aImage, ExportError* aError) override {
        if (aFrame == failAt) {
            if (aError) {
                *aError = ExportError{ExportError::EncodeFailed,
                                      QStringLiteral("the fake renderer failed"), QString()};
            }
            return false;
        }
        if (sleepMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(sleepMs));
        }
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(QColor((aFrame * 37) % 255, 0, 0));
        *aImage = image;
        ++rendered;
        if (stats) stats->rendered = rendered;
        return true;
    }
    int frameCount() const override { return frameCountValue; }
    void end() override {
        ended = true;
        if (stats) stats->ended = true;
    }
};

class FakeSink : public IEncoderSink {
public:
    struct Stats {
        bool aborted = false;
        bool finished = false;
    };
    Stats* stats = nullptr;
    bool sequence = false;
    QString tempPath;
    int failWriteAt = -1;
    int written = 0;
    bool aborted = false;
    bool finished = false;
    QStringList produced;

    bool open(const SinkConfig& aConfig, ExportError* aError) override {
        sequence = aConfig.plan.artifact == ctrl::ArtifactKind::Sequence;
        tempPath = aConfig.tempPath;
        if (sequence) {
            if (!QDir().mkpath(tempPath)) {
                if (aError) *aError = ExportError{ExportError::InvalidOutput, QStringLiteral("no temp dir"), QStringLiteral("")};
                return false;
            }
        } else {
            QFile file(tempPath);
            if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                if (aError) *aError = ExportError{ExportError::InvalidOutput, QStringLiteral("no temp file"), QStringLiteral("")};
                return false;
            }
            file.write("fake");
        }
        return true;
    }
    bool write(const QImage&, ExportError* aError) override {
        if (written == failWriteAt) {
            if (aError) {
                *aError = ExportError{ExportError::EncodeFailed,
                                      QStringLiteral("the fake encoder refused a frame"),
                                      QString()};
            }
            return false;
        }
        ++written;
        if (sequence) {
            const QString path =
                tempPath + QStringLiteral("/frame%1.png").arg(written, 4, 10, QChar(QLatin1Char('0')));
            QImage image(8, 8, QImage::Format_ARGB32);
            image.fill(Qt::red);
            if (!image.save(path, "PNG")) return false;
            produced << path;
        }
        return true;
    }
    bool finish(ExportResult& aResult, ExportError* aError) override {
        Q_UNUSED(aError);
        finished = true;
        if (stats) stats->finished = true;
        if (sequence) {
            for (const QString& path : produced) {
                ExportFile file;
                file.path = path;
                file.bytes = QFileInfo(path).size();
                file.frames = 1;
                aResult.files << file;
            }
        } else {
            ExportFile file;
            file.path = tempPath;
            file.bytes = QFileInfo(tempPath).size();
            file.frames = written;
            aResult.files << file;
        }
        return true;
    }
    void abort() override {
        aborted = true;
        if (stats) stats->aborted = true;
    }
};

struct Run {
    ExportResult result;
    bool rendererEnded = false;
    bool sinkAborted = false;
    bool sinkFinished = false;
    int rendered = 0;
    QList<ExportStage> stages;
    QList<QImage> previews;
};

static ExportSpec makeSpec(const QString& aPath, OverwritePolicy aPolicy = OverwritePolicy::Replace,
                           bool aVerify = false) {
    ExportSpec spec;
    spec.target.id = QStringLiteral("custom");
    spec.target.label = QStringLiteral("Test");
    spec.output.path = aPath;
    spec.output.overwrite = aPolicy;
    spec.output.verify = aVerify;
    spec.output.capture = CapturePolicy::Stream;
    spec.request.sourceSize = QSize(16, 16);
    spec.request.sourceFps = 24;
    spec.request.fps = 24;
    spec.request.selection = ctrl::FrameSelection::fromCount(4);
    spec.request.allowTransparency = false;
    return spec;
}

static ctrl::ExportPlan videoPlan(int aFrames) {
    ctrl::ExportPlan plan;
    plan.artifact = ctrl::ArtifactKind::Video;
    plan.size = QSize(32, 32);
    plan.renderSize = plan.size;
    plan.fps = 24;
    plan.selection = ctrl::FrameSelection::fromCount(aFrames);
    plan.config.container = QStringLiteral("mp4");
    plan.config.codec = QStringLiteral("libx264");
    plan.config.width = 32;
    plan.config.height = 32;
    plan.config.fps = 24;
    return plan;
}

static ctrl::ExportPlan sequencePlan(int aFrames) {
    ctrl::ExportPlan plan;
    plan.artifact = ctrl::ArtifactKind::Sequence;
    plan.imageSuffix = QStringLiteral("png");
    plan.size = QSize(8, 8);
    plan.renderSize = plan.size;
    plan.fps = 24;
    plan.selection = ctrl::FrameSelection::fromCount(aFrames);
    return plan;
}

// A deterministic noise frame. PNG and the video codecs cannot compress it to a
// handful of bytes, so a byte cap has to reduce quality, size or frames and the
// fit loop's winning attempt is measurably different from the plan.
static QImage noiseFrame(const QSize& aSize, int aFrame) {
    QImage image(aSize, QImage::Format_ARGB32);
    quint32 state = 0x9e3779b9u ^ (quint32(aFrame + 1) * 0x85ebca6bu);
    for (int y = 0; y < aSize.height(); ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < aSize.width(); ++x) {
            state = state * 1664525u + 1013904223u;
            const int r = int((state >> 16) & 0xffu);
            state = state * 1664525u + 1013904223u;
            const int g = int((state >> 16) & 0xffu);
            state = state * 1664525u + 1013904223u;
            const int b = int((state >> 16) & 0xffu);
            line[x] = qRgba(r, g, b, 255);
        }
    }
    return image;
}

// A renderer that draws real frames at the plan's render size. Paired with the
// default (real) sinks, it exercises the whole job - capture, fit, real
// writers, the verifier and the output transaction - without a GL context.
class NoiseRenderer : public IExportRenderer {
public:
    QSize renderSize;

    bool begin(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest&, core::Project*,
               ExportError*) override {
        renderSize = (aPlan.renderSize.isValid() && !aPlan.renderSize.isEmpty())
                         ? aPlan.renderSize
                         : aPlan.size;
        return renderSize.isValid() && !renderSize.isEmpty();
    }
    bool render(int aFrame, QImage* aImage, ExportError* aError) override {
        if (!aImage || !renderSize.isValid() || aFrame < 0) {
            if (aError) {
                *aError = ExportError{ExportError::EncodeFailed,
                                      QStringLiteral("the noise renderer rejected a frame"),
                                      QString()};
            }
            return false;
        }
        *aImage = noiseFrame(renderSize, aFrame);
        return true;
    }
    int frameCount() const override { return 0; }
    void end() override {}
};

// A sink that reports a deterministic size derived from the stride's frame count,
// so the fit loop's frame phase is predictable without an encoder, and records the
// audio buffer each attempt is handed.
struct RecordingState {
    struct Attempt {
        int fps = 0;
        int frames = 0;
        int audioSamples = 0;
    };
    QList<Attempt> attempts;
    int fakeBytesPerFrame = 1000;
};

class RecordingSink : public IEncoderSink {
public:
    explicit RecordingSink(std::shared_ptr<RecordingState> aState) : state(std::move(aState)) {}
    std::shared_ptr<RecordingState> state;
    QString tempPath;
    int frames = 0;
    int fps = 0;
    int audioSamples = 0;

    bool open(const SinkConfig& aConfig, ExportError*) override {
        tempPath = aConfig.tempPath;
        fps = aConfig.plan.fps;
        frames = 0;
        audioSamples = 0;
        QFile file(tempPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        file.write("x");
        return true;
    }
    bool write(const QImage&, ExportError*) override {
        ++frames;
        return true;
    }
    bool setAudio(const QVector<float>& aSamples, int aChannels, int, ExportError*) override {
        audioSamples = aSamples.size() / std::max(1, aChannels);
        return true;
    }
    bool finish(ExportResult& aResult, ExportError*) override {
        state->attempts.append({fps, frames, audioSamples});
        ExportFile file;
        file.path = tempPath;
        file.bytes = qint64(state->fakeBytesPerFrame) * std::max(1, frames);
        file.frames = frames;
        aResult.files << file;
        return true;
    }
    void abort() override { QFile::remove(tempPath); }
};

static QString writeSilentWav(const QString& aPath, int aRate = 48000, int aChannels = 1) {
    QFile file(aPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return QString();
    const int samples = aRate;
    const int dataBytes = samples * aChannels * 2;
    QByteArray header;
    const auto put16 = [&header](quint16 v) {
        header.append(char(v & 0xff));
        header.append(char((v >> 8) & 0xff));
    };
    const auto put32 = [&header](quint32 v) {
        header.append(char(v & 0xff));
        header.append(char((v >> 8) & 0xff));
        header.append(char((v >> 16) & 0xff));
        header.append(char((v >> 24) & 0xff));
    };
    header.append("RIFF");
    put32(quint32(36 + dataBytes));
    header.append("WAVE");
    header.append("fmt ");
    put32(16);
    put16(1);
    put16(quint16(aChannels));
    put32(quint32(aRate));
    put32(quint32(aRate * aChannels * 2));
    put16(quint16(aChannels * 2));
    put16(16);
    header.append("data");
    put32(quint32(dataBytes));
    file.write(header);
    file.write(QByteArray(dataBytes, '\0'));
    file.close();
    return aPath;
}

static ctrl::ExportTarget targetById(const QString& aId) {
    return ctrl::ExportTargets::find(ctrl::ExportTargets::load(), aId);
}

static ExportSpec realSpec(const ctrl::ExportTarget& aTarget, const QString& aPath,
                           const ctrl::FrameSelection& aSelection) {
    ExportSpec spec;
    spec.target = aTarget;
    spec.request.selection = aSelection;
    spec.request.playhead = aSelection.total() > 0 ? aSelection.indices().first() : 0;
    spec.request.fps = 24;
    spec.request.allowTransparency = true;
    spec.quality = ctrl::QualityBucket::Balanced;
    spec.output.path = aPath;
    spec.output.overwrite = OverwritePolicy::Replace;
    spec.output.verify = true;
    spec.mute = true;
    return spec;
}

static ctrl::ExportTarget writeTarget(const QString& aContainer,
                                      ctrl::ArtifactKind aArtifact) {
    ctrl::ExportTarget target;
    target.id = QStringLiteral("test.") + aContainer;
    target.label = QStringLiteral("Test ") + aContainer;
    target.group = QStringLiteral("test");
    target.family = QStringLiteral("file");
    target.klass = ctrl::DestClass::Direct;
    target.container = aContainer;
    target.artifact = aArtifact;
    target.alpha = ctrl::Capability::Forbidden;
    target.audio = ctrl::Capability::Forbidden;
    target.loop = ctrl::Capability::Forbidden;
    target.size.mode = ctrl::SizeMode::Free;
    target.verified = true;
    return target;
}

static ExportResult runRealJob(const ExportSpec& aSpec, const QSize& aSourceSize,
                               int aSourceFps = 24) {
    ExportJob job(nullptr, aSpec);
    ProjectFacts facts;
    facts.imageSize = aSourceSize;
    facts.fps = aSourceFps;
    facts.frameRange = util::Range(0, 999);
    job.setProjectFacts(facts);
    job.setRendererFactory([](const ctrl::ExportPlan&) {
        return std::unique_ptr<IExportRenderer>(new NoiseRenderer());
    });
    job.start();
    return job.result();
}

static Run runJob(const ExportSpec& aSpec, const ctrl::ExportPlan& aPlan, int aFrames,
                  int aRenderFailAt = -1, int aWriteFailAt = -1,
                  const std::function<void(ExportJob&, const ExportProgress&)>& aOnProgress = {},
                  std::shared_ptr<std::atomic<bool>> aCancelFlag = {},
                  int aRenderSleepMs = 0, const QSize& aPreviewSize = QSize()) {
    Run run;
    ExportJob job(nullptr, aSpec);
    ProjectFacts facts;
    facts.imageSize = QSize(16, 16);
    facts.fps = 24;
    facts.frameRange = util::Range(0, 99);
    job.setProjectFacts(facts);
    job.setPresetPlan(aPlan);
    job.setCancelFlag(aCancelFlag);
    job.setPreviewSize(aPreviewSize);

    // The job owns and deletes both fakes, so their statistics live in
    // structures that outlive them and they write through these pointers.
    FakeRenderer::Stats renderStats;
    FakeSink::Stats sinkStats;
    auto* renderer = new FakeRenderer();
    renderer->frameCountValue = aFrames;
    renderer->failAt = aRenderFailAt;
    renderer->sleepMs = aRenderSleepMs;
    renderer->stats = &renderStats;
    job.setRendererFactory([renderer](const ctrl::ExportPlan&) {
        return std::unique_ptr<IExportRenderer>(renderer);
    });

    auto* sink = new FakeSink();
    sink->failWriteAt = aWriteFailAt;
    sink->stats = &sinkStats;
    job.setSinkFactory([sink](const ctrl::ExportPlan&) {
        return std::unique_ptr<IEncoderSink>(sink);
    });

    QObject::connect(&job, &ExportJob::previewFrame, &job,
                     [&run](const QImage& aImage) { run.previews << aImage; });
    QObject::connect(&job, &ExportJob::progressChanged, &job,
                     [&](const ExportProgress& aProgress) {
                         run.stages << aProgress.stage;
                         if (aOnProgress) aOnProgress(job, aProgress);
                     });
    job.start();
    run.result = job.result();
    run.rendererEnded = renderStats.ended;
    run.rendered = renderStats.rendered;
    run.sinkAborted = sinkStats.aborted;
    run.sinkFinished = sinkStats.finished;
    return run;
}

class TestExportJob : public QObject {
    Q_OBJECT

private:
    QString mDir;

private slots:
    void initTestCase() { mDir = freshDir(QStringLiteral("job")); }
    void aSuccessfulExportReportsOk() {
        // ---- success -----------------------------------------------------------
        {
            const QString path = mDir + QStringLiteral("/success.mp4");
            const Run run = runJob(makeSpec(path), videoPlan(4), 4);
            check(run.result.status == ExportStatus::Ok, "a successful export reports Ok");
            check(QFileInfo::exists(path), "the final file exists");
            check(run.result.files.size() == 1 && run.result.files.first().path == path
                      && run.result.files.first().bytes == 4,
                  "the result names the final file and its size");
            check(qAbs(run.result.durationSeconds - 4.0 / 24.0) < 1e-9,
                  "the duration is the output frame count over the output rate");
            check(run.result.attempts == 1, "an uncapped export is one attempt");
            check(run.rendererEnded && run.rendered == 4, "the renderer ran every frame and ended");
            check(run.sinkFinished && !run.sinkAborted, "the sink finished, not aborted");
            check(run.stages.contains(ExportStage::Rendering)
                      && run.stages.contains(ExportStage::Done),
                  "progress passed through Rendering and Done");
            check(run.result.log.contains(QLatin1String("Verified")) == false,
                  "verification is not claimed when it was disabled");
        }
    }

    void aPreviewExportStillSucceeds() {
        // ---- the live preview ------------------------------------------------
        // The frame the encoder already receives is downscaled and emitted at a
        // throttled cadence; it is not a second render.
        {
            const QString path = mDir + QStringLiteral("/preview.mp4");
            const Run run = runJob(makeSpec(path), videoPlan(3), 3, -1, -1, {}, {}, 120,
                                   QSize(32, 32));
            check(run.result.status == ExportStatus::Ok, "a preview export still succeeds");
            const QByteArray countText =
                QStringLiteral("the preview emits at the throttled cadence (%1 of 3)")
                    .arg(run.previews.size())
                    .toUtf8();
            check(run.previews.size() >= 2, countText.constData());
            bool sized = true;
            for (const QImage& image : run.previews) {
                if (image.isNull() || std::max(image.width(), image.height()) > 32) sized = false;
            }
            check(sized, "every preview fits the requested device-pixel box");
            if (!run.previews.isEmpty()) {
                check(qAbs(double(run.previews.first().width()) / run.previews.first().height()
                           - 1.0) < 0.01,
                      "and keeps the artifact's own aspect (a square plan here)");
            }
        }
    }

    void cancelIsItsOwnStatus() {
        // ---- cancel ------------------------------------------------------------
        {
            const QString path = mDir + QStringLiteral("/canceled.mp4");
            const Run run = runJob(
                makeSpec(path), videoPlan(6), 6, -1, -1,
                [](ExportJob& aJob, const ExportProgress& aProgress) {
                    if (aProgress.stage == ExportStage::Rendering && aProgress.framesDone == 2) {
                        aJob.cancel();
                    }
                });
            check(run.result.status == ExportStatus::Canceled, "cancel is its own status");
            check(run.result.error.code == ExportError::Canceled, "and its own error code");
            check(!QFileInfo::exists(path), "a cancelled export leaves no final file");
            check(run.sinkAborted, "and aborts the sink");
            check(run.rendered < 6, "it stops rendering");
        }
    }

    void aSharedFlagCancelsFromAnotherThread() {
        // ---- cancel from ANOTHER thread ----------------------------------------
        // The queue's Cancel button does not call the job: it stores a shared
        // atomic from the GUI thread while the job renders on the worker. This is
        // that contract, with the same type the queue hands over.
        {
            const QString path = mDir + QStringLiteral("/threaded_cancel.mp4");
            auto flag = std::make_shared<std::atomic<bool>>(false);
            std::thread canceller([flag]() {
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
                flag->store(true, std::memory_order_relaxed);
            });
            const Run run = runJob(makeSpec(path), videoPlan(120), 120, -1, -1, {}, flag, 5);
            canceller.join();
            check(run.result.status == ExportStatus::Canceled,
                  "a shared cancel flag cancels the job from another thread");
            check(run.result.error.code == ExportError::Canceled,
                  "and reports the Canceled code, not a renderer failure");
            check(!QFileInfo::exists(path), "and no final file is committed");
            check(run.rendered > 0 && run.rendered < 120,
                  QStringLiteral("it stopped part-way (%1 of 120 frames)")
                      .arg(run.rendered)
                      .toUtf8()
                      .constData());
        }
    }

    void aWriteFailureFailsTheExport() {
        // ---- a write failure is a failure -------------------------------------
        {
            const QString path = mDir + QStringLiteral("/writefail.mp4");
            const Run run = runJob(makeSpec(path), videoPlan(4), 4, -1, 2);
            check(run.result.status == ExportStatus::Failed, "a write failure fails the export");
            check(run.result.error.code == ExportError::EncodeFailed,
                  "and keeps the encoder's error code");
            check(!QFileInfo::exists(path), "no final file is claimed");
            check(run.sinkAborted, "the sink is aborted");
        }
    }

    void aRenderFailureFailsTheExport() {
        // ---- a render failure is a failure ------------------------------------
        {
            const QString path = mDir + QStringLiteral("/renderfail.mp4");
            const Run run = runJob(makeSpec(path), videoPlan(4), 4, 1);
            check(run.result.status == ExportStatus::Failed, "a render failure fails the export");
            check(!QFileInfo::exists(path), "and writes no final file");
        }
    }

    void aVerificationFailureDeletesTheArtifact() {
        // ---- verification failure deletes the temporary artifact --------------
        {
            const QString path = mDir + QStringLiteral("/verifyfail.mp4");
            const Run run = runJob(makeSpec(path, OverwritePolicy::Replace, true), videoPlan(2), 2);
            check(run.result.status == ExportStatus::Failed, "a verification failure is not success");
            check(run.result.error.code == ExportError::VerifyFailed,
                  "and names verification as the reason");
            check(run.stages.contains(ExportStage::Finalizing),
                  "verification is a Finalizing stage before the file can be committed");
            check(!QFileInfo::exists(path), "the unverified artifact is not committed");
        }
    }

    void anExistingTargetNeedsTheCallerToResolveIt() {
        // ---- OutputExists needs the caller to resolve it ----------------------
        {
            const QString path = mDir + QStringLiteral("/exists.mp4");
            QFile file(path);
            check(file.open(QIODevice::WriteOnly), "fixture existing file");
            file.write("old");
            file.close();
            const Run run = runJob(makeSpec(path, OverwritePolicy::Ask), videoPlan(2), 2);
            check(run.result.status == ExportStatus::Failed, "Ask with an existing target fails");
            check(run.result.error.code == ExportError::OutputExists,
                  "with the code that tells the UI to ask");
            QFile kept(path);
            check(kept.open(QIODevice::ReadOnly) && kept.readAll() == "old",
                  "and the existing file is untouched");
        }
    }

    void aSequenceCommitsTheSet() {
        // ---- a sequence commits the set ---------------------------------------
        {
            const QString outDir = freshDir(QStringLiteral("job_seq"));
            ExportSpec spec = makeSpec(outDir);
            spec.output.imageStem = QStringLiteral("job");
            const Run run = runJob(spec, sequencePlan(4), 4);
            check(run.result.status == ExportStatus::Ok, "a sequence export reports Ok");
            check(run.result.files.size() == 4, "one result file per frame");
            check(QFileInfo::exists(outDir + QStringLiteral("/frame0001.png"))
                      && QFileInfo::exists(outDir + QStringLiteral("/frame0004.png")),
                  "the frames are in the final directory");
            check(run.result.durationSeconds > 0.0, "a sequence reports its own duration");
        }
    }

    void uncappedStillAndSequenceVerifyWithRealSinks() {
        // ---- uncapped still and sequence (stream path, real image writers) ----
        {
            const QString stillPath = mDir + QStringLiteral("/real-still.png");
            QFile::remove(stillPath);
            ctrl::ExportTarget still = targetById(QStringLiteral("still.pixiv.illustration"));
            check(!still.id.isEmpty(), "the still destination row is in the table");
            const ExportSpec stillSpec =
                realSpec(still, stillPath, ctrl::FrameSelection::fromCount(1));
            const ExportResult r = runRealJob(stillSpec, QSize(32, 24));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("an uncapped still verifies (%1; %2)")
                      .arg(r.error.message, r.log));
            const QImage image(stillPath);
            check(!image.isNull() && image.size() == QSize(32, 24),
                  QStringLiteral("the uncapped still is the planned size (%1x%2)")
                      .arg(image.width())
                      .arg(image.height()));
            check(r.files.size() == 1 && r.files.first().frames == 1,
                  "the still result reports one file and one frame");
            check(qFuzzyIsNull(r.durationSeconds), "a still has no duration");
        }
        {
            const QString dir = freshDir(QStringLiteral("job_real_seq"));
            ctrl::ExportTarget seqTarget = targetById(QStringLiteral("generic.sequence"));
            check(!seqTarget.id.isEmpty(), "the sequence destination row is in the table");
            ExportSpec seqSpec = realSpec(seqTarget, dir, ctrl::FrameSelection::fromCount(3));
            seqSpec.output.imageStem = QStringLiteral("frame");
            const ExportResult r = runRealJob(seqSpec, QSize(24, 16));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("an uncapped sequence verifies (%1; %2)")
                      .arg(r.error.message, r.log));
            check(r.files.size() == 3, "the sequence result has one file per selected frame");
            bool allSized = true;
            for (const ExportFile& file : r.files) {
                const QImage image(file.path);
                if (image.size() != QSize(24, 16)) allSized = false;
            }
            check(allSized, "every sequence frame is the planned size");
            check(qAbs(r.durationSeconds - 3.0 / 24.0) < 1e-9,
                  "the sequence duration is its written frames over the source rate");
        }
    }

    void cappedStillVerifiesTheFittedSize() {
        // ---- the confirmed defect: a fit that shrinks must be verified as shrunk
        const QString path = mDir + QStringLiteral("/capped-still.png");
        QFile::remove(path);
        ctrl::ExportTarget target = targetById(QStringLiteral("still.pixiv.illustration"));
        check(!target.id.isEmpty(), "the still destination row is in the table");
        target.degradeOrder = QStringList{QStringLiteral("scale")};
        target.minScalePct = 10;
        ExportSpec capped =
            realSpec(target, path, ctrl::FrameSelection::fromCount(1));
        capped.sizeCapBytes = 1000;
        capped.fitScale = true; // explicit consent: PNG has no quality lever
        const ExportResult r = runRealJob(capped, QSize(64, 64));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("a capped still verifies against its winning attempt (%1; %2; %3)")
                  .arg(r.error.message, r.error.detail, r.log));
        check(QFileInfo::exists(path), "the fitted still was committed");
        check(r.totalBytes() <= 1000,
              QStringLiteral("the fitted still is under the cap (%1 bytes)").arg(r.totalBytes()));
        check(r.attempts > 1, "the fit loop needed more than one attempt");
        const QImage image(path);
        check(!image.isNull(), "the fitted still is readable");
        check(image.width() < 64 || image.height() < 64,
              QStringLiteral("the fitted still was scaled down (%1x%2)")
                  .arg(image.width())
                  .arg(image.height()));
        check(r.files.size() == 1 && r.files.first().frames == 1,
              "the fitted still result reports one file and one frame");
    }

    void cappedSequenceVerifiesTheFittedSize() {
        // ---- a fitted sequence's frame size is the winning attempt's -----------
        const QString dir = freshDir(QStringLiteral("job_cap_seq"));
        ctrl::ExportTarget target = targetById(QStringLiteral("post.pixiv.ugoira"));
        check(!target.id.isEmpty(), "the sequence destination row is in the table");
        target.degradeOrder = QStringList{QStringLiteral("scale")};
        target.minScalePct = 10;
        ExportSpec spec = realSpec(target, dir, ctrl::FrameSelection::fromCount(3));
        spec.output.imageStem = QStringLiteral("cap");
        spec.sizeCapBytes = 2000;
        spec.fitScale = true; // explicit consent: PNG has no quality lever
        const ExportResult r = runRealJob(spec, QSize(64, 64));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("a capped sequence verifies against its winning attempt (%1; %2; %3)")
                  .arg(r.error.message, r.error.detail, r.log));
        check(r.files.size() == 3, "the fitted sequence kept its three frames");
        check(r.totalBytes() <= 2000,
              QStringLiteral("the fitted sequence is under the cap (%1 bytes)").arg(r.totalBytes()));
        check(r.attempts > 1, "the sequence fit needed more than one attempt");
        QSize firstSize;
        bool allSame = true;
        bool smaller = false;
        for (const ExportFile& file : r.files) {
            const QImage image(file.path);
            if (image.isNull()) {
                allSame = false;
                continue;
            }
            if (firstSize.isEmpty()) firstSize = image.size();
            if (image.size() != firstSize) allSame = false;
            if (image.width() < 64 || image.height() < 64) smaller = true;
            if (file.frames != 1) allSame = false;
        }
        check(allSame && !firstSize.isEmpty(),
              "every fitted sequence frame is readable, same-sized and reports one frame");
        check(smaller,
              QStringLiteral("the fitted sequence was scaled down (%1x%2)")
                  .arg(firstSize.width())
                  .arg(firstSize.height()));
        check(qAbs(r.durationSeconds - 3.0 / 24.0) < 1e-9,
              "the fitted sequence duration matches its written frames");
    }

    void cappedVideoFitReportsWinningSizeFpsFramesAndDuration() {
        // ---- scale + stride: the produced file's size, rate and frame count -----
        const QString path = mDir + QStringLiteral("/capped-video.mp4");
        QFile::remove(path);
        ctrl::ExportTarget target = targetById(QStringLiteral("generic.video"));
        check(!target.id.isEmpty(), "the video destination row is in the table");
        target.degradeOrder =
            QStringList{QStringLiteral("scale"), QStringLiteral("frames")};
        target.minScalePct = 25;
        ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(7));
        spec.sizeCapBytes = 1800;
        // Exercise the explicit scale/frames levers (without the bitrate/quality
        // lever, whose derived target bitrate would normally fit first).
        spec.fitQuality = false;
        spec.fitScale = true;
        spec.fitFrames = true;
        const ExportResult r = runRealJob(spec, QSize(64, 64));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("a capped video verifies against its winning attempt (%1; %2; %3)")
                  .arg(r.error.message, r.error.detail, r.log));
        check(r.attempts > 1, "the video fit loop iterated");
        check(r.files.size() == 1 && r.files.first().path == path,
              "the fitted video committed one file");
        const QRegularExpression finalLine(
            QStringLiteral("fit: final: .* (\\d+)x(\\d+) stride=(\\d+) -> "));
        QRegularExpressionMatch match;
        QRegularExpressionMatchIterator matches = finalLine.globalMatch(r.log);
        while (matches.hasNext()) match = matches.next();
        check(match.hasMatch(), QStringLiteral("the log names the winning attempt (%1)").arg(r.log));
        if (match.hasMatch()) {
            const int winningW = match.captured(1).toInt();
            const int winningH = match.captured(2).toInt();
            const int stride = match.captured(3).toInt();
            const int winningFrames = (7 + stride - 1) / stride;
            const int winningFps = std::max(1, int(qRound(24.0 / double(stride))));
            check(stride > 1, QStringLiteral("the frames phase won (stride %1)").arg(stride));
            check(winningW < 64 || winningH < 64,
                  QStringLiteral("the scale phase won too (%1x%2)").arg(winningW).arg(winningH));
            const media::VideoProbe probe = media::probeVideo(path);
            check(probe.ok && probe.width == winningW && probe.height == winningH,
                  QStringLiteral("the file is the winning size (%1x%2 vs %3x%4)")
                      .arg(probe.width)
                      .arg(probe.height)
                      .arg(winningW)
                      .arg(winningH));
            const int reportedFrames = r.files.isEmpty() ? -1 : r.files.first().frames;
            check(reportedFrames == winningFrames,
                  QStringLiteral("the result reports the winning frame count (%1 of %2)")
                      .arg(reportedFrames)
                      .arg(winningFrames));
            const double expectedDuration = double(winningFrames) / double(winningFps);
            check(qAbs(r.durationSeconds - expectedDuration) < 1e-9,
                  QStringLiteral("the result duration is the winning attempt's (%1 vs %2)")
                      .arg(r.durationSeconds, 0, 'f', 6)
                      .arg(expectedDuration, 0, 'f', 6));
        }
    }

    void cappedStrideAudioMatchesTheProducedDuration() {
        // A fit that keeps every third frame writes 3 frames at 8 fps (0.375 s),
        // but the plan's soundtrack was 7 frames at 24 fps (0.292 s). The audio
        // handed to the winning encode must match the video duration it is muxed
        // with, not the pre-fit plan's.
        const QString path = mDir + QStringLiteral("/capped-audio.mp4");
        QFile::remove(path);
        const QString wavPath = writeSilentWav(mDir + QStringLiteral("/tone.wav"));
        check(!wavPath.isEmpty(), QStringLiteral("the WAV fixture was written"));

        ctrl::ExportTarget target = targetById(QStringLiteral("generic.video"));
        check(!target.id.isEmpty(), QStringLiteral("the video destination row is in the table"));
        target.degradeOrder = QStringList{QStringLiteral("frames")};
        ExportSpec spec = makeSpec(path, OverwritePolicy::Replace, false);
        spec.target = target;
        spec.request.selection = ctrl::FrameSelection::fromCount(7);
        spec.request.sourceFps = 24;
        spec.request.fps = 24;
        spec.request.sourceSize = QSize(32, 32);
        spec.request.exportableAudioTracks = 1;
        spec.sizeCapBytes = 3500;
        spec.fitQuality = false; // fake sink has no x264 statistics for two-pass
        spec.fitFrames = true;
        spec.mute = false;

        ctrl::ExportPlan plan = videoPlan(7);
        plan.target = target;
        plan.audioEnabled = true;
        plan.config.audioCodec = QStringLiteral("aac");
        plan.config.audioChannels = 1;
        plan.config.audioSampleRate = 48000;
        plan.config.audioBitrate = 128000;

        media::AudioMixer::Track track;
        track.path = wavPath;
        track.startFrame = 0;
        track.endFrame = 0;
        track.volume = 1.0f;
        track.enabled = true;

        ExportJob job(nullptr, spec);
        ProjectFacts facts;
        facts.imageSize = QSize(32, 32);
        facts.fps = 24;
        facts.frameRange = util::Range(0, 99);
        job.setProjectFacts(facts);
        job.setPresetPlan(plan);
        job.setAudioTracks({track});
        job.setRendererFactory([](const ctrl::ExportPlan&) {
            return std::unique_ptr<IExportRenderer>(new NoiseRenderer());
        });
        auto recording = std::make_shared<RecordingState>();
        job.setSinkFactory([recording](const ctrl::ExportPlan&) {
            return std::unique_ptr<IEncoderSink>(new RecordingSink(recording));
        });
        job.start();
        const ExportResult r = job.result();
        check(r.status == ExportStatus::Ok,
              QStringLiteral("the capped audio export succeeds (%1; %2)")
                  .arg(r.error.message, r.error.detail));
        check(!recording->attempts.isEmpty(), QStringLiteral("the sink saw encode attempts"));
        if (!recording->attempts.isEmpty()) {
            const RecordingState::Attempt last = recording->attempts.last();
            check(last.frames == 3 && last.fps == 8,
                  QStringLiteral("the winning attempt is 3 frames at 8 fps (%1 at %2)")
                      .arg(last.frames).arg(last.fps));
            const int expectedSamples = 3 * 48000 / 8;
            check(last.audioSamples == expectedSamples,
                  QStringLiteral("the winning attempt's audio matches its video duration "
                                 "(%1 samples, expected %2)")
                      .arg(last.audioSamples).arg(expectedSamples));
        }
    }

    void animatedWebpVerificationRejectsCorruptOrWrongCount() {
        // The WebP structural fallback must check the frame payload and count,
        // not just the RIFF/VP8X/ANMF envelope.
        const QString path = mDir + QStringLiteral("/verify-anim.webp");
        QFile::remove(path);
        const ctrl::ExportTarget target = targetById(QStringLiteral("generic.animation"));
        check(!target.id.isEmpty(), QStringLiteral("the animated-image destination row is in the table"));
        ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(2));
        spec.output.capture = CapturePolicy::Stream;
        const ExportResult r = runRealJob(spec, QSize(24, 24));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("a valid animated WebP export verifies (%1; %2; %3)")
                  .arg(r.error.message, r.error.detail, r.log));

        VerifyExpectation expected;
        expected.artifact = ctrl::ArtifactKind::Video;
        expected.size = QSize(24, 24);
        expected.outputFrames = 2;
        expected.fps = 24;
        expected.durationSeconds = 2.0 / 24.0;
        expected.container = QStringLiteral("webp");
        ExportError error;
        check(verifyArtifact(path, expected, &error),
              QStringLiteral("the untouched WebP verifies (%1: %2)")
                  .arg(error.message, error.detail));

        // Identical-frame folding may produce FEWER image frames than planned,
        // but a file with MORE frames than planned is never valid.
        VerifyExpectation wrongCount = expected;
        wrongCount.outputFrames = 1;
        ExportError countError;
        check(!verifyArtifact(path, wrongCount, &countError),
              QStringLiteral("a WebP with 2 frames is not accepted as a 1-frame animation"));
        check(countError.code == ExportError::VerifyFailed,
              QStringLiteral("and the refusal is a verify failure"));

        // Zero the first ANMF's payload: the envelope stays well-formed, but the
        // frame's VP8/VP8L bitstream is gone.
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            check(false, QStringLiteral("the WebP fixture is readable"));
            return;
        }
        QByteArray bytes = file.readAll();
        file.close();
        bool corrupted = false;
        int pos = 12;
        while (pos + 8 <= bytes.size()) {
            const QByteArray fourcc = bytes.mid(pos, 4);
            const quint32 size = quint32(quint8(bytes[pos + 4]))
                                 | (quint32(quint8(bytes[pos + 5])) << 8)
                                 | (quint32(quint8(bytes[pos + 6])) << 16)
                                 | (quint32(quint8(bytes[pos + 7])) << 24);
            if (fourcc == QByteArrayLiteral("ANMF") && size > 0) {
                for (quint32 i = 0; i < size; ++i) bytes[pos + 8 + int(i)] = 0;
                corrupted = true;
                break;
            }
            pos += 8 + int(size) + (int(size) & 1);
        }
        check(corrupted, QStringLiteral("the exported WebP has an ANMF chunk to corrupt"));
        const QString corruptPath = mDir + QStringLiteral("/verify-anim-corrupt.webp");
        QFile corrupt(corruptPath);
        check(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate),
              QStringLiteral("the corrupt fixture is writable"));
        corrupt.write(bytes);
        corrupt.close();
        const bool corruptOk = verifyArtifact(corruptPath, expected, &error);
        check(!corruptOk,
              QStringLiteral("a WebP whose frame payload is destroyed fails verification (%1)")
                  .arg(error.message));
        if (!corruptOk) {
            check(error.code == ExportError::VerifyFailed,
                  QStringLiteral("and reports VerifyFailed"));
        }
    }

    void verifierAcceptsGifWithFoldedDuplicateFrames() {
        const QString path = mDir + QStringLiteral("/folded.gif");
        QFile::remove(path);
        QImage frame(24, 24, QImage::Format_ARGB32);
        frame.fill(QColor(200, 40, 100));
        QList<QImage> frames;
        for (int i = 0; i < 5; ++i) frames.push_back(frame);
        media::GifEncoder::Config config;
        config.outputPath = path;
        config.fps = 10;
        config.transparent = false;
        config.paletteMode = media::GifEncoder::PaletteMode::Local;
        config.localChangedRects = true;
        QString encodeError;
        media::GifEncoder encoder;
        check(encoder.encode(frames, config, &encodeError),
              QStringLiteral("the folded-frame GIF fixture encodes (%1)").arg(encodeError));
        const media::ImageProbe probe = media::probeImage(path);
        check(probe.ok && probe.frames == 1,
              QStringLiteral("the encoder folded five identical frames into one image (%1)")
                  .arg(probe.frames));

        VerifyExpectation expected;
        expected.artifact = ctrl::ArtifactKind::Video;
        expected.size = QSize(24, 24);
        expected.outputFrames = 5;
        expected.fps = 10;
        expected.container = QStringLiteral("gif");
        ExportError error;
        check(verifyArtifact(path, expected, &error),
              QStringLiteral("the verifier accepts a valid folded GIF (%1: %2)")
                  .arg(error.message, error.detail));
    }

    void verifierRejectsWrongVideoFrameCount() {
        // The main video branch must compare frame count, not only a loose
        // duration tolerance: a 2-frame clip is within 0.25 s of a 1-frame plan.
        const QString path = mDir + QStringLiteral("/frame-count.mp4");
        QFile::remove(path);
        const ctrl::ExportTarget target = targetById(QStringLiteral("generic.video"));
        check(!target.id.isEmpty(), "the video destination row is in the table");
        const ExportSpec spec =
            realSpec(target, path, ctrl::FrameSelection::fromCount(2));
        const ExportResult r = runRealJob(spec, QSize(24, 24));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("the two-frame video verifies (%1; %2)")
                  .arg(r.error.message, r.error.detail));
        const media::VideoProbe probe = media::probeVideo(path);
        check(probe.ok && probe.videoFrames == 2,
              QStringLiteral("the probe reports two video frames (%1)")
                  .arg(probe.videoFrames));
        VerifyExpectation expected;
        expected.artifact = ctrl::ArtifactKind::Video;
        expected.size = QSize(24, 24);
        expected.outputFrames = 2;
        expected.fps = 24;
        expected.durationSeconds = 2.0 / 24.0;
        expected.container = QStringLiteral("mp4");
        ExportError error;
        check(verifyArtifact(path, expected, &error),
              QStringLiteral("the matching expectation verifies (%1: %2)")
                  .arg(error.message, error.detail));
        expected.outputFrames = 1;
        ExportError wrongCount;
        check(!verifyArtifact(path, expected, &wrongCount),
              "a 2-frame file is rejected when 1 frame was planned");
        check(wrongCount.code == ExportError::VerifyFailed,
              "and the wrong-frame-count refusal is VerifyFailed");
    }

    void uncappedVideoStreamVerifiesWithRealSink() {
        // ---- uncapped video, stream path, real encoder and verifier ------------
        const QString path = mDir + QStringLiteral("/real-video.mp4");
        QFile::remove(path);
        const ctrl::ExportTarget target = targetById(QStringLiteral("generic.video"));
        check(!target.id.isEmpty(), "the video destination row is in the table");
        const ExportSpec spec =
            realSpec(target, path, ctrl::FrameSelection::fromCount(2));
        const ExportResult r = runRealJob(spec, QSize(24, 24));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("an uncapped video verifies (%1; %2; %3)")
                  .arg(r.error.message, r.error.detail, r.log));
        const media::VideoProbe probe = media::probeVideo(path);
        check(probe.ok && probe.width == 24 && probe.height == 24,
              QStringLiteral("the video is the planned size (%1x%2)")
                  .arg(probe.width)
                  .arg(probe.height));
        check(r.files.size() == 1 && r.files.first().frames == 2,
              QStringLiteral("the video result reports its two frames (%1)")
                  .arg(r.files.isEmpty() ? -1 : r.files.first().frames));
        check(qAbs(r.durationSeconds - 2.0 / 24.0) < 1e-9,
              "the video duration is its frames over the output rate");
    }

    void cappedGifVerifiesWinningSizeAndFrames() {
        // ---- GIF goes through GifSink, and its fit still has to describe it -----
        const QString path = mDir + QStringLiteral("/capped.gif");
        QFile::remove(path);
        ctrl::ExportTarget target = targetById(QStringLiteral("post.tumblr.gif"));
        check(!target.id.isEmpty(), "the GIF destination row is in the table");
        target.degradeOrder = QStringList{QStringLiteral("scale")};
        target.minScalePct = 10;
        ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(3));
        spec.sizeCapBytes = 3000;
        spec.fitScale = true; // explicit scale lever; palette quality stays off here
        spec.fitQuality = false;
        const ExportResult r = runRealJob(spec, QSize(32, 32));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("a capped GIF verifies against its winning attempt (%1; %2; %3)")
                  .arg(r.error.message, r.error.detail, r.log));
        check(r.attempts > 1, "the GIF fit needed more than one attempt");
        check(r.totalBytes() <= 3000,
              QStringLiteral("the fitted GIF is under the cap (%1 bytes)").arg(r.totalBytes()));
        const media::ImageProbe probe = media::probeImage(path);
        check(probe.ok && (probe.size.width() < 32 || probe.size.height() < 32),
              QStringLiteral("the fitted GIF was scaled down (%1x%2)")
                  .arg(probe.size.width())
                  .arg(probe.size.height()));
        check(r.files.size() == 1 && r.files.first().frames == 3,
              QStringLiteral("the fitted GIF reports its three frames (%1)")
                  .arg(r.files.isEmpty() ? -1 : r.files.first().frames));
        check(qAbs(r.durationSeconds - 3.0 / 24.0) < 1e-9,
              "the fitted GIF duration is its frames over the output rate");
    }

    void animatedImageContainersVerifyWithRealSinks() {
        // ---- WebP (stream), APNG (memory capture), GIF: container metadata ------
        {
            const QString path = mDir + QStringLiteral("/anim.webp");
            QFile::remove(path);
            const ctrl::ExportTarget target = targetById(QStringLiteral("generic.animation"));
            check(!target.id.isEmpty(), "the animated-image destination row is in the table");
            ExportSpec spec =
                realSpec(target, path, ctrl::FrameSelection::fromCount(2));
            spec.output.capture = CapturePolicy::Stream;
            const ExportResult r = runRealJob(spec, QSize(24, 24));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("an animated WebP verifies through its container (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            const media::ImageProbe probe = media::probeImage(path);
            check(probe.ok && probe.size == QSize(24, 24),
                  QStringLiteral("the WebP reads back at the planned size (%1x%2)")
                      .arg(probe.size.width())
                      .arg(probe.size.height()));
            check(probe.format == QLatin1String("webp"),
                  QStringLiteral("the WebP is a WebP (%1)").arg(probe.format));
            check(r.files.size() == 1 && r.files.first().frames == 2,
                  QStringLiteral("the WebP result reports its two frames (%1)")
                      .arg(r.files.isEmpty() ? -1 : r.files.first().frames));
        }
        {
            const QString path = mDir + QStringLiteral("/anim.apng");
            QFile::remove(path);
            ctrl::ExportTarget target;
            target.id = QStringLiteral("test.apng");
            target.label = QStringLiteral("APNG test");
            target.klass = ctrl::DestClass::Direct;
            target.container = QStringLiteral("apng");
            target.codec = QStringLiteral("apng");
            target.codecs = QStringList{QStringLiteral("apng")};
            target.defaultCodec = QStringLiteral("apng");
            target.pixFmt = QStringLiteral("rgba");
            target.artifact = ctrl::ArtifactKind::Video;
            target.alpha = ctrl::Capability::Required;
            target.audio = ctrl::Capability::Forbidden;
            target.loop = ctrl::Capability::DefaultOn;
            target.size.mode = ctrl::SizeMode::Free;
            target.verified = true;
            ExportSpec spec =
                realSpec(target, path, ctrl::FrameSelection::fromCount(2));
            spec.output.capture = CapturePolicy::Memory;
            const ExportResult r = runRealJob(spec, QSize(24, 24));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("an APNG verifies through its container (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            check(r.files.size() == 1 && r.files.first().frames == 2,
                  QStringLiteral("the APNG result reports its two frames (%1)")
                      .arg(r.files.isEmpty() ? -1 : r.files.first().frames));
            const media::ImageProbe probe = media::probeImage(path);
            check(probe.ok && probe.size == QSize(24, 24),
                  QStringLiteral("the APNG reads back at the planned size (%1x%2)")
                      .arg(probe.size.width())
                      .arg(probe.size.height()));
            check(qAbs(r.durationSeconds - 2.0 / 24.0) < 1e-9,
                  "the APNG duration is its frames over the output rate");
        }
        {
            const QString path = mDir + QStringLiteral("/anim.gif");
            QFile::remove(path);
            const ctrl::ExportTarget target = targetById(QStringLiteral("post.tumblr.gif"));
            check(!target.id.isEmpty(), "the GIF destination row is in the table");
            const ExportSpec spec =
                realSpec(target, path, ctrl::FrameSelection::fromCount(2));
            const ExportResult r = runRealJob(spec, QSize(24, 24));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("a GIF verifies (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            const media::ImageProbe probe = media::probeImage(path);
            check(probe.ok && probe.size == QSize(24, 24) && probe.format == QLatin1String("gif"),
                  QStringLiteral("the GIF reads back at the planned size (%1x%2, %3)")
                      .arg(probe.size.width())
                      .arg(probe.size.height())
                      .arg(probe.format));
            check(r.files.size() == 1 && r.files.first().frames == 2,
                  QStringLiteral("the GIF result reports its two frames (%1)")
                      .arg(r.files.isEmpty() ? -1 : r.files.first().frames));
        }
    }

    void destinationLoopRowsUseTheContainerField() {
        // The three shipped destination rows with finite loop contracts carry
        // them into the container's own loop field, not only into prose.
        struct Case {
            const char* id;
            int frames;
            int requested;
            int expectedLoop;
            const char* format;
        };
        const Case cases[] = {
            {"line.sticker", 5, 2, 2, "apng"},
            {"kakaotalk.sticker", 2, 0, 4, "webp"},
            {"wechat.sticker", 2, 5, 0, "gif"},
        };
        for (const Case& c : cases) {
            const QString id = QString::fromLatin1(c.id);
            const QString path = mDir + QStringLiteral("/loop-") + id
                                 + QStringLiteral(".") + QString::fromLatin1(c.format);
            QFile::remove(path);
            ctrl::ExportTarget target = targetById(id);
            check(!target.id.isEmpty(), QStringLiteral("%1 row loads").arg(id));
            ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(c.frames));
            spec.request.loopCount = c.requested;
            // Isolate the loop contract from the destination byte cap's fit.
            spec.fitUnderLimit = false;
            const ExportResult r = runRealJob(spec, QSize(64, 64));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("%1 exports (%2; %3; %4)")
                      .arg(id, r.error.message, r.error.detail, r.log));
            if (r.status != ExportStatus::Ok) continue;
            const media::AnimationProbe probe = media::probeAnimation(path);
            check(probe.ok && probe.format == QLatin1String(c.format),
                  QStringLiteral("%1 writes %2 (%3: %4)")
                      .arg(id, QString::fromLatin1(c.format), probe.format, probe.error));
            check(probe.loopCount == c.expectedLoop,
                  QStringLiteral("%1 stores loop %2 (got %3)")
                      .arg(id).arg(c.expectedLoop).arg(probe.loopCount));
            check(probe.frames == c.frames,
                  QStringLiteral("%1 stores %2 frames (got %3)")
                      .arg(id).arg(c.frames).arg(probe.frames));
        }
    }

    void animatedTimingChecksAreNotWaived() {
        // APNG and WebP verifiers must check per-frame timing (and folded-frame
        // timing sums), not only dimensions/frame count. A damaged delay table
        // must fail verification even when the envelope is otherwise valid.
        VerifyExpectation apngExpected;
        apngExpected.artifact = ctrl::ArtifactKind::Video;
        apngExpected.size = QSize(320, 320);
        apngExpected.outputFrames = 2;
        apngExpected.fps = 24;
        apngExpected.container = QStringLiteral("apng");
        apngExpected.loopCount = 0;
        {
            const QString path = mDir + QStringLiteral("/timing.apng");
            QFile::remove(path);
            ctrl::ExportTarget target = targetById(QStringLiteral("discord.sticker"));
            check(!target.id.isEmpty(), QStringLiteral("discord.sticker row loads"));
            ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(2));
            spec.fitUnderLimit = false;
            const ExportResult r = runRealJob(spec, QSize(64, 64));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("the APNG timing fixture exports (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            ExportError error;
            check(verifyArtifact(path, apngExpected, &error),
                  QStringLiteral("the intact APNG verifies (%1: %2)")
                      .arg(error.message, error.detail));
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                QByteArray bytes = file.readAll();
                file.close();
                // Find the first fcTL payload and set delay_num/delay_den to
                // 1000/1000 (one second instead of one 24 fps frame).
                int pos = 8;
                bool patched = false;
                while (pos + 8 <= bytes.size()) {
                    const quint32 size = (quint32(quint8(bytes[pos])) << 24)
                                         | (quint32(quint8(bytes[pos + 1])) << 16)
                                         | (quint32(quint8(bytes[pos + 2])) << 8)
                                         | quint32(quint8(bytes[pos + 3]));
                    const QByteArray type = bytes.mid(pos + 4, 4);
                    const int payload = pos + 8;
                    if (qint64(payload) + qint64(size) + 4 > bytes.size()) break;
                    if (type == QByteArrayLiteral("fcTL") && size >= 26) {
                        bytes[payload + 20] = 0x03;
                        bytes[payload + 21] = 0xe8;
                        bytes[payload + 22] = 0x03;
                        bytes[payload + 23] = 0xe8;
                        patched = true;
                        break;
                    }
                    pos = payload + int(size) + 4;
                }
                check(patched, QStringLiteral("the APNG fixture has an fcTL chunk to damage"));
                const QString badPath = mDir + QStringLiteral("/timing-bad.apng");
                QFile bad(badPath);
                if (bad.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    bad.write(bytes);
                    bad.close();
                    ExportError badError;
                    check(!verifyArtifact(badPath, apngExpected, &badError),
                          QStringLiteral("an APNG with a one-second frame fails timing"));
                    check(badError.code == ExportError::VerifyFailed,
                          QStringLiteral("and the refusal is VerifyFailed"));
                }
            }
        }
        {
            const QString path = mDir + QStringLiteral("/timing.webp");
            QFile::remove(path);
            ctrl::ExportTarget target = targetById(QStringLiteral("generic.animation"));
            check(!target.id.isEmpty(), QStringLiteral("generic.animation row loads"));
            ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(2));
            const ExportResult r = runRealJob(spec, QSize(24, 24));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("the WebP timing fixture exports (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            VerifyExpectation expected;
            expected.artifact = ctrl::ArtifactKind::Video;
            expected.size = QSize(24, 24);
            expected.outputFrames = 2;
            expected.fps = 24;
            expected.container = QStringLiteral("webp");
            expected.loopCount = 0;
            ExportError error;
            check(verifyArtifact(path, expected, &error),
                  QStringLiteral("the intact WebP verifies (%1: %2)")
                      .arg(error.message, error.detail));
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                QByteArray bytes = file.readAll();
                file.close();
                int pos = 12;
                bool patched = false;
                while (pos + 8 <= bytes.size()) {
                    const QByteArray fourcc = bytes.mid(pos, 4);
                    const quint32 size = quint32(quint8(bytes[pos + 4]))
                                         | (quint32(quint8(bytes[pos + 5])) << 8)
                                         | (quint32(quint8(bytes[pos + 6])) << 16)
                                         | (quint32(quint8(bytes[pos + 7])) << 24);
                    const int payload = pos + 8;
                    if (qint64(payload) + qint64(size) > bytes.size()) break;
                    if (fourcc == QByteArrayLiteral("ANMF") && size >= 16) {
                        // ANMF duration is a 24-bit little-endian millisecond
                        // count at payload+12: make the first frame 1 ms.
                        bytes[payload + 12] = 0x01;
                        bytes[payload + 13] = 0x00;
                        bytes[payload + 14] = 0x00;
                        patched = true;
                        break;
                    }
                    pos = payload + int(size) + (int(size) & 1);
                }
                check(patched, QStringLiteral("the WebP fixture has an ANMF chunk to damage"));
                const QString badPath = mDir + QStringLiteral("/timing-bad.webp");
                QFile bad(badPath);
                if (bad.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    bad.write(bytes);
                    bad.close();
                    ExportError badError;
                    check(!verifyArtifact(badPath, expected, &badError),
                          QStringLiteral("a WebP with a 1 ms frame fails timing"));
                    check(badError.code == ExportError::VerifyFailed,
                          QStringLiteral("and the refusal is VerifyFailed"));
                }
            }
        }
    }

    void writeLogFailureIsReportedInWarnings() {
        const QString dir = freshDir(QStringLiteral("job_log"));
        const QString logAsDir = dir + QStringLiteral("/log-as-dir");
        check(QDir().mkpath(logAsDir), QStringLiteral("a directory at the log path exists"));
        ExportSpec spec = makeSpec(dir + QStringLiteral("/logged.mp4"));
        spec.logPath = logAsDir; // QFile cannot open a directory: the log write fails
        const Run run = runJob(spec, videoPlan(2), 2);
        check(run.result.status == ExportStatus::Ok,
              QStringLiteral("the export still succeeds without its log (%1)")
                  .arg(run.result.error.message));
        bool warned = false;
        for (const QString& warning : run.result.warnings) {
            if (warning.contains(QStringLiteral("export log could not be written"))) warned = true;
        }
        check(warned,
              QStringLiteral("the failed log write is a result warning (%1)")
                  .arg(run.result.warnings.join(QStringLiteral(" | "))));
    }

    void failedRendererFactoryCleansTemporaryOutput() {
        const QString root = freshDir(QStringLiteral("job_no_renderer"));
        const QString outDir = root + QStringLiteral("/seq");
        ExportSpec spec = makeSpec(outDir);
        spec.output.imageStem = QStringLiteral("job");
        ExportJob job(nullptr, spec);
        ProjectFacts facts;
        facts.imageSize = QSize(16, 16);
        facts.fps = 24;
        facts.frameRange = util::Range(0, 99);
        job.setProjectFacts(facts);
        job.setPresetPlan(sequencePlan(2));
        job.setRendererFactory([](const ctrl::ExportPlan&) {
            return std::unique_ptr<IExportRenderer>();
        });
        job.start();
        const ExportResult r = job.result();
        check(r.status == ExportStatus::Failed, QStringLiteral("a missing renderer fails the job"));
        check(tempLeftovers(root).isEmpty(),
              QStringLiteral("no temporary sequence folder survives (%1)")
                  .arg(tempLeftovers(root).join(QStringLiteral(", "))));
        check(!QFileInfo::exists(outDir),
              QStringLiteral("the folder the transaction created is removed too"));
    }

    void productDestinationCapAndFitContracts() {
        // A destination's published byte cap is enforced by default: a lossy
        // video fits through a derived target bitrate/quality without changing
        // its size, frame count or rate.
        {
            const QString path = mDir + QStringLiteral("/dest-cap-video.mp4");
            QFile::remove(path);
            ctrl::ExportTarget target = targetById(QStringLiteral("generic.video"));
            check(!target.id.isEmpty(), "generic.video row loads");
            target.caps.maxBytes = 2800;
            ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(7));
            const ExportResult r = runRealJob(spec, QSize(64, 64));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("a destination-capped video exports (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            if (r.status == ExportStatus::Ok) {
                check(r.fitRan && r.fitLimitIsDestination && r.fitLimitBytes == 2800,
                      QStringLiteral("the destination cap ran the fit (%1/%2/%3)")
                          .arg(r.fitRan).arg(r.fitLimitIsDestination).arg(r.fitLimitBytes));
                check(r.totalBytes() <= 2800,
                      QStringLiteral("the destination cap is met (%1 bytes)").arg(r.totalBytes()));
                check(r.outputSize == QSize(64, 64) && r.outputFrames == 7 && r.outputFps == 24,
                      QStringLiteral("quality/bitrate fit keeps geometry/timing (%1x%2 %3f %4fps)")
                          .arg(r.outputSize.width()).arg(r.outputSize.height())
                          .arg(r.outputFrames).arg(r.outputFps));
                check(!r.fitLevers.contains(QStringLiteral("scale"))
                          && !r.fitLevers.contains(QStringLiteral("frames")),
                      QStringLiteral("no scale/frames consent was invented (%1)")
                          .arg(r.fitLevers.join(QLatin1Char(','))));
                check(r.qualityText.contains(QStringLiteral("kbps"))
                          || r.qualityText.contains(QStringLiteral("CRF")),
                      QStringLiteral("the winning rate/quality is reported (%1)").arg(r.qualityText));
            }
        }
        // Lossless PNG with a destination cap and no lever consent refuses
        // clearly and commits nothing rather than silently shrinking/dropping.
        {
            const QString path = mDir + QStringLiteral("/dest-cap-lossless-refusal.png");
            QFile::remove(path);
            ctrl::ExportTarget target = targetById(QStringLiteral("still.pixiv.illustration"));
            check(!target.id.isEmpty(), "PNG still row loads");
            target.caps.maxBytes = 400;
            ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(1));
            const ExportResult r = runRealJob(spec, QSize(64, 64));
            check(r.status == ExportStatus::Failed,
                  QStringLiteral("an unfittable lossless destination cap fails (%1)")
                      .arg(int(r.status)));
            check((r.error.message + r.error.detail).contains(QStringLiteral("no quality setting")),
                  QStringLiteral("the refusal says the format has no quality lever (%1 | %2)")
                      .arg(r.error.message, r.error.detail));
            check(!QFileInfo::exists(path), "nothing is committed on the refused cap");
        }
        // Same cap with explicit scale consent fits and verifies at the winning size.
        {
            const QString path = mDir + QStringLiteral("/dest-cap-lossless-scaled.png");
            QFile::remove(path);
            ctrl::ExportTarget target = targetById(QStringLiteral("still.pixiv.illustration"));
            target.caps.maxBytes = 1500;
            ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(1));
            spec.fitScale = true;
            const ExportResult r = runRealJob(spec, QSize(64, 64));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("a destination-capped PNG with scale consent exports (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            if (r.status == ExportStatus::Ok) {
                check(r.totalBytes() <= 1500,
                      QStringLiteral("the scaled PNG meets the destination cap (%1)").arg(r.totalBytes()));
                check(r.fitLevers.contains(QStringLiteral("scale")),
                      QStringLiteral("the report names the scale lever (%1)")
                          .arg(r.fitLevers.join(QLatin1Char(','))));
                const QImage image(path);
                check(!image.isNull() && image.width() < 64 && image.height() < 64,
                      QStringLiteral("the written PNG is the winning smaller size (%1x%2)")
                          .arg(image.width()).arg(image.height()));
            }
        }
        // JPEG imageQuality is a real fit lever: the file it writes gets smaller
        // and is verified at the winning quality.
        {
            const QString path = mDir + QStringLiteral("/image-quality-fit.jpg");
            QFile::remove(path);
            ctrl::ExportTarget target = writeTarget(QStringLiteral("jpg"), ctrl::ArtifactKind::Still);
            target.caps.maxBytes = 1500;
            ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(1));
            spec.output.imageQuality = 95;
            const ExportResult r = runRealJob(spec, QSize(64, 64));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("a JPEG capped still fits through imageQuality (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            if (r.status == ExportStatus::Ok) {
                check(r.fitRan && r.totalBytes() <= 1500,
                      QStringLiteral("the JPEG fit meets its cap (%1 bytes)").arg(r.totalBytes()));
                check(r.fitLevers.contains(QStringLiteral("quality")),
                      QStringLiteral("the JPEG report names the quality lever (%1)")
                          .arg(r.fitLevers.join(QLatin1Char(','))));
                check(r.qualityText.contains(QStringLiteral("JPEG quality")),
                      QStringLiteral("the winning JPEG quality is reported (%1)").arg(r.qualityText));
                const QImage image(path);
                check(!image.isNull() && image.size() == QSize(64, 64),
                      "the fitted JPEG is readable at the planned size");
            }
        }
        // WebP stills use the same imageQuality writer knob and fit lever.
        {
            const QString path = mDir + QStringLiteral("/image-quality-fit.webp");
            QFile::remove(path);
            ctrl::ExportTarget target = writeTarget(QStringLiteral("webp"), ctrl::ArtifactKind::Still);
            target.caps.maxBytes = 1500;
            ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(1));
            spec.output.imageQuality = 95;
            const ExportResult r = runRealJob(spec, QSize(64, 64));
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("a WebP capped still fits through imageQuality (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            if (r.status == ExportStatus::Ok) {
                check(r.fitRan && r.totalBytes() <= 1500,
                      QStringLiteral("the WebP fit meets its cap (%1 bytes)").arg(r.totalBytes()));
                check(r.fitLevers.contains(QStringLiteral("quality")),
                      QStringLiteral("the WebP report names the quality lever (%1)")
                          .arg(r.fitLevers.join(QLatin1Char(','))));
                check(r.qualityText.contains(QStringLiteral("WebP quality")),
                      QStringLiteral("the winning WebP quality is reported (%1)").arg(r.qualityText));
            }
            const QString high = mDir + QStringLiteral("/wq95.webp");
            const QString low = mDir + QStringLiteral("/wq2.webp");
            QFile::remove(high);
            QFile::remove(low);
            ctrl::ExportTarget plain = writeTarget(QStringLiteral("webp"), ctrl::ArtifactKind::Still);
            ExportSpec highSpec = realSpec(plain, high, ctrl::FrameSelection::fromCount(1));
            highSpec.output.imageQuality = 95;
            ExportSpec lowSpec = realSpec(plain, low, ctrl::FrameSelection::fromCount(1));
            lowSpec.output.imageQuality = 2;
            const ExportResult hi = runRealJob(highSpec, QSize(64, 64));
            const ExportResult lo = runRealJob(lowSpec, QSize(64, 64));
            check(hi.status == ExportStatus::Ok && lo.status == ExportStatus::Ok,
                  QStringLiteral("both WebP qualities export (%1; %2; %3; %4)")
                      .arg(hi.error.message, lo.error.message, hi.error.detail, lo.error.detail));
            if (hi.status == ExportStatus::Ok && lo.status == ExportStatus::Ok) {
                check(hi.totalBytes() > lo.totalBytes(),
                      QStringLiteral("WebP quality 95 writes more bytes than quality 2 (%1 vs %2)")
                          .arg(hi.totalBytes()).arg(lo.totalBytes()));
            }
        }

        // The writer quality control itself changes a real closed-range JPEG's
        // bytes (not an inert UI field).
        {
            const QString high = mDir + QStringLiteral("/q95.jpg");
            const QString low = mDir + QStringLiteral("/q5.jpg");
            QFile::remove(high);
            QFile::remove(low);
            ctrl::ExportTarget target = writeTarget(QStringLiteral("jpg"), ctrl::ArtifactKind::Still);
            ExportSpec highSpec = realSpec(target, high, ctrl::FrameSelection::fromCount(1));
            highSpec.output.imageQuality = 95;
            ExportSpec lowSpec = realSpec(target, low, ctrl::FrameSelection::fromCount(1));
            lowSpec.output.imageQuality = 5;
            const ExportResult hi = runRealJob(highSpec, QSize(64, 64));
            const ExportResult lo = runRealJob(lowSpec, QSize(64, 64));
            check(hi.status == ExportStatus::Ok && lo.status == ExportStatus::Ok,
                  QStringLiteral("both JPEG qualities export (%1; %2; %3; %4)")
                      .arg(hi.error.message, lo.error.message, hi.error.detail, lo.error.detail));
            if (hi.status == ExportStatus::Ok && lo.status == ExportStatus::Ok) {
                check(hi.totalBytes() > lo.totalBytes(),
                      QStringLiteral("quality 95 writes more bytes than quality 5 (%1 vs %2)")
                          .arg(hi.totalBytes()).arg(lo.totalBytes()));
            }
        }
    }

    void cancelDuringFitCleansTemporaryAndKeepsTarget() {
        const QString root = freshDir(QStringLiteral("job_cancel_fit"));
        const QString path = root + QStringLiteral("/capped.png");
        {
            QFile old(path);
            check(old.open(QIODevice::WriteOnly | QIODevice::Truncate), "the old target exists");
            old.write("old");
        }
        ctrl::ExportTarget target = targetById(QStringLiteral("still.pixiv.illustration"));
        check(!target.id.isEmpty(), QStringLiteral("the still destination row is in the table"));
        target.degradeOrder = QStringList{QStringLiteral("scale")};
        target.minScalePct = 10;
        ExportSpec spec = realSpec(target, path, ctrl::FrameSelection::fromCount(1));
        spec.sizeCapBytes = 1000;

        ExportJob job(nullptr, spec);
        ProjectFacts facts;
        facts.imageSize = QSize(64, 64);
        facts.fps = 24;
        facts.frameRange = util::Range(0, 999);
        job.setProjectFacts(facts);
        job.setRendererFactory([](const ctrl::ExportPlan&) {
            return std::unique_ptr<IExportRenderer>(new NoiseRenderer());
        });
        bool canceled = false;
        QObject::connect(&job, &ExportJob::progressChanged, &job,
                         [&](const ExportProgress& aProgress) {
                             if (!canceled && aProgress.stage == ExportStage::Fitting
                                 && aProgress.attempt >= 1) {
                                 canceled = true;
                                 job.cancel();
                             }
                         });
        job.start();
        const ExportResult r = job.result();
        check(canceled, QStringLiteral("the fitting export was canceled during the fit loop"));
        check(r.status == ExportStatus::Canceled && r.error.code == ExportError::Canceled,
              QStringLiteral("the fit cancel is a Canceled result (%1)").arg(r.error.message));
        QFile kept(path);
        check(kept.open(QIODevice::ReadOnly) && kept.readAll() == "old",
              QStringLiteral("the old target is untouched"));
        check(tempLeftovers(root).isEmpty(),
              QStringLiteral("no temporary output survives (%1)")
                  .arg(tempLeftovers(root).join(QStringLiteral(", "))));
    }

    void sequenceFailureCleansTemporaryOutput() {
        const QString outDir = freshDir(QStringLiteral("job_seq_fail"));
        ExportSpec spec = makeSpec(outDir);
        spec.output.imageStem = QStringLiteral("job");
        const Run run = runJob(spec, sequencePlan(4), 4, -1, 1);
        check(run.result.status == ExportStatus::Failed,
              QStringLiteral("a failed sequence export fails"));
        check(tempLeftovers(outDir).isEmpty(),
              QStringLiteral("and leaves no temporary folder (%1)")
                  .arg(tempLeftovers(outDir).join(QStringLiteral(", "))));
        check(QDir(outDir).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
                  .isEmpty(),
              QStringLiteral("and no frame files"));
    }
};

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    TestExportJob test;
    return QTest::qExec(&test, argc, argv);
}
#include "export_job.moc"
