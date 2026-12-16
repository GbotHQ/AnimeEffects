#include <QtMath>

#include "core/Linear2.h"

namespace core {

namespace {

bool finiteLinear4(double aXX, double aXY, double aYX, double aYY) {
    return std::isfinite(aXX) && std::isfinite(aXY)
        && std::isfinite(aYX) && std::isfinite(aYY);
}

bool invertLinear2Impl(
    double aXX, double aXY, double aYX, double aYY, double aOut[4],
    double aRelativeEpsilon
) {
    if (!finiteLinear4(aXX, aXY, aYX, aYY)) {
        return false;
    }
    const double det = aXX * aYY - aXY * aYX;
    const double normSq = aXX * aXX + aXY * aXY + aYX * aYX + aYY * aYY;
    if (!std::isfinite(det) || !std::isfinite(normSq) || normSq <= 0.0
        || std::abs(det) <= aRelativeEpsilon * normSq) {
        return false;
    }
    const double inv = 1.0 / det;
    aOut[0] = aYY * inv;
    aOut[1] = -aXY * inv;
    aOut[2] = -aYX * inv;
    aOut[3] = aXX * inv;
    return finiteLinear4(aOut[0], aOut[1], aOut[2], aOut[3]);
}

} // namespace

Linear2 Linear2::rotation(float aRadians) {
    const float s = qSin(aRadians);
    const float c = qCos(aRadians);
    return Linear2(c, -s, s, c);
}

bool Linear2::isInvertible(double aRelativeEpsilon) const {
    if (!isFinite()) {
        return false;
    }
    const double x = xx;
    const double y = xy;
    const double z = yx;
    const double w = yy;
    const double det = x * w - y * z;
    const double normSq = x * x + y * y + z * z + w * w;
    return std::isfinite(det) && std::isfinite(normSq) && normSq > 0.0
        && std::abs(det) > aRelativeEpsilon * normSq;
}

bool Linear2::inverted(Linear2& aOut) const {
    double inv[4];
    if (!invertLinear2Impl(xx, xy, yx, yy, inv, kRelativeDetEpsilon)) {
        return false;
    }
    const float f0 = float(inv[0]);
    const float f1 = float(inv[1]);
    const float f2 = float(inv[2]);
    const float f3 = float(inv[3]);
    if (!std::isfinite(f0) || !std::isfinite(f1) || !std::isfinite(f2) || !std::isfinite(f3)) {
        return false;
    }
    aOut = Linear2(f0, f1, f2, f3);
    return true;
}

bool Linear2::decomposeCanonical(Decomposition& aOut, double aRelativeEpsilon) const {
    if (!isInvertible(aRelativeEpsilon)) {
        return false;
    }
    const double x = xx;
    const double y = xy;
    const double z = yx;
    const double w = yy;
    const double sx = std::hypot(x, z);
    if (!std::isfinite(sx) || sx <= 0.0) {
        return false;
    }
    const double det = x * w - y * z;
    const double sy = det / sx;
    const double theta = std::atan2(z, x);
    const double k = (x * y + z * w) / (sx * sx);
    if (!std::isfinite(theta) || !std::isfinite(sy) || !std::isfinite(k)) {
        return false;
    }
    const float fRotate = float(theta);
    const float fSx = float(sx);
    const float fSy = float(sy);
    const float fShear = float(k);
    if (!std::isfinite(fRotate) || !std::isfinite(fSx) || !std::isfinite(fSy)
        || !std::isfinite(fShear)) {
        return false;
    }
    aOut.rotate = fRotate;
    aOut.scale = QVector2D(fSx, fSy);
    aOut.shear = fShear;
    return true;
}

Linear2 Linear2::compose(float aRotateRadians, const QVector2D& aScale, float aShear) {
    return fromRotateScaleShear(aRotateRadians, aScale, aShear);
}

QMatrix4x4 Linear2::toMatrix4(const QVector2D& aTranslation) const {
    return QMatrix4x4(
        xx, xy, 0.0f, aTranslation.x(),
        yx, yy, 0.0f, aTranslation.y(),
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    );
}

bool invertLinear2(
    double aXX, double aXY, double aYX, double aYY, double aOut[4],
    double aRelativeEpsilon
) {
    return invertLinear2Impl(aXX, aXY, aYX, aYY, aOut, aRelativeEpsilon);
}

bool invertAffineMatrix4(
    const QMatrix4x4& aMatrix, QMatrix4x4& aOut, double aRelativeEpsilon
) {
    const double m00 = aMatrix(0, 0);
    const double m01 = aMatrix(0, 1);
    const double m02 = aMatrix(0, 2);
    const double m03 = aMatrix(0, 3);
    const double m10 = aMatrix(1, 0);
    const double m11 = aMatrix(1, 1);
    const double m12 = aMatrix(1, 2);
    const double m13 = aMatrix(1, 3);
    const double m20 = aMatrix(2, 0);
    const double m21 = aMatrix(2, 1);
    const double m22 = aMatrix(2, 2);
    const double m23 = aMatrix(2, 3);
    const double m30 = aMatrix(3, 0);
    const double m31 = aMatrix(3, 1);
    const double m32 = aMatrix(3, 2);
    const double m33 = aMatrix(3, 3);
    const double values[16] = {
        m00, m01, m02, m03, m10, m11, m12, m13,
        m20, m21, m22, m23, m30, m31, m32, m33
    };
    for (double value : values) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    // The renderer's world/local matrices are 2D affine: z carries identity and
    // the last row is [0,0,0,1]. Invert the XY linear part with the shared
    // relative guard and map the translation through it.
    if (aMatrix(2, 2) != 1.0f || aMatrix(2, 3) != 0.0f
        || aMatrix(3, 0) != 0.0f || aMatrix(3, 1) != 0.0f
        || aMatrix(3, 2) != 0.0f || aMatrix(3, 3) != 1.0f
        || aMatrix(0, 2) != 0.0f || aMatrix(1, 2) != 0.0f) {
        return false;
    }
    double inv[4];
    if (!invertLinear2Impl(m00, m01, m10, m11, inv, aRelativeEpsilon)) {
        return false;
    }
    const double tx = m03;
    const double ty = m13;
    const double invTx = -(inv[0] * tx + inv[1] * ty);
    const double invTy = -(inv[2] * tx + inv[3] * ty);
    const float f0 = float(inv[0]);
    const float f1 = float(inv[1]);
    const float f2 = float(inv[2]);
    const float f3 = float(inv[3]);
    const float ftx = float(invTx);
    const float fty = float(invTy);
    if (!std::isfinite(f0) || !std::isfinite(f1) || !std::isfinite(f2) || !std::isfinite(f3)
        || !std::isfinite(ftx) || !std::isfinite(fty)) {
        return false;
    }
    aOut = QMatrix4x4(
        f0, f1, 0.0f, ftx,
        f2, f3, 0.0f, fty,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    );
    return true;
}

} // namespace core
