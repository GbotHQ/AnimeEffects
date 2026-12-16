#ifndef CTRL_SRT_IMODE
#define CTRL_SRT_IMODE

#include <QCursor>
#include "core/CameraInfo.h"
#include "core/AbstractCursor.h"
#include "core/RenderInfo.h"
#include "ctrl/SRTParam.h"

namespace ctrl {
namespace srt {

    class IMode {
    public:
        virtual ~IMode() {}
        virtual void updateParam(const SRTParam&) {}
        virtual bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) = 0;
        // True while a press is driving an edit. The editor must not reset the
        // mode in response to the drag's OWN command announcement: that deletes
        // the press anchor and the next sample has no focus (the reported SRT
        // "rubber-band").
        virtual bool isEditing() const { return false; }
        // The mode aborted its gesture (e.g. an undo took the modifiable command
        // slot); the editor must rebuild its target/key preview from the document.
        virtual bool wantsReset() const { return false; }
        virtual Qt::CursorShape cursorShape() const { return Qt::ArrowCursor; }
        // The shape alone cannot express Modify's curved rotation pointer.
        virtual QCursor cursor() const { return QCursor(cursorShape()); }
        virtual void renderQt(const core::RenderInfo&, QPainter&) = 0;
    };

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_IMODE
