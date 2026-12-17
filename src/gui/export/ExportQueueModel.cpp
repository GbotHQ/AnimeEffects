#include "gui/export/ExportQueueModel.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QFileInfo>
#include <QUrl>

#include "gui/export/ExportQueue.h"

namespace gui {

namespace {

QString statusToken(const ExportQueue::Item& aItem, bool aRunning) {
    if (aRunning) return QStringLiteral("running");
    if (!aItem.finished) return QStringLiteral("waiting");
    switch (aItem.result.status) {
    case ctrl::exporting::ExportStatus::Ok: return QStringLiteral("done");
    case ctrl::exporting::ExportStatus::Canceled: return QStringLiteral("canceled");
    case ctrl::exporting::ExportStatus::Failed: break;
    }
    return QStringLiteral("failed");
}

QString statusWord(const QString& aToken) {
    if (aToken == QLatin1String("running")) {
        return QCoreApplication::translate("gui::ExportQueueModel", "Exporting…");
    }
    if (aToken == QLatin1String("waiting")) {
        return QCoreApplication::translate("gui::ExportQueueModel", "Waiting");
    }
    if (aToken == QLatin1String("done")) {
        return QCoreApplication::translate("gui::ExportQueueModel", "Done");
    }
    if (aToken == QLatin1String("canceled")) {
        return QCoreApplication::translate("gui::ExportQueueModel", "Canceled");
    }
    return QCoreApplication::translate("gui::ExportQueueModel", "Failed");
}

QString bytesText(qint64 aBytes) {
    if (aBytes <= 0) return QString();
    const double mb = double(aBytes) / (1024.0 * 1024.0);
    if (mb >= 1.0) {
        return QCoreApplication::translate("gui::ExportQueueModel", "%1 MB").arg(mb, 0, 'f', 1);
    }
    return QCoreApplication::translate("gui::ExportQueueModel", "%1 KB")
        .arg(double(aBytes) / 1024.0, 0, 'f', 0);
}

} // namespace

ExportQueueModel::ExportQueueModel(ExportQueue* aQueue, QObject* aParent)
    : QAbstractListModel(aParent), mQueue(aQueue) {
    connectQueue();
}

void ExportQueueModel::connectQueue() {
    if (!mQueue) return;
    connect(mQueue, &ExportQueue::queueChanged, this, &ExportQueueModel::refreshAll);
    connect(mQueue, &ExportQueue::currentChanged, this, &ExportQueueModel::refreshAll);
    connect(mQueue, &ExportQueue::pausedChanged, this, [this]() {
        emit pausedChanged();
        emit summaryChanged();
    });
    connect(mQueue, &ExportQueue::itemFinished, this, [this](int aIndex) {
        // itemFinished arrives BEFORE the queue's currentChanged for the same
        // transition, so refreshing both would be idempotent; the later
        // currentChanged carries the new running index.
        if (aIndex >= 0 && aIndex < rowCount()) {
            emit dataChanged(index(aIndex), index(aIndex));
        }
    });
    connect(mQueue, &ExportQueue::progressChanged, this, [this]() {
        const int running = mQueue ? mQueue->runningIndex() : -1;
        if (running >= 0 && running < rowCount()) {
            emit dataChanged(index(running), index(running));
        }
    });
}

int ExportQueueModel::rowCount(const QModelIndex& aParent) const {
    if (aParent.isValid() || !mQueue) return 0;
    return mQueue->count();
}

QVariant ExportQueueModel::data(const QModelIndex& aIndex, int aRole) const {
    if (!aIndex.isValid() || !mQueue) return QVariant();
    const ExportQueue::Item* item = mQueue->itemAt(aIndex.row());
    if (!item) return QVariant();
    const bool running = mQueue->runningIndex() == aIndex.row();
    const QString token = statusToken(*item, running);

    switch (aRole) {
    case LabelRole: return item->label;
    case StatusRole: return token;
    case StatusTextRole: return statusWord(token);
    case DetailRole: {
        QStringList parts;
        // A finished job states the file it ACTUALLY wrote: KeepBoth renames the
        // second "cat.mp4" to "cat (2).mp4", and a row that kept repeating the
        // requested name would describe a file that is not there.
        const QString writtenPath = item->finished && !item->result.files.isEmpty()
                                        ? item->result.files.first().path
                                        : item->spec.output.path;
        const QFileInfo file(writtenPath);
        if (!writtenPath.isEmpty()) parts << file.fileName();
        if (item->finished) {
            qint64 bytes = 0;
            for (const auto& produced : item->result.files) bytes += produced.bytes;
            const QString size = bytesText(bytes);
            if (!size.isEmpty()) parts << size;
            if (item->result.status == ctrl::exporting::ExportStatus::Failed
                && !item->result.error.message.isEmpty()) {
                parts << item->result.error.message;
            }
        }
        return parts.join(QStringLiteral(", "));
    }
    case ProgressRole:
        return running ? mQueue->runningProgress() : -1.0;
    case CanCancelRole: return running;
    // Remove drops a row that is not running: a waiting export is canceled by
    // removal, and a finished row's record is cleared.
    case CanRemoveRole: return !running;
    // A finished job can be run again; a waiting one cannot (it has not run).
    case CanRetryRole: return !running && item->finished;
    case CanRevealRole: return !running && item->finished && !item->result.files.isEmpty();
    // A waiting row can be moved among the waiting rows; the running one cannot
    // (it is already rendering) and a finished one is history.
    case CanMoveUpRole: {
        if (running || item->finished) return false;
        for (int i = aIndex.row() - 1; i >= 0; --i) {
            if (mQueue->runningIndex() == i) continue;
            const ExportQueue::Item* other = mQueue->itemAt(i);
            if (other && !other->finished) return true;
        }
        return false;
    }
    case CanMoveDownRole: {
        if (running || item->finished) return false;
        for (int i = aIndex.row() + 1; i < mQueue->count(); ++i) {
            if (mQueue->runningIndex() == i) continue;
            const ExportQueue::Item* other = mQueue->itemAt(i);
            if (other && !other->finished) return true;
        }
        return false;
    }
    case IndexRole: return aIndex.row();
    default: break;
    }
    return QVariant();
}

QHash<int, QByteArray> ExportQueueModel::roleNames() const {
    return {
        {LabelRole, "label"},
        {StatusRole, "status"},
        {StatusTextRole, "statusText"},
        {DetailRole, "detail"},
        {ProgressRole, "progress"},
        {CanCancelRole, "canCancel"},
        {CanRemoveRole, "canRemove"},
        {CanRetryRole, "canRetry"},
        {CanRevealRole, "canReveal"},
        {CanMoveUpRole, "canMoveUp"},
        {CanMoveDownRole, "canMoveDown"},
        {IndexRole, "itemIndex"},
    };
}

QString ExportQueueModel::summary() const {
    if (!mQueue || mQueue->count() == 0) {
        return QCoreApplication::translate("gui::ExportQueueModel", "The queue is empty.");
    }
    int waiting = 0;
    int done = 0;
    int failed = 0;
    int canceled = 0;
    for (int i = 0; i < mQueue->count(); ++i) {
        const ExportQueue::Item* item = mQueue->itemAt(i);
        if (!item) continue;
        if (mQueue->runningIndex() == i) continue;
        if (!item->finished) {
            ++waiting;
            continue;
        }
        switch (item->result.status) {
        case ctrl::exporting::ExportStatus::Ok: ++done; break;
        case ctrl::exporting::ExportStatus::Canceled: ++canceled; break;
        case ctrl::exporting::ExportStatus::Failed: ++failed; break;
        }
    }
    QStringList parts;
    if (mQueue->paused()) {
        parts << QCoreApplication::translate("gui::ExportQueueModel", "paused");
    }
    if (mQueue->running()) {
        parts << QCoreApplication::translate("gui::ExportQueueModel", "1 exporting");
    }
    if (waiting > 0) {
        parts << QCoreApplication::translate("gui::ExportQueueModel", "%n waiting", nullptr,
                                             waiting);
    }
    // "2 finished" said a failed job had finished as well; a queue's state line
    // must not blur what happened to the files.
    if (done > 0) {
        parts << QCoreApplication::translate("gui::ExportQueueModel", "%n finished", nullptr,
                                             done);
    }
    if (failed > 0) {
        parts << QCoreApplication::translate("gui::ExportQueueModel", "%n failed", nullptr,
                                             failed);
    }
    if (canceled > 0) {
        parts << QCoreApplication::translate("gui::ExportQueueModel", "%n canceled", nullptr,
                                             canceled);
    }
    return parts.join(QStringLiteral(", "));
}

int ExportQueueModel::unfinishedCount() const {
    if (!mQueue) return 0;
    int active = 0;
    for (int i = 0; i < mQueue->count(); ++i) {
        const ExportQueue::Item* item = mQueue->itemAt(i);
        if (item && !item->finished) ++active;
    }
    return active;
}

bool ExportQueueModel::hasFinished() const {
    if (!mQueue) return false;
    for (int i = 0; i < mQueue->count(); ++i) {
        const ExportQueue::Item* item = mQueue->itemAt(i);
        if (item && item->finished) return true;
    }
    return false;
}

void ExportQueueModel::clearFinished() {
    if (!mQueue) return;
    mQueue->clearFinished();
    emit summaryChanged();
}

void ExportQueueModel::clearPending() {
    if (!mQueue) return;
    mQueue->clearPending();
    emit summaryChanged();
}

void ExportQueueModel::refreshAll() {
    if (!mQueue) {
        beginResetModel();
        endResetModel();
        emit countChanged();
        emit summaryChanged();
        return;
    }
    beginResetModel();
    endResetModel();
    emit countChanged();
    emit summaryChanged();
    // The rows' status text changes with the running index, which a reset
    // already re-reads.
}

void ExportQueueModel::cancelAt(int aRow) {
    if (!mQueue || mQueue->runningIndex() != aRow) return;
    mQueue->cancelCurrent();
}

void ExportQueueModel::removeAt(int aRow) {
    if (!mQueue) return;
    mQueue->removeAt(aRow);
    emit summaryChanged();
}

bool ExportQueueModel::paused() const { return mQueue && mQueue->paused(); }

void ExportQueueModel::setPaused(bool aPaused) {
    if (!mQueue) return;
    mQueue->setPaused(aPaused);
}

void ExportQueueModel::moveTo(int aFrom, int aTo) {
    if (mQueue) mQueue->moveTo(aFrom, aTo);
}

void ExportQueueModel::moveUpAt(int aRow) {
    if (!mQueue) return;
    mQueue->moveUp(aRow);
}

void ExportQueueModel::moveDownAt(int aRow) {
    if (!mQueue) return;
    mQueue->moveDown(aRow);
}

void ExportQueueModel::revealAt(int aRow) {
    if (!mQueue) return;
    const ExportQueue::Item* item = mQueue->itemAt(aRow);
    if (!item || item->result.files.isEmpty()) return;
    const QFileInfo file(item->result.files.first().path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath()));
}

void ExportQueueModel::retryAt(int aRow) {
    if (!mQueue) return;
    mQueue->retryAt(aRow);
    emit summaryChanged();
}

} // namespace gui
