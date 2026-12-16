#include "ctrl/prop/PropertyRead.h"

#include "core/BlurStateKey.h"
#include "core/WaveStateKey.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/PropertyTrack.h"
#include "core/TimeKeyExpans.h"

#include <cmath>

namespace ctrl {
namespace prop {

float readChannelValue(const core::TimeLine& aLine, const core::TimeInfo& aTime,
                       core::TimeKeyType aType, int aComponent) {
    const core::ChannelTrack* track = aLine.channelTrack(aType, aComponent);
    if (!track)
        return 0.0f;
    if (const core::ChannelKey* exact = track->keyAt(aTime.frame.get()))
        return exact->value();
    if (!track->isEmpty())
        return track->sample(aTime);
    return track->baseValue();
}

const core::ImageKey* imageKeyAt(const core::TimeLine& aLine, int aFrame) {
    const core::PropertyTrack* prop = aLine.property(core::TimeKeyType_Image);
    const core::StateKey* state =
        prop ? prop->state().sampleState(aFrame) : nullptr;
    return dynamic_cast<const core::ImageKey*>(state);
}

QString readImageAssetName(const core::TimeLine& aLine, int aFrame) {
    const core::ImageKey* key = imageKeyAt(aLine, aFrame);
    if (!key)
        return QString();
    return key->data().resource() ? key->data().resource()->identifier() : QString();
}

int readImageCellSize(const core::TimeLine& aLine, int aFrame) {
    const core::ImageKey* key = imageKeyAt(aLine, aFrame);
    return key ? key->data().gridMesh().cellSize() : 0;
}

QVector2D readImageOffset(const core::TimeLine& aLine, const core::TimeInfo& aTime) {
    return QVector2D(
        readChannelValue(aLine, aTime, core::TimeKeyType_Image, 0),
        readChannelValue(aLine, aTime, core::TimeKeyType_Image, 1)
    );
}

core::WaveKey::Data readWaveData(const core::TimeLine& aLine, const core::TimeInfo& aTime) {
    core::WaveKey::Data data;
    for (int c = 0; c < 5; ++c) {
        const float value = readChannelValue(aLine, aTime, core::TimeKeyType_Wave, c);
        switch (c) {
        case 0: data.setStrength(value); break;
        case 1: data.setWavelength(value); break;
        case 2: data.setAngleDeg(value); break;
        case 3: data.setPhase(value); break;
        default: data.setMix(value); break;
        }
    }
    const core::PropertyTrack* prop = aLine.property(core::TimeKeyType_Wave);
    if (prop) {
        if (const auto* state = dynamic_cast<const core::WaveStateKey*>(
                prop->state().sampleState(aTime.frame.get()))) {
            data.setSpeed(state->speed());
            data.setCrest(state->crest());
            data.setDualAngleDeg(state->dualAngleDeg());
            data.setDualScale(state->dualScale());
            data.setTimeOffset(state->timeOffset());
            data.setDeform(state->deform());
        }
    }
    return data;
}

core::BlurKey::Data readBlurData(const core::TimeLine& aLine, const core::TimeInfo& aTime) {
    core::BlurKey::Data data;
    data.setBlurX(readChannelValue(aLine, aTime, core::TimeKeyType_Blur, 0));
    data.setBlurY(readChannelValue(aLine, aTime, core::TimeKeyType_Blur, 1));
    data.setAngleDeg(readChannelValue(aLine, aTime, core::TimeKeyType_Blur, 2));
    const core::PropertyTrack* prop = aLine.property(core::TimeKeyType_Blur);
    if (prop) {
        if (const auto* state = dynamic_cast<const core::BlurStateKey*>(
                prop->state().sampleState(aTime.frame.get()))) {
            data.setDirectional(state->directional());
        }
    }
    return data;
}

core::OutlineKey::Data readOutlineData(const core::TimeLine& aLine, const core::TimeInfo& aTime) {
    core::OutlineKey::Data data;
    data.setWidth(readChannelValue(aLine, aTime, core::TimeKeyType_Outline, 0));
    data.setOpacity(readChannelValue(aLine, aTime, core::TimeKeyType_Outline, 1));
    data.setRed(readChannelValue(aLine, aTime, core::TimeKeyType_Outline, 2));
    data.setGreen(readChannelValue(aLine, aTime, core::TimeKeyType_Outline, 3));
    data.setBlue(readChannelValue(aLine, aTime, core::TimeKeyType_Outline, 4));
    return data;
}

bool allEqual(const QVector<float>& aValues, float* aFirst) {
    if (aValues.isEmpty())
        return true;
    if (aFirst)
        *aFirst = aValues.first();
    for (int i = 1; i < aValues.size(); ++i) {
        if (aValues.at(i) != aValues.first())
            return false;
    }
    return true;
}

} // namespace prop
} // namespace ctrl
