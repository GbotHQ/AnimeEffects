#ifndef CTRL_POSE_SELECTION_H
#define CTRL_POSE_SELECTION_H

#include "core/Bone2.h"
#include "ctrl/bone/bone_Focuser.h"

namespace ctrl {
namespace pose {

// The Pose outliner and canvas share one selection grammar: a plain press
// replaces the set, Ctrl toggles, and the last pressed bone is primary. A
// Ctrl press that removes the pressed bone selects nothing for a drag, so the
// remaining selection cannot move by accident.
inline core::Bone2* selectPoseBone(
    bone::Focuser& aFocuser, core::Bone2* aFocus, bool aAdditive
) {
    if (!aFocus) {
        if (!aAdditive) {
            aFocuser.clearSelection();
        }
        return nullptr;
    }
    if (aAdditive) {
        aFocuser.toggleSelect(*aFocus);
    } else {
        aFocuser.clearSelection();
        aFocuser.select(*aFocus);
    }
    return aFocus->isSelected() ? aFocus : nullptr;
}

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_SELECTION_H
