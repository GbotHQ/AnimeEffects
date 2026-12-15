#ifndef CTRL_SRT_GROUPTRANSFORMMODE_H
#define CTRL_SRT_GROUPTRANSFORMMODE_H

#include <QVector>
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

// Multi-root Transform mode on the local affine foundation. The world-aligned
// group AABB centre is the pivot; interior/centre moves, the top knob rotates,
// corners scale uniformly and edges scale along the world group axes. Every
// writable root is solved exactly through its parent's full affine at the
// pinned press frame. Alt/pivot editing is ignored; Move Centroid remains a
// single-target mode refused for a multi-root selection.
class GroupTransformMode: public IMode {
public:
    GroupTransformMode(
        core::Project& aProject, const QVector<core::ObjectNode*>& aRoots,
        const SRTParam& aParam, UILogger& aUILogger
    );

    void updateParam(const SRTParam& aParam) override;
    bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
    void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
    bool isEditing() const override { return mDragging; }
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
