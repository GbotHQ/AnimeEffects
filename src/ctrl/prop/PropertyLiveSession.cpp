#include "ctrl/prop/PropertyLiveSession.h"

#include "cmnd/ScopedMacro.h"
#include "cmnd/Stack.h"
#include "ctrl/TimeLineUtil.h"
#include "core/Project.h"
#include "core/TimeLine.h"

namespace ctrl {
namespace prop {

PropertyLiveSession::PropertyLiveSession() = default;
PropertyLiveSession::~PropertyLiveSession() { end(); }

void PropertyLiveSession::reset() {
    mProject = nullptr;
    mTargets.clear();
    mFrame = 0;
    mAutoKey = false;
    mDescription.clear();
    mKind = Kind::None;
    mActive = false;
    mStarted = false;
    mRejected = false;
    mType = core::TimeKeyType_TERM;
    mComponents.clear();
    mChannelValues.clear();
    mStateUpdates.clear();
    mPendingPlan = nullptr;
    mCommand = nullptr;
    mTopCommand = nullptr;
    mEvent = core::TimeLineEvent();
}

void PropertyLiveSession::end() {
    if (!mActive && mKind == Kind::None)
        return;
    // The command stays on the stack holding its last preview value; only the
    // gesture handle is dropped.
    reset();
}

bool PropertyLiveSession::beginChannel(core::Project& aProject,
                                       const QVector<core::ObjectNode*>& aTargets, int aFrame,
                                       bool aAutoKey, core::TimeKeyType aType,
                                       const QVector<int>& aComponents,
                                       const QVector<double>& aInitialValues,
                                       const QString& aDescription) {
    if (!matchesChannel(aType, aComponents, aTargets) || !mActive) {
        // A different field: close the previous gesture keeping its command.
        if (mActive)
            end();
    } else if (mActive && mKind == Kind::Channel) {
        // Same field: a new explicit gesture starts fresh from the new press.
        if (mStarted) {
            // Keep the committed previous command and open a new session.
            end();
        }
    }
    reset();
    mProject = &aProject;
    mTargets = aTargets;
    mFrame = aFrame;
    mAutoKey = aAutoKey;
    mDescription = aDescription;
    mKind = Kind::Channel;
    mActive = true;
    mRejected = false;
    mType = aType;
    mComponents = aComponents;
    mChannelValues = aInitialValues;
    if (mChannelValues.size() != mComponents.size())
        mChannelValues.resize(mComponents.size());
    return true;
}

bool PropertyLiveSession::beginState(core::Project& aProject,
                                     const QVector<core::ObjectNode*>& aTargets, int aFrame,
                                     const QVector<StateFieldUpdate>& aUpdates,
                                     const QString& aDescription) {
    if (mActive)
        end();
    reset();
    if (aUpdates.isEmpty())
        return false;
    mProject = &aProject;
    mTargets = aTargets;
    mFrame = aFrame;
    mDescription = aDescription;
    mKind = Kind::State;
    mActive = true;
    mRejected = false;
    mStateUpdates = aUpdates;
    mType = stateFieldProperty(aUpdates.first().field);
    return true;
}

bool PropertyLiveSession::matchesChannel(core::TimeKeyType aType,
                                         const QVector<int>& aComponents,
                                         const QVector<core::ObjectNode*>& aTargets) const {
    return mActive && mKind == Kind::Channel && mType == aType && mComponents == aComponents
        && mTargets == aTargets;
}

bool PropertyLiveSession::matchesState(const QVector<StateFieldId>& aFields,
                                       const QVector<core::ObjectNode*>& aTargets) const {
    if (!mActive || mKind != Kind::State || mTargets != aTargets)
        return false;
    QVector<StateFieldId> mine;
    for (const StateFieldUpdate& update : mStateUpdates)
        mine.append(update.field);
    return mine == aFields;
}

bool PropertyLiveSession::pushPlan(PropertyPlan& aPlan) {
    if (!mProject)
        return false;
    if (aPlan.channelEdits.isEmpty() && aPlan.stateEdits.isEmpty()
        && aPlan.payloadEdits.isEmpty()) {
        return false;
    }
    mEvent = aPlan.event;
    cmnd::Stack& stack = mProject->commandStack();
    {
        cmnd::ScopedMacro macro(stack, mDescription);
        auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
        notifier->event().setType(aPlan.event.type());
        notifier->event().targets() = aPlan.event.targets();
        notifier->event().baseValueTargets() = aPlan.event.baseValueTargets();
        macro.grabListener(notifier);
        mCommand = mountPlan(*mProject, aPlan);
    }
    if (!mCommand)
        return false;
    mTopCommand = stack.lastCommand();
    mStarted = true;
    return true;
}

bool PropertyLiveSession::startChannelPlan(const QVector<double>& aValues) {
    if (!mProject || !mActive || mKind != Kind::Channel)
        return false;
    auto built = buildChannelPlan(
        *mProject, mTargets, mFrame, mAutoKey, mType, mComponents, aValues, mDescription
    );
    if (!built || built->isEmpty())
        return false;
    return pushPlan(*built);
}

bool PropertyLiveSession::startStatePlan(const QVector<StateFieldUpdate>& aUpdates) {
    if (!mProject || !mActive || mKind != Kind::State)
        return false;
    auto built = buildStatePlan(*mProject, mTargets, mFrame, aUpdates, mDescription);
    if (!built || built->isEmpty())
        return false;
    return pushPlan(*built);
}

bool PropertyLiveSession::applyChannelValues(const QVector<double>& aValues) {
    if (!mCommand || aValues.size() != mComponents.size())
        return false;
    bool changed = false;
    for (int i = 0; i < mCommand->channelEdits.size(); ++i) {
        const ChannelEdit& edit = mCommand->channelEdits.at(i);
        const int at = mComponents.indexOf(edit.component);
        if (at < 0)
            continue;
        float value = 0.0f;
        if (!canonicalizeChannel(*edit.line, edit.type, edit.component, aValues.at(at), &value))
            continue;
        if (value == edit.next)
            continue;
        mCommand->setChannelValue(i, value);
        changed = true;
    }
    for (int i = 0; i < mCommand->payloadEdits.size(); ++i) {
        const PayloadEdit& edit = mCommand->payloadEdits.at(i);
        QVector2D next = edit.next;
        for (int c = 0; c < mComponents.size(); ++c) {
            const int comp = mComponents.at(c);
            float value = 0.0f;
            if (!canonicalizeChannel(*edit.line, mType, comp,
                                     aValues.at(c), &value)) {
                continue;
            }
            if (comp == 0)
                next.setX(value);
            else if (comp == 1)
                next.setY(value);
        }
        if (next == edit.next)
            continue;
        if (edit.editX && next.x() != edit.next.x())
            mCommand->setPayloadComponent(i, 0, next.x());
        if (edit.editY && next.y() != edit.next.y())
            mCommand->setPayloadComponent(i, 1, next.y());
        changed = true;
    }
    if (changed) {
        mCommand->applyReflow();
        mProject->onTimeLineModified(mEvent, false);
    }
    return changed;
}

bool PropertyLiveSession::applyStateValues(const QVector<StateFieldUpdate>& aUpdates) {
    if (!mCommand)
        return false;
    bool changed = false;
    for (int i = 0; i < mCommand->stateEdits.size(); ++i) {
        const StateEdit& edit = mCommand->stateEdits.at(i);
        for (const StateFieldDelta& delta : edit.fields) {
            for (const StateFieldUpdate& update : aUpdates) {
                if (update.field != delta.field)
                    continue;
                double number = 0.0;
                bool boolValue = false;
                if (!canonicalizeStateField(update.field, update.value, &number, &boolValue))
                    continue;
                const bool differs = isBoolStateField(update.field)
                    ? (boolValue != delta.nextBool)
                    : (float(number) != float(delta.nextNumber));
                if (!differs)
                    continue;
                mCommand->setStateFieldValue(i, update.field, update.value);
                changed = true;
            }
        }
    }
    if (changed)
        mProject->onTimeLineModified(mEvent, false);
    return changed;
}

bool PropertyLiveSession::previewChannelValues(const QVector<double>& aValues) {
    if (!mProject || !mActive || mKind != Kind::Channel || mRejected)
        return false;
    if (aValues.size() != mComponents.size())
        return false;
    if (!mStarted) {
        mChannelValues = aValues;
        if (!startChannelPlan(aValues))
            return false;
        // The macro's notifier already emitted this step's one event.
        return true;
    }
    if (!mCommand || !mProject->commandStack().isModifiable(mCommand)) {
        // Undo/redo or another edit took the command off the top: abort and
        // reject stale events until a new explicit begin.
        mRejected = true;
        mStarted = false;
        mCommand = nullptr;
        mTopCommand = nullptr;
        return false;
    }
    mChannelValues = aValues;
    return applyChannelValues(aValues);
}

bool PropertyLiveSession::previewStateFields(const QVector<StateFieldUpdate>& aUpdates) {
    if (!mProject || !mActive || mKind != Kind::State || mRejected)
        return false;
    for (const StateFieldUpdate& update : aUpdates) {
        for (StateFieldUpdate& current : mStateUpdates) {
            if (current.field == update.field) {
                current.value = update.value;
                break;
            }
        }
    }
    if (!mStarted) {
        if (!startStatePlan(mStateUpdates))
            return false;
        return true;
    }
    if (!mCommand || !mProject->commandStack().isModifiable(mCommand)) {
        mRejected = true;
        mStarted = false;
        mCommand = nullptr;
        mTopCommand = nullptr;
        return false;
    }
    return applyStateValues(mStateUpdates);
}

bool PropertyLiveSession::commitChannelValues(const QVector<double>& aValues) {
    if (!mProject || mKind != Kind::Channel || mRejected)
        return false;
    const bool changed = previewChannelValues(aValues);
    const bool had = mStarted || changed;
    if (mStarted || changed)
        end();
    else
        reset();
    return had && changed;
}

bool PropertyLiveSession::commitStateFields(const QVector<StateFieldUpdate>& aUpdates) {
    if (!mProject || mKind != Kind::State || mRejected)
        return false;
    const bool changed = previewStateFields(aUpdates);
    const bool had = mStarted || changed;
    if (mStarted || changed)
        end();
    else
        reset();
    return had && changed;
}

void PropertyLiveSession::abortStale() {
    if (!mActive || !mStarted)
        return;
    mRejected = true;
    mStarted = false;
    mCommand = nullptr;
    mTopCommand = nullptr;
}

bool PropertyLiveSession::cancel() {
    if (!mProject) {
        reset();
        return false;
    }
    bool discarded = false;
    if (mStarted && mCommand && mTopCommand && mProject->commandStack().isModifiable(mCommand)) {
        discarded = mProject->commandStack().discardLastEdit(mTopCommand);
    }
    if (discarded) {
        // The stack's silent discard undoes the document; this is the one
        // undo-style notification UI/canvas need to repaint the restored state.
        mProject->onTimeLineModified(mEvent, true);
    }
    reset();
    return discarded;
}

} // namespace prop
} // namespace ctrl
