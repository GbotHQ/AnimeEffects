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

// The multi-root Transform gizmo: the world-aligned group AABB with the same
// handle grammar as the single-target Symbol. Corners are uniform scale, edge
// pucks/bands are world-axis scale, the top knob is rotation, and the interior
// or centre cross moves. Alt/pivot editing is never exposed for a group; each
// root's own content frame is drawn quietly (gray/dashed when skipped).
class GroupSymbol {
public:
    void build(
        const QRectF& aWorldRect, const QVector<GroupRootFrame>& aRoots,
        const core::CameraInfo& aCamera
    );

    // aScreenPos is the cursor's screen position (as Symbol::findFocus).
    // aEditPivot is accepted for interface symmetry and ignored: group mode has
    // no pivot editing gesture.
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
    QPointF mV[4];
    QPointF mEV[4];
    QPointF mRotationAnchor;
    QPointF mRotationKnob;
    QVector2D mPivotWorld;
    QVector<RootFrame> mRoots;
    bool mValid = false;
    bool mAllSkipped = false;
    int mFocusIndex = -1;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_GROUPSYMBOL_H
