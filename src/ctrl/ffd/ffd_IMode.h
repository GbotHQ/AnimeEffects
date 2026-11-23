#ifndef CTRL_FFD_IMODE_H
#define CTRL_FFD_IMODE_H

#include "core/CameraInfo.h"
#include "core/AbstractCursor.h"
#include "core/RenderInfo.h"
#include "ctrl/FFDParam.h"

namespace ctrl {
namespace ffd {

    class IMode {
    public:
        virtual ~IMode() {}
        virtual void updateParam(const FFDParam&) {}
        virtual bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) = 0;
        virtual void renderQt(const core::RenderInfo&, QPainter&) = 0;
        // one batch per painted frame (see IEditor::flushPendingWork)
        virtual void flushPendingWork() {}
        // True while a press is driving an edit; the editor must not reset the
        // mode in response to the drag's own command announcement (the SRT
        // rubber-band's FFD counterpart).
        virtual bool isEditing() const { return false; }

    };

} // namespace ffd
} // namespace ctrl


#endif // CTRL_FFD_IMODE_H
