#include "ctrl/prop/StructuralActions.h"

#include <QSet>
#include <memory>

#include "cmnd/BasicCommands.h"
#include "cmnd/Listener.h"
#include "cmnd/ScopedMacro.h"
#include "cmnd/Stack.h"
#include "ctrl/AssignPixels.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/prop/PropertyRead.h"
#include "core/BoneKey.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/Constant.h"
#include "core/FFDKey.h"
#include "core/FFDKeyUpdater.h"
#include "core/FilterMask.h"
#include "core/ImageKey.h"
#include "core/ImageKeyUpdater.h"
#include "core/MaskKey.h"
#include "core/ObjectNode.h"
#include "core/PoseKey.h"
#include "core/Project.h"
#include "img/ResourceNode.h"
#include "core/ResourceUpdatingWorkspace.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyPos.h"
#include "core/TimeLine.h"

namespace ctrl {
namespace prop {

namespace {

core::TimeInfo timeInfoAt(core::Project& aProject, int aFrame) {
    core::TimeInfo time = aProject.currentTimeInfo();
    time.frame = core::Frame(aFrame);
    return time;
}

QVector<core::ObjectNode*> uniqueTargets(const QVector<core::ObjectNode*>& aTargets) {
    QVector<core::ObjectNode*> out;
    QSet<core::ObjectNode*> seen;
    for (core::ObjectNode* node : aTargets) {
        if (!node || seen.contains(node) || !node->timeLine())
            continue;
        seen.insert(node);
        out.append(node);
    }
    return out;
}

void pushNewChannelKey(core::Project& aProject, core::TimeLine& aLine, core::TimeKeyType aType,
                       int aComponent, int aFrame, float aValue, bool aLinked) {
    auto* key = new core::ChannelKey(aType, aComponent);
    key->setFrame(aFrame);
    const core::ChannelTrack* track = aLine.channelTrack(aType, aComponent);
    key->setValue(track ? track->clamp(track->quantize(aValue)) : aValue);
    key->easing() = util::Easing::defaultParam();
    key->setLinked(aLinked);
    aProject.commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
    aProject.commandStack().push(aLine.createChannelPusher(aType, aComponent, aFrame, key));
}

bool channelPropertyAtFrame(const core::TimeLine& aLine, core::TimeKeyType aType, int aFrame,
                            QVector<int>* aComponents = nullptr) {
    bool any = false;
    const int count = core::propertyChannelCount(aType);
    for (int c = 0; c < count; ++c) {
        if (aLine.hasChannelKey(aType, c, aFrame)) {
            any = true;
            if (aComponents)
                aComponents->append(c);
        }
    }
    return any;
}

void appendFilterStackChange(core::Project& aProject, core::TimeLine& aLine,
                             const QVector<core::FilterEntry>& aNext) {
    aProject.commandStack().push(
        new cmnd::ModifiableAssign<QVector<core::FilterEntry>>(&aLine.filterEntriesRef(), aNext)
    );
}

QVector<core::FilterEntry> filterStackWithout(const QVector<core::FilterEntry>& aStack,
                                              core::TimeKeyType aType) {
    QVector<core::FilterEntry> next;
    for (const core::FilterEntry& entry : aStack) {
        if (entry.type != aType)
            next.append(entry);
    }
    return next;
}

bool maskRectValid(core::Project& aProject, core::ObjectNode& aNode) {
    if (!aNode.timeLine())
        return false;
    QRectF rect;
    if (aNode.type() == core::ObjectType_Layer) {
        const QSize size = aNode.timeLine()->current().areaTextureSize();
        if (!size.isEmpty())
            rect = QRectF(QPointF(0.0, 0.0), QSizeF(size));
    }
    if (rect.isEmpty()) {
        const QSize canvas = aProject.attribute().imageSize();
        if (canvas.isEmpty())
            return false;
        rect = QRectF(QPointF(0.0, 0.0), QSizeF(canvas));
    }
    return rect.isValid() && !rect.isEmpty();
}

bool anyMaskPresent(const core::TimeLine& aLine) {
    return aLine.baseValue(core::TimeKeyType_Mask) != nullptr
        || !aLine.map(core::TimeKeyType_Mask).isEmpty();
}

bool appendImageOffsetKeys(core::Project& aProject, core::TimeLine& aLine, int aFrame,
                           const QVector2D& aOffset, core::TimeLineEvent& aEvent,
                           core::ObjectNode& aNode) {
    bool changed = false;
    const core::PropertyTrack* prop = aLine.property(core::TimeKeyType_Image);
    if (!prop)
        return false;
    for (int c = 0; c < 2; ++c) {
        if (aLine.hasChannelKey(core::TimeKeyType_Image, c, aFrame))
            continue;
        const core::ChannelTrack* track = prop->channel(c);
        const float value = c == 0 ? aOffset.x() : aOffset.y();
        pushNewChannelKey(
            aProject, aLine, core::TimeKeyType_Image, c, aFrame, value,
            true
        );
        if (track)
            (void)track;
        pushUniqueKeyTarget(aEvent, aNode, aLine, core::TimeKeyType_Image, aFrame, c);
        changed = true;
    }
    return changed;
}

// Finds the Image state key an asset/cell-size edit targets: the base key when
// the property has no explicit Image keys, or the key at the frame when
// animated. In the animated case a missing key at the frame is materialised
// from that target's sampled payload inside the caller's macro.
core::ImageKey* destinationImageKey(core::Project& aProject, core::ObjectNode& aNode,
                                    int aFrame, bool* aCreated, core::TimeLineEvent& aEvent) {
    core::TimeLine& line = *aNode.timeLine();
    if (aCreated)
        *aCreated = false;
    if (line.map(core::TimeKeyType_Image).isEmpty()) {
        return static_cast<core::ImageKey*>(line.baseValue(core::TimeKeyType_Image));
    }
    if (auto* existing = static_cast<core::ImageKey*>(line.timeKey(core::TimeKeyType_Image, aFrame)))
        return existing;
    auto seed = sampleStateSnapshot(line, core::TimeKeyType_Image, aFrame);
    auto* key = dynamic_cast<core::ImageKey*>(seed.get());
    if (!key)
        return nullptr;
    seed.release();
    TimeLineUtil::appendNewKey(aProject, aNode, aFrame, key);
    pushUniqueKeyTarget(aEvent, aNode, line, core::TimeKeyType_Image, aFrame, -1);
    appendImageOffsetKeys(aProject, line, aFrame, key->data().imageOffset(), aEvent, aNode);
    if (aCreated)
        *aCreated = true;
    return key;
}

// A filter lane's painted field travels through the undo stack by ownership,
// matching TimeLineUtil::removeFilter: redo detaches it into the command, undo
// attaches it back, and a command discarded while applied deletes it.
class DetachFilterMaskCommand: public cmnd::Stable {
public:
    DetachFilterMaskCommand(core::TimeLine& aLine, core::TimeKeyType aType,
                            core::FilterMaskChannel aChannel)
        : mLine(aLine), mType(aType), mChannel(aChannel) {}

    void redo() override {
        if (!mMask)
            mMask = mLine.takeFilterMask(mType, mChannel);
    }
    void undo() override {
        if (mMask)
            mLine.attachFilterMask(mType, mChannel, std::move(mMask));
    }

private:
    core::TimeLine& mLine;
    core::TimeKeyType mType;
    core::FilterMaskChannel mChannel;
    std::unique_ptr<core::FilterMask> mMask;
};

class AttributeBatchNotifier: public cmnd::Listener {
public:
    AttributeBatchNotifier(core::Project& aProject, QVector<core::ObjectNode*> aNodes)
        : mProject(aProject), mNodes(std::move(aNodes)) {}
    void onExecuted() override { mProject.notifyNodeAttributesModified(mNodes, false); }
    void onUndone() override { mProject.notifyNodeAttributesModified(mNodes, true); }
    void onRedone() override { mProject.notifyNodeAttributesModified(mNodes, false); }

private:
    core::Project& mProject;
    QVector<core::ObjectNode*> mNodes;
};

class AttributeBatchCommand: public cmnd::Stable {
public:
    struct Entry {
        core::Renderer* renderer = nullptr;
        img::BlendMode prevBlend = img::BlendMode_Normal;
        img::BlendMode nextBlend = img::BlendMode_Normal;
        bool prevClip = false;
        bool nextClip = false;
        bool blend = false;
        bool clip = false;
    };
    QVector<Entry> entries;

    void redo() override {
        for (const Entry& entry : entries) {
            if (!entry.renderer)
                continue;
            if (entry.blend)
                entry.renderer->setBlendMode(entry.nextBlend);
            if (entry.clip)
                entry.renderer->setClipped(entry.nextClip);
        }
    }
    void undo() override {
        for (const Entry& entry : entries) {
            if (!entry.renderer)
                continue;
            if (entry.blend)
                entry.renderer->setBlendMode(entry.prevBlend);
            if (entry.clip)
                entry.renderer->setClipped(entry.prevClip);
        }
    }
    void exec() override { redo(); }
};

} // namespace

bool togglePropertyValueKey(core::Project& aProject,
                            const QVector<core::ObjectNode*>& aTargets, int aFrame,
                            core::TimeKeyType aType) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    if (targets.isEmpty())
        return false;
    if (aType == core::TimeKeyType_Pose || aType == core::TimeKeyType_FFD) {
        return toggleStructuralKey(aProject, targets, aFrame, aType);
    }
    if (aType == core::TimeKeyType_Image)
        return removeImageStructuralKeys(aProject, targets, aFrame);
    if (!core::TimeLine::usesChannelTracks(aType))
        return false;

    bool allKeyed = true;
    for (core::ObjectNode* node : targets) {
        if (!channelPropertyAtFrame(*node->timeLine(), aType, aFrame))
            allKeyed = false;
    }

    if (allKeyed) {
        cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove key"));
        auto* notifier = new TimeLineUtil::Notifier(aProject);
        notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
        macro.grabListener(notifier);
        for (core::ObjectNode* node : targets) {
            core::TimeLine& line = *node->timeLine();
            QVector<int> components;
            channelPropertyAtFrame(line, aType, aFrame, &components);
            for (int comp : components) {
                aProject.commandStack().push(
                    line.createChannelRemover(aType, comp, aFrame, true)
                );
                pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, comp);
            }
        }
        return true;
    }

    bool anyCreatable = false;
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        for (int comp : valueGroup(aType)) {
            if (!line.hasChannelKey(aType, comp, aFrame)) {
                anyCreatable = true;
                break;
            }
        }
        if (anyCreatable)
            break;
    }
    if (!anyCreatable)
        return false;

    const core::TimeInfo time = timeInfoAt(aProject, aFrame);
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add key"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_PushKey);
    macro.grabListener(notifier);
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        for (int comp : valueGroup(aType)) {
            if (line.hasChannelKey(aType, comp, aFrame))
                continue;
            const float played = readChannelValue(line, time, aType, comp);
            pushNewChannelKey(aProject, line, aType, comp, aFrame, played, true);
            pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, comp);
        }
    }
    return true;
}

bool addPropertyValueKeys(core::Project& aProject,
                          const QVector<core::ObjectNode*>& aTargets, int aFrame,
                          core::TimeKeyType aType) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    if (targets.isEmpty())
        return false;
    if (aType == core::TimeKeyType_Pose || aType == core::TimeKeyType_FFD)
        return addStructuralKey(aProject, targets, aFrame, aType);
    if (!core::TimeLine::usesChannelTracks(aType))
        return false;

    bool anyMissing = false;
    for (core::ObjectNode* node : targets) {
        for (int comp : valueGroup(aType)) {
            if (!node->timeLine()->hasChannelKey(aType, comp, aFrame)) {
                anyMissing = true;
                break;
            }
        }
        if (anyMissing)
            break;
    }
    if (!anyMissing)
        return false;

    const core::TimeInfo time = timeInfoAt(aProject, aFrame);
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add key"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_PushKey);
    macro.grabListener(notifier);
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        for (int comp : valueGroup(aType)) {
            if (line.hasChannelKey(aType, comp, aFrame))
                continue;
            const float played = readChannelValue(line, time, aType, comp);
            pushNewChannelKey(aProject, line, aType, comp, aFrame, played, true);
            pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, comp);
        }
    }
    return true;
}

bool removePropertyValueKeys(core::Project& aProject,
                             const QVector<core::ObjectNode*>& aTargets, int aFrame,
                             core::TimeKeyType aType) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    if (targets.isEmpty())
        return false;
    if (aType == core::TimeKeyType_Image)
        return removeImageStructuralKeys(aProject, targets, aFrame);
    if (!core::TimeLine::usesChannelTracks(aType)) {
        bool any = false;
        for (core::ObjectNode* node : targets) {
            if (node->timeLine()->hasTimeKey(aType, aFrame))
                any = true;
        }
        if (!any)
            return false;
        cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove key"));
        auto* notifier = new TimeLineUtil::Notifier(aProject);
        notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
        macro.grabListener(notifier);
        for (core::ObjectNode* node : targets) {
            core::TimeLine& line = *node->timeLine();
            if (!line.hasTimeKey(aType, aFrame))
                continue;
            aProject.commandStack().push(line.createRemover(aType, aFrame, true));
            pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, -1);
        }
        return true;
    }

    bool any = false;
    for (core::ObjectNode* node : targets) {
        if (channelPropertyAtFrame(*node->timeLine(), aType, aFrame))
            any = true;
    }
    if (!any)
        return false;
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove key"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
    macro.grabListener(notifier);
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        QVector<int> components;
        channelPropertyAtFrame(line, aType, aFrame, &components);
        for (int comp : components) {
            aProject.commandStack().push(line.createChannelRemover(aType, comp, aFrame, true));
            pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, comp);
        }
    }
    return true;
}

bool toggleChannelKey(core::Project& aProject,
                      const QVector<core::ObjectNode*>& aTargets, int aFrame,
                      core::TimeKeyType aType, int aComponent) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    if (targets.isEmpty() || aComponent < 0
        || core::propertyChannelCount(aType) <= aComponent) {
        return false;
    }
    for (core::ObjectNode* node : targets) {
        if (!node->timeLine()->channelTrack(aType, aComponent))
            return false;
    }
    bool allHave = true;
    for (core::ObjectNode* node : targets) {
        if (!node->timeLine()->hasChannelKey(aType, aComponent, aFrame))
            allHave = false;
    }
    if (allHave) {
        cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove channel key"));
        auto* notifier = new TimeLineUtil::Notifier(aProject);
        notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
        macro.grabListener(notifier);
        for (core::ObjectNode* node : targets) {
            core::TimeLine& line = *node->timeLine();
            aProject.commandStack().push(
                line.createChannelRemover(aType, aComponent, aFrame, true)
            );
            pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, aComponent);
        }
        return true;
    }

    bool anyAdd = false;
    for (core::ObjectNode* node : targets) {
        if (!node->timeLine()->hasChannelKey(aType, aComponent, aFrame))
            anyAdd = true;
    }
    if (!anyAdd)
        return false;
    const core::TimeInfo time = timeInfoAt(aProject, aFrame);
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add channel key"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_PushKey);
    macro.grabListener(notifier);
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        if (line.hasChannelKey(aType, aComponent, aFrame))
            continue;
        const float played = readChannelValue(line, time, aType, aComponent);
        pushNewChannelKey(aProject, line, aType, aComponent, aFrame, played, true);
        pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, aComponent);
    }
    return true;
}

bool addImageStructuralKeys(core::Project& aProject,
                            const QVector<core::ObjectNode*>& aTargets, int aFrame,
                            const img::ResourceHandle& aHandle) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> support;
    for (core::ObjectNode* node : targets) {
        if (supportsImagePayload(node, aFrame)
            && !node->timeLine()->hasTimeKey(core::TimeKeyType_Image, aFrame)) {
            support.append(node);
        }
    }
    if (support.isEmpty())
        return false;

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add new image key"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_PushKey);
    macro.grabListener(notifier);
    for (core::ObjectNode* node : support) {
        core::TimeLine& line = *node->timeLine();
        auto* key = new core::ImageKey();
        if (aHandle)
            key->setImage(aHandle);
        key->resetGridMesh();
        key->setImageOffsetByCenter();
        for (int c = 0; c < core::ImageKey::kComponents; ++c)
            key->data().easing(c) = util::Easing::defaultParam();
        TimeLineUtil::appendNewKey(aProject, *node, aFrame, key);
        pushUniqueKeyTarget(notifier->event(), *node, line, core::TimeKeyType_Image, aFrame, -1);
        appendImageOffsetKeys(
            aProject, line, aFrame, key->data().imageOffset(), notifier->event(), *node
        );
    }
    return true;
}

bool removeImageStructuralKeys(core::Project& aProject,
                               const QVector<core::ObjectNode*>& aTargets, int aFrame) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    bool any = false;
    for (core::ObjectNode* node : targets) {
        if (node->timeLine()->hasTimeKey(core::TimeKeyType_Image, aFrame))
            any = true;
    }
    if (!any)
        return false;
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove key"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
    macro.grabListener(notifier);
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        if (!line.hasTimeKey(core::TimeKeyType_Image, aFrame))
            continue;
        aProject.commandStack().push(line.createRemover(core::TimeKeyType_Image, aFrame, true));
        pushUniqueKeyTarget(notifier->event(), *node, line, core::TimeKeyType_Image, aFrame, -1);
    }
    return true;
}

bool addImagePayloadKeys(core::Project& aProject,
                         const QVector<core::ObjectNode*>& aTargets, int aFrame) {
    return addImageStructuralKeys(aProject, aTargets, aFrame, img::ResourceHandle());
}

bool removeImagePayloadKeys(core::Project& aProject,
                            const QVector<core::ObjectNode*>& aTargets, int aFrame) {
    return removeImageStructuralKeys(aProject, aTargets, aFrame);
}

namespace {
bool structuralKeyAction(core::Project& aProject,
                         const QVector<core::ObjectNode*>& aTargets, int aFrame,
                         core::TimeKeyType aType, bool aToggle) {
    if (aType != core::TimeKeyType_Pose && aType != core::TimeKeyType_FFD)
        return false;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> support;
    for (core::ObjectNode* node : targets) {
        if (aType == core::TimeKeyType_Pose) {
            if (supportsPoseKey(*node->timeLine(), aFrame))
                support.append(node);
        } else if (supportsFfdKey(node, *node->timeLine(), aFrame)) {
            support.append(node);
        }
    }
    if (support.isEmpty())
        return false;

    bool allKeyed = true;
    for (core::ObjectNode* node : support) {
        if (!node->timeLine()->hasTimeKey(aType, aFrame))
            allKeyed = false;
    }
    if (allKeyed && aToggle) {
        cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove key"));
        auto* notifier = new TimeLineUtil::Notifier(aProject);
        notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
        macro.grabListener(notifier);
        for (core::ObjectNode* node : support) {
            core::TimeLine& line = *node->timeLine();
            aProject.commandStack().push(line.createRemover(aType, aFrame, true));
            pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, -1);
        }
        return true;
    }

    bool anyAdd = false;
    for (core::ObjectNode* node : support) {
        if (node->timeLine()->hasTimeKey(aType, aFrame))
            continue;
        if (aType == core::TimeKeyType_Pose
            && !node->timeLine()->current().bone().areaKey()) {
            continue;
        }
        anyAdd = true;
    }
    if (!anyAdd)
        return false;

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add key"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_PushKey);
    macro.grabListener(notifier);
    for (core::ObjectNode* node : support) {
        core::TimeLine& line = *node->timeLine();
        if (line.hasTimeKey(aType, aFrame))
            continue;
        if (aType == core::TimeKeyType_Pose) {
            core::BoneKey* parent = line.current().bone().areaKey();
            if (!parent)
                continue;
            auto* key = new core::PoseKey();
            if (parent == line.current().poseParent())
                key->data() = line.current().pose();
            else
                key->data().createBonesBy(*parent);
            for (int c = 0; c < core::PoseKey::kComponents; ++c)
                key->data().easing(c) = util::Easing::defaultParam();
            TimeLineUtil::appendNewKey(aProject, *node, aFrame, key, parent);
        } else {
            auto* key = new core::FFDKey();
            key->data() = line.current().ffd();
            for (int c = 0; c < core::FFDKey::kComponents; ++c)
                key->data().easing(c) = util::Easing::defaultParam();
            core::TimeKey* parent = line.current().ffdMeshParent();
            TimeLineUtil::appendNewKey(aProject, *node, aFrame, key, parent);
        }
        pushUniqueKeyTarget(notifier->event(), *node, line, aType, aFrame, -1);
    }
    return true;
}
} // namespace

bool toggleStructuralKey(core::Project& aProject,
                         const QVector<core::ObjectNode*>& aTargets, int aFrame,
                         core::TimeKeyType aType) {
    return structuralKeyAction(aProject, aTargets, aFrame, aType, true);
}

bool addStructuralKey(core::Project& aProject,
                      const QVector<core::ObjectNode*>& aTargets, int aFrame,
                      core::TimeKeyType aType) {
    return structuralKeyAction(aProject, aTargets, aFrame, aType, false);
}

bool assignImageResources(core::Project& aProject,
                          const QVector<core::ObjectNode*>& aTargets, int aFrame,
                          img::ResourceNode& aResource) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> support;
    for (core::ObjectNode* node : targets) {
        if (!supportsImagePayload(node, aFrame))
            continue;
        core::TimeLine& line = *node->timeLine();
        core::ImageKey* dest = line.map(core::TimeKeyType_Image).isEmpty()
            ? static_cast<core::ImageKey*>(line.baseValue(core::TimeKeyType_Image))
            : static_cast<core::ImageKey*>(line.timeKey(core::TimeKeyType_Image, aFrame));
        if (!dest && line.map(core::TimeKeyType_Image).isEmpty())
            continue;
        if (dest && dest->data().resource().get() == aResource.handle().get())
            continue;
        support.append(node);
    }
    if (support.isEmpty())
        return false;

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Update image"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    macro.grabListener(notifier);

    for (core::ObjectNode* node : support) {
        core::TimeLine& line = *node->timeLine();
        bool created = false;
        core::ImageKey* dest = destinationImageKey(aProject, *node, aFrame, &created, notifier->event());
        if (!dest)
            continue;
        const bool createTransitions = !line.isEmpty(core::TimeKeyType_FFD);
        auto workspace = std::make_shared<core::ResourceUpdatingWorkspace>();
        aProject.commandStack().push(core::ImageKeyUpdater::createResourceUpdater(
            *dest, *node, aProject, aResource, workspace, createTransitions
        ));
        if (createTransitions) {
            aProject.commandStack().push(
                core::FFDKeyUpdater::createResourceUpdater(*node, workspace)
            );
        }
        if (created) {
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
        } else if (line.map(core::TimeKeyType_Image).isEmpty()) {
            pushUniqueBaseTarget(notifier->event(), *node, core::TimeKeyType_Image);
        } else {
            pushUniqueKeyTarget(
                notifier->event(), *node, line, core::TimeKeyType_Image, aFrame, -1
            );
        }
    }
    return true;
}

bool assignImageCellSizes(core::Project& aProject,
                          const QVector<core::ObjectNode*>& aTargets, int aFrame, int aCellSize) {
    const int cell = qBound(
        core::Constant::imageCellSizeMin(), aCellSize, core::Constant::imageCellSizeMax()
    );
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> support;
    for (core::ObjectNode* node : targets) {
        if (!supportsImagePayload(node, aFrame))
            continue;
        core::TimeLine& line = *node->timeLine();
        core::ImageKey* dest = line.map(core::TimeKeyType_Image).isEmpty()
            ? static_cast<core::ImageKey*>(line.baseValue(core::TimeKeyType_Image))
            : static_cast<core::ImageKey*>(line.timeKey(core::TimeKeyType_Image, aFrame));
        if (dest && dest->data().gridMesh().cellSize() == cell)
            continue;
        support.append(node);
    }
    if (support.isEmpty())
        return false;

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Update mesh spacing"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    macro.grabListener(notifier);
    for (core::ObjectNode* node : support) {
        core::TimeLine& line = *node->timeLine();
        bool created = false;
        core::ImageKey* dest = destinationImageKey(aProject, *node, aFrame, &created, notifier->event());
        if (!dest)
            continue;
        const bool createTransitions = !line.isEmpty(core::TimeKeyType_FFD);
        auto workspace = std::make_shared<core::ResourceUpdatingWorkspace>();
        aProject.commandStack().push(core::ImageKeyUpdater::createGridMeshUpdater(
            *dest, *node, aProject, cell, workspace, createTransitions
        ));
        if (createTransitions) {
            aProject.commandStack().push(
                core::FFDKeyUpdater::createResourceUpdater(*node, workspace)
            );
        }
        if (created) {
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
        } else if (line.map(core::TimeKeyType_Image).isEmpty()) {
            pushUniqueBaseTarget(notifier->event(), *node, core::TimeKeyType_Image);
        } else {
            pushUniqueKeyTarget(
                notifier->event(), *node, line, core::TimeKeyType_Image, aFrame, -1
            );
        }
    }
    return true;
}

bool addFilterBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                    core::TimeKeyType aType) {
    if (!core::isFilterType(aType))
        return false;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::TimeLine*> missing;
    for (core::ObjectNode* node : targets) {
        if (!node->timeLine()->hasFilter(aType))
            missing.append(node->timeLine());
    }
    if (missing.isEmpty())
        return false;

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add filter"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_FilterStack);
    macro.grabListener(notifier);
    for (core::TimeLine* line : missing) {
        QVector<core::FilterEntry> next = line->filters();
        next.append(core::FilterEntry(aType, true));
        appendFilterStackChange(aProject, *line, next);
        TimeLineUtil::initializeFilterDefaults(*line, aType);
    }
    return true;
}

bool removeFilterBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                       core::TimeKeyType aType) {
    if (!core::isFilterType(aType))
        return false;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> support;
    for (core::ObjectNode* node : targets) {
        if (node->timeLine()->hasFilter(aType))
            support.append(node);
    }
    if (support.isEmpty())
        return false;

    QVector<core::TimeLineEvent::Target> removals;
    struct PendingRemoval {
        core::TimeLine* line = nullptr;
        int component = -1;
        int frame = 0;
    };
    QVector<PendingRemoval> pending;
    for (core::ObjectNode* node : support) {
        core::TimeLine& line = *node->timeLine();
        if (core::TimeLine::usesChannelTracks(aType)) {
            for (int c = 0; c < core::propertyChannelCount(aType); ++c) {
                const core::ChannelTrack* track = line.channelTrack(aType, c);
                if (!track)
                    continue;
                for (auto it = track->keys().constBegin(); it != track->keys().constEnd(); ++it) {
                    PendingRemoval item;
                    item.line = &line;
                    item.component = c;
                    item.frame = it.key();
                    pending.append(item);
                }
            }
            const core::PropertyTrack* prop = line.property(aType);
            if (prop) {
                for (auto it = prop->state().keys().constBegin();
                     it != prop->state().keys().constEnd(); ++it) {
                    PendingRemoval item;
                    item.line = &line;
                    item.component = core::TimeKeyPos::kStateComponent;
                    item.frame = it.key();
                    pending.append(item);
                }
            }
        } else {
            for (int frame : line.map(aType).keys()) {
                PendingRemoval item;
                item.line = &line;
                item.component = -1;
                item.frame = frame;
                pending.append(item);
            }
        }
    }
    const bool hasKeys = !pending.isEmpty();

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove filter"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(
        hasKeys ? core::TimeLineEvent::Type_RemoveKey : core::TimeLineEvent::Type_FilterStack
    );
    macro.grabListener(notifier);
    for (core::ObjectNode* node : support) {
        core::TimeLine& line = *node->timeLine();
        appendFilterStackChange(aProject, line, filterStackWithout(line.filters(), aType));
    }
    for (core::ObjectNode* node : support) {
        core::TimeLine& line = *node->timeLine();
        for (int c = 0; c < core::FilterMaskChannel_TERM; ++c) {
            const auto channel = static_cast<core::FilterMaskChannel>(c);
            if (line.filterMask(aType, channel)) {
                aProject.commandStack().push(
                    new DetachFilterMaskCommand(line, aType, channel)
                );
            }
        }
    }
    for (const PendingRemoval& removal : pending) {
        if (removal.component == core::TimeKeyPos::kStateComponent) {
            aProject.commandStack().push(
                removal.line->createStateRemover(aType, removal.frame, true)
            );
        } else if (removal.component >= 0) {
            aProject.commandStack().push(
                removal.line->createChannelRemover(aType, removal.component, removal.frame, true)
            );
        } else {
            aProject.commandStack().push(
                removal.line->createRemover(aType, removal.frame, true)
            );
        }
    }
    // Event targets: match the removed keys to their owning node.
    for (core::ObjectNode* node : support) {
        core::TimeLine* line = node->timeLine();
        for (const PendingRemoval& removal : pending) {
            if (removal.line != line)
                continue;
            if (removal.component == core::TimeKeyPos::kStateComponent) {
                pushUniqueKeyTarget(
                    notifier->event(), *node, *line, aType, removal.frame,
                    core::TimeKeyPos::kStateComponent
                );
            } else if (removal.component >= 0) {
                pushUniqueKeyTarget(
                    notifier->event(), *node, *line, aType, removal.frame, removal.component
                );
            } else {
                pushUniqueKeyTarget(
                    notifier->event(), *node, *line, aType, removal.frame, -1
                );
            }
        }
    }
    return true;
}

bool moveFilterBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                     core::TimeKeyType aType, int aTargetIndex) {
    if (!core::isFilterType(aType))
        return false;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    struct Change {
        core::TimeLine* line = nullptr;
        QVector<core::FilterEntry> next;
    };
    QVector<Change> changes;
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        if (!line.hasFilter(aType))
            continue;
        QVector<core::FilterEntry> next = line.filters();
        int from = -1;
        for (int i = 0; i < next.size(); ++i) {
            if (next.at(i).type == aType) {
                from = i;
                break;
            }
        }
        if (from < 0)
            continue;
        const int to = qBound(0, aTargetIndex, next.size() - 1);
        if (from == to)
            continue;
        const core::FilterEntry entry = next.takeAt(from);
        next.insert(to, entry);
        changes.append({&line, next});
    }
    if (changes.isEmpty())
        return false;
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Reorder filters"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_FilterStack);
    macro.grabListener(notifier);
    for (const Change& change : changes)
        appendFilterStackChange(aProject, *change.line, change.next);
    return true;
}

bool setFilterEnabledBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                           core::TimeKeyType aType, bool aEnabled) {
    if (!core::isFilterType(aType))
        return false;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    struct Change {
        core::TimeLine* line = nullptr;
        QVector<core::FilterEntry> next;
    };
    QVector<Change> changes;
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        if (!line.hasFilter(aType))
            continue;
        QVector<core::FilterEntry> next = line.filters();
        bool changed = false;
        for (core::FilterEntry& entry : next) {
            if (entry.type == aType && entry.enabled != aEnabled) {
                entry.enabled = aEnabled;
                changed = true;
                break;
            }
        }
        if (changed)
            changes.append({&line, next});
    }
    if (changes.isEmpty())
        return false;
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Toggle filter"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_FilterStack);
    macro.grabListener(notifier);
    for (const Change& change : changes)
        appendFilterStackChange(aProject, *change.line, change.next);
    return true;
}

int clearFilterMasksBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                          core::TimeKeyType aType, core::FilterMaskChannel aChannel) {
    if (!core::isFilterType(aType) || aChannel < 0 || core::FilterMaskChannel_TERM <= aChannel)
        return 0;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::FilterMask*> masks;
    for (core::ObjectNode* node : targets) {
        if (!node->timeLine()->hasFilter(aType))
            continue;
        core::FilterMask* mask = node->timeLine()->filterMask(aType, aChannel);
        if (mask && !mask->isEmpty())
            masks.append(mask);
    }
    if (masks.isEmpty())
        return 0;
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Clear filter mask"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_FilterStack);
    macro.grabListener(notifier);
    for (core::FilterMask* mask : masks) {
        auto* command = new AssignPixels(*mask);
        command->captureBefore();
        mask->clear();
        command->addAfter(mask->image().rect());
        aProject.commandStack().push(command);
    }
    return masks.size();
}

bool maskSupportsAdd(const core::ObjectNode* aNode, int) {
    if (!aNode || !aNode->timeLine())
        return false;
    const core::TimeLine& line = *aNode->timeLine();
    if (anyMaskPresent(line))
        return false;
    if (aNode->type() == core::ObjectType_Layer) {
        const QSize size = line.current().areaTextureSize();
        if (!size.isEmpty())
            return true;
    }
    return false;
}

bool maskPresentOn(const core::ObjectNode* aNode) {
    if (!aNode || !aNode->timeLine())
        return false;
    return anyMaskPresent(*aNode->timeLine());
}

bool addMasks(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets, int aFrame,
              int* aAddedCount, int* aSkippedCount) {
    if (aAddedCount)
        *aAddedCount = 0;
    if (aSkippedCount)
        *aSkippedCount = 0;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> addable;
    int skipped = 0;
    for (core::ObjectNode* node : targets) {
        if (anyMaskPresent(*node->timeLine()))
            continue;
        if (maskRectValid(aProject, *node))
            addable.append(node);
        else
            ++skipped;
    }
    if (aSkippedCount)
        *aSkippedCount = skipped;
    if (addable.isEmpty())
        return false;

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add mask"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_PushKey);
    macro.grabListener(notifier);
    int added = 0;
    for (core::ObjectNode* node : addable) {
        if (!TimeLineUtil::appendAddMask(aProject, *node))
            continue;
        ++added;
        notifier->event().pushTarget(
            *node, core::TimeKeyType_Mask, core::TimeKey::kBaseValueIndex
        );
    }
    if (aAddedCount)
        *aAddedCount = added;
    (void)aFrame;
    return added > 0;
}

bool removeMasks(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                 int* aRemovedCount) {
    if (aRemovedCount)
        *aRemovedCount = 0;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> support;
    for (core::ObjectNode* node : targets) {
        if (anyMaskPresent(*node->timeLine()))
            support.append(node);
    }
    if (support.isEmpty())
        return false;
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove mask"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
    macro.grabListener(notifier);
    int removed = 0;
    for (core::ObjectNode* node : support) {
        QVector<int> frames;
        bool hadBase = false;
        if (!TimeLineUtil::appendRemoveMask(aProject, *node, &frames, &hadBase))
            continue;
        ++removed;
        for (int frame : frames)
            notifier->event().pushTarget(*node, core::TimeKeyType_Mask, frame);
        if (hadBase) {
            notifier->event().pushTarget(
                *node, core::TimeKeyType_Mask, core::TimeKey::kBaseValueIndex
            );
        }
    }
    if (aRemovedCount)
        *aRemovedCount = removed;
    return removed > 0;
}

bool invertMasks(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets, int aFrame,
                 int* aInvertedCount, int* aSkippedCount) {
    if (aInvertedCount)
        *aInvertedCount = 0;
    if (aSkippedCount)
        *aSkippedCount = 0;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> actionable;
    int skipped = 0;
    for (core::ObjectNode* node : targets) {
        core::TimeLine& line = *node->timeLine();
        if (!anyMaskPresent(line))
            continue;
        core::MaskKey* key =
            static_cast<core::MaskKey*>(line.map(core::TimeKeyType_Mask).value(aFrame));
        if (!key)
            key = static_cast<core::MaskKey*>(line.baseValue(core::TimeKeyType_Mask));
        if (!key || !key->data().isValid()) {
            ++skipped;
            continue;
        }
        actionable.append(node);
    }
    if (aSkippedCount)
        *aSkippedCount = skipped;
    if (actionable.isEmpty())
        return false;

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Invert mask"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    macro.grabListener(notifier);
    int inverted = 0;
    for (core::ObjectNode* node : actionable) {
        int keyFrame = aFrame;
        if (!TimeLineUtil::appendInvertMask(aProject, *node, aFrame, &keyFrame))
            continue;
        ++inverted;
        notifier->event().pushTarget(*node, core::TimeKeyType_Mask, keyFrame);
    }
    if (aInvertedCount)
        *aInvertedCount = inverted;
    return inverted > 0;
}

bool toggleMaskKeys(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                    int aFrame, int* aKeyedCount, int* aSkippedCount) {
    if (aKeyedCount)
        *aKeyedCount = 0;
    if (aSkippedCount)
        *aSkippedCount = 0;
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    QVector<core::ObjectNode*> support;
    for (core::ObjectNode* node : targets) {
        if (anyMaskPresent(*node->timeLine()))
            support.append(node);
    }
    if (support.isEmpty())
        return false;

    bool allKeyed = true;
    for (core::ObjectNode* node : support) {
        if (!node->timeLine()->map(core::TimeKeyType_Mask).contains(aFrame))
            allKeyed = false;
    }
    if (allKeyed) {
        cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Remove mask key"));
        auto* notifier = new TimeLineUtil::Notifier(aProject);
        notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
        macro.grabListener(notifier);
        for (core::ObjectNode* node : support) {
            core::TimeLine& line = *node->timeLine();
            aProject.commandStack().push(line.createRemover(core::TimeKeyType_Mask, aFrame, true));
            notifier->event().pushTarget(*node, core::TimeKeyType_Mask, aFrame);
        }
        if (aKeyedCount)
            *aKeyedCount = support.size();
        return true;
    }

    QVector<core::ObjectNode*> addable;
    int skipped = 0;
    for (core::ObjectNode* node : support) {
        core::TimeLine& line = *node->timeLine();
        if (line.map(core::TimeKeyType_Mask).contains(aFrame))
            continue;
        core::MaskKey* source =
            static_cast<core::MaskKey*>(line.baseValue(core::TimeKeyType_Mask));
        if (!source || !source->data().isValid()) {
            ++skipped;
            continue;
        }
        addable.append(node);
    }
    if (aSkippedCount)
        *aSkippedCount = skipped;
    if (addable.isEmpty())
        return false;

    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add mask key"));
    auto* notifier = new TimeLineUtil::Notifier(aProject);
    notifier->event().setType(core::TimeLineEvent::Type_PushKey);
    macro.grabListener(notifier);
    int added = 0;
    for (core::ObjectNode* node : addable) {
        core::TimeLine& line = *node->timeLine();
        core::MaskKey* source =
            static_cast<core::MaskKey*>(line.baseValue(core::TimeKeyType_Mask));
        if (!source)
            continue;
        auto* key = new core::MaskKey();
        key->data().assign(source->data());
        aProject.commandStack().push(new cmnd::GrabNewObject<core::MaskKey>(key));
        aProject.commandStack().push(line.createPusher(core::TimeKeyType_Mask, aFrame, key));
        notifier->event().pushTarget(*node, core::TimeKeyType_Mask, aFrame);
        ++added;
    }
    if (aKeyedCount)
        *aKeyedCount = added;
    return added > 0;
}

bool setBlendModeBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                       img::BlendMode aMode) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    AttributeBatchCommand* command = nullptr;
    QVector<core::ObjectNode*> changedNodes;
    for (core::ObjectNode* node : targets) {
        core::Renderer* renderer = node->renderer();
        if (!renderer || !renderer->hasBlendMode() || renderer->blendMode() == aMode)
            continue;
        if (!command)
            command = new AttributeBatchCommand();
        AttributeBatchCommand::Entry entry;
        entry.renderer = renderer;
        entry.blend = true;
        entry.prevBlend = renderer->blendMode();
        entry.nextBlend = aMode;
        command->entries.append(entry);
        changedNodes.append(node);
    }
    if (!command) {
        delete command;
        return false;
    }
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("update a blending mode"));
    macro.grabListener(new AttributeBatchNotifier(aProject, changedNodes));
    aProject.commandStack().push(command);
    return true;
}

bool setClippedBatch(core::Project& aProject, const QVector<core::ObjectNode*>& aTargets,
                     bool aClipped) {
    QVector<core::ObjectNode*> targets = uniqueTargets(aTargets);
    AttributeBatchCommand* command = nullptr;
    QVector<core::ObjectNode*> changedNodes;
    for (core::ObjectNode* node : targets) {
        core::Renderer* renderer = node->renderer();
        if (!renderer || renderer->isClipped() == aClipped)
            continue;
        if (!command)
            command = new AttributeBatchCommand();
        AttributeBatchCommand::Entry entry;
        entry.renderer = renderer;
        entry.clip = true;
        entry.prevClip = renderer->isClipped();
        entry.nextClip = aClipped;
        command->entries.append(entry);
        changedNodes.append(node);
    }
    if (!command) {
        delete command;
        return false;
    }
    cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("update a clipping flag"));
    macro.grabListener(new AttributeBatchNotifier(aProject, changedNodes));
    aProject.commandStack().push(command);
    return true;
}

} // namespace prop
} // namespace ctrl
