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
class QThread;

#include "ctrl/export/ExportTypes.h"
#include "media/AudioMixer.h"

namespace core {
class Project;
}

namespace gui {

// The application's exports waiting to run, and the one running.
//
// One job at a time. Every item owns an IMMUTABLE snapshot of the document
// captured when it was enqueued (a ProjectSaver file under the application's
// export-queue storage); the queue never keeps a core::Project pointer. The
// worker loads that snapshot with ProjectLoader and renders through its own
// offscreen QOpenGLContext, so editing or closing the live document cannot
// affect a queued or running export, and the viewport needs no write lock.
//
// The pending/running jobs persist to queue.json under the storage directory.
// On startup restorePersisted() brings them back paused; closing or restarting
// the application never silently starts a queued export on launch. A job that
// was running when the application quit is requeued as pending after its
// worker finishes cancelling; partial outputs are cleaned by OutputTransaction.
//
// Progress and preview frames cross back as queued signals - the GUI event loop
// is never pumped by the engine - and Cancel is a shared atomic the job polls
// between frames. With AE_EXPORT_THREAD=0, or when no independent worker
// context can be created, the same snapshot job runs inline on the calling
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
        // Stable identity across reorder/removal and persistence. The worker's
        // progress/preview callbacks match this rather than a row index.
        QString id;
        // The immutable snapshot file. Absolute path in memory; the manifest
        // stores it relative to the storage directory.
        QString snapshotPath;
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
    // context or textures. It loads its snapshot through an independent
    // offscreen context. Preview code may still call this setter.
    void setShareContext(QOpenGLContext* aContext) { mShareContext = aContext; }
    QOpenGLContext* shareContext() const { return mShareContext; }
    // The live progress frame's maximum box, in device pixels. Empty disables it.
    void setPreviewSize(const QSize& aSize) { mPreviewSize = aSize; }
    QSize previewSize() const { return mPreviewSize; }

    // The durable queue store. Defaults to
    // <AppDataLocation>/export-queue; tests point this at a QTemporaryDir.
    // Call before restoring/enqueueing; changing it does not migrate live items.
    void setStorageDirectory(const QString& aDirectory);
    QString storageDirectory() const { return mStorageDirectory; }
    QString manifestPath() const;
    QString snapshotsDirectory() const;

    // Snapshot the live document, append an export, and persist the manifest.
    // Returns its index, or -1 (with aError when non-null) when the snapshot
    // cannot be written. A failed enqueue leaves no queue item and never
    // retains the project pointer.
    int enqueue(core::Project* aProject, const ctrl::exporting::ExportSpec& aSpec,
                const QVector<media::AudioMixer::Track>& aTracks, const QString& aLabel,
                const QString& aDestinationLabel = QString(),
                QString* aError = nullptr);

    // Read the manifest written by the previous session. Pending jobs come back
    // paused; an interrupted running job is pending again. A corrupt or missing
    // snapshot becomes a failed, removable row with a clear error, never a
    // crash. Returns the number of rows restored. Call only on a fresh queue.
    int restorePersisted();
    // Write the current unfinished items. Also called automatically on every
    // queue mutation; public for tests/diagnostics.
    void persist();
    // Cancel the running worker, wait for it to exit, requeue a running job
    // that did not commit as pending, persist, and remove finished snapshot
    // files. Called by MainWindow on accepted close; idempotent from ~ExportQueue.
    void shutdown();
    bool shuttingDown() const { return mShuttingDown; }
    QString lastPersistError() const { return mLastPersistError; }

    // Called once for EVERY item that concludes, whichever entry point queued
    // it. The window's own jobs and its QUEUED jobs are both exports; before
    // this hook only the controller's current item reached the history, so jobs
    // added to the queue wrote files the Exports dock never recorded.
    using ResultHook = std::function<void(const Item&)>;
    void setResultHook(ResultHook aHook) { mResultHook = std::move(aHook); }

    // Test seam: replaces loading/rendering the snapshot with a deterministic
    // result, so queue lifecycle/persistence gates run without GL. Production
    // leaves this empty and runs executeSnapshotJob on the worker/inline path.
    using JobExecutor = std::function<ctrl::exporting::ExportResult(
        const QString& aSnapshotPath, const ctrl::exporting::ExportSpec& aSpec,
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
    // cancel it first. Removes its snapshot file and persists the manifest.
    Q_INVOKABLE void removeAt(int aIndex);
    // Re-enqueue a finished item (the same snapshot, spec and tracks) in place.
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
    // Drop the FINISHED items and their snapshots. Explicit clear action; the
    // dialog no longer calls this on open, so app-level queue rows survive
    // opening and closing the dialog.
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

    void scheduleNext();
    int nextPending() const;
    void startWorker(const QString& aId);
    void runInline(const QString& aId);
    void applyProgress(const QString& aId, const ctrl::exporting::ExportProgress& aProgress);
    void applyPreview(const QString& aId, const QImage& aImage);
    void handleWorkerFinished(const std::shared_ptr<WorkerRun>& aRun);
    void conclude(const QString& aId, const ctrl::exporting::ExportResult& aResult);
    void requeueInterrupted(const QString& aId);
    void resetRunningState();
    bool isManagedSnapshot(const QString& aPath) const;
    void removeSnapshotFile(const QString& aPath);
    void pruneOrphanSnapshots(const QStringList& aReferencedPaths);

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
    ResultHook mResultHook;
    JobExecutor mJobExecutor;
    QString mStorageDirectory;
    QString mLastPersistError;

    std::shared_ptr<WorkerRun> mWorker;
    std::shared_ptr<std::atomic<bool>> mCancelFlag;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTQUEUE_H
