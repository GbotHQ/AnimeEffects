#ifndef GUI_DOCKAREA_H
#define GUI_DOCKAREA_H

#include <QMetaType>

namespace gui {

/**
 * A place a panel can live, as the window's header toggles name it.
 *
 * This replaces Qt::DockWidgetArea in the dock's own vocabulary. The values are
 * the header's slot buttons' order (left, right, bottom) plus top, which has no
 * toggle but is a real place a panel can be split above the canvas. `None` is
 * the canvas itself: it is a leaf in the same layout tree, but it is not a
 * panel a user can dock, close or tabify.
 */
enum class DockArea {
    None = -1,
    Left = 0,
    Right = 1,
    Bottom = 2,
    Top = 3,
};

} // namespace gui

Q_DECLARE_METATYPE(gui::DockArea)

#endif // GUI_DOCKAREA_H
