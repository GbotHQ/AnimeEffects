#ifndef CTRL_BONE_RIGROW_H
#define CTRL_BONE_RIGROW_H

#include <QString>

namespace ctrl {
namespace bone {

// The outliner's one row, shared by the rest-rig and pose editors. The Pose tool
// shows the same identity list read-only; selection still belongs to its mode.
struct RigBoneRow {
    int id = 0;
    QString name;
    int depth = 0;
    bool selected = false;
    bool ikDriven = false;
    bool ikUnreachable = false;
    bool hasIkTarget = false;
    int ikChainLength = 0;
    float ikWeight = 1.0f;
    bool hidden = false;
    bool hiddenByAncestor = false;
    bool locked = false;
    bool displayEditable = false;
};

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_RIGROW_H
