#include "gui/export/ExportQueue.h"

#include <QCoreApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_4_0_Core>
#include <QThread>

#include "ctrl/export/ExportJob.h"
#include "gl/Global.h"

namespace gui {

namespace {

ctrl::exporting::ExportResult missingResult() {
    ctrl::exporting::ExportResult result;
    result.status = ctrl::exporting::ExportStatus::Failed;
    result.error = ctrl::exporting::ExportError{
        ctrl::exporting::ExportError::Internal,
        QCoreApplication::translate("gui::ExportQueue",
                                    "The export stopped without a result."),
        QString()};
    return result;
}

} // namespace

ExportQueue::ExportQueue(QObject* aParent) : QObject(aParent) {
    qRegisterMetaType<ctrl::exporting::ExportProgress>("ctrl::exporting::ExportProgress");
    qRegisterMetaType<ctrl::exporting::ExportResult>("ctrl::exporting::ExportResult");
}

ExportQueue::~ExportQueue() {
    // A running job owns GL resources in the share group and reads the document;
    // the application cannot close under it. Cancel and wait, so the worker has
    // returned before the project (and the queue) go away.
    if (mCancelFlag) mCancelFlag->store(true, std::memory_order_relaxed);
    if (mThread) {
        mThread->wait();
        delete mThread;
        mThread = nullptr;
    }
}

const ExportQueue::Item* ExportQueue::itemAt(int aIndex) const {
    if (aIndex < 0 || aIndex >= mItems.size()) return nullptr;
    return &mItems.at(aIndex);
}

int ExportQueue::enqueue(core::Project* aProject, const ctrl::exporting::ExportSpec& aSpec,
                         const QVector<media::AudioMixer::Track>& aTracks,
                         const QString& aLabel, const QString& aDestinationLabel) {
    Item item;
    item.project = aProject;
    item.spec = aSpec;
    item.tracks = aTracks;
    item.label = aLabel;
    item.destinationLabel = aDestinationLabel;
    mItems.append(item);
    emit queueChanged();
    scheduleNext();
    return mItems.size() - 1;
}

void ExportQueue::scheduleNext() {
    if (mPaused) return;
    if (mRunning || nextPending() < 0) {
        if (!mRunning) emit idle();
        return;
    }
    // Queued so the caller returns to its event loop first: the progress page is
    // shown before the job starts, whichever path (worker or inline) runs it.
    QMetaObject::invokeMethod(this, &ExportQueue::startNext, Qt::QueuedConnection);
}

int ExportQueue::nextPending() const {
    for (int i = 0; i < mItems.size(); ++i) {
        if (!mItems.at(i).finished) return i;
    }
    return -1;
}

void ExportQueue::setPaused(bool aPaused) {
    if (mPaused == aPaused) return;
    mPaused = aPaused;
    emit pausedChanged();
    if (!mPaused) scheduleNext();
}

void ExportQueue::startNext() {
    if (mPaused) return;
    if (mRunning) return;
    const int index = nextPending();
    if (index < 0) {
        emit idle();
        return;
    }

    mRunning = true;
    mRunningIndex = index;
    mRunningLabel = mItems.at(index).label;
    mRunningProgress = -1.0;
    mCancelFlag = std::make_shared<std::atomic<bool>>(false);
    emit currentChanged();

    // AE_EXPORT_THREAD=0 is the control path for a platform whose offscreen
    // sharing misbehaves: the same job, on the calling thread, blocking.
    const bool inlineForced =
        qEnvironmentVariable("AE_EXPORT_THREAD") == QLatin1String("0");
    mUsedWorker = mShareContext && !inlineForced;
    if (mUsedWorker) {
        qInfo("export: running on a worker thread with a shared GL context");
        startWorker(index);
    } else {
        // Say which path ran: a bug report that says "the window froze" needs to
        // know whether the worker was even available (AE_EXPORT_THREAD=0 forces
        // this path; so does a missing viewport context).
        qInfo("export: running inline (no shared GL context or AE_EXPORT_THREAD=0)");
        runInline(index);
    }
}

void ExportQueue::startWorker(int aIndex) {
    const Item item = mItems.at(aIndex); // a copy: the vector may grow meanwhile
    const auto outcome = std::make_shared<ctrl::exporting::ExportResult>();
    const auto haveResult = std::make_shared<std::atomic<bool>>(false);
    const auto contextFailed = std::make_shared<std::atomic<bool>>(false);
    const auto cancelFlag = mCancelFlag;
    QOpenGLContext* share = mShareContext;

    // WGL creates a context against a window/DC, and Qt's Windows offscreen surface
    // is backed by a hidden QWindow; both must be created while the GUI thread is
    // the current thread. The context is then moved to the worker (the Qt3D
    // pattern), where it makes the surface current. Creating either in the worker
    // logs "Attempting to create QWindow-based QOffscreenSurface outside the gui
    // thread" and yields a context that draws nothing.
    QOffscreenSurface* surface = new QOffscreenSurface(nullptr, this);
    surface->setFormat(share->format());
    surface->create();
    QOpenGLContext* context = new QOpenGLContext;
    context->setFormat(share->format());
    context->setShareContext(share);
    const bool ready = surface->isValid() && context->create();
    if (!ready) {
        delete context;
        delete surface;
        mUsedWorker = false;
        qInfo("export: running inline (could not create the shared offscreen context)");
        runInline(aIndex);
        return;
    }

    QThread* thread = QThread::create(
        [aIndex, item, outcome, haveResult, contextFailed, cancelFlag, surface, context, this]() {
            if (!context->makeCurrent(surface)) {
                contextFailed->store(true);
                delete context;
                return;
            }
            QOpenGLFunctions_4_0_Core functions;
            if (!functions.initializeOpenGLFunctions()) {
                context->doneCurrent();
                contextFailed->store(true);
                delete context;
                return;
            }

            // The worker registers ITS context; Global's state is thread-local,
            // so the viewport's registration on the GUI thread is untouched.
            gl::Global::setFunctions(functions);
            gl::Global::setContext(*context, *surface);
            {
                ctrl::exporting::ExportJob job(item.project, item.spec);
                job.setCancelFlag(cancelFlag);
                job.setAudioTracks(item.tracks);
                job.setPreviewSize(mPreviewSize);
                // No context object: a functor connection runs in the emitting
                // thread, which is this worker. That is where the result lives.
                QObject::connect(
                    &job, &ctrl::exporting::ExportJob::finished,
                    [outcome, haveResult](const ctrl::exporting::ExportResult& aResult) {
                        *outcome = aResult;
                        haveResult->store(true);
                    });
                // `this` lives on the GUI thread, so AutoConnection queues this
                // into the window's event loop; the engine never pumps it.
                QObject::connect(
                    &job, &ctrl::exporting::ExportJob::progressChanged, this,
                    [this, aIndex](const ctrl::exporting::ExportProgress& aProgress) {
                        if (mRunningIndex != aIndex) return;
                        mRunningProgress =
                            aProgress.framesTotal > 0
                                ? double(aProgress.framesDone) / aProgress.framesTotal
                                : -1.0;
                        emit progressChanged(aProgress);
                    });
                QObject::connect(
                    &job, &ctrl::exporting::ExportJob::previewFrame, this,
                    [this, aIndex](const QImage& aImage) {
                        if (mRunningIndex != aIndex) return;
                        emit previewFrame(aIndex, aImage);
                    });
                job.start();
            }
            gl::Global::clearContext();
            gl::Global::clearFunctions();
            context->doneCurrent();
            delete context;
        });
    thread->setObjectName(QStringLiteral("ae-export"));
    mThread = thread;
    context->moveToThread(thread);

    connect(thread, &QThread::finished, this,
            [this, thread, aIndex, outcome, haveResult, contextFailed, surface]() {
                if (mThread == thread) mThread = nullptr;
                delete surface;
                thread->deleteLater();
                // A platform that cannot create a shared offscreen context still
                // gets a working export, at the old blocking cost. The path
                // instrument reports the path that actually ran.
                if (contextFailed->load()) {
                    mUsedWorker = false;
                    runInline(aIndex);
                    return;
                }
                conclude(aIndex,
                         haveResult->load() ? *outcome : missingResult());
            });
    thread->start();
}

void ExportQueue::runInline(int aIndex) {
    const Item item = mItems.at(aIndex);
    ctrl::exporting::ExportJob job(item.project, item.spec);
    job.setCancelFlag(mCancelFlag);
    job.setAudioTracks(item.tracks);
    job.setPreviewSize(mPreviewSize);

    ctrl::exporting::ExportResult result;
    bool haveResult = false;
    QObject::connect(
        &job, &ctrl::exporting::ExportJob::finished, this,
        [&result, &haveResult](const ctrl::exporting::ExportResult& aResult) {
            result = aResult;
            haveResult = true;
        },
        Qt::DirectConnection);
    QObject::connect(&job, &ctrl::exporting::ExportJob::progressChanged, this,
                     [this, aIndex](const ctrl::exporting::ExportProgress& aProgress) {
                         if (mRunningIndex != aIndex) return;
                         mRunningProgress =
                             aProgress.framesTotal > 0
                                 ? double(aProgress.framesDone) / aProgress.framesTotal
                                 : -1.0;
                         emit progressChanged(aProgress);
                     });
    QObject::connect(&job, &ctrl::exporting::ExportJob::previewFrame, this,
                     [this, aIndex](const QImage& aImage) {
                         emit previewFrame(aIndex, aImage);
                     });
    job.start();
    conclude(aIndex, haveResult ? result : missingResult());
}

void ExportQueue::conclude(int aIndex,
                           const ctrl::exporting::ExportResult& aResult) {
    if (aIndex < 0 || aIndex >= mItems.size()) {
        mRunning = false;
        mRunningIndex = -1;
        mRunningLabel.clear();
        mRunningProgress = -1.0;
        mCancelFlag.reset();
        emit currentChanged();
        scheduleNext();
        return;
    }

    Item& item = mItems[aIndex];
    item.result = aResult;
    item.finished = true;
    if (mResultHook) mResultHook(item);

    mRunning = false;
    mRunningIndex = -1;
    mRunningLabel.clear();
    mRunningProgress = -1.0;
    mCancelFlag.reset();
    emit itemFinished(aIndex);
    emit currentChanged();
    emit queueChanged();
    scheduleNext();
}

void ExportQueue::cancelCurrent() {
    // The job polls this between frames. Written from the GUI thread, read by
    // the worker; no lock and no call into a live worker object.
    if (mCancelFlag) mCancelFlag->store(true, std::memory_order_relaxed);
}

void ExportQueue::removeAt(int aIndex) {
    if (aIndex < 0 || aIndex >= mItems.size()) return;
    if (aIndex == mRunningIndex) return;
    mItems.removeAt(aIndex);
    if (aIndex < mRunningIndex) --mRunningIndex;
    emit queueChanged();
}

void ExportQueue::retryAt(int aIndex) {
    if (aIndex < 0 || aIndex >= mItems.size()) return;
    if (aIndex == mRunningIndex) return;
    Item& item = mItems[aIndex];
    // IN PLACE: one row per job. Appending a copy left the failed row on screen
    // beside its retry, so the queue showed the same file twice and the old
    // failure could never be cleared. The retried job keeps its position in the
    // queue, which is the order the user asked to run it in.
    item.finished = false;
    item.result = ctrl::exporting::ExportResult();
    emit queueChanged();
    scheduleNext();
}

void ExportQueue::moveUp(int aIndex) {
    if (aIndex <= 0 || aIndex >= mItems.size() || aIndex == mRunningIndex) return;
    if (mItems.at(aIndex).finished) return;
    // The previous WAITING item, skipping the running one (and finished rows,
    // which are history and do not move).
    int target = -1;
    for (int i = aIndex - 1; i >= 0; --i) {
        if (i == mRunningIndex || mItems.at(i).finished) continue;
        target = i;
        break;
    }
    if (target < 0) return;
    mItems.swapItemsAt(target, aIndex);
    if (mRunningIndex == target) mRunningIndex = aIndex;
    else if (mRunningIndex == aIndex) mRunningIndex = target;
    emit queueChanged();
}

void ExportQueue::moveDown(int aIndex) {
    if (aIndex < 0 || aIndex + 1 >= mItems.size() || aIndex == mRunningIndex) return;
    if (mItems.at(aIndex).finished) return;
    int target = -1;
    for (int i = aIndex + 1; i < mItems.size(); ++i) {
        if (i == mRunningIndex || mItems.at(i).finished) continue;
        target = i;
        break;
    }
    if (target < 0) return;
    mItems.swapItemsAt(target, aIndex);
    if (mRunningIndex == target) mRunningIndex = aIndex;
    else if (mRunningIndex == aIndex) mRunningIndex = target;
    emit queueChanged();
}

void ExportQueue::moveTo(int aFrom, int aTo) {
    if (aFrom == aTo) return;
    if (aFrom < 0 || aTo < 0 || aFrom >= mItems.size() || aTo >= mItems.size()) return;
    if (aFrom == mRunningIndex || aTo == mRunningIndex) return;
    if (mItems.at(aFrom).finished || mItems.at(aTo).finished) return;
    // The whole span must be waiting rows: a drag must not leap over the running
    // row or the history (the buttons never do), and the target could be a
    // non-waiting row even though the grip is only drawn on waiting ones.
    const int lo = std::min(aFrom, aTo);
    const int hi = std::max(aFrom, aTo);
    for (int i = lo; i <= hi; ++i) {
        if (i == aFrom) continue;
        if (i == mRunningIndex || mItems.at(i).finished) return;
    }
    Item moved = mItems.takeAt(aFrom);
    int running = mRunningIndex;
    if (running > aFrom) --running;
    // After the removal, inserting at the original target index puts the moved
    // row where the target was (before it when moving up, after it when moving
    // down), which is the swap the buttons perform one step at a time.
    const int insert = aTo;
    if (insert <= running) ++running;
    mItems.insert(insert, moved);
    mRunningIndex = running;
    emit queueChanged();
    emit currentChanged();
}

void ExportQueue::clearFinished() {
    bool removed = false;
    for (int i = mItems.size() - 1; i >= 0; --i) {
        if (i == mRunningIndex) continue;
        if (!mItems.at(i).finished) continue;
        mItems.removeAt(i);
        removed = true;
    }
    if (removed) emit queueChanged();
}

void ExportQueue::clearPending() {
    bool removed = false;
    for (int i = mItems.size() - 1; i >= 0; --i) {
        if (i == mRunningIndex) continue;
        if (mItems.at(i).finished) continue;
        mItems.removeAt(i);
        removed = true;
    }
    if (removed) emit queueChanged();
}

} // namespace gui
