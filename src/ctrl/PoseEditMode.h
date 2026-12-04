#ifndef CTRL_POSEEDITMODE_H
#define CTRL_POSEEDITMODE_H

namespace ctrl {

// Move is the ROTATE gesture the old pose tool always had; Translate is the
// per-bone position gesture a control bone needs (a parentless bone's tail does
// not move when it rotates, so a control handle can only be translated).
// Appended rather than reordered: the mode index is persisted.
enum PoseEditMode {
    PoseEditMode_Move,
    PoseEditMode_Draw,
    PoseEditMode_Erase,
    PoseEditMode_Scale,
    PoseEditMode_Translate,
    PoseEditMode_TERM
};

} // namespace ctrl

#endif // CTRL_POSEEDITMODE_H
