#include "util/MathUtil.h"
#include "core/SRTExpans.h"

namespace core {
SRTExpans::SRTExpans():
    mPos(), mRotate(), mScale(1.0f, 1.0f), mShear(0.0f), mCentroid(), mSpline(),
    mParentMatrix(), mSplineCache() {}

bool SRTExpans::hasSplineCache(Frame aFrame) const {
    if (aFrame <= 0 || mSplineCache.min() <= 0)
        return false;

    if (mSplineCache.isNegative()) {
        return aFrame >= mSplineCache.min() || aFrame <= mSplineCache.max();
    }
    return mSplineCache.contains(aFrame.getDecimal());
}

QMatrix4x4 SRTExpans::localCSRTMatrix() const {
    QMatrix4x4 mtx = localSRTMatrix();
    mtx.translate(mCentroid.x(), mCentroid.y());
    return mtx;
}

QMatrix4x4 SRTExpans::localSRTMatrix() const {
    QMatrix4x4 mtx;
    mtx.translate(QVector3D(mPos));
    mtx.rotate(util::MathUtil::getDegreeFromRadian(mRotate), QVector3D(0.0f, 0.0f, 1.0f));
    mtx.scale(QVector3D(mScale, 1.0f));
    if (mShear != 0.0f) {
        const QMatrix4x4 shearM(1.0f, mShear, 0.0f, 0.0f,
                                0.0f, 1.0f, 0.0f, 0.0f,
                                0.0f, 0.0f, 1.0f, 0.0f,
                                0.0f, 0.0f, 0.0f, 1.0f);
        mtx = mtx * shearM;
    }
    return mtx;
}

QMatrix4x4 SRTExpans::localSRMatrix() const {
    QMatrix4x4 mtx;
    mtx.rotate(util::MathUtil::getDegreeFromRadian(mRotate), QVector3D(0.0f, 0.0f, 1.0f));
    mtx.scale(QVector3D(mScale, 1.0f));
    if (mShear != 0.0f) {
        const QMatrix4x4 shearM(1.0f, mShear, 0.0f, 0.0f,
                                0.0f, 1.0f, 0.0f, 0.0f,
                                0.0f, 0.0f, 1.0f, 0.0f,
                                0.0f, 0.0f, 0.0f, 1.0f);
        mtx = mtx * shearM;
    }
    return mtx;
}

QMatrix4x4 SRTExpans::getLocalSRMatrix(float aRotate, const QVector2D& aScale, float aShear) {
    QMatrix4x4 mtx;
    mtx.rotate(util::MathUtil::getDegreeFromRadian(aRotate), QVector3D(0.0f, 0.0f, 1.0f));
    mtx.scale(QVector3D(aScale, 1.0f));
    if (aShear != 0.0f) {
        const QMatrix4x4 shearM(1.0f, aShear, 0.0f, 0.0f,
                                0.0f, 1.0f, 0.0f, 0.0f,
                                0.0f, 0.0f, 1.0f, 0.0f,
                                0.0f, 0.0f, 0.0f, 1.0f);
        mtx = mtx * shearM;
    }
    return mtx;
}

void SRTExpans::setParentMatrix(const QMatrix4x4& aWorldCSRTMtx) { mParentMatrix = aWorldCSRTMtx; }

const QMatrix4x4& SRTExpans::parentMatrix() const { return mParentMatrix; }

QMatrix4x4 SRTExpans::worldCSRTMatrix() const { return mParentMatrix * localCSRTMatrix(); }

QMatrix4x4 SRTExpans::worldSRTMatrix() const { return mParentMatrix * localSRTMatrix(); }

} // namespace core
