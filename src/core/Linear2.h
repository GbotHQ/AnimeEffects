#ifndef CORE_LINEAR2_H
#define CORE_LINEAR2_H

#include <cmath>
#include <QMatrix4x4>
#include <QVector2D>

namespace core {

// A 2x2 linear map of the XY plane: the part of a bone's world frame that
// rotation and scale accumulate, and the canonical local linear part of an
// object's affine transform.
//
// Layout: columns are (xx, yx) and (xy, yy); map(x, y) = (xx*x + xy*y,
// yx*x + yy*y). The column-vector convention matches QMatrix4x4.
//
// General local affine convention (translation + full 2x2 + centroid):
//
//     L(p) = pos + A * (p + centroid)
//     L_matrix = T(pos) * A * T(centroid)
//
// The animation parameterization is the decomposed scalar channel set
//
//     A = R(theta) * S(sx, sy) * Sh(k),   Sh(k) = [[1, k], [0, 1]]
//
// where Rotate stores theta, Scale stores (sx, sy) and Shear stores k. With
// signed scale this spans every invertible 2x2 matrix, reflections included.
//
// Conventions:
//   * CANONICAL DECOMPOSITION chooses sx > 0, theta = atan2(yx, xx), signed
//     sy = det / sx (sy < 0 means a reflection) and k = dot(col0, col1) / sx^2.
//     It is the one canonical form used when converting an arbitrary matrix;
//     loaded/authored legacy channels keep their stored signed sx/sy exactly and
//     are never rewritten through it.
//   * A reflection transition is inherently singular in any continuous
//     determinant parameterization: changing det sign passes through sx*sy == 0
//     (or a zero scale). It is legal to load/render/author a reflection, but an
//     operation that must invert or decompose rejects the singular crossing.
//   * SINGULARITY is relative: |det(A)| <= eps * ||A||_F^2 or a non-finite
//     entry. One shared guard (kRelativeDetEpsilon) is used by inversion,
//     canonical decomposition, the SRT parent/pivot checks and the translation
//     gesture. Loading/rendering a singular matrix stays allowed (flat layers
//     exist and the renderer draws what the matrix says); only operations that
//     claim an inverse reject it.
class Linear2 {
public:
    // Relative determinant threshold: |det| <= eps * (xx^2+xy^2+yx^2+yy^2).
    // This is scale invariant (a uniformly tiny matrix remains invertible) and
    // rejects ill-conditioned matrices whose determinant is negligible beside
    // the entries (e.g. diag(1, 1e-9)).
    static constexpr double kRelativeDetEpsilon = 1.0e-7;

    float xx, xy;
    float yx, yy;

    Linear2(float aXX = 1.0f, float aXY = 0.0f, float aYX = 0.0f, float aYY = 1.0f):
        xx(aXX), xy(aXY), yx(aYX), yy(aYY) {}

    static Linear2 rotation(float aRadians);
    static Linear2 scaling(const QVector2D& aScale) {
        return Linear2(aScale.x(), 0.0f, 0.0f, aScale.y());
    }
    // Horizontal shear Sh(k): map(x, y) = (x + k*y, y).
    static Linear2 shear(float aShear) {
        return Linear2(1.0f, aShear, 0.0f, 1.0f);
    }
    // The canonical A = R(theta) * S(sx, sy) * Sh(k).
    static Linear2 fromRotateScaleShear(
        float aRotateRadians, const QVector2D& aScale, float aShear = 0.0f
    ) {
        return rotation(aRotateRadians) * scaling(aScale) * shear(aShear);
    }

    struct Decomposition {
        float rotate = 0.0f;
        QVector2D scale = QVector2D(1.0f, 1.0f);
        float shear = 0.0f;
    };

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
    bool isFinite() const {
        return std::isfinite(xx) && std::isfinite(xy)
            && std::isfinite(yx) && std::isfinite(yy);
    }
    float determinant() const { return xx * yy - xy * yx; }
    float normSquared() const { return xx * xx + xy * xy + yx * yx + yy * yy; }

    // The shared finite + relative-invertibility guard.
    bool isInvertible(
        double aRelativeEpsilon = kRelativeDetEpsilon
    ) const;

    // The inverse in float, using the shared relative guard.
    bool inverted(Linear2& aOut) const;

    // Canonical decomposition A = R(theta) * S(sx, sy) * Sh(k), sx > 0,
    // signed sy (negative = reflection). Rejects non-finite / singular maps.
    bool decomposeCanonical(
        Decomposition& aOut, double aRelativeEpsilon = kRelativeDetEpsilon
    ) const;
    static Linear2 compose(float aRotateRadians, const QVector2D& aScale, float aShear);
    static Linear2 compose(const Decomposition& aDecomposition) {
        return compose(aDecomposition.rotate, aDecomposition.scale, aDecomposition.shear);
    }

    // The affine map built from this linear part and a translation, in the
    // column-vector convention every matrix in the renderer uses.
    QMatrix4x4 toMatrix4(const QVector2D& aTranslation) const;
};

// Double-precision 2x2 linear inverse with the SAME shared relative guard. Used
// by drag/pivot math so a local displacement keeps double precision until the
// final float store. aOut is row-major [xx, xy, yx, yy].
bool invertLinear2(
    double aXX, double aXY, double aYX, double aYY, double aOut[4],
    double aRelativeEpsilon = Linear2::kRelativeDetEpsilon
);

// Inverse of a 2D affine QMatrix4x4 (rotation/scale/shear/translation in XY,
// z unchanged) using the shared relative linear guard. Rejects non-finite or
// singular matrices instead of returning a garbage inverse.
bool invertAffineMatrix4(
    const QMatrix4x4& aMatrix, QMatrix4x4& aOut,
    double aRelativeEpsilon = Linear2::kRelativeDetEpsilon
);

} // namespace core

#endif // CORE_LINEAR2_H
