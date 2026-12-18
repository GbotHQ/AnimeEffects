#ifndef CTRL_POSE_IMODE_H
#define CTRL_POSE_IMODE_H

#include "core/CameraInfo.h"
#include "core/AbstractCursor.h"
#include "core/RenderInfo.h"
#include "ctrl/PoseParam.h"

namespace ctrl {
namespace bone {
class Focuser;
}
namespace pose {

    class IMode {
    public:
        virtual ~IMode() {}
        virtual void updateParam(const PoseParam& aParam) { mAutoKey = aParam.autoKey; }

        void setConstraintsVisible(bool aVisible) { mConstraintsVisible = aVisible; }

        virtual bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) = 0;

        // True while a press is still being edited. A drag's own key announcement
        // reaches the editor (Driver::updateKey -> updateEvent(TimeKey)); without
        // this the editor would reset the target and DESTROY this mode inside the
        // mode's own method on the first sample. The SRT and FFD editors carry the
        // same guard for the same reason.
        virtual bool isEditing() const { return false; }
        virtual bone::Focuser* focuser() { return nullptr; }
        virtual Qt::CursorShape cursorShape() const { return Qt::ArrowCursor; }
        virtual QCursor cursor() const { return QCursor(cursorShape()); }
        virtual void renderQt(const core::RenderInfo&, QPainter&) = 0;

    protected:
        bool constraintsVisible() const { return mConstraintsVisible; }
        bool autoKey() const { return mAutoKey; }

    private:
        bool mConstraintsVisible = true;
        bool mAutoKey = false;
    };

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_IMODE_H
