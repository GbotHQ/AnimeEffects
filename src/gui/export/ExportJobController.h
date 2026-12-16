#ifndef GUI_EXPORT_EXPORTJOBCONTROLLER_H
#define GUI_EXPORT_EXPORTJOBCONTROLLER_H

#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include "ctrl/export/ExportTypes.h"
#include "media/AudioMixer.h"

namespace core {
class Project;
}

namespace gui {

class ExportFormModel;
class ExportHistoryModel;
class ExportPreviewImageProvider;
class ExportQueue;

// The settings page's "Export" button, the progress page's numbers and the result
// page's record, as one object the scene binds to.
//
// It owns no engine logic: the spec comes from the form model, the work runs in
// the shared ExportQueue (one export at a time), and the record goes to the
// shared ExportHistoryModel. What lives here is the DIALOG's view of one job:
// which queue item is ours, the stage and frame text while it runs, and the
// result the page states afterwards.
class ExportJobController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    // Cancel has been asked for and the job has not reported yet. The page says
    // "Canceling…" instead of offering a second click to nowhere.
    Q_PROPERTY(bool canceling READ canceling NOTIFY progressChanged)
    Q_PROPERTY(QString stageText READ stageText NOTIFY progressChanged)
    Q_PROPERTY(int framesDone READ framesDone NOTIFY progressChanged)
    Q_PROPERTY(int framesTotal READ framesTotal NOTIFY progressChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString frameText READ frameText NOTIFY progressChanged)
    Q_PROPERTY(QString etaText READ etaText NOTIFY progressChanged)
    // The fit loop's attempts: an honest progress unit for work with no
    // proportional time (one attempt re-encodes the whole set).
    Q_PROPERTY(QString fitText READ fitText NOTIFY progressChanged)
    // The live frame the progress page shows, as image://exportlive/<revision>.
    // 0 means no frame has arrived yet (the static poster stays).
    Q_PROPERTY(int previewRevision READ previewRevision NOTIFY previewChanged)
    // The live frame's own aspect, known only once one arrives; a quick export
    // has no settings-page preview to supply it.
    Q_PROPERTY(qreal previewAspect READ previewAspect NOTIFY previewChanged)

    Q_PROPERTY(bool hasResult READ hasResult NOTIFY resultChanged)
    Q_PROPERTY(QString resultStatus READ resultStatus NOTIFY resultChanged)
    Q_PROPERTY(QString resultSummary READ resultSummary NOTIFY resultChanged)
    Q_PROPERTY(QString resultPath READ resultPath NOTIFY resultChanged)
    // The file's own directory, which is what "where did it go" asks; a
    // sequence's first file path would name one frame of many.
    Q_PROPERTY(QString resultFolder READ resultFolder NOTIFY resultChanged)
    Q_PROPERTY(QString resultName READ resultName NOTIFY resultChanged)
    Q_PROPERTY(qint64 resultBytes READ resultBytes NOTIFY resultChanged)
    Q_PROPERTY(QString resultBytesText READ resultBytesText NOTIFY resultChanged)
    Q_PROPERTY(QString resultDurationText READ resultDurationText NOTIFY resultChanged)
    // The written bytes against the limit that applied to this export: a user
    // size cap or the destination's own. Empty when no cap applied.
    Q_PROPERTY(QString resultCapText READ resultCapText NOTIFY resultChanged)
    Q_PROPERTY(bool resultHasCap READ resultHasCap NOTIFY resultChanged)
    Q_PROPERTY(bool resultOverCap READ resultOverCap NOTIFY resultChanged)
    // "Fitted in N attempts." for a capped export that needed more than one.
    Q_PROPERTY(QString resultFitText READ resultFitText NOTIFY resultChanged)
    Q_PROPERTY(QStringList resultWarnings READ resultWarnings NOTIFY resultChanged)
    Q_PROPERTY(QString resultError READ resultError NOTIFY resultChanged)
    Q_PROPERTY(QString resultDetail READ resultDetail NOTIFY resultChanged)
    Q_PROPERTY(QString resultLog READ resultLog NOTIFY resultChanged)
    Q_PROPERTY(QString resultLogPath READ resultLogPath NOTIFY resultChanged)
    Q_PROPERTY(bool resultHasFile READ resultHasFile NOTIFY resultChanged)
    Q_PROPERTY(bool resultIsSequence READ resultIsSequence NOTIFY resultChanged)
    // Why the last "Add to queue" did not add a row (for example a snapshot
    // failure). Empty after a successful enqueue.
    Q_PROPERTY(QString lastEnqueueError READ lastEnqueueError NOTIFY lastEnqueueErrorChanged)

public:
    ExportJobController(ExportFormModel* aForm, ExportQueue* aQueue,
                        ExportHistoryModel* aHistory, QObject* aParent = nullptr);

    void setProject(core::Project* aProject) { mProject = aProject; }
    core::Project* project() const { return mProject; }
    void setAudioTracks(const QVector<media::AudioMixer::Track>& aTracks) { mTracks = aTracks; }

    // The dialog owns the engine registration; the provider's lifetime is the
    // engine's. The controller only stores frames in it while its own item runs.
    void setPreviewProvider(ExportPreviewImageProvider* aProvider) {
        mPreviewProvider = aProvider;
    }
    ExportPreviewImageProvider* previewProvider() const { return mPreviewProvider; }
    // The maximum box for the live frame, in device pixels. Empty disables it.
    void setPreviewSize(const QSize& aSize) { mPreviewSize = aSize; }

    int previewRevision() const { return mPreviewRevision; }
    qreal previewAspect() const { return mPreviewAspect; }

    bool running() const { return mPending; }
    bool canceling() const { return mCanceling; }

    QString stageText() const;
    int framesDone() const { return mFramesDone; }
    int framesTotal() const { return mFramesTotal; }
    // 0..1 for the bar; -1 while the work has no honest proportion (fitting).
    double progress() const;
    QString frameText() const;
    QString etaText() const;
    QString fitText() const;

    bool hasResult() const { return mHasResult; }
    QString resultStatus() const;
    QString resultSummary() const;
    QString resultPath() const;
    QString resultFolder() const;
    QString resultName() const;
    qint64 resultBytes() const;
    QString resultBytesText() const;
    QString resultDurationText() const;
    QString resultCapText() const;
    bool resultHasCap() const;
    bool resultOverCap() const;
    QString resultFitText() const;
    QStringList resultWarnings() const;
    QString resultError() const;
    QString resultDetail() const;
    QString resultLog() const;
    QString resultLogPath() const;
    bool resultHasFile() const;
    bool resultIsSequence() const;
    QString lastEnqueueError() const { return mLastEnqueueError; }

    // The spec the current/last job ran, for the history record.
    const ctrl::exporting::ExportSpec& spec() const { return mSpec; }

    Q_INVOKABLE void start();
    // Queue the current settings as a job and return immediately. The shared
    // queue starts it when the one before it has finished, so the window can
    // show the list and keep editing for the next one. Returns false when the
    // form cannot build a valid spec.
    Q_INVOKABLE bool enqueueCurrent();
    Q_INVOKABLE void cancel();
    // Clear the last result so the next export does not open on a stale page.
    Q_INVOKABLE void reset();
    Q_INVOKABLE void showInFolder() const;
    Q_INVOKABLE void play() const;
    // "Export again": the dialog returns to its settings page with the spec intact.
    Q_INVOKABLE void exportAgain();

signals:
    // Emitted synchronously before the item is enqueued. The dialog's preview
    // uses it to stop its own GL worker: both share the viewport's textures, and
    // only one may render at a time.
    void aboutToStart();
    void runningChanged();
    void progressChanged();
    void resultChanged();
    void previewChanged();
    void lastEnqueueErrorChanged();
    void finished();
    void againRequested();

private:
    void onQueueProgress(const ctrl::exporting::ExportProgress& aProgress);
    QString queueLabel() const;
    void onItemFinished(int aIndex);
    void onQueueItemRemoved(int aIndex, const QString& aId);
    void finishCanceledLocally();

    ExportFormModel* mForm = nullptr;
    ExportQueue* mQueue = nullptr;
    ExportHistoryModel* mHistory = nullptr;
    ExportPreviewImageProvider* mPreviewProvider = nullptr;
    QSize mPreviewSize;
    int mPreviewRevision = 0;
    qreal mPreviewAspect = 1.0;
    core::Project* mProject = nullptr;
    QVector<media::AudioMixer::Track> mTracks;

    ctrl::exporting::ExportSpec mSpec;
    ctrl::exporting::ExportResult mResult;
    ctrl::exporting::ExportStage mStage = ctrl::exporting::ExportStage::Preparing;
    QString mItemId;
    QString mLastEnqueueError;
    bool mPending = false;
    bool mCanceling = false;
    // The artifact the started export writes, from the plan the form showed: a
    // one-frame sequence is still a sequence, and Play must not open its PNG.
    bool mResultIsSequence = false;
    bool mHasResult = false;
    int mFramesDone = 0;
    int mFramesTotal = 0;
    int mAttempt = 0;
    int mAttempts = 0;
    int mPass = 0;
    int mPasses = 0;
    qint64 mElapsedMs = 0;
    qint64 mEtaMs = -1;
    QString mDestinationLabel;
    // The limit this export was subject to, captured at start so the result page
    // states the same number the form did even if a preference changes later.
    qint64 mCapBytes = 0;
    bool mCapIsUser = false;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTJOBCONTROLLER_H
