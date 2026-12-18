#include "gui/DockHost.h"

#include "gui/DockFloatWindow.h"
#include "gui/DockQml.h"
#include "gui/QmlHost.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Colors.h"

#include <QGuiApplication>
#include <QApplication>
#include <QCursor>
#include <QMouseEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPainter>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickWidget>
#include <QRegion>
#include <QResizeEvent>
#include <QSGRendererInterface>
#include <QScreen>
#include <QQuickWindow>
#include <QUrl>
#include <QVariantList>

namespace gui {

// The drag ghost and drop preview must paint OVER the panel surfaces. The QML
// chrome widget stays below them (an OpenGL QQuickWidget raised over the
// panels would composite its whole texture over native GL/QRhi surfaces and
// ignore its widget mask), so a small ordinary widget carries the transient
// drag ink above everything while the gesture is live.
class DockDragOverlay: public QWidget {
public:
    DockDragOverlay(const LocaleParam& aLocale, DockLayout* aLayout, QWidget* aParent):
        QWidget(aParent), mLocale(aLocale), mLayout(aLayout) {
        setObjectName(QStringLiteral("dockDragOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (!mLayout || !mLayout->dragActive())
            return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const theme::Colors& colors = theme::Colors::current();
        if (mLayout->dropValid() && mLayout->dropKind() != int(DockLayout::DropKind::Outside)
            && mLayout->dropWidth() > 0 && mLayout->dropHeight() > 0) {
            QColor fill = colors.accent;
            fill.setAlphaF(0.20f);
            painter.setPen(QPen(colors.accent, 2));
            painter.setBrush(fill);
            painter.drawRoundedRect(
                QRectF(mLayout->dropX(), mLayout->dropY(), mLayout->dropWidth(),
                       mLayout->dropHeight()),
                2, 2
            );
        }
        const int ghostWidth = 170;
        const int ghostHeight = 28;
        const int ghostX = std::min(mLayout->dragX() + 10, width() - ghostWidth - 2);
        const int ghostY = std::min(mLayout->dragY() + 10, height() - ghostHeight - 2);
        const QRectF ghost(ghostX, ghostY, ghostWidth, ghostHeight);
        QColor body = colors.floaterBody;
        body.setAlphaF(0.94f);
        painter.setPen(QPen(mLayout->dropKind() == int(DockLayout::DropKind::Outside)
                                ? colors.accent : colors.floaterEdge, 1));
        painter.setBrush(body);
        painter.drawRoundedRect(ghost, 4, 4);
        QFont bodyFont = qmlUiFont(mLocale);
        painter.setFont(bodyFont);
        painter.setPen(colors.text);
        const QRectF textRect = ghost.adjusted(10, 0, -10, 0);
        painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                         painter.fontMetrics().elidedText(mLayout->dragTitle(),
                                                          Qt::ElideRight, int(textRect.width())));
        if (mLayout->dropKind() == int(DockLayout::DropKind::Outside)) {
            QFont captionFont = bodyFont;
            if (captionFont.pointSizeF() > 0)
                captionFont.setPointSizeF(std::max(1.0, captionFont.pointSizeF() * 0.875));
            painter.setFont(captionFont);
            painter.setPen(colors.textMuted);
            painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignRight,
                             QCoreApplication::translate("AnimeEffects.Dialogs", "Float"));
        }
    }

private:
    LocaleParam mLocale;
    DockLayout* mLayout = nullptr;
};

/// The dock chrome widget: the ordinary key-forwarding host plus one rule of
/// its own. A focused QML control (a tab, a sash) consumes the keys it knows;
/// every other key must keep walking up to MainWindow, or the rebindable
/// command map dies whenever a tab has focus. KeyForwardingQuickWidget only
/// handles the "scene has no focus at all" half.
class DockHostQuickWidget: public KeyForwardingQuickWidget {
public:
    using KeyForwardingQuickWidget::KeyForwardingQuickWidget;

protected:
    void keyPressEvent(QKeyEvent* aEvent) override {
        KeyForwardingQuickWidget::keyPressEvent(aEvent);
        if (!aEvent->isAccepted())
            aEvent->ignore();
    }
    void keyReleaseEvent(QKeyEvent* aEvent) override {
        KeyForwardingQuickWidget::keyReleaseEvent(aEvent);
        if (!aEvent->isAccepted())
            aEvent->ignore();
    }
};

namespace {

QRect clampToScreen(const QRect& aRect) {
    QScreen* screen = QGuiApplication::screenAt(aRect.center());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return aRect;
    const QRect available = screen->availableGeometry();
    const QSize size(std::min(aRect.width(), available.width()),
                     std::min(aRect.height(), available.height()));
    const QPoint position(qBound(available.left(), aRect.x(),
                                 available.right() - size.width() + 1),
                          qBound(available.top(), aRect.y(),
                                 available.bottom() - size.height() + 1));
    return QRect(position, size);
}

} // namespace

DockHost::DockHost(const LocaleParam& aLocale, QWidget* aParent):
    QWidget(aParent),
    mLocale(aLocale),
    mLayout(new DockLayout(this)),
    mTheme(new QmlTheme(this)) {
    setObjectName(QStringLiteral("dockHost"));
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAttribute(Qt::WA_NoSystemBackground);

    mChrome = new DockHostQuickWidget(this);
    mChrome->setObjectName(QStringLiteral("dockChrome"));
    mChrome->setResizeMode(QQuickWidget::SizeRootObjectToView);
    mChrome->setClearColor(theme::Colors::current().base);
    mChrome->rootContext()->setContextProperty(QStringLiteral("dockLayout"), mLayout);
    mChrome->rootContext()->setContextProperty(QStringLiteral("dockHost"), this);
    mChrome->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
    mChrome->rootContext()->setContextProperty(QStringLiteral("uiFont"), qmlUiFont(mLocale));
    mChrome->setSource(dockQmlUrl("DockHost.qml"));
    connect(mChrome, &QQuickWidget::statusChanged, this, [this](QQuickWidget::Status aStatus) {
        if (aStatus != QQuickWidget::Error) return;
        for (const QQmlError& error : mChrome->errors())
            qWarning().noquote() << error.toString();
    });
    mDragOverlay = new DockDragOverlay(mLocale, mLayout, this);

    connect(mLayout, &DockLayout::layoutChanged, this, &DockHost::onLayoutChanged);
    connect(mLayout, &DockLayout::structureChanged, this, &DockHost::onLayoutChanged);
    connect(mLayout, &DockLayout::dragChanged, this, &DockHost::updateChromeMask);
    connect(mLayout, &DockLayout::dragPositionChanged, this, &DockHost::updateChromeMask);
    connect(mLayout, &DockLayout::dropChanged, this, &DockHost::updateChromeMask);
    connect(mLayout, &DockLayout::floatingChanged, this, &DockHost::onFloatingChanged);
    connect(mLayout, &DockLayout::panelStateChanged, this,
            [this](const QString&) { emit panelVisibilityChanged(); });
    connect(mLayout, &DockLayout::focusRequested, this, [this](const QString& aId) {
        if (QWidget* target = focusTargetFor(content(aId)))
            target->setFocus(Qt::OtherFocusReason);
    });

    // The seams straddle the panel edges, and the panel surfaces are native
    // children (the canvas is a QOpenGLWidget), which Qt stacks above every
    // non-native sibling. The chrome's mask can therefore reveal the seams but
    // cannot make them receive the press over a panel. Bridge the hit test at
    // the application level: a press inside a seam band is the seam's, wherever
    // the native window under the pointer happens to put it.
    qApp->installEventFilter(this);
}

DockHost::~DockHost() {
    if (qApp)
        qApp->removeEventFilter(this);
    setSashCursor(nullptr);
    // The chrome scene binds to the model and the theme; tear it down while
    // both are alive, as every QQuickWidget host here does.
    delete mChrome;
    mChrome = nullptr;
}

void DockHost::registerPanel(const DockPanelSpec& aSpec, QWidget* aContent) {
    if (!aContent)
        return;
    Entry entry;
    entry.spec = aSpec;
    entry.content = aContent;
    mEntries.insert(aSpec.id, entry);
    if (aContent->parentWidget() != this)
        aContent->setParent(this);
    aContent->hide();
    mLayout->registerPanel(aSpec);
}

void DockHost::buildDefaultLayout() {
    mLayout->setViewport(size());
    mLayout->buildDefaultLayout();
    applyGeometry();
    updateChromeMask();
}

QWidget* DockHost::content(const QString& aPanelId) const {
    auto it = mEntries.constFind(aPanelId);
    return it == mEntries.constEnd() ? nullptr : it->content;
}

bool DockHost::panelVisible(const QString& aPanelId) const {
    auto* item = mLayout->panel(aPanelId);
    if (!item || !item->isVisible())
        return false;
    // A background tab is open in the tree but NOT visible on screen; reporting
    // it visible made the Panels menu show every right-side tab checked, and made
    // its first click close the panel instead of bringing the tab forward.
    if (item->isFloating())
        return true;
    return mLayout->activePanel(mLayout->groupIdForPanel(aPanelId)) == aPanelId;
}

bool DockHost::areaChecked(int aArea) const {
    return mLayout->areaChecked(DockArea(aArea));
}

bool DockHost::areaAvailable(int aArea) const {
    return mLayout->areaAvailable(DockArea(aArea));
}

void DockHost::toggleArea(int aArea) {
    mLayout->toggleArea(aArea);
    emit panelVisibilityChanged();
}

void DockHost::togglePanel(const QString& aPanelId) {
    mLayout->togglePanel(aPanelId);
    emit panelVisibilityChanged();
}

void DockHost::showPanel(const QString& aPanelId) {
    mLayout->showPanel(aPanelId);
    emit panelVisibilityChanged();
}

void DockHost::closePanel(const QString& aPanelId) {
    mLayout->closePanel(aPanelId);
    emit panelVisibilityChanged();
}

void DockHost::floatPanel(const QString& aPanelId) {
    mLayout->floatPanel(aPanelId);
    emit panelVisibilityChanged();
}

void DockHost::dockPanel(const QString& aPanelId) {
    mLayout->dockPanel(aPanelId);
    emit panelVisibilityChanged();
}

void DockHost::focusPanel(const QString& aPanelId) {
    mLayout->focusPanel(aPanelId);
}

void DockHost::refreshTheme() {
    if (mTheme)
        mTheme->refresh();
    if (mChrome)
        mChrome->setClearColor(theme::Colors::current().base);
    if (mDragOverlay)
        mDragOverlay->update();
    // A floating panel's title row is chrome outside this widget's scene.
    for (DockFloatWindow* window : mFloats) {
        if (window)
            window->refreshTheme();
    }
    update();
}

QByteArray DockHost::saveState() const {
    for (auto it = mFloats.constBegin(); it != mFloats.constEnd(); ++it) {
        if (it.value())
            mLayout->setFloatGeometry(it.key(), it.value()->globalGeometry());
    }
    return QJsonDocument(mLayout->saveState()).toJson(QJsonDocument::Compact);
}

bool DockHost::restoreState(const QByteArray& aState) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(aState, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return false;
    QString why;
    if (!mLayout->restoreState(document.object(), &why)) {
        qWarning().noquote() << "dock layout: keeping the default:" << why;
        return false;
    }
    // A live float window owns its content widget. DockLayout::restoreState
    // clears the previous floating flags while it applies a document, without a
    // floatingChanged for each panel, so reconcile the windows here: remove the
    // ones the restored document no longer floats, and put the panels it does
    // float at their restored geometry (a fresh window when the host had none).
    const QStringList floatIds = mFloats.keys();
    for (const QString& id : floatIds) {
        DockPanelItem* item = mLayout->panel(id);
        if (!item || !item->isFloating())
            removeFloatWindow(id);
    }
    for (DockPanelItem* item : mLayout->panels()) {
        if (!item->isFloating())
            continue;
        if (auto* window = mFloats.value(item->id())) {
            const QRect geometry = clampToScreen(item->floatGeometry());
            window->applyGeometry(geometry);
            mLayout->setFloatGeometry(item->id(), geometry);
        } else {
            ensureFloatWindow(item->id());
        }
    }
    applyGeometry();
    updateChromeMask();
    emit panelVisibilityChanged();
    return true;
}

QWidget* DockHost::focusTargetFor(QWidget* aContent) const {
    if (!aContent)
        return nullptr;
    if (aContent->focusPolicy() != Qt::NoFocus)
        return aContent;
    if (auto* quick = aContent->findChild<QQuickWidget*>())
        return quick;
    return aContent;
}

void DockHost::resizeEvent(QResizeEvent* aEvent) {
    QWidget::resizeEvent(aEvent);
    if (mChrome) {
        mChrome->setGeometry(rect());
        mChrome->lower();
    }
    if (mLayout->viewport() != size()) {
        mLayout->setViewport(size());
    } else {
        applyGeometry();
        updateChromeMask();
    }
}

void DockHost::onLayoutChanged() {
    applyGeometry();
    updateChromeMask();
}

void DockHost::applyGeometry() {
    if (mApplying)
        return;
    mApplying = true;
    const QVariantList groups = mLayout->groups();
    for (const QVariant& value : groups) {
        auto* group = qobject_cast<DockGroupItem*>(value.value<QObject*>());
        if (!group)
            continue;
        const QRect contentRect = group->contentRect();
        const QString activeId = group->activeId();
        const QVariantList panels = group->panels();
        for (const QVariant& panelValue : panels) {
            auto* item = qobject_cast<DockPanelItem*>(panelValue.value<QObject*>());
            if (!item)
                continue;
            QWidget* widget = content(item->id());
            if (!widget || item->isFloating())
                continue;
            if (item->id() == activeId && group->visible() && !contentRect.isEmpty()) {
                widget->setGeometry(contentRect);
                widget->show();
            } else {
                widget->hide();
            }
        }
    }
    // Closed and floating panels have no group; their widgets are hidden here
    // and the floating window owns (and shows) the floating ones.
    for (auto it = mEntries.constBegin(); it != mEntries.constEnd(); ++it) {
        auto* item = mLayout->panel(it.key());
        if (!item || item->isFloating())
            continue;
        if (item->groupId().isEmpty())
            it->content->hide();
    }
    if (mChrome)
        mChrome->lower();
    mApplying = false;
}

void DockHost::updateChromeMask() {
    if (!mChrome)
        return;
    if (mDragOverlay) {
        if (mLayout->dragActive()) {
            mDragOverlay->setGeometry(rect());
            mDragOverlay->show();
            mDragOverlay->raise();
            mDragOverlay->update();
        } else {
            mDragOverlay->hide();
        }
    }
    QRegion region;
    for (const QVariant& value : mLayout->groups()) {
        auto* group = qobject_cast<DockGroupItem*>(value.value<QObject*>());
        if (!group || !group->chrome() || !group->visible())
            continue;
        if (group->width() > 0 && group->height() > 0 && group->tabStripHeight() > 0)
            region += QRect(group->x(), group->y(), group->width(),
                            std::min(group->tabStripHeight(), group->height()));
    }
    for (const QVariant& value : mLayout->sashes()) {
        auto* sash = qobject_cast<DockSashItem*>(value.value<QObject*>());
        if (!sash)
            continue;
        if (sash->width() > 0 && sash->height() > 0)
            region += QRect(sash->x(), sash->y(), sash->width(), sash->height());
    }
    if (mLayout->dragActive()) {
        const DockLayout::DropKind kind = DockLayout::DropKind(mLayout->dropKind());
        if (kind == DockLayout::DropKind::Tab || kind == DockLayout::DropKind::Split) {
            if (mLayout->dropWidth() > 0 && mLayout->dropHeight() > 0) {
                region += QRect(mLayout->dropX() - 2, mLayout->dropY() - 2,
                                mLayout->dropWidth() + 4, mLayout->dropHeight() + 4);
            }
        }
        // The drag ghost is a tab-sized pill at the pointer. Its width matches
        // DockHost.qml's own ghost (the mask is the only reason the two numbers
        // exist in C++; the QML keeps the visual). The QML clamps the pill
        // inside the scene near an edge, so the mask uses the same clamped
        // origin - a pointer rect alone would clip the ghost it is revealing.
        const int ghostWidth = 170;
        const int ghostHeight = 28;
        const int ghostX = std::min(mLayout->dragX() + 10, width() - ghostWidth - 2);
        const int ghostY = std::min(mLayout->dragY() + 10, height() - ghostHeight - 2);
        region += QRect(ghostX, ghostY, ghostWidth, ghostHeight);
    }
    region &= QRegion(rect());
    if (region.isEmpty()) {
        mChrome->hide();
        return;
    }
    mChrome->setMask(region);
    mChrome->show();
    mChrome->lower();
}

DockSashItem* DockHost::sashAt(const QPoint& aLocal) const {
    for (const QVariant& value : mLayout->sashes()) {
        auto* sash = qobject_cast<DockSashItem*>(value.value<QObject*>());
        if (!sash || sash->width() <= 0 || sash->height() <= 0)
            continue;
        if (QRect(sash->x(), sash->y(), sash->width(), sash->height()).contains(aLocal))
            return sash;
    }
    return nullptr;
}

void DockHost::setSashCursor(DockSashItem* aSash) {
    if (!aSash) {
        if (mSashCursor) {
            QGuiApplication::restoreOverrideCursor();
            mSashCursor = false;
        }
        return;
    }
    const QCursor cursor(aSash->vertical() ? Qt::SplitHCursor : Qt::SplitVCursor);
    if (mSashCursor) {
        const QCursor* current = QGuiApplication::overrideCursor();
        if (!current || current->shape() != cursor.shape())
            QGuiApplication::changeOverrideCursor(cursor);
    } else {
        QGuiApplication::setOverrideCursor(cursor);
        mSashCursor = true;
    }
}

bool DockHost::eventFilter(QObject* aWatched, QEvent* aEvent) {
    const QEvent::Type type = aEvent->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick
        && type != QEvent::MouseMove && type != QEvent::MouseButtonRelease
        && type != QEvent::Leave)
        return QWidget::eventFilter(aWatched, aEvent);

    auto* widget = qobject_cast<QWidget*>(aWatched);
    if (!widget || widget->window() != window())
        return QWidget::eventFilter(aWatched, aEvent);

    if (type == QEvent::Leave) {
        if (!rect().contains(mapFromGlobal(QCursor::pos())))
            setSashCursor(nullptr);
        return QWidget::eventFilter(aWatched, aEvent);
    }

    auto* mouse = static_cast<QMouseEvent*>(aEvent);
    const QPoint local = mapFromGlobal(mouse->globalPosition().toPoint());
    if (!rect().contains(local)) {
        setSashCursor(nullptr);
        return QWidget::eventFilter(aWatched, aEvent);
    }

    if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick) {
        if (mouse->button() != Qt::LeftButton)
            return QWidget::eventFilter(aWatched, aEvent);
        if (mLayout->dragActive())
            return QWidget::eventFilter(aWatched, aEvent);
        if (DockSashItem* sash = sashAt(local)) {
            mSashDrag = sash;
            setSashCursor(sash);
            sash->beginDrag(sash->vertical() ? local.x() : local.y());
            return true;
        }
        return QWidget::eventFilter(aWatched, aEvent);
    }

    if (mSashDrag) {
        if (type == QEvent::MouseMove) {
            mSashDrag->dragTo(mSashDrag->vertical() ? local.x() : local.y());
            return true;
        }
        if (type == QEvent::MouseButtonRelease && mouse->button() == Qt::LeftButton) {
            mSashDrag->endDrag();
            mSashDrag = nullptr;
            setSashCursor(nullptr);
            return true;
        }
    }

    if (type == QEvent::MouseMove && !(mouse->buttons() & Qt::LeftButton))
        setSashCursor(sashAt(local));
    return QWidget::eventFilter(aWatched, aEvent);
}

void DockHost::ensureFloatWindow(const QString& aPanelId) {
    if (mFloats.contains(aPanelId))
        return;
    auto entry = mEntries.constFind(aPanelId);
    auto* item = mLayout->panel(aPanelId);
    if (entry == mEntries.constEnd() || !item || !item->isFloating())
        return;

    QWidget* widget = entry->content;
    widget->hide();
    widget->setParent(nullptr);
    auto* window = new DockFloatWindow(aPanelId, item->title(), widget, mLocale, this);
    mFloats.insert(aPanelId, window);

    QRect geometry = item->floatGeometry();
    if (!geometry.isValid()) {
        // The first float opens over the pane it came from, not at the screen
        // origin: lastDockedContent() is in this host's coordinates, so map it.
        const QRect docked = item->lastDockedContent();
        const QPoint reference = mapToGlobal(docked.isValid() ? docked.topLeft()
                                                              : QPoint(80, 80));
        geometry = QRect(reference, item->spec().floatSize);
    }
    geometry = clampToScreen(geometry);
    window->applyGeometry(geometry);
    mLayout->setFloatGeometry(aPanelId, geometry);
    connect(window, &DockFloatWindow::geometryEdited, this,
            [this](const QRect& aRect) {
                auto* source = qobject_cast<DockFloatWindow*>(sender());
                if (source)
                    mLayout->setFloatGeometry(source->panelId(), aRect);
            });
    connect(window, &DockFloatWindow::dockRequested, this,
            [this, aPanelId]() { mLayout->dockPanel(aPanelId); });
    connect(window, &DockFloatWindow::closeRequested, this,
            [this, aPanelId]() { mLayout->closePanel(aPanelId); });
    window->show();
    window->raise();
    emit floatingChanged(aPanelId, true);
}

void DockHost::removeFloatWindow(const QString& aPanelId) {
    auto it = mFloats.find(aPanelId);
    if (it == mFloats.end())
        return;
    DockFloatWindow* window = it.value();
    mFloats.erase(it);
    if (!window)
        return;
    mLayout->setFloatGeometry(aPanelId, window->globalGeometry());
    QWidget* widget = window->takeContent();
    window->hide();
    if (widget) {
        widget->setParent(this);
        widget->hide();
    }
    window->deleteLater();
    emit floatingChanged(aPanelId, false);
}

void DockHost::onFloatingChanged(const QString& aPanelId, bool aFloating) {
    if (aFloating)
        ensureFloatWindow(aPanelId);
    else
        removeFloatWindow(aPanelId);
    applyGeometry();
    updateChromeMask();
    emit panelVisibilityChanged();
}

void DockHost::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), theme::Colors::current().base);
}

} // namespace gui
