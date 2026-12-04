#ifndef CTRL_SRTEDITOR_H
#define CTRL_SRTEDITOR_H

#include <QPainter>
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
    srt::KeyOwner mKeyOwner;
    QScopedPointer<srt::IMode> mCurrent;
};

} // namespace ctrl

#endif // CTRL_SRTEDITOR_H
