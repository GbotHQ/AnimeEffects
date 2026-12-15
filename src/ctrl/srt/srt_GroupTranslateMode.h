#ifndef CTRL_SRT_GROUPTRANSLATEMODE_H
#define CTRL_SRT_GROUPTRANSLATEMODE_H

#include <QVector>
#include "util/PlacePointer.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "ctrl/ScopedModifier.h"
#include "ctrl/SRTParam.h"
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_IMode.h"
#include "ctrl/srt/srt_GroupSymbol.h"
#include "ctrl/srt/srt_MovePosition.h"

namespace ctrl {
namespace srt {

// Translation-only mode for a resolved selection of two or more roots. It
// snaps every writable root to the same world displacement, draws the
// world-aligned group AABB with a move-only affordance, skips bound/singular/
// out-of-range roots with one warning and a gray/dashed outline, and refuses
// all group rotation/scale/pivot gestures (they wait for the affine slice).
class GroupTranslateMode: public IMode {
public:
    GroupTranslateMode(
        core::Project& aProject, const QVector<core::ObjectNode*>& aRoots,
        const SRTParam& aParam, UILogger& aUILogger
    );

    void updateParam(const SRTParam& aParam) override;
    bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) override;
    void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
    bool isEditing() const override { return mDragging; }
    Qt::CursorShape cursorShape() const override;
    QCursor cursor() const override;

private:
    void buildSymbol(const core::CameraInfo& aCamera);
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
    bool mAllSkipped = false;
    MovePositionGesture mGesture;
    util::PlacePointer<ScopedModifier> mSuspend;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_GROUPTRANSLATEMODE_H
