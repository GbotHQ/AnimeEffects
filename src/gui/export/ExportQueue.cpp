#include "gui/export/ExportQueue.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_4_0_Core>
#include <QThread>
#include <QUuid>

#include <condition_variable>
#include <mutex>

#include "core/Animator.h"
#include "core/Project.h"
#include "ctrl/export/ExportJob.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "gui/export/ExportWorkerGl.h"
#include "util/IProgressReporter.h"

namespace gui {

namespace {

QString trQueue(const char* aText) {
    return QCoreApplication::translate("gui::ExportQueue", aText);
}

class FrozenAnimator : public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

ctrl::exporting::ExportResult missingResult() {
    ctrl::exporting::ExportResult result;
    result.status = ctrl::exporting::ExportStatus::Failed;
    result.error = ctrl::exporting::ExportError{
        ctrl::exporting::ExportError::Internal,
        trQueue("The export stopped without a result."),
        QString()};
    return result;
}

ctrl::exporting::ExportResult canceledResult() {
    ctrl::exporting::ExportResult result;
    result.status = ctrl::exporting::ExportStatus::Canceled;
    result.error = ctrl::exporting::ExportError{
        ctrl::exporting::ExportError::Canceled,
        trQueue("Export canceled."),
        trQueue("Canceled before the export finished.")};
    result.log = trQueue("Canceled.");
    return result;
}

ctrl::exporting::ExportResult failedQueueResult(const QString& aMessage,
                                                const QString& aDetail,
                                                const QString& aLogPath) {
    ctrl::exporting::ExportResult result;
    result.status = ctrl::exporting::ExportStatus::Failed;
    result.error = ctrl::exporting::ExportError{
        ctrl::exporting::ExportError::Internal, aMessage, aDetail};
    result.logPath = aLogPath;
    return result;
}

// Runs an export against a frozen document on the CURRENT GL context. DeviceInfo
// must already be installed for this thread.
ctrl::exporting::ExportResult executeFrozenJob(
    core::Project& aProject, const ctrl::exporting::ExportSpec& aSpec,
    const QVector<media::AudioMixer::Track>& aTracks,
    const std::shared_ptr<std::atomic<bool>>& aCancel, const QSize& aPreviewSize,
    const std::function<void(const ctrl::exporting::ExportProgress&)>& aOnProgress,
    const std::function<void(const QImage&)>& aOnPreview) {
    using namespace ctrl::exporting;
    if (aCancel && aCancel->load(std::memory_order_relaxed)) return canceledResult();

    ExportJob job(&aProject, aSpec);
    job.setCancelFlag(aCancel);
    job.setAudioTracks(aTracks);
    job.setPreviewSize(aPreviewSize);

    ExportResult outcome;
    bool haveResult = false;
    QObject::connect(&job, &ExportJob::finished,
                     [&outcome, &haveResult](const ExportResult& aResult) {
                         outcome = aResult;
                         haveResult = true;
                     });
    if (aOnProgress) {
        QObject::connect(&job, &ExportJob::progressChanged,
                         [&aOnProgress](const ExportProgress& aProgress) {
                             aOnProgress(aProgress);
                         });
    }
    if (aOnPreview) {
        QObject::connect(&job, &ExportJob::previewFrame,
                         [&aOnPreview](const QImage& aImage) { aOnPreview(aImage); });
    }
    job.start();
    return haveResult ? outcome : missingResult();
}

} // namespace

// Owns a frozen in-memory document on the context that cloned it. Construction
// order matters: project stores a reference to animator, so project must die
// first.
struct FrozenProject {
    FrozenAnimator animator;
    std::unique_ptr<core::Project> project;
    QUuid sourceId;
    quint64 sourceRevision = 0;
};

struct ExportQueue::WorkerRun {
    QString itemId;
    core::Project* liveProject = nullptr;
    ctrl::exporting::ExportSpec spec;
    QVector<media::AudioMixer::Track> tracks;
    QSize previewSize;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::mutex mutex;
    std::condition_variable cv;
    bool cloneDone = false;
    bool cloneFailed = false;
    QString cloneError;
    ctrl::exporting::ExportResult outcome;
    bool haveResult = false;
    std::atomic<bool> handled{false};
};

struct ExportQueue::WorkerState {
    std::mutex mutex;
    std::condition_variable cv;
    std::shared_ptr<WorkerRun> pending;
    bool stop = false;
    bool releaseFrozen = false;
    std::atomic<bool> contextFailed{false};
};

ExportQueue::ExportQueue(QObject* aParent) : QObject(aParent) {
    qRegisterMetaType<ctrl::exporting::ExportProgress>("ctrl::exporting::ExportProgress");
    qRegisterMetaType<ctrl::exporting::ExportResult>("ctrl::exporting::ExportResult");
}

ExportQueue::~ExportQueue() {
    if (!mShutdownComplete) shutdown();
}

const ExportQueue::Item* ExportQueue::itemAt(int aIndex) const {
    if (aIndex < 0 || aIndex >= mItems.size()) return nullptr;
    return &mItems.at(aIndex);
}

int ExportQueue::indexOfId(const QString& aId) const {
    if (aId.isEmpty()) return -1;
    for (int i = 0; i < mItems.size(); ++i) {
        if (mItems.at(i).id == aId) return i;
    }
    return -1;
}

const ExportQueue::Item* ExportQueue::itemById(const QString& aId) const {
    const int index = indexOfId(aId);
    return index >= 0 ? &mItems.at(index) : nullptr;
}

int ExportQueue::enqueue(core::Project* aProject, const ctrl::exporting::ExportSpec& aSpec,
                         const QVector<media::AudioMixer::Track>& aTracks,
                         const QString& aLabel, const QString& aDestinationLabel,
                         QString* aError) {
    if (aError) aError->clear();
    if (!aProject) {
        if (aError) *aError = trQueue("The export could not be queued: there is no open document.");
        return -1;
    }
    Item item;
    item.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    item.sourceProject = aProject->pointee();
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
    if (mShuttingDown || mPaused) return;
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
    if (mPaused) {
        if (!mRunning) {
            releaseWorkerFrozen();
            mInlineFrozen.reset();
        }
    } else {
        scheduleNext();
    }
}

void ExportQueue::startNext() {
    if (mShuttingDown || mPaused || mRunning) return;
    const int index = nextPending();
    if (index < 0) {
        emit idle();
        return;
    }

    const Item item = mItems.at(index);
    mRunning = true;
    mRunningIndex = index;
    mRunningId = item.id;
    mRunningLabel = item.label;
    mRunningProgress = -1.0;
    mUsedWorker = false;
    mCancelFlag = std::make_shared<std::atomic<bool>>(false);
    emit currentChanged();

    // AE_EXPORT_THREAD=0 is the control path for a platform whose offscreen
    // workers misbehave: the same frozen-state job, on the calling thread, blocking.
    if (mJobExecutor) {
        runInline(item.id);
        return;
    }
    const bool inlineForced =
        qEnvironmentVariable("AE_EXPORT_THREAD") == QLatin1String("0");
    if (!inlineForced && !mWorkerUnavailable) {
        startWorker(item.id);
    } else {
        if (inlineForced) qInfo("export: running inline (AE_EXPORT_THREAD=0)");
        runInline(item.id);
    }
}

bool ExportQueue::ensureWorker(QString* oError) {
    if (mWorkerThread) return true;
    if (mWorkerUnavailable) {
        if (oError) *oError = mWorkerError;
        return false;
    }

    QOffscreenSurface* surface = nullptr;
    QOpenGLContext* context = nullptr;
    QString glError;
    if (!worker_gl::createIndependent(&surface, &context, &glError)) {
        mWorkerUnavailable = true;
        mWorkerError = glError;
        if (oError) *oError = glError;
        return false;
    }

    auto state = std::make_shared<WorkerState>();
    QThread* thread = QThread::create([this, state, context, surface]() {
        QOpenGLFunctions_4_0_Core functions;
        QString makeError;
        if (!worker_gl::makeCurrent(context, surface, &functions, &makeError)) {
            std::shared_ptr<WorkerRun> pending;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                state->contextFailed.store(true);
                pending = state->pending;
                state->pending.reset();
            }
            if (pending) {
                {
                    std::lock_guard<std::mutex> lock(pending->mutex);
                    pending->cloneFailed = true;
                    pending->cloneError = makeError;
                    pending->cloneDone = true;
                }
                pending->cv.notify_all();
            }
            delete context;
            return;
        }

        gl::Global::setFunctions(functions);
        gl::Global::setContext(*context, *surface);
        gl::DeviceInfo deviceInfo;
        deviceInfo.load();
        gl::DeviceInfo::setInstance(&deviceInfo);

        FrozenProject frozen;
        for (;;) {
            std::shared_ptr<WorkerRun> run;
            bool release = false;
            {
                std::unique_lock<std::mutex> lock(state->mutex);
                state->cv.wait(lock, [&]() {
                    return state->stop || state->pending || state->releaseFrozen;
                });
                if (state->stop && !state->pending) break;
                if (state->releaseFrozen && !state->pending) {
                    state->releaseFrozen = false;
                    release = true;
                } else if (state->pending) {
                    run = state->pending;
                    state->pending.reset();
                    state->releaseFrozen = false;
                }
            }
            if (release) {
                frozen.project.reset();
                continue;
            }
            if (!run) {
                if (state->stop) break;
                continue;
            }

            // Clone the live document on THIS context while the GUI thread is
            // waiting in startWorker: no concurrent document edit is possible.
            core::Project* live = run->liveProject;
            QString cloneError;
            bool cloned = false;
            if (live && frozen.project && frozen.sourceId == live->id()
                && frozen.sourceRevision == live->stateRevision()) {
                cloned = true;
            } else if (live) {
                std::unique_ptr<core::Project> copy = live->clone(frozen.animator);
                if (copy) {
                    frozen.project.reset();
                    frozen.project = std::move(copy);
                    frozen.sourceId = live->id();
                    frozen.sourceRevision = live->stateRevision();
                    cloned = true;
                } else {
                    cloneError = trQueue("The document could not be copied for export.");
                }
            } else {
                cloneError = trQueue("The document is no longer open.");
            }
            {
                std::lock_guard<std::mutex> lock(run->mutex);
                run->cloneFailed = !cloned;
                run->cloneError = cloneError;
                run->cloneDone = true;
            }
            run->cv.notify_all();
            if (!cloned) continue;

            const QString id = run->itemId;
            const auto onProgress = [this, id](const ctrl::exporting::ExportProgress& aProgress) {
                QMetaObject::invokeMethod(
                    this, [this, id, aProgress]() { applyProgress(id, aProgress); },
                    Qt::QueuedConnection);
            };
            const auto onPreview = [this, id](const QImage& aImage) {
                QMetaObject::invokeMethod(
                    this, [this, id, aImage]() { applyPreview(id, aImage); },
                    Qt::QueuedConnection);
            };
            ctrl::exporting::ExportResult outcome = executeFrozenJob(
                *frozen.project, run->spec, run->tracks, run->cancel, run->previewSize,
                onProgress, onPreview);
            {
                std::lock_guard<std::mutex> lock(run->mutex);
                run->outcome = outcome;
                run->haveResult = true;
            }
            QMetaObject::invokeMethod(
                this, [this, run]() { handleWorkerFinished(run); }, Qt::QueuedConnection);
        }

        // Destroy every GL-owned piece while this context is still current.
        frozen.project.reset();
        gl::DeviceInfo::setInstance(nullptr);
        gl::Global::clearContext();
        gl::Global::clearFunctions();
        context->doneCurrent();
        delete context;
    });
    thread->setObjectName(QStringLiteral("ae-export"));
    context->moveToThread(thread);
    mWorkerState = state;
    mWorkerThread = thread;
    mWorkerSurface = surface;
    return true;
}

void ExportQueue::startWorker(const QString& aId) {
    const int index = indexOfId(aId);
    if (index < 0) {
        resetRunningState();
        return;
    }
    const Item item = mItems.at(index); // copy: the vector may change meanwhile
    core::Project* live = item.sourceProject.get();
    if (!live) {
        conclude(aId, failedQueueResult(
                          trQueue("The export could not start: its document is no longer open."),
                          QString(), item.spec.logPath));
        return;
    }

    QString glError;
    if (!ensureWorker(&glError)) {
        mUsedWorker = false;
        qInfo("export: running inline (could not create an independent offscreen context: %s)",
              qPrintable(glError));
        runInline(aId);
        return;
    }

    auto run = std::make_shared<WorkerRun>();
    run->itemId = aId;
    run->liveProject = live;
    run->spec = item.spec;
    run->tracks = item.tracks;
    run->previewSize = mPreviewSize;
    run->cancel = mCancelFlag;
    mUsedWorker = true;
    mWorker = run;
    qInfo("export: running on a worker thread with an independent GL context");

    {
        std::lock_guard<std::mutex> lock(mWorkerState->mutex);
        if (!mWorkerState->contextFailed.load() && !mWorkerState->stop) {
            mWorkerState->pending = run;
        } else {
            mUsedWorker = false;
            mWorker.reset();
            if (mWorkerState->contextFailed.load()) {
                mWorkerUnavailable = true;
                mWorkerError = trQueue("The export could not make its worker OpenGL context current.");
            }
        }
    }
    if (!mUsedWorker) {
        runInline(aId);
        return;
    }
    if (!mWorkerThread->isRunning()) {
        mWorkerThread->start();
    }
    mWorkerState->cv.notify_all();

    // Wait for the clone, not for the render: once the frozen copy exists the
    // live document is safe to edit and the GUI event loop is free again.
    {
        std::unique_lock<std::mutex> lock(run->mutex);
        run->cv.wait(lock, [&]() { return run->cloneDone; });
    }

    if (mWorkerState->contextFailed.load()) {
        mUsedWorker = false;
        mWorker.reset();
        mWorkerUnavailable = true;
        mWorkerError = trQueue("The export could not make its worker OpenGL context current.");
        if (mWorkerThread) {
            mWorkerThread->wait();
            delete mWorkerThread;
            mWorkerThread = nullptr;
        }
        if (mWorkerSurface) {
            delete mWorkerSurface;
            mWorkerSurface = nullptr;
        }
        mWorkerState.reset();
        qInfo("export: running inline (the independent worker context could not be made current)");
        runInline(aId);
        return;
    }
    if (run->cloneFailed) {
        mWorker.reset();
        conclude(aId, failedQueueResult(trQueue("The export could not copy its document."),
                                        run->cloneError, item.spec.logPath));
        return;
    }
}

void ExportQueue::applyProgress(const QString& aId,
                                const ctrl::exporting::ExportProgress& aProgress) {
    if (!mRunning || mRunningId != aId) return;
    const int index = indexOfId(aId);
    if (index < 0) return;
    mRunningIndex = index;
    mRunningProgress = aProgress.framesTotal > 0
                           ? double(aProgress.framesDone) / aProgress.framesTotal
                           : -1.0;
    emit progressChanged(aProgress);
}

void ExportQueue::applyPreview(const QString& aId, const QImage& aImage) {
    if (!mRunning || mRunningId != aId) return;
    const int index = indexOfId(aId);
    if (index < 0) return;
    mRunningIndex = index;
    emit previewFrame(index, aImage);
}

void ExportQueue::handleWorkerFinished(const std::shared_ptr<WorkerRun>& aRun) {
    if (!aRun || aRun->handled.exchange(true)) return;
    if (mWorker == aRun) mWorker.reset();

    if (!mRunning || mRunningId != aRun->itemId) return;

    ctrl::exporting::ExportResult outcome;
    bool haveResult = false;
    {
        std::lock_guard<std::mutex> lock(aRun->mutex);
        outcome = aRun->outcome;
        haveResult = aRun->haveResult;
    }

    if (mShuttingDown) {
        if (haveResult && outcome.status == ctrl::exporting::ExportStatus::Ok) {
            conclude(aRun->itemId, outcome);
        } else {
            requeueInterrupted(aRun->itemId);
        }
        return;
    }
    conclude(aRun->itemId, haveResult ? outcome : missingResult());
}

void ExportQueue::runInline(const QString& aId) {
    if (!mRunning || mRunningId != aId) return;
    const int index = indexOfId(aId);
    if (index < 0) {
        resetRunningState();
        return;
    }
    const Item item = mItems.at(index); // copy: conclude mutates the vector
    const auto cancel = mCancelFlag;
    core::Project* live = item.sourceProject.get();
    if (!live) {
        conclude(aId, failedQueueResult(
                          trQueue("The export could not start: its document is no longer open."),
                          QString(), item.spec.logPath));
        return;
    }

    if (mJobExecutor) {
        const auto freeze = [&]() -> bool {
            if (mInlineFrozen && mInlineFrozen->project
                && mInlineFrozen->sourceId == live->id()
                && mInlineFrozen->sourceRevision == live->stateRevision()) {
                return true;
            }
            if (!mInlineFrozen) mInlineFrozen = std::make_shared<FrozenProject>();
            std::unique_ptr<core::Project> copy = live->clone(mInlineFrozen->animator);
            if (!copy) return false;
            mInlineFrozen->project.reset();
            mInlineFrozen->project = std::move(copy);
            mInlineFrozen->sourceId = live->id();
            mInlineFrozen->sourceRevision = live->stateRevision();
            return true;
        };
        if (!freeze()) {
            conclude(aId, failedQueueResult(trQueue("The export could not copy its document."),
                                            QString(), item.spec.logPath));
            return;
        }
        const ctrl::exporting::ExportResult injected =
            mJobExecutor(*mInlineFrozen->project, item.spec, item.tracks);
        conclude(aId, cancel && cancel->load(std::memory_order_relaxed)
                           && injected.status != ctrl::exporting::ExportStatus::Ok
                       ? canceledResult()
                       : injected);
        return;
    }

    bool ownGl = false;
    QOpenGLFunctions_4_0_Core functions;
    QOffscreenSurface* surface = nullptr;
    QOpenGLContext* context = nullptr;
    if (!gl::Global::hasFunctions()) {
        QString glError;
        if (!worker_gl::createIndependent(&surface, &context, &glError)) {
            conclude(aId, failedQueueResult(
                              trQueue("The export could not create an OpenGL context."),
                              glError, item.spec.logPath));
            return;
        }
        if (!worker_gl::makeCurrent(context, surface, &functions, &glError)) {
            delete context;
            delete surface;
            conclude(aId, failedQueueResult(
                              trQueue("The export could not use its OpenGL context."),
                              glError, item.spec.logPath));
            return;
        }
        gl::Global::setFunctions(functions);
        gl::Global::setContext(*context, *surface);
        ownGl = true;
    } else if (!gl::Global::makeCurrentIfReady()) {
        conclude(aId, failedQueueResult(
                          trQueue("The export could not make the OpenGL context current."),
                          QString(), item.spec.logPath));
        return;
    }

    ctrl::exporting::ExportResult result;
    {
        gl::DeviceInfo localInfo;
        const bool ownInfo = !gl::DeviceInfo::validInstanceExists();
        if (ownInfo) {
            localInfo.load();
            gl::DeviceInfo::setInstance(&localInfo);
        }

        FrozenProject frozen;
        std::unique_ptr<core::Project> copy = live->clone(frozen.animator);
        if (!copy) {
            if (ownInfo) gl::DeviceInfo::setInstance(nullptr);
            if (ownGl) {
                gl::Global::clearContext();
                gl::Global::clearFunctions();
                context->doneCurrent();
                delete context;
                delete surface;
            }
            conclude(aId, failedQueueResult(trQueue("The export could not copy its document."),
                                            QString(), item.spec.logPath));
            return;
        }
        frozen.project = std::move(copy);
        const auto onProgress = [this, aId](const ctrl::exporting::ExportProgress& aProgress) {
            applyProgress(aId, aProgress);
        };
        const auto onPreview = [this, aId](const QImage& aImage) {
            applyPreview(aId, aImage);
        };
        result = executeFrozenJob(*frozen.project, item.spec, item.tracks, cancel,
                                  mPreviewSize, onProgress, onPreview);
        frozen.project.reset(); // destroy GL-owned state while the context is current
        if (ownInfo) gl::DeviceInfo::setInstance(nullptr);
    }

    if (ownGl) {
        gl::Global::clearContext();
        gl::Global::clearFunctions();
        context->doneCurrent();
        delete context;
        delete surface;
    }
    conclude(aId, result);
}

void ExportQueue::conclude(const QString& aId,
                           const ctrl::exporting::ExportResult& aResult) {
    const int index = indexOfId(aId);
    if (index >= 0) {
        Item& item = mItems[index];
        item.result = aResult;
        item.finished = true;
        if (mResultHook) mResultHook(item);
    }

    resetRunningState();
    if (index >= 0) emit itemFinished(index);
    emit currentChanged();
    emit queueChanged();
    if (mShuttingDown || mPaused || nextPending() < 0) {
        releaseWorkerFrozen();
        mInlineFrozen.reset();
    }
    if (!mShuttingDown) scheduleNext();
}

void ExportQueue::requeueInterrupted(const QString& aId) {
    const int index = indexOfId(aId);
    if (index >= 0) {
        mItems[index].finished = false;
        mItems[index].result = ctrl::exporting::ExportResult();
    }
    resetRunningState();
    emit currentChanged();
    emit queueChanged();
}

void ExportQueue::resetRunningState() {
    mRunning = false;
    mRunningIndex = -1;
    mRunningId.clear();
    mRunningLabel.clear();
    mRunningProgress = -1.0;
    mCancelFlag.reset();
}

void ExportQueue::cancelCurrent() {
    // The job polls this between frames. Written from the GUI thread, read by
    // the worker; no lock and no call into a live worker object.
    if (mCancelFlag) mCancelFlag->store(true, std::memory_order_relaxed);
}

void ExportQueue::removeAt(int aIndex) {
    if (aIndex < 0 || aIndex >= mItems.size()) return;
    if (aIndex == mRunningIndex) return;
    const Item removed = mItems.takeAt(aIndex);
    if (aIndex < mRunningIndex) --mRunningIndex;
    emit itemRemoved(aIndex, removed.id);
    emit queueChanged();
}

void ExportQueue::retryAt(int aIndex) {
    if (aIndex < 0 || aIndex >= mItems.size()) return;
    if (aIndex == mRunningIndex) return;
    Item& item = mItems[aIndex];
    // IN PLACE: one row per job. The source document is frozen again when the
    // retry actually starts.
    item.finished = false;
    item.result = ctrl::exporting::ExportResult();
    emit queueChanged();
    scheduleNext();
}

void ExportQueue::moveUp(int aIndex) {
    if (aIndex <= 0 || aIndex >= mItems.size() || aIndex == mRunningIndex) return;
    if (mItems.at(aIndex).finished) return;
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
    const int lo = std::min(aFrom, aTo);
    const int hi = std::max(aFrom, aTo);
    for (int i = lo; i <= hi; ++i) {
        if (i == aFrom) continue;
        if (i == mRunningIndex || mItems.at(i).finished) return;
    }
    Item moved = mItems.takeAt(aFrom);
    int running = mRunningIndex;
    if (running > aFrom) --running;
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
        const Item item = mItems.takeAt(i);
        if (i < mRunningIndex) --mRunningIndex;
        emit itemRemoved(i, item.id);
        removed = true;
    }
    if (removed) emit queueChanged();
}

void ExportQueue::clearPending() {
    bool removed = false;
    for (int i = mItems.size() - 1; i >= 0; --i) {
        if (i == mRunningIndex) continue;
        if (mItems.at(i).finished) continue;
        const Item item = mItems.takeAt(i);
        if (i < mRunningIndex) --mRunningIndex;
        emit itemRemoved(i, item.id);
        removed = true;
    }
    if (removed) emit queueChanged();
}

void ExportQueue::releaseWorkerFrozen() {
    if (!mWorkerState) return;
    {
        std::lock_guard<std::mutex> lock(mWorkerState->mutex);
        mWorkerState->releaseFrozen = true;
    }
    mWorkerState->cv.notify_all();
}

void ExportQueue::shutdown() {
    if (mShutdownComplete) return;
    mShuttingDown = true;
    mPaused = true;
    if (mCancelFlag) mCancelFlag->store(true, std::memory_order_relaxed);
    mInlineFrozen.reset();

    const std::shared_ptr<WorkerRun> run = mWorker;
    if (mWorkerState) {
        {
            std::lock_guard<std::mutex> lock(mWorkerState->mutex);
            mWorkerState->stop = true;
        }
        mWorkerState->cv.notify_all();
        if (mWorkerThread) {
            mWorkerThread->wait();
            delete mWorkerThread;
            mWorkerThread = nullptr;
        }
        if (mWorkerSurface) {
            delete mWorkerSurface;
            mWorkerSurface = nullptr;
        }
        mWorkerState.reset();
    }
    if (run) handleWorkerFinished(run);
    mShutdownComplete = true;
}

} // namespace gui
