#ifndef GUI_MAINWINDOW_H
#define GUI_MAINWINDOW_H

#include <QMainWindow>
#include <QKeyEvent>
#include <QFileInfo>
#include <QSettings>
#include <QScopedPointer>
#include <QTimer>
#include <functional>
#include "ctrl/System.h"
#include "gui/DockArea.h"
#include "gui/MainMenuBar.h"
#include "gui/MainDisplayWidget.h"
#include "gui/MainViewSetting.h"
#include "gui/MainDisplayStyle.h"
#include "gui/TargetWidget.h"
#include "gui/PropertyWidget.h"
#include "gui/ToolWidget.h"
#include "gui/RigWidget.h"
#include "gui/DriverHolder.h"
#include "gui/GUIResources.h"
#include "gui/ViaPoint.h"
#include "gui/ProjectTabBar.h"
#include "gui/KeyCommandMap.h"
#include "gui/KeyCommandDelivery.h"
#include "gui/LocaleParam.h"
#include "gui/MouseSetting.h"
#include "qfilesystemwatcher.h"
#include "res/res_ResourceUpdater.h"

namespace gui {

class DockHost;
class ExportDialog;
class ExportHistoryModel;
class ExportQueue;
class ExportsWidget;
class AssetsWidget;
class HeaderBar;
class MenuCommand;
class CommandCatalogue;

class MainWindow: public QMainWindow {
    Q_OBJECT

public:
    MainWindow(ctrl::System& aSystem, GUIResources& aResources, LocaleParam  aLocaleParam);
    ~MainWindow();

    void showWithSettings();
    void saveCurrentSettings(int aResultCode);
    void testNewProject(const QString& aFilePath);
    void closeAllProjects();
    static QFileSystemWatcher* getWatcher();
    static void showInfoPopup(
        const QString& aTitle, const QString& aDetailText, const QString& aIcon, const QString& aDetailed = QStringLiteral("nullptr")
    );
    QTimer* autosaveTimer;
public slots:
    void autoSave();
    void onGeneralSettingsApplied();

public:
    void onNewProjectTriggered();
    void onOpenProjectTriggered();
    void onOpenRecentTriggered(QString aFileName);
    void onSaveProjectTriggered();
    void onSaveProjectAsTriggered();
    void onCloseProjectTriggered();
    void onTabSaveRequested(core::Project&);
    void onTabSaveAsRequested(core::Project&);
    void onTabCloseRequested(core::Project&);
    void onTabCloseOthersRequested(core::Project&);
    void onTabCloseAllRequested();
    void onTabCopyPathRequested(core::Project&);
    void onExportTriggered();
    // The one export window (gui::ExportDialog). aDestinationPage decides whether
    // it opens on the destination page or straight on the settings page; aQuick
    // runs the remembered export immediately (quick export / export again).
    // aDestinationId preselects a destination (empty = none).
    void openExportDialog(bool aDestinationPage, bool aQuick, const QString& aDestinationId);
    // "Quickly export as...": the remembered destination and settings, run through
    // the same window with no stop at the settings page.
    void onQuickExportTriggered();
    // Repeat the last export exactly, with no dialogs: the iteration loop. Export
    // is not a one-shot in this tool — an animator exports the same sticker a dozen
    // times while adjusting the art — and re-walking the menu, the destination and
    // the file dialog every time is the cost that made this worth having.
    void onExportAgainTriggered();
    void onPlayPauseTriggered();
    void onDockToggle();
    void onDisplacementTriggered(int frameDisplacement);
    void onMovementTriggered(const QString& frameMovement);
    void onUndoTriggered();
    void onLoopToggle();
    void onRedoTriggered();

private:
    virtual void keyPressEvent(QKeyEvent* aEvent) override;
    virtual void keyReleaseEvent(QKeyEvent* aEvent) override;
    virtual void closeEvent(QCloseEvent* aEvent) override;

    void resetProjectRefs(core::Project* aProject);
    // A successful load can still carry limitations (the importer's degraded
    // layers, a skeleton past the deformable bone cap). Show them once, in the
    // log and in a popup, on every entry point that opens a project.
    void announceLoadWarnings(const ctrl::System::LoadResult& aResult);
    bool processProjectSaving(core::Project& aProject, bool aRename = false, bool aSilent = false, bool aStopPlayback = true);
    void updateAutosaveState();
    void offerRecoveryCopies();
    void openRecoveryCopy(const QString& aFilePath);
    int confirmProjectClosing(const QVector<core::Project*>& aProjects);
    int confirmProjectClosing(const QString& aMessage);
    bool closeProjects(const QVector<core::Project*>& aProjects);
    void closeProjectTab(core::Project& aProject);
    void onProjectTabChanged(core::Project&);
    void onThemeUpdated(theme::Theme&);
    // ONE place for the viewport background's decision: the project's own override
    // when it has one, the theme's recessed canvas token (GUIResources::
    // viewportBackground()) otherwise. Called on project switch (resetProjectRefs),
    // on a theme change (onThemeUpdated) and after a project-attribute command (the
    // menu's onProjectAttributeUpdated fan-out), so the rule is written once.
    void applyViewportBackground();

    // The dock layout's own bookkeeping. The layout is DockLayout's; these two
    // keep the app's chrome (the Panels menu and the header's slot buttons) in
    // step with it.
    /// A slot button's request; the dock host performs the show/hide.
    void onDockSlotToggleRequested(int aArea);
    /// Reads the Panels commands and the slot buttons back from the dock.
    void updateLayoutButtons();

    // The colour that decision resolves to. applyViewportBackground() shows it in
    // the canvas; the export carries it too (the artifact's background when
    // transparency is off), so the two cannot disagree about what colour the
    // viewport is. The theme is a GUI concept, which is why it is resolved here
    // and handed to ctrl::/media:: as a plain QColor.
    QColor effectiveViewportBackground() const;

    bool onStartup = true;
    bool themeChangeWarned = false;
    bool exporting = false;
    // The one export window (gui::ExportDialog), held only while it is open.
    QPointer<ExportDialog> mExportDialog;
    // One export at a time, and one record of what was written, shared by the
    // window and the Exports panel. Owned by the window (QObject parent).
    ExportQueue* mExportQueue = nullptr;
    ExportHistoryModel* mExportHistory = nullptr;
    // The Exports panel: the record of what was written, and the way to repeat an
    // export from it. Tabbed with Properties on the right.
    ExportsWidget* mExportsWidget = nullptr;


    ctrl::System& mSystem;
    GUIResources& mGUIResources;
    ViaPoint mViaPoint;
    // The IniFormat settings file [keybindings] has always lived in, and (since step A5)
    // the one command-core's BindingStore writes [commands] to. Declared BEFORE the map
    // and the catalogue so it outlives them: the store holds a pointer to it.
    QScopedPointer<QSettings> mKeyBindingSettings;
    QScopedPointer<KeyCommandMap> mKeyCommandMap;
    // The catalogue command-core reads, built from mKeyCommandMap's table: the
    // defaults, the kebab ids and the rename the stored bindings need (step A1), plus
    // the registry and the dispatcher a key is resolved through (step A2).
    QScopedPointer<CommandCatalogue> mCommandCatalogue;
    // THE KEY PATH. It replaces KeyCommandInvoker and must be built after every panel
    // has registered its listeners: its constructor subscribes one handler per command
    // to the catalogue's registry. Declared after the catalogue and the map, so it is
    // destroyed before them (the subscribers call into the map's listeners).
    QScopedPointer<KeyCommandDelivery> mKeyCommandDelivery;
    MouseSetting mMouseSetting;
    MainMenuBar* mMainMenuBar;
    MainViewSetting mMainViewSetting;
    QScopedPointer<MainDisplayStyle> mMainDisplayStyle;
    MainDisplayWidget* mMainDisplay;
    ProjectTabBar* mProjectTabBar;
    QVector<core::Project*> mProjects;
    TargetWidget* mTarget;
    PropertyWidget* mProperty;
    /// One entry per layout toggle: the slot it stands for, its glyph and the
    /// slot's translated name. The button itself is QML (qml/HeaderBar.qml); the
    /// window only feeds the slot model and performs the toggle.
    struct LayoutSlot {
        int area; ///< gui::DockArea's value
        QString glyph;
        QString name;
    };
    QVector<LayoutSlot> mLayoutSlots;
    HeaderBar* mHeaderBar = nullptr;
    /// The Panels menu's five toggles, paired with the dock each one shows or
    /// hides. The commands are created once, after the docks; updateLayoutButtons
    /// reads the docks' visibility back into them.
    struct PanelToggle {
        QString id;
        MenuCommand* command;
    };
    QVector<PanelToggle> mPanelToggles;

    /// The dock area: the QML layout model and the native panel surfaces seated
    /// in it. The window's central widget.
    DockHost* mDockHost = nullptr;
    /// The Properties pane (PropertyWidget + the command log), kept for the
    /// panel-internal stylesheet and the theme refresh.
    QWidget* mPropertyPane = nullptr;
    ToolWidget* mTool;
    RigWidget* mRigWidget = nullptr;
    AssetsWidget* mAssetsWidget;
    QScopedPointer<DriverHolder> mDriverHolder;
    core::Project* mCurrent;
    LocaleParam mLocaleParam;
    void onMoveFrameTriggered(bool moveRight);
};

} // namespace gui

#endif // GUI_MAINWINDOW_H
