#ifndef CTRL_SRT_GROUPTRANSFORMGESTURE_H
#define CTRL_SRT_GROUPTRANSFORMGESTURE_H

#include <QVector>
#include <QVector2D>
#include <QtGlobal>

#include "cmnd/Stack.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/ObjectNode.h"
#include "core/Project.h"
#include "ctrl/SRTParam.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
#include "ctrl/UILogger.h"
#include "ctrl/srt/srt_AffineSolve.h"
#include "ctrl/srt/srt_AffineGesture.h"
#include "ctrl/srt/srt_GestureEvents.h"

namespace ctrl {
namespace srt {

enum class GroupGestureKind {
    Move,
    Rotate,
    ScaleUniform,
    ScaleAxisX,
    ScaleAxisY
};

enum GroupSlotIndex {
    GroupSlot_MoveX = 0,
    GroupSlot_MoveY,
    GroupSlot_Rotate,
    GroupSlot_ScaleX,
    GroupSlot_ScaleY,
    GroupSlot_Shear,
    GroupSlot_Count
};

struct GroupGestureSlot {
    core::TimeKeyType type = core::TimeKeyType_TERM;
    int component = 0;
    core::ChannelTrack* track = nullptr;
    core::ChannelKey* key = nullptr;
    bool createsKey = false;
    bool forceKey = false;
    bool linked = true;
    float pressValue = 0.0f;
    bool keyCreated = false;
    bool potential = false;
    bool touched = false;
    int editIndex = -1;
    float written = 0.0f;
};

struct GroupGestureTarget {
    core::ObjectNode* node = nullptr;
    core::TimeLine* line = nullptr;
    bool valid = false;
    bool skippedBound = false;
    bool skippedSingularParent = false;
    bool skippedLocalSingular = false;
    bool rangeSkipped = false;
    bool sampledSkipped = false;
    bool localInvertible = false;
    AffineBase base;
    AffineSolveContext context;
    GroupGestureSlot channels[GroupSlot_Count];
};

// Exact multi-root Transform gesture on top of the local affine foundation.
// Every root is captured at press (base pos/centroid/rotate/scale/shear, parent
// full affine, per-channel tracks/keys/easing/linked policy). Each sample
// builds the world gesture G about the group AABB centre q and applies
//   H_i = P_i^-1 * G * P_i,  pos_i' = H_i(pos_i),
//   A_i' = H_i_lin * A_i,    centroid_i unchanged,
// then decomposes with press-sign/nearest-angle branch continuity. All roots
// and properties share one ScopedMacro, one aggregate AffineChannelsCommand
// pushed last, and one TimeLineEvent per sample. Singular/non-finite/out-of-range
// roots are skipped with one warning rather than clamped.
class GroupTransformGesture {
public:
    enum class Result {
        Unchanged,
        Changed,
        Rejected,
        Aborted
    };

    GroupTransformGesture();
    ~GroupTransformGesture();

    bool begin(
        core::Project& aProject, const SRTParam& aParam,
        const QVector<core::ObjectNode*>& aRoots, GroupGestureKind aKind,
        const QVector2D& aPivotWorld, const QVector2D& aPressWorld,
        UILogger* aLogger
    );
    Result drag(const QVector2D& aWorldPos);
    void end();

    bool isActive() const { return mActive; }
    bool isEditing() const { return mActive && !mAborted; }
    bool isAborted() const { return mAborted; }
    bool hasCommand() const { return mCommand != nullptr; }
    bool isSkipped(core::ObjectNode* aNode) const;
    int pinnedFrame() const { return mPinnedFrame; }
    QVector2D pivotWorld() const { return mPivotWorld; }
    GroupGestureKind kind() const { return mKind; }

private:
    struct Sample {
        bool solvedOk = false;
        bool rangeSkipped = false;
        quint8 mask = 0;
        AffineValues values;
        QVector2D pos;
        float cand[GroupSlot_Count] = {};
    };

    void setupSlots(GroupGestureTarget& aTarget, int aFrame);
    void warnSkippedOnce();
    bool valueAllowed(const core::ChannelTrack& aTrack, double aValue) const;
    bool isNetZero() const;
    core::ChannelKey* createKey(
        cmnd::Stack& aStack, GroupGestureTarget& aTarget, int aSlot, float aSeed
    );
    Result commitFirst(const QVector<Sample>& aSamples);
    void buildEvent(core::TimeLineEvent& aEvent, bool aPushKey) const;

    core::Project* mProject = nullptr;
    UILogger* mLogger = nullptr;
    SRTParam mParam;
    GroupGestureKind mKind = GroupGestureKind::Move;
    int mPinnedFrame = 0;
    QVector<GroupGestureTarget> mTargets;
    QVector2D mPivotWorld;
    QVector2D mPressWorld;
    QVector2D mRotateLastVec;
    double mRotateAccum = 0.0;
    double mRotateRadius = 0.0;
    QVector2D mScaleDir;
    double mScaleBase = 0.0;
    int mAxis = 0;
    double mAxisBase = 0.0;
    AffineChannelsCommand* mCommand = nullptr;
    const cmnd::Base* mMacro = nullptr;
    GestureEventQueue mEvents;
    QVector<float> mEditNext;
    bool mActive = false;
    bool mAborted = false;
    bool mWarned = false;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_GROUPTRANSFORMGESTURE_H
