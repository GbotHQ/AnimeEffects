#ifndef GUI_DIALOGPLACEMENT_H
#define GUI_DIALOGPLACEMENT_H

class QWidget;

namespace gui {

// Center a top-level window over the window that asked for it (its parent), and
// clamp it inside that screen's available area. The frameless QML dialogs size
// themselves after construction, and the platform's own placement then left them
// at a corner (reported: "Windows no longer center themselves upon creation,
// such as the settings dialog or the export dialog"). Call it from a dialog's
// showEvent: a remembered size is already applied by then, so the first frame is
// centered, and a page that grows later grows downward from that place.
void centerOverParent(QWidget* aWindow);

} // namespace gui

#endif // GUI_DIALOGPLACEMENT_H
