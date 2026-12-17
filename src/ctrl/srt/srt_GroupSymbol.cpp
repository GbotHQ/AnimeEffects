#include "ctrl/srt/srt_GroupSymbol.h"

#include <QColor>
#include <QPen>
#include <algorithm>
#include <cmath>
#include "core/Constant.h"
#include "gui/theme/Colors.h"
#include "util/Circle.h"
#include "util/CollDetect.h"
#include "util/MathUtil.h"

namespace {
constexpr float kRotationOffset = 18.0f;
constexpr float kCornerRange = 11.0f;
constexpr float kEdgeRange = 11.0f;
constexpr float kEdgeHitDistance = 7.0f;
constexpr float kTransRange = 13.0f;
constexpr float kRotCircleRange = 12.0f;
constexpr float kHandleSize = 6.5f;
constexpr qreal kMinScreenExtent = 48.0;

qreal snapCoordinate(qreal aValue, qreal aDpr) {
    const qreal dpr = aDpr > 0.0 ? aDpr : 1.0;
    return (std::floor(aValue * dpr) + 0.5) / dpr;
}

QPointF snapPoint(const QPointF& aPoint, qreal aDpr) {
    return QPointF(snapCoordinate(aPoint.x(), aDpr), snapCoordinate(aPoint.y(), aDpr));
}

QColor toned(QColor aColor, bool aGrayOut, float aStrength = 1.0f) {
    if (aGrayOut) {
        const int gray = qGray(aColor.rgb());
        aColor = QColor(gray, gray, gray);
    }
    aColor.setAlphaF(aColor.alphaF() * aStrength);
    return aColor;
}

void strokedLine(
    QPainter& aPainter, const QPointF& aFrom, const QPointF& aTo,
    const QColor& aOutline, const QColor& aInk, float aWidth = 1.0f
) {
    aPainter.setPen(QPen(aOutline, aWidth + 1.6f, Qt::SolidLine, Qt::RoundCap));
    aPainter.drawLine(aFrom, aTo);
    aPainter.setPen(QPen(aInk, aWidth, Qt::SolidLine, Qt::RoundCap));
    aPainter.drawLine(aFrom, aTo);
}

void dashedLine(
    QPainter& aPainter, const QPointF& aFrom, const QPointF& aTo, const QColor& aInk
) {
    QPen pen(aInk, 1.0, Qt::CustomDashLine, Qt::FlatCap);
    pen.setDashPattern(QVector<qreal>() << 4.0 << 3.0);
    aPainter.setPen(pen);
    aPainter.drawLine(aFrom, aTo);
}

void drawBoxHandle(
    QPainter& aPainter, const QPointF& aCenter, const QColor& aInk,
    const QColor& aOutline, float aSize = kHandleSize
) {
    const QRectF box(
        aCenter.x() - aSize * 0.5f, aCenter.y() - aSize * 0.5f, aSize, aSize
    );
    aPainter.setPen(QPen(aOutline, 1.0, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
    aPainter.setBrush(aInk);
    aPainter.drawRect(box);
}

void drawRotationLink(
    QPainter& aPainter, const QPointF& aAnchor, const QPointF& aKnob,
    const QColor& aInk
) {
    QVector2D direction(aKnob - aAnchor);
    if (direction.length() < core::Constant::normalizable()) {
        return;
    }
    direction.normalize();
    aPainter.setPen(QPen(aInk, 1.0, Qt::SolidLine, Qt::FlatCap));
    aPainter.drawLine(aAnchor, aKnob - direction.toPointF() * 3.4f);
}

void drawRotationHandle(
    QPainter& aPainter, const QPointF& aCenter, const QColor& aInk,
    const QColor& aOutline, bool aActive
) {
    if (aActive) {
        aPainter.setPen(QPen(aInk, 1.3, Qt::SolidLine, Qt::RoundCap));
        aPainter.setBrush(Qt::NoBrush);
        aPainter.drawEllipse(aCenter, 7.5, 7.5);
    }
    aPainter.setPen(QPen(aOutline, 1.0));
    aPainter.setBrush(aInk);
    aPainter.drawEllipse(aCenter, 3.4, 3.4);
}

void drawPivotControl(
    QPainter& aPainter, const QPointF& aCenter, const QColor& aInk,
    const QColor& aOutline, bool aActive
) {
    const QVector2D directions[4] = {
        QVector2D(1, 0), QVector2D(0, 1), QVector2D(-1, 0), QVector2D(0, -1)
    };
    for (const QVector2D& direction : directions) {
        strokedLine(
            aPainter, aCenter + direction.toPointF() * 1.8f,
            aCenter + direction.toPointF() * 4.6f, aOutline, aInk
        );
    }
    aPainter.setPen(Qt::NoPen);
    aPainter.setBrush(aInk);
    aPainter.drawEllipse(aCenter, 1.25, 1.25);
    if (aActive) {
        aPainter.setPen(QPen(aInk, 1.0));
        aPainter.setBrush(Qt::NoBrush);
        aPainter.drawEllipse(aCenter, 6.5, 6.5);
    }
}

} // namespace

namespace ctrl {
namespace srt {

void GroupSymbol::build(
    const QRectF& aWorldRect, const QVector<GroupRootFrame>& aRoots,
    const core::CameraInfo& aCamera, const QVector2D* aPivotOverride
) {
    mRoots.clear();
    mValid = false;
    mAllSkipped = false;
    mFocusIndex = -1;
    mHasPivotOverride = false;
    const qreal dpr = aCamera.devicePixelRatio();

    QRectF rect = aWorldRect.normalized();
    const QPointF worldCorners[4] = {
        rect.topLeft(), rect.topRight(), rect.bottomRight(), rect.bottomLeft()
    };
    for (int i = 0; i < 4; ++i) {
        mHitP[i] = aCamera.toScreenPos(QVector2D(worldCorners[i])).toPointF();
        mP[i] = snapPoint(mHitP[i], dpr);
    }
    mCenter = (mP[0] + mP[1] + mP[2] + mP[3]) / 4.0;

    // A zero-size union (empty folders at the same origin) still needs a
    // visible, hit-testable box; expand the SCREEN polygon only, never the
    // world rect used by transforms.
    qreal minX = mP[0].x(), maxX = mP[0].x();
    qreal minY = mP[0].y(), maxY = mP[0].y();
    for (int i = 1; i < 4; ++i) {
        minX = std::min(minX, mP[i].x());
        maxX = std::max(maxX, mP[i].x());
        minY = std::min(minY, mP[i].y());
        maxY = std::max(maxY, mP[i].y());
    }
    const qreal width = maxX - minX;
    const qreal height = maxY - minY;
    if (width <= 1.0 && height <= 1.0) {
        // A zero-size/degenerate union (empty or sub-pixel folders) cannot host
        // a centre move region AND corner/edge handles at their hit radii;
        // expand the SCREEN polygon only, never the world rect used by
        // transforms, so the frame stays grabbable. Normal boxes keep the
        // single-target geometry exactly.
        const QPointF rawCenter = (mHitP[0] + mHitP[1] + mHitP[2] + mHitP[3]) * 0.25;
        const qreal halfW = std::max(width, kMinScreenExtent) * 0.5;
        const qreal halfH = std::max(height, kMinScreenExtent) * 0.5;
        mCenter = rawCenter;
        mHitP[0] = QPointF(rawCenter.x() - halfW, rawCenter.y() - halfH);
        mHitP[1] = QPointF(rawCenter.x() + halfW, rawCenter.y() - halfH);
        mHitP[2] = QPointF(rawCenter.x() + halfW, rawCenter.y() + halfH);
        mHitP[3] = QPointF(rawCenter.x() - halfW, rawCenter.y() + halfH);
        for (int i = 0; i < 4; ++i) {
            mP[i] = snapPoint(mHitP[i], dpr);
        }
        mCenter = (mP[0] + mP[1] + mP[2] + mP[3]) / 4.0;
    }
    mHasPivotOverride = aPivotOverride != nullptr
        && std::isfinite(aPivotOverride->x()) && std::isfinite(aPivotOverride->y());
    mPivotWorld = mHasPivotOverride ? *aPivotOverride : QVector2D(rect.center());
    mPivotScreen = mHasPivotOverride
        ? aCamera.toScreenPos(mPivotWorld).toPointF() : mCenter;
    mValid = true;

    for (int i = 0; i < 4; ++i) {
        mV[i] = (mP[i] + mP[(i + 1) % 4]) * 0.5f - mCenter;
        mEV[i] = mP[i] - mCenter;
        if (QVector2D(mV[i]).length() < core::Constant::normalizable()) {
            mV[i] = -util::MathUtil::getRotateVector90Deg(
                QVector2D(mEV[(i + 1) % 4])
            ).toPointF();
        }
        if (QVector2D(mEV[i]).length() < core::Constant::normalizable()) {
            mEV[i] = -util::MathUtil::getRotateVector90Deg(
                QVector2D(mV[(i + 1) % 4])
            ).toPointF();
        }
    }
    mRotationAnchor = mCenter + mV[0];
    QVector2D outward(mV[0]);
    if (outward.length() < core::Constant::normalizable()) {
        outward = QVector2D(0, -1);
    }
    mRotationKnob = snapPoint(
        mRotationAnchor + outward.normalized().toPointF() * kRotationOffset, dpr
    );

    bool anyWritable = false;
    bool anySkipped = false;
    for (const GroupRootFrame& root : aRoots) {
        RootFrame frame;
        frame.skipped = root.skipped;
        if (root.valid && root.rect.width() > 0.0 && root.rect.height() > 0.0) {
            const QPointF corners[4] = {
                root.rect.topLeft(), root.rect.topRight(),
                root.rect.bottomRight(), root.rect.bottomLeft()
            };
            for (int i = 0; i < 4; ++i) {
                const QPointF world = root.world.map(corners[i]);
                frame.p[i] = snapPoint(
                    aCamera.toScreenPos(QVector2D(world)).toPointF(), dpr
                );
            }
            mRoots.push_back(frame);
        }
        if (root.skipped) {
            anySkipped = true;
        } else {
            anyWritable = true;
        }
    }
    mAllSkipped = anySkipped && !anyWritable;
}

FocusType GroupSymbol::findFocus(const QVector2D& aScreenPos, bool aEditPivot) {
    mFocusIndex = -1;
    if (!mValid || mAllSkipped) {
        return FocusType_TERM;
    }
    const QPointF point = aScreenPos.toPointF();
    const QPointF reversed[4] = { mHitP[0], mHitP[3], mHitP[2], mHitP[1] };
    const bool inside = util::CollDetect::isInside(mHitP, 4, point)
        || util::CollDetect::isInside(reversed, 4, point);
    if (aEditPivot && util::Circle(mPivotScreen, kTransRange).isInside(aScreenPos)) {
        return FocusType_Pivot;
    }
    if (util::Circle(mRotationKnob, kRotCircleRange).isInside(aScreenPos)) {
        return FocusType_Rotate;
    }
    for (int i = 0; i < 4; ++i) {
        const float distance = QVector2D(mP[i] - point).length();
        if (distance < kCornerRange && (inside || distance < 6.0f)) {
            mFocusIndex = i;
            return FocusType_Scale;
        }
    }
    if (util::Circle(mCenter, kTransRange).isInside(aScreenPos)) {
        return FocusType_Trans;
    }
    for (int i = 0; i < 4; ++i) {
        const QPointF handle = mCenter + mV[i];
        const float distance = QVector2D(handle - point).length();
        if (distance < kEdgeRange && (inside || distance < 6.0f)) {
            mFocusIndex = i;
            return (i % 2 == 0) ? FocusType_ScaleY : FocusType_ScaleX;
        }
    }
    for (int i = 0; i < 4; ++i) {
        util::Segment2D edge(QVector2D(mP[i]), QVector2D(mP[(i + 1) % 4] - mP[i]));
        if (edge.dir.length() >= core::Constant::normalizable()
            && util::CollDetect::getMinDistanceSquared(edge, aScreenPos)
                < kEdgeHitDistance * kEdgeHitDistance) {
            mFocusIndex = i;
            return (i % 2 == 0) ? FocusType_ScaleY : FocusType_ScaleX;
        }
    }
    if (inside) {
        return FocusType_Trans;
    }
    return FocusType_TERM;
}

Qt::CursorShape GroupSymbol::cursorShape(FocusType aFocus) const {
    switch (aFocus) {
    case FocusType_Trans:
        return Qt::SizeAllCursor;
    case FocusType_Pivot:
    case FocusType_Rotate:
        return Qt::CrossCursor;
    case FocusType_Scale: {
        if (mFocusIndex < 0 || mFocusIndex >= 4) {
            return Qt::SizeAllCursor;
        }
        const QPointF corner = mP[mFocusIndex] - mCenter;
        return corner.x() * corner.y() >= 0.0
            ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
    }
    case FocusType_ScaleX:
    case FocusType_ScaleY: {
        if (mFocusIndex < 0 || mFocusIndex >= 4) {
            return Qt::SizeAllCursor;
        }
        const QPointF normal = mV[mFocusIndex];
        return qAbs(normal.x()) >= qAbs(normal.y())
            ? Qt::SizeHorCursor : Qt::SizeVerCursor;
    }
    default:
        return Qt::ArrowCursor;
    }
}

void GroupSymbol::draw(
    const core::RenderInfo& aInfo, QPainter& aPainter, FocusType aFocus, bool grayOut
) const {
    (void)aInfo;
    if (!mValid) {
        return;
    }
    const theme::Colors& colors = theme::Colors::current();
    aPainter.setRenderHint(QPainter::Antialiasing, true);
    aPainter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const bool inactiveGroup = grayOut || mAllSkipped;
    const QColor outline = toned(colors.base, grayOut);
    const QColor ink = inactiveGroup ? toned(colors.textMuted, grayOut)
                                     : toned(colors.focus, grayOut);
    const QColor activeInk = inactiveGroup ? ink : toned(colors.accentBright, grayOut);
    const QColor mutedInk = toned(colors.focus, grayOut, 0.60f);
    const QColor skippedInk = toned(colors.textMuted, grayOut);

    for (const RootFrame& root : mRoots) {
        for (int i = 0; i < 4; ++i) {
            const QPointF& from = root.p[i];
            const QPointF& to = root.p[(i + 1) % 4];
            if (root.skipped) {
                dashedLine(aPainter, from, to, skippedInk);
            } else {
                aPainter.setPen(QPen(mutedInk, 1.0, Qt::SolidLine, Qt::FlatCap));
                aPainter.drawLine(from, to);
            }
        }
    }

    // Rotation knob attached to the world frame's top edge.
    const bool rotating = aFocus == FocusType_Rotate && !inactiveGroup;
    drawRotationLink(
        aPainter, mRotationAnchor, mRotationKnob,
        rotating ? activeInk : mutedInk
    );

    bool activeEdge[4] = { false, false, false, false };
    if (!inactiveGroup && mFocusIndex >= 0 && mFocusIndex < 4) {
        if (aFocus == FocusType_Scale) {
            activeEdge[mFocusIndex] = true;
            activeEdge[(mFocusIndex + 3) % 4] = true;
        } else if (aFocus == FocusType_ScaleX || aFocus == FocusType_ScaleY) {
            activeEdge[mFocusIndex] = true;
        }
    }

    for (int i = 0; i < 4; ++i) {
        const QPointF& from = mP[i];
        const QPointF& to = mP[(i + 1) % 4];
        if (inactiveGroup) {
            dashedLine(aPainter, from, to, skippedInk);
        } else {
            strokedLine(aPainter, from, to, outline, ink);
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (activeEdge[i]) {
            strokedLine(
                aPainter, mP[i], mP[(i + 1) % 4], outline, activeInk, 2.0f
            );
        }
    }

    for (int i = 0; i < 4; ++i) {
        const bool active = aFocus == FocusType_Scale && mFocusIndex == i
            && !inactiveGroup;
        drawBoxHandle(
            aPainter, mP[i], active ? activeInk : ink, outline,
            active ? kHandleSize + 1.5f : kHandleSize
        );
    }
    for (int i = 0; i < 4; ++i) {
        const bool active = (aFocus == FocusType_ScaleX
                             || aFocus == FocusType_ScaleY)
            && mFocusIndex == i && !inactiveGroup;
        drawBoxHandle(
            aPainter, mCenter + mV[i], active ? activeInk : ink, outline,
            active ? kHandleSize + 1.5f : kHandleSize
        );
    }

    const bool moving = aFocus == FocusType_Trans && !inactiveGroup;
    const bool pivoting = aFocus == FocusType_Pivot && !inactiveGroup;
    const bool customPivot = mHasPivotOverride && !inactiveGroup;
    const bool pivotActive = moving || pivoting || customPivot;
    drawPivotControl(
        aPainter, mPivotScreen, pivotActive ? activeInk : ink, outline, pivotActive
    );
    drawRotationHandle(
        aPainter, mRotationKnob, rotating ? activeInk : ink, outline, rotating
    );
}

} // namespace srt
} // namespace ctrl
