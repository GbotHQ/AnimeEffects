#include "gui/DockFloatWindow.h"

#include "gui/DockMetrics.h"
#include "gui/DockQml.h"
#include "gui/QmlHost.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Colors.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

namespace gui {

namespace {
/// The grab band inside the window edge. The layout keeps this much around the
/// content, so a press in it reaches the window (and never a panel control).
constexpr int kFrame = 6;
/// The QML title bar; the same row height the dock's own tab strip uses.
constexpr int kBarHeight = dockMetrics::kTabStripHeight;
} // namespace

DockFloatWindow::DockFloatWindow(const QString& aPanelId, const QString& aTitle,
                                 QWidget* aContent, const LocaleParam& aLocale,
                                 QWidget* aParent):
    QWidget(aParent),
    mPanelId(aPanelId),
    mTitle(aTitle),
    mTheme(new QmlTheme(this)) {
    setObjectName(QStringLiteral("dockFloatWindow"));
    // The QML row is the visible title; the window title is what the WM and
    // assistive technology read for the tool window itself.
    setWindowTitle(mTitle);
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setFocusPolicy(Qt::NoFocus);

    mBar = new QQuickWidget(this);
    mBar->setResizeMode(QQuickWidget::SizeRootObjectToView);
    mBar->setClearColor(theme::Colors::current().base);
    mBar->setFixedHeight(kBarHeight);
    mBar->setFocusPolicy(Qt::NoFocus);
    mBar->rootContext()->setContextProperty(QStringLiteral("floatWindow"), this);
    mBar->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
    mBar->rootContext()->setContextProperty(QStringLiteral("uiFont"), qmlUiFont(aLocale));
    mBar->setSource(dockQmlUrl("DockFloatBar.qml"));
    connect(mBar, &QQuickWidget::statusChanged, this, [this](QQuickWidget::Status aStatus) {
        if (aStatus != QQuickWidget::Error) return;
        for (const QQmlError& error : mBar->errors())
            qWarning().noquote() << error.toString();
    });

    mContentHost = new QWidget(this);
    mContentHost->setFocusPolicy(Qt::NoFocus);
    auto* hostLayout = new QVBoxLayout(mContentHost);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    mContent = aContent;
    if (mContent) {
        mContent->setParent(mContentHost);
        hostLayout->addWidget(mContent);
        mContent->show();
    }

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(kFrame, kFrame, kFrame, kFrame);
    layout->setSpacing(0);
    layout->addWidget(mBar);
    layout->addWidget(mContentHost, 1);
}

DockFloatWindow::~DockFloatWindow() {
    // The scene binds to this window; tear it down while the context objects
    // (this, the theme) are still alive.
    delete mBar;
    mBar = nullptr;
}

QWidget* DockFloatWindow::takeContent() {
    QWidget* content = mContent;
    mContent = nullptr;
    if (content && mContentHost) {
        mContentHost->layout()->removeWidget(content);
        content->setParent(nullptr);
    }
    return content;
}

void DockFloatWindow::applyGeometry(const QRect& aGeometry) {
    mReady = false;
    setGeometry(aGeometry);
    mReady = true;
}

void DockFloatWindow::setCurrentGeometry(const QRect& aGeometry) {
    applyGeometry(aGeometry);
}

void DockFloatWindow::dockBack() {
    emit dockRequested();
}

void DockFloatWindow::closePanel() {
    emit closeRequested();
}

void DockFloatWindow::refreshTheme() {
    if (mTheme)
        mTheme->refresh();
    if (mBar)
        mBar->setClearColor(theme::Colors::current().base);
    update();
}

void DockFloatWindow::startMove() {
    if (QWindow* window = windowHandle())
        window->startSystemMove();
}

void DockFloatWindow::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    const theme::Colors colors = theme::Colors::current();
    painter.fillRect(rect(), colors.base);
    painter.setPen(colors.hairline);
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
}

Qt::Edges DockFloatWindow::edgesAt(const QPoint& aPosition) const {
    Qt::Edges edges;
    if (aPosition.x() < kFrame)
        edges |= Qt::LeftEdge;
    if (aPosition.x() >= width() - kFrame)
        edges |= Qt::RightEdge;
    if (aPosition.y() < kFrame)
        edges |= Qt::TopEdge;
    if (aPosition.y() >= height() - kFrame)
        edges |= Qt::BottomEdge;
    return edges;
}

Qt::CursorShape DockFloatWindow::cursorFor(Qt::Edges aEdges) {
    const bool top = aEdges & Qt::TopEdge;
    const bool bottom = aEdges & Qt::BottomEdge;
    const bool left = aEdges & Qt::LeftEdge;
    const bool right = aEdges & Qt::RightEdge;
    if ((top && left) || (bottom && right))
        return Qt::SizeFDiagCursor;
    if ((top && right) || (bottom && left))
        return Qt::SizeBDiagCursor;
    if (top || bottom)
        return Qt::SizeVerCursor;
    if (left || right)
        return Qt::SizeHorCursor;
    return Qt::ArrowCursor;
}

void DockFloatWindow::mousePressEvent(QMouseEvent* aEvent) {
    if (aEvent->button() == Qt::LeftButton) {
        const Qt::Edges edges = edgesAt(aEvent->position().toPoint());
        if (edges != Qt::Edges() && windowHandle() && windowHandle()->startSystemResize(edges)) {
            aEvent->accept();
            return;
        }
    }
    QWidget::mousePressEvent(aEvent);
}

void DockFloatWindow::mouseMoveEvent(QMouseEvent* aEvent) {
    const Qt::Edges edges = edgesAt(aEvent->position().toPoint());
    setCursor(cursorFor(edges));
    QWidget::mouseMoveEvent(aEvent);
}

void DockFloatWindow::closeEvent(QCloseEvent* aEvent) {
    // The dock owns the panel's state: a window close is the same user action
    // as the title bar's Close, and the host closes the floating panel then
    // deletes this window. Refusing the event here would leave an empty frame.
    aEvent->ignore();
    emit closeRequested();
}

void DockFloatWindow::moveEvent(QMoveEvent* aEvent) {
    QWidget::moveEvent(aEvent);
    if (mReady)
        emit geometryEdited(globalGeometry());
}

void DockFloatWindow::resizeEvent(QResizeEvent* aEvent) {
    QWidget::resizeEvent(aEvent);
    if (mReady)
        emit geometryEdited(globalGeometry());
}

} // namespace gui
