#include "gui/export/ExportQueue.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMetaObject>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_4_0_Core>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>

#include <mutex>

#include "core/Animator.h"
#include "core/Project.h"
#include "ctrl/ProjectLoader.h"
#include "ctrl/export/ExportJob.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "gui/export/ExportQueueStore.h"
#include "gui/export/ExportWorkerGl.h"
#include "util/IProgressReporter.h"

namespace gui {

namespace {

QString trQueue(const char* aText) {
    return QCoreApplication::translate("gui::ExportQueue", aText);
}

class SnapshotAnimator : public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

class SnapshotReporter : public util::IProgressReporter {
public:
    explicit SnapshotReporter(const std::shared_ptr<std::atomic<bool>>& aCancel)
        : mCancel(aCancel) {}
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override {
        return mCancel && mCancel->load(std::memory_order_relaxed);
    }

private:
    std::shared_ptr<std::atomic<bool>> mCancel;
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

ctrl::exporting::ExportResult failedSnapshotResult(const QString& aMessage,
                                                   const QString& aDetail,
                                                   const QString& aLogPath) {
    ctrl::exporting::ExportResult result;
    result.status = ctrl::exporting::ExportStatus::Failed;
    result.error = ctrl::exporting::ExportError{
        ctrl::exporting::ExportError::Internal, aMessage, aDetail};
    result.logPath = aLogPath;
    return result;
}

QString defaultStorageDirectory() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) dir = QDir::homePath() + QStringLiteral("/.animeeffects");
    return QDir(dir).filePath(QStringLiteral("export-queue"));
}

// Runs the snapshot load and export job on the CURRENT GL context. DeviceInfo
// must already be installed for this thread.
ctrl::exporting::ExportResult executeSnapshotJob(
    const QString& aSnapshotPath, const ctrl::exporting::ExportSpec& aSpec,
    const QVector<media::AudioMixer::Track>& aTracks,
    const std::shared_ptr<std::atomic<bool>>& aCancel, const QSize& aPreviewSize,
    const gl::DeviceInfo& aDeviceInfo,
    const std::function<void(const ctrl::exporting::ExportProgress&)>& aOnProgress,
    const std::function<void(const QImage&)>& aOnPreview) {
    using namespace ctrl::exporting;
    if (aCancel && aCancel->load(std::memory_order_relaxed)) return canceledResult();

    const QFileInfo snapshotInfo(aSnapshotPath);
    if (aSnapshotPath.isEmpty() || !snapshotInfo.exists() || !snapshotInfo.isFile()) {
        return failedSnapshotResult(
            trQueue("The queued export's document snapshot is missing."),
            aSnapshotPath, aSpec.logPath);
    }

    SnapshotAnimator animator;
    core::Project project(aSnapshotPath, animator, nullptr);
    SnapshotReporter reporter(aCancel);
    ctrl::ProjectLoader loader;
    if (!loader.load(aSnapshotPath, project, aDeviceInfo, reporter)) {
        if (aCancel && aCancel->load(std::memory_order_relaxed)) return canceledResult();
        const QString detail = loader.log().join(QLatin1Char('\n'));
        ExportResult result = failedSnapshotResult(
            trQueue("The queued export could not open its document snapshot."),
            detail.isEmpty() ? aSnapshotPath : detail, aSpec.logPath);
        result.log = detail;
        return result;
    }
    if (aCancel && aCancel->load(std::memory_order_relaxed)) return canceledResult();

    ExportJob job(&project, aSpec);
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

struct ExportQueue::WorkerRun {
    QString itemId;
    QString snapshotPath;
    ctrl::exporting::ExportSpec spec;
    QVector<media::AudioMixer::Track> tracks;
    QSize previewSize;
    std::shared_ptr<std::atomic<bool>> cancel;
    QThread* thread = nullptr;
    QOffscreenSurface* surface = nullptr;
    std::mutex mutex;
    ctrl::exporting::ExportResult outcome;
    bool haveResult = false;
    std::atomic<bool> contextFailed{false};
    std::atomic<bool> handled{false};
};

ExportQueue::ExportQueue(QObject* aParent)
    : QObject(aParent), mStorageDirectory(defaultStorageDirectory()) {
    qRegisterMetaType<ctrl::exporting::ExportProgress>("ctrl::exporting::ExportProgress");
    qRegisterMetaType<ctrl::exporting::ExportResult>("ctrl::exporting::ExportResult");
}

ExportQueue::~ExportQueue() {
    if (!mShutdownComplete) shutdown();
}

void ExportQueue::setStorageDirectory(const QString& aDirectory) {
    mStorageDirectory = aDirectory.isEmpty() ? defaultStorageDirectory()
                                             : QDir(aDirectory).absolutePath();
}

QString ExportQueue::manifestPath() const {
    return QDir(mStorageDirectory).filePath(QStringLiteral("queue.json"));
}

QString ExportQueue::snapshotsDirectory() const {
    return QDir(mStorageDirectory).filePath(QStringLiteral("snapshots"));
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
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString snapshotPath =
        QDir(snapshotsDirectory()).filePath(id + QStringLiteral(".anie"));
    QString snapshotError;
    if (!exportstore::saveProjectSnapshot(snapshotPath, *aProject, &snapshotError)) {
        if (aError) *aError = snapshotError;
        return -1;
    }

    Item item;
    item.id = id;
    item.snapshotPath = QFileInfo(snapshotPath).absoluteFilePath();
    item.spec = aSpec;
    item.tracks = aTracks;
    item.label = aLabel;
    item.destinationLabel = aDestinationLabel;
    mItems.append(item);
    persist();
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
    persist();
    emit pausedChanged();
    if (!mPaused) scheduleNext();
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
    // workers misbehave: the same snapshot job, on the calling thread, blocking.
    if (mJobExecutor) {
        runInline(item.id);
        return;
    }
    const bool inlineForced =
        qEnvironmentVariable("AE_EXPORT_THREAD") == QLatin1String("0");
    if (!inlineForced) {
        startWorker(item.id);
    } else {
        qInfo("export: running inline (AE_EXPORT_THREAD=0)");
        runInline(item.id);
    }
}

void ExportQueue::startWorker(const QString& aId) {
    const int index = indexOfId(aId);
    if (index < 0) {
        resetRunningState();
        return;
    }
    const Item item = mItems.at(index); // copy: the vector may change meanwhile

    QOffscreenSurface* surface = nullptr;
    QOpenGLContext* context = nullptr;
    QString glError;
    if (!worker_gl::createIndependent(&surface, &context, &glError)) {
        mUsedWorker = false;
        qInfo("export: running inline (could not create an independent offscreen context: %s)",
              qPrintable(glError));
        runInline(aId);
        return;
    }
    mUsedWorker = true;
    qInfo("export: running on a worker thread with an independent GL context");

    auto run = std::make_shared<WorkerRun>();
    run->itemId = aId;
    run->snapshotPath = item.snapshotPath;
    run->spec = item.spec;
    run->tracks = item.tracks;
    run->previewSize = mPreviewSize;
    run->cancel = mCancelFlag;
    run->surface = surface;

    const auto cancel = run->cancel;
    const QString id = run->itemId;
    QThread* thread = QThread::create(
        [this, run, id, cancel, context, surface]() {
            QOpenGLFunctions_4_0_Core functions;
            QString makeError;
            if (!worker_gl::makeCurrent(context, surface, &functions, &makeError)) {
                run->contextFailed.store(true);
                delete context;
                return;
            }

            // The worker registers ITS own context; gl::Global and DeviceInfo
            // are thread-local, so the viewport's GUI-thread registration is
            // untouched.
            gl::Global::setFunctions(functions);
            gl::Global::setContext(*context, *surface);
            gl::DeviceInfo deviceInfo;
            deviceInfo.load();
            gl::DeviceInfo::setInstance(&deviceInfo);
            {
                const auto onProgress = [this, id](const ctrl::exporting::ExportProgress& aProgress) {
                    QMetaObject::invokeMethod(
                        this,
                        [this, id, aProgress]() { applyProgress(id, aProgress); },
                        Qt::QueuedConnection);
                };
                const auto onPreview = [this, id](const QImage& aImage) {
                    QMetaObject::invokeMethod(
                        this, [this, id, aImage]() { applyPreview(id, aImage); },
                        Qt::QueuedConnection);
                };
                ctrl::exporting::ExportResult outcome = executeSnapshotJob(
                    run->snapshotPath, run->spec, run->tracks, cancel, run->previewSize,
                    deviceInfo, onProgress, onPreview);
                std::lock_guard<std::mutex> lock(run->mutex);
                run->outcome = outcome;
                run->haveResult = true;
            }
            gl::DeviceInfo::setInstance(nullptr);
            gl::Global::clearContext();
            gl::Global::clearFunctions();
            context->doneCurrent();
            delete context;
        });
    thread->setObjectName(QStringLiteral("ae-export"));
    run->thread = thread;
    mWorker = run;
    context->moveToThread(thread);

    connect(thread, &QThread::finished, this,
            [this, run]() { handleWorkerFinished(run); });
    thread->start();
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

    QThread* thread = aRun->thread;
    aRun->thread = nullptr;
    if (thread) {
        QObject::disconnect(thread, nullptr, this, nullptr);
        if (mShuttingDown) {
            delete thread;
        } else {
            thread->deleteLater();
        }
    }
    if (aRun->surface) {
        delete aRun->surface;
        aRun->surface = nullptr;
    }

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
    if (aRun->contextFailed.load()) {
        mUsedWorker = false;
        qInfo("export: running inline (the independent worker context could not be made current)");
        runInline(aRun->itemId);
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

    if (mJobExecutor) {
        const ctrl::exporting::ExportResult injected =
            mJobExecutor(item.snapshotPath, item.spec, item.tracks);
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
            conclude(aId, failedSnapshotResult(
                              trQueue("The export could not create an OpenGL context."),
                              glError, item.spec.logPath));
            return;
        }
        if (!worker_gl::makeCurrent(context, surface, &functions, &glError)) {
            delete context;
            delete surface;
            conclude(aId, failedSnapshotResult(
                              trQueue("The export could not use its OpenGL context."),
                              glError, item.spec.logPath));
            return;
        }
        gl::Global::setFunctions(functions);
        gl::Global::setContext(*context, *surface);
        ownGl = true;
    } else if (!gl::Global::makeCurrentIfReady()) {
        conclude(aId, failedSnapshotResult(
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
        const gl::DeviceInfo& info =
            ownInfo ? localInfo : gl::DeviceInfo::instance();
        const auto onProgress = [this, aId](const ctrl::exporting::ExportProgress& aProgress) {
            applyProgress(aId, aProgress);
        };
        const auto onPreview = [this, aId](const QImage& aImage) {
            applyPreview(aId, aImage);
        };
        result = executeSnapshotJob(item.snapshotPath, item.spec, item.tracks, cancel,
                                    mPreviewSize, info, onProgress, onPreview);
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
    persist();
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

bool ExportQueue::isManagedSnapshot(const QString& aPath) const {
    if (aPath.isEmpty()) return false;
    const QString dir = QDir(snapshotsDirectory()).absolutePath();
    const QString path = QFileInfo(aPath).absoluteFilePath();
    return path.startsWith(dir + QLatin1Char('/'));
}

void ExportQueue::removeSnapshotFile(const QString& aPath) {
    if (!isManagedSnapshot(aPath)) return;
    QFile::remove(aPath);
}

void ExportQueue::removeAt(int aIndex) {
    if (aIndex < 0 || aIndex >= mItems.size()) return;
    if (aIndex == mRunningIndex) return;
    const Item removed = mItems.takeAt(aIndex);
    if (aIndex < mRunningIndex) --mRunningIndex;
    removeSnapshotFile(removed.snapshotPath);
    persist();
    emit itemRemoved(aIndex, removed.id);
    emit queueChanged();
}

void ExportQueue::retryAt(int aIndex) {
    if (aIndex < 0 || aIndex >= mItems.size()) return;
    if (aIndex == mRunningIndex) return;
    Item& item = mItems[aIndex];
    // IN PLACE: one row per job. The snapshot stays with the row, so retrying
    // after a failure still renders the document as it was when queued.
    item.finished = false;
    item.result = ctrl::exporting::ExportResult();
    persist();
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
    persist();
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
    persist();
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
    persist();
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
        removeSnapshotFile(item.snapshotPath);
        emit itemRemoved(i, item.id);
        removed = true;
    }
    if (removed) {
        persist();
        emit queueChanged();
    }
}

void ExportQueue::clearPending() {
    bool removed = false;
    for (int i = mItems.size() - 1; i >= 0; --i) {
        if (i == mRunningIndex) continue;
        if (mItems.at(i).finished) continue;
        const Item item = mItems.takeAt(i);
        if (i < mRunningIndex) --mRunningIndex;
        removeSnapshotFile(item.snapshotPath);
        emit itemRemoved(i, item.id);
        removed = true;
    }
    if (removed) {
        persist();
        emit queueChanged();
    }
}

void ExportQueue::persist() {
    if (mStorageDirectory.isEmpty()) return;
    if (!QDir().mkpath(mStorageDirectory)) {
        mLastPersistError = trQueue("The export queue folder could not be created.");
        qWarning().noquote() << mLastPersistError;
        return;
    }

    QJsonArray items;
    for (const Item& item : mItems) {
        if (item.finished) continue;
        QJsonObject object;
        object.insert(QStringLiteral("id"), item.id);
        const QString relative = QDir(mStorageDirectory).relativeFilePath(item.snapshotPath);
        const QString stored = relative.startsWith(QStringLiteral("../"))
                                   ? item.snapshotPath
                                   : relative;
        object.insert(QStringLiteral("snapshot"), stored);
        object.insert(QStringLiteral("label"), item.label);
        object.insert(QStringLiteral("destinationLabel"), item.destinationLabel);
        object.insert(QStringLiteral("spec"), exportstore::specToJson(item.spec));
        object.insert(QStringLiteral("tracks"), exportstore::tracksToJson(item.tracks));
        items.append(object);
    }
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("animeeffects-export-queue"));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("paused"), mPaused);
    root.insert(QStringLiteral("items"), items);

    QSaveFile file(manifestPath());
    if (!file.open(QIODevice::WriteOnly)) {
        mLastPersistError = trQueue("The export queue could not be saved.");
        qWarning().noquote() << mLastPersistError;
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (!file.commit()) {
        mLastPersistError = trQueue("The export queue could not be saved.");
        qWarning().noquote() << mLastPersistError;
        return;
    }
    mLastPersistError.clear();
}

void ExportQueue::pruneOrphanSnapshots(const QStringList& aReferencedPaths) {
    QDir dir(snapshotsDirectory());
    if (!dir.exists()) return;
    QSet<QString> referenced;
    for (const QString& path : aReferencedPaths) {
        referenced.insert(QFileInfo(path).absoluteFilePath());
    }
    const QStringList files = dir.entryList(QDir::Files);
    for (const QString& name : files) {
        const QString path = dir.filePath(name);
        const QString absolute = QFileInfo(path).absoluteFilePath();
        if (name.endsWith(QStringLiteral(".tmp"))) {
            QFile::remove(path);
        } else if (name.endsWith(QStringLiteral(".anie"))
                   && !referenced.contains(absolute)) {
            QFile::remove(path);
        }
    }
}

int ExportQueue::restorePersisted() {
    if (mShuttingDown || !mItems.isEmpty()) return 0;

    QFile file(manifestPath());
    if (!file.exists()) {
        pruneOrphanSnapshots({});
        return 0;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        mLastPersistError = trQueue("The export queue manifest could not be read.");
        qWarning().noquote() << mLastPersistError;
        return 0;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        mLastPersistError = trQueue("The export queue manifest is damaged.");
        qWarning().noquote() << mLastPersistError;
        return 0;
    }
    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("format")).toString()
            != QStringLiteral("animeeffects-export-queue")
        || root.value(QStringLiteral("version")).toInt(0) != 1) {
        mLastPersistError = trQueue("The export queue manifest has an unsupported format.");
        qWarning().noquote() << mLastPersistError;
        return 0;
    }

    const bool savedPaused = root.value(QStringLiteral("paused")).toBool(false);
    const QJsonArray array = root.value(QStringLiteral("items")).toArray();
    QVector<Item> restored;
    QStringList referenced;
    for (const QJsonValue& value : array) {
        if (!value.isObject()) continue;
        const QJsonObject object = value.toObject();
        Item item;
        item.id = object.value(QStringLiteral("id")).toString();
        if (item.id.isEmpty()) item.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString stored = object.value(QStringLiteral("snapshot")).toString();
        item.snapshotPath = QDir::isAbsolutePath(stored)
                                ? stored
                                : QDir(mStorageDirectory).filePath(stored);
        item.snapshotPath = QFileInfo(item.snapshotPath).absoluteFilePath();
        referenced.append(item.snapshotPath);
        item.label = object.value(QStringLiteral("label")).toString();
        item.destinationLabel =
            object.value(QStringLiteral("destinationLabel")).toString();

        QString specError;
        const bool specOk = object.value(QStringLiteral("spec")).isObject()
                            && exportstore::specFromJson(
                                object.value(QStringLiteral("spec")).toObject(),
                                item.spec, &specError);
        QString trackError;
        const bool tracksOk =
            !object.contains(QStringLiteral("tracks"))
            || exportstore::tracksFromJson(object.value(QStringLiteral("tracks")).toArray(),
                                           item.tracks, &trackError);
        if (!specOk || !tracksOk) {
            item.finished = true;
            const QString detail = !specOk ? specError : trackError;
            item.result = failedSnapshotResult(
                trQueue("The queued export could not be restored: %1").arg(detail),
                item.snapshotPath, item.spec.logPath);
        } else {
            QString snapshotError;
            if (!exportstore::validateProjectSnapshot(item.snapshotPath, &snapshotError)) {
                item.finished = true;
                item.result = failedSnapshotResult(
                    trQueue("The queued export's document snapshot is unusable: %1")
                        .arg(snapshotError),
                    item.snapshotPath, item.spec.logPath);
            }
        }
        restored.append(item);
    }

    mItems = restored;
    mRunning = false;
    mRunningIndex = -1;
    mRunningId.clear();
    mRunningLabel.clear();
    mRunningProgress = -1.0;
    bool hasPending = false;
    for (const Item& item : mItems) {
        if (!item.finished) {
            hasPending = true;
            break;
        }
    }
    // Restored work never starts by itself: pending jobs wait for an explicit
    // Resume, even if the previous session saved an unpaused queue.
    mPaused = savedPaused || hasPending;
    pruneOrphanSnapshots(referenced);
    emit queueChanged();
    emit pausedChanged();
    persist();
    return mItems.size();
}

void ExportQueue::shutdown() {
    if (mShutdownComplete) return;
    mShuttingDown = true;
    mPaused = true;
    if (mCancelFlag) mCancelFlag->store(true, std::memory_order_relaxed);
    if (mWorker) {
        const auto run = mWorker;
        if (run->thread) run->thread->wait();
        handleWorkerFinished(run);
    }
    // Finished rows are not persisted and their snapshots are dead weight once
    // the application is closing. Pending/running snapshots stay for resume.
    for (const Item& item : mItems) {
        if (item.finished) removeSnapshotFile(item.snapshotPath);
    }
    persist();
    mShutdownComplete = true;
}

} // namespace gui
