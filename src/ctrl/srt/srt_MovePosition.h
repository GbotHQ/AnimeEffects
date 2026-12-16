#ifndef CTRL_SRT_MOVEPOSITION_H
#define CTRL_SRT_MOVEPOSITION_H

#include <functional>
#include <QVector>
#include <QVector2D>
#include "cmnd/Stack.h"
#include "cmnd/Stable.h"
#include "core/ObjectNode.h"
#include "core/Project.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
#include "ctrl/SRTParam.h"
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_GestureEvents.h"

namespace ctrl {
namespace srt {

// One position channel's plan captured at the press. Only the graphable Move
// position pair (components 0/1) is ever written by a translation; centroid
// (2/3) is never touched or keyed here.
struct MovePositionChannel {
    core::ChannelTrack* track = nullptr;
    core::ChannelKey* key = nullptr; // existing key at press, or created on commit
    bool createsKey = false;         // missing key this gesture will create
    float valueAtPress = 0.0f;       // existing value / seed / base value
};

// Per-root press snapshot. Every drag sample computes from this and the
// current pointer position, never from the values a previous sample wrote.
struct MovePositionTarget {
    core::ObjectNode* node = nullptr;
    core::TimeLine* line = nullptr;
    bool writable = true;
    bool skippedBound = false;
    bool skippedSingular = false;
    bool rangeSkipped = false;
    double inv[4] = {1.0, 0.0, 0.0, 1.0}; // inverse of parent linear 2x2
    QVector2D pressPos;
    MovePositionChannel channel[2];
    bool keyLinked = true;
    int editIndex[2] = {-1, -1};
};

// Static skip classification shared by the group symbol (before a press) and
// the gesture snapshot. A root is skipped in group mode when bound to bones or
// when its parent linear part is singular/non-finite (the node's OWN scale may
// be zero; only its parent's inverse maps world displacement). Single-target
// keeps the legacy bound behaviour and only rejects a singular parent.
bool movePositionRootIsSkipped(
    core::TimeLine& aLine, bool aGroupMode, bool* aBound = nullptr, bool* aSingular = nullptr
);

// One aggregate command for a whole translation gesture: X/Y position edits
// across every target, keys edited in place or base values written. Created
// keys are owned by the creation commands pushed BEFORE this one in the same
// macro; undo restores existing/base values only, the pushers remove created
// keys.
class MovePositionCommand: public cmnd::Stable {
public:
    struct Edit {
        core::ChannelTrack* track = nullptr;
        core::ChannelKey* key = nullptr; // null means base value
        float previous = 0.0f;
        float next = 0.0f;
    };

    int addEdit(core::ChannelTrack* aTrack, core::ChannelKey* aKey, float aNext);
    int editCount() const { return mEdits.size(); }
    void modifyValues(const QVector<float>& aNextValues);

    void exec() override;
    void undo() override;
    void redo() override;

private:
    void write(const QVector<float>& aValues);

    QVector<Edit> mEdits;
    QVector<float> mNext;
    bool mDone = false;
};

// The shared channel-aware translation gesture for both single-target
// translation and multi-root group translation. It captures target snapshots
// at press, computes absolute-from-press world deltas through each parent's
// inverse 2x2 linear part, writes only X/Y position channels, validates
// finite/range before writing, and commits one ScopedMacro + one aggregate
// command + one Notifier on the first real change. Later samples rewrite the
// same command and announce one event carrying all affected targets.
class MovePositionGesture {
public:
    // Single-target legacy extras (forced Rotate/Scale key creation) run inside
    // the same macro, before the aggregate command is pushed last.
    using ExtraCommit = std::function<void(
        cmnd::Stack&, core::TimeLine&, int, core::TimeLineEvent&, bool&
    )>;

    MovePositionGesture();
    ~MovePositionGesture();

    bool begin(
        core::Project& aProject, const SRTParam& aParam,
        const QVector<core::ObjectNode*>& aRoots, const QVector2D& aPressWorld,
        bool aGroupMode, UILogger* aLogger, ExtraCommit aExtra = ExtraCommit()
    );
    bool drag(const QVector2D& aWorldPos);
    void end();

    bool isActive() const { return mActive; }
    bool isEditing() const { return mActive && !mAborted; }
    bool isAborted() const { return mAborted; }
    bool isSkipped(core::ObjectNode* aNode) const;
    QVector2D positionFor(core::ObjectNode* aNode) const;
    int pinnedFrame() const { return mPinnedFrame; }
    bool hasCommand() const { return mCommand != nullptr; }

private:
    bool commitFirst(const QVector<QVector2D>& aNext);
    void buildMoveEvent(core::TimeLineEvent& aEvent, core::TimeLineEvent::Type aType) const;
    void warnRangeOnce();
    bool isNetZero() const;

    core::Project* mProject = nullptr;
    SRTParam mParam;
    bool mGroupMode = false;
    UILogger* mLogger = nullptr;
    ExtraCommit mExtra;
    QVector<MovePositionTarget> mTargets;
    QVector<QVector2D> mWritten;
    QVector<float> mEditNext;
    int mPinnedFrame = 0;
    QVector2D mPressWorld;
    MovePositionCommand* mCommand = nullptr;
    const cmnd::Base* mMacro = nullptr;
    GestureEventQueue mEvents;
    bool mActive = false;
    bool mAborted = false;
    bool mRangeWarned = false;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_MOVEPOSITION_H
