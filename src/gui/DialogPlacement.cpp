#include "DialogPlacement.h"

#include <QCursor>
#include <QGuiApplication>
#include <QRect>
#include <QScreen>
#include <QWidget>

namespace gui {

void centerOverParent(QWidget* aWindow) {
    if (!aWindow || !aWindow->isWindow()) return;

    QWidget* parent = aWindow->parentWidget();
    if (parent) {
        // parentWidget() is the window itself for a top-level parent; that is
        // the frame the dialog belongs to. A child parent cannot anchor a
        // top-level window, so fall back to the screen.
        if (!parent->isWindow()) parent = parent->window();
        if (!parent->isWindow()) parent = nullptr;
    }

    QScreen* screen = parent ? parent->screen() : aWindow->screen();
    if (!screen) screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;

    const QRect avail = screen->availableGeometry();
    QRect anchor = parent ? parent->frameGeometry() : avail;
    if (!anchor.isValid() || anchor.isEmpty()) anchor = avail;

    // frameSize(), not size(): the window manager's own frame (where there is
    // one) is part of what a person sees centered.
    const QSize targetSize = aWindow->frameSize();
    QRect target(QPoint(0, 0), targetSize);
    target.moveCenter(anchor.center());

    // A dialog larger than the screen, or one centered over a parent near an
    // edge, still opens fully visible.
    if (target.left() < avail.left()) target.moveLeft(avail.left());
    if (target.top() < avail.top()) target.moveTop(avail.top());
    if (target.right() > avail.right()) target.moveRight(avail.right());
    if (target.bottom() > avail.bottom()) target.moveBottom(avail.bottom());

    aWindow->move(target.topLeft());
}

} // namespace gui
