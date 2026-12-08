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
#include <QTextStream>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include "ctrl/export/EncoderSink.h"
#include "ctrl/export/ExportJob.h"
#include "ctrl/export/ExportRenderer.h"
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
};

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    TestExportJob test;
    return QTest::qExec(&test, argc, argv);
}
#include "export_job.moc"
