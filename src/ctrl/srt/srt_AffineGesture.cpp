#include "ctrl/srt/srt_AffineGesture.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"
#include "core/ChannelSpec.h"
#include "core/KeyingPolicy.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyPos.h"
#include "ctrl/CmndName.h"
#include "ctrl/TimeLineUtil.h"
#include "util/Easing.h"

namespace ctrl {
namespace srt {

namespace {

constexpr float kValueChangeEpsilon = 1.0e-6f;

bool sameValue(float aLhs, float aRhs) {
    if (aLhs == aRhs) {
        return true;
    }
    const double scale = std::max(
        1.0, std::max(double(std::fabs(aLhs)), double(std::fabs(aRhs)))
    );
    return std::fabs(double(aLhs) - double(aRhs)) <= kValueChangeEpsilon * scale;
}

} // namespace

//-------------------------------------------------------------------------------------------------
int AffineChannelsCommand::addEdit(
    core::ChannelTrack* aTrack, core::ChannelKey* aKey, float aNext
) {
    Edit edit;
    edit.track = aTrack;
    edit.key = aKey;
    edit.next = aNext;
    mEdits.push_back(edit);
    return mEdits.size() - 1;
}

void AffineChannelsCommand::modifyValues(const QVector<float>& aNextValues) {
    for (int i = 0; i < mNext.size() && i < aNextValues.size(); ++i) {
        mNext[i] = aNextValues[i];
        if (i < mEdits.size()) {
            mEdits[i].next = aNextValues[i];
        }
    }
    if (mDone) {
        redo();
    }
}

void AffineChannelsCommand::exec() {
    mNext.resize(mEdits.size());
    for (int i = 0; i < mEdits.size(); ++i) {
        Edit& edit = mEdits[i];
        edit.previous = edit.key ? edit.key->value()
                                 : (edit.track ? edit.track->baseValue() : 0.0f);
        mNext[i] = edit.next;
    }
    redo();
}

void AffineChannelsCommand::undo() {
    QVector<float> previous;
    previous.reserve(mEdits.size());
    for (const Edit& edit : mEdits) {
        previous.push_back(edit.previous);
    }
    write(previous);
    mDone = false;
}

void AffineChannelsCommand::redo() {
    write(mNext);
    mDone = true;
}

void AffineChannelsCommand::write(const QVector<float>& aValues) {
    for (int i = 0; i < mEdits.size() && i < aValues.size(); ++i) {
        const Edit& edit = mEdits[i];
        if (!edit.track) {
            continue;
        }
        const float value = edit.track->clamp(edit.track->quantize(aValues[i]));
        if (edit.key) {
            edit.key->setValue(value);
        } else {
            edit.track->setBaseValue(value);
        }
    }
}

//-------------------------------------------------------------------------------------------------
AffineChannelGesture::AffineChannelGesture() {}

AffineChannelGesture::~AffineChannelGesture() { end(); }

bool AffineChannelGesture::begin(
    core::Project& aProject, core::ObjectNode& aNode, KeyOwner& aKeyOwner,
    const SRTParam& aParam, int aPinnedFrame
) {
    end();
    if (!aNode.timeLine() || !static_cast<bool>(aKeyOwner)) {
        return false;
    }
    mProject = &aProject;
    mNode = &aNode;
    mLine = aNode.timeLine();
    mKeyOwner = &aKeyOwner;
    mPinnedFrame = aPinnedFrame;
    mParam = aParam;
    mCommand = nullptr;
    mMacro = nullptr;
    mEvents.begin(&aProject);
    mEditNext.clear();
    mEventTemplate = core::TimeLineEvent();
    mAborted = false;
    mHasCommand = false;

    const auto setup = [](Slot& aSlot, core::TimeKeyType aType, int aComponent,
                          core::ChannelTrack* aTrack, float aPressValue) {
        aSlot = Slot();
        aSlot.type = aType;
        aSlot.component = aComponent;
        aSlot.track = aTrack;
        aSlot.pressValue = aPressValue;
    };
    setup(mSlots[Slot_Rotate], core::TimeKeyType_Rotate, 0,
          aKeyOwner.rotateTrack, aKeyOwner.rotate.rotate());
    setup(mSlots[Slot_ScaleX], core::TimeKeyType_Scale, 0,
          aKeyOwner.scaleTracks[0], aKeyOwner.scale.scale().x());
    setup(mSlots[Slot_ScaleY], core::TimeKeyType_Scale, 1,
          aKeyOwner.scaleTracks[1], aKeyOwner.scale.scale().y());
    setup(mSlots[Slot_Shear], core::TimeKeyType_Shear, 0,
          aKeyOwner.shearTrack, aKeyOwner.shear);
    setup(mSlots[Slot_MoveX], core::TimeKeyType_Move, 0,
          aKeyOwner.moveTracks[0], aKeyOwner.move.pos().x());
    setup(mSlots[Slot_MoveY], core::TimeKeyType_Move, 1,
          aKeyOwner.moveTracks[1], aKeyOwner.move.pos().y());

    for (int i = 0; i < Slot_Count; ++i) {
        Slot& slot = mSlots[i];
        if (!slot.track) {
            continue;
        }
        slot.key = mLine->channelKey(slot.type, slot.component, mPinnedFrame);
        slot.linked = mLine->frameEditIsLinked(slot.type, mPinnedFrame);
        switch (slot.type) {
        case core::TimeKeyType_Move:
            slot.forceKey = mParam.necessarilyMove;
            slot.createsKey = core::keying::createsKeyOnEdit(
                *mLine, core::TimeKeyType_Move, 0, 2, mParam.autoKey, mParam.necessarilyMove
            );
            break;
        case core::TimeKeyType_Rotate:
            slot.forceKey = mParam.necessarilyRotate;
            slot.createsKey = core::keying::createsKeyOnEdit(
                *mLine, core::TimeKeyType_Rotate, 0, 1, mParam.autoKey, mParam.necessarilyRotate
            );
            break;
        case core::TimeKeyType_Scale:
            slot.forceKey = mParam.necessarilyScale;
            slot.createsKey = core::keying::createsKeyOnEdit(
                *mLine, core::TimeKeyType_Scale, 0, 2, mParam.autoKey, mParam.necessarilyScale
            );
            break;
        case core::TimeKeyType_Shear:
            // Shear has no "Always key" toggle; auto-key and already-animated
            // channels still create a key at the playhead.
            slot.forceKey = false;
            slot.createsKey = core::keying::createsKeyOnEdit(
                *mLine, core::TimeKeyType_Shear, 0, 1, mParam.autoKey, false
            );
            break;
        default:
            break;
        }
    }
    mActive = true;
    return true;
}

bool AffineChannelGesture::slotActive(const Slot& aSlot, quint8 aActiveMask) const {
    switch (aSlot.type) {
    case core::TimeKeyType_Rotate:
        return (aActiveMask & kAffineChannelRotate) != 0;
    case core::TimeKeyType_Scale:
        return aSlot.component == 0
            ? (aActiveMask & kAffineChannelScaleX) != 0
            : (aActiveMask & kAffineChannelScaleY) != 0;
    case core::TimeKeyType_Shear:
        return (aActiveMask & kAffineChannelShear) != 0;
    default:
        return false;
    }
}

float AffineChannelGesture::valueFor(
    const Slot& aSlot, const AffineValues& aValues
) const {
    switch (aSlot.type) {
    case core::TimeKeyType_Rotate:
        return aValues.rotate;
    case core::TimeKeyType_Scale:
        return aSlot.component == 0 ? aValues.scale.x() : aValues.scale.y();
    case core::TimeKeyType_Shear:
        return aValues.shear;
    default:
        return aSlot.pressValue;
    }
}

bool AffineChannelGesture::valueAllowed(const Slot& aSlot, double aValue) const {
    if (!aSlot.track || !std::isfinite(aValue)) {
        return false;
    }
    if (aValue > std::numeric_limits<float>::max()
        || aValue < -std::numeric_limits<float>::max()) {
        return false;
    }
    const core::ChannelSpec& spec = aSlot.track->spec();
    if (spec.valid && (aValue < double(spec.minValue) || aValue > double(spec.maxValue))) {
        return false;
    }
    return std::isfinite(float(aValue));
}

bool AffineChannelGesture::differs(float aLhs, float aRhs) const {
    return !sameValue(aLhs, aRhs);
}

bool AffineChannelGesture::validate(
    const AffineValues& aValues, quint8 aActiveMask
) const {
    if (!std::isfinite(aValues.rotate)
        || !std::isfinite(aValues.scale.x()) || !std::isfinite(aValues.scale.y())
        || !std::isfinite(aValues.shear)) {
        return false;
    }
    for (int i = 0; i < Slot_Count; ++i) {
        const Slot& slot = mSlots[i];
        if (!slot.track) {
            return false;
        }
        if (!slotActive(slot, aActiveMask)) {
            continue;
        }
        if (!valueAllowed(slot, double(valueFor(slot, aValues)))) {
            return false;
        }
    }
    return true;
}

core::ChannelKey* AffineChannelGesture::createKey(
    cmnd::Stack& aStack, Slot& aSlot, float aSeed
) {
    if (!aSlot.track || !mLine) {
        return nullptr;
    }
    if (core::ChannelKey* existing = mLine->channelKey(
            aSlot.type, aSlot.component, mPinnedFrame)) {
        // Preserve an existing key: only a missing key is ever created.
        aSlot.key = existing;
        return existing;
    }
    auto* key = new core::ChannelKey(aSlot.type, aSlot.component);
    key->setFrame(mPinnedFrame);
    key->setValue(aSlot.track->clamp(aSlot.track->quantize(aSeed)));
    const core::ChannelKey* before = aSlot.track->keyBeforeOrAt(mPinnedFrame - 1);
    key->easing() = before ? before->easing() : util::Easing::defaultParam();
    key->setLinked(aSlot.linked);
    aStack.push(new cmnd::GrabNewObject<core::ChannelKey>(key));
    aStack.push(mLine->createChannelPusher(
        aSlot.type, aSlot.component, mPinnedFrame, key
    ));
    aSlot.key = key;
    aSlot.keyCreated = true;
    return key;
}

void AffineChannelGesture::buildEvent(
    core::TimeLineEvent& aEvent, bool aPushKey
) const {
    aEvent = core::TimeLineEvent();
    aEvent.setType(
        aPushKey ? core::TimeLineEvent::Type_PushKey
                 : core::TimeLineEvent::Type_ChangeKeyValue
    );
    if (!mNode || !mLine) {
        return;
    }
    bool baseWritten[4] = { false, false, false, false }; // Rotate, Scale, Shear, Move
    for (int i = 0; i < Slot_Count; ++i) {
        const Slot& slot = mSlots[i];
        if (slot.editIndex < 0 && !slot.keyCreated) {
            continue;
        }
        if (slot.key) {
            aEvent.pushTarget(
                *mNode,
                core::TimeKeyPos(*mLine, slot.type, mPinnedFrame, slot.component)
            );
        } else if (slot.editIndex >= 0) {
            switch (slot.type) {
            case core::TimeKeyType_Rotate: baseWritten[0] = true; break;
            case core::TimeKeyType_Scale: baseWritten[1] = true; break;
            case core::TimeKeyType_Shear: baseWritten[2] = true; break;
            case core::TimeKeyType_Move: baseWritten[3] = true; break;
            default: break;
            }
        }
    }
    if (baseWritten[0]) aEvent.pushBaseValueTarget(*mNode, core::TimeKeyType_Rotate);
    if (baseWritten[1]) aEvent.pushBaseValueTarget(*mNode, core::TimeKeyType_Scale);
    if (baseWritten[2]) aEvent.pushBaseValueTarget(*mNode, core::TimeKeyType_Shear);
    if (baseWritten[3]) aEvent.pushBaseValueTarget(*mNode, core::TimeKeyType_Move);
}

void AffineChannelGesture::updateKeyOwnerTargets() {
    if (!mKeyOwner || !mLine || !mKeyOwner->rotateTrack) {
        return;
    }
    if (mLine->channelKey(core::TimeKeyType_Rotate, 0, mPinnedFrame)) {
        mKeyOwner->rotateTarget = KeyTarget::ExistingKey;
    }
    const bool scaleX = mLine->channelKey(core::TimeKeyType_Scale, 0, mPinnedFrame) != nullptr;
    const bool scaleY = mLine->channelKey(core::TimeKeyType_Scale, 1, mPinnedFrame) != nullptr;
    if (scaleX && scaleY) {
        mKeyOwner->scaleTarget = KeyTarget::ExistingKey;
    } else if (scaleX || scaleY) {
        if (mKeyOwner->scaleTarget == KeyTarget::ExistingKey) {
            mKeyOwner->scaleTarget = KeyTarget::NewKey;
        }
    }
    if (mLine->channelKey(core::TimeKeyType_Shear, 0, mPinnedFrame)) {
        mKeyOwner->shearTarget = KeyTarget::ExistingKey;
    }
    const bool moveX = mLine->channelKey(core::TimeKeyType_Move, 0, mPinnedFrame) != nullptr;
    const bool moveY = mLine->channelKey(core::TimeKeyType_Move, 1, mPinnedFrame) != nullptr;
    if (moveX && moveY) {
        mKeyOwner->moveTarget = KeyTarget::ExistingKey;
    }
}

AffineChannelGesture::Result AffineChannelGesture::apply(
    const AffineValues& aValues, quint8 aActiveMask
) {
    if (!mActive || mAborted || !mProject || !mLine) {
        return mAborted ? Result::Aborted : Result::Unchanged;
    }
    if (mCommand && !mProject->commandStack().isModifiable(mCommand)) {
        // An undo/redo or another edit took the slot mid-gesture: abort rather
        // than opening a second macro/undo entry. Checked before sample
        // validation so even an out-of-range sample aborts cleanly.
        mAborted = true;
        return Result::Aborted;
    }
    if (!validate(aValues, aActiveMask)) {
        return Result::Rejected;
    }

    if (!mCommand) {
        bool anyChanged = false;
        for (int i = 0; i < Slot_Count; ++i) {
            const Slot& slot = mSlots[i];
            if (!slotActive(slot, aActiveMask)) {
                continue;
            }
            if (differs(valueFor(slot, aValues), slot.pressValue)) {
                anyChanged = true;
                break;
            }
        }
        if (!anyChanged) {
            return Result::Unchanged;
        }

        cmnd::Stack& stack = mProject->commandStack();
        bool committed = false;
        core::TimeLineEvent firstEvent;
        {
            cmnd::ScopedMacro macro(stack, CmndName::tr("update a transform key"));
            auto* notifier = new TimeLineUtil::Notifier(*mProject, false);
            auto* command = new AffineChannelsCommand();
            bool anyKeyCreated = false;
            mEditNext.clear();

            for (int i = 0; i < Slot_Count; ++i) {
                Slot& slot = mSlots[i];
                if (!slot.track) {
                    continue;
                }
                const bool active = slotActive(slot, aActiveMask);
                const bool forced = slot.forceKey;
                if (active) {
                    const float candidate = valueFor(slot, aValues);
                    core::ChannelKey* key = slot.key;
                    if (!key && slot.createsKey) {
                        key = createKey(stack, slot, slot.pressValue);
                        if (slot.keyCreated) {
                            anyKeyCreated = true;
                        }
                    }
                    const int editIndex = command->addEdit(slot.track, key, candidate);
                    slot.editIndex = editIndex;
                    slot.written = candidate;
                    mEditNext.push_back(candidate);
                } else if (forced) {
                    if (!slot.key && slot.createsKey) {
                        createKey(stack, slot, slot.pressValue);
                        if (slot.keyCreated) {
                            anyKeyCreated = true;
                        }
                    }
                }
            }
            if (command->editCount() <= 0) {
                delete command;
                delete notifier;
                return Result::Unchanged;
            }

            core::TimeLineEvent event;
            buildEvent(event, anyKeyCreated);
            mEventTemplate = event;
            mEventTemplate.setType(core::TimeLineEvent::Type_ChangeKeyValue);
            firstEvent = event;
            notifier->event() = event;
            macro.grabListener(notifier);

            // Pushed LAST: Stack::isModifiable must name this aggregate command
            // so later samples rewrite the same undo entry.
            stack.push(command);
            mCommand = command;
            mHasCommand = true;
            committed = true;
        }
        if (committed) {
            mMacro = stack.lastCommand();
            mEvents.push(firstEvent);
            updateKeyOwnerTargets();
            return Result::Changed;
        }
        return Result::Unchanged;
    }

    QVector<float> next = mEditNext;
    bool changed = false;
    for (int i = 0; i < Slot_Count; ++i) {
        Slot& slot = mSlots[i];
        if (slot.editIndex < 0) {
            continue;
        }
        const float candidate = valueFor(slot, aValues);
        if (!sameValue(candidate, slot.written)) {
            slot.written = candidate;
            if (slot.editIndex < next.size()) {
                next[slot.editIndex] = candidate;
            }
            changed = true;
        }
    }
    if (!changed) {
        return Result::Unchanged;
    }
    mEditNext = next;
    mCommand->modifyValues(mEditNext);

    core::TimeLineEvent event = mEventTemplate;
    event.setType(core::TimeLineEvent::Type_ChangeKeyValue);
    mEvents.push(event);
    return Result::Changed;
}

bool AffineChannelGesture::isNetZero() const {
    if (!mCommand) {
        return false;
    }
    for (int i = 0; i < Slot_Count; ++i) {
        const Slot& slot = mSlots[i];
        if (slot.editIndex < 0) {
            continue;
        }
        if (!sameValue(slot.written, slot.pressValue)) {
            return false;
        }
    }
    return true;
}

void AffineChannelGesture::end() {
    if (mActive && mProject) {
        bool discarded = false;
        if (isNetZero() && mMacro) {
            discarded = mProject->commandStack().discardLastEdit(mMacro);
        }
        if (discarded) {
            mEvents.discard();
        } else if (mCommand || !mEvents.isEmpty()) {
            mEvents.flush();
        }
    }
    mEvents.discard();
    mMacro = nullptr;
    mActive = false;
    mAborted = false;
    mCommand = nullptr;
    mHasCommand = false;
    mProject = nullptr;
    mNode = nullptr;
    mLine = nullptr;
    mKeyOwner = nullptr;
}

} // namespace srt
} // namespace ctrl
