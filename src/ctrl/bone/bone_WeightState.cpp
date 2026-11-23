#include "ctrl/bone/bone_WeightState.h"

#include "core/Bone2.h"
#include "core/BoneKey.h"
#include "core/LayerMesh.h"
#include "core/ObjectNode.h"
#include "core/Project.h"
#include "core/SkinWeights.h"
#include "core/TimeKeyBlender.h"
#include "ctrl/bone/bone_WeightTargets.h"

namespace ctrl {
namespace bone {

WeightState computeWeightState(
    core::Project& aProject, core::ObjectNode& aOwner, core::BoneKey& aKey, const core::Bone2* aBone,
    const QVector<core::ObjectNode*>& aSelection
) {
    WeightState state;
    if (!aBone) {
        state.kind = aOwner.timeLine() ? WeightState::Kind_SelectBone : WeightState::Kind_None;
        return state;
    }
    if (!aOwner.timeLine()) {
        return state;
    }

    state.boneIndex = aKey.data().boneIndex(*aBone);
    const int boneId = aBone->boneId();

    // Owner-wide, not selection-wide: the maintenance action prunes dormant
    // records for bones and layers the selected bone may not touch.
    for (const core::SkinWeights::NodeWeights& record : aOwner.skinWeights().nodes()) {
        if (record.node && !record.bakedBones.isEmpty()) {
            state.hasAuthoredData = true;
            break;
        }
    }

    auto time = aProject.currentTimeInfo();
    time.frame.set(aKey.frame());

    const PaintTargetSet set = paintTargetSet(aKey, aOwner, time, aSelection);
    state.scoped = set.scoped;
    state.outsideNodes = set.outsideNodes;

    for (core::ObjectNode* node : set.targets) {
        if (!node) {
            continue;
        }
        const core::LayerMesh* mesh = core::TimeKeyBlender::getAreaMesh(*node, time);
        if (!mesh || mesh->vertexCount() <= 0) {
            // No mesh at this frame: the bake cannot write this node, and the
            // build has no map for it either. It is neither live nor baked.
            continue;
        }

        const core::SkinWeights::NodeWeights* record = aOwner.skinWeights().find(*node);
        const core::SkinWeights::BakedBone* baked = record ? record->bakedFor(boneId) : nullptr;
        if (baked) {
            ++state.bakedNodes;
            state.bakedVertices += int(baked->entries.size());
            if (record->meshSignature != core::SkinWeights::meshSignature(*mesh)) {
                state.meshMismatch = true;
            }
        } else {
            ++state.liveNodes;
        }
    }

    if (state.bakedNodes + state.liveNodes == 0) {
        state.kind = state.outsideNodes > 0 ? WeightState::Kind_OutsideSelection
                                            : WeightState::Kind_NoTargets;
    } else if (state.bakedNodes == 0) {
        state.kind = WeightState::Kind_Envelope;
    } else if (state.liveNodes == 0) {
        state.kind = WeightState::Kind_Baked;
    } else {
        state.kind = WeightState::Kind_Mixed;
    }
    return state;
}

} // namespace bone
} // namespace ctrl
