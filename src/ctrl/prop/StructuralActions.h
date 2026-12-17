#ifndef CTRL_PROP_STRUCTURALACTIONS_H
#define CTRL_PROP_STRUCTURALACTIONS_H

#include <QVector>

#include "ctrl/prop/PropertyTypes.h"
#include "core/FilterMask.h"
#include "img/BlendMode.h"
#include "img/ResourceHandle.h"

namespace core {
class ObjectNode;
class Project;
}

namespace ctrl {
namespace prop {

// ---- key dot / per-channel key actions --------------------------------------
// Every function validates all supporting targets before pushing anything and
// opens at most ONE macro/event. They return false (and push nothing) when the
// action is a no-op.

// The property dot's toggle: removes the value/structural keys at the frame on
// every supporting target when all are keyed there, otherwise fills the missing
// value keys/group per target (seeded from that target's played value). State
// keys are never removed by this dot.
bool togglePropertyValueKey(core::Project& aProject,
                            const QVector<core::ObjectNode*>& aTargets, int aFrame,
                            core::TimeKeyType aType);
// Add-only form used by the legacy KeyAccessor knocks: fills missing value keys
// of the property's value group, preserving existing keys.
bool addPropertyValueKeys(core::Project& aProject,
                          const QVector<core::ObjectNode*>& aTargets, int aFrame,
                          core::TimeKeyType aType);
// Remove-only form: removes value keys at the frame (all channels or structural).
bool removePropertyValueKeys(core::Project& aProject,
                             const QVector<core::ObjectNode*>& aTargets, int aFrame,
                             core::TimeKeyType aType);

// Per-channel field menu toggle: removes the channel key from every supporting
// target when all have it, otherwise adds it to those lacking it.
bool toggleChannelKey(core::Project& aProject,
                      const QVector<core::ObjectNode*>& aTargets, int aFrame,
                      core::TimeKeyType aType, int aComponent);

// Image structural key dot: create the ImageKey (+ missing offset channel keys)
// at the frame on every supporting target with an image payload that lacks one.
bool addImageStructuralKeys(core::Project& aProject,
                            const QVector<core::ObjectNode*>& aTargets, int aFrame,
                            const img::ResourceHandle& aHandle);
bool removeImageStructuralKeys(core::Project& aProject,
                               const QVector<core::ObjectNode*>& aTargets, int aFrame);
bool addImagePayloadKeys(core::Project& aProject,
                         const QVector<core::ObjectNode*>& aTargets, int aFrame);
bool removeImagePayloadKeys(core::Project& aProject,
                            const QVector<core::ObjectNode*>& aTargets, int aFrame);

// Pose/FFD structural key dot.
bool toggleStructuralKey(core::Project& aProject,
                         const QVector<core::ObjectNode*>& aTargets, int aFrame,
                         core::TimeKeyType aType);
// Add-only form (KeyAccessor's knockNewPose/knockNewFFD): creates missing keys,
// never removes an existing one.
bool addStructuralKey(core::Project& aProject,
                      const QVector<core::ObjectNode*>& aTargets, int aFrame,
                      core::TimeKeyType aType);

// ---- image payload edits -----------------------------------------------------
// Resource replacement: one chooser result applied to every supporting target,
// one macro/event, a fresh ResourceUpdatingWorkspace per target.
bool assignImageResources(core::Project& aProject,
                          const QVector<core::ObjectNode*>& aTargets, int aFrame,
                          img::ResourceNode& aResource);
// Mesh spacing: absolute clamp, per-target grid updater, one macro/event,
// intentionally not live-previewed.
bool assignImageCellSizes(core::Project& aProject,
                          const QVector<core::ObjectNode*>& aTargets, int aFrame, int aCellSize);

// ---- filter stack ------------------------------------------------------------
bool addFilterBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                    core::TimeKeyType aType);
bool removeFilterBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                       core::TimeKeyType aType);
bool moveFilterBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                     core::TimeKeyType aType, int aTargetIndex);
bool setFilterEnabledBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                           core::TimeKeyType aType, bool aEnabled);
int clearFilterMasksBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                          core::TimeKeyType aType, core::FilterMaskChannel aChannel);

// ---- layer mask card -----------------------------------------------------------
// Kind (layer matte) only: these do NOT touch FilterMask fields.
bool addMasks(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets, int aFrame,
              int* aAddedCount = nullptr, int* aSkippedCount = nullptr);
bool removeMasks(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                 int* aRemovedCount = nullptr);
bool invertMasks(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets, int aFrame,
                 int* aInvertedCount = nullptr, int* aSkippedCount = nullptr);
bool toggleMaskKeys(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                    int aFrame, int* aKeyedCount = nullptr, int* aSkippedCount = nullptr);
bool maskSupportsAdd(const core::ObjectNode* aNode, int aFrame);
bool maskPresentOn(const core::ObjectNode* aNode);

// ---- blend / clipped attributes -------------------------------------------------
bool setBlendModeBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                       img::BlendMode aMode);
bool setClippedBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                     bool aClipped);

} // namespace prop
} // namespace ctrl

#endif // CTRL_PROP_STRUCTURALACTIONS_H
