#ifndef CTRL_PROP_PROPERTYDEFINITION_H
#define CTRL_PROP_PROPERTYDEFINITION_H

#include <memory>

#include "ctrl/prop/PropertyTypes.h"
#include "core/TimeKeyPos.h"
#include "core/TimeLineEvent.h"

namespace core {
class Project;
class StateKey;
class TimeKey;
class TimeInfo;
}

namespace ctrl {
namespace prop {

// ---- channel metadata -------------------------------------------------------
// These helpers are the ONE description of a property's channels, creation
// groups, canonical values and capability rules that both the readers and the
// writers use, so an Inspector row and a planner cannot drift apart.

bool isChannelProperty(PropertyId aProperty);
core::TimeKeyType channelType(PropertyId aProperty, core::TimeKeyType aFallback = core::TimeKeyType_TERM);

// The components a linked frame materialises. Move's position pair and centroid
// pair are separate groups; Scale is {0,1}; HSV/Blur {0,1,2}; Wave {0..4};
// everything else is the single component.
QVector<int> creationGroup(core::TimeKeyType aType, int aComponent);
QVector<int> valueGroup(core::TimeKeyType aType);

bool finiteValue(double aValue);
// Clamp/quantize through the target's own ChannelTrack, exactly as every writer
// has always done. Returns false for a non-finite value or a missing track.
bool canonicalizeChannel(core::TimeLine& aLine, core::TimeKeyType aType, int aComponent,
                         double aValue, float* aOut);

// Whether a value edit of `aComponent` takes the animated path on this target:
// any key in the component's creation group (or the Image structural key /
// offset keys for Image), plus the shared auto-key flag.
bool isChannelGroupAnimated(const core::TimeLine& aLine, core::TimeKeyType aType, int aComponent,
                            bool aAutoKey);

// ---- state metadata ---------------------------------------------------------

bool isStateField(StateFieldId aField);
bool isBoolStateField(StateFieldId aField);
core::TimeKeyType stateFieldProperty(StateFieldId aField);
// Canonicalize a state field value: rejects NaN/Inf, clamps through the same
// ranges the Wave/Blur/HSV writers use.
bool canonicalizeStateField(StateFieldId aField, double aInput, double* aOut,
                            bool* aBoolOut = nullptr);
// Value of one field in a StateKey. Null/invalid falls back to the default.
double stateFieldNumber(const core::StateKey* aKey, StateFieldId aField);
bool stateFieldBool(const core::StateKey* aKey, StateFieldId aField);
void setStateField(core::StateKey* aKey, StateFieldId aField, double aNumber, bool aBool);
void setStateFieldFromDouble(core::StateKey* aKey, StateFieldId aField, double aValue);

// Read the sampled field at a frame (state key / base state), with the
// property's natural fallback when no state exists.
double readStateField(const core::TimeLine& aLine, const core::TimeInfo& aTime,
                      StateFieldId aField);
bool readStateFieldBool(const core::TimeLine& aLine, const core::TimeInfo& aTime,
                        StateFieldId aField);

// Make a fresh state object seeded from the target's sampled state at the frame.
// The result is never null for a property that has a state track.
std::unique_ptr<core::StateKey> sampleStateSnapshot(const core::TimeLine& aLine,
                                                    core::TimeKeyType aType, int aFrame);

// ---- capability -------------------------------------------------------------

bool hasTimeline(const core::ObjectNode* aNode);
// Row visibility follows what the Inspector has always shown; edit support is
// narrower for Image payload fields (a bare layer without an ImageKey is shown
// as a scope skip instead of asserting).
bool rowSupports(PropertyId aProperty, const core::ObjectNode* aNode, int aFrame);
bool editSupports(PropertyId aProperty, const core::ObjectNode* aNode, int aFrame);
bool supportsImagePayload(const core::ObjectNode* aNode, int aFrame);
bool supportsPoseKey(const core::TimeLine& aLine, int aFrame);
bool supportsFfdKey(const core::ObjectNode* aNode, const core::TimeLine& aLine, int aFrame);
bool supportsBlend(const core::ObjectNode* aNode);
bool supportsClipped(const core::ObjectNode* aNode);
bool supportsFilter(const core::ObjectNode* aNode, core::TimeKeyType aType);
bool supportsFilterMask(const core::ObjectNode* aNode);

// ---- key state --------------------------------------------------------------

// Per-target key state for a property row. `aImageStructural` selects Image's
// rule (the structural Image state key is the row dot; offset channel keys are
// per-field). Filter rows include state keys in the same probe.
struct TargetKeyState {
    bool staticState = true;
    bool animated = false;
    bool keyed = false;
};

TargetKeyState targetKeyState(const core::TimeLine& aLine, core::TimeKeyType aType, int aFrame,
                              bool aImageStructural = false);
KeyStateCounts aggregateKeyState(const QVector<const core::TimeLine*>& aLines,
                                 core::TimeKeyType aType, int aFrame,
                                 bool aImageStructural = false);
QString keyStateString(const KeyStateCounts& aCounts);
QString keyStateCountsText(const KeyStateCounts& aCounts);

// ---- event de-duplication ---------------------------------------------------
// One aggregate event never repeats a keyed (node, type, frame, component) or a
// base (node, type). TimeKeyUtil::RewriteAnnounce uses the same key.
void pushUniqueTarget(core::TimeLineEvent& aEvent, core::ObjectNode& aNode,
                      const core::TimeKeyPos& aPos);
void pushUniqueKeyTarget(core::TimeLineEvent& aEvent, core::ObjectNode& aNode,
                         core::TimeLine& aLine, core::TimeKeyType aType, int aFrame,
                         int aComponent = -1);
void pushUniqueBaseTarget(core::TimeLineEvent& aEvent, core::ObjectNode& aNode,
                          core::TimeKeyType aType);

} // namespace prop
} // namespace ctrl

#endif // CTRL_PROP_PROPERTYDEFINITION_H
