#ifndef CTRL_SRT_AFFINEGESTURE_H
#define CTRL_SRT_AFFINEGESTURE_H

#include <QVector>
#include <QtGlobal>

#include "cmnd/Stack.h"
#include "cmnd/Stable.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/Project.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
#include "ctrl/SRTParam.h"
#include "ctrl/srt/srt_AffineSolve.h"
#include "ctrl/srt/srt_KeyOwner.h"
#include "ctrl/srt/srt_GestureEvents.h"

namespace ctrl {
namespace srt {

// One aggregate command for a single-target Rotate/Scale gesture: every
// changed linear channel across Rotate, Scale and Shear (and, when forced, the
// created keys themselves through the pushers pushed before this command) is
// rewritten in place while this command owns the modifiable stack slot.
class AffineChannelsCommand : public cmnd::Stable {
public:
    struct Edit {
        core::ChannelTrack* track = nullptr;
        core::ChannelKey* key = nullptr; // null means the track base value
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

// Channel-aware aggregate writer for exact single-target world rotation/scale.
// It snapshots the press key plan (existing key pointers, NewKey/auto-key/forced
// policy, base targets) at the pinned press frame, creates only missing keys
// that the policy asks for, skips unchanged channels, and keeps one macro + one
// aggregate command + one event carrying every keyed/base target.
class AffineChannelGesture {
public:
    enum class Result {
        Unchanged, // valid sample, identical to the press values (no command yet)
        Changed,   // values/keys written or rewritten
        Rejected,  // singular/non-finite/out-of-range sample; nothing written
        Aborted    // the command lost the modifiable stack slot
    };

    AffineChannelGesture();
    ~AffineChannelGesture();

    bool begin(
        core::Project& aProject, core::ObjectNode& aNode, KeyOwner& aKeyOwner,
        const SRTParam& aParam, int aPinnedFrame
    );
    Result apply(const AffineValues& aValues, quint8 aActiveMask);
    void end();

    bool isActive() const { return mActive; }
    bool isEditing() const { return mActive && !mAborted; }
    bool isAborted() const { return mAborted; }
    bool hasCommand() const { return mCommand != nullptr; }
    int pinnedFrame() const { return mPinnedFrame; }

private:
    enum SlotIndex {
        Slot_Rotate = 0,
        Slot_ScaleX,
        Slot_ScaleY,
        Slot_Shear,
        Slot_MoveX,
        Slot_MoveY,
        Slot_Count
    };

    struct Slot {
        core::TimeKeyType type = core::TimeKeyType_TERM;
        int component = 0;
        core::ChannelTrack* track = nullptr;
        core::ChannelKey* key = nullptr; // existing at press, or created by us
        bool createsKey = false;         // NewKey policy for this property
        bool forceKey = false;           // forced key flag for this property
        bool linked = true;
        float pressValue = 0.0f;
        bool keyCreated = false;
        int editIndex = -1;
        float written = 0.0f;
    };

    bool slotActive(const Slot& aSlot, quint8 aActiveMask) const;
    float valueFor(const Slot& aSlot, const AffineValues& aValues) const;
    bool valueAllowed(const Slot& aSlot, double aValue) const;
    bool validate(const AffineValues& aValues, quint8 aActiveMask) const;
    bool differs(float aLhs, float aRhs) const;
    bool isNetZero() const;
    core::ChannelKey* createKey(cmnd::Stack& aStack, Slot& aSlot, float aSeed);
    void buildEvent(core::TimeLineEvent& aEvent, bool aPushKey) const;
    void updateKeyOwnerTargets();

    core::Project* mProject = nullptr;
    core::ObjectNode* mNode = nullptr;
    core::TimeLine* mLine = nullptr;
    KeyOwner* mKeyOwner = nullptr;
    int mPinnedFrame = 0;
    SRTParam mParam;
    Slot mSlots[Slot_Count];
    AffineChannelsCommand* mCommand = nullptr;
    const cmnd::Base* mMacro = nullptr;
    GestureEventQueue mEvents;
    QVector<float> mEditNext;
    core::TimeLineEvent mEventTemplate;
    bool mActive = false;
    bool mAborted = false;
    bool mHasCommand = false;
};

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_AFFINEGESTURE_H
