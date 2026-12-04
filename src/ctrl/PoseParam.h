#ifndef CTRL_POSEPARAM_H
#define CTRL_POSEPARAM_H

#include "ctrl/PoseEditMode.h"
#include "ctrl/Brush.h"

namespace ctrl {

class PoseParam {
public:
    PoseParam();

    PoseEditMode mode;

    // for drawing mode
    float diWeight;
    // for eraser mode: the shared influence brush (ctrl/Brush.h)
    BrushParam brush;
    bool showConstraints = true;
    bool autoKey = false;
    // Nearby evaluated poses drawn as muted rig ghosts. Counts are frame steps,
    // clamped by the host; the evaluator also clamps to the project frame range.
    bool onionSkin = false;
    int onionSkinBefore = 1;
    int onionSkinAfter = 1;
};

} // namespace ctrl

#endif // CTRL_POSEPARAM_H
