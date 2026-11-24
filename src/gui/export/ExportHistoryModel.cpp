#include "gui/export/ExportHistoryModel.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

#include "ctrl/export/ExportTypes.h"

namespace gui {

namespace {
constexpr int kMaxRecords = 50;

QString statusToken(ctrl::exporting::ExportStatus aStatus) {
    using ctrl::exporting::ExportStatus;
    switch (aStatus) {
    case ExportStatus::Ok: return QStringLiteral("ok");
    case ExportStatus::Canceled: return QStringLiteral("canceled");
    case ExportStatus::Failed: break;
    }
    return QStringLiteral("failed");
}

QString bytesText(qint64 aBytes) {
    if (aBytes >= 1024LL * 1024 * 1024) {
        return QCoreApplication::translate("gui::ExportHistoryModel", "%1 GB").arg(QString::number(aBytes / (1024.0 * 1024 * 1024), 'g', 3));
    }
    if (aBytes >= 1024LL * 1024) {
        return QCoreApplication::translate("gui::ExportHistoryModel", "%1 MB").arg(QString::number(aBytes / (1024.0 * 1024), 'g', 3));
    }
    return QCoreApplication::translate("gui::ExportHistoryModel", "%1 KB").arg(aBytes / 1024);
}

QJsonObject toJson(const ExportRecord& aRecord) {
    QJsonObject obj;
    obj.insert(QStringLiteral("path"), aRecord.path);
    obj.insert(QStringLiteral("bytes"), double(aRecord.bytes));
    obj.insert(QStringLiteral("duration"), aRecord.durationSeconds);
    obj.insert(QStringLiteral("frames"), aRecord.frames);
    obj.insert(QStringLiteral("destinationId"), aRecord.destinationId);
    obj.insert(QStringLiteral("destinationLabel"), aRecord.destinationLabel);
    obj.insert(QStringLiteral("status"), aRecord.status);
    obj.insert(QStringLiteral("error"), aRecord.error);
    obj.insert(QStringLiteral("time"), aRecord.time.toString(Qt::ISODate));
    obj.insert(QStringLiteral("logPath"), aRecord.logPath);
    return obj;
}

ExportRecord fromJson(const QJsonObject& aObject) {
    ExportRecord record;
    record.path = aObject.value(QStringLiteral("path")).toString();
    record.bytes = qint64(aObject.value(QStringLiteral("bytes")).toDouble());
    record.durationSeconds = aObject.value(QStringLiteral("duration")).toDouble();
    record.frames = aObject.value(QStringLiteral("frames")).toInt();
    record.destinationId = aObject.value(QStringLiteral("destinationId")).toString();
    record.destinationLabel = aObject.value(QStringLiteral("destinationLabel")).toString();
    record.status = aObject.value(QStringLiteral("status")).toString();
    record.error = aObject.value(QStringLiteral("error")).toString();
    record.time = QDateTime::fromString(aObject.value(QStringLiteral("time")).toString(),
                                        Qt::ISODate);
    record.logPath = aObject.value(QStringLiteral("logPath")).toString();
    return record;
}
} // namespace

ExportHistoryModel::ExportHistoryModel(QObject* aParent) : QAbstractListModel(aParent) {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) dir = QDir::homePath() + QStringLiteral("/.animeeffects");
    mStoragePath = dir + QStringLiteral("/export-history.json");
    load();
}

int ExportHistoryModel::rowCount(const QModelIndex& aParent) const {
    return aParent.isValid() ? 0 : mRecords.size();
}

QVariant ExportHistoryModel::data(const QModelIndex& aIndex, int aRole) const {
    if (!aIndex.isValid() || aIndex.row() < 0 || aIndex.row() >= mRecords.size()) return QVariant();
    const ExportRecord& record = mRecords.at(aIndex.row());
    switch (aRole) {
    case PathRole:             return record.path;
    case NameRole:             return QFileInfo(record.path).fileName();
    case BytesRole:            return record.bytes;
    case BytesTextRole:        return record.bytes > 0 ? bytesText(record.bytes) : QString();
    case DurationRole:         return record.durationSeconds;
    case DurationTextRole:
        return record.durationSeconds > 0.0
                   ? QCoreApplication::translate("gui::ExportHistoryModel", "%1 s").arg(QString::number(record.durationSeconds, 'f', 1))
                   : QString();
    case FramesRole:           return record.frames;
    case DestinationIdRole:    return record.destinationId;
    case DestinationLabelRole: return record.destinationLabel;
    case StatusRole:           return record.status;
    case TimeRole:             return record.time;
    case TimeTextRole:         return record.time.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    case ErrorRole:            return record.error;
    case ExistsRole:           return !record.path.isEmpty() && QFileInfo::exists(record.path);
    case LogPathRole:          return record.logPath;
    default:                   return QVariant();
    }
}

QHash<int, QByteArray> ExportHistoryModel::roleNames() const {
    return {
        {PathRole, "path"},
        {NameRole, "name"},
        {BytesRole, "bytes"},
        {BytesTextRole, "bytesText"},
        {DurationRole, "duration"},
        {DurationTextRole, "durationText"},
        {FramesRole, "frames"},
        {DestinationIdRole, "destinationId"},
        {DestinationLabelRole, "destinationLabel"},
        {StatusRole, "status"},
        {TimeRole, "time"},
        {TimeTextRole, "timeText"},
        {ErrorRole, "error"},
        {ExistsRole, "exists"},
        {LogPathRole, "logPath"},
    };
}

void ExportHistoryModel::setStoragePath(const QString& aPath) {
    mStoragePath = aPath;
    load();
}

void ExportHistoryModel::load() {
    beginResetModel();
    mRecords.clear();
    QFile file(mStoragePath);
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        for (const QJsonValue& value : doc.array()) {
            if (value.isObject()) mRecords.append(fromJson(value.toObject()));
        }
    }
    endResetModel();
    emit countChanged();
}

void ExportHistoryModel::save() const {
    const QFileInfo info(mStoragePath);
    if (!QDir().mkpath(info.absolutePath())) return;
    QJsonArray array;
    for (const ExportRecord& record : mRecords) array << toJson(record);
    QFile file(mStoragePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    file.write(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

void ExportHistoryModel::addResult(const ctrl::exporting::ExportResult& aResult,
                                   const ctrl::exporting::ExportSpec& aSpec,
                                   const QString& aDestinationLabel) {
    ExportRecord record;
    record.status = statusToken(aResult.status);
    record.error = aResult.error.message;
    if (!aResult.error.detail.isEmpty()) {
        if (!record.error.isEmpty()) record.error += QStringLiteral(": ");
        record.error += aResult.error.detail;
    }
    record.destinationId = aSpec.target.id;
    record.destinationLabel = aDestinationLabel;
    record.time = QDateTime::currentDateTime();
    record.logPath = aResult.logPath.isEmpty() ? aSpec.logPath : aResult.logPath;
    if (!aResult.files.isEmpty()) {
        record.path = aResult.files.first().path;
        record.bytes = 0;
        record.frames = 0;
        for (const auto& file : aResult.files) {
            record.bytes += file.bytes;
            record.frames += file.frames;
        }
    } else {
        // A cancelled or failed job has no committed file. The row still says
        // WHERE it would have gone, which is what a reader needs to check the old
        // file is untouched.
        record.path = aSpec.output.path;
    }
    record.durationSeconds = aResult.durationSeconds;
    addRecord(record);
}

void ExportHistoryModel::addRecord(const ExportRecord& aRecord) {
    beginInsertRows(QModelIndex(), 0, 0);
    mRecords.prepend(aRecord);
    endInsertRows();
    bool trimmed = false;
    if (mRecords.size() > kMaxRecords) {
        beginRemoveRows(QModelIndex(), kMaxRecords, mRecords.size() - 1);
        while (mRecords.size() > kMaxRecords) mRecords.removeLast();
        endRemoveRows();
        trimmed = true;
    }
    emit countChanged();
    save();
    if (!trimmed || !mRecords.isEmpty()) emit recordAdded(mRecords.first());
}

void ExportHistoryModel::removeAt(int aIndex) {
    if (aIndex < 0 || aIndex >= mRecords.size()) return;
    beginRemoveRows(QModelIndex(), aIndex, aIndex);
    mRecords.removeAt(aIndex);
    endRemoveRows();
    emit countChanged();
    save();
}

void ExportHistoryModel::clear() {
    if (mRecords.isEmpty()) return;
    beginResetModel();
    mRecords.clear();
    endResetModel();
    emit countChanged();
    save();
}

QString ExportHistoryModel::destinationIdAt(int aIndex) const {
    if (aIndex < 0 || aIndex >= mRecords.size()) return QString();
    return mRecords.at(aIndex).destinationId;
}

void ExportHistoryModel::openLogAt(int aIndex) const {
    if (aIndex < 0 || aIndex >= mRecords.size()) return;
    const QString path = mRecords.at(aIndex).logPath;
    if (path.isEmpty()) return;
    if (QFileInfo::exists(path)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        return;
    }
    const QString folder = QFileInfo(path).absolutePath();
    if (QFileInfo(folder).isDir()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    }
}

} // namespace gui
