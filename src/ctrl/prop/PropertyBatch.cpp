#include "ctrl/prop/PropertyBatch.h"
#include "ctrl/prop/PropertyRead.h"
#include "util/Easing.h"

#include <QSet>
#include <QVector2D>

#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"
#include "ctrl/TimeLineUtil.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/ImageKey.h"
#include "core/ObjectNode.h"
#include "core/Project.h"
#include "core/StateKey.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"

namespace ctrl {
namespace prop {

namespace {

void applyFieldsToState(core::StateKey* aKey, const QVector<StateFieldDelta>& aFields, bool aNext) {
    if (!aKey)
        return;
    for (const StateFieldDelta& delta : aFields) {
        if (isBoolStateField(delta.field)) {
            setStateField(aKey, delta.field, aNext ? delta.nextNumber : delta.previousNumber,
                          aNext ? delta.nextBool : delta.previousBool);
        } else {
            setStateField(aKey, delta.field, aNext ? delta.nextNumber : delta.previousNumber, false);
        }
    }
}

core::TimeInfo timeInfoFor(core::Project& aProject, int aFrame) {
    core::TimeInfo time = aProject.currentTimeInfo();
    time.frame = core::Frame(aFrame);
    return time;
}

} // namespace

PropertyBatchCommand::PropertyBatchCommand(QVector<ChannelEdit> aChannels,
                                           QVector<StateEdit> aStates,
                                           QVector<PayloadEdit> aPayloads,
                                           std::unique_ptr<proportional::ValueReflow> aReflow)
    : channelEdits(std::move(aChannels)),
      stateEdits(std::move(aStates)),
      payloadEdits(std::move(aPayloads)),
      mReflow(std::move(aReflow)) {}

PropertyBatchCommand::~PropertyBatchCommand() = default;

QString PropertyBatchCommand::name() const { return mName; }

void PropertyBatchCommand::writeChannel(const ChannelEdit& aEdit, bool aNext) {
    const float value = aNext ? aEdit.next : aEdit.previous;
    if (aEdit.base) {
        aEdit.line->setChannelBaseValue(aEdit.type, aEdit.component, value);
    } else if (aEdit.key) {
        aEdit.key->setValue(value);
    }
}

void PropertyBatchCommand::writeState(const StateEdit& aEdit, bool aNext) {
    if (aEdit.writesKey) {
        if (!aEdit.key)
            return;
        applyFieldsToState(aEdit.key, aEdit.fields, aNext);
        return;
    }
    core::PropertyTrack* prop = aEdit.line->property(aEdit.type);
    if (!prop)
        return;
    if (!aEdit.createdBase) {
        if (aEdit.key) {
            applyFieldsToState(aEdit.key, aEdit.fields, aNext);
        }
        return;
    }
    if (!aNext) {
        prop->state().setBaseState(nullptr);
        const_cast<StateEdit&>(aEdit).key = nullptr;
        return;
    }
    std::unique_ptr<core::StateKey> next =
        aEdit.seed ? std::unique_ptr<core::StateKey>(aEdit.seed->cloneState()) : nullptr;
    if (!next)
        next = core::createStateKey(aEdit.type);
    if (!next)
        return;
    // The seed holds the pre-edit state; only the edited fields take next values.
    applyFieldsToState(next.get(), aEdit.fields, true);
    prop->state().setBaseState(std::move(next));
    const_cast<StateEdit&>(aEdit).key = prop->state().baseState();
}

void PropertyBatchCommand::writePayload(const PayloadEdit& aEdit, bool aNext) {
    if (aEdit.key)
        aEdit.key->data().setImageOffset(aNext ? aEdit.next : aEdit.previous);
}

void PropertyBatchCommand::exec() {
    for (const ChannelEdit& edit : channelEdits)
        writeChannel(edit, true);
    for (const StateEdit& edit : stateEdits)
        writeState(edit, true);
    for (const PayloadEdit& edit : payloadEdits)
        writePayload(edit, true);
    mDone = true;
    applyReflow();
}

void PropertyBatchCommand::redo() {
    for (const ChannelEdit& edit : channelEdits)
        writeChannel(edit, true);
    for (const StateEdit& edit : stateEdits)
        writeState(edit, true);
    for (const PayloadEdit& edit : payloadEdits)
        writePayload(edit, true);
    mDone = true;
    applyReflow();
}

void PropertyBatchCommand::undo() {
    if (mReflow)
        mReflow->restore();
    for (int i = payloadEdits.size() - 1; i >= 0; --i)
        writePayload(payloadEdits.at(i), false);
    for (int i = stateEdits.size() - 1; i >= 0; --i)
        writeState(stateEdits.at(i), false);
    for (int i = channelEdits.size() - 1; i >= 0; --i)
        writeChannel(channelEdits.at(i), false);
    mDone = false;
}

void PropertyBatchCommand::setChannelValue(int aIndex, float aValue) {
    if (aIndex < 0 || aIndex >= channelEdits.size())
        return;
    ChannelEdit& edit = channelEdits[aIndex];
    edit.next = aValue;
    if (mDone)
        writeChannel(edit, true);
}

void PropertyBatchCommand::setStateFieldValue(int aEditIndex, StateFieldId aField, double aValue) {
    if (aEditIndex < 0 || aEditIndex >= stateEdits.size())
        return;
    StateEdit& edit = stateEdits[aEditIndex];
    double number = aValue;
    bool boolValue = aValue != 0.0;
    if (!canonicalizeStateField(aField, aValue, &number, &boolValue))
        return;
    for (StateFieldDelta& delta : edit.fields) {
        if (delta.field != aField)
            continue;
        delta.nextNumber = number;
        delta.nextBool = boolValue;
        if (mDone && edit.key)
            applyFieldsToState(edit.key, QVector<StateFieldDelta>{delta}, true);
        return;
    }
}

void PropertyBatchCommand::setPayloadComponent(int aIndex, int aComponent, float aValue) {
    if (aIndex < 0 || aIndex >= payloadEdits.size())
        return;
    PayloadEdit& edit = payloadEdits[aIndex];
    if (aComponent == 0) {
        edit.next.setX(aValue);
    } else if (aComponent == 1) {
        edit.next.setY(aValue);
    }
    if (mDone)
        writePayload(edit, true);
}

void PropertyBatchCommand::applyReflow() {
    if (!mReflow)
        return;
    mReflow->apply();
    // ValueReflow rebases the edited keys too. An Inspector value edit must
    // preserve the edited key's authored proportional state; only the
    // non-edited followers reflow from their stored weights.
    for (const ChannelEdit& edit : channelEdits) {
        if (!edit.base && edit.key && edit.hadProportional)
            edit.key->setProportionalState(edit.proportionalBefore);
    }
}

//-------------------------------------------------------------------------------------------------
PropertyPlan::PropertyPlan() : event() {}

PropertyPlan::~PropertyPlan() { releaseKeys(); }

void PropertyPlan::releaseKeys() {
    if (!keysReleased) {
        for (const NewChannelKey& fresh : newChannelKeys)
            delete fresh.key;
        for (const NewStateKey& fresh : newStateKeys)
            delete fresh.key;
    }
    newChannelKeys.clear();
    newStateKeys.clear();
    keysReleased = true;
}

bool PropertyPlan::isEmpty() const {
    return channelEdits.isEmpty() && stateEdits.isEmpty() && payloadEdits.isEmpty()
        && newChannelKeys.isEmpty() && newStateKeys.isEmpty();
}

//-------------------------------------------------------------------------------------------------

std::unique_ptr<PropertyPlan> buildChannelPlan(
    core::Project& aProject, const QVector<core::ObjectNode*>& aTargets, int aFrame, bool aAutoKey,
    core::TimeKeyType aType, const QVector<int>& aComponents, const QVector<double>& aValues,
    const QString& aDescription) {
    auto plan = std::make_unique<PropertyPlan>();
    plan->description = aDescription;
    if (aComponents.isEmpty() || aComponents.size() != aValues.size())
        return plan;
    if (!core::hasChannelTracks(aType))
        return plan;
    for (double value : aValues) {
        if (!finiteValue(value))
            return plan;
    }
    for (int comp : aComponents) {
        if (comp < 0 || core::propertyChannelCount(aType) <= comp)
            return plan;
    }

    const core::TimeInfo time = timeInfoFor(aProject, aFrame);
    const bool imageType = aType == core::TimeKeyType_Image;
    const bool trackType = core::TimeLine::usesChannelTracks(aType);

    struct ReflowGroup {
        core::TimeLine* line = nullptr;
        core::TimeKeyType type = core::TimeKeyType_TERM;
        QVector<core::TimeKey*> editedExisting;
        bool needsCapture = false;
    };
    QVector<ReflowGroup> reflowGroups;
    const auto addReflowGroup = [&](core::TimeLine* aLine, core::TimeKeyType aCompType,
                                    core::ChannelKey* aKey, bool aCreated) {
        if (!core::TimeLine::usesChannelTracks(aCompType))
            return;
        for (ReflowGroup& group : reflowGroups) {
            if (group.line == aLine && group.type == aCompType) {
                group.needsCapture = true;
                if (aKey && !aCreated)
                    group.editedExisting.append(aKey);
                return;
            }
        }
        ReflowGroup group;
        group.line = aLine;
        group.type = aCompType;
        group.needsCapture = true;
        if (aKey && !aCreated)
            group.editedExisting.append(aKey);
        reflowGroups.append(group);
    };

    QSet<core::ObjectNode*> seen;
    bool anyKeyCreated = false;

    for (core::ObjectNode* node : aTargets) {
        if (!node || seen.contains(node) || !node->timeLine())
            continue;
        seen.insert(node);
        core::TimeLine& line = *node->timeLine();

        QVector<float> canonical;
        canonical.reserve(aComponents.size());
        bool tracksValid = true;
        for (int i = 0; i < aComponents.size(); ++i) {
            float value = 0.0f;
            if (!canonicalizeChannel(line, aType, aComponents.at(i), aValues.at(i), &value)) {
                tracksValid = false;
                break;
            }
            canonical.append(value);
        }
        if (!tracksValid)
            continue;

        const bool keyed = isChannelGroupAnimated(line, aType, aComponents.first(), aAutoKey);
        if (!keyed) {
            bool changed = false;
            for (int i = 0; i < aComponents.size(); ++i) {
                const int comp = aComponents.at(i);
                const core::ChannelTrack* track = line.channelTrack(aType, comp);
                if (!track)
                    continue;
                const float previous = track->baseValue();
                if (previous == canonical.at(i))
                    continue;
                ChannelEdit edit;
                edit.line = &line;
                edit.node = node;
                edit.type = aType;
                edit.component = comp;
                edit.key = nullptr;
                edit.base = true;
                edit.previous = previous;
                edit.next = canonical.at(i);
                plan->channelEdits.append(edit);
                changed = true;
            }
            core::ImageKey* imageKey = imageType
                ? static_cast<core::ImageKey*>(line.baseValue(core::TimeKeyType_Image))
                : nullptr;
            if (imageKey) {
                const QVector2D previous = imageKey->data().imageOffset();
                QVector2D next = previous;
                bool editX = false;
                bool editY = false;
                for (int i = 0; i < aComponents.size(); ++i) {
                    if (aComponents.at(i) == 0) {
                        next.setX(canonical.at(i));
                        editX = true;
                    } else if (aComponents.at(i) == 1) {
                        next.setY(canonical.at(i));
                        editY = true;
                    }
                }
                if (next != previous) {
                    PayloadEdit edit;
                    edit.key = imageKey;
                    edit.line = &line;
                    edit.previous = previous;
                    edit.next = next;
                    edit.component = aComponents.size() == 1 ? aComponents.first() : -1;
                    edit.editX = editX;
                    edit.editY = editY;
                    plan->payloadEdits.append(edit);
                    changed = true;
                }
            }
            if (changed)
                pushUniqueBaseTarget(plan->event, *node, aType);
            continue;
        }

        // Animated / auto-key path: edit existing keys in place or create missing
        // keys under the property's group/link rule, seeded from this target's own
        // played value.
        const bool linked = !imageType && trackType && line.frameEditIsLinked(aType, aFrame);
        QVector<int> createComponents;
        if (imageType) {
            createComponents = aComponents;
        } else if (linked) {
            for (int comp : aComponents) {
                for (int groupComp : creationGroup(aType, comp)) {
                    if (!createComponents.contains(groupComp))
                        createComponents.append(groupComp);
                }
            }
        } else {
            createComponents = aComponents;
        }

        // Decide whether this target changes at all before materialising any key.
        bool targetChanged = false;
        for (int i = 0; i < aComponents.size(); ++i) {
            const int comp = aComponents.at(i);
            const core::ChannelTrack* track = line.channelTrack(aType, comp);
            if (!track)
                continue;
            const core::ChannelKey* existing = track->keyAt(aFrame);
            const float previous = existing
                ? existing->value()
                : track->clamp(track->quantize(
                      readChannelValue(line, time, aType, comp)));
            if (previous != canonical.at(i))
                targetChanged = true;
        }
        core::ImageKey* keyImage = imageType
            ? static_cast<core::ImageKey*>(line.timeKey(core::TimeKeyType_Image, aFrame))
            : nullptr;
        QVector2D payloadPrev;
        QVector2D payloadNext;
        bool payloadChanged = false;
        if (keyImage) {
            payloadPrev = keyImage->data().imageOffset();
            payloadNext = payloadPrev;
            for (int i = 0; i < aComponents.size(); ++i) {
                if (aComponents.at(i) == 0)
                    payloadNext.setX(canonical.at(i));
                else if (aComponents.at(i) == 1)
                    payloadNext.setY(canonical.at(i));
            }
            payloadChanged = payloadNext != payloadPrev;
            if (payloadChanged)
                targetChanged = true;
        }
        if (!targetChanged)
            continue;

        QVector<core::ChannelKey*> createdForComp(core::propertyChannelCount(aType), nullptr);
        for (int comp : createComponents) {
            core::ChannelTrack* track = line.channelTrack(aType, comp);
            if (!track)
                continue;
            if (track->keyAt(aFrame))
                continue;
            const float seed =
                track->clamp(track->quantize(readChannelValue(line, time, aType, comp)));
            auto* key = new core::ChannelKey(aType, comp);
            key->setFrame(aFrame);
            key->setValue(seed);
            key->easing() = util::Easing::defaultParam();
            key->setLinked(imageType ? true : linked);
            NewChannelKey fresh;
            fresh.line = &line;
            fresh.type = aType;
            fresh.component = comp;
            fresh.frame = aFrame;
            fresh.key = key;
            plan->newChannelKeys.append(fresh);
            createdForComp[comp] = key;
            anyKeyCreated = true;
            pushUniqueKeyTarget(plan->event, *node, line, aType, aFrame, comp);
        }

        for (int i = 0; i < aComponents.size(); ++i) {
            const int comp = aComponents.at(i);
            core::ChannelTrack* track = line.channelTrack(aType, comp);
            if (!track)
                continue;
            core::ChannelKey* key = track->keyAt(aFrame);
            bool created = false;
            if (!key && comp < createdForComp.size()) {
                key = createdForComp.at(comp);
                created = key != nullptr;
            }
            if (!key)
                continue;
            const float previous = key->value();
            if (previous != canonical.at(i)) {
                ChannelEdit edit;
                edit.line = &line;
                edit.node = node;
                edit.type = aType;
                edit.component = comp;
                edit.key = key;
                edit.base = false;
                edit.keyCreated = created;
                edit.previous = previous;
                edit.next = canonical.at(i);
                if (!created && key->isProportional()
                    && key->proportionalState()) {
                    edit.hadProportional = true;
                    edit.proportionalBefore = *key->proportionalState();
                }
                plan->channelEdits.append(edit);
                addReflowGroup(&line, aType, key, created);
            }
            if (!created)
                addReflowGroup(&line, aType, key, false);
            pushUniqueKeyTarget(plan->event, *node, line, aType, aFrame, comp);
        }
        if (keyImage && payloadChanged) {
            PayloadEdit edit;
            edit.key = keyImage;
            edit.line = &line;
            edit.previous = payloadPrev;
            edit.next = payloadNext;
            edit.component = aComponents.size() == 1 ? aComponents.first() : -1;
            edit.editX = aComponents.contains(0);
            edit.editY = aComponents.contains(1);
            plan->payloadEdits.append(edit);
            pushUniqueKeyTarget(plan->event, *node, line, core::TimeKeyType_Image, aFrame, -1);
        }
    }

    if (plan->channelEdits.isEmpty() && plan->payloadEdits.isEmpty()
        && plan->newChannelKeys.isEmpty()) {
        return plan;
    }

    if (plan->payloadEdits.isEmpty() && plan->channelEdits.isEmpty()) {
        // Created keys alone would have no value command; this should not happen
        // because a target only creates keys when a value changes.
        return plan;
    }

    if (anyKeyCreated)
        plan->event.setType(core::TimeLineEvent::Type_PushKey);
    else
        plan->event.setType(core::TimeLineEvent::Type_ChangeKeyValue);

    if (!reflowGroups.isEmpty()) {
        auto reflow = std::make_unique<proportional::ValueReflow>();
        for (const ReflowGroup& group : reflowGroups) {
            if (group.line && group.needsCapture)
                reflow->capture(*group.line, group.type, group.editedExisting);
        }
        if (!reflow->empty())
            plan->reflow = std::move(reflow);
    }
    return plan;
}

std::unique_ptr<PropertyPlan> buildStatePlan(
    core::Project& aProject, const QVector<core::ObjectNode*>& aTargets, int aFrame,
    const QVector<StateFieldUpdate>& aUpdates, const QString& aDescription) {
    (void)aProject;
    auto plan = std::make_unique<PropertyPlan>();
    plan->description = aDescription;
    if (aUpdates.isEmpty())
        return plan;
    const core::TimeKeyType type = stateFieldProperty(aUpdates.first().field);
    for (const StateFieldUpdate& update : aUpdates) {
        if (!isStateField(update.field) || stateFieldProperty(update.field) != type)
            return plan;
    }

    QVector<StateFieldDelta> canonicalDeltas;
    canonicalDeltas.reserve(aUpdates.size());
    for (const StateFieldUpdate& update : aUpdates) {
        double number = 0.0;
        bool boolValue = false;
        if (!canonicalizeStateField(update.field, update.value, &number, &boolValue))
            return plan;
        StateFieldDelta delta;
        delta.field = update.field;
        delta.nextNumber = number;
        delta.nextBool = boolValue;
        canonicalDeltas.append(delta);
    }

    bool anyKeyCreated = false;
    QSet<core::ObjectNode*> seen;
    for (core::ObjectNode* node : aTargets) {
        if (!node || seen.contains(node) || !node->timeLine())
            continue;
        seen.insert(node);
        core::TimeLine& line = *node->timeLine();
        core::PropertyTrack* prop = line.property(type);
        if (!prop)
            continue;

        const bool writesKey = prop->state().keyCount() > 0;
        core::StateKey* existingKey = writesKey ? prop->state().keyAt(aFrame) : nullptr;
        core::StateKey* existingBase = writesKey ? nullptr : prop->state().baseState();
        const core::StateKey* current = writesKey ? existingKey : existingBase;

        std::unique_ptr<core::StateKey> snapshot;
        if (!current) {
            snapshot = sampleStateSnapshot(line, type, aFrame);
            current = snapshot.get();
        }

        QVector<StateFieldDelta> deltas;
        for (StateFieldDelta delta : canonicalDeltas) {
            const bool boolField = isBoolStateField(delta.field);
            const double previousNumber = stateFieldNumber(current, delta.field);
            const bool previousBool = stateFieldBool(current, delta.field);
            bool differs = false;
            if (boolField) {
                differs = previousBool != delta.nextBool;
                delta.previousBool = previousBool;
                delta.previousNumber = previousBool ? 1.0 : 0.0;
            } else {
                differs = float(previousNumber) != float(delta.nextNumber);
                delta.previousNumber = previousNumber;
                delta.previousBool = false;
            }
            if (differs)
                deltas.append(delta);
        }
        if (deltas.isEmpty())
            continue;

        StateEdit edit;
        edit.line = &line;
        edit.node = node;
        edit.type = type;
        edit.writesKey = writesKey;
        edit.fields = deltas;

        if (writesKey) {
            if (existingKey) {
                edit.key = existingKey;
                edit.keyCreated = false;
            } else {
                auto seed = sampleStateSnapshot(line, type, aFrame);
                if (!seed)
                    continue;
                core::StateKey* raw = seed.release();
                NewStateKey fresh;
                fresh.line = &line;
                fresh.type = type;
                fresh.frame = aFrame;
                fresh.key = raw;
                plan->newStateKeys.append(fresh);
                edit.key = raw;
                edit.keyCreated = true;
                anyKeyCreated = true;
                pushUniqueKeyTarget(plan->event, *node, line, type, aFrame,
                                    core::TimeKeyPos::kStateComponent);
            }
            if (!edit.keyCreated) {
                pushUniqueKeyTarget(plan->event, *node, line, type, aFrame,
                                    core::TimeKeyPos::kStateComponent);
            }
        } else {
            pushUniqueBaseTarget(plan->event, *node, type);
            if (existingBase) {
                edit.key = existingBase;
                edit.createdBase = false;
            } else {
                std::shared_ptr<core::StateKey> seed(snapshot
                    ? snapshot.release()
                    : sampleStateSnapshot(line, type, aFrame).release());
                if (!seed)
                    continue;
                edit.createdBase = true;
                edit.key = nullptr;
                edit.seed = seed;
            }
        }
        plan->stateEdits.append(edit);
    }

    if (plan->stateEdits.isEmpty())
        return plan;
    plan->event.setType(anyKeyCreated ? core::TimeLineEvent::Type_PushKey
                                      : core::TimeLineEvent::Type_ChangeKeyValue);
    (void)aFrame;
    return plan;
}

PropertyBatchCommand* mountPlan(core::Project& aProject, PropertyPlan& aPlan) {
    if (aPlan.isEmpty())
        return nullptr;
    cmnd::Stack& stack = aProject.commandStack();
    for (const NewChannelKey& fresh : aPlan.newChannelKeys) {
        stack.push(new cmnd::GrabNewObject<core::ChannelKey>(fresh.key));
        stack.push(fresh.line->createChannelPusher(
            fresh.type, fresh.component, fresh.frame, fresh.key
        ));
    }
    for (const NewStateKey& fresh : aPlan.newStateKeys) {
        stack.push(new cmnd::GrabNewObject<core::StateKey>(fresh.key));
        stack.push(fresh.line->createStatePusher(fresh.type, fresh.frame, fresh.key));
    }
    aPlan.keysReleased = true;
    if (aPlan.channelEdits.isEmpty() && aPlan.stateEdits.isEmpty()
        && aPlan.payloadEdits.isEmpty()) {
        return nullptr;
    }
    auto* command = new PropertyBatchCommand(
        aPlan.channelEdits, aPlan.stateEdits, aPlan.payloadEdits, std::move(aPlan.reflow)
    );
    stack.push(command);
    return command;
}

bool applyChannelBatch(core::Project& aProject,
                       const QVector<core::ObjectNode*>& aTargets, int aFrame, bool aAutoKey,
                       core::TimeKeyType aType, const QVector<int>& aComponents,
                       const QVector<double>& aValues, const QString& aDescription) {
    auto plan = buildChannelPlan(
        aProject, aTargets, aFrame, aAutoKey, aType, aComponents, aValues, aDescription
    );
    if (!plan || plan->isEmpty())
        return false;
    if (plan->channelEdits.isEmpty() && plan->stateEdits.isEmpty()
        && plan->payloadEdits.isEmpty()) {
        return false;
    }
    {
        cmnd::ScopedMacro macro(aProject.commandStack(), aDescription);
        auto* notifier = new ctrl::TimeLineUtil::Notifier(aProject);
        notifier->event().setType(plan->event.type());
        notifier->event().targets() = plan->event.targets();
        notifier->event().baseValueTargets() = plan->event.baseValueTargets();
        macro.grabListener(notifier);
        return mountPlan(aProject, *plan) != nullptr;
    }
}

bool applyStateBatch(core::Project& aProject,
                     const QVector<core::ObjectNode*>& aTargets, int aFrame,
                     const QVector<StateFieldUpdate>& aUpdates, const QString& aDescription) {
    auto plan = buildStatePlan(aProject, aTargets, aFrame, aUpdates, aDescription);
    if (!plan || plan->isEmpty())
        return false;
    {
        cmnd::ScopedMacro macro(aProject.commandStack(), aDescription);
        auto* notifier = new ctrl::TimeLineUtil::Notifier(aProject);
        notifier->event().setType(plan->event.type());
        notifier->event().targets() = plan->event.targets();
        notifier->event().baseValueTargets() = plan->event.baseValueTargets();
        macro.grabListener(notifier);
        return mountPlan(aProject, *plan) != nullptr;
    }
}

} // namespace prop
} // namespace ctrl
