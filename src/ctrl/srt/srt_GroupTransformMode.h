#ifndef CTRL_SRT_GROUPTRANSFORMMODE_H
#define CTRL_SRT_GROUPTRANSFORMMODE_H

#include <functional>
#include <QVector>
#include <QVector2D>
#include "util/PlacePointer.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "ctrl/ScopedModifier.h"
#include "ctrl/SRTParam.h"
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_IMode.h"
#include "ctrl/srt/srt_GroupSymbol.h"
#include "ctrl/srt/srt_GroupTransformGesture.h"

namespace ctrl {
namespace srt {

// Multi-root Transform mode on the local affine foundation. By default the
// world-aligned group AABB centre is the pivot; interior/centre moves, the top
// knob rotates, corners scale uniformly and edges scale along the world group
// axes. Every writable root is solved exactly through its parent's full affine
// at the pinned press frame.
//
// Alt over the pivot exposes a SESSION pivot override (owned by SRTEditor, not
// persisted to any node's authored centroid): Alt-dragging it moves the pin
// without deforming the artwork, rotation/scale/gizmo use it, and it resets
// when the selection or target changes (tool switch/tree restructure) while
// surviving same-selection frame/param/key mode rebuilds. A world pin stays
// fixed across a later translation of the group, like a scene cursor. Move
// Centroid remains a single-target mode refused for a multi-root selection.
class GroupTransformMode: public IMode {
public:
    GroupTransformMode(
        core::Project& aProject, const QVector<core::ObjectNode*>& aRoots,
        const SRTParam& aParam, UILogger& aUILogger,
        bool aHasPivotOverride = false,
        const QVector2D& aPivotOverrideWorld = QVector2D(),
        std::function<void(const QVector2D&)> aPivotChanged = {}
    );

    void updateParam(const SRTParam& aParam) override;
    bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
    void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
    bool isEditing() const override { return mDragging || mPivotDragging; }
    bool wantsReset() const override { return mNeedsReset; }
    Qt::CursorShape cursorShape() const override;
    QCursor cursor() const override;

private:
    void buildSymbol(const core::CameraInfo& aCamera);
    void captureBaseFrame();
    bool anyWritable() const;
    void clearState();

    core::Project& mProject;
    QVector<core::ObjectNode*> mRoots;
    QVector<bool> mRootSkipped;
    SRTParam mParam;
    UILogger& mUILogger;
    GroupSymbol mSymbol;
    FocusType mFocus;
    bool mDragging = false;
    bool mPivotDragging = false;
    bool mHasPivotOverride = false;
    QVector2D mPivotOverrideWorld;
    QVector2D mPivotDragOffset;
    QVector2D mPivotDragStart;
    std::function<void(const QVector2D&)> mPivotChanged;
    bool mNeedsReset = false;
    bool mAllSkipped = false;
    bool mHasBaseFrame = false;
    QRectF mBaseRect;
    QVector<GroupRootFrame> mBaseFrames;
    GroupTransformGesture mGesture;
    util::PlacePointer<ScopedModifier> mSuspend;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_GROUPTRANSFORMMODE_H
