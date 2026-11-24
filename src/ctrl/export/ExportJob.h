#ifndef CTRL_EXPORT_EXPORTJOB_H
#define CTRL_EXPORT_EXPORTJOB_H

#include <QElapsedTimer>
#include <QImage>
#include <QSize>
#include <QObject>
#include <QScopedPointer>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

#include "ctrl/export/ExportTypes.h"
#include "media/AudioMixer.h"

namespace core {
class Project;
}

namespace ctrl {
namespace exporting {

class IEncoderSink;
class IExportRenderer;
class OutputTransaction;
// One export, from the spec to a verified file.
//
// The job owns every step the old single-class exporter mixed together: the renderer,
// the sink choice, the frame store, the fit loop, the audio timeline, the
// temporary output and the result. It knows nothing about dialogs, saved
// settings, themes or the viewport: a failure is an ExportError value and the
// UI renders it.
//
// start() is synchronous today. A worker is a later decision gate; the job's
// interface does not change if one is added, because progress and the result
// are signals and the only shared state is the cancel flag.
class ExportJob : public QObject {
    Q_OBJECT
public:
    using RendererFactory =
        std::function<std::unique_ptr<IExportRenderer>(const ctrl::ExportPlan&)>;
    using SinkFactory = std::function<std::unique_ptr<IEncoderSink>(const ctrl::ExportPlan&)>;

    ExportJob(core::Project* aProject, ExportSpec aSpec, QObject* aParent = nullptr);
    ~ExportJob() override;

    // Test seams: a fake document, a fake render and a fake sink let the job's
    // lifecycle be gated without a GL context or a codec.
    void setProjectFacts(const ProjectFacts& aFacts) { mFacts = aFacts; }
    void setRendererFactory(RendererFactory aFactory) { mRendererFactory = std::move(aFactory); }
    void setSinkFactory(SinkFactory aFactory) { mSinkFactory = std::move(aFactory); }

    // The multi-track soundtrack, in PROJECT frame coordinates. Empty means the
    // project has no sound; `spec().mute` is the only user restriction.
    void setAudioTracks(const QVector<media::AudioMixer::Track>& aTracks) { mAudioTracks = aTracks; }

    // A small copy of the frame being encoded, for the progress page. The box is
    // in DEVICE pixels, chosen by the UI from its scale; an empty size disables it.
    // It is built from the frame the encoder already receives, so it adds no
    // second render or readback. Throttled to kPreviewIntervalMs.
    void setPreviewSize(const QSize& aSize) { mPreviewSize = aSize; }
    static constexpr int kPreviewIntervalMs = 100;

    // Execute a plan the caller has already resolved (the legacy facade and a
    // UI that planned on the form both do this). The job fills the project
    // facts the plan needs and runs the same engine; it does not re-plan and it
    // never lets the spec's target disagree with the plan it was handed.
    void setPresetPlan(const ctrl::ExportPlan& aPlan) {
        mPresetPlan = aPlan;
        mHasPresetPlan = true;
    }

    const ExportSpec& spec() const { return mSpec; }
    const ctrl::ExportPlan& plan() const { return mPlan; }
    const ExportResult& result() const { return mResult; }
    bool isRunning() const { return mRunning; }

    // A job can run on a worker. Cancellation then comes from another thread,
    // so it is a shared atomic the job polls between frames; `cancel()` stays
    // for the same-thread callers and tests.
    void setCancelFlag(std::shared_ptr<std::atomic<bool>> aFlag) {
        mCancelFlag = std::move(aFlag);
    }

    void start();
    void cancel();

signals:
    void progressChanged(const ctrl::exporting::ExportProgress& aProgress);
    // The latest encoded frame, downscaled to setPreviewSize(). Emitted from the
    // worker; a queued consumer receives a copy.
    void previewFrame(const QImage& aImage);
    void finished(const ctrl::exporting::ExportResult& aResult);

private:
    void run();
    bool isCanceled() const;
    void emitProgress(ExportStage aStage, int aDone, int aTotal, int aAttempt = 0,
                      int aAttempts = 0, int aPass = 0, int aPasses = 0);
    void emitPreview(const QImage& aFrame, const ctrl::ExportPlan& aPlan);
    void fail(const ExportError& aError);
    void succeed();
    void cleanup();
    void appendLog(const QString& aLine);
    void writeLogFile();
    ProjectFacts facts() const;
    std::unique_ptr<IEncoderSink> makeSink(const ctrl::ExportPlan& aPlan);
    std::unique_ptr<IExportRenderer> makeRenderer(const ctrl::ExportPlan& aPlan);

    core::Project* mProject = nullptr;
    ProjectFacts mFacts;
    ExportSpec mSpec;
    ctrl::ExportPlan mPlan;
    ctrl::ExportPlan mPresetPlan;
    bool mHasPresetPlan = false;
    ExportResult mResult;
    QVector<media::AudioMixer::Track> mAudioTracks;
    RendererFactory mRendererFactory;
    SinkFactory mSinkFactory;
    QScopedPointer<OutputTransaction> mTransaction;
    QStringList mWarnings;
    QStringList mLog;
    QElapsedTimer mElapsed;
    QSize mPreviewSize;
    QElapsedTimer mPreviewClock;
    qint64 mLastPreviewMs = -1000;
    bool mRunning = false;
    bool mCanceled = false;
    std::shared_ptr<std::atomic<bool>> mCancelFlag;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_EXPORTJOB_H
