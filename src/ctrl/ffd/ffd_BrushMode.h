#ifndef CTRL_FFD_BRUSHMODE_H
#define CTRL_FFD_BRUSHMODE_H

#include "core/Project.h"
#include "ctrl/Brush.h"
#include "ctrl/ffd/ffd_Target.h"
#include "ctrl/ffd/ffd_IMode.h"
#include "ctrl/ffd/ffd_MoveVertices.h"

namespace ctrl {
namespace ffd {

    class BrushMode: public IMode {
    public:
        BrushMode(core::Project& aProject, Targets& aTargets);
        virtual void updateParam(const FFDParam&);
        virtual bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&);
        virtual void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter);
        // A BRUSH STROKE IN FLIGHT MUST NOT BE RESTARTED BY ITS OWN KEY EVENT.
        // FFDEditor::updateEvent() resets the mode unless the mode reports an edit,
        // and the brush never did (DragMode does). Measured 2026-11-23: a live
        // multi-target stroke was reset mid-drag, one undo left the pushed keys and a
        // deformed limb behind, and the saved document never returned to its
        // pre-stroke bytes. The event is a key push the stroke itself made.
        virtual bool isEditing() const { return mStatus.isDrawing(); }
        // drops a stroke in flight (the tool or the target went away)
        void cancel();

    private:
        enum State {
            State_Idle,
            State_Draw,
        };

        struct Status {
            Status();
            void clear();
            bool isDrawing() const;
            State state;
            MoveVertices* commandRef;
        };

        // one stamp cost of making the command (the first) or extending it
        bool executeStamp(const BrushStamp& aStamp);
    bool executeStampNow(const BrushStamp& aStamp);
    void flushPendingWork();
    // the frame's stamps: filled by the stroke, drained by flushPendingWork
    QVector<BrushStamp> mQueuedStamps;

        core::Project& mProject;
        Targets& mTargets;
        FFDParam mParam;
        Status mStatus;
        BrushStroke mStroke;
        bool mStrokeSmoothing;
        QVector2D mCursorPos;
        bool mCursorValid = false;
    };

} // namespace ffd
} // namespace ctrl

#endif // CTRL_FFD_BRUSHMODE_H
