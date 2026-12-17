#ifndef CTRL_PROP_PROPERTYLIVESESSION_H
#define CTRL_PROP_PROPERTYLIVESESSION_H

#include <memory>
#include <QVector>

#include "ctrl/prop/PropertyBatch.h"

namespace cmnd { class Base; }
namespace core { class Project; }

namespace ctrl {
namespace prop {

// One Inspector field gesture: pins the project frame, the supporting target
// set, the auto-key flag and the per-target plan on the first change. Later
// samples rewrite the SAME aggregate command and emit one event; commit keeps
// the command as one undo entry; cancel discards it through the stack and
// emits one undo-style notification so the restored document repaints.
class PropertyLiveSession {
public:
    enum class Kind { None, Channel, State };

    PropertyLiveSession();
    ~PropertyLiveSession();

    // Explicit begin (the QML field protocol and the model's lazy path both
    // land here). A begin of a different field closes the previous gesture
    // keeping its command, matching the old accessor's preview semantics.
    bool beginChannel(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                      int aFrame, bool aAutoKey, core::TimeKeyType aType,
                      const QVector<int>& aComponents, const QVector<double>& aInitialValues,
                      const QString& aDescription);
    bool beginState(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                    int aFrame, const QVector<StateFieldUpdate>& aUpdates,
                    const QString& aDescription);

    // Rewrite the live command with the sample's values. Returns true when the
    // document changed and one event was emitted; a no-op sample emits nothing.
    bool previewChannelValues(const QVector<double>& aValues);
    bool previewStateFields(const QVector<StateFieldUpdate>& aUpdates);

    // Apply the final values and close the gesture (keeping its command). If no
    // preview ever started, this performs the one-shot edit.
    bool commitChannelValues(const QVector<double>& aValues);
    bool commitStateFields(const QVector<StateFieldUpdate>& aUpdates);

    // Escape during a scrub: restore the press snapshot, remove the command
    // from the undo stack and announce the restore. A no-op when no command
    // exists yet. Typed Escape never writes, so this is only reached by a drag.
    bool cancel();

    // An undo/redo or another edit took the live command off the stack: keep
    // the gesture's pinned metadata but reject further samples until begin.
    void abortStale();

    // Close the gesture keeping its last preview value on the stack (selection
    // change, frame change, normal end).
    void end();

    bool isChannel() const { return mKind == Kind::Channel; }
    bool isState() const { return mKind == Kind::State; }
    bool isActive() const { return mActive; }
    bool isStarted() const { return mStarted; }
    bool isRejected() const { return mRejected; }
    bool matchesChannel(core::TimeKeyType aType, const QVector<int>& aComponents,
                        const QVector<core::ObjectNode*>& aTargets) const;
    bool matchesState(const QVector<StateFieldId>& aFields,
                      const QVector<core::ObjectNode*>& aTargets) const;
    core::TimeKeyType channelType() const { return mType; }
    int frame() const { return mFrame; }
    bool autoKey() const { return mAutoKey; }
    QVector<core::ObjectNode*> targets() const { return mTargets; }
    QVector<int> components() const { return mComponents; }
    PropertyBatchCommand* command() const { return mCommand; }

private:
    bool startChannelPlan(const QVector<double>& aValues);
    bool startStatePlan(const QVector<StateFieldUpdate>& aUpdates);
    bool pushPlan(PropertyPlan& aPlan);
    bool applyChannelValues(const QVector<double>& aValues);
    bool applyStateValues(const QVector<StateFieldUpdate>& aUpdates);
    void reset();

    core::Project* mProject = nullptr;
    QVector<core::ObjectNode*> mTargets;
    int mFrame = 0;
    bool mAutoKey = false;
    QString mDescription;

    Kind mKind = Kind::None;
    bool mActive = false;
    bool mStarted = false;
    bool mRejected = false;

    core::TimeKeyType mType = core::TimeKeyType_TERM;
    QVector<int> mComponents;
    QVector<double> mChannelValues;

    QVector<StateFieldUpdate> mStateUpdates;

    PropertyPlan* mPendingPlan = nullptr; // owned only during start
    PropertyBatchCommand* mCommand = nullptr;
    const cmnd::Base* mTopCommand = nullptr;
    core::TimeLineEvent mEvent;
};

} // namespace prop
} // namespace ctrl

#endif // CTRL_PROP_PROPERTYLIVESESSION_H
