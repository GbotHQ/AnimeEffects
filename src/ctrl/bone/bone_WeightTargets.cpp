#include "ctrl/bone/bone_WeightTargets.h"

#include "core/BoneKey.h"
#include "core/ObjectNode.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyBlender.h"

namespace ctrl {
namespace bone {

namespace {

bool isStrictlyInside(const core::ObjectNode& aNode, const core::ObjectNode& aOwner) {
    for (const core::ObjectNode* parent = aNode.parent(); parent; parent = parent->parent()) {
        if (parent == &aOwner) {
            return true;
        }
    }
    return false;
}

} // namespace

core::ObjectNode* rigOwnerOf(core::ObjectNode& aNode, const core::TimeInfo& aTime) {
    for (core::ObjectNode* node = &aNode; node; node = node->parent()) {
        if (core::TimeKeyBlender::getAreaBone(*node, aTime)) {
            return node;
        }
    }
    return nullptr;
}

core::ObjectNode* commonRigOwner(
    const QVector<core::ObjectNode*>& aSelection, const core::TimeInfo& aTime
) {
    core::ObjectNode* owner = nullptr;
    for (core::ObjectNode* node : aSelection) {
        if (!node) {
            continue;
        }
        core::ObjectNode* found = rigOwnerOf(*node, aTime);
        if (!found) {
            return nullptr;
        }
        if (!owner) {
            owner = found;
        } else if (owner != found) {
            return nullptr;
        }
    }
    return owner;
}

PaintTargetSet paintTargetSet(
    core::BoneKey& aKey, core::ObjectNode& aOwner, const core::TimeInfo& aTime,
    const QVector<core::ObjectNode*>& aSelection
) {
    PaintTargetSet set;
    aKey.collectInfluenceTargets(aTime, aOwner, set.all);

    bool ownerSelected = false;
    bool anySelected = false;
    QVector<core::ObjectNode*> selectedInside;
    for (core::ObjectNode* node : aSelection) {
        if (!node) {
            continue;
        }
        anySelected = true;
        if (node == &aOwner) {
            ownerSelected = true;
        } else if (isStrictlyInside(*node, aOwner)) {
            // A nested BoneKey intercepts the outer influence walk, so a layer
            // under it belongs to that rig even though it is in this subtree.
            bool nestedRig = false;
            for (core::ObjectNode* parent = node; parent && parent != &aOwner;
                 parent = parent->parent()) {
                if (core::TimeKeyBlender::getAreaBone(*parent, aTime)) {
                    nestedRig = true;
                    break;
                }
            }
            if (nestedRig) {
                ++set.outsideNodes;
            } else {
                selectedInside.push_back(node);
            }
        } else {
            ++set.outsideNodes;
        }
    }

    if (!anySelected) {
        set.targets = set.all;
        return set;
    }

    if (!selectedInside.isEmpty()) {
        // EXPLICIT DESCENDANTS WIN. Selecting the owner establishes the rig; any
        // selected layer below it says which layers this stroke is about.
        set.scoped = true;
        for (core::ObjectNode* target : set.all) {
            bool include = ownerSelected && target == &aOwner;
            if (!include) {
                for (const core::ObjectNode* node = target; node && node != &aOwner;
                     node = node->parent()) {
                    if (selectedInside.contains(const_cast<core::ObjectNode*>(node))) {
                        include = true;
                        break;
                    }
                }
            }
            if (include) {
                set.targets.push_back(target);
            }
        }
        return set;
    }

    if (ownerSelected) {
        set.targets = set.all;
        return set;
    }

    // Only out-of-rig nodes are selected: there is no subject here. The count
    // is what lets the panel distinguish this from "the rig has no mesh".
    set.scoped = true;
    return set;
}

} // namespace bone
} // namespace ctrl
