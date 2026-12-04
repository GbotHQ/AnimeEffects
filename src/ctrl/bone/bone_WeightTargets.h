#ifndef CTRL_BONE_WEIGHTTARGETS_H
#define CTRL_BONE_WEIGHTTARGETS_H

#include <QVector>

namespace core {
class BoneKey;
class ObjectNode;
class Skeleton;
class TimeInfo;
} // namespace core

namespace ctrl {
namespace bone {

// WHICH NODES A WEIGHT ACTION EDITS, derived from the object tree's selection.
//
// The rig is anchored on one owner node; its BoneKey skins a subtree (the
// collectInfluenceTargets set). The tree selection scopes that set:
//
//   * no selection, or the owner alone -> every influenced node (the gesture
//     that enters the rig paints the whole character);
//   * selected descendants -> the union of their subtrees; a selected folder
//     stands for everything under it. An explicit descendant selection narrows
//     the set even when the owner is selected too, so "select the owner, then
//     ctrl-click one layer" means that layer;
//   * selected nodes outside the owner are counted, not edited. If they leave
//     no in-rig node, the edit has no subject and the panel says so.
//
// `targets` always preserves the influence walk's order, so commands, state and
// the heatmap cannot disagree about the set or its order.
struct PaintTargetSet {
    // Every node the key skins, in the influence walk's order.
    QVector<core::ObjectNode*> all;
    // The selected subset the action may edit, in the same order.
    QVector<core::ObjectNode*> targets;
    // The non-empty selection narrowed the set (a scope hint for the panel).
    bool scoped = false;
    // Selected nodes that are not the owner and not under it.
    int outsideNodes = 0;
};

PaintTargetSet paintTargetSet(
    core::BoneKey& aKey, core::ObjectNode& aOwner, const core::TimeInfo& aTime,
    const QVector<core::ObjectNode*>& aSelection
);

PaintTargetSet paintTargetSet(
    core::Skeleton& aSkeleton, core::ObjectNode& aOwner, const core::TimeInfo& aTime,
    const QVector<core::ObjectNode*>& aSelection
);

// The nearest node that OWNS a bone rig in effect at aTime: the node itself when
// it carries the BoneKey, otherwise the first ancestor that does. A BoneKey is a
// state key, so a key at or before the frame is the rig in force
// (TimeKeyBlender::getAreaBone is the same lookup the renderer uses). A nested
// rig therefore resolves to its own owner, not to the outer one.
core::ObjectNode* rigOwnerOf(core::ObjectNode& aNode, const core::TimeInfo& aTime);

// One rig for the whole selection, or null. A single layer inside a rig resolves
// to that rig; two layers of the same rig agree; layers of different rigs (or no
// rig) do not, and the caller must not guess.
core::ObjectNode* commonRigOwner(
    const QVector<core::ObjectNode*>& aSelection, const core::TimeInfo& aTime
);

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_WEIGHTTARGETS_H
