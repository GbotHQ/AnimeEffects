#ifndef CTRL_IEDITOR
#include <QCursor>
#include <QRect>
#define CTRL_IEDITOR

#include "core/Project.h"
#include <Qt>

namespace ctrl {

class IEditor {
public:
    enum EventType {
        EventType_Frame,
        EventType_TimeKey,
        EventType_Tree,
        EventType_Resource,
        EventType_ProjectAttribute
    };

    virtual ~IEditor() {}

    virtual bool setTarget(core::ObjectNode* aTarget) = 0;

    virtual bool updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) = 0;
    virtual Qt::CursorShape cursorShape() const { return Qt::ArrowCursor; }
    // Editors with a glyph cursor (Transform's rotation pointer) override this;
    // the shape method remains the fallback for every widget/editor that only
    // needs a stock cursor.
    virtual QCursor cursor() const { return QCursor(cursorShape()); }

    virtual void updateEvent(EventType aType) = 0;

    virtual void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) = 0;

    // Escape cancels an in-flight gesture before any global command handling.
    // True when a gesture was cancelled (the caller consumes the key).
    virtual bool cancelEdit() { return false; }

    // WORK THE EDITOR DEFERRED TO THE FRAME. A brush sample may be QUEUED (its document work is
    // cheap and its per-sample GL is not), and the viewport calls this once at the start of a
    // paint: one batch per frame, whatever the sample rate. Editors with nothing to defer do
    // nothing.
    virtual void flushPendingWork() {}

};

} // namespace ctrl

#endif // CTRL_IEDITOR
