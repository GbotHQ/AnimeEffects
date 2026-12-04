#ifndef CORE_LINEAR2_H
#define CORE_LINEAR2_H

#include <cmath>
#include <QMatrix4x4>
#include <QVector2D>

namespace core {

// A 2x2 linear map of the XY plane: the part of a bone's world frame that
// rotation and scale accumulate.
//
// A per-bone scale VECTOR cannot compose through a rotated parent: scaling a
// rotated child by (sx, sy) in its own axes is not a component-wise product of
// the ancestors' factors. The bone tree therefore carries the full linear part,
// which also represents the shear a non-uniform scale produces under a rotation.
// With no authored scale the part is a pure rotation and every consumer takes
// the legacy float path, so existing files render bit-identically.
class Linear2 {
public:
    float xx, xy;
    float yx, yy;

    Linear2(float aXX = 1.0f, float aXY = 0.0f, float aYX = 0.0f, float aYY = 1.0f):
        xx(aXX), xy(aXY), yx(aYX), yy(aYY) {}

    static Linear2 rotation(float aRadians);
    static Linear2 scaling(const QVector2D& aScale) {
        return Linear2(aScale.x(), 0.0f, 0.0f, aScale.y());
    }

    QVector2D map(const QVector2D& aVec) const {
        return QVector2D(xx * aVec.x() + xy * aVec.y(), yx * aVec.x() + yy * aVec.y());
    }

    Linear2 operator*(const Linear2& aRhs) const {
        return Linear2(
            xx * aRhs.xx + xy * aRhs.yx, xx * aRhs.xy + xy * aRhs.yy,
            yx * aRhs.xx + yy * aRhs.yx, yx * aRhs.xy + yy * aRhs.yy
        );
    }

    bool isIdentity() const { return xx == 1.0f && xy == 0.0f && yx == 0.0f && yy == 1.0f; }

    // The inverse, for mapping a world-space drag back into a bone's local
    // frame. Returns false for a singular map (a zero scale), in which case the
    // caller must fall back to the rotation-only angle.
    bool inverted(Linear2& aOut) const {
        const float det = xx * yy - xy * yx;
        if (std::abs(det) < 1.0e-12f) {
            return false;
        }
        const float inv = 1.0f / det;
        aOut = Linear2(yy * inv, -xy * inv, -yx * inv, xx * inv);
        return true;
    }

    // The affine map built from this linear part and a translation, in the
    // column-vector convention every matrix in the renderer uses.
    QMatrix4x4 toMatrix4(const QVector2D& aTranslation) const;
};

} // namespace core

#endif // CORE_LINEAR2_H
