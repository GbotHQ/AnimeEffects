#ifndef CTRL_SRTEDITOR_H
#define CTRL_SRTEDITOR_H

#include <QPainter>
#include <QVector>
#include <QVector2D>
#include "util/LifeLink.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/RenderInfo.h"
#include "core/AbstractCursor.h"
#include "ctrl/IEditor.h"
#include "ctrl/SRTParam.h"
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_KeyOwner.h"
#include "ctrl/srt/srt_IMode.h"

namespace ctrl {

class SRTEditor: public IEditor {
public:
    SRTEditor(core::Project& aProject, UILogger& aUILogger);
    ~SRTEditor();

    bool setTarget(core::ObjectNode* aTarget) override;
    // The tree's whole selection: resolved to outermost editable roots in input
    // (document) order. An empty selection clears the tool without a rejection;
    // a selection with only unusable nodes is refused. Re-announcing the same
    // roots while a mode is alive is a no-op (tree row rebuilds during a drag).
    bool setSelection(
        core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
    );
    QVector<core::ObjectNode*> targetNodes() const { return mRoots; }
    // Session-only group pivot override (Alt-drag): not persisted on any node,
    // reset when the selection/target changes, preserved across same-selection
    // frame/key/param mode rebuilds. See srt_GroupTransformMode.h.
    bool hasGroupPivotOverride() const { return mHasGroupPivotOverride; }
    QVector2D groupPivotWorld() const { return mGroupPivotWorld; }

    void updateParam(const SRTParam& aParam);

    bool updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) override;
    void updateEvent(EventType) override;

    void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
    Qt::CursorShape cursorShape() const override;
    QCursor cursor() const override;

    util::LifeLink::Pointee<SRTEditor> pointee() { return mLifeLink.pointee<SRTEditor>(this); }

private:
    void resetCurrentTarget();
    bool initializeKey(core::TimeLine& aLine, QString* aMessage = nullptr);
    void finalize();
    void createMode();

    core::Project& mProject;
    util::LifeLink mLifeLink;
    UILogger& mUILogger;

    SRTParam mParam;
    core::ObjectNode* mTarget;
    QVector<core::ObjectNode*> mRoots;
    QVector<int> mGroupSkipLogged;
    bool mIsGroup = false;
    bool mHasGroupPivotOverride = false;
    QVector2D mGroupPivotWorld;
    bool mResetPending = false;
    srt::KeyOwner mKeyOwner;
    QScopedPointer<srt::IMode> mCurrent;
};

} // namespace ctrl

#endif // CTRL_SRTEDITOR_H
