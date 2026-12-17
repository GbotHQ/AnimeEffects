#ifndef GUI_EXPORT_EXPORTQUEUEMODEL_H
#define GUI_EXPORT_EXPORTQUEUEMODEL_H

#include <QAbstractListModel>

namespace gui {

class ExportQueue;

// The export window's view of the SHARED queue: one row per job, with the state
// a person needs (waiting / running / done / canceled / failed), its own
// progress, and the three actions that apply to it (cancel, remove, retry).
//
// This is a model rather than a copy of the queue's state: the row actions call
// ExportQueue directly, so the window and the Exports dock can never act on
// different lists. The row set only changes when the queue's set changes; a
// progress update touches the running row's dataChanged.
class ExportQueueModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    // "2 waiting, 1 running" — the queue page's footer line, derived from the
    // same rows the list shows.
    Q_PROPERTY(QString summary READ summary NOTIFY summaryChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    // Rows that have not finished (running or waiting).
    Q_PROPERTY(int unfinishedCount READ unfinishedCount NOTIFY summaryChanged)
    // Whether the explicit "Clear finished" action has rows to drop.
    Q_PROPERTY(bool hasFinished READ hasFinished NOTIFY summaryChanged)

public:
    enum Role {
        LabelRole = Qt::UserRole + 1,
        StatusRole,     // "waiting", "running", "done", "canceled", "failed"
        StatusTextRole, // the translated word beside the label
        DetailRole,     // the file, and the result's size when it has one
        ProgressRole,   // 0..1 while running, -1 otherwise
        CanCancelRole,
        CanRemoveRole,
        CanRetryRole,
        CanRevealRole,
        CanMoveUpRole,
        CanMoveDownRole,
        IndexRole,
    };

    explicit ExportQueueModel(ExportQueue* aQueue, QObject* aParent = nullptr);

    int rowCount(const QModelIndex& aParent = QModelIndex()) const override;
    QVariant data(const QModelIndex& aIndex, int aRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString summary() const;
    int unfinishedCount() const;
    bool hasFinished() const;

    Q_INVOKABLE void cancelAt(int aRow);
    Q_INVOKABLE void removeAt(int aRow);
    Q_INVOKABLE void retryAt(int aRow);
    // Open the folder the finished row's file is in. A queue that leaves the
    // user to find five outputs by hand is not a handoff.
    Q_INVOKABLE void revealAt(int aRow);
    Q_INVOKABLE void moveUpAt(int aRow);
    Q_INVOKABLE void moveDownAt(int aRow);
    // The drag path: one move for a whole drag, validated by the queue.
    Q_INVOKABLE void moveTo(int aFrom, int aTo);
    Q_INVOKABLE void clearFinished();
    Q_INVOKABLE void clearPending();

    bool paused() const;
    void setPaused(bool aPaused);

signals:
    void countChanged();
    void summaryChanged();
    void pausedChanged();

private:
    void refreshAll();
    void refreshRow(int aRow);
    void connectQueue();

    ExportQueue* mQueue = nullptr;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTQUEUEMODEL_H
