#include <algorithm>
#include <cmath>
#include "core/TimeLine.h"
#include "core/TimeKeyExpans.h"
#include "core/LayerMesh.h"
#include "core/BoneInfluenceMap.h"
#include "core/PosePalette.h"
#include "core/ObjectNode.h"
#include "ctrl/ffd/ffd_Space.h"

namespace ctrl {
namespace ffd {

namespace {

QMatrix4x4 dualQuatToMatrix(const core::PosePalette::DualQuaternion& aDq) {
    const gl::Vector4& qn = aDq.real;
    const gl::Vector4& qd = aDq.dual;
    const float sqLen = qn.x * qn.x + qn.y * qn.y + qn.z * qn.z + qn.w * qn.w;
    const float w = qn.x, x = qn.y, y = qn.z, z = qn.w;
    const float t0 = qd.x, t1 = qd.y, t2 = qd.z, t3 = qd.w;
    QMatrix4x4 m;
    m(0, 0) = w * w + x * x - y * y - z * z;
    m(1, 0) = 2.0f * x * y - 2.0f * w * z;
    m(2, 0) = 2.0f * x * z + 2.0f * w * y;
    m(0, 1) = 2.0f * x * y + 2.0f * w * z;
    m(1, 1) = w * w + y * y - x * x - z * z;
    m(2, 1) = 2.0f * y * z - 2.0f * w * x;
    m(0, 2) = 2.0f * x * z - 2.0f * w * y;
    m(1, 2) = 2.0f * y * z + 2.0f * w * x;
    m(2, 2) = w * w + z * z - x * x - y * y;
    m(3, 0) = -2.0f * t0 * x + 2.0f * w * t1 - 2.0f * t2 * z + 2.0f * y * t3;
    m(3, 1) = -2.0f * t0 * y + 2.0f * t1 * z - 2.0f * x * t3 + 2.0f * w * t2;
    m(3, 2) = -2.0f * t0 * z + 2.0f * x * t2 + 2.0f * w * t3 - 2.0f * t1 * y;
    m(3, 3) = sqLen;
    if (std::fabs(sqLen) > 1.0e-20f)
        m /= sqLen;
    return m;
}

float dotReal(const core::PosePalette::DualQuaternion& a, const core::PosePalette::DualQuaternion& b) {
    return a.real.x * b.real.x + a.real.y * b.real.y + a.real.z * b.real.z + a.real.w * b.real.w;
}

core::PosePalette::DualQuaternion scaledDq(const core::PosePalette::DualQuaternion& a, float w) {
    core::PosePalette::DualQuaternion out = a;
    out.real.x *= w; out.real.y *= w; out.real.z *= w; out.real.w *= w;
    out.dual.x *= w; out.dual.y *= w; out.dual.z *= w; out.dual.w *= w;
    return out;
}

core::PosePalette::DualQuaternion addDq(const core::PosePalette::DualQuaternion& a,
                                       const core::PosePalette::DualQuaternion& b) {
    core::PosePalette::DualQuaternion out = a;
    out.real.x += b.real.x; out.real.y += b.real.y; out.real.z += b.real.z; out.real.w += b.real.w;
    out.dual.x += b.dual.x; out.dual.y += b.dual.y; out.dual.z += b.dual.z; out.dual.w += b.dual.w;
    return out;
}

QMatrix4x4 zeroMatrix() {
    QMatrix4x4 matrix;
    std::fill(matrix.data(), matrix.data() + 16, 0.0f);
    return matrix;
}

} // namespace

WorldSpace::WorldSpace(core::ObjectNode& aNode, const core::LayerMesh& aMesh, int aVertexCount)
    : mCount(aVertexCount) {
    core::TimeLine* line = aNode.timeLine();
    if (!line || aVertexCount <= 0)
        return;

    const core::TimeKeyExpans& expans = line->current();
    const core::LayerMesh* boneTarget = expans.bone().targetMesh();
    const core::BoneInfluenceMap* map = expans.bone().influenceMap();
    mUseInfluence = (boneTarget == &aMesh) && map && map->vertexCount() == aVertexCount;
    mAffectedByBinding = expans.bone().isAffectedByBinding();
    const QVector2D offset = aMesh.originOffset();

    if (mUseInfluence || mAffectedByBinding) {
        mOuter = expans.bone().outerMatrix();
        mInner = expans.bone().innerMatrix();
        mInner.translate(offset.x(), offset.y());
        if (mUseInfluence) {
            mInfluence = map;
            mPalette = &expans.posePalette();
            mUseDualQuaternion = !mPalette->hasScale();
            mMatrices.resize(aVertexCount);
            mMatrixValid.fill(0, aVertexCount);
        } else {
            // A rigid binding draws with worldMatrix * identity * innerMatrix.
            mBase = mOuter * mInner;
        }
    } else {
        mBase = expans.srt().worldCSRTMatrix();
        mBase.translate(offset.x(), offset.y());
    }
    mValid = true;
}

WorldSpace::~WorldSpace() = default;

QMatrix4x4 WorldSpace::skinMatrixFor(int aIndex) const {
    if (!mInfluence || !mPalette)
        return QMatrix4x4();

    const core::BoneInfluenceMap::Accessor accessor = mInfluence->accessor();
    if (aIndex < 0 || aIndex >= mInfluence->vertexCount())
        return QMatrix4x4();

    if (mUseDualQuaternion) {
        const util::ArrayBlock<const core::PosePalette::DualQuaternion> dqs =
            mPalette->dualQuaternions();
        if (dqs.count() <= 0)
            return QMatrix4x4();
        auto fetch = [&](int idx) {
            return idx >= 0 && idx < dqs.count()
                ? dqs.array()[idx] : core::PosePalette::identityDualQuaternion();
        };
        auto blendOne = [&](core::PosePalette::DualQuaternion& blended, bool& any,
                            const core::PosePalette::DualQuaternion& ref,
                            core::PosePalette::DualQuaternion dq, float w) {
            if (w == 0.0f)
                return;
            if (dotReal(ref, dq) < 0.0f)
                dq = scaledDq(dq, -1.0f);
            if (!any) {
                blended = scaledDq(dq, w);
                any = true;
            } else {
                blended = addDq(blended, scaledDq(dq, w));
            }
        };

        core::PosePalette::DualQuaternion blended = scaledDq(fetch(0), 0.0f);
        bool any = false;
        if (accessor.dense()) {
            const auto* indices = accessor.denseIndices(0);
            const auto* weights = accessor.denseWeights(0);
            const auto* indices1 = accessor.denseIndices(1);
            const auto* weights1 = accessor.denseWeights(1);
            const int base = aIndex * 4;
            // The shader blends all eight slots against the first slot's
            // quaternion (dq0), including zero-weight slots.
            const core::PosePalette::DualQuaternion ref =
                indices ? fetch(indices[base]) : fetch(0);
            for (int group = 0; group < 2; ++group) {
                const auto* idx = group == 0 ? indices : indices1;
                const auto* wgt = group == 0 ? weights : weights1;
                if (!idx || !wgt)
                    continue;
                for (int k = 0; k < 4; ++k) {
                    blendOne(blended, any, ref, fetch(idx[base + k]), wgt[base + k]);
                }
            }
            if (!any)
                return QMatrix4x4();
            return dualQuatToMatrix(blended);
        }

        const int slotCount = accessor.slotCount();
        const auto* firstIndices = accessor.indices(0);
        if (slotCount <= 0 || !firstIndices)
            return QMatrix4x4();
        const core::PosePalette::DualQuaternion ref = fetch(firstIndices[aIndex]);
        for (int slot = 0; slot < slotCount; ++slot) {
            const auto* idxs = accessor.indices(slot);
            const auto* wgts = accessor.weights(slot);
            if (!idxs)
                continue;
            const float w = slotCount < 2 ? 1.0f : (wgts ? wgts[aIndex] : 1.0f);
            blendOne(blended, any, ref, fetch(idxs[aIndex]), w);
        }
        if (!any)
            return QMatrix4x4();
        return dualQuatToMatrix(blended);
    }

    // Matrix (linear blend) variation: matches MeshTransformVert's
    // `mat4 skinMtx = mat4(0)` accumulation. QMatrix4x4() is identity, so the
    // accumulator must be zeroed explicitly.
    const util::ArrayBlock<const QMatrix4x4> mats = mPalette->matrices();
    auto fetch = [&](int idx) {
        return idx >= 0 && idx < mats.count() ? mats.array()[idx] : QMatrix4x4();
    };
    if (accessor.dense()) {
        QMatrix4x4 skin = zeroMatrix();
        const auto* indices = accessor.denseIndices(0);
        const auto* weights = accessor.denseWeights(0);
        const auto* indices1 = accessor.denseIndices(1);
        const auto* weights1 = accessor.denseWeights(1);
        const int base = aIndex * 4;
        for (int group = 0; group < 2; ++group) {
            const auto* idx = group == 0 ? indices : indices1;
            const auto* wgt = group == 0 ? weights : weights1;
            if (!idx || !wgt)
                continue;
            for (int k = 0; k < 4; ++k) {
                const float w = wgt[base + k];
                if (w == 0.0f)
                    continue;
                const QMatrix4x4 m = fetch(idx[base + k]);
                for (int c = 0; c < 16; ++c)
                    skin.data()[c] += m.constData()[c] * w;
            }
        }
        return skin;
    }
    const int slotCount = accessor.slotCount();
    if (slotCount <= 0)
        return QMatrix4x4();
    const auto* firstIndices = accessor.indices(0);
    if (slotCount == 1)
        return firstIndices ? fetch(firstIndices[aIndex]) : QMatrix4x4();
    QMatrix4x4 skin = zeroMatrix();
    for (int slot = 0; slot < slotCount; ++slot) {
        const auto* idxs = accessor.indices(slot);
        const auto* wgts = accessor.weights(slot);
        if (!idxs)
            continue;
        const float w = wgts ? wgts[aIndex] : 1.0f;
        if (w == 0.0f)
            continue;
        const QMatrix4x4 m = fetch(idxs[aIndex]);
        for (int c = 0; c < 16; ++c)
            skin.data()[c] += m.constData()[c] * w;
    }
    return skin;
}

const QMatrix4x4& WorldSpace::matrixFor(int aIndex) {
    static const QMatrix4x4 identity;
    if (!mUseInfluence)
        return mBase;
    if (aIndex < 0 || aIndex >= mCount)
        return identity;
    if (!mMatrixValid[aIndex]) {
        mMatrices[aIndex] = mOuter * skinMatrixFor(aIndex) * mInner;
        mMatrixValid[aIndex] = 1;
    }
    return mMatrices[aIndex];
}

QVector2D WorldSpace::worldPoint(int aIndex, const gl::Vector3& aContentPos) {
    const QMatrix4x4& m = matrixFor(aIndex);
    const QVector3D p = m.map(QVector3D(aContentPos.x, aContentPos.y, aContentPos.z));
    return QVector2D(p.x(), p.y());
}

QVector2D WorldSpace::contentToWorld(int aIndex, const QVector2D& aContentPos) {
    return worldPoint(aIndex, gl::Vector3::make(aContentPos.x(), aContentPos.y(), 0.0f));
}

bool WorldSpace::worldDeltaToContent(int aIndex, const QVector2D& aWorldDelta, QVector2D& aContentDelta) {
    const QMatrix4x4& m = matrixFor(aIndex);
    const QVector2D xcol(m(0, 0), m(1, 0));
    const QVector2D ycol(m(0, 1), m(1, 1));
    const float det = xcol.x() * ycol.y() - ycol.x() * xcol.y();
    if (std::fabs(det) < 1.0e-12f) {
        aContentDelta = aWorldDelta;
        return false;
    }
    aContentDelta = QVector2D(
        (ycol.y() * aWorldDelta.x() - ycol.x() * aWorldDelta.y()) / det,
        (-xcol.y() * aWorldDelta.x() + xcol.x() * aWorldDelta.y()) / det
    );
    return true;
}

QVector2D WorldSpace::contentVectorToWorld(int aIndex, const QVector2D& aContentVector) {
    const QMatrix4x4& m = matrixFor(aIndex);
    const QVector2D xcol(m(0, 0), m(1, 0));
    const QVector2D ycol(m(0, 1), m(1, 1));
    return xcol * aContentVector.x() + ycol * aContentVector.y();
}

} // namespace ffd
} // namespace ctrl
