#include "ctrl/srt/srt_GroupSymbol.h"

#include <QColor>
#include <QPen>
#include <cmath>
#include "core/Constant.h"
#include "gui/theme/Colors.h"
#include "util/CollDetect.h"

namespace {
constexpr float kTransRange = 13.0f;
constexpr qreal kMinScreenExtent = 16.0;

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

} // namespace

namespace ctrl {
namespace srt {

void GroupSymbol::build(
    const QRectF& aWorldRect, const QVector<GroupRootFrame>& aRoots,
    const core::CameraInfo& aCamera
) {
    mRoots.clear();
    mValid = false;
    mAllSkipped = false;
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
    mPivotWorld = QVector2D(rect.center());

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
    if ((maxX - minX) < 1.0 && (maxY - minY) < 1.0) {
        const qreal half = kMinScreenExtent * 0.5;
        mHitP[0] = QPointF(mCenter.x() - half, mCenter.y() - half);
        mHitP[1] = QPointF(mCenter.x() + half, mCenter.y() - half);
        mHitP[2] = QPointF(mCenter.x() + half, mCenter.y() + half);
        mHitP[3] = QPointF(mCenter.x() - half, mCenter.y() + half);
        for (int i = 0; i < 4; ++i) {
            mP[i] = snapPoint(mHitP[i], dpr);
        }
        mCenter = (mP[0] + mP[1] + mP[2] + mP[3]) / 4.0;
    }
    mValid = true;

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
    (void)aEditPivot;
    if (!mValid || mAllSkipped) {
        return FocusType_TERM;
    }
    const QPointF point = aScreenPos.toPointF();
    if (QVector2D(mCenter - point).length() <= kTransRange) {
        return FocusType_Trans;
    }
    const QPointF reversed[4] = { mHitP[0], mHitP[3], mHitP[2], mHitP[1] };
    if (util::CollDetect::isInside(mHitP, 4, point)
        || util::CollDetect::isInside(reversed, 4, point)) {
        return FocusType_Trans;
    }
    return FocusType_TERM;
}

Qt::CursorShape GroupSymbol::cursorShape(FocusType aFocus) const {
    return aFocus == FocusType_Trans ? Qt::SizeAllCursor : Qt::ArrowCursor;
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

    const QColor outline = toned(colors.base, grayOut);
    const QColor ink = toned(colors.focus, grayOut);
    const QColor activeInk = toned(colors.accentBright, grayOut);
    const QColor mutedInk = toned(colors.focus, grayOut, 0.60f);
    const QColor skippedInk = toned(colors.textMuted, grayOut);

    // Each root's own frame: quiet confirmation of what moves; skipped roots
    // are gray and dashed so the warning on the log and the outline agree.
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

    const bool inactiveGroup = grayOut || mAllSkipped;
    for (int i = 0; i < 4; ++i) {
        const QPointF& from = mP[i];
        const QPointF& to = mP[(i + 1) % 4];
        if (inactiveGroup) {
            dashedLine(aPainter, from, to, skippedInk);
        } else {
            strokedLine(aPainter, from, to, outline, ink);
        }
    }

    // The one move affordance: a small four-way cross at the group pivot.
    // There is deliberately no rotation knob, corner/edge handle or pivot ring.
    const bool moving = aFocus == FocusType_Trans;
    const QColor moveInk = inactiveGroup ? skippedInk : (moving ? activeInk : ink);
    const QPointF horizontal(5.0, 0.0);
    const QPointF vertical(0.0, 5.0);
    if (!inactiveGroup) {
        strokedLine(aPainter, mCenter - horizontal, mCenter + horizontal, outline, moveInk);
        strokedLine(aPainter, mCenter - vertical, mCenter + vertical, outline, moveInk);
    } else {
        dashedLine(aPainter, mCenter - horizontal, mCenter + horizontal, moveInk);
        dashedLine(aPainter, mCenter - vertical, mCenter + vertical, moveInk);
    }
    aPainter.setPen(Qt::NoPen);
    aPainter.setBrush(moveInk);
    aPainter.drawEllipse(mCenter, 1.4, 1.4);
}

} // namespace srt
} // namespace ctrl
