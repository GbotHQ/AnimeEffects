#ifndef GUI_EXPORT_EXPORTHISTORYMODEL_H
#define GUI_EXPORT_EXPORTHISTORYMODEL_H

#include <QAbstractListModel>
#include <QDateTime>
#include <QList>
#include <QString>

namespace ctrl {
namespace exporting {
struct ExportResult;
struct ExportSpec;
} // namespace exporting
} // namespace ctrl

class QSettings;

namespace gui {

// One completed export, as the Exports panel and the result page state it.
struct ExportRecord {
    QString path;
    qint64 bytes = 0;
    double durationSeconds = 0.0;
    int frames = 0;
    QString destinationId;
    QString destinationLabel;
    // "ok" / "canceled" / "failed" - the engine's three states, not a boolean.
    QString status;
    QString error;
    QDateTime time;
    QString logPath;

    bool ok() const { return status == QLatin1String("ok"); }
};

// The record of what this application has written: one row per export, most
// recent first, persisted as JSON under the app's data directory and capped at
// 50 entries.
//
// The model NEVER deletes the files it records. A history entry whose file has
// gone is still a true statement of what happened; the row says the file is
// missing rather than pretending the export did not.
class ExportHistoryModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
public:
    enum Role {
        PathRole = Qt::UserRole + 1,
        NameRole,
        BytesRole,
        BytesTextRole,
        DurationRole,
        DurationTextRole,
        FramesRole,
        DestinationIdRole,
        DestinationLabelRole,
        StatusRole,
        TimeRole,
        TimeTextRole,
        ErrorRole,
        ExistsRole,
        LogPathRole,
    };

    explicit ExportHistoryModel(QObject* aParent = nullptr);

    int rowCount(const QModelIndex& aParent = QModelIndex()) const override;
    QVariant data(const QModelIndex& aIndex, int aRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return mRecords.size(); }
    const QList<ExportRecord>& records() const { return mRecords; }

    // The JSON file. Default: <AppDataLocation>/export-history.json. Settable so a
    // test writes to a temporary directory.
    QString storagePath() const { return mStoragePath; }
    void setStoragePath(const QString& aPath);

    void load();
    void save() const;

    // Add a finished job. `aSpec` supplies the destination and the log path when
    // the result has no file (a cancel or a failure).
    void addResult(const ctrl::exporting::ExportResult& aResult,
                   const ctrl::exporting::ExportSpec& aSpec, const QString& aDestinationLabel);
    void addRecord(const ExportRecord& aRecord);

    Q_INVOKABLE void removeAt(int aIndex);
    Q_INVOKABLE void clear();

    // The destination a record was exported with, for "Export again".
    Q_INVOKABLE QString destinationIdAt(int aIndex) const;
    // Open the record's log in the desktop's own viewer; when the log has been
    // removed, open its folder so the row is still actionable.
    Q_INVOKABLE void openLogAt(int aIndex) const;

signals:
    void countChanged();
    void recordAdded(const gui::ExportRecord& aRecord);

private:
    QList<ExportRecord> mRecords;
    QString mStoragePath;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTHISTORYMODEL_H
