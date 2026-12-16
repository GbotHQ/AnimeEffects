#ifndef CTRL_PROP_PROPERTYREAD_H
#define CTRL_PROP_PROPERTYREAD_H

#include "ctrl/prop/PropertyDefinition.h"
#include "core/TimeInfo.h"
#include "core/TimeLine.h"
#include "core/ImageKey.h"
#include "core/BlurKey.h"
#include "core/WaveKey.h"
#include "core/OutlineKey.h"
#include <QVector2D>
#include "core/StateKey.h"

namespace ctrl {
namespace prop {

// Per-target reads, matching the existing inspector row semantics: an exact key
// at the frame first, the played (blended) value when the channel is animated,
// and the channel base otherwise. The read is derived from the document and the
// project's TimeInfo, never from the renderer's transient expansion cache.
float readChannelValue(const core::TimeLine& aLine, const core::TimeInfo& aTime,
                       core::TimeKeyType aType, int aComponent);

// The Image structural state key that plays at the frame (exact key, last key
// at or before it, or the base ImageKey), or null when there is no payload.
const core::ImageKey* imageKeyAt(const core::TimeLine& aLine, int aFrame);
QString readImageAssetName(const core::TimeLine& aLine, int aFrame);
int readImageCellSize(const core::TimeLine& aLine, int aFrame);
QVector2D readImageOffset(const core::TimeLine& aLine, const core::TimeInfo& aTime);

// The shape shown for a Wave property at the frame: channel values from the
// tracks plus the sampled shape state (or the WaveKey::Data defaults when no
// state exists anywhere), exactly what TimeKeyBlender samples.
core::WaveKey::Data readWaveData(const core::TimeLine& aLine, const core::TimeInfo& aTime);
core::BlurKey::Data readBlurData(const core::TimeLine& aLine, const core::TimeInfo& aTime);
core::OutlineKey::Data readOutlineData(const core::TimeLine& aLine, const core::TimeInfo& aTime);

// Whether every value in a list of floats is exactly equal (storage equality,
// not a display-precision epsilon).
bool allEqual(const QVector<float>& aValues, float* aFirst);

} // namespace prop
} // namespace ctrl

#endif // CTRL_PROP_PROPERTYREAD_H
