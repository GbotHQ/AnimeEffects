#include "ctrl/srt/srt_AffineSolve.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "core/Linear2.h"

namespace ctrl {
namespace srt {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kAxisPointerEpsilon = 1.0e-6;

bool finiteDouble(double aValue) { return std::isfinite(aValue); }

bool finiteFloat(double aValue) {
    if (!std::isfinite(aValue)) {
        return false;
    }
    const float value = float(aValue);
    return std::isfinite(value);
}

void multiply2(const double aLhs[4], const double aRhs[4], double aOut[4]) {
    const double out[4] = {
        aLhs[0] * aRhs[0] + aLhs[1] * aRhs[2],
        aLhs[0] * aRhs[1] + aLhs[1] * aRhs[3],
        aLhs[2] * aRhs[0] + aLhs[3] * aRhs[2],
        aLhs[2] * aRhs[1] + aLhs[3] * aRhs[3]
    };
    for (int i = 0; i < 4; ++i) {
        aOut[i] = out[i];
    }
}

bool invertible2(const double aMatrix[4], double aOutInverse[4]) {
    return core::invertLinear2(
        aMatrix[0], aMatrix[1], aMatrix[2], aMatrix[3], aOutInverse,
        core::Linear2::kRelativeDetEpsilon
    );
}

void localLinearFromParams(const AffineBase& aBase, double aOut[4]) {
    const double cr = std::cos(double(aBase.rotate));
    const double sr = std::sin(double(aBase.rotate));
    const double sx = double(aBase.scale.x());
    const double sy = double(aBase.scale.y());
    const double k = double(aBase.shear);
    // R(theta) * S(sx, sy) * Sh(k)
    aOut[0] = cr * sx;
    aOut[1] = cr * sx * k - sr * sy;
    aOut[2] = sr * sx;
    aOut[3] = sr * sx * k + cr * sy;
}

void rotation2(double aRadians, double aOut[4]) {
    const double c = std::cos(aRadians);
    const double s = std::sin(aRadians);
    aOut[0] = c;
    aOut[1] = -s;
    aOut[2] = s;
    aOut[3] = c;
}

double wrapPi(double aAngle) {
    double value = std::fmod(aAngle + kPi, 2.0 * kPi);
    if (value < 0.0) {
        value += 2.0 * kPi;
    }
    return value - kPi;
}

double nearestEquivalent(double aAngle, double aReference) {
    return aReference + wrapPi(aAngle - aReference);
}

bool isRotation2(const double aMatrix[4], double aTolerance = 1.0e-5) {
    const double n0 = aMatrix[0] * aMatrix[0] + aMatrix[2] * aMatrix[2];
    const double n1 = aMatrix[1] * aMatrix[1] + aMatrix[3] * aMatrix[3];
    const double dot = aMatrix[0] * aMatrix[1] + aMatrix[2] * aMatrix[3];
    const double det = aMatrix[0] * aMatrix[3] - aMatrix[1] * aMatrix[2];
    return std::abs(n0 - 1.0) <= aTolerance
        && std::abs(n1 - 1.0) <= aTolerance
        && std::abs(dot) <= aTolerance
        && std::abs(det - 1.0) <= aTolerance;
}

bool assignValues(AffineSolved& aOut) {
    return finiteFloat(aOut.values.rotate)
        && finiteFloat(aOut.values.scale.x())
        && finiteFloat(aOut.values.scale.y())
        && finiteFloat(aOut.values.shear);
}

} // namespace

bool setupAffineSolve(
    const AffineBase& aBase, const QMatrix4x4& aParent, AffineSolveContext& aOut
) {
    aOut = AffineSolveContext();
    const float parentEntries[6] = {
        aParent(0, 0), aParent(0, 1), aParent(1, 0),
        aParent(1, 1), aParent(0, 3), aParent(1, 3)
    };
    for (float value : parentEntries) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    if (!std::isfinite(aBase.rotate) || !std::isfinite(aBase.scale.x())
        || !std::isfinite(aBase.scale.y()) || !std::isfinite(aBase.shear)
        || !std::isfinite(aBase.pos.x()) || !std::isfinite(aBase.pos.y())
        || !std::isfinite(aBase.centroid.x()) || !std::isfinite(aBase.centroid.y())) {
        return false;
    }

    for (int i = 0; i < 6; ++i) {
        aOut.parent[i] = double(parentEntries[i]);
    }
    if (!invertible2(aOut.parent, aOut.parentInv)) {
        return false;
    }
    localLinearFromParams(aBase, aOut.localA);
    double localInv[4];
    if (!invertible2(aOut.localA, localInv)) {
        return false;
    }
    aOut.base = aBase;
    aOut.valid = true;
    return true;
}

bool localPositionFromWorldLinear(
    const AffineSolveContext& aContext, const double aWorldLinear[4],
    const QVector2D& aPivotWorld, QVector2D& aOutPos
) {
    if (!aContext.valid) {
        return false;
    }
    const double* p = aContext.parent;
    const double* pinv = aContext.parentInv;
    const double qx = double(aPivotWorld.x());
    const double qy = double(aPivotWorld.y());
    const double px = p[4];
    const double py = p[5];
    const double posX = double(aContext.base.pos.x());
    const double posY = double(aContext.base.pos.y());
    // P(pos)
    const double worldX = p[0] * posX + p[1] * posY + px;
    const double worldY = p[2] * posX + p[3] * posY + py;
    // G fixes q: G(x) = q + G_lin * (x - q).
    const double dx = worldX - qx;
    const double dy = worldY - qy;
    const double gx = qx + aWorldLinear[0] * dx + aWorldLinear[1] * dy;
    const double gy = qy + aWorldLinear[2] * dx + aWorldLinear[3] * dy;
    // H(pos) = P^-1 * G(P(pos)).
    const double localX = pinv[0] * (gx - px) + pinv[1] * (gy - py);
    const double localY = pinv[2] * (gx - px) + pinv[3] * (gy - py);
    if (!finiteDouble(localX) || !finiteDouble(localY)
        || !finiteFloat(localX) || !finiteFloat(localY)) {
        return false;
    }
    aOutPos = QVector2D(float(localX), float(localY));
    return true;
}

bool solveWorldRotation(
    const AffineSolveContext& aContext, double aWorldRadians, AffineSolved& aOut
) {
    aOut = AffineSolved();
    if (!aContext.valid || !finiteDouble(aWorldRadians)) {
        return false;
    }

    double rot[4];
    rotation2(aWorldRadians, rot);
    double h[4];
    multiply2(aContext.parentInv, rot, h);
    double hFinal[4];
    multiply2(h, aContext.parent, hFinal);
    for (double value : hFinal) {
        if (!finiteDouble(value)) {
            return false;
        }
    }

    // Similarity parent: H is a rotation, so A' = R(phi) * A leaves the
    // decomposed scale/shear unchanged and only rotates. Keep the continuous
    // angle (a signed world angle is reversed by an orientation-reversing
    // parent) so a multi-turn drag keeps the same authored channel value.
    if (isRotation2(hFinal)) {
        const double detP = aContext.parent[0] * aContext.parent[3]
            - aContext.parent[1] * aContext.parent[2];
        double phi = detP >= 0.0 ? aWorldRadians : -aWorldRadians;
        double expected[4];
        rotation2(phi, expected);
        double error = 0.0;
        for (int i = 0; i < 4; ++i) {
            error = std::max(error, std::abs(expected[i] - hFinal[i]));
        }
        if (error > 1.0e-3) {
            phi = std::atan2(hFinal[2], hFinal[0]);
        }
        aOut.values.rotate = float(double(aContext.base.rotate) + phi);
        aOut.values.scale = aContext.base.scale;
        aOut.values.shear = aContext.base.shear;
        aOut.activeMask = kAffineChannelRotate;
        return assignValues(aOut);
    }

    double aNew[4];
    multiply2(hFinal, aContext.localA, aNew);
    for (double value : aNew) {
        if (!finiteDouble(value)) {
            return false;
        }
    }
    double det = aNew[0] * aNew[3] - aNew[1] * aNew[2];
    double normSq = aNew[0] * aNew[0] + aNew[1] * aNew[1]
        + aNew[2] * aNew[2] + aNew[3] * aNew[3];
    if (!finiteDouble(det) || !finiteDouble(normSq) || normSq <= 0.0
        || std::abs(det) <= core::Linear2::kRelativeDetEpsilon * normSq) {
        return false;
    }
    const double sxPos = std::hypot(aNew[0], aNew[2]);
    if (!finiteDouble(sxPos) || sxPos <= 0.0) {
        return false;
    }
    const double syRaw = det / sxPos;
    const double thetaCanonical = std::atan2(aNew[2], aNew[0]);
    const double shear = (aNew[0] * aNew[1] + aNew[2] * aNew[3]) / (sxPos * sxPos);
    if (!finiteDouble(syRaw) || !finiteDouble(thetaCanonical) || !finiteDouble(shear)) {
        return false;
    }

    // Two equivalent branches: (theta, sx>0, sy, k) and
    // (theta+pi, -sx, -sy, k). Prefer the one whose scale signs match the
    // authored press values; when the determinant sign changed (a reflection
    // crossing) pick the closer angle instead so an axis flip keeps the other
    // axis and the rotation continuous.
    const double baseSx = double(aContext.base.scale.x());
    const double baseSy = double(aContext.base.scale.y());
    const bool canonicalMatches =
        (sxPos > 0.0) == (baseSx > 0.0) && (syRaw > 0.0) == (baseSy > 0.0);
    const bool flippedMatches =
        (-sxPos > 0.0) == (baseSx > 0.0) && (-syRaw > 0.0) == (baseSy > 0.0);
    bool useFlipped = false;
    if (canonicalMatches != flippedMatches) {
        useFlipped = flippedMatches;
    } else {
        const double canonicalAngle = nearestEquivalent(
            thetaCanonical, double(aContext.base.rotate)
        );
        const double flippedAngle = nearestEquivalent(
            thetaCanonical + kPi, double(aContext.base.rotate)
        );
        useFlipped = std::abs(flippedAngle - double(aContext.base.rotate))
            < std::abs(canonicalAngle - double(aContext.base.rotate));
    }
    const double rawAngle = useFlipped ? thetaCanonical + kPi : thetaCanonical;
    const double angle = nearestEquivalent(rawAngle, double(aContext.base.rotate));
    aOut.values.rotate = float(angle);
    aOut.values.scale = QVector2D(
        float(useFlipped ? -sxPos : sxPos), float(useFlipped ? -syRaw : syRaw)
    );
    aOut.values.shear = float(shear);
    aOut.activeMask = kAffineChannelRotate | kAffineChannelScaleX
        | kAffineChannelScaleY | kAffineChannelShear;
    return assignValues(aOut);
}

bool solveUniformScale(
    const AffineSolveContext& aContext, double aFactor, AffineSolved& aOut
) {
    aOut = AffineSolved();
    if (!aContext.valid || !finiteDouble(aFactor) || aFactor == 0.0) {
        return false;
    }
    double aNew[4] = {
        aFactor * aContext.localA[0], aFactor * aContext.localA[1],
        aFactor * aContext.localA[2], aFactor * aContext.localA[3]
    };
    for (double value : aNew) {
        if (!finiteDouble(value)) {
            return false;
        }
    }
    double inv[4];
    if (!invertible2(aNew, inv)) {
        return false;
    }
    aOut.values.rotate = aContext.base.rotate;
    aOut.values.scale = QVector2D(
        float(double(aContext.base.scale.x()) * aFactor),
        float(double(aContext.base.scale.y()) * aFactor)
    );
    aOut.values.shear = aContext.base.shear;
    aOut.activeMask = kAffineChannelScaleX | kAffineChannelScaleY;
    return assignValues(aOut);
}

bool solveAxisScale(
    const AffineSolveContext& aContext, int aAxis, double aFactor, AffineSolved& aOut
) {
    aOut = AffineSolved();
    if (!aContext.valid || !finiteDouble(aFactor) || aFactor == 0.0
        || (aAxis != 0 && aAxis != 1)) {
        return false;
    }
    double aNew[4];
    if (aAxis == 0) {
        // A * diag(s, 1): scale the first content axis.
        aNew[0] = aContext.localA[0] * aFactor;
        aNew[1] = aContext.localA[1];
        aNew[2] = aContext.localA[2] * aFactor;
        aNew[3] = aContext.localA[3];
    } else {
        // A * diag(1, s): scale the second content axis.
        aNew[0] = aContext.localA[0];
        aNew[1] = aContext.localA[1] * aFactor;
        aNew[2] = aContext.localA[2];
        aNew[3] = aContext.localA[3] * aFactor;
    }
    for (double value : aNew) {
        if (!finiteDouble(value)) {
            return false;
        }
    }
    double inv[4];
    if (!invertible2(aNew, inv)) {
        return false;
    }

    aOut.values.rotate = aContext.base.rotate;
    if (aAxis == 0) {
        aOut.values.scale = QVector2D(
            float(double(aContext.base.scale.x()) * aFactor),
            aContext.base.scale.y()
        );
        aOut.values.shear = float(double(aContext.base.shear) / aFactor);
        aOut.activeMask = kAffineChannelScaleX;
        if (aContext.base.shear != 0.0f) {
            aOut.activeMask |= kAffineChannelShear;
        }
    } else {
        aOut.values.scale = QVector2D(
            aContext.base.scale.x(),
            float(double(aContext.base.scale.y()) * aFactor)
        );
        aOut.values.shear = float(double(aContext.base.shear) * aFactor);
        aOut.activeMask = kAffineChannelScaleY;
        if (aContext.base.shear != 0.0f) {
            aOut.activeMask |= kAffineChannelShear;
        }
    }
    return assignValues(aOut);
}

bool setupAxisPointer(
    const AffineSolveContext& aContext, int aAxis,
    const QVector2D& aPivotWorld, const QVector2D& aPressWorld, AxisPointer& aOut
) {
    aOut = AxisPointer();
    if (!aContext.valid || (aAxis != 0 && aAxis != 1)
        || !std::isfinite(aPivotWorld.x()) || !std::isfinite(aPivotWorld.y())
        || !std::isfinite(aPressWorld.x()) || !std::isfinite(aPressWorld.y())) {
        return false;
    }
    double b[4];
    multiply2(aContext.parent, aContext.localA, b);
    double invB[4];
    if (!invertible2(b, invB)) {
        return false;
    }
    const double dx = double(aPressWorld.x()) - double(aPivotWorld.x());
    const double dy = double(aPressWorld.y()) - double(aPivotWorld.y());
    const double ux = invB[0] * dx + invB[1] * dy;
    const double uy = invB[2] * dx + invB[3] * dy;
    const double axisValue = aAxis == 0 ? ux : uy;
    if (!finiteDouble(axisValue) || std::abs(axisValue) <= kAxisPointerEpsilon) {
        return false;
    }
    for (int i = 0; i < 4; ++i) {
        aOut.invB[i] = invB[i];
    }
    aOut.pressAxis = axisValue;
    aOut.axis = aAxis;
    aOut.valid = true;
    return true;
}

bool axisPointerFactor(
    const AffineSolveContext& aContext, const AxisPointer& aPointer,
    const QVector2D& aPivotWorld, const QVector2D& aCurrentWorld, double& aOutFactor
) {
    if (!aContext.valid || !aPointer.valid
        || !std::isfinite(aCurrentWorld.x()) || !std::isfinite(aCurrentWorld.y())) {
        return false;
    }
    const double dx = double(aCurrentWorld.x()) - double(aPivotWorld.x());
    const double dy = double(aCurrentWorld.y()) - double(aPivotWorld.y());
    double u = 0.0;
    if (aPointer.axis == 0) {
        u = aPointer.invB[0] * dx + aPointer.invB[1] * dy;
    } else {
        u = aPointer.invB[2] * dx + aPointer.invB[3] * dy;
    }
    if (!finiteDouble(u)) {
        return false;
    }
    const double factor = u / aPointer.pressAxis;
    if (!finiteDouble(factor)) {
        return false;
    }
    aOutFactor = factor;
    return true;
}

} // namespace srt
} // namespace ctrl
