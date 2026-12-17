#ifndef GUI_EXPORTSWIDGET_H
#define GUI_EXPORTSWIDGET_H

#include <QWidget>

namespace gui {

class ExportHistoryModel;
class ExportQueue;
class ExportQueueModel;
class FileManagerReveal;
class LocaleParam;
class QmlTheme;
} // namespace gui

class QQuickWidget;

namespace gui {

// The Exports dock's page: the record of what this application has written.
//
// The scene (qml/ExportsPanel.qml) owns the rows and the ink; the model owns the
// records, their persistence and their JSON file. This class is the host - the
// same split the Tools and Properties docks use - and the two things a scene
// cannot do itself: asking the window to export again through the same engine,
// and revealing a written file in the desktop's file manager.
class ExportsWidget : public QWidget {
    Q_OBJECT
    // The dock's header verb is the window's own export command, so it is enabled
    // exactly when the menu's row is: a project is open. The scene reads this.
    Q_PROPERTY(bool hasProject READ hasProject WRITE setHasProject NOTIFY hasProjectChanged)
public:
    ExportsWidget(ExportHistoryModel& aHistory, ExportQueue& aQueue, const LocaleParam& aLocale,
                  QWidget* aParent);
    ~ExportsWidget() override;

    void refreshTheme();

    bool hasProject() const { return mHasProject; }
    void setHasProject(bool aHasProject);

signals:
    // "Export again" on a record: the window opens the export dialog in quick mode
    // with that record's destination.
    void exportAgainRequested(const QString& aDestinationId);
    // The header's export action: the window's File > Export project as, so the
    // dock has a way to make the first record it will list.
    void exportRequested();
    void hasProjectChanged();

private:
    ExportHistoryModel* mHistory;
    ExportQueue* mQueue;
    ExportQueueModel* mQueueModel = nullptr;
    FileManagerReveal* mReveal;
    QmlTheme* mTheme;
    QQuickWidget* mQuick;
    bool mHasProject = false;
};

} // namespace gui

#endif // GUI_EXPORTSWIDGET_H
