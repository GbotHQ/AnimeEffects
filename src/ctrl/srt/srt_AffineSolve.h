#ifndef CTRL_SRT_AFFINESOLVE_H
#define CTRL_SRT_AFFINESOLVE_H

#include <QMatrix4x4>
#include <QVector2D>
#include <QtGlobal>

namespace ctrl {
namespace srt {

// Channel bits produced by a single-target linear gesture. Move's position and
// centroid channels are not solved here: the symbol pivot is P(pos), so the
// local position is invariant under the world gesture about that pivot.
enum AffineChannelBit {
    kAffineChannelRotate = 1 << 0,
    kAffineChannelScaleX = 1 << 1,
    kAffineChannelScaleY = 1 << 2,
    kAffineChannelShear = 1 << 3
};

struct AffineBase {
    QVector2D pos;
    QVector2D centroid;
    float rotate = 0.0f;
    QVector2D scale = QVector2D(1.0f, 1.0f);
    float shear = 0.0f;
};

struct AffineValues {
    float rotate = 0.0f;
    QVector2D scale = QVector2D(1.0f, 1.0f);
    float shear = 0.0f;
};

struct AffineSolved {
    AffineValues values;
    quint8 activeMask = 0;
};

// Press snapshot for the exact single-target world-space transforms:
//   L = T(pos) * A * T(centroid),  W = P * L,  q = P(pos)
//   H = P^-1 * G * P,  pos' = H(pos) = pos,  A' = H_lin * A
// where G is the world gesture about q. `valid` requires a finite invertible
// parent linear part and a finite invertible local linear part A (rotation and
// scaling decompose/invert; a singular local transform is refused).
struct AffineSolveContext {
    AffineBase base;
    double parent[6] = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0}; // [xx xy yx yy tx ty]
    double parentInv[4] = {1.0, 0.0, 0.0, 1.0};        // [xx xy yx yy]
    double localA[4] = {1.0, 0.0, 0.0, 1.0};
    bool valid = false;
};

// Press-time basis used by axis scaling: B = P_lin * A, u = B^-1 * (p - q).
// The pointer factor is the ratio of the current content-axis coordinate to
// the press content-axis coordinate, which makes the content corner/edge under
// the pointer follow the pointer exactly in the B basis even when B is sheared.
struct AxisPointer {
    double invB[4] = {1.0, 0.0, 0.0, 1.0};
    double pressAxis = 0.0;
    int axis = 0;
    bool valid = false;
};

bool setupAffineSolve(
    const AffineBase& aBase, const QMatrix4x4& aParent, AffineSolveContext& aOut
);

// Exact world rotation G_lin = R(theta) about q: A' = H_lin * A. Under a
// similarity parent (H is a rotation) only Rotate changes, preserving the
// previous authored channel values and continuous angle unwrap; otherwise the
// matrix is decomposed with a branch chosen to keep the press scale signs and
// nearest angle.
bool solveWorldRotation(
    const AffineSolveContext& aContext, double aWorldRadians, AffineSolved& aOut
);

// Isotropic world scaling G_lin = s I about q: A' = s * A. Rotate and shear
// are unchanged; both scale components multiply by s (negative flips both
// signs, preserving the legacy corner-scale branch).
bool solveUniformScale(
    const AffineSolveContext& aContext, double aFactor, AffineSolved& aOut
);

// Content-axis scaling about q: G_lin = B diag(s,1 or 1,s) B^-1, A' = A*D.
// The direct branch keeps Rotate unchanged, scales the chosen content axis and
// folds the shear factor (k/s for X, k*s for Y), matching legacy values when
// shear is zero.
bool solveAxisScale(
    const AffineSolveContext& aContext, int aAxis, double aFactor, AffineSolved& aOut
);

bool setupAxisPointer(
    const AffineSolveContext& aContext, int aAxis,
    const QVector2D& aPivotWorld, const QVector2D& aPressWorld, AxisPointer& aOut
);

bool axisPointerFactor(
    const AffineSolveContext& aContext, const AxisPointer& aPointer,
    const QVector2D& aPivotWorld, const QVector2D& aCurrentWorld, double& aOutFactor
);

// The H = P^-1 G P local position for a world linear gesture about q=P(pos).
// Used to verify the pivot invariant (pos' == pos) in the model tests.
bool localPositionFromWorldLinear(
    const AffineSolveContext& aContext, const double aWorldLinear[4],
    const QVector2D& aPivotWorld, QVector2D& aOutPos
);

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_AFFINESOLVE_H
