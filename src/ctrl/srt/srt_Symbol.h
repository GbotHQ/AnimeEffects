#ifndef CTRL_SRT_SYMBOL_H
#define CTRL_SRT_SYMBOL_H

#include <QCursor>
#include <QMatrix4x4>
#include <QRectF>
#include "core/RenderInfo.h"
#include "core/CameraInfo.h"
#include "ctrl/srt/srt_FocusType.h"

namespace ctrl {
namespace srt {

    float getSymbolScale(const core::CameraInfo& aCamera);

    // The curved-arrow pointer shown over the rotation handle. Same source glyph
    // as the handle itself, outlined so it reads on dark and light artwork.
    QCursor rotationCursor();

    class Symbol {
    public:
        typedef std::pair<FocusType, QVector2D> FocusData;

        Symbol();

        // aContentWorld maps the target's content coordinates to world space;
        // aContentRect is the real layer/group bounds in those coordinates.
        void build(const QMatrix4x4& aContentWorld, const QRectF& aContentRect,
                   const QVector2D& aPivotWorld, const core::CameraInfo& aCamera);

        FocusData findFocus(const QVector2D& aWorldPos, bool aEditPivot = false);
        QVector2D pivotWorld() const { return mPivotWorld; }
        // The resize cursor follows the SCREEN direction of the handle, not just
        // its semantic axis: a rotated box's right edge may resize vertically.
        Qt::CursorShape cursorShape(FocusType aFocus) const;

        void draw(const core::RenderInfo& aInfo, QPainter& aPainter, FocusType aFocus,
                  bool grayOut, bool aShowPivot = true) const;

    private:
        QPointF c;
        QPointF pivot;
        QPointF rotationAnchor;
        QPointF r;
        QPointF p[4];
        QPointF v[4];
        QPointF ev[4];
        QVector2D mPivotWorld;
        int mFocusIndex = -1;
    };

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_SYMBOL_H
