#include "util/MathUtil.h"
#include "util/Circle.h"
#include "util/CollDetect.h"
#include "core/Constant.h"
#include "gui/theme/Colors.h"
#include "ctrl/srt/srt_Symbol.h"
#include <QColor>
#include <QCursor>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>
#include <cmath>

namespace {
static const float kRotationOffset = 18.0f;
static const float kCornerRange = 11.0f;
static const float kEdgeRange = 11.0f;
static const float kEdgeHitDistance = 7.0f;
static const float kTransRange = 13.0f;
static const float kRotCircleRange = 12.0f;
static const float kHandleSize = 6.5f;
static const float kFrameWidth = 1.0f;

// A 1px stroke is crisp only when its centre sits on a device-pixel centre.
// Screen coordinates here are logical, so the half-step is in device pixels and
// divided back out; at DPR 2 a 1-logical-pixel line still lands on a 2-device-pixel
// boundary instead of spreading across three.
qreal snapFrameCoordinate(qreal aValue, qreal aDpr) {
    const qreal dpr = aDpr > 0.0 ? aDpr : 1.0;
    return (std::floor(aValue * dpr) + 0.5) / dpr;
}

QPointF snapFramePoint(const QPointF& aPoint, qreal aDpr) {
    return QPointF(snapFrameCoordinate(aPoint.x(), aDpr),
                   snapFrameCoordinate(aPoint.y(), aDpr));
}

QColor tone(QColor aColor, bool aGrayOut, float aStrength = 1.0f) {
    if (aGrayOut) {
        const int gray = qGray(aColor.rgb());
        aColor = QColor(gray, gray, gray);
    }
    aColor.setAlphaF(aColor.alphaF() * aStrength);
    return aColor;
}

void drawStrokedLine(QPainter& aPainter, const QPointF& aFrom, const QPointF& aTo,
                     const QColor& aOutline, const QColor& aInk, float aWidth = kFrameWidth) {
    aPainter.setPen(QPen(aOutline, aWidth + 1.6f, Qt::SolidLine, Qt::RoundCap));
    aPainter.drawLine(aFrom, aTo);
    aPainter.setPen(QPen(aInk, aWidth, Qt::SolidLine, Qt::RoundCap));
    aPainter.drawLine(aFrom, aTo);
}

void drawRotationLink(QPainter& aPainter, const QPointF& aAnchor, const QPointF& aKnob,
                      const QColor& aInk) {
    QVector2D direction(aKnob - aAnchor);
    if (direction.length() < core::Constant::normalizable()) {
        return;
    }
    direction.normalize();
    aPainter.setPen(QPen(aInk, 1.0, Qt::SolidLine, Qt::FlatCap));
    aPainter.drawLine(aAnchor, aKnob - direction.toPointF() * 3.4f);
}

// The rotation POINTER is the standard Phosphor clockwise arrow. The resting
// gizmo handle is a neutral knob (see drawRotationHandle); the cursor carries
// the rotation meaning without forcing an unreadable icon into a 15px gizmo.
const QImage& rotationGlyphMask() {
    static const QImage mask = [] {
        QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QSvgRenderer renderer(QStringLiteral(":/icons/ph/arrow-clockwise.svg"));
        Q_ASSERT_X(renderer.isValid(), "rotationGlyphMask", "missing rotation glyph resource");
        if (renderer.isValid()) {
            QPainter painter(&image);
            renderer.render(&painter, QRectF(0.0, 0.0, 64.0, 64.0));
        }
        return image;
    }();
    return mask;
}

QImage tintedRotationGlyph(const QColor& aColor) {
    static QHash<QRgb, QImage> cache;
    const QRgb key = aColor.rgba();
    const auto found = cache.constFind(key);
    if (found != cache.constEnd()) {
        return *found;
    }
    QImage tinted = rotationGlyphMask();
    QPainter painter(&tinted);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(tinted.rect(), aColor);
    painter.end();
    cache.insert(key, tinted);
    return tinted;
}

// The rotation control is a small neutral knob, not an icon. At a 15px gizmo
// scale every circular-arrow glyph collapses into an unreadable "C"; the knob
// reads as a handle, and the curved-arrow CURSOR carries the rotation meaning.
// Hover adds a thin ring around the knob without enlarging its resting footprint.
void drawRotationHandle(QPainter& aPainter, const QPointF& aCenter,
                        const QColor& aInk, const QColor& aOutline, bool aActive) {
    if (aActive) {
        aPainter.setPen(QPen(aInk, 1.3, Qt::SolidLine, Qt::RoundCap));
        aPainter.setBrush(Qt::NoBrush);
        aPainter.drawEllipse(aCenter, 7.5, 7.5);
    }
    aPainter.setPen(QPen(aOutline, 1.0));
    aPainter.setBrush(aInk);
    aPainter.drawEllipse(aCenter, 3.4, 3.4);
}

void drawBoxHandle(QPainter& aPainter, const QPointF& aCenter,
                   const QColor& aInk, const QColor& aOutline, float aSize = kHandleSize) {
    const QRectF box(aCenter.x() - aSize * 0.5f,
                     aCenter.y() - aSize * 0.5f,
                     aSize, aSize);
    aPainter.setPen(QPen(aOutline, 1.0, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
    aPainter.setBrush(aInk);
    aPainter.drawRect(box);
}

void drawPivotControl(QPainter& aPainter, const QPointF& aCenter,
                      const QColor& aInk, const QColor& aOutline, bool aActive) {
    const QVector2D directions[4] = {
        QVector2D(1, 0), QVector2D(0, 1), QVector2D(-1, 0), QVector2D(0, -1)
    };
    for (const QVector2D& direction : directions) {
        drawStrokedLine(aPainter,
                        aCenter + direction.toPointF() * 1.8f,
                        aCenter + direction.toPointF() * 4.6f,
                        aOutline, aInk);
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

using namespace core;

namespace ctrl {
namespace srt {

    float getSymbolScale(const core::CameraInfo& aCamera) {
        const QSize screenSize = aCamera.screenSize();
        const float screenScale = xc_clamp(
            std::min(screenSize.width(), screenSize.height()) / 600.0f, 0.75f, 1.5f
        );
        return screenScale / aCamera.scale();
    }

    QCursor rotationCursor() {
        static const QCursor cursor = [] {
            QPixmap pixmap(32, 32);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawImage(QRectF(2.0, 2.0, 28.0, 28.0),
                              tintedRotationGlyph(Qt::black));
            painter.drawImage(QRectF(4.0, 4.0, 24.0, 24.0),
                              tintedRotationGlyph(Qt::white));
            painter.end();
            return QCursor(pixmap, 16, 16);
        }();
        return cursor;
    }

    Symbol::Symbol() {}

    void Symbol::build(const QMatrix4x4& aContentWorld, const QRectF& aContentRect,
                       const QVector2D& aPivotWorld, const CameraInfo& aCamera) {
        const qreal dpr = aCamera.devicePixelRatio();
        p[0] = snapFramePoint(aCamera.toScreenPos(aContentWorld.map(aContentRect.topLeft())), dpr);
        p[1] = snapFramePoint(aCamera.toScreenPos(aContentWorld.map(aContentRect.topRight())), dpr);
        p[2] = snapFramePoint(aCamera.toScreenPos(aContentWorld.map(aContentRect.bottomRight())), dpr);
        p[3] = snapFramePoint(aCamera.toScreenPos(aContentWorld.map(aContentRect.bottomLeft())), dpr);
        c = (p[0] + p[1] + p[2] + p[3]) / 4.0f;
        pivot = aCamera.toScreenPos(aPivotWorld).toPointF();
        mPivotWorld = aPivotWorld;

        for (int i = 0; i < 4; ++i) {
            v[i] = (p[i] + p[(i + 1) % 4]) * 0.5f - c;
            ev[i] = p[i] - c;
            if (QVector2D(v[i]).length() < Constant::normalizable()) {
                v[i] = -util::MathUtil::getRotateVector90Deg(QVector2D(ev[(i + 1) % 4])).toPointF();
            }
            if (QVector2D(ev[i]).length() < Constant::normalizable()) {
                ev[i] = -util::MathUtil::getRotateVector90Deg(QVector2D(v[(i + 1) % 4])).toPointF();
            }
        }

        // THE KNOB BELONGS TO THE CONTENT'S OWN TOP EDGE. Picking the screen-top
        // edge made it hop around the box as the layer rotated and told the user
        // nothing about orientation. Edge 0 is the content top edge through the
        // node's real CSRT matrix, so the hairline and knob turn with the layer.
        rotationAnchor = c + v[0];
        QVector2D outward(v[0]);
        if (outward.length() < Constant::normalizable()) {
            outward = QVector2D(0, -1);
        }
        r = snapFramePoint(
            rotationAnchor + outward.normalized().toPointF() * kRotationOffset, dpr
        );
    }

    Symbol::FocusData Symbol::findFocus(const QVector2D& aWorldPos, bool aEditPivot) {
        mFocusIndex = -1;
        // CollDetect::isInside requires one winding. A reflected local affine
        // (negative determinant) flips the projected polygon, so try the reverse
        // order too; the frame must remain grabbable in every scale direction.
        const QPointF point = aWorldPos.toPointF();
        const QPointF reversed[4] = { p[0], p[3], p[2], p[1] };
        const bool inside = util::CollDetect::isInside(p, 4, point)
                            || util::CollDetect::isInside(reversed, 4, point);
        if (aEditPivot && util::Circle(pivot, kTransRange).isInside(aWorldPos)) {
            return FocusData(FocusType_Pivot, QVector2D());
        }
        if (util::Circle(r, kRotCircleRange).isInside(aWorldPos)) {
            return FocusData(FocusType_Rotate, QVector2D(r - pivot).normalized());
        }

        for (int i = 0; i < 4; ++i) {
            const float distance = QVector2D(p[i] - aWorldPos.toPointF()).length();
            if (distance < kCornerRange && (inside || distance < 6.0f)) {
                mFocusIndex = i;
                return FocusData(FocusType_Scale, QVector2D(p[i] - pivot).normalized());
            }
        }

        if (util::Circle(c, kTransRange).isInside(aWorldPos)) {
            return FocusData(FocusType_Trans, aWorldPos - QVector2D(c));
        }

        for (int i = 0; i < 4; ++i) {
            const QPointF handle = c + v[i];
            const float distance = QVector2D(handle - aWorldPos.toPointF()).length();
            if (distance < kEdgeRange && (inside || distance < 6.0f)) {
                mFocusIndex = i;
                return FocusData((i % 2 == 0) ? FocusType_ScaleY : FocusType_ScaleX,
                                 QVector2D(v[i]).normalized());
            }
        }

        for (int i = 0; i < 4; ++i) {
            util::Segment2D edge(QVector2D(p[i]), QVector2D(p[(i + 1) % 4] - p[i]));
            if (edge.dir.length() >= Constant::normalizable()
                && util::CollDetect::getMinDistanceSquared(edge, aWorldPos)
                    < kEdgeHitDistance * kEdgeHitDistance) {
                mFocusIndex = i;
                return FocusData((i % 2 == 0) ? FocusType_ScaleY : FocusType_ScaleX,
                                 QVector2D(v[i]).normalized());
            }
        }

        if (inside) {
            return FocusData(FocusType_Trans, aWorldPos - QVector2D(c));
        }

        return FocusData(FocusType_TERM, QVector2D());
    }

    Qt::CursorShape Symbol::cursorShape(FocusType aFocus) const {
        switch (aFocus) {
        case FocusType_Trans: return Qt::SizeAllCursor;
        case FocusType_Rotate: return Qt::CrossCursor;
        case FocusType_Scale: {
            if (mFocusIndex < 0 || mFocusIndex >= 4) {
                return Qt::SizeAllCursor;
            }
            const QPointF corner = p[mFocusIndex] - c;
            // Screen Y grows downward: top-left and bottom-right run "\", the
            // other two run "/". SizeBDiag is Qt's "/" cursor.
            return corner.x() * corner.y() >= 0.0
                ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
        }
        case FocusType_ScaleX:
        case FocusType_ScaleY: {
            if (mFocusIndex < 0 || mFocusIndex >= 4) {
                return Qt::SizeAllCursor;
            }
            const QPointF normal = v[mFocusIndex];
            return qAbs(normal.x()) >= qAbs(normal.y())
                ? Qt::SizeHorCursor : Qt::SizeVerCursor;
        }
        default: return Qt::ArrowCursor;
        }
    }

    void Symbol::draw(const RenderInfo& aInfo, QPainter& aPainter, FocusType aFocus,
                      bool grayOut, bool aShowPivot) const {
        (void)aInfo;
        const theme::Colors& colors = theme::Colors::current();
        aPainter.setRenderHint(QPainter::Antialiasing, true);
        aPainter.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const QColor outline = tone(colors.base, grayOut);
        const QColor ink = tone(colors.focus, grayOut);
        const QColor activeInk = tone(colors.accentBright, grayOut);
        const QColor linkInk = tone(ink, grayOut, 0.75f);
        const bool rotating = aFocus == FocusType_Rotate;

        // The knob is attached by a hairline to the content's own top edge. Draw
        // the link first: the frame and the edge handle cover its root, so it reads
        // as a stem rather than a line crossing the gizmo.
        drawRotationLink(aPainter, rotationAnchor, r,
                         rotating ? activeInk : linkInk);

        // HOVERING A CONTROL NEVER DIMS THE REST OF THE GIZMO. The old
        // `hasFocus ? 0.28 : 1.0` wash left one point bright while the edge the
        // user was actually resizing faded out. Focus now adds accent ink to the
        // affected edge and handle; every other part keeps its normal contrast.
        bool activeEdge[4] = { false, false, false, false };
        if (mFocusIndex >= 0 && mFocusIndex < 4) {
            if (aFocus == FocusType_Scale) {
                activeEdge[mFocusIndex] = true;
                activeEdge[(mFocusIndex + 3) % 4] = true;
            } else if (aFocus == FocusType_ScaleX || aFocus == FocusType_ScaleY) {
                activeEdge[mFocusIndex] = true;
            }
        }

        for (int i = 0; i < 4; ++i) {
            drawStrokedLine(aPainter, p[i], p[(i + 1) % 4], outline, ink);
        }
        for (int i = 0; i < 4; ++i) {
            if (activeEdge[i]) {
                drawStrokedLine(aPainter, p[i], p[(i + 1) % 4], outline, activeInk, 2.0f);
            }
        }

        for (int i = 0; i < 4; ++i) {
            const bool active = aFocus == FocusType_Scale && mFocusIndex == i;
            drawBoxHandle(aPainter, p[i], active ? activeInk : ink, outline,
                          active ? kHandleSize + 1.5f : kHandleSize);
        }
        for (int i = 0; i < 4; ++i) {
            const bool active = (aFocus == FocusType_ScaleX || aFocus == FocusType_ScaleY)
                && mFocusIndex == i;
            drawBoxHandle(aPainter, c + v[i], active ? activeInk : ink, outline,
                          active ? kHandleSize + 1.5f : kHandleSize);
        }

        const bool moving = aFocus == FocusType_Trans;
        const bool pivoting = aFocus == FocusType_Pivot;
        if (aShowPivot) {
            drawPivotControl(aPainter, pivot,
                             (moving || pivoting) ? activeInk : ink,
                             outline, moving || pivoting);
        }

        drawRotationHandle(aPainter, r, rotating ? activeInk : ink, outline, rotating);
    }

} // namespace srt
} // namespace ctrl
