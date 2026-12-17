#ifndef GUI_EXPORT_EXPORTQUEUE_H
#define GUI_EXPORT_EXPORTQUEUE_H

#include <QImage>
#include <QObject>
#include <QSet>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class QOpenGLContext;
class QOffscreenSurface;
class QThread;

#include "ctrl/export/ExportTypes.h"
#include "media/AudioMixer.h"
#include "util/LinkPointer.h"

namespace core {
class Project;
}

namespace gui {

struct FrozenProject;

// The application's exports waiting to run, and the one running.
//
// One job at a time. Entries store export settings and a life-linked handle to
// the document that queued them; they never copy pixels or hold the document
// alive. When rendering actually starts, the worker freezes the live document
// into ONE in-memory clone on its own offscreen QOpenGLContext (resource pixel
// buffers are shared by handle, so no artwork is duplicated). The live document
// stays editable while the clone renders, and an unchanged document shares the
// same clone across consecutive queued jobs. The frozen clone is released on
// that same worker context when the queue goes idle or paused, and before the
// context is destroyed; there is no on-disk snapshot, manifest or restart
// persistence.
//
// Progress and preview frames cross back as queued signals - the GUI event loop
// is never pumped by the engine - and Cancel is a shared atomic the job polls
// between frames. With AE_EXPORT_THREAD=0, or when no independent worker
// context can be created, the same frozen-state job runs inline on the calling
// thread with an independent context (or the existing GUI GL context).
class ExportQueue : public QObject {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY queueChanged)
    Q_PROPERTY(int runningIndex READ runningIndex NOTIFY currentChanged)
    Q_PROPERTY(bool running READ running NOTIFY currentChanged)
    // The live statement the Exports panel shows: which artifact is being
    // written and how far along it is (-1 while the job has no proportion).
    Q_PROPERTY(QString runningLabel READ runningLabel NOTIFY currentChanged)
    Q_PROPERTY(double runningProgress READ runningProgress NOTIFY progressChanged)
    // A paused queue keeps the running item running and starts nothing new;
    // "Stop" would cancel the running one, which per-item Cancel already does.
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
public:
    struct Item {
        // Stable identity across reorder/removal. The worker's progress/preview
        // callbacks match this rather than a row index.
        QString id;
        // The document that queued this job. It is only dereferenced when the
        // job starts, while the GUI thread waits for the clone; when the
        // document is gone the job fails with a clear message.
        util::LinkPointer<core::Project> sourceProject;
        ctrl::exporting::ExportSpec spec;
        QVector<media::AudioMixer::Track> tracks;
        QString label;
        // The destination label for the history record ("Video", "Discord
        // sticker"). The row's own label already carries it in parentheses, but
        // the record wants the field the settings page showed.
        QString destinationLabel;
        ctrl::exporting::ExportResult result;
        bool finished = false;
    };

    explicit ExportQueue(QObject* aParent = nullptr);
    ~ExportQueue() override;

    // Compatibility only: an export worker no longer shares the viewport's
    // context or textures; it renders its frozen clone through an independent
    // offscreen context. Preview code may still call this setter.
    void setShareContext(QOpenGLContext* aContext) { mShareContext = aContext; }
    QOpenGLContext* shareContext() const { return mShareContext; }
    // The live progress frame's maximum box, in device pixels. Empty disables it.
    void setPreviewSize(const QSize& aSize) { mPreviewSize = aSize; }
    QSize previewSize() const { return mPreviewSize; }

    // Append an export without copying the document. The live document is
    // frozen when the job starts rendering; a null document is refused. Returns
    // the item's index, or -1 with aError when it cannot be queued.
    int enqueue(core::Project* aProject, const ctrl::exporting::ExportSpec& aSpec,
                const QVector<media::AudioMixer::Track>& aTracks, const QString& aLabel,
                const QString& aDestinationLabel = QString(),
                QString* aError = nullptr);

    // Cancel the running worker, wait for it to exit, destroy its frozen clone
    // on the worker context, and stop the worker thread. Called by MainWindow
    // on accepted close; idempotent from ~ExportQueue.
    void shutdown();
    bool shuttingDown() const { return mShuttingDown; }

    // Called once for EVERY item that concludes, whichever entry point queued
    // it. The window's own jobs and its QUEUED jobs are both exports; before
    // this hook only the controller's current item reached the history, so jobs
    // added to the queue wrote files the Exports dock never recorded.
    using ResultHook = std::function<void(const Item&)>;
    void setResultHook(ResultHook aHook) { mResultHook = std::move(aHook); }

    // Test seam: replaces rendering the frozen clone with a deterministic
    // result, so queue lifecycle gates run without GL. The executor receives
    // the frozen in-memory project, never the live document. Production leaves
    // this empty and runs executeFrozenJob on the worker/inline path.
    using JobExecutor = std::function<ctrl::exporting::ExportResult(
        const core::Project& aFrozenProject, const ctrl::exporting::ExportSpec& aSpec,
        const QVector<media::AudioMixer::Track>& aTracks)>;
    void setJobExecutor(JobExecutor aExecutor) { mJobExecutor = std::move(aExecutor); }

    int count() const { return mItems.size(); }
    int runningIndex() const { return mRunningIndex; }
    bool running() const { return mRunning; }
    QString runningLabel() const { return mRunningLabel; }
    bool paused() const { return mPaused; }
    void setPaused(bool aPaused);
    double runningProgress() const { return mRunningProgress; }
    // Which path the last job took: true when it ran on an independent worker
    // thread/context, false for the inline fallback. The e2e gate asserts this
    // rather than trusting a log line.
    bool usedWorker() const { return mUsedWorker; }
    const Item* itemAt(int aIndex) const;
    const Item* itemById(const QString& aId) const;
    int indexOfId(const QString& aId) const;

public slots:
    void startNext();
    // Cancel the running job. Pending jobs are untouched; a running job's temp
    // output is removed by the engine and its result is Canceled.
    Q_INVOKABLE void cancelCurrent();
    // Remove a PENDING or FINISHED item. A running item cannot be removed -
    // cancel it first. The row's settings and document handle are released.
    Q_INVOKABLE void removeAt(int aIndex);
    // Re-enqueue a finished item in place. It freezes the source document again
    // when it next starts; a closed document becomes a clear failure.
    Q_INVOKABLE void retryAt(int aIndex);
    // Move a WAITING item one place earlier/later among the waiting items. The
    // running item is a fixed point: it is already rendering.
    Q_INVOKABLE void moveUp(int aIndex);
    Q_INVOKABLE void moveDown(int aIndex);
    // Move a waiting item to another waiting item's position in one step (the
    // drag path). A range that would cross the running row or a finished row is
    // refused: those are not reorderable, and the buttons never cross them.
    void moveTo(int aFrom, int aTo);
    // Drop every not-yet-finished, not-running item. Explicit maintenance verb;
    // closing the export window no longer calls this.
    void clearPending();
    // Drop the FINISHED items. Explicit clear action; the dialog no longer
    // calls this on open, so app-level queue rows survive opening and closing
    // the dialog.
    void clearFinished();

signals:
    void queueChanged();
    void pausedChanged();
    void currentChanged();
    void progressChanged(const ctrl::exporting::ExportProgress& aProgress);
    // The running item's latest encoded frame, already downscaled. Emitted for
    // `aIndex`; the dialog's controller ignores another item.
    void previewFrame(int aIndex, const QImage& aImage);
    // The item at `aIndex` reached a result. Emitted before the next item starts.
    void itemFinished(int aIndex);
    // An item was removed (pending/finished) at `aIndex`, before queueChanged.
    // Lets the dialog notice its pending item was removed from the app queue.
    void itemRemoved(int aIndex, const QString& aId);
    // Every item has finished and nothing is running.
    void idle();

private:
    struct WorkerRun;
    struct WorkerState;

    void scheduleNext();
    int nextPending() const;
    bool ensureWorker(QString* oError);
    void startWorker(const QString& aId);
    void runInline(const QString& aId);
    void releaseWorkerFrozen();
    void applyProgress(const QString& aId, const ctrl::exporting::ExportProgress& aProgress);
    void applyPreview(const QString& aId, const QImage& aImage);
    void handleWorkerFinished(const std::shared_ptr<WorkerRun>& aRun);
    void conclude(const QString& aId, const ctrl::exporting::ExportResult& aResult);
    void requeueInterrupted(const QString& aId);
    void resetRunningState();

    QVector<Item> mItems;
    int mRunningIndex = -1;
    bool mRunning = false;
    bool mPaused = false;
    bool mShuttingDown = false;
    bool mShutdownComplete = false;
    QString mRunningId;
    QString mRunningLabel;
    double mRunningProgress = -1.0;
    QOpenGLContext* mShareContext = nullptr;
    QSize mPreviewSize;
    bool mUsedWorker = false;
    bool mWorkerUnavailable = false;
    QString mWorkerError;
    ResultHook mResultHook;
    JobExecutor mJobExecutor;

    std::shared_ptr<WorkerRun> mWorker;
    // Inline fallback / injected-executor frozen state (kept on the calling
    // context; released when the queue goes idle or paused).
    std::shared_ptr<FrozenProject> mInlineFrozen;
    std::shared_ptr<WorkerState> mWorkerState;
    QThread* mWorkerThread = nullptr;
    QOffscreenSurface* mWorkerSurface = nullptr;
    std::shared_ptr<std::atomic<bool>> mCancelFlag;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTQUEUE_H
