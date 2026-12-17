#ifndef CTRL_FFD_DRAGMODE_H
#define CTRL_FFD_DRAGMODE_H

#include <QPointF>
#include <QVector>
#include <QVector2D>
#include "cmnd/BasicCommands.h"
#include "core/Project.h"
#include "ctrl/ffd/ffd_Target.h"
#include "ctrl/ffd/ffd_IMode.h"
#include "ctrl/ffd/ffd_Selection.h"

namespace ctrl {
class FFDEditor;
}

namespace ctrl {
namespace ffd {
    // Transform-frame handle geometry (screen pixels). Handles sit just outside
    // the selection bounds so they never sit on top of the FFD vertices the
    // user is editing; the rotation knob hangs further above the top edge.
    constexpr qreal kFrameHandleGap = 6.0;
    constexpr qreal kRotationKnobOffset = 22.0;

    class PositionsCommand;
    class WorldSpace;

    // Edit points (the Type_Drag slot): persistent weighted selection across
    // all targets, nearest screen-space picking, box/lasso selection with a
    // world-space falloff feather, move/rotate/scale around a drivable pivot,
    // and one undo entry per gesture.
    class DragMode: public IMode {
    public:
        explicit DragMode(FFDEditor& aEditor);

        virtual void updateParam(const FFDParam&) override;
        virtual bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
        virtual void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
        bool isEditing() const override;
        bool cancelEdit() override;
        Qt::CursorShape cursorShape() const override;
        QString hudText() const { return mHudText; }

    private:
        enum State {
            State_Idle,
            State_Click,
            State_PointDrag,
            State_Transform,
            State_Pivot,
            State_Marquee,
        };
        enum Focus {
            Focus_None,
            Focus_Point,
            Focus_FrameBody,
            Focus_CornerTL,
            Focus_CornerTR,
            Focus_CornerBL,
            Focus_CornerBR,
            Focus_EdgeTop,
            Focus_EdgeBottom,
            Focus_EdgeLeft,
            Focus_EdgeRight,
            Focus_Rotate,
            Focus_Pivot,
        };

        struct HitPoint {
            int target = -1;
            int vertex = -1;
            float distance = 1.0e30f;
            bool valid() const { return target >= 0 && vertex >= 0; }
        };
        struct FrameInfo {
            bool valid = false;
            QPointF min;
            QPointF max;
            QPointF topMid;
            QPointF bottomMid;
            QPointF leftMid;
            QPointF rightMid;
            QPointF topLeft;
            QPointF topRight;
            QPointF bottomLeft;
            QPointF bottomRight;
            QPointF topEdge;
            QPointF bottomEdge;
            QPointF leftEdge;
            QPointF rightEdge;
            QPointF knob;
            QPointF pivot;
            bool hasPivot = false;
        };

        void clearState();
        void notify();
        HitPoint findNearestPoint(const core::CameraInfo& aCamera, const QPointF& aScreenPos) const;
        QPointF vertexScreen(const core::CameraInfo& aCamera, int aTarget, int aVertex) const;
        QVector2D vertexWorld(int aTarget, int aVertex) const;
        FrameInfo computeFrame(const core::CameraInfo& aCamera) const;
        Focus hitFrame(const FrameInfo& aFrame, const QPointF& aScreenPos) const;

        void selectPointClick(const core::CameraInfo& aCamera, const HitPoint& aHit,
                              Qt::KeyboardModifiers aModifiers);
        void applyPolygonSelection(const QVector<QVector2D>& aWorldPolygon,
                                   Qt::KeyboardModifiers aModifiers);
        void snapshotGesture();
        void computeAfterPositions(const core::CameraInfo& aCamera, const QPointF& aScreenPos,
                                   Qt::KeyboardModifiers aModifiers,
                                   QVector<QVector<gl::Vector3>>& aAfter);
        void applyGesture(const core::CameraInfo& aCamera, const QPointF& aScreenPos,
                          Qt::KeyboardModifiers aModifiers);
        void ensureCommand(const QVector<QVector<gl::Vector3>>& aAfter);
        void discardCommand(bool aRestoreSelection);
        void finishGesture(bool aCommit);
        void updateHud(const QVector2D& aDelta, double aAngle, double aScale, bool aAxisLock,
                       bool aSnap, bool aIsRotate, bool aIsScale);

        FFDEditor& mEditor;
        core::Project& mProject;
        Targets& mTargets;
        FFDParam mParam;

        State mState = State_Idle;
        HitPoint mHover;
        Focus mHoverFocus = Focus_None;
        HitPoint mActiveHit;
        QPointF mPressScreen;
        QVector2D mPressWorld;
        QPointF mCurrentScreen;
        QVector2D mCurrentWorld;
        Qt::KeyboardModifiers mPressModifiers = Qt::NoModifier;

        // Gesture snapshots (indexed by target order).
        QVector<QVector<gl::Vector3>> mBasePositions;
        QVector<QVector<float>> mGestureWeights;
        QVector<int> mTouched;
        QVector<int> mOwnedTargets;
        PositionsCommand* mCommand = nullptr;
        bool mCommandStarted = false;
        SelectionState mPreSelection;

        // Transform frame gesture state.
        Focus mFocus = Focus_None;
        FrameInfo mPressFrame;
        QVector2D mPivotWorld;
        QPointF mPivotScreen;
        QPointF mScalePressVec;
        QVector2D mRotateLastVec;
        double mRotateAccum = 0.0;
        QVector2D mLastWorldDelta;
        bool mAxisLocked = false;
        bool mSnapped = false;
        bool mShiftAxisX = true;

        // Marquee state.
        QPointF mMarqueeStart;
        QPointF mMarqueeCurrent;
        QVector<QPointF> mMarqueePoints;

        // HUD.
        QString mHudText;
        QPointF mHudPos;
    };

} // namespace ffd
} // namespace ctrl

#endif // CTRL_FFD_DRAGMODE_H
