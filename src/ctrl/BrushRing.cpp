#include "ctrl/BrushRing.h"

#include <algorithm>

#include "gui/theme/Colors.h"

namespace ctrl {

namespace {

// The footprint's stroke: the weight the four legacy draws used, so a ring is as readable
// as it was - only its COUNT changed.
constexpr float kRingWidth = 1.2f;
constexpr float kMinRadius = 1.0f;
// The resting ring is a hint, not ink: a solid accent ring at full opacity over white art
// would read as a drawn circle. 180/255 is the alpha the bone cursor already carried.
constexpr int kRestingAlpha = 180;

} // namespace

void paintBrushRing(
    QPainter& aPainter, const QPointF& aCenter, float aRadius, float aHardness,
    bool aSizeDialActive, bool aPressed, bool aDotted, bool aSmooth
) {
    if (!(aRadius > 0.0f))
        return;

    float radius = aRadius;
    if (brushRingState(aSizeDialActive) == BrushRingState::Core) {
        // hardness is the fraction of the radius at full strength (ctrl::brushFalloff)
        radius = aRadius * std::min(std::max(aHardness, 0.0f), 1.0f);
    }
    if (radius < kMinRadius)
        return;

    const theme::Colors& colors = theme::Colors::current();
    QColor ink = aPressed ? colors.text : colors.accentBright;
    if (!aPressed)
        ink.setAlpha(kRestingAlpha);

    aPainter.setBrush(Qt::NoBrush);
    aPainter.setPen(QPen(
        ink, kRingWidth,
        aSmooth ? Qt::DashLine : (aDotted ? Qt::DotLine : Qt::SolidLine)
    ));
    aPainter.drawEllipse(aCenter, qreal(radius), qreal(radius));
}

} // namespace ctrl
