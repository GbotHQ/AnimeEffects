#ifndef GUI_EXPORTDIALOG_H
#define GUI_EXPORTDIALOG_H

#include <QDialog>
#include <QVector>

#include "gui/export/ExportFormModel.h"
#include "media/AudioMixer.h"

class QOpenGLContext;
class QQuickWidget;
class QResizeEvent;
class QShowEvent;
class QTimer;

namespace core {
class Project;
}

namespace gui {

class DestinationListModel;
class ExportHistoryModel;
class ExportJobController;
class ExportPreview;
class ExportQueueModel;
class ExportQueue;
class QmlTheme;

// The one export window, as a native framed dialog hosting qml/ExportDialog.qml.
//
// This shell is deliberately thin: the window, the Qt Quick host, the platform
// file/palette choosers (which a scene cannot open by itself) and the preference
// write on close. Everything the window DECIDES is in the models beside it:
//
//   gui::ExportFormModel       the spec, the plan, the summary, the validation
//   gui::DestinationListModel  the destination page
//   gui::ExportJobController   start/cancel/progress/result
//
// The queue and the history are shared with the rest of the application: one
// export runs at a time, and the Exports panel shows the same record this
// window writes. Closing this window leaves the queue running in the
// background; a running job renders its own frozen in-memory clone, so the live
// document is safe to edit as soon as the window returns.
class ExportDialog : public QDialog {
    Q_OBJECT
public:
    enum class StartPage {
        Destination, // the destination page (File > Export project as…)
        Settings,    // the settings page for the remembered destination
        Quick,       // start immediately with the remembered spec, show progress
    };

    struct Init {
        ExportFormModel::Init form;
        QVector<media::AudioMixer::Track> audioTracks;
        // The per-project settings key ("<file name>" or "untitled").
        QString projectKey;
        StartPage page = StartPage::Destination;
        // Deprecated compatibility field: previews and exports use independent
        // offscreen contexts over frozen in-memory documents now.
        QOpenGLContext* shareContext = nullptr;
    };

    ExportDialog(core::Project* aProject, ExportQueue* aQueue, ExportHistoryModel* aHistory,
                 const Init& aInit, QWidget* aParent = nullptr);
    ~ExportDialog() override;

    ExportFormModel* formModel() const { return mForm; }
    DestinationListModel* destinations() const { return mDestinations; }
    ExportJobController* controller() const { return mJob; }

signals:
    // One line for the main window's status bar; the result page is the full
    // answer and stays until the user closes it.
    void exportFinished(bool aOk, const QString& aMessage);

protected:
    // A Qt Quick scene only has ACTIVE focus inside an ACTIVE window, and the
    // destination page asks for the search field at construction - before this
    // window exists on screen. Claim the activation on every show, or the field
    // opens without a caret and every keystroke is lost (the same rule the
    // destination picker carried).
    void showEvent(QShowEvent* aEvent) override;
    // A window that cannot composite alpha still gets the card's shape: its
    // margin is cut away by a 1-bit window region (the same fallback the app's
    // popups use). Re-applied on every resize.
    void resizeEvent(QResizeEvent* aEvent) override;

public:
    // Every close saves the window's size and the form's preferences, and
    // leaves pending/running queue jobs in the application queue.
    void done(int aResult) override;

private slots:
    void browseOutput();
    void choosePalette();
    // Preset files: the scene asks for a chooser, the host opens the platform
    // one, and the model reads/writes the portable JSON (see ExportFormModel's
    // exportPresetToPath/importPresetFromPath).
    void importPresetFile();
    void exportPresetFile();
    // The scene's pages size to their CONTENT: a result page with three lines
    // must not sit inside a 520px card (the "airy result" defect). The scene
    // asks for the body it needs; the window keeps the user's width and only
    // its height moves.
    void requestPageBodyHeight(int aPixels);
    // Back to a page the user sizes themselves (destination/settings): restore
    // the height they last chose, not the last page's content height.
    void restoreWorkingHeight();

private:
    core::Project* mProject = nullptr;
    ExportQueue* mQueue = nullptr;
    ExportHistoryModel* mHistory = nullptr;
    ExportFormModel* mForm = nullptr;
    DestinationListModel* mDestinations = nullptr;
    ExportJobController* mJob = nullptr;
    ExportQueueModel* mQueueModel = nullptr;
    ExportPreview* mPreview = nullptr;
    QTimer* mPreviewTimer = nullptr;
    QmlTheme* mTheme = nullptr;
    QQuickWidget* mQuick = nullptr;
    Init mInit;
    bool mTransparentCard = true;
    // The height the user chose on a working page. Programmatic auto-heights do
    // not touch it, so leaving a result page returns to the user's size.
    QSize mWorkingSize;
    bool mAutoResizing = false;

    void applyCardMask();
};

} // namespace gui

#endif // GUI_EXPORTDIALOG_H
