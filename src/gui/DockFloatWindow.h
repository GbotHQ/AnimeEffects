#ifndef GUI_DOCKFLOATWINDOW_H
#define GUI_DOCKFLOATWINDOW_H

#include <QString>
#include <QWidget>

#include "gui/LocaleParam.h"

class QQuickWidget;

namespace gui {

class QmlTheme;

/**
 * The window a floating panel lives in.
 *
 * A plain frameless QWidget, not a QDockWidget: it owns the panel content
 * between a 6px border and a QML title bar (qml/DockFloatBar.qml). Dragging the
 * bar asks the compositor to move the window; the border band asks it to
 * resize, the same protocol DockPanel used before the QML dock. The title bar
 * carries Dock and Close, both keyboard-reachable with accessible names.
 *
 * This is deliberately NOT part of the docking layout: a floating panel is out
 * of the tree, and docking it back is a model operation (DockLayout::dockPanel).
 */
class DockFloatWindow: public QWidget {
    Q_OBJECT
    Q_PROPERTY(QString title READ title CONSTANT)
    Q_PROPERTY(QString panelId READ panelId CONSTANT)
public:
    DockFloatWindow(const QString& aPanelId, const QString& aTitle, QWidget* aContent,
                    const LocaleParam& aLocale, QWidget* aParent);
    ~DockFloatWindow() override;

    QString title() const { return mTitle; }
    QString panelId() const { return mPanelId; }

    /// Reparents the content OUT of the window (docking back) and returns it.
    QWidget* takeContent();
    void applyGeometry(const QRect& aGeometry);
    QRect globalGeometry() const { return QRect(pos(), size()); }
    void setCurrentGeometry(const QRect& aGeometry);

    Q_INVOKABLE void dockBack();
    Q_INVOKABLE void closePanel();
    Q_INVOKABLE void startMove();

    /// Re-reads the palette for the title bar (see QmlTheme::refresh).
    void refreshTheme();

signals:
    void geometryEdited(const QRect& aGeometry);
    void dockRequested();
    void closeRequested();

protected:
    void paintEvent(QPaintEvent* aEvent) override;
    void mousePressEvent(QMouseEvent* aEvent) override;
    void mouseMoveEvent(QMouseEvent* aEvent) override;
    void closeEvent(QCloseEvent* aEvent) override;
    void moveEvent(QMoveEvent* aEvent) override;
    void resizeEvent(QResizeEvent* aEvent) override;

private:
    Qt::Edges edgesAt(const QPoint& aPosition) const;
    static Qt::CursorShape cursorFor(Qt::Edges aEdges);

    QString mPanelId;
    QString mTitle;
    QQuickWidget* mBar = nullptr;
    QWidget* mContentHost = nullptr;
    QWidget* mContent = nullptr;
    QmlTheme* mTheme = nullptr;
    bool mReady = false;
};

} // namespace gui

#endif // GUI_DOCKFLOATWINDOW_H
