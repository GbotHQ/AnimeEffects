#include "ctrl/bone/bone_WeightTargets.h"

#include "core/BoneKey.h"
#include "core/ObjectNode.h"
#include "core/Skeleton.h"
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

// A node "has a rig in effect" for the selection walk under EITHER model: a
// non-empty rest Skeleton (0.27) or the legacy area BoneKey. The rest rig wins
// because a converted timeline has no legacy key.
bool hasRigAt(const core::ObjectNode& aNode, const core::TimeInfo& aTime) {
    if (aNode.timeLine()) {
        const core::Skeleton* skeleton = aNode.timeLine()->skeleton();
        if (skeleton && !skeleton->isEmpty()) {
            return true;
        }
    }
    return core::TimeKeyBlender::getAreaBone(const_cast<core::ObjectNode&>(aNode), aTime) != nullptr;
}

PaintTargetSet scopeToSelection(
    PaintTargetSet aSet, core::ObjectNode& aOwner, const core::TimeInfo& aTime,
    const QVector<core::ObjectNode*>& aSelection
) {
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
            // A nested rig intercepts the outer influence walk, so a layer under
            // it belongs to that rig even though it is in this subtree.
            bool nestedRig = false;
            for (core::ObjectNode* parent = node; parent && parent != &aOwner;
                 parent = parent->parent()) {
                if (hasRigAt(*parent, aTime)) {
                    nestedRig = true;
                    break;
                }
            }
            if (nestedRig) {
                ++aSet.outsideNodes;
            } else {
                selectedInside.push_back(node);
            }
        } else {
            ++aSet.outsideNodes;
        }
    }

    if (!anySelected) {
        aSet.targets = aSet.all;
        return aSet;
    }

    if (!selectedInside.isEmpty()) {
        // EXPLICIT DESCENDANTS WIN. Selecting the owner establishes the rig; any
        // selected layer below it says which layers this stroke is about.
        aSet.scoped = true;
        for (core::ObjectNode* target : aSet.all) {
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
                aSet.targets.push_back(target);
            }
        }
        return aSet;
    }

    if (ownerSelected) {
        aSet.targets = aSet.all;
        return aSet;
    }

    // Only out-of-rig nodes are selected: there is no subject here. The count is
    // what lets the panel distinguish this from "the rig has no mesh".
    aSet.scoped = true;
    return aSet;
}

} // namespace

core::ObjectNode* rigOwnerOf(core::ObjectNode& aNode, const core::TimeInfo& aTime) {
    for (core::ObjectNode* node = &aNode; node; node = node->parent()) {
        if (hasRigAt(*node, aTime)) {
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
    return scopeToSelection(set, aOwner, aTime, aSelection);
}

PaintTargetSet paintTargetSet(
    core::Skeleton& aSkeleton, core::ObjectNode& aOwner, const core::TimeInfo& aTime,
    const QVector<core::ObjectNode*>& aSelection
) {
    PaintTargetSet set;
    aSkeleton.collectInfluenceTargets(
        aSkeleton.authoringVariant(), aTime, aOwner, set.all
    );
    return scopeToSelection(set, aOwner, aTime, aSelection);
}

} // namespace bone
} // namespace ctrl
