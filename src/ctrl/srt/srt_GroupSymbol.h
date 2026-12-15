#ifndef CTRL_SRT_GROUPSYMBOL_H
#define CTRL_SRT_GROUPSYMBOL_H

#include <QCursor>
#include <QMatrix4x4>
#include <QPainter>
#include <QRectF>
#include <QVector>
#include "core/CameraInfo.h"
#include "core/RenderInfo.h"
#include "ctrl/srt/srt_FocusType.h"

namespace ctrl {
namespace srt {

struct GroupRootFrame {
    QRectF rect;
    QMatrix4x4 world;
    bool valid = false;
    bool skipped = false;
};

// The multi-root Transform gizmo. Deliberately MOVE ONLY: it draws the
// world-aligned union frame, a center move affordance, and each root's own
// content frame (gray/dashed when that root is skipped), and never draws or
// hit-tests rotation, scale or pivot controls. Those need the local affine
// foundation before they can be exact for a group.
class GroupSymbol {
public:
    void build(
        const QRectF& aWorldRect, const QVector<GroupRootFrame>& aRoots,
        const core::CameraInfo& aCamera
    );

    // aScreenPos is the cursor's screen position (as Symbol::findFocus).
    // aEditPivot is accepted for interface symmetry and ignored: a group has no
    // pivot gesture in this slice.
    FocusType findFocus(const QVector2D& aScreenPos, bool aEditPivot = false);
    Qt::CursorShape cursorShape(FocusType aFocus) const;
    QVector2D pivotWorld() const { return mPivotWorld; }
    bool isValid() const { return mValid; }
    bool allSkipped() const { return mAllSkipped; }

    void draw(
        const core::RenderInfo& aInfo, QPainter& aPainter, FocusType aFocus,
        bool grayOut = false
    ) const;

private:
    struct RootFrame {
        QPointF p[4];
        bool skipped = false;
    };
    QPointF mP[4];
    QPointF mHitP[4];
    QPointF mCenter;
    QVector2D mPivotWorld;
    QVector<RootFrame> mRoots;
    bool mValid = false;
    bool mAllSkipped = false;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_GROUPSYMBOL_H
