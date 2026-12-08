#ifndef GUI_CANVASCURSOR_H
#define GUI_CANVASCURSOR_H

#include <QCursor>
#include <Qt>

namespace gui {

// WHAT THE POINTER MEANS OVER THE CANVAS (rows 82/83 of the recovery ledger).
//
// The viewport is a drawing surface, so its resting pointer is a CROSSHAIR - the same answer
// Mica and Sunder give (Mica `src/app/canvas_window.cpp` and its cursor shader, Sunder
// `src/render/canvas_window.cpp:canvasPointerShape`). The arrow is the SHELL's pointer: over
// a dock, a panel, a menu or the window frame the platform's own cursor is what the user
// sees, and the canvas restores the crosshair the moment the pointer comes back
// (MainDisplayWidget::leaveEvent / enterEvent).
//
// The two states that OUTRANK the crosshair are the ones where the pointer is not pointing
// at art:
//   * a pan - the hand says what a drag is doing, and while it is live it is the closed one
//     (the platform's own "I am holding this" shape), whether it is the middle button, the
//     Cursor tool, or Space held down;
//   * a toolkit affordance - the SRT gizmo's handles. An edge that stretches is a resize
//     cursor and the rotation knob is a drawn glyph, neither of which a crosshair can say,
//     so the editor's owns cursor wins wherever it has an opinion.
//
// Everything else is the crosshair. This is a pure function of the state so a test can
// assert the rule without a window, a driver or a GPU; the widget's job is only to feed it
// the facts it has (MainDisplayWidget::applyPointerShape).
struct CanvasPointerShape {
    // a pan drag is in flight right now (middle button, the pan tool's left button, Space)
    bool panning = false;
    // a pan is armed but idle: the Cursor tool, or Space held without a button down
    bool panArmed = false;
    // the tool under the pointer names its own cursor (the SRT gizmo's handles). The default
    // QCursor is the arrow, which is the "no opinion" answer every other tool gives - and a
    // GLYPH cursor (the rotation pointer is a pixmap) keeps its glyph here, which is why this
    // is a QCursor and not a Qt::CursorShape.
    QCursor toolCursor;
};

// The cursor the canvas asks the platform for while the pointer is over it.
inline QCursor canvasPointerCursor(const CanvasPointerShape& aState) {
    if (aState.panning)
        return QCursor(Qt::ClosedHandCursor);
    if (aState.panArmed)
        return QCursor(Qt::OpenHandCursor);
    if (aState.toolCursor.shape() != Qt::ArrowCursor)
        return aState.toolCursor;
    return QCursor(Qt::CrossCursor);
}

} // namespace gui

#endif // GUI_CANVASCURSOR_H
