#ifndef GUI_EXPORTSWIDGET_H
#define GUI_EXPORTSWIDGET_H

#include <QWidget>

namespace gui {

class ExportHistoryModel;
class ExportQueue;
class LocaleParam;
class QmlTheme;
} // namespace gui

class QQuickWidget;

namespace gui {

// The Exports dock's page: the record of what this application has written.
//
// The scene (qml/ExportsPanel.qml) owns the rows and the ink; the model owns the
// records, their persistence and their JSON file. This class is the host - the
// same split the Tools and Properties docks use - and the one thing a scene
// cannot do itself: asking the window to export again through the same engine.
class ExportsWidget : public QWidget {
    Q_OBJECT
public:
    ExportsWidget(ExportHistoryModel& aHistory, ExportQueue& aQueue, const LocaleParam& aLocale,
                  QWidget* aParent);
    ~ExportsWidget() override;

    void refreshTheme();

signals:
    // "Export again" on a record: the window opens the export dialog in quick mode
    // with that record's destination.
    void exportAgainRequested(const QString& aDestinationId);

private:
    ExportHistoryModel* mHistory;
    ExportQueue* mQueue;
    QmlTheme* mTheme;
    QQuickWidget* mQuick;
};

} // namespace gui

#endif // GUI_EXPORTSWIDGET_H
