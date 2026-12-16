#ifndef CTRL_PROP_PROPERTYBATCH_H
#define CTRL_PROP_PROPERTYBATCH_H

#include <memory>
#include <QVector2D>
#include <QVector>

#include "cmnd/Stable.h"
#include "ctrl/prop/PropertyTypes.h"
#include "ctrl/prop/PropertyDefinition.h"
#include "ctrl/proportional/prop_Keys.h"
#include "core/TimeLineEvent.h"

namespace core {
class ChannelKey;
class ImageStateKey;
class Project;
class StateKey;
}

namespace ctrl {
namespace prop {

struct ChannelEdit {
    core::TimeLine* line = nullptr;
    core::ObjectNode* node = nullptr;
    core::TimeKeyType type = core::TimeKeyType_TERM;
    int component = -1;
    core::ChannelKey* key = nullptr;
    bool base = true;
    bool keyCreated = false;
    float previous = 0.0f;
    float next = 0.0f;
    bool hadProportional = false;
    core::TimeKey::Proportional proportionalBefore;
};

struct StateFieldDelta {
    StateFieldId field = StateFieldId::MoveSmooth;
    double previousNumber = 0.0;
    double nextNumber = 0.0;
    bool previousBool = false;
    bool nextBool = false;
};

struct StateEdit {
    core::TimeLine* line = nullptr;
    core::ObjectNode* node = nullptr;
    core::TimeKeyType type = core::TimeKeyType_TERM;
    bool writesKey = false;
    bool keyCreated = false;
    bool createdBase = false;
    core::StateKey* key = nullptr; // existing/new key, existing base, or active created base
    std::shared_ptr<core::StateKey> seed; // createdBase: pre-edit state template
    QVector<StateFieldDelta> fields;
};

struct PayloadEdit {
    core::TimeLine* line = nullptr;
    core::ImageStateKey* key = nullptr;
    QVector2D previous;
    QVector2D next;
    int component = -1; // edited component for live preview; -1 when both/one-shot
    bool editX = false;
    bool editY = false;
};

struct NewChannelKey {
    core::TimeLine* line = nullptr;
    core::TimeKeyType type = core::TimeKeyType_TERM;
    int component = -1;
    int frame = 0;
    core::ChannelKey* key = nullptr;
};

struct NewStateKey {
    core::TimeLine* line = nullptr;
    core::TimeKeyType type = core::TimeKeyType_TERM;
    int frame = 0;
    core::StateKey* key = nullptr;
};

struct StateFieldUpdate {
    StateFieldId field = StateFieldId::MoveSmooth;
    double value = 0.0;
};

class PropertyBatchCommand : public cmnd::Stable {
public:
    PropertyBatchCommand(QVector<ChannelEdit> aChannels, QVector<StateEdit> aStates,
                         QVector<PayloadEdit> aPayloads,
                         std::unique_ptr<proportional::ValueReflow> aReflow);
    ~PropertyBatchCommand() override;
    QString name() const override;

    QVector<ChannelEdit> channelEdits;
    QVector<StateEdit> stateEdits;
    QVector<PayloadEdit> payloadEdits;

    // Live preview: rewrite one edit's next value, applying immediately while the
    // command is the stack's executed one.
    void setChannelValue(int aIndex, float aValue);
    void setStateFieldValue(int aEditIndex, StateFieldId aField, double aValue);
    void setPayloadComponent(int aIndex, int aComponent, float aValue);
    void applyReflow();

    void exec() override;
    void redo() override;
    void undo() override;

private:
    void writeChannel(const ChannelEdit& aEdit, bool aNext);
    void writeState(const StateEdit& aEdit, bool aNext);
    void writePayload(const PayloadEdit& aEdit, bool aNext);

    std::unique_ptr<proportional::ValueReflow> mReflow;
    bool mDone = false;
    QString mName;
};

struct PropertyPlan {
    QVector<ChannelEdit> channelEdits;
    QVector<StateEdit> stateEdits;
    QVector<PayloadEdit> payloadEdits;
    QVector<NewChannelKey> newChannelKeys;
    QVector<NewStateKey> newStateKeys;
    std::unique_ptr<proportional::ValueReflow> reflow;
    core::TimeLineEvent event;
    QString description;

    PropertyPlan();
    ~PropertyPlan();
    PropertyPlan(const PropertyPlan&) = delete;
    PropertyPlan& operator=(const PropertyPlan&) = delete;

    bool isEmpty() const;
    void releaseKeys();
    bool keysReleased = false;
};

// Pure plan builders. They validate every target and allocate any new keys but
// touch no document state; keys are owned by the plan until mountPlan() hands
// them to the stack's pusher commands.
std::unique_ptr<PropertyPlan> buildChannelPlan(
    core::Project& aProject, const QVector<core::ObjectNode*>& aTargets, int aFrame, bool aAutoKey,
    core::TimeKeyType aType, const QVector<int>& aComponents, const QVector<double>& aValues,
    const QString& aDescription);

std::unique_ptr<PropertyPlan> buildStatePlan(
    core::Project& aProject, const QVector<core::ObjectNode*>& aTargets, int aFrame,
    const QVector<StateFieldUpdate>& aUpdates, const QString& aDescription);

// Push the plan's creation commands and its aggregate value command (LAST)
// inside a caller-owned macro. Returns the aggregate command, or null when the
// plan carried no value edits. Transfers key ownership to GrabNewObject/pusher.
PropertyBatchCommand* mountPlan(core::Project& aProject, PropertyPlan& aPlan);

// One-shot convenience wrappers: build, validate and push one macro + one
// aggregate command + one event. Return false (pushing nothing) on a no-op.
bool applyChannelBatch(core::Project& aProject,
                       const QVector<core::ObjectNode*>& aTargets, int aFrame, bool aAutoKey,
                       core::TimeKeyType aType, const QVector<int>& aComponents,
                       const QVector<double>& aValues, const QString& aDescription);
bool applyStateBatch(core::Project& aProject,
                     const QVector<core::ObjectNode*>& aTargets, int aFrame,
                     const QVector<StateFieldUpdate>& aUpdates, const QString& aDescription);

} // namespace prop
} // namespace ctrl

#endif // CTRL_PROP_PROPERTYBATCH_H
