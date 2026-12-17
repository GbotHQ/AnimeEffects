#include "ctrl/prop/PropertyDefinition.h"

#include <cmath>

#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/Constant.h"
#include "core/ImageKey.h"
#include "core/ObjectNode.h"
#include "core/Project.h"
#include "core/StateKey.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "core/BlurStateKey.h"
#include "core/HSVStateKey.h"
#include "core/MoveStateKey.h"
#include "core/WaveStateKey.h"
#include "core/WaveKey.h"

#include <QCoreApplication>
#include <QStringList>

namespace ctrl {
namespace prop {

bool isChannelProperty(PropertyId aProperty) {
    switch (aProperty) {
    case PropertyId::Move:
    case PropertyId::Rotate:
    case PropertyId::Scale:
    case PropertyId::Shear:
    case PropertyId::Depth:
    case PropertyId::Opacity:
    case PropertyId::ImageOffset:
    case PropertyId::Hsv:
    case PropertyId::Blur:
    case PropertyId::Wave:
    case PropertyId::Outline:
        return true;
    default:
        return false;
    }
}

core::TimeKeyType channelType(PropertyId aProperty, core::TimeKeyType aFallback) {
    switch (aProperty) {
    case PropertyId::Move: return core::TimeKeyType_Move;
    case PropertyId::Rotate: return core::TimeKeyType_Rotate;
    case PropertyId::Scale: return core::TimeKeyType_Scale;
    case PropertyId::Shear: return core::TimeKeyType_Shear;
    case PropertyId::Depth: return core::TimeKeyType_Depth;
    case PropertyId::Opacity: return core::TimeKeyType_Opacity;
    case PropertyId::ImageOffset: return core::TimeKeyType_Image;
    case PropertyId::Hsv: return core::TimeKeyType_HSV;
    case PropertyId::Blur: return core::TimeKeyType_Blur;
    case PropertyId::Wave: return core::TimeKeyType_Wave;
    case PropertyId::Outline: return core::TimeKeyType_Outline;
    default: return aFallback;
    }
}

QVector<int> creationGroup(core::TimeKeyType aType, int aComponent) {
    switch (aType) {
    case core::TimeKeyType_Move:
        return aComponent < 2 ? QVector<int>{0, 1} : QVector<int>{2, 3};
    case core::TimeKeyType_Scale:
        return {0, 1};
    case core::TimeKeyType_HSV:
    case core::TimeKeyType_Blur:
        return {0, 1, 2};
    case core::TimeKeyType_Wave:
    case core::TimeKeyType_Outline:
        return {0, 1, 2, 3, 4};
    default:
        return {aComponent};
    }
}

QVector<int> valueGroup(core::TimeKeyType aType) {
    switch (aType) {
    case core::TimeKeyType_Move: return {0, 1, 2, 3};
    case core::TimeKeyType_Scale: return {0, 1};
    case core::TimeKeyType_Image: return {0, 1};
    case core::TimeKeyType_HSV:
    case core::TimeKeyType_Blur:
        return {0, 1, 2};
    case core::TimeKeyType_Wave:
    case core::TimeKeyType_Outline:
        return {0, 1, 2, 3, 4};
    default: return {0};
    }
}

bool finiteValue(double aValue) { return std::isfinite(aValue); }

bool canonicalizeChannel(core::TimeLine& aLine, core::TimeKeyType aType, int aComponent,
                         double aValue, float* aOut) {
    if (!finiteValue(aValue))
        return false;
    const core::ChannelTrack* track = aLine.channelTrack(aType, aComponent);
    if (!track)
        return false;
    const float value = track->clamp(track->quantize(float(aValue)));
    if (!std::isfinite(value))
        return false;
    if (aOut)
        *aOut = value;
    return true;
}

bool isChannelGroupAnimated(const core::TimeLine& aLine, core::TimeKeyType aType, int aComponent,
                            bool aAutoKey) {
    if (aAutoKey)
        return true;
    if (aType == core::TimeKeyType_Image) {
        if (!aLine.map(core::TimeKeyType_Image).isEmpty())
            return true;
        for (int c = 0; c < core::propertyChannelCount(aType); ++c) {
            if (aLine.hasChannelKeys(aType, c))
                return true;
        }
        return false;
    }
    const QVector<int> group = creationGroup(aType, aComponent);
    for (int component : group) {
        if (aLine.hasChannelKeys(aType, component))
            return true;
    }
    return false;
}

bool isStateField(StateFieldId aField) {
    switch (aField) {
    case StateFieldId::MoveSmooth:
    case StateFieldId::HsvAbsolute:
    case StateFieldId::BlurDirectional:
    case StateFieldId::WaveSpeed:
    case StateFieldId::WaveCrest:
    case StateFieldId::WaveDualAngle:
    case StateFieldId::WaveDualScale:
    case StateFieldId::WaveRipple:
    case StateFieldId::WaveTimeOffset:
        return true;
    }
    return false;
}

bool isBoolStateField(StateFieldId aField) {
    switch (aField) {
    case StateFieldId::MoveSmooth:
    case StateFieldId::HsvAbsolute:
    case StateFieldId::BlurDirectional:
    case StateFieldId::WaveRipple:
        return true;
    default:
        return false;
    }
}

core::TimeKeyType stateFieldProperty(StateFieldId aField) {
    switch (aField) {
    case StateFieldId::MoveSmooth: return core::TimeKeyType_Move;
    case StateFieldId::HsvAbsolute: return core::TimeKeyType_HSV;
    case StateFieldId::BlurDirectional: return core::TimeKeyType_Blur;
    case StateFieldId::WaveSpeed:
    case StateFieldId::WaveCrest:
    case StateFieldId::WaveDualAngle:
    case StateFieldId::WaveDualScale:
    case StateFieldId::WaveRipple:
    case StateFieldId::WaveTimeOffset:
        return core::TimeKeyType_Wave;
    }
    return core::TimeKeyType_TERM;
}

bool canonicalizeStateField(StateFieldId aField, double aInput, double* aOut, bool* aBoolOut) {
    if (!std::isfinite(aInput))
        return false;
    if (isBoolStateField(aField)) {
        if (aBoolOut)
            *aBoolOut = aInput != 0.0;
        if (aOut)
            *aOut = aInput != 0.0 ? 1.0 : 0.0;
        return true;
    }
    double value = aInput;
    switch (aField) {
    case StateFieldId::WaveSpeed:
        break;
    case StateFieldId::WaveCrest:
        value = qBound(0.25, value, 4.0);
        break;
    case StateFieldId::WaveDualAngle:
        break;
    case StateFieldId::WaveDualScale:
        value = qBound(0.1, value, 4.0);
        break;
    case StateFieldId::WaveTimeOffset:
        break;
    default:
        break;
    }
    if (aOut)
        *aOut = value;
    if (aBoolOut)
        *aBoolOut = false;
    return true;
}

double stateFieldNumber(const core::StateKey* aKey, StateFieldId aField) {
    if (aKey) {
        switch (aField) {
        case StateFieldId::MoveSmooth:
            if (const auto* state = dynamic_cast<const core::MoveStateKey*>(aKey))
                return state->spline() == core::MoveKey::SplineType_CatmullRom ? 1.0 : 0.0;
            return 0.0;
        case StateFieldId::HsvAbsolute:
            if (const auto* state = dynamic_cast<const core::HSVStateKey*>(aKey))
                return state->absolute() ? 1.0 : 0.0;
            return 0.0;
        case StateFieldId::BlurDirectional:
            if (const auto* state = dynamic_cast<const core::BlurStateKey*>(aKey))
                return state->directional() ? 1.0 : 0.0;
            return 0.0;
        case StateFieldId::WaveSpeed:
            if (const auto* state = dynamic_cast<const core::WaveStateKey*>(aKey))
                return state->speed();
            return 0.0;
        case StateFieldId::WaveCrest:
            if (const auto* state = dynamic_cast<const core::WaveStateKey*>(aKey))
                return state->crest();
            return 1.0;
        case StateFieldId::WaveDualAngle:
            if (const auto* state = dynamic_cast<const core::WaveStateKey*>(aKey))
                return state->dualAngleDeg();
            return 0.0;
        case StateFieldId::WaveDualScale:
            if (const auto* state = dynamic_cast<const core::WaveStateKey*>(aKey))
                return state->dualScale();
            return 1.0;
        case StateFieldId::WaveRipple:
            if (const auto* state = dynamic_cast<const core::WaveStateKey*>(aKey))
                return state->deform() == core::WaveKey::Deform_Ripple ? 1.0 : 0.0;
            return 1.0;
        case StateFieldId::WaveTimeOffset:
            if (const auto* state = dynamic_cast<const core::WaveStateKey*>(aKey))
                return state->timeOffset();
            return 0.0;
        }
    }
    // No state anywhere: Wave's shape is the WaveKey::Data default, the same
    // fallback TimeKeyBlender::blendWaveKey uses.
    if (stateFieldProperty(aField) == core::TimeKeyType_Wave) {
        const core::WaveKey::Data defaults;
        switch (aField) {
        case StateFieldId::WaveSpeed: return defaults.speed();
        case StateFieldId::WaveCrest: return defaults.crest();
        case StateFieldId::WaveDualAngle: return defaults.dualAngleDeg();
        case StateFieldId::WaveDualScale: return defaults.dualScale();
        case StateFieldId::WaveRipple: return 1.0;
        case StateFieldId::WaveTimeOffset: return defaults.timeOffset();
        default: break;
        }
    }
    return 0.0;
}

bool stateFieldBool(const core::StateKey* aKey, StateFieldId aField) {
    return stateFieldNumber(aKey, aField) != 0.0;
}

void setStateField(core::StateKey* aKey, StateFieldId aField, double aNumber, bool aBool) {
    if (!aKey)
        return;
    switch (aField) {
    case StateFieldId::MoveSmooth:
        if (auto* state = dynamic_cast<core::MoveStateKey*>(aKey)) {
            state->setSpline(aBool ? core::MoveKey::SplineType_CatmullRom
                                   : core::MoveKey::SplineType_Linear);
        }
        break;
    case StateFieldId::HsvAbsolute:
        if (auto* state = dynamic_cast<core::HSVStateKey*>(aKey))
            state->setAbsolute(aBool);
        break;
    case StateFieldId::BlurDirectional:
        if (auto* state = dynamic_cast<core::BlurStateKey*>(aKey))
            state->setDirectional(aBool);
        break;
    case StateFieldId::WaveSpeed:
        if (auto* state = dynamic_cast<core::WaveStateKey*>(aKey))
            state->setSpeed(float(aNumber));
        break;
    case StateFieldId::WaveCrest:
        if (auto* state = dynamic_cast<core::WaveStateKey*>(aKey))
            state->setCrest(float(qBound(0.25, aNumber, 4.0)));
        break;
    case StateFieldId::WaveDualAngle:
        if (auto* state = dynamic_cast<core::WaveStateKey*>(aKey))
            state->setDualAngleDeg(float(aNumber));
        break;
    case StateFieldId::WaveDualScale:
        if (auto* state = dynamic_cast<core::WaveStateKey*>(aKey))
            state->setDualScale(float(qBound(0.1, aNumber, 4.0)));
        break;
    case StateFieldId::WaveRipple:
        if (auto* state = dynamic_cast<core::WaveStateKey*>(aKey)) {
            state->setDeform(aBool ? core::WaveKey::Deform_Ripple : core::WaveKey::Deform_Sway);
        }
        break;
    case StateFieldId::WaveTimeOffset:
        if (auto* state = dynamic_cast<core::WaveStateKey*>(aKey))
            state->setTimeOffset(float(aNumber));
        break;
    }
}

void setStateFieldFromDouble(core::StateKey* aKey, StateFieldId aField, double aValue) {
    setStateField(aKey, aField, aValue, aValue != 0.0);
}

double readStateField(const core::TimeLine& aLine, const core::TimeInfo& aTime,
                      StateFieldId aField) {
    const core::TimeKeyType type = stateFieldProperty(aField);
    const core::PropertyTrack* prop = aLine.property(type);
    const core::StateKey* state =
        prop ? prop->state().sampleState(aTime.frame.get()) : nullptr;
    return stateFieldNumber(state, aField);
}

bool readStateFieldBool(const core::TimeLine& aLine, const core::TimeInfo& aTime,
                        StateFieldId aField) {
    return readStateField(aLine, aTime, aField) != 0.0;
}

std::unique_ptr<core::StateKey> sampleStateSnapshot(const core::TimeLine& aLine,
                                                    core::TimeKeyType aType, int aFrame) {
    const core::PropertyTrack* prop = aLine.property(aType);
    const core::StateKey* sampled = prop ? prop->state().sampleState(aFrame) : nullptr;
    if (sampled)
        return std::unique_ptr<core::StateKey>(sampled->cloneState());
    std::unique_ptr<core::StateKey> key = core::createStateKey(aType);
    if (!key)
        return nullptr;
    if (aType == core::TimeKeyType_Wave) {
        // The blender's no-state fallback is WaveKey::Data's own defaults.
        const core::WaveKey::Data defaults;
        setStateField(key.get(), StateFieldId::WaveSpeed, defaults.speed(), false);
        setStateField(key.get(), StateFieldId::WaveCrest, defaults.crest(), false);
        setStateField(key.get(), StateFieldId::WaveDualAngle, defaults.dualAngleDeg(), false);
        setStateField(key.get(), StateFieldId::WaveDualScale, defaults.dualScale(), false);
        setStateField(key.get(), StateFieldId::WaveTimeOffset, defaults.timeOffset(), false);
        setStateField(key.get(), StateFieldId::WaveRipple, 0.0, true);
    }
    return key;
}

bool hasTimeline(const core::ObjectNode* aNode) {
    return aNode && aNode->timeLine() != nullptr;
}

bool supportsImagePayload(const core::ObjectNode* aNode, int aFrame) {
    if (!hasTimeline(aNode))
        return false;
    const core::TimeLine* line = aNode->timeLine();
    return line->baseValue(core::TimeKeyType_Image) != nullptr
        || line->hasTimeKey(core::TimeKeyType_Image, aFrame);
}

bool supportsPoseKey(const core::TimeLine& aLine, int aFrame) {
    return aLine.current().bone().areaKey() != nullptr
        || aLine.hasTimeKey(core::TimeKeyType_Pose, aFrame);
}

bool supportsFfdKey(const core::ObjectNode* aNode, const core::TimeLine& aLine, int aFrame) {
    return (aNode && aNode->hasAnyMesh())
        || aLine.hasTimeKey(core::TimeKeyType_FFD, aFrame);
}

bool supportsBlend(const core::ObjectNode* aNode) {
    const core::Renderer* renderer = aNode ? aNode->renderer() : nullptr;
    return renderer && renderer->hasBlendMode();
}

bool supportsClipped(const core::ObjectNode* aNode) {
    return aNode && aNode->renderer() != nullptr;
}

bool supportsFilter(const core::ObjectNode* aNode, core::TimeKeyType aType) {
    const core::TimeLine* line = aNode ? aNode->timeLine() : nullptr;
    return line && core::isFilterType(aType) && line->hasFilter(aType);
}

bool supportsFilterMask(const core::ObjectNode* aNode) {
    return hasTimeline(aNode);
}

bool rowSupports(PropertyId aProperty, const core::ObjectNode* aNode, int aFrame) {
    if (!hasTimeline(aNode))
        return false;
    const core::TimeLine* line = aNode->timeLine();
    switch (aProperty) {
    case PropertyId::ImageOffset:
        return aNode->hasAnyImage() || line->hasTimeKey(core::TimeKeyType_Image, aFrame);
    case PropertyId::ImagePayload:
        return aNode->hasAnyImage() || line->hasTimeKey(core::TimeKeyType_Image, aFrame);
    case PropertyId::Pose:
        return supportsPoseKey(*line, aFrame);
    case PropertyId::Ffd:
        return supportsFfdKey(aNode, *line, aFrame);
    case PropertyId::Blend:
        return supportsBlend(aNode);
    case PropertyId::Clipped:
        return supportsClipped(aNode);
    default:
        return true;
    }
}

bool editSupports(PropertyId aProperty, const core::ObjectNode* aNode, int aFrame) {
    if (!hasTimeline(aNode))
        return false;
    const core::TimeLine* line = aNode->timeLine();
    switch (aProperty) {
    case PropertyId::ImagePayload:
        return supportsImagePayload(aNode, aFrame);
    case PropertyId::Pose:
        return supportsPoseKey(*line, aFrame);
    case PropertyId::Ffd:
        return supportsFfdKey(aNode, *line, aFrame);
    case PropertyId::Blend:
        return supportsBlend(aNode);
    case PropertyId::Clipped:
        return supportsClipped(aNode);
    case PropertyId::ImageOffset:
    case PropertyId::Move:
    case PropertyId::Rotate:
    case PropertyId::Scale:
    case PropertyId::Shear:
    case PropertyId::Depth:
    case PropertyId::Opacity:
    case PropertyId::Hsv:
    case PropertyId::Blur:
    case PropertyId::Wave:
    case PropertyId::Outline:
    case PropertyId::Mask:
    case PropertyId::FilterStack:
        return true;
    }
    return false;
}

TargetKeyState targetKeyState(const core::TimeLine& aLine, core::TimeKeyType aType, int aFrame,
                              bool aImageStructural) {
    TargetKeyState out;
    if (aType == core::TimeKeyType_Image && aImageStructural) {
        out.staticState = aLine.map(core::TimeKeyType_Image).isEmpty();
        out.keyed = aLine.hasTimeKey(core::TimeKeyType_Image, aFrame);
        out.animated = !out.staticState && !out.keyed;
        return out;
    }
    if (core::TimeLine::usesChannelTracks(aType)) {
        const core::PropertyTrack* prop = aLine.property(aType);
        bool any = false;
        bool atFrame = false;
        if (prop) {
            for (int c = 0; c < prop->channelCount(); ++c) {
                const core::ChannelTrack* track = prop->channel(c);
                if (track && !track->isEmpty())
                    any = true;
                if (track && track->hasKey(aFrame))
                    atFrame = true;
            }
            if (prop->state().keyCount() > 0)
                any = true;
            if (prop->state().keyAt(aFrame) != nullptr)
                atFrame = true;
        }
        out.staticState = !any;
        out.keyed = atFrame;
        out.animated = any && !atFrame;
        return out;
    }
    if (aType == core::TimeKeyType_Image) {
        const bool any = !aLine.map(core::TimeKeyType_Image).isEmpty();
        out.staticState = !any;
        out.keyed = aLine.hasTimeKey(core::TimeKeyType_Image, aFrame);
        out.animated = any && !out.keyed;
        return out;
    }
    const bool any = !aLine.map(aType).isEmpty();
    out.staticState = !any;
    out.keyed = aLine.hasTimeKey(aType, aFrame);
    out.animated = any && !out.keyed;
    return out;
}

KeyStateCounts aggregateKeyState(const QVector<const core::TimeLine*>& aLines,
                                 core::TimeKeyType aType, int aFrame,
                                 bool aImageStructural) {
    KeyStateCounts counts;
    for (const core::TimeLine* line : aLines) {
        if (!line)
            continue;
        const TargetKeyState state = targetKeyState(*line, aType, aFrame, aImageStructural);
        ++counts.supported;
        if (state.keyed)
            ++counts.keyedCount;
        else if (state.animated)
            ++counts.animatedCount;
        else
            ++counts.staticCount;
    }
    return counts;
}

QString keyStateString(const KeyStateCounts& aCounts) {
    if (aCounts.supported <= 0)
        return QString();
    if (aCounts.keyedCount == aCounts.supported)
        return QStringLiteral("keyed");
    if (aCounts.animatedCount == aCounts.supported)
        return QStringLiteral("animated");
    if (aCounts.staticCount == aCounts.supported)
        return QStringLiteral("static");
    return QStringLiteral("mixed");
}

QString keyStateCountsText(const KeyStateCounts& aCounts) {
    if (aCounts.supported <= 0)
        return QString();
    const auto tr = [](const char* aText) {
        return QCoreApplication::translate("gui::prop::InspectorViewModel", aText);
    };
    auto part = [&](int aCount, const char* aOne, const char* aMany) {
        return QStringLiteral("%1 %2").arg(aCount).arg(tr(aCount == 1 ? aOne : aMany));
    };
    QStringList parts;
    if (aCounts.keyedCount > 0)
        parts.append(part(aCounts.keyedCount, "keyed", "keyed"));
    if (aCounts.animatedCount > 0)
        parts.append(part(aCounts.animatedCount, "animated", "animated"));
    if (aCounts.staticCount > 0)
        parts.append(part(aCounts.staticCount, "static", "static"));
    return parts.join(QStringLiteral(", "));
}

void pushUniqueTarget(core::TimeLineEvent& aEvent, core::ObjectNode& aNode,
                      const core::TimeKeyPos& aPos) {
    for (const core::TimeLineEvent::Target& target : aEvent.targets()) {
        if (target.node == &aNode && target.pos.type() == aPos.type()
            && target.pos.index() == aPos.index()
            && target.pos.component() == aPos.component()) {
            return;
        }
    }
    aEvent.pushTarget(aNode, aPos);
}

void pushUniqueKeyTarget(core::TimeLineEvent& aEvent, core::ObjectNode& aNode,
                         core::TimeLine& aLine, core::TimeKeyType aType, int aFrame,
                         int aComponent) {
    pushUniqueTarget(aEvent, aNode, core::TimeKeyPos(aLine, aType, aFrame, aComponent));
}

void pushUniqueBaseTarget(core::TimeLineEvent& aEvent, core::ObjectNode& aNode,
                          core::TimeKeyType aType) {
    for (const core::TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
        if (target.node == &aNode && target.pos.type() == aType)
            return;
    }
    aEvent.pushBaseValueTarget(aNode, aType);
}

} // namespace prop
} // namespace ctrl
