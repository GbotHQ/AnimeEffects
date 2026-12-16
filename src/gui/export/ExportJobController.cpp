#include "gui/export/ExportJobController.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

#include "core/Project.h"
#include "gui/export/ExportFormModel.h"
#include "gui/export/ExportHistoryModel.h"
#include "gui/export/ExportPreviewImageProvider.h"
#include "gui/export/ExportQueue.h"

namespace gui {

namespace {

QString bytesText(qint64 aBytes) {
    if (aBytes >= 1024LL * 1024 * 1024) {
        return QCoreApplication::translate("gui::ExportJobController", "%1 GB").arg(QString::number(aBytes / (1024.0 * 1024 * 1024), 'g', 3));
    }
    if (aBytes >= 1024LL * 1024) {
        return QCoreApplication::translate("gui::ExportJobController", "%1 MB").arg(QString::number(aBytes / (1024.0 * 1024), 'g', 3));
    }
    return QCoreApplication::translate("gui::ExportJobController", "%1 KB").arg(aBytes / 1024);
}

} // namespace

ExportJobController::ExportJobController(ExportFormModel* aForm, ExportQueue* aQueue,
                                         ExportHistoryModel* aHistory, QObject* aParent)
    : QObject(aParent), mForm(aForm), mQueue(aQueue), mHistory(aHistory) {
    if (mQueue) {
        connect(mQueue, &ExportQueue::progressChanged, this,
                &ExportJobController::onQueueProgress);
        connect(mQueue, &ExportQueue::itemFinished, this, &ExportJobController::onItemFinished);
        connect(mQueue, &ExportQueue::itemRemoved, this,
                &ExportJobController::onQueueItemRemoved);
        connect(mQueue, &ExportQueue::previewFrame, this,
                [this](int aIndex, const QImage& aImage) {
                    if (!mPending || !mPreviewProvider || !mQueue) return;
                    const ExportQueue::Item* item = mQueue->itemAt(aIndex);
                    if (!item || item->id != mItemId) return;
                    mPreviewProvider->setImage(aImage);
                    mPreviewAspect = aImage.height() > 0
                                         ? qreal(aImage.width()) / aImage.height()
                                         : 1.0;
                    ++mPreviewRevision;
                    emit previewChanged();
                });
    }
}

void ExportJobController::reset() {
    mResult = ctrl::exporting::ExportResult();
    mHasResult = false;
    mCanceling = false;
    mFramesDone = 0;
    mFramesTotal = 0;
    mAttempt = 0;
    mAttempts = 0;
    mElapsedMs = 0;
    mEtaMs = -1;
    mCapBytes = 0;
    mCapIsUser = false;
    mStage = ctrl::exporting::ExportStage::Preparing;
    emit resultChanged();
    emit progressChanged();
}

void ExportJobController::start() {
    if (mPending || !mForm || !mQueue) return;
    mLastEnqueueError.clear();
    emit lastEnqueueErrorChanged();
    reset();
    mPreviewRevision = 0;
    emit previewChanged();
    mQueue->setPreviewSize(mPreviewSize);

    mSpec = mForm->buildSpec();
    mResultIsSequence = mForm->plan().artifact == ctrl::ArtifactKind::Sequence;
    mDestinationLabel = mForm->destinationLabel();
    // The user's ceiling is the one they set; without one, the destination's
    // published limit still applies to the delivered file. When both exist the
    // stricter one is the limit the result is compared against.
    const qint64 userCap = std::max<qint64>(0, mSpec.sizeCapBytes);
    const qint64 destinationCap = std::max<qint64>(0, mForm->target().caps.maxBytes);
    if (userCap > 0 && destinationCap > 0) {
        mCapBytes = std::min(userCap, destinationCap);
        mCapIsUser = userCap <= destinationCap;
    } else if (userCap > 0) {
        mCapBytes = userCap;
        mCapIsUser = true;
    } else {
        mCapBytes = destinationCap;
        mCapIsUser = false;
    }
    // The log is the GUI's policy (a path under the app's data directory), not the
    // engine's: the job writes where it is told.
    if (mSpec.logPath.isEmpty()) {
        QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (dir.isEmpty()) dir = QDir::homePath() + QStringLiteral("/.animeeffects");
        mSpec.logPath = dir + QStringLiteral("/logs/export-")
                        + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))
                        + QStringLiteral(".log");
    }

    emit aboutToStart();

    mPending = true;
    mHasResult = false;
    mStage = ctrl::exporting::ExportStage::Preparing;
    mFramesDone = 0;
    mFramesTotal = 0;
    mItemId.clear();
    emit runningChanged();
    emit progressChanged();
    emit resultChanged();

    // The queue's label is what the Exports panel shows while it runs: the
    // artifact's own name, not the platform ("cat.mp4", not "Telegram sticker").
    // The queue snapshots the document synchronously here; a failure is a clear
    // result with NO queue row and no live project pointer retained.
    QString error;
    const int index = mQueue->enqueue(mProject, mSpec, mTracks, queueLabel(),
                                      mDestinationLabel, &error);
    if (index < 0) {
        mResult = ctrl::exporting::ExportResult();
        mResult.status = ctrl::exporting::ExportStatus::Failed;
        mResult.error = ctrl::exporting::ExportError{
            ctrl::exporting::ExportError::Internal,
            error.isEmpty()
                ? QCoreApplication::translate(
                      "gui::ExportJobController",
                      "The export could not be queued: its document snapshot could not be saved.")
                : error,
            QString()};
        mResult.logPath = mSpec.logPath;
        mPending = false;
        mCanceling = false;
        mHasResult = true;
        mStage = ctrl::exporting::ExportStage::Failed;
        emit runningChanged();
        emit resultChanged();
        emit progressChanged();
        emit finished();
        return;
    }
    const ExportQueue::Item* item = mQueue->itemAt(index);
    mItemId = item ? item->id : QString();
}

bool ExportJobController::enqueueCurrent() {
    mLastEnqueueError.clear();
    emit lastEnqueueErrorChanged();
    if (!mForm || !mQueue) return false;
    if (!mForm->canExport()) return false;

    ctrl::exporting::ExportSpec spec = mForm->buildSpec();
    // A queued job gets its own log, named for its position in time, so two jobs
    // queued within the same second cannot overwrite each other's records.
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) dir = QDir::homePath() + QStringLiteral("/.animeeffects");
    spec.logPath = dir + QStringLiteral("/logs/export-")
                   + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"))
                   + QStringLiteral(".log");

    // The preview's own worker stops before we snapshot/queue; the queued job
    // itself renders from its immutable snapshot through an independent context.
    emit aboutToStart();
    mQueue->setPreviewSize(mPreviewSize);
    QString error;
    const int index = mQueue->enqueue(mProject, spec, mTracks, queueLabel(),
                                      mForm->destinationLabel(), &error);
    if (index < 0) {
        mLastEnqueueError = error.isEmpty()
                                 ? QCoreApplication::translate(
                                       "gui::ExportJobController",
                                       "The export could not be queued: its document snapshot could not be saved.")
                                 : error;
        emit lastEnqueueErrorChanged();
        return false;
    }
    return true;
}

void ExportJobController::cancel() {
    if (!mPending || !mQueue) return;
    const int index = mQueue->indexOfId(mItemId);
    if (index < 0) {
        finishCanceledLocally();
        return;
    }
    if (mQueue->runningIndex() == index) {
        mCanceling = true;
        emit progressChanged();
        mQueue->cancelCurrent();
        return;
    }
    // Pending behind another item: removing it is the cancel, and the result is
    // Canceled - exactly what the running path would report.
    mQueue->removeAt(index);
    if (mPending) finishCanceledLocally();
}

void ExportJobController::onQueueItemRemoved(int aIndex, const QString& aId) {
    Q_UNUSED(aIndex)
    if (!mPending || aId != mItemId) return;
    finishCanceledLocally();
}

void ExportJobController::finishCanceledLocally() {
    mResult = ctrl::exporting::ExportResult();
    mResult.status = ctrl::exporting::ExportStatus::Canceled;
    mResult.error = ctrl::exporting::ExportError{ctrl::exporting::ExportError::Canceled,
                                                 QCoreApplication::translate("gui::ExportJobController", "Export canceled."), QString()};
    mResult.log = QCoreApplication::translate("gui::ExportJobController", "Canceled before the job started.");
    mResult.logPath = mSpec.logPath;
    mItemId.clear();
    mPending = false;
    mCanceling = false;
    mHasResult = true;
    mStage = ctrl::exporting::ExportStage::Canceled;
    // This item was REMOVED from the queue by cancel() before it started, so
    // the queue's result hook (which sees every concluded item) never sees it.
    // Record its canceled result here, once. A running item that is canceled
    // concludes through the queue and is recorded by the hook instead.
    if (mHistory) mHistory->addResult(mResult, mSpec, mDestinationLabel);
    emit runningChanged();
    emit resultChanged();
    emit progressChanged();
    emit finished();
}

void ExportJobController::onQueueProgress(
    const ctrl::exporting::ExportProgress& aProgress) {
    if (!mPending || !mQueue) return;
    const ExportQueue::Item* runningItem = mQueue->itemAt(mQueue->runningIndex());
    if (!runningItem || runningItem->id != mItemId) return;
    mStage = aProgress.stage;
    mFramesDone = aProgress.framesDone;
    mFramesTotal = aProgress.framesTotal;
    mAttempt = aProgress.attempt;
    mAttempts = aProgress.attempts;
    mPass = aProgress.pass;
    mPasses = aProgress.passes;
    mElapsedMs = aProgress.elapsedMs;
    mEtaMs = aProgress.etaMs;
    emit progressChanged();
}

void ExportJobController::onItemFinished(int aIndex) {
    if (!mPending || !mQueue) return;
    const ExportQueue::Item* item = mQueue->itemAt(aIndex);
    if (!item || item->id != mItemId) return;
    mResult = item->result;
    mItemId.clear();
    mPending = false;
    mCanceling = false;
    mHasResult = true;
    mStage = mResult.status == ctrl::exporting::ExportStatus::Ok
                 ? ctrl::exporting::ExportStage::Done
                 : (mResult.status == ctrl::exporting::ExportStatus::Canceled
                        ? ctrl::exporting::ExportStage::Canceled
                        : ctrl::exporting::ExportStage::Failed);
    // The history record is written by the queue's result hook, which sees EVERY
    // concluded item. Writing it here as well double-recorded the dialog's own
    // export.
    emit runningChanged();
    emit resultChanged();
    emit progressChanged();
    emit finished();
}

QString ExportJobController::queueLabel() const {
    // The file name AND the destination: a queue can hold two jobs writing
    // "cat.mp4" to different platforms, and a row that names only the file
    // cannot be told from its neighbour.
    if (!mForm) return QString();
    return QStringLiteral("%1 (%2)").arg(mForm->fileText(), mForm->destinationLabel());
}

// --------------------------------------------------------------- the view
QString ExportJobController::stageText() const {
    using ctrl::exporting::ExportStage;
    switch (mStage) {
    case ExportStage::Preparing: return QCoreApplication::translate("gui::ExportJobController", "Preparing…");
    case ExportStage::Rendering: return QCoreApplication::translate("gui::ExportJobController", "Rendering");
    case ExportStage::Encoding:
        // A two-pass encode is twice the work; saying which pass is the reason.
        return mPasses > 1
                   ? QCoreApplication::translate("gui::ExportJobController",
                                                 "Encoding, pass %1 of %2…")
                         .arg(mPass)
                         .arg(mPasses)
                   : QCoreApplication::translate("gui::ExportJobController", "Encoding…");
    case ExportStage::Fitting: return QCoreApplication::translate("gui::ExportJobController", "Fitting under the size limit…");
    case ExportStage::Finalizing: return QCoreApplication::translate("gui::ExportJobController", "Finishing…");
    case ExportStage::Done: return QCoreApplication::translate("gui::ExportJobController", "Done");
    case ExportStage::Canceled: return QCoreApplication::translate("gui::ExportJobController", "Canceled");
    case ExportStage::Failed: break;
    }
    return QCoreApplication::translate("gui::ExportJobController", "Failed");
}

double ExportJobController::progress() const {
    if (mStage == ctrl::exporting::ExportStage::Fitting) return -1.0;
    if (mFramesTotal <= 0) return -1.0;
    return double(mFramesDone) / double(mFramesTotal);
}

QString ExportJobController::frameText() const {
    if (mStage != ctrl::exporting::ExportStage::Rendering) return QString();
    return QCoreApplication::translate("gui::ExportJobController", "%1 of %2").arg(mFramesDone).arg(mFramesTotal);
}

QString ExportJobController::etaText() const {
    if ((mStage != ctrl::exporting::ExportStage::Rendering
         && mStage != ctrl::exporting::ExportStage::Encoding)
        || mEtaMs < 0) {
        return QString();
    }
    const qint64 seconds = (mEtaMs + 999) / 1000;
    if (seconds <= 0) return QString();
    return QCoreApplication::translate("gui::ExportJobController", "about %1 s remaining").arg(seconds);
}

QString ExportJobController::fitText() const {
    if (mStage != ctrl::exporting::ExportStage::Fitting) return QString();
    // `mAttempt` is the number of attempts COMPLETED (the loop reports after an
    // encode), so the attempt being worked on is the next one. The first emit
    // is 0, which is why the clamp starts at 1.
    const int attempt = mAttempts > 0
                            ? std::min(std::max(1, mAttempt + 1), mAttempts)
                            : std::max(1, mAttempt + 1);
    if (mAttempts > 0) {
        return QCoreApplication::translate("gui::ExportJobController", "Attempt %1 of %2")
            .arg(attempt)
            .arg(mAttempts);
    }
    return QCoreApplication::translate("gui::ExportJobController", "Attempt %1").arg(attempt);
}

QString ExportJobController::resultStatus() const {
    switch (mResult.status) {
    case ctrl::exporting::ExportStatus::Ok: return QStringLiteral("ok");
    case ctrl::exporting::ExportStatus::Canceled: return QStringLiteral("canceled");
    case ctrl::exporting::ExportStatus::Failed: break;
    }
    return QStringLiteral("failed");
}

bool ExportJobController::resultHasFile() const {
    return mResult.status == ctrl::exporting::ExportStatus::Ok && !mResult.files.isEmpty();
}

bool ExportJobController::resultIsSequence() const { return mResultIsSequence; }

QString ExportJobController::resultPath() const {
    if (!resultHasFile()) return QString();
    return mResult.files.first().path;
}

QString ExportJobController::resultName() const {
    const QString path = resultPath();
    if (path.isEmpty()) return QString();
    return QFileInfo(path).fileName();
}

QString ExportJobController::resultFolder() const {
    const QString path = resultPath();
    if (path.isEmpty()) return QString();
    return QFileInfo(path).absolutePath();
}

qint64 ExportJobController::resultBytes() const {
    qint64 total = 0;
    for (const auto& file : mResult.files) total += file.bytes;
    return total;
}

QString ExportJobController::resultBytesText() const {
    return resultBytes() > 0 ? bytesText(resultBytes()) : QString();
}

QString ExportJobController::resultDurationText() const {
    if (mResult.durationSeconds <= 0.0) return QString();
    if (mResult.durationSeconds < 0.05) {
        return QCoreApplication::translate("gui::ExportJobController", "<0.1 s");
    }
    return QCoreApplication::translate("gui::ExportJobController", "%1 s").arg(QString::number(mResult.durationSeconds, 'f', 1));
}

bool ExportJobController::resultHasCap() const {
    return mCapBytes > 0 && mResult.status == ctrl::exporting::ExportStatus::Ok
           && !mResult.files.isEmpty() && resultBytes() > 0;
}

bool ExportJobController::resultOverCap() const {
    return resultHasCap() && resultBytes() > mCapBytes;
}

QString ExportJobController::resultCapText() const {
    if (!resultHasCap()) return QString();
    return exportCapText(resultBytes(), mCapBytes, mCapIsUser, mDestinationLabel, nullptr);
}

QString ExportJobController::resultFitText() const {
    if (mResult.status != ctrl::exporting::ExportStatus::Ok) return QString();
    if (!mResult.fitRan && mResult.attempts <= 1) return QString();
    const qint64 limit = mResult.fitLimitBytes > 0 ? mResult.fitLimitBytes : mCapBytes;
    const bool fromDestination =
        mResult.fitLimitBytes > 0 ? mResult.fitLimitIsDestination : !mCapIsUser;
    return exportFitReport(mResult.fitRan, mResult.attempts, resultBytes(), limit,
                           fromDestination, mDestinationLabel, mResult.outputSize,
                           mResult.outputFps, mResult.outputFrames, mResult.durationSeconds,
                           mResult.qualityText, mResult.fitLevers);
}

QStringList ExportJobController::resultWarnings() const { return mResult.warnings; }

QString ExportJobController::resultError() const { return mResult.error.message; }

QString ExportJobController::resultDetail() const { return mResult.error.detail; }

QString ExportJobController::resultLog() const { return mResult.log; }

QString ExportJobController::resultLogPath() const {
    return mResult.logPath.isEmpty() ? mSpec.logPath : mResult.logPath;
}

QString ExportJobController::resultSummary() const {
    using ctrl::exporting::ExportStatus;
    switch (mResult.status) {
    case ExportStatus::Ok: {
        const int files = mResult.files.size();
        if (files <= 0) return QCoreApplication::translate("gui::ExportJobController", "Export finished.");
        if (files == 1) {
            return QCoreApplication::translate("gui::ExportJobController", "Exported %1 (%2)")
                .arg(QFileInfo(mResult.files.first().path).fileName(),
                     resultBytesText());
        }
        return QCoreApplication::translate("gui::ExportJobController",
                                           "Exported %n file(s) (%1)", nullptr, files)
            .arg(resultBytesText());
    }
    case ExportStatus::Canceled:
        return QCoreApplication::translate("gui::ExportJobController", "Export canceled. Nothing was written.");
    case ExportStatus::Failed: break;
    }
    return mResult.error.message.isEmpty() ? QCoreApplication::translate("gui::ExportJobController", "The export failed.")
                                           : mResult.error.message;
}

void ExportJobController::showInFolder() const {
    const QString path = resultPath();
    if (path.isEmpty()) return;
    const QString folder = QFileInfo(path).absolutePath();
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void ExportJobController::play() const {
    const QString path = resultPath();
    if (path.isEmpty() || resultIsSequence()) return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void ExportJobController::exportAgain() { emit againRequested(); }

} // namespace gui
