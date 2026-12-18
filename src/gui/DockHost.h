#ifndef GUI_DOCKHOST_H
#define GUI_DOCKHOST_H

#include "gui/DockLayout.h"
#include "gui/LocaleParam.h"

#include <QByteArray>
#include <QHash>
#include <QPointer>
#include <QWidget>

namespace gui {

class DockDragOverlay;
class DockFloatWindow;
class DockHostQuickWidget;
class QmlTheme;

/**
 * The window's dock area: a QML dock scene over the native panel surfaces.
 *
 * The layering is the design (see docs/design/ui/docking.md):
 *
 *  - DockLayout is the model: a split/group tree, the tab drag, sashes and the
 *    persisted form. It computes every rectangle; nothing here re-derives one.
 *  - The native panel surfaces (the canvas, Tools, Properties + the command
 *    log, Exports and the Widgets Animation panel) are children of this widget,
 *    positioned from DockLayout's content rectangles. They stay native because
 *    they are native: the canvas is a QOpenGLWidget, the Animation panel is the
 *    Canvas Painter timeline, and the other panels are QQuickWidgets already.
 *  - One QQuickWidget above them draws the dock chrome (32px tab strips, 1px
 *    sashes and the drag ghost/preview). Its WIDGET MASK is the set of chrome
 *    rectangles, so the static content area is not covered at all - a masked
 *    child is hit-tested only inside its mask, so panel input is untouched.
 *    During a drag the mask grows to include the ghost and the drop preview,
 *    which is how QML draws over a native panel without a translucent layer.
 *
 * A floating panel is the same content widget reparented into a frameless tool
 * window with its own QML title bar. Docking it back reparents it here.
 */
class DockHost: public QWidget {
    Q_OBJECT
public:
    DockHost(const LocaleParam& aLocale, QWidget* aParent = nullptr);
    ~DockHost() override;

    /// Registers a panel and takes ownership of its content widget. The panel
    /// exists in the model immediately; buildDefaultLayout() places the
    /// registered ones.
    void registerPanel(const DockPanelSpec& aSpec, QWidget* aContent);
    /// Places the default window: Tools | (Canvas / Animation) | Properties+Exports.
    void buildDefaultLayout();

    DockLayout* layout() const { return mLayout; }
    QWidget* content(const QString& aPanelId) const;

    bool panelVisible(const QString& aPanelId) const;
    bool areaChecked(int aArea) const;
    bool areaAvailable(int aArea) const;
    void toggleArea(int aArea);
    void togglePanel(const QString& aPanelId);
    void showPanel(const QString& aPanelId);
    void closePanel(const QString& aPanelId);
    void floatPanel(const QString& aPanelId);
    void dockPanel(const QString& aPanelId);
    void refreshTheme();

    /// The persisted form: a compact JSON document of DockLayout's state with
    /// every floating window's CURRENT geometry folded in.
    QByteArray saveState() const;
    /// Restores a document from saveState(). A rejected document leaves the
    /// default layout running and returns false.
    bool restoreState(const QByteArray& aState);

    /// For QML: a tab's tooltip/accessible text and the floating frame's move
    /// gesture both need the host, not the model.
    Q_INVOKABLE void focusPanel(const QString& aPanelId);

    // The window used to take its opening size from the QDockWidgets' hints.
    // The host states the design's working size itself, so a QMainWindow with no
    // saved geometry (or a session without a window manager) still opens at a
    // usable size instead of its central widget's zero hint.
    QSize sizeHint() const override { return QSize(1280, 800); }
    QSize minimumSizeHint() const override { return QSize(480, 320); }

signals:
    /// A panel's shown/hidden state or the slot structure changed; the window
    /// re-reads the Panels menu and the header's three slot buttons.
    void panelVisibilityChanged();
    /// The floating set changed (a tool window opened or closed).
    void floatingChanged(const QString& aPanelId, bool aFloating);

protected:
    void resizeEvent(QResizeEvent* aEvent) override;
    void paintEvent(QPaintEvent* aEvent) override;
    bool eventFilter(QObject* aWatched, QEvent* aEvent) override;

private:
    friend class DockFloatWindow;
    friend class DockDragOverlay;
    struct Entry {
        DockPanelSpec spec;
        QWidget* content = nullptr;
    };

    void applyGeometry();
    void updateChromeMask();
    void ensureFloatWindow(const QString& aPanelId);
    void removeFloatWindow(const QString& aPanelId);
    void onLayoutChanged();
    void onFloatingChanged(const QString& aPanelId, bool aFloating);
    QWidget* focusTargetFor(QWidget* aContent) const;
    DockSashItem* sashAt(const QPoint& aLocal) const;
    void setSashCursor(DockSashItem* aSash);

    LocaleParam mLocale;
    DockLayout* mLayout = nullptr;
    DockHostQuickWidget* mChrome = nullptr;
    DockDragOverlay* mDragOverlay = nullptr;
    QmlTheme* mTheme = nullptr;
    QHash<QString, Entry> mEntries;
    QHash<QString, DockFloatWindow*> mFloats;
    bool mApplying = false;
    QPointer<DockSashItem> mSashDrag;
    bool mSashCursor = false;
};

} // namespace gui

#endif // GUI_DOCKHOST_H
