#ifndef CTRL_SRT_GESTUREEVENTS_H
#define CTRL_SRT_GESTUREEVENTS_H

#include <QVector>
#include "core/Project.h"
#include "core/TimeLineEvent.h"

namespace ctrl {
namespace srt {

// Gesture-scoped timeline announcements. A gesture writes the document live
// (the renderer blends through Project::onTimeLinePreview), but its committed
// timeline events wait until the gesture ends. At the end:
//   * a net-zero gesture discards the command and its queued events, so it
//     leaves no undo entry, no created keys and no timeline event;
//   * a genuinely changed gesture flushes every queued event in order, so
//     consumers see the same per-changing-sample sequence as before.
// Undo/redo events come from the macro's Notifier after the commit.
class GestureEventQueue {
public:
    GestureEventQueue() {}

    void begin(core::Project* aProject) {
        mProject = aProject;
        mEvents.clear();
    }

    bool isEmpty() const { return mEvents.isEmpty(); }

    void push(const core::TimeLineEvent& aEvent) {
        mEvents.push_back(aEvent);
        if (mProject) {
            mProject->notifyTimeLinePreview(mEvents.back());
        }
    }

    void flush() {
        core::Project* project = mProject;
        mProject = nullptr;
        if (!project) {
            mEvents.clear();
            return;
        }
        const QVector<core::TimeLineEvent> events = mEvents;
        mEvents.clear();
        for (core::TimeLineEvent event : events) {
            project->onTimeLineModified(event, false);
        }
    }

    void discard() {
        mProject = nullptr;
        mEvents.clear();
    }

private:
    core::Project* mProject = nullptr;
    QVector<core::TimeLineEvent> mEvents;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_GESTUREEVENTS_H
