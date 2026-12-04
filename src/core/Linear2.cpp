#include <QtMath>

#include "core/Linear2.h"

namespace core {

Linear2 Linear2::rotation(float aRadians) {
    const float s = qSin(aRadians);
    const float c = qCos(aRadians);
    return Linear2(c, -s, s, c);
}

QMatrix4x4 Linear2::toMatrix4(const QVector2D& aTranslation) const {
    return QMatrix4x4(
        xx, xy, 0.0f, aTranslation.x(),
        yx, yy, 0.0f, aTranslation.y(),
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    );
}

} // namespace core
