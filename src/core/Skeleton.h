#ifndef CORE_SKELETON_H
#define CORE_SKELETON_H

#include <array>
#include <map>
#include <memory>
#include <utility>
#include <vector>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include "core/BoneKey.h"
#include "core/ChannelTrack.h"
#include "core/PoseKey.h"
#include "core/SkeletonChannel.h"

namespace core {

class ObjectNode;
class Project;
class TimeInfo;

// The rest rig of one layer or folder, with per-bone animation channels.
//
// A Skeleton is NOT a TimeKey. The rest tree is edited in a rig mode and stays
// put when the playhead moves; a rig edit never creates a key. Each bone owns a
// sparse set of scalar ChannelTracks addressed by its stable boneId, so two
// bones can be keyed at different frames with different easings. A pose is the
// sampled result of those tracks, written into the existing PoseKey::Data
// runtime snapshot the palette and the renderer already read.
//
// Scope is still the object tree: the nearest ancestor with a Skeleton owns its
// subtree. A nested Skeleton is a separate deformation domain (a socketed rig),
// never an implicit second influence on the same mesh.
class Skeleton {
public:
    static constexpr int kCurrentBlockVersion = 13;
    static constexpr int kOldestBlockVersion = 3;
    static constexpr int kVariantSlot = 0;

    struct RigVariant {
        int id = 0;
        QString name;
        std::unique_ptr<BoneKey> key;

        RigVariant(int aId, QString aName, std::unique_ptr<BoneKey> aKey):
            id(aId), name(std::move(aName)), key(std::move(aKey)) {}
        RigVariant(RigVariant&&) noexcept = default;
        RigVariant& operator=(RigVariant&&) noexcept = default;
        RigVariant(const RigVariant&) = delete;
        RigVariant& operator=(const RigVariant&) = delete;
    };

    using Channel = SkeletonChannel;
    static constexpr int Channel_Rotate = SkeletonChannel_Rotate;
    static constexpr int Channel_TranslateX = SkeletonChannel_TranslateX;
    static constexpr int Channel_TranslateY = SkeletonChannel_TranslateY;
    static constexpr int Channel_ScaleX = SkeletonChannel_ScaleX;
    static constexpr int Channel_ScaleY = SkeletonChannel_ScaleY;
    static constexpr int Channel_IkWeight = SkeletonChannel_IkWeight;
    static constexpr int Channel_TERM = SkeletonChannel_TERM;

    // One bone's sparse channel set. A missing track means the rest value.
    class BoneChannels {
    public:
        explicit BoneChannels(int aBoneId = 0);
        ~BoneChannels();
        BoneChannels(const BoneChannels&) = delete;
        BoneChannels& operator=(const BoneChannels&) = delete;
        BoneChannels(BoneChannels&& aOther) noexcept;
        BoneChannels& operator=(BoneChannels&& aOther) noexcept;

        int boneId() const { return mBoneId; }
        ChannelTrack* track(int aChannel);
        const ChannelTrack* track(int aChannel) const;
        void removeTrack(int aChannel);
        // aSlot is the timeline's unique channel address for this bone/channel;
        // it becomes the ChannelKey component so two bones' keys at one frame
        // are distinct timeline keys.
        ChannelTrack& ensureTrack(int aChannel, int aSlot);
        bool isEmpty() const;
        bool hasAuthoredData() const;
        float sample(int aChannel, const TimeInfo& aTime) const;

        bool serialize(Serializer& aOut) const;
        bool deserialize(Deserializer& aIn, Skeleton& aOwner);

    private:
        int mBoneId;
        std::array<std::unique_ptr<ChannelTrack>, Channel_TERM> mTracks;
    };

    Skeleton();
    ~Skeleton();
    Skeleton(const Skeleton&) = delete;
    Skeleton& operator=(const Skeleton&) = delete;

    // The rest tree currently open for authoring. Runtime sampling selects a
    // variant from the step-held switch; the Bone tool selects one explicitly.
    BoneKey& restKey() { return variantKey(mAuthoringVariant); }
    const BoneKey& restKey() const { return variantKey(mAuthoringVariant); }
    BoneKey::Data& rest() { return restKey().data(); }
    const BoneKey::Data& rest() const { return restKey().data(); }
    QList<Bone2*>& topBones() { return rest().topBones(); }
    const QList<Bone2*>& topBones() const { return rest().topBones(); }

    BoneKey& variantKey(int aIndex);
    const BoneKey& variantKey(int aIndex) const;
    BoneKey& restKeyAt(const TimeInfo& aTime);
    const BoneKey& restKeyAt(const TimeInfo& aTime) const;
    int variantCount() const { return int(mVariants.size()); }
    int variantId(int aIndex) const;
    int variantIndexById(int aId) const;
    int allocateVariantId();
    QString variantName(int aIndex) const;
    QStringList variantNames() const;
    int authoringVariant() const { return mAuthoringVariant; }
    bool setAuthoringVariant(int aIndex);
    int variantIdAt(const TimeInfo& aTime) const;
    int variantIndexAt(const TimeInfo& aTime) const;
    int runtimeVariant() const { return mRuntimeVariant; }
    int cacheVariant() const { return mCacheVariant; }
    // Library edits used by the undo commands. A rig always keeps its base
    // variant; names are non-empty and unique. insert/remove carry the detached
    // BoneKey::Data value so undo never borrows a pointer from the live tree.
    bool insertVariant(
        int aIndex, const QString& aName, const BoneKey::Data& aRest, int aId = 0
    );
    bool removeVariant(int aIndex, BoneKey::Data* aRemoved = nullptr);
    bool renameVariant(int aIndex, const QString& aName);
    ChannelTrack& variantTrack() { return mVariantSwitch; }
    const ChannelTrack& variantTrack() const { return mVariantSwitch; }
    bool isVariantSlot(int aSlot) const { return aSlot == kVariantSlot; }

    Bone2* findBone(int aBoneId) const;
    int boneCount() const;
    bool isEmpty() const;
    quint64 revision() const { return mRevision; }
    void touch() { ++mRevision; }

    // A named pose: absolute per-bone values captured from a sampled pose. A
    // preset is DATA, not a timeline key: applying it writes one key per channel
    // through the pose command (one undo step), and a preset naming a bone the
    // rig no longer has simply skips it.
    struct PoseValue {
        float rotate = 0.0f;
        QVector2D translate;
        QVector2D scale = QVector2D(1.0f, 1.0f);
        float ikWeight = 1.0f;
    };
    // Authored outliner/display state, shared by every rest variant through the
    // stable bone id. Hidden is inherited by descendants at projection time;
    // locked protects one bone from transforms and rest-data edits.
    struct BoneDisplayState {
        bool hidden = false;
        bool locked = false;
    };
    BoneDisplayState boneDisplayState(int aBoneId) const;
    QList<int> hiddenBoneIds() const;
    QList<int> lockedBoneIds() const;
    QList<int> boneIds() const;
    void setBoneDisplayState(int aBoneId, const BoneDisplayState& aState);
    struct PosePreset {
        QString name;
        QMap<int, PoseValue> bones; // by boneId
    };
    const QVector<PosePreset>& posePresets() const { return mPosePresets; }
    // The sampled pose at aTime (constraints included), as a new preset.
    PosePreset capturePosePreset(const QString& aName, const TimeInfo& aTime) const;
    // -1 when the name is absent. Names are compared exactly; the UI trims first.
    int posePresetIndex(const QString& aName) const;
    // Data edits for the preset commands. add refuses an empty or duplicate name.
    bool addPosePreset(const PosePreset& aPreset);
    // Undo of a remove restores the preset at its old slot.
    bool insertPosePreset(int aIndex, const PosePreset& aPreset);
    // Update the VALUES of an existing preset (the name is kept).
    bool replacePosePreset(int aIndex, const PosePreset& aPreset);
    bool removePosePreset(int aIndex);

    // The frame whose mesh the influence field is built against. The rest rig is
    // frame-independent, but a keyed mesh is not: using the playhead would make
    // the bind field depend on where the user happened to be standing. A legacy
    // conversion keeps its BoneKey's frame; a fresh rig starts at the frame it
    // was created on.
    int bindFrame() const { return mBindFrame; }
    void setBindFrame(int aFrame) { mBindFrame = aFrame; }

    // Per-bone channels.
    BoneChannels* channels(int aBoneId);
    const BoneChannels* channels(int aBoneId) const;
    BoneChannels& ensureChannels(int aBoneId);
    void removeChannels(int aBoneId);
    void removeTrack(int aBoneId, int aChannel);
    const std::map<int, std::unique_ptr<BoneChannels>>& channelMap() const { return mChannels; }
    int animatedBoneCount() const;
    int authoredTrackCount() const;

    // --- timeline channel addresses -------------------------------------
    //
    // A bone channel's key identity is (boneId, channel), but the timeline's
    // key machinery addresses a channel by one int. A Skeleton assigns each
    // authored (bone, channel) a stable-in-session slot; that slot is the
    // ChannelKey component and what TimeKeyPos carries. Serialization writes the
    // semantic (boneId, channel), never the slot.
    int slotCount() const { return 1 + mSlotKeys.size(); }
    int slotFor(int aBoneId, int aChannel) const; // -1 when unauthored
    int ensureSlot(int aBoneId, int aChannel);
    ChannelTrack& ensureTrack(int aBoneId, int aChannel);
    ChannelTrack* trackAtSlot(int aSlot);
    const ChannelTrack* trackAtSlot(int aSlot) const;
    int slotBoneId(int aSlot) const;
    int slotChannel(int aSlot) const;
    QString slotLabel(int aSlot) const;
    // The bone's authored name, or its pre-order number when unnamed. One label
    // for the timeline, the IK log and the rig outliner.
    QString boneLabel(int aBoneId) const;
    QVector<int> authoredSlots() const;

    // Writes the sampled channels into aPose. The pose tree is rebuilt from the
    // rest tree only when its structure no longer matches (bone ids, not index),
    // so a per-frame sample does not allocate. IK constraints are evaluated on
    // the written pose AFTER the channels are sampled and are never written into
    // a channel: turning a constraint off restores the FK animation exactly.
    void samplePose(const TimeInfo& aTime, PoseKey::Data& aPose) const;
    // Project the playhead's IK weights onto the authoring rest tree for the Bone
    // tool's overlay/outliner. Display state is time-independent.
    void updateRestRuntimeState(const TimeInfo& aTime) const;

    // The authored IK chain of a bone, root-most first, from the rest tree. It
    // stops at the configured length or at a parentless root. Empty when the
    // bone has no usable constraint.
    QVector<const Bone2*> ikChain(const Bone2& aBone) const;
    // The one validity rule the solver and the authoring mode share: a target
    // may not be the effector, a bone of its chain, or a descendant of it (the
    // solve would move its own target).
    bool ikTargetIsValid(const Bone2& aEffector, const Bone2& aTarget) const;
    // Validate against the chain length being assigned, not the effector's old
    // constraint. A fresh effector has no old chain to reject an ancestor target.
    bool ikTargetIsValid(const Bone2& aEffector, const Bone2& aTarget, int aChainLength) const;
    // A pole chooses the bend branch. It follows the target's fixed-point rule
    // and may not coincide with the IK target itself.
    bool ikPoleTargetIsValid(const Bone2& aEffector, const Bone2& aPole) const;
    // Whether an active constraint's chain contains the bone. Its rotation
    // channels are overridden by the solve, so an FK rotation gesture must not
    // write them.
    bool isIkDriven(int aBoneId) const;
    bool isIkDriven(int aBoneId, const TimeInfo& aTime) const;
    float ikWeight(int aEffectorBoneId, const TimeInfo& aTime) const;
    // The constrained bone whose chain contains this bone (itself or a
    // descendant). The pose tool's Move gesture uses it to drag the IK TARGET,
    // which is what makes an IK-driven bone feel like a handle.
    const Bone2* ikEffectorFor(int aBoneId) const;
    const Bone2* ikEffectorFor(int aBoneId, const TimeInfo& aTime) const;
    // The one copy-rotation validity rule: the target may not be the bone, a
    // descendant of it (it moves with the bone), or part of a copy cycle.
    bool copyRotationTargetIsValid(const Bone2& aBone, const Bone2& aTarget) const;
    // Reparenting: the new parent may be none (top level) or a bone outside the
    // moved bone's own subtree.
    bool reparentTargetIsValid(const Bone2& aBone, const Bone2* aParent) const;

    // The nodes this rig skins at aTime, in the influence walk's order. The bake
    // and the paint target set evaluate exactly this set; a nested skeleton or a
    // legacy BoneKey intercepts it, and a rigid binding is outside it.
    void collectInfluenceTargets(
        const TimeInfo& aTime, ObjectNode& aOwner, QVector<ObjectNode*>& aTargets
    ) const;
    void collectInfluenceTargets(
        int aVariantIndex, const TimeInfo& aTime, ObjectNode& aOwner,
        QVector<ObjectNode*>& aTargets
    ) const;

    // Derived influence state. The rest rig is frame-independent: unlike the
    // legacy BoneKey rule, a rest rig at frame 0 still deforms a mesh keyed at a
    // later frame. The cache carries the mesh signature it was built from, and
    // BoneKeyUpdater rebuilds it on mesh/resource edits.
    void resetCaches(Project& aProject, ObjectNode& aOwner, const TimeInfo& aTime);
    void updateCaches(
        Project& aProject, ObjectNode& aOwner, const TimeInfo& aTime,
        const QVector<ObjectNode*>& aUniqueRoots
    );
    BoneKey::Cache* findCache(const ObjectNode& aNode) const;
    const QList<BoneKey::Cache*>& caches() const { return mCaches; }
    const QList<BoneKey::BindingCache>& bindingCaches() const { return mBindingCaches; }

    // Authored data. The influence caches are derived and are never written.
    bool serialize(Serializer& aOut) const;
    bool deserialize(Deserializer& aIn);

    enum class IssueSeverity { Info, Warning, Error };
    struct ValidationIssue {
        IssueSeverity severity = IssueSeverity::Info;
        int boneId = 0;
        QString message;
    };
    // Document-level rig health: broken identities, constraints, limits, variant
    // selectors and dormant channel/preset data. This never mutates the rig and
    // is safe to call while the user is editing.
    QVector<ValidationIssue> validationIssues() const;

    // Deep copy of the rest tree and every authored channel. Bone ids are
    // preserved (one owner's weights address them); the channels get fresh
    // slots and key ids in this skeleton.
    void copyFrom(const Skeleton& aRhs);

    // Converts one legacy BoneKey + its PoseKeys into the new rest rig and
    // rotation channels. Returns null and sets aError when the legacy data has
    // no usable skeleton. The caller owns the old keys and removes them only
    // after the conversion succeeds.
    static std::unique_ptr<Skeleton> fromLegacy(
        const BoneKey& aRest, const QMap<int, TimeKey*>& aPoses, QString* aError
    );

    static ChannelSpec channelSpecFor(int aChannel);
    static QString channelName(int aChannel);

private:
    void collectInfluenceTargetsRecursive(
        const TimeInfo& aTime, const BoneKey::Data& aRest, ObjectNode& aNode,
        QVector<ObjectNode*>& aTargets
    ) const;
    void updateCaches(
        Project& aProject, ObjectNode& aOwner, const TimeInfo& aTime,
        const BoneKey::Data& aRest, const QList<BoneKey::Cache*>& aTargets
    );
    void destroyCaches();
    void samplePoseRecursive(
        Bone2& aRest, Bone2& aPose, const TimeInfo& aTime
    ) const;
    void solveIk(PoseKey::Data& aPose, const BoneKey::Data& aRest, const TimeInfo& aTime) const;
    void applyCopyRotations(PoseKey::Data& aPose, const BoneKey::Data& aRest) const;
    bool applyRotateLimitsRecursive(const Bone2& aRest, Bone2& aPose) const;
    void applyRotateLimits(PoseKey::Data& aPose, const BoneKey::Data& aRest) const;
    QVector<const Bone2*> ikChainFor(const Bone2& aBone) const;
    bool copyRotationTargetIsValid(
        const Bone2& aBone, const Bone2& aTarget, const BoneKey::Data& aRest
    ) const;
    static const Bone2* findBoneIn(const BoneKey::Data& aRest, int aBoneId);
    static QString boneLabelIn(const BoneKey::Data& aRest, int aBoneId);
    bool hasBone(int aBoneId) const;
    void updateVariantSpec();
    void projectBoneDisplayState(const QList<Bone2*>& aTopBones, bool aParentHidden) const;
    void projectRestBoneDisplayState() const;
    void projectRestIkWeights(const TimeInfo& aTime) const;
    static bool sameTree(const QList<Bone2*>& aRest, const QList<Bone2*>& aPose);
    bool serializeBone(Serializer& aOut, const Bone2& aBone) const;
    bool deserializeBone(Deserializer& aIn, Bone2& aBone, int aBlockVersion);

    std::vector<RigVariant> mVariants;
    ChannelTrack mVariantSwitch;
    QVector<PosePreset> mPosePresets;
    std::map<int, std::unique_ptr<BoneChannels>> mChannels;
    QMap<int, BoneDisplayState> mBoneDisplay;
    // slot -> packed (boneId, channel), and the reverse lookup. Slot zero is the
    // rig-variant switch and never appears in these maps.
    QHash<int, quint64> mSlotKeys;
    QHash<quint64, int> mSlotLookup;
    int mNextSlot;
    int mBindFrame;
    int mAuthoringVariant;
    int mNextVariantId;
    mutable int mRuntimeVariant;
    int mCacheVariant;
    QList<BoneKey::Cache*> mCaches;
    QList<BoneKey::BindingCache> mBindingCaches;
    quint64 mRevision;
};

} // namespace core

#endif // CORE_SKELETON_H
