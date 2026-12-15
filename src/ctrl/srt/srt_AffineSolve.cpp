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

bool assignValues(AffineValues& aValues) {
    return finiteFloat(aValues.rotate)
        && finiteFloat(aValues.scale.x())
        && finiteFloat(aValues.scale.y())
        && finiteFloat(aValues.shear);
}

bool assignSolved(AffineSolved& aOut) {
    return assignValues(aOut.values);
}

bool assignGroupSolved(GroupAffineSolved& aOut) {
    return assignValues(aOut.values)
        && finiteFloat(aOut.pos.x()) && finiteFloat(aOut.pos.y());
}

// Canonical decomposition A = R(theta) S(sx,sy) Sh(k), sx > 0, signed sy,
// selecting the branch continuous with the authored press scale signs and
// nearest angle. Shared by single-target and group solves.
bool decomposeLocalLinear(
    const double aNew[4], const AffineBase& aBase, AffineValues& aOut
) {
    for (int i = 0; i < 4; ++i) {
        if (!finiteDouble(aNew[i])) {
            return false;
        }
    }
    const double det = aNew[0] * aNew[3] - aNew[1] * aNew[2];
    const double normSq = aNew[0] * aNew[0] + aNew[1] * aNew[1]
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
    const double baseSx = double(aBase.scale.x());
    const double baseSy = double(aBase.scale.y());
    const bool canonicalMatches =
        (sxPos > 0.0) == (baseSx > 0.0) && (syRaw > 0.0) == (baseSy > 0.0);
    const bool flippedMatches =
        (-sxPos > 0.0) == (baseSx > 0.0) && (-syRaw > 0.0) == (baseSy > 0.0);
    bool useFlipped = false;
    if (canonicalMatches != flippedMatches) {
        useFlipped = flippedMatches;
    } else {
        const double canonicalAngle = nearestEquivalent(
            thetaCanonical, double(aBase.rotate)
        );
        const double flippedAngle = nearestEquivalent(
            thetaCanonical + kPi, double(aBase.rotate)
        );
        useFlipped = std::abs(flippedAngle - double(aBase.rotate))
            < std::abs(canonicalAngle - double(aBase.rotate));
    }
    const double rawAngle = useFlipped ? thetaCanonical + kPi : thetaCanonical;
    const double angle = nearestEquivalent(rawAngle, double(aBase.rotate));
    aOut.rotate = float(angle);
    aOut.scale = QVector2D(
        float(useFlipped ? -sxPos : sxPos), float(useFlipped ? -syRaw : syRaw)
    );
    aOut.shear = float(shear);
    return assignValues(aOut);
}

// H = P^-1 * G * P (linear 2x2) with G_lin the world linear gesture.
void localLinearFromWorld(
    const AffineSolveContext& aContext, const double aG[4], double aOutH[4]
) {
    const double* p = aContext.parent;
    const double* pinv = aContext.parentInv;
    double gp[4];
    multiply2(aG, p, gp);
    multiply2(pinv, gp, aOutH);
}

// Local position H(pos) = P^-1 (G(P(pos))) for an affine world gesture
// G(w) = G_lin w + G_t.
bool localPosFromWorldAffine(
    const AffineSolveContext& aContext, const double aG[4], const double aGt[2],
    QVector2D& aOutPos, double aOutWorld[2]
) {
    const double* p = aContext.parent;
    const double* pinv = aContext.parentInv;
    const double posX = double(aContext.base.pos.x());
    const double posY = double(aContext.base.pos.y());
    const double worldX = p[0] * posX + p[1] * posY + p[4];
    const double worldY = p[2] * posX + p[3] * posY + p[5];
    if (aOutWorld) {
        aOutWorld[0] = worldX;
        aOutWorld[1] = worldY;
    }
    const double gx = aG[0] * worldX + aG[1] * worldY + aGt[0];
    const double gy = aG[2] * worldX + aG[3] * worldY + aGt[1];
    const double dx = gx - p[4];
    const double dy = gy - p[5];
    const double localX = pinv[0] * dx + pinv[1] * dy;
    const double localY = pinv[2] * dx + pinv[3] * dy;
    if (!finiteDouble(localX) || !finiteDouble(localY)
        || !finiteFloat(localX) || !finiteFloat(localY)) {
        return false;
    }
    aOutPos = QVector2D(float(localX), float(localY));
    return true;
}

bool sameValue(float aLhs, float aRhs) {
    if (aLhs == aRhs) {
        return true;
    }
    const double scale = std::max(
        1.0, std::max(double(std::fabs(aLhs)), double(std::fabs(aRhs)))
    );
    return std::fabs(double(aLhs) - double(aRhs)) <= 1.0e-6 * scale;
}

quint8 linearChangeMask(const AffineValues& aValues, const AffineBase& aBase) {
    quint8 mask = 0;
    if (!sameValue(aValues.rotate, aBase.rotate)) {
        mask |= kAffineChannelRotate;
    }
    if (!sameValue(aValues.scale.x(), aBase.scale.x())) {
        mask |= kAffineChannelScaleX;
    }
    if (!sameValue(aValues.scale.y(), aBase.scale.y())) {
        mask |= kAffineChannelScaleY;
    }
    if (!sameValue(aValues.shear, aBase.shear)) {
        mask |= kAffineChannelShear;
    }
    return mask;
}

bool nearWorldPivot(const double aWorld[2], const QVector2D& aPivot) {
    const double dx = aWorld[0] - double(aPivot.x());
    const double dy = aWorld[1] - double(aPivot.y());
    return std::hypot(dx, dy) > 1.0e-7;
}

} // namespace

bool setupAffineSolve(
    const AffineBase& aBase, const QMatrix4x4& aParent, AffineSolveContext& aOut,
    bool aRequireLocalInvertible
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
    for (double value : aOut.localA) {
        if (!finiteDouble(value)) {
            return false;
        }
    }
    double localInv[4];
    aOut.localInvertible = invertible2(aOut.localA, localInv);
    if (aRequireLocalInvertible && !aOut.localInvertible) {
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
        return assignSolved(aOut);
    }

    double aNew[4];
    multiply2(hFinal, aContext.localA, aNew);
    if (!decomposeLocalLinear(aNew, aContext.base, aOut.values)) {
        return false;
    }
    aOut.activeMask = kAffineChannelRotate | kAffineChannelScaleX
        | kAffineChannelScaleY | kAffineChannelShear;
    return assignSolved(aOut);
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
    return assignSolved(aOut);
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
    return assignSolved(aOut);
}

bool solveGroupTranslation(
    const AffineSolveContext& aContext, const QVector2D& aWorldDelta,
    GroupAffineSolved& aOut
) {
    aOut = GroupAffineSolved();
    if (!aContext.valid || !std::isfinite(aWorldDelta.x())
        || !std::isfinite(aWorldDelta.y())) {
        return false;
    }
    aOut.values.rotate = aContext.base.rotate;
    aOut.values.scale = aContext.base.scale;
    aOut.values.shear = aContext.base.shear;
    const double dx = double(aWorldDelta.x());
    const double dy = double(aWorldDelta.y());
    const double lx = aContext.parentInv[0] * dx + aContext.parentInv[1] * dy;
    const double ly = aContext.parentInv[2] * dx + aContext.parentInv[3] * dy;
    const double nx = double(aContext.base.pos.x()) + lx;
    const double ny = double(aContext.base.pos.y()) + ly;
    if (!finiteDouble(nx) || !finiteDouble(ny)
        || !finiteFloat(nx) || !finiteFloat(ny)) {
        return false;
    }
    aOut.pos = QVector2D(float(nx), float(ny));
    aOut.activeMask = 0;
    if (aWorldDelta.x() != 0.0f || aWorldDelta.y() != 0.0f) {
        aOut.activeMask = kAffineChannelMoveX | kAffineChannelMoveY;
    }
    return assignGroupSolved(aOut);
}

bool solveGroupWorldRotation(
    const AffineSolveContext& aContext, const QVector2D& aPivotWorld,
    double aWorldRadians, GroupAffineSolved& aOut
) {
    aOut = GroupAffineSolved();
    if (!aContext.valid || !finiteDouble(aWorldRadians)
        || !std::isfinite(aPivotWorld.x()) || !std::isfinite(aPivotWorld.y())) {
        return false;
    }
    if (!aContext.localInvertible) {
        return false;
    }
    aOut.values.rotate = aContext.base.rotate;
    aOut.values.scale = aContext.base.scale;
    aOut.values.shear = aContext.base.shear;
    aOut.pos = aContext.base.pos;
    if (aWorldRadians == 0.0) {
        return assignGroupSolved(aOut);
    }

    double rot[4];
    rotation2(aWorldRadians, rot);
    const double qx = double(aPivotWorld.x());
    const double qy = double(aPivotWorld.y());
    const double gTrans[2] = {
        qx - (rot[0] * qx + rot[1] * qy),
        qy - (rot[2] * qx + rot[3] * qy)
    };
    double h[4];
    localLinearFromWorld(aContext, rot, h);
    for (double value : h) {
        if (!finiteDouble(value)) {
            return false;
        }
    }
    double worldPos[2] = {0.0, 0.0};
    if (!localPosFromWorldAffine(aContext, rot, gTrans, aOut.pos, worldPos)) {
        return false;
    }

    if (isRotation2(h)) {
        const double detP = aContext.parent[0] * aContext.parent[3]
            - aContext.parent[1] * aContext.parent[2];
        double phi = detP >= 0.0 ? aWorldRadians : -aWorldRadians;
        double expected[4];
        rotation2(phi, expected);
        double error = 0.0;
        for (int i = 0; i < 4; ++i) {
            error = std::max(error, std::abs(expected[i] - h[i]));
        }
        if (error > 1.0e-3) {
            phi = std::atan2(h[2], h[0]);
        }
        aOut.values.rotate = float(double(aContext.base.rotate) + phi);
        aOut.values.scale = aContext.base.scale;
        aOut.values.shear = aContext.base.shear;
        aOut.activeMask = kAffineChannelRotate;
        if (sameValue(aOut.values.rotate, aContext.base.rotate)) {
            aOut.activeMask = 0;
        }
    } else {
        double aNew[4];
        multiply2(h, aContext.localA, aNew);
        if (!decomposeLocalLinear(aNew, aContext.base, aOut.values)) {
            return false;
        }
        aOut.activeMask = kAffineChannelRotate | kAffineChannelScaleX
            | kAffineChannelScaleY | kAffineChannelShear;
    }
    if (nearWorldPivot(worldPos, aPivotWorld)) {
        aOut.activeMask |= kAffineChannelMoveX | kAffineChannelMoveY;
    }
    return assignGroupSolved(aOut);
}

bool solveGroupUniformScale(
    const AffineSolveContext& aContext, const QVector2D& aPivotWorld,
    double aFactor, GroupAffineSolved& aOut
) {
    aOut = GroupAffineSolved();
    if (!aContext.valid || !finiteDouble(aFactor) || aFactor == 0.0
        || !std::isfinite(aPivotWorld.x()) || !std::isfinite(aPivotWorld.y())) {
        return false;
    }
    if (!aContext.localInvertible) {
        return false;
    }
    aOut.values.rotate = aContext.base.rotate;
    aOut.values.scale = aContext.base.scale;
    aOut.values.shear = aContext.base.shear;
    aOut.pos = aContext.base.pos;
    if (aFactor == 1.0) {
        return assignGroupSolved(aOut);
    }

    const double gm[4] = { aFactor, 0.0, 0.0, aFactor };
    const double qx = double(aPivotWorld.x());
    const double qy = double(aPivotWorld.y());
    const double gTrans[2] = { qx - aFactor * qx, qy - aFactor * qy };
    double worldPos[2] = {0.0, 0.0};
    if (!localPosFromWorldAffine(aContext, gm, gTrans, aOut.pos, worldPos)) {
        return false;
    }
    aOut.values.scale = QVector2D(
        float(double(aContext.base.scale.x()) * aFactor),
        float(double(aContext.base.scale.y()) * aFactor)
    );
    aOut.activeMask = kAffineChannelScaleX | kAffineChannelScaleY;
    if (nearWorldPivot(worldPos, aPivotWorld)) {
        aOut.activeMask |= kAffineChannelMoveX | kAffineChannelMoveY;
    }
    return assignGroupSolved(aOut);
}

bool solveGroupAxisScale(
    const AffineSolveContext& aContext, const QVector2D& aPivotWorld,
    int aAxis, double aFactor, GroupAffineSolved& aOut
) {
    aOut = GroupAffineSolved();
    if (!aContext.valid || !finiteDouble(aFactor) || aFactor == 0.0
        || (aAxis != 0 && aAxis != 1)
        || !std::isfinite(aPivotWorld.x()) || !std::isfinite(aPivotWorld.y())) {
        return false;
    }
    if (!aContext.localInvertible) {
        return false;
    }
    aOut.values.rotate = aContext.base.rotate;
    aOut.values.scale = aContext.base.scale;
    aOut.values.shear = aContext.base.shear;
    aOut.pos = aContext.base.pos;
    if (aFactor == 1.0) {
        return assignGroupSolved(aOut);
    }

    double gm[4] = {1.0, 0.0, 0.0, 1.0};
    gm[aAxis == 0 ? 0 : 3] = aFactor;
    const double qx = double(aPivotWorld.x());
    const double qy = double(aPivotWorld.y());
    const double gTrans[2] = {
        qx - (gm[0] * qx + gm[1] * qy),
        qy - (gm[2] * qx + gm[3] * qy)
    };
    double h[4];
    localLinearFromWorld(aContext, gm, h);
    for (double value : h) {
        if (!finiteDouble(value)) {
            return false;
        }
    }
    double worldPos[2] = {0.0, 0.0};
    if (!localPosFromWorldAffine(aContext, gm, gTrans, aOut.pos, worldPos)) {
        return false;
    }
    double aNew[4];
    multiply2(h, aContext.localA, aNew);
    if (!decomposeLocalLinear(aNew, aContext.base, aOut.values)) {
        return false;
    }
    aOut.activeMask = linearChangeMask(aOut.values, aContext.base);
    const double axisWorld = aAxis == 0 ? worldPos[0] : worldPos[1];
    const double axisPivot = aAxis == 0 ? qx : qy;
    if (std::abs(axisWorld - axisPivot) > 1.0e-7) {
        aOut.activeMask |= kAffineChannelMoveX | kAffineChannelMoveY;
    }
    return assignGroupSolved(aOut);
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
