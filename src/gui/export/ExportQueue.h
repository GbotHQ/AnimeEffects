#ifndef GUI_EXPORT_EXPORTQUEUE_H
#define GUI_EXPORT_EXPORTQUEUE_H

#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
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

// The exports waiting to run, and the one running.
//
// One job at a time: the renderer reads the live document and renders through
// GL resources shared with the viewport, so concurrent jobs are a correctness
// question, not a scheduling one. The queue is the bookkeeping that keeps "one
// at a time" true across every entry point.
//
// A job runs on a WORKER THREAD with its own offscreen QOpenGLContext sharing
// the viewport's context (`setShareContext`). The window that starts it is
// modal and holds the viewport's rendering write lock, so the document is not
// editable and the viewport does not paint while the worker reads it. Progress
// and the result cross back as queued signals - the GUI event loop is never
// pumped by the engine - and Cancel is a shared atomic the job polls between
// frames. With no share context (a headless caller, a platform without GL), or
// with AE_EXPORT_THREAD=0, the same job runs inline on the calling thread.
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
        core::Project* project = nullptr;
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

    // The viewport's context; a worker context shares its textures and buffers.
    // Null means the inline path (correct, but blocking).
    void setShareContext(QOpenGLContext* aContext) { mShareContext = aContext; }
    QOpenGLContext* shareContext() const { return mShareContext; }
    // The live progress frame's maximum box, in device pixels. Empty disables it.
    void setPreviewSize(const QSize& aSize) { mPreviewSize = aSize; }
    QSize previewSize() const { return mPreviewSize; }

    // Append an export. Returns its index. If the queue is idle the job starts on
    // the next pass of the event loop, after the caller has had a chance to show
    // its progress page.
    int enqueue(core::Project* aProject, const ctrl::exporting::ExportSpec& aSpec,
                const QVector<media::AudioMixer::Track>& aTracks, const QString& aLabel,
                const QString& aDestinationLabel = QString());

    // Called once for EVERY item that concludes, whichever entry point queued
    // it. The window's own jobs and its QUEUED jobs are both exports; before
    // this hook only the controller's current item reached the history, so jobs
    // added to the queue wrote files the Exports dock never recorded.
    using ResultHook = std::function<void(const Item&)>;
    void setResultHook(ResultHook aHook) { mResultHook = std::move(aHook); }

    int count() const { return mItems.size(); }
    int runningIndex() const { return mRunningIndex; }
    bool running() const { return mRunning; }
    QString runningLabel() const { return mRunningLabel; }
    bool paused() const { return mPaused; }
    void setPaused(bool aPaused);
    double runningProgress() const { return mRunningProgress; }
    // Which path the last job took: true when it ran on a worker with a shared
    // context, false for the inline fallback. The e2e gate asserts this rather
    // than trusting a log line.
    bool usedWorker() const { return mUsedWorker; }
    const Item* itemAt(int aIndex) const;

public slots:
    void startNext();
    // Cancel the running job. Pending jobs are untouched; a running job's temp
    // output is removed by the engine and its result is Canceled.
    Q_INVOKABLE void cancelCurrent();
    // Remove a PENDING item. A running item cannot be removed - cancel it first.
    Q_INVOKABLE void removeAt(int aIndex);
    // Re-enqueue a finished item (same project, spec and tracks) as a new job.
    Q_INVOKABLE void retryAt(int aIndex);
    // Move a WAITING item one place earlier/later among the waiting items. The
    // running item is a fixed point: it is already rendering.
    Q_INVOKABLE void moveUp(int aIndex);
    Q_INVOKABLE void moveDown(int aIndex);
    // Move a waiting item to another waiting item's position in one step (the
    // drag path). A range that would cross the running row or a finished row is
    // refused: those are not reorderable, and the buttons never cross them.
    void moveTo(int aFrom, int aTo);
    // Drop every not-yet-finished, not-running item. The export window calls
    // this when it closes: a pending item holds the live document, which becomes
    // editable the moment the window is gone.
    void clearPending();
    // Drop the FINISHED items. The window calls this when it OPENS so its queue
    // starts with this session's jobs; the record of what was written lives in
    // the Exports dock's history, not in a list that would grow forever.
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
    // Every item has finished and nothing is running.
    void idle();

private:
    void scheduleNext();
    int nextPending() const;
    void startWorker(int aIndex);
    void runInline(int aIndex);
    void conclude(int aIndex, const ctrl::exporting::ExportResult& aResult);

    QVector<Item> mItems;
    int mRunningIndex = -1;
    bool mRunning = false;
    bool mPaused = false;
    QString mRunningLabel;
    double mRunningProgress = -1.0;
    QOpenGLContext* mShareContext = nullptr;
    QSize mPreviewSize;
    bool mUsedWorker = false;
    ResultHook mResultHook;
    // The running job's thread and cancel flag. Shared with the worker so a
    // Cancel can be delivered while the job is inside a frame.
    QThread* mThread = nullptr;
    std::shared_ptr<std::atomic<bool>> mCancelFlag;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTQUEUE_H
