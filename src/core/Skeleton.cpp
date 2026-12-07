#include <algorithm>
#include <cfloat>
#include <cmath>
#include <QCoreApplication>
#include <QHash>
#include <QSet>
#include <QWriteLocker>

#include "core/Skeleton.h"
#include "core/Constant.h"
#include "core/ObjectNode.h"
#include "core/Project.h"
#include "core/PosePalette.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeLine.h"
#include "util/MathUtil.h"
#include "util/TreeUtil.h"

namespace core {

namespace {

// The one authored block layout: rest bones + per-bone channels + bind frame.
// Version 3 added translation/scale, 4 IK, 5 names, 6 rotation limits, 7 copy
// rotation and 8 pose presets, 9 named variants, 10 stable variant ids, 11
// IK pole targets and 12 stable-id bone visibility/lock state. Version 13 adds
// the per-effector IK/FK weight channel and its preset value. Versions 1 and 2 were in-tree intermediates and were never
// released; they are refused rather than guessed at.
constexpr int kSkeletonBlockVersion = Skeleton::kCurrentBlockVersion;
constexpr int kPosePresetVersion = 8;
constexpr int kRigVariantVersion = 9;
constexpr int kStableVariantIdVersion = 10;
constexpr int kBoneDisplayVersion = 12;
constexpr int kIkWeightVersion = 13;
constexpr int kMaxVariantId = 0xFFFFFF;

quint64 packSlotKey(int aBoneId, int aChannel) {
    return (quint64(quint32(aBoneId)) << 32) | quint32(aChannel);
}

ChannelSpec easedSpec(float aMin, float aMax, float aDefault) {
    ChannelSpec out;
    out.valid = true;
    out.graphable = true;
    out.interpolation = ChannelInterpolation::Eased;
    out.minValue = aMin;
    out.maxValue = aMax;
    out.defaultValue = aDefault;
    return out;
}

ChannelSpec variantSpec() {
    ChannelSpec out;
    out.valid = true;
    out.graphable = true;
    out.interpolation = ChannelInterpolation::Step;
    out.integral = true;
    out.minValue = 0.0f;
    out.maxValue = float(kMaxVariantId);
    out.defaultValue = 0.0f;
    return out;
}

bool containsBone(const Bone2& aRoot, const Bone2& aTarget) {
    if (&aRoot == &aTarget) {
        return true;
    }
    for (const Bone2* child : aRoot.children()) {
        if (containsBone(*child, aTarget)) {
            return true;
        }
    }
    return false;
}

float cross2(const QVector2D& aLhs, const QVector2D& aRhs) {
    return aLhs.x() * aRhs.y() - aLhs.y() * aRhs.x();
}

bool sameSubtree(const Bone2& aRest, const Bone2& aPose) {
    if (aRest.boneId() != aPose.boneId() || aPose.origin() != &aRest) {
        return false;
    }
    if (aRest.children().size() != aPose.children().size()) {
        return false;
    }
    for (int i = 0; i < int(aRest.children().size()); ++i) {
        if (!sameSubtree(**aRest.children().at(i), **aPose.children().at(i))) {
            return false;
        }
    }
    return true;
}

} // namespace

//-------------------------------------------------------------------------------------------------
Skeleton::BoneChannels::BoneChannels(int aBoneId): mBoneId(aBoneId), mTracks() {}

Skeleton::BoneChannels::~BoneChannels() = default;

Skeleton::BoneChannels::BoneChannels(BoneChannels&& aOther) noexcept:
    mBoneId(aOther.mBoneId), mTracks(std::move(aOther.mTracks)) {}

Skeleton::BoneChannels& Skeleton::BoneChannels::operator=(BoneChannels&& aOther) noexcept {
    if (this != &aOther) {
        mBoneId = aOther.mBoneId;
        mTracks = std::move(aOther.mTracks);
    }
    return *this;
}

ChannelTrack* Skeleton::BoneChannels::track(int aChannel) {
    if (aChannel < 0 || Channel_TERM <= aChannel) {
        return nullptr;
    }
    return mTracks.at(aChannel).get();
}

const ChannelTrack* Skeleton::BoneChannels::track(int aChannel) const {
    if (aChannel < 0 || Channel_TERM <= aChannel) {
        return nullptr;
    }
    return mTracks.at(aChannel).get();
}

void Skeleton::BoneChannels::removeTrack(int aChannel) {
    if (0 <= aChannel && aChannel < Channel_TERM) {
        mTracks.at(aChannel).reset();
    }
}

ChannelTrack& Skeleton::BoneChannels::ensureTrack(int aChannel, int aSlot) {
    XC_ASSERT(0 <= aChannel && aChannel < Channel_TERM);
    auto& track = mTracks.at(aChannel);
    if (!track) {
        // Bone channels are addressed by (boneId, channel), not by a
        // TimeKeyType component; the slot is the timeline key identity and the
        // spec travels with the track.
        track = std::make_unique<ChannelTrack>(
            TimeKeyType_Skeleton, aSlot, Skeleton::channelSpecFor(aChannel)
        );
    }
    return *track;
}

bool Skeleton::BoneChannels::isEmpty() const {
    for (const auto& track : mTracks) {
        if (track && !track->isEmpty()) {
            return false;
        }
    }
    return true;
}

bool Skeleton::BoneChannels::hasAuthoredData() const {
    for (const auto& track : mTracks) {
        if (track && track->hasAuthoredData()) {
            return true;
        }
    }
    return false;
}

float Skeleton::BoneChannels::sample(int aChannel, const TimeInfo& aTime) const {
    if (const ChannelTrack* t = track(aChannel)) {
        return t->sample(aTime);
    }
    return Skeleton::channelSpecFor(aChannel).defaultValue;
}

bool Skeleton::BoneChannels::serialize(Serializer& aOut) const {
    int count = 0;
    for (const auto& track : mTracks) {
        if (track && track->hasAuthoredData()) {
            ++count;
        }
    }
    aOut.write(count);
    for (int c = 0; c < Channel_TERM; ++c) {
        const ChannelTrack* track = mTracks.at(c).get();
        if (track && track->hasAuthoredData()) {
            aOut.write(c);
            if (!track->serialize(aOut)) {
                return false;
            }
        }
    }
    return aOut.checkStream();
}

bool Skeleton::BoneChannels::deserialize(Deserializer& aIn, Skeleton& aOwner) {
    int count = 0;
    aIn.read(count);
    if (count < 0 || Channel_TERM < count) {
        return aIn.errored(QStringLiteral("invalid bone channel count"));
    }
    for (int i = 0; i < count; ++i) {
        int channel = -1;
        aIn.read(channel);
        if (channel < 0 || Channel_TERM <= channel) {
            return aIn.errored(QStringLiteral("invalid bone channel"));
        }
        if (!aOwner.ensureTrack(mBoneId, channel).deserialize(aIn)) {
            return false;
        }
    }
    return aIn.checkStream();
}

//-------------------------------------------------------------------------------------------------
Skeleton::Skeleton():
    mVariants(), mVariantSwitch(TimeKeyType_Skeleton, kVariantSlot, variantSpec()),
    mPosePresets(), mChannels(), mSlotKeys(), mSlotLookup(), mNextSlot(kVariantSlot + 1),
    mBindFrame(0), mAuthoringVariant(0), mNextVariantId(2), mRuntimeVariant(0), mCacheVariant(-1),
    mCaches(), mBindingCaches(), mRevision(1) {
    mVariants.push_back(RigVariant(1, QStringLiteral("Base"), std::make_unique<BoneKey>()));
}

Skeleton::~Skeleton() { destroyCaches(); }

BoneKey& Skeleton::variantKey(int aIndex) {
    XC_ASSERT(0 <= aIndex && aIndex < variantCount());
    return *mVariants.at(aIndex).key;
}

const BoneKey& Skeleton::variantKey(int aIndex) const {
    XC_ASSERT(0 <= aIndex && aIndex < variantCount());
    return *mVariants.at(aIndex).key;
}

BoneKey& Skeleton::restKeyAt(const TimeInfo& aTime) {
    return variantKey(variantIndexAt(aTime));
}

const BoneKey& Skeleton::restKeyAt(const TimeInfo& aTime) const {
    return variantKey(variantIndexAt(aTime));
}

int Skeleton::variantId(int aIndex) const {
    return 0 <= aIndex && aIndex < variantCount() ? mVariants.at(aIndex).id : 0;
}

int Skeleton::variantIndexById(int aId) const {
    for (int i = 0; i < variantCount(); ++i) {
        if (mVariants.at(i).id == aId) {
            return i;
        }
    }
    return -1;
}

int Skeleton::allocateVariantId() {
    if (mNextVariantId > kMaxVariantId) {
        return 0;
    }
    return mNextVariantId++;
}

QString Skeleton::variantName(int aIndex) const {
    return 0 <= aIndex && aIndex < variantCount() ? mVariants.at(aIndex).name : QString();
}

QStringList Skeleton::variantNames() const {
    QStringList names;
    names.reserve(variantCount());
    for (const RigVariant& variant : mVariants) {
        names.push_back(variant.name);
    }
    return names;
}

bool Skeleton::setAuthoringVariant(int aIndex) {
    if (aIndex < 0 || variantCount() <= aIndex || aIndex == mAuthoringVariant) {
        return false;
    }
    mAuthoringVariant = aIndex;
    projectRestBoneDisplayState();
    touch();
    return true;
}

int Skeleton::variantIdAt(const TimeInfo& aTime) const {
    return int(std::lround(mVariantSwitch.sample(aTime)));
}

int Skeleton::variantIndexAt(const TimeInfo& aTime) const {
    const int index = variantIndexById(variantIdAt(aTime));
    return index >= 0 ? index : 0;
}

bool Skeleton::insertVariant(
    int aIndex, const QString& aName, const BoneKey::Data& aRest, int aId
) {
    const QString name = aName.trimmed();
    if (name.isEmpty() || 128 < name.size() || variantNames().contains(name)
        || variantCount() >= 256) {
        return false;
    }
    const int id = aId > 0 ? aId : allocateVariantId();
    if (id <= 0 || id > kMaxVariantId || variantIndexById(id) >= 0) {
        return false;
    }
    const int index = std::max(0, std::min(aIndex, int(mVariants.size())));
    auto key = std::make_unique<BoneKey>();
    key->data() = aRest;
    key->setFrame(mBindFrame);
    mVariants.insert(mVariants.begin() + index, RigVariant(id, name, std::move(key)));
    mNextVariantId = std::max(mNextVariantId, id + 1);
    if (index <= mAuthoringVariant) {
        ++mAuthoringVariant;
    }
    updateVariantSpec();
    projectRestBoneDisplayState();
    touch();
    return true;
}

bool Skeleton::removeVariant(int aIndex, BoneKey::Data* aRemoved) {
    if (aIndex <= 0 || variantCount() <= aIndex) {
        return false;
    }
    if (aRemoved) {
        *aRemoved = mVariants.at(aIndex).key->data();
    }
    mVariants.erase(mVariants.begin() + aIndex);
    if (aIndex < mAuthoringVariant) {
        --mAuthoringVariant;
    } else if (aIndex == mAuthoringVariant) {
        mAuthoringVariant = std::min(mAuthoringVariant, int(mVariants.size()) - 1);
    }
    mRuntimeVariant = std::min(mRuntimeVariant, int(mVariants.size()) - 1);
    updateVariantSpec();
    projectRestBoneDisplayState();
    touch();
    return true;
}

bool Skeleton::renameVariant(int aIndex, const QString& aName) {
    const QString name = aName.trimmed();
    if (aIndex < 0 || variantCount() <= aIndex || name.isEmpty() || 128 < name.size()) {
        return false;
    }
    for (int i = 0; i < variantCount(); ++i) {
        if (i != aIndex && mVariants.at(i).name == name) {
            return false;
        }
    }
    if (mVariants[aIndex].name == name) {
        return false;
    }
    mVariants[aIndex].name = name;
    touch();
    return true;
}

void Skeleton::updateVariantSpec() {
    mVariantSwitch.setSpec(variantSpec());
}

Skeleton::BoneDisplayState Skeleton::boneDisplayState(int aBoneId) const {
    return mBoneDisplay.value(aBoneId, BoneDisplayState());
}

QList<int> Skeleton::hiddenBoneIds() const {
    QList<int> ids;
    for (auto itr = mBoneDisplay.constBegin(); itr != mBoneDisplay.constEnd(); ++itr) {
        if (itr.value().hidden && hasBone(itr.key())) ids.push_back(itr.key());
    }
    return ids;
}

QList<int> Skeleton::lockedBoneIds() const {
    QList<int> ids;
    for (auto itr = mBoneDisplay.constBegin(); itr != mBoneDisplay.constEnd(); ++itr) {
        if (itr.value().locked && hasBone(itr.key())) ids.push_back(itr.key());
    }
    return ids;
}

QList<int> Skeleton::boneIds() const {
    QList<int> ids;
    QSet<int> seen;
    for (const RigVariant& variant : mVariants) {
        for (const Bone2* top : variant.key->data().topBones()) {
            for (Bone2::ConstIterator itr(top); itr.hasNext();) {
                const int id = itr.next()->boneId();
                if (!seen.contains(id)) {
                    seen.insert(id);
                    ids.push_back(id);
                }
            }
        }
    }
    return ids;
}

void Skeleton::setBoneDisplayState(int aBoneId, const BoneDisplayState& aState) {
    if (aBoneId <= 0 || !hasBone(aBoneId)) {
        return;
    }
    const BoneDisplayState previous = boneDisplayState(aBoneId);
    if (previous.hidden == aState.hidden && previous.locked == aState.locked) {
        return;
    }
    if (aState.hidden || aState.locked) {
        mBoneDisplay.insert(aBoneId, aState);
    } else {
        mBoneDisplay.remove(aBoneId);
    }
    projectRestBoneDisplayState();
    touch();
}

void Skeleton::projectBoneDisplayState(const QList<Bone2*>& aTopBones, bool aParentHidden) const {
    const auto walk = [&](Bone2& aBone, bool aHiddenByParent, auto&& aSelf) -> void {
        const BoneDisplayState state = boneDisplayState(aBone.boneId());
        const bool hidden = aHiddenByParent || state.hidden;
        aBone.setHidden(hidden);
        aBone.setLocked(state.locked);
        for (Bone2* child : aBone.children()) {
            aSelf(*child, hidden, aSelf);
        }
    };
    for (Bone2* top : aTopBones) {
        walk(*top, aParentHidden, walk);
    }
}

void Skeleton::projectRestBoneDisplayState() const {
    if (!mVariants.empty()) {
        projectBoneDisplayState(mVariants.at(mAuthoringVariant).key->data().topBones(), false);
    }
}

float Skeleton::ikWeight(int aEffectorBoneId, const TimeInfo& aTime) const {
    const BoneChannels* channelsForBone = channels(aEffectorBoneId);
    const ChannelTrack* track = channelsForBone
        ? channelsForBone->track(Channel_IkWeight) : nullptr;
    const float value = track ? track->sample(aTime) : 1.0f;
    return std::isfinite(value) ? std::max(0.0f, std::min(1.0f, value)) : 1.0f;
}

void Skeleton::projectRestIkWeights(const TimeInfo& aTime) const {
    for (Bone2* top : rest().topBones()) {
        for (Bone2::Iterator itr(top); itr.hasNext();) {
            Bone2* bone = itr.next();
            bone->setIkWeightRuntime(ikWeight(bone->boneId(), aTime));
        }
    }
}

void Skeleton::updateRestRuntimeState(const TimeInfo& aTime) const {
    projectRestBoneDisplayState();
    projectRestIkWeights(aTime);
}

ChannelSpec Skeleton::channelSpecFor(int aChannel) {
    switch (aChannel) {
    case Channel_Rotate:
        return easedSpec(Constant::rotateMin(), Constant::rotateMax(), 0.0f);
    case Channel_TranslateX:
    case Channel_TranslateY:
        return easedSpec(Constant::transMin(), Constant::transMax(), 0.0f);
    case Channel_ScaleX:
    case Channel_ScaleY:
        // One is the rest scale. Negative values are a legitimate mirror, and
        // the bounds are the ordinary scale rail, not a pose-specific rule.
        return easedSpec(Constant::scaleMin(), Constant::scaleMax(), 1.0f);
    case Channel_IkWeight:
        return easedSpec(0.0f, 1.0f, 1.0f);
    default:
        return ChannelSpec();
    }
}

QString Skeleton::channelName(int aChannel) {
    switch (aChannel) {
    case Channel_Rotate: return QStringLiteral("Rotation");
    case Channel_TranslateX: return QStringLiteral("Position X");
    case Channel_TranslateY: return QStringLiteral("Position Y");
    case Channel_ScaleX: return QStringLiteral("Scale X");
    case Channel_ScaleY: return QStringLiteral("Scale Y");
    case Channel_IkWeight: return QStringLiteral("IK Weight");
    default: return QString();
    }
}

const Bone2* Skeleton::findBoneIn(const BoneKey::Data& aRest, int aBoneId) {
    for (const Bone2* top : aRest.topBones()) {
        for (Bone2::ConstIterator itr(top); itr.hasNext();) {
            const Bone2* bone = itr.next();
            if (bone->boneId() == aBoneId) {
                return bone;
            }
        }
    }
    return nullptr;
}

bool Skeleton::hasBone(int aBoneId) const {
    for (const RigVariant& variant : mVariants) {
        if (findBoneIn(variant.key->data(), aBoneId)) {
            return true;
        }
    }
    return false;
}

Bone2* Skeleton::findBone(int aBoneId) const {
    return const_cast<Bone2*>(findBoneIn(rest(), aBoneId));
}

int Skeleton::boneCount() const {
    int count = 0;
    for (const Bone2* top : rest().topBones()) {
        for (Bone2::ConstIterator itr(top); itr.hasNext();) {
            itr.next();
            ++count;
        }
    }
    return count;
}

bool Skeleton::isEmpty() const {
    // A channel whose bone is gone has no consumer and is not content: an
    // empty rest tree with only orphans is an empty rig (the save skips them).
    for (const RigVariant& variant : mVariants) {
        if (!variant.key->data().topBones().isEmpty()) {
            return false;
        }
    }
    return authoredTrackCount() == 0 && !mVariantSwitch.hasAuthoredData();
}

Skeleton::BoneChannels* Skeleton::channels(int aBoneId) {
    auto itr = mChannels.find(aBoneId);
    return itr == mChannels.end() ? nullptr : itr->second.get();
}

const Skeleton::BoneChannels* Skeleton::channels(int aBoneId) const {
    auto itr = mChannels.find(aBoneId);
    return itr == mChannels.end() ? nullptr : itr->second.get();
}

Skeleton::BoneChannels& Skeleton::ensureChannels(int aBoneId) {
    auto& slot = mChannels[aBoneId];
    if (!slot) {
        slot = std::make_unique<BoneChannels>(aBoneId);
    }
    return *slot;
}

void Skeleton::removeChannels(int aBoneId) {
    mChannels.erase(aBoneId);
    for (auto itr = mSlotKeys.begin(); itr != mSlotKeys.end();) {
        if (int(itr.value() >> 32) == aBoneId) {
            mSlotLookup.remove(itr.value());
            itr = mSlotKeys.erase(itr);
        } else {
            ++itr;
        }
    }
    touch();
}

void Skeleton::removeTrack(int aBoneId, int aChannel) {
    const quint64 key = packSlotKey(aBoneId, aChannel);
    const auto slotItr = mSlotLookup.find(key);
    if (slotItr != mSlotLookup.end()) {
        mSlotKeys.remove(slotItr.value());
        mSlotLookup.remove(key);
    }
    const auto channelsItr = mChannels.find(aBoneId);
    if (channelsItr == mChannels.end()) {
        return;
    }
    channelsItr->second->removeTrack(aChannel);
    if (!channelsItr->second->hasAuthoredData()) {
        mChannels.erase(channelsItr);
    }
    touch();
}

int Skeleton::slotFor(int aBoneId, int aChannel) const {
    const auto itr = mSlotLookup.find(packSlotKey(aBoneId, aChannel));
    return itr == mSlotLookup.end() ? -1 : itr.value();
}

int Skeleton::ensureSlot(int aBoneId, int aChannel) {
    const quint64 key = packSlotKey(aBoneId, aChannel);
    auto itr = mSlotLookup.find(key);
    if (itr != mSlotLookup.end()) {
        return itr.value();
    }
    const int slot = mNextSlot++;
    mSlotKeys.insert(slot, key);
    mSlotLookup.insert(key, slot);
    return slot;
}

ChannelTrack& Skeleton::ensureTrack(int aBoneId, int aChannel) {
    const int slot = ensureSlot(aBoneId, aChannel);
    return ensureChannels(aBoneId).ensureTrack(aChannel, slot);
}

ChannelTrack* Skeleton::trackAtSlot(int aSlot) {
    if (aSlot == kVariantSlot) {
        return &mVariantSwitch;
    }
    const auto itr = mSlotKeys.find(aSlot);
    if (itr == mSlotKeys.end()) {
        return nullptr;
    }
    const int boneId = int(itr.value() >> 32);
    const int channel = int(itr.value() & 0xffffffffu);
    if (BoneChannels* channels = this->channels(boneId)) {
        return channels->track(channel);
    }
    return nullptr;
}

const ChannelTrack* Skeleton::trackAtSlot(int aSlot) const {
    if (aSlot == kVariantSlot) {
        return &mVariantSwitch;
    }
    const auto itr = mSlotKeys.find(aSlot);
    if (itr == mSlotKeys.end()) {
        return nullptr;
    }
    const int boneId = int(itr.value() >> 32);
    const int channel = int(itr.value() & 0xffffffffu);
    if (const BoneChannels* channels = this->channels(boneId)) {
        return channels->track(channel);
    }
    return nullptr;
}

int Skeleton::slotBoneId(int aSlot) const {
    if (aSlot == kVariantSlot) {
        return 0;
    }
    const auto itr = mSlotKeys.find(aSlot);
    return itr == mSlotKeys.end() ? -1 : int(itr.value() >> 32);
}

int Skeleton::slotChannel(int aSlot) const {
    if (aSlot == kVariantSlot) {
        return Channel_TERM;
    }
    const auto itr = mSlotKeys.find(aSlot);
    return itr == mSlotKeys.end() ? -1 : int(itr.value() & 0xffffffffu);
}

QString Skeleton::boneLabelIn(const BoneKey::Data& aRest, int aBoneId) {
    const Bone2* bone = findBoneIn(aRest, aBoneId);
    if (!bone) {
        return QString();
    }
    if (!bone->name().isEmpty()) {
        return bone->name();
    }
    int index = 0;
    for (const Bone2* top : aRest.topBones()) {
        for (Bone2::ConstIterator itr(top); itr.hasNext();) {
            if (itr.next() == bone) {
                return QCoreApplication::translate("core::Skeleton", "Bone %1").arg(index + 1);
            }
            ++index;
        }
    }
    return QString();
}

QString Skeleton::boneLabel(int aBoneId) const {
    return boneLabelIn(rest(), aBoneId);
}

QString Skeleton::slotLabel(int aSlot) const {
    if (aSlot == kVariantSlot) {
        return QCoreApplication::translate("core::Skeleton", "Rig Variant");
    }
    const int boneId = slotBoneId(aSlot);
    const int channel = slotChannel(aSlot);
    if (boneId < 0 || channel < 0) {
        return QString();
    }
    QString label;
    for (const RigVariant& variant : mVariants) {
        label = boneLabelIn(variant.key->data(), boneId);
        if (!label.isEmpty()) {
            break;
        }
    }
    if (label.isEmpty()) {
        return QString();
    }
    return QCoreApplication::translate("core::Skeleton", "%1 %2")
        .arg(label, channelName(channel));
}

QVector<int> Skeleton::authoredSlots() const {
    // Never name a local `slots`: Qt's macro eats the declaration.
    QVector<int> authored;
    if (mVariantSwitch.hasAuthoredData()) {
        authored.push_back(kVariantSlot);
    }
    for (auto itr = mSlotKeys.constBegin(); itr != mSlotKeys.constEnd(); ++itr) {
        const int boneId = int(itr.value() >> 32);
        const int channel = int(itr.value() & 0xffffffffu);
        if (!hasBone(boneId)) {
            continue;
        }
        const auto* channels = this->channels(boneId);
        const ChannelTrack* track = channels ? channels->track(channel) : nullptr;
        if (track && track->hasAuthoredData()) {
            authored.push_back(itr.key());
        }
    }
    std::sort(authored.begin(), authored.end());
    return authored;
}

int Skeleton::animatedBoneCount() const {
    int count = 0;
    for (const auto& channels : mChannels) {
        if (channels.second && channels.second->hasAuthoredData() && hasBone(channels.first)) {
            ++count;
        }
    }
    return count;
}

int Skeleton::authoredTrackCount() const {
    int count = 0;
    for (const auto& channels : mChannels) {
        if (!channels.second || !hasBone(channels.first)) {
            continue;
        }
        for (int c = 0; c < Channel_TERM; ++c) {
            const ChannelTrack* track = channels.second->track(c);
            if (track && track->hasAuthoredData()) {
                ++count;
            }
        }
    }
    return count;
}

Skeleton::PosePreset Skeleton::capturePosePreset(const QString& aName, const TimeInfo& aTime) const {
    PosePreset preset;
    preset.name = aName;
    PoseKey::Data pose;
    samplePose(aTime, pose);
    for (const Bone2* top : pose.topBones()) {
        for (Bone2::ConstIterator itr(top); itr.hasNext();) {
            const Bone2* bone = itr.next();
            PoseValue value;
            value.rotate = bone->rotate();
            value.translate = bone->translate();
            value.scale = bone->scale();
            value.ikWeight = bone->ikWeightRuntime();
            preset.bones.insert(bone->boneId(), value);
        }
    }
    return preset;
}

int Skeleton::posePresetIndex(const QString& aName) const {
    for (int i = 0; i < mPosePresets.size(); ++i) {
        if (mPosePresets.at(i).name == aName) {
            return i;
        }
    }
    return -1;
}

bool Skeleton::addPosePreset(const PosePreset& aPreset) {
    if (aPreset.name.isEmpty() || posePresetIndex(aPreset.name) >= 0) {
        return false;
    }
    mPosePresets.push_back(aPreset);
    touch();
    return true;
}

bool Skeleton::insertPosePreset(int aIndex, const PosePreset& aPreset) {
    if (aPreset.name.isEmpty() || posePresetIndex(aPreset.name) >= 0) {
        return false;
    }
    const int index = std::max(0, std::min(aIndex, int(mPosePresets.size())));
    mPosePresets.insert(index, aPreset);
    touch();
    return true;
}

bool Skeleton::replacePosePreset(int aIndex, const PosePreset& aPreset) {
    if (aIndex < 0 || aIndex >= mPosePresets.size() || aPreset.name.isEmpty()) {
        return false;
    }
    const int existing = posePresetIndex(aPreset.name);
    if (existing >= 0 && existing != aIndex) {
        return false;
    }
    mPosePresets[aIndex] = aPreset;
    touch();
    return true;
}

bool Skeleton::removePosePreset(int aIndex) {
    if (aIndex < 0 || aIndex >= mPosePresets.size()) {
        return false;
    }
    mPosePresets.removeAt(aIndex);
    touch();
    return true;
}

bool Skeleton::sameTree(const QList<Bone2*>& aRest, const QList<Bone2*>& aPose) {
    if (aRest.size() != aPose.size()) {
        return false;
    }
    for (int i = 0; i < aRest.size(); ++i) {
        const Bone2* rest = aRest.at(i);
        const Bone2* pose = aPose.at(i);
        if (!rest || !pose || !sameSubtree(*rest, *pose)) {
            return false;
        }
    }
    return true;
}

void Skeleton::samplePoseRecursive(Bone2& aRest, Bone2& aPose, const TimeInfo& aTime) const {
    const BoneChannels* channelsForBone = channels(aRest.boneId());
    const auto sample = [&](int aChannel, float aFallback) {
        const ChannelTrack* track = channelsForBone ? channelsForBone->track(aChannel) : nullptr;
        return track ? track->sample(aTime) : aFallback;
    };
    // A legacy rest key can carry a nonzero rotate at its own frame. It is the
    // rest offset, so an unauthored channel must reproduce it rather than snap
    // the bone back to zero. The hard limit clamps the FK value here, before the
    // pose tree's world transforms are updated.
    float rotate = sample(Channel_Rotate, aRest.rotate());
    if (aRest.hasRotateLimit()) {
        rotate = std::max(aRest.rotateLimitMin(), std::min(aRest.rotateLimitMax(), rotate));
    }
    aPose.setRotate(rotate);
    aPose.setTranslate(QVector2D(
        sample(Channel_TranslateX, 0.0f), sample(Channel_TranslateY, 0.0f)
    ));
    // An unauthored scale is the rest scale (one); a legacy rest bone has none,
    // so this is always the identity fallback.
    aPose.setScale(QVector2D(
        sample(Channel_ScaleX, aRest.scale().x()), sample(Channel_ScaleY, aRest.scale().y())
    ));
    aPose.setIkWeightRuntime(ikWeight(aRest.boneId(), aTime));

    XC_ASSERT(aRest.children().size() == aPose.children().size());
    for (int i = 0; i < int(aRest.children().size()); ++i) {
        samplePoseRecursive(**aRest.children().at(i), **aPose.children().at(i), aTime);
    }
}

void Skeleton::samplePose(const TimeInfo& aTime, PoseKey::Data& aPose) const {
    mRuntimeVariant = variantIndexAt(aTime);
    const BoneKey::Data& activeRest = variantKey(mRuntimeVariant).data();
    if (!sameTree(activeRest.topBones(), aPose.topBones())) {
        aPose.createBonesBy(variantKey(mRuntimeVariant));
    }
    XC_ASSERT(sameTree(activeRest.topBones(), aPose.topBones()));
    projectBoneDisplayState(aPose.topBones(), false);

    for (int i = 0; i < activeRest.topBones().size(); ++i) {
        samplePoseRecursive(*activeRest.topBones().at(i), *aPose.topBones().at(i), aTime);
    }
    for (Bone2* top : aPose.topBones()) {
        top->updateWorldTransform();
    }
    solveIk(aPose, activeRest, aTime);
    applyCopyRotations(aPose, activeRest);
    applyRotateLimits(aPose, activeRest);
}

void Skeleton::applyCopyRotations(PoseKey::Data& aPose, const BoneKey::Data& aRest) const {
    // Pairs, in tree pre-order. The pose bone of every id is mapped once; a pass
    // then reads the target's CURRENT world angle, so three passes settle a
    // chain of follows (an acyclic graph - cycles are refused at authoring).
    QHash<int, Bone2*> poseBones;
    QVector<QPair<const Bone2*, Bone2*>> constraints;
    const auto walk = [&](const Bone2& aRest, Bone2& aPoseBone, auto&& aSelf) -> void {
        poseBones.insert(aPoseBone.boneId(), &aPoseBone);
        if (aRest.hasCopyRotation()) {
            constraints.push_back({&aRest, &aPoseBone});
        }
        const int count = int(aRest.children().size());
        for (int i = 0; i < count; ++i) {
            aSelf(**aRest.children().at(i), **aPoseBone.children().at(i), aSelf);
        }
    };
    for (int i = 0; i < aRest.topBones().size(); ++i) {
        walk(*aRest.topBones().at(i), *aPose.topBones().at(i), walk);
    }
    if (constraints.isEmpty()) {
        return;
    }

    // The weight blends from the bone's own FK value (its sampled channel), not
    // from the previous pass's result. Otherwise three convergence passes would
    // turn a 0.5 weight into 0.875 of the target.
    QHash<int, float> fkRotations;
    for (const auto& pair : constraints) {
        fkRotations.insert(pair.first->boneId(), pair.second->rotate());
    }

    constexpr int kPasses = 3;
    for (int pass = 0; pass < kPasses; ++pass) {
        bool changed = false;
        for (const auto& pair : constraints) {
            const Bone2& rest = *pair.first;
            Bone2* bone = pair.second;
            const Bone2* targetRest = findBoneIn(aRest, rest.copyRotationTargetBoneId());
            if (!targetRest || !copyRotationTargetIsValid(rest, *targetRest, aRest)) {
                continue;
            }
            const Bone2* target = poseBones.value(targetRest->boneId(), nullptr);
            if (!target) {
                continue;
            }
            const float fkRotation = fkRotations.value(rest.boneId(), bone->rotate());
            const float parentAngle = bone->parent() ? bone->parent()->worldAngle() : 0.0f;
            const float desiredLocal =
                target->worldAngle() + rest.copyRotationOffset() - parentAngle - bone->localAngle();
            const float delta = util::MathUtil::getAngleDifferenceRad(fkRotation, desiredLocal);
            const float next = fkRotation + rest.copyRotationWeight() * delta;
            if (std::abs(util::MathUtil::getAngleDifferenceRad(bone->rotate(), next)) < 1.0e-6f) {
                continue;
            }
            bone->setRotate(next);
            bone->updateWorldTransform();
            changed = true;
        }
        if (!changed) {
            break;
        }
    }
}

bool Skeleton::applyRotateLimitsRecursive(const Bone2& aRest, Bone2& aPose) const {
    bool changed = false;
    if (aRest.hasRotateLimit()) {
        const float clamped = std::max(
            aRest.rotateLimitMin(), std::min(aRest.rotateLimitMax(), aPose.rotate())
        );
        if (clamped != aPose.rotate()) {
            aPose.setRotate(clamped);
            changed = true;
        }
    }
    const int count = int(aRest.children().size());
    for (int i = 0; i < count; ++i) {
        changed = applyRotateLimitsRecursive(**aRest.children().at(i), **aPose.children().at(i))
            || changed;
    }
    return changed;
}

void Skeleton::applyRotateLimits(PoseKey::Data& aPose, const BoneKey::Data& aRest) const {
    // A limit is a hard stop AFTER the solve: a chain that would need to bend
    // past it misses the target, which is the honest result of the constraint.
    bool changed = false;
    for (int i = 0; i < aRest.topBones().size(); ++i) {
        changed = applyRotateLimitsRecursive(
            *aRest.topBones().at(i), *aPose.topBones().at(i)
        ) || changed;
    }
    if (changed) {
        for (Bone2* top : aPose.topBones()) {
            top->updateWorldTransform();
        }
    }
}

QVector<const Bone2*> Skeleton::ikChain(const Bone2& aBone) const {
    return ikChainFor(aBone);
}

QVector<const Bone2*> Skeleton::ikChainFor(const Bone2& aBone) const {
    QVector<const Bone2*> chain;
    if (!aBone.hasIkConstraint()) {
        return chain;
    }
    const int length = aBone.ikChainLength();
    for (const Bone2* bone = &aBone; bone && chain.size() < length; bone = bone->parent()) {
        chain.push_front(bone);
    }
    return chain;
}

bool Skeleton::ikTargetIsValid(const Bone2& aEffector, const Bone2& aTarget) const {
    return ikTargetIsValid(aEffector, aTarget, aEffector.ikChainLength());
}

bool Skeleton::ikTargetIsValid(const Bone2& aEffector, const Bone2& aTarget, int aChainLength) const {
    if (&aEffector == &aTarget) {
        return false;
    }
    // A descendant moves with the effector: the solve would chase its own
    // target. A chain member is moved by the solve too (the ancestors above it
    // rotate the whole chain), so it is not a fixed target either.
    if (containsBone(aEffector, aTarget)) {
        return false;
    }
    const Bone2* bone = &aEffector;
    for (int i = 0; i < aChainLength && bone; ++i, bone = bone->parent()) {
        if (bone == &aTarget) {
            return false;
        }
    }
    return true;
}

bool Skeleton::ikPoleTargetIsValid(const Bone2& aEffector, const Bone2& aPole) const {
    return aPole.boneId() != aEffector.ikTargetBoneId() && ikTargetIsValid(aEffector, aPole);
}

bool Skeleton::copyRotationTargetIsValid(const Bone2& aBone, const Bone2& aTarget) const {
    return copyRotationTargetIsValid(aBone, aTarget, rest());
}

bool Skeleton::copyRotationTargetIsValid(
    const Bone2& aBone, const Bone2& aTarget, const BoneKey::Data& aRest
) const {
    if (&aBone == &aTarget || containsBone(aBone, aTarget)) {
        return false;
    }
    // Follow the target's own copy links: reaching the bone would be a cycle.
    QSet<int> seen;
    const Bone2* bone = &aTarget;
    while (bone) {
        if (bone == &aBone) {
            return false;
        }
        if (seen.contains(bone->boneId())) {
            // A cycle anywhere in the target's own follow chain cannot settle;
            // it is never a valid target.
            return false;
        }
        seen.insert(bone->boneId());
        bone = bone->hasCopyRotation()
            ? const_cast<Bone2*>(findBoneIn(aRest, bone->copyRotationTargetBoneId()))
            : nullptr;
    }
    return true;
}

bool Skeleton::reparentTargetIsValid(const Bone2& aBone, const Bone2* aParent) const {
    return !aParent || (&aBone != aParent && !containsBone(aBone, *aParent));
}

const Bone2* Skeleton::ikEffectorFor(int aBoneId) const {
    const Bone2* bone = findBone(aBoneId);
    if (!bone) {
        return nullptr;
    }
    const auto walk = [&](const Bone2& aRoot, auto&& aSelf) -> const Bone2* {
        if (aRoot.hasIkConstraint() && aRoot.ikTargetBoneId() > 0) {
            for (const Bone2* chainBone : ikChain(aRoot)) {
                if (chainBone->boneId() == aBoneId) {
                    return &aRoot;
                }
            }
        }
        for (const Bone2* child : aRoot.children()) {
            if (const Bone2* found = aSelf(*child, aSelf)) {
                return found;
            }
        }
        return nullptr;
    };
    return walk(*bone, walk);
}

const Bone2* Skeleton::ikEffectorFor(int aBoneId, const TimeInfo& aTime) const {
    const Bone2* bone = findBone(aBoneId);
    if (!bone) {
        return nullptr;
    }
    const auto walk = [&](const Bone2& aRoot, auto&& aSelf) -> const Bone2* {
        if (aRoot.hasIkConstraint() && aRoot.ikTargetBoneId() > 0
            && ikWeight(aRoot.boneId(), aTime) > 1.0e-5f) {
            for (const Bone2* chainBone : ikChain(aRoot)) {
                if (chainBone->boneId() == aBoneId) {
                    return &aRoot;
                }
            }
        }
        for (const Bone2* child : aRoot.children()) {
            if (const Bone2* found = aSelf(*child, aSelf)) {
                return found;
            }
        }
        return nullptr;
    };
    return walk(*bone, walk);
}

bool Skeleton::isIkDriven(int aBoneId) const {
    if (aBoneId <= 0) {
        return false;
    }
    for (const Bone2* top : rest().topBones()) {
        for (Bone2::ConstIterator itr(top); itr.hasNext();) {
            const Bone2* bone = itr.next();
            if (!bone->hasIkConstraint()) {
                continue;
            }
            for (const Bone2* chainBone : ikChain(*bone)) {
                if (chainBone->boneId() == aBoneId) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool Skeleton::isIkDriven(int aBoneId, const TimeInfo& aTime) const {
    if (aBoneId <= 0) {
        return false;
    }
    for (const Bone2* top : rest().topBones()) {
        for (Bone2::ConstIterator itr(top); itr.hasNext();) {
            const Bone2* bone = itr.next();
            if (!bone->hasIkConstraint() || ikWeight(bone->boneId(), aTime) <= 1.0e-5f) {
                continue;
            }
            for (const Bone2* chainBone : ikChain(*bone)) {
                if (chainBone->boneId() == aBoneId) {
                    return true;
                }
            }
        }
    }
    return false;
}

void Skeleton::solveIk(PoseKey::Data& aPose, const BoneKey::Data& aRest, const TimeInfo& aTime) const {
    // The rest and pose trees have the same shape (samplePose asserted it), so
    // one walk pairs them and records the pose bone of every id.
    QHash<int, Bone2*> poseBones;
    QVector<QPair<const Bone2*, Bone2*>> constraints;
    const auto walk = [&](const Bone2& aRest, Bone2& aPoseBone, auto&& aSelf) -> void {
        poseBones.insert(aPoseBone.boneId(), &aPoseBone);
        if (aRest.hasIkConstraint()) {
            constraints.push_back({&aRest, &aPoseBone});
        }
        const int count = int(aRest.children().size());
        for (int i = 0; i < count; ++i) {
            aSelf(**aRest.children().at(i), **aPoseBone.children().at(i), aSelf);
        }
    };
    for (int i = 0; i < aRest.topBones().size(); ++i) {
        walk(*aRest.topBones().at(i), *aPose.topBones().at(i), walk);
    }
    if (constraints.isEmpty()) {
        return;
    }

    constexpr int kIterations = 32;
    constexpr float kReachSquared = 0.001f * 0.001f;

    for (const auto& pair : constraints) {
        const Bone2& rest = *pair.first;
        Bone2* effector = pair.second;
        const float weight = ikWeight(rest.boneId(), aTime);
        if (weight <= 1.0e-5f) {
            continue;
        }
        const Bone2* targetRest = findBoneIn(aRest, rest.ikTargetBoneId());
        if (!targetRest || !ikTargetIsValid(rest, *targetRest)) {
            continue;
        }
        Bone2* target = poseBones.value(targetRest->boneId(), nullptr);
        if (!target) {
            continue;
        }
        Bone2* pole = nullptr;
        if (rest.hasIkPoleTarget()) {
            const Bone2* poleRest = findBoneIn(aRest, rest.ikPoleTargetBoneId());
            if (poleRest && ikPoleTargetIsValid(rest, *poleRest)) {
                pole = poseBones.value(poleRest->boneId(), nullptr);
            }
        }

        const int length = int(ikChainFor(rest).size());
        QVector<Bone2*> chain;
        for (Bone2* bone = effector; bone && int(chain.size()) < length; bone = bone->parent()) {
            chain.push_front(bone);
        }

        // The base joint and the rotatable segments. A parentless root is the
        // BASE, not a segment: its own tail does not move when it rotates, only
        // its children do. A one-segment chain is still a real constraint: it
        // aims the bone's tail at the target.
        QVector<Bone2*> segments;
        QVector2D base;
        for (Bone2* bone : chain) {
            if (!bone->parent()) {
                base = bone->worldPos();
                continue;
            }
            if (segments.isEmpty()) {
                base = bone->parent()->worldPos();
            }
            segments.push_back(bone);
        }
        if (segments.isEmpty()) {
            continue;
        }

        QVector<QVector2D> joints;
        QVector<float> lengths;
        joints.push_back(base);
        for (Bone2* bone : segments) {
            joints.push_back(bone->worldPos());
        }
        const int n = int(segments.size());
        lengths.reserve(n);
        for (int i = 0; i < n; ++i) {
            lengths.push_back((joints.at(i + 1) - joints.at(i)).length());
        }

        // FABRIK on the joints: a backward pass pins the end on the target, a
        // forward pass pins the base, and the segment lengths are exact after
        // each. An unreachable target straightens the chain toward it (the
        // closest pose), which a joint-angle solver only asymptotes to.
        const QVector2D targetPos = target->worldPos();
        QVector2D bendAxis;
        float poleSide = 0.0f;
        if (pole && n >= 2) {
            bendAxis = targetPos - base;
            poleSide = cross2(bendAxis, pole->worldPos() - base);
            const float axisLength = bendAxis.length();
            if (axisLength > Constant::dividable() && std::abs(poleSide) > 1.0e-6f) {
                bool straight = true;
                for (int i = 1; i < n; ++i) {
                    if (std::abs(cross2(bendAxis, joints.at(i) - base)) > 1.0e-4f) {
                        straight = false;
                        break;
                    }
                }
                if (straight) {
                    const QVector2D dir = bendAxis / axisLength;
                    const QVector2D normal(-dir.y(), dir.x());
                    const float sign = poleSide < 0.0f ? -1.0f : 1.0f;
                    float shortest = FLT_MAX;
                    for (float len : lengths) {
                        shortest = std::min(shortest, len);
                    }
                    for (int i = 1; i < n; ++i) {
                        const float amount = std::sin(3.14159265358979323846f * i / n);
                        joints[i] += normal * (sign * shortest * 0.25f * amount);
                    }
                }
            } else {
                pole = nullptr;
            }
        }

        for (int iter = 0; iter < kIterations; ++iter) {
            if ((joints.at(n) - targetPos).lengthSquared() <= kReachSquared) {
                break;
            }
            joints[n] = targetPos;
            for (int i = n - 1; i >= 0; --i) {
                const QVector2D dir = joints.at(i) - joints.at(i + 1);
                const float len = dir.length();
                joints[i] = len < Constant::dividable()
                    ? joints.at(i + 1)
                    : joints.at(i + 1) + dir * (lengths.at(i) / len);
            }
            joints[0] = base;
            for (int i = 0; i < n; ++i) {
                const QVector2D dir = joints.at(i + 1) - joints.at(i);
                const float len = dir.length();
                joints[i + 1] = len < Constant::dividable()
                    ? joints.at(i)
                    : joints.at(i) + dir * (lengths.at(i) / len);
            }
        }

        if (pole && n >= 2) {
            const QVector2D dir = bendAxis.normalized();
            for (int i = 1; i < n; ++i) {
                const float jointSide = cross2(bendAxis, joints.at(i) - base);
                if (jointSide * poleSide < 0.0f) {
                    const QVector2D offset = joints.at(i) - base;
                    const QVector2D projected = dir * QVector2D::dotProduct(offset, dir);
                    joints[i] = base + (projected * 2.0f - offset);
                }
            }
        }

        // Full IK keeps the historical vector-delta path byte-for-byte. A
        // partial weight blends each segment's WORLD angle from its FK value to
        // FABRIK's solved value, then derives the local channel under the actual
        // (already blended) parent. Weight zero is skipped above and is exact FK.
        if (weight >= 1.0f - 1.0e-6f) {
            for (int i = 0; i < n; ++i) {
                Bone2* bone = segments.at(i);
                const QVector2D head = bone->parent() ? bone->parent()->worldPos() : bone->worldPos();
                const QVector2D current = bone->worldPos() - head;
                const QVector2D desired = joints.at(i + 1) - head;
                if (current.lengthSquared() <= Constant::dividable() * Constant::dividable()
                    || desired.lengthSquared() <= Constant::dividable() * Constant::dividable()) {
                    continue;
                }
                const float delta = util::MathUtil::getAngleDifferenceRad(current, desired);
                if (std::abs(delta) < 1.0e-6f) {
                    continue;
                }
                bone->setRotate(bone->rotate() + delta);
                bone->updateWorldTransform();
            }
        } else {
            float fkParentAngle = segments.first()->parent()
                ? segments.first()->parent()->worldAngle() : 0.0f;
            float actualParentAngle = fkParentAngle;
            for (int i = 0; i < n; ++i) {
                Bone2* bone = segments.at(i);
                const float fkWorldAngle = fkParentAngle + bone->localAngle() + bone->rotate();
                const QVector2D desired = joints.at(i + 1) - joints.at(i);
                float blendedWorldAngle = bone->worldAngle();
                if (desired.lengthSquared() > Constant::dividable() * Constant::dividable()) {
                    const float solvedWorldAngle = std::atan2(desired.y(), desired.x());
                    blendedWorldAngle = fkWorldAngle + weight
                        * util::MathUtil::getAngleDifferenceRad(fkWorldAngle, solvedWorldAngle);
                    bone->setRotate(blendedWorldAngle - actualParentAngle - bone->localAngle());
                    bone->updateWorldTransform();
                }
                fkParentAngle = fkWorldAngle;
                actualParentAngle = blendedWorldAngle;
            }
        }
    }
}

//-------------------------------------------------------------------------------------------------
void Skeleton::destroyCaches() {
    qDeleteAll(mCaches);
    mCaches.clear();
    mBindingCaches.clear();
}

BoneKey::Cache* Skeleton::findCache(const ObjectNode& aNode) const {
    for (BoneKey::Cache* cache : mCaches) {
        if (cache && cache->node() == &aNode) {
            return cache;
        }
    }
    return nullptr;
}

void Skeleton::collectInfluenceTargetsRecursive(
    const TimeInfo& aTime, const BoneKey::Data& aRest, ObjectNode& aNode,
    QVector<ObjectNode*>& aTargets
) const {
    bool useMe = true;

    const LayerMesh* mesh = TimeKeyBlender::getAreaMesh(aNode, aTime);
    if (!mesh) {
        useMe = false;
    }

    // A nested Skeleton is a separate deformation domain. A legacy BoneKey does
    // the same job for an old file. Neither lets this rig reach through it.
    if (aNode.timeLine()) {
        const Skeleton* nested = aNode.timeLine()->skeleton();
        // An EMPTY skeleton is a tool state, not a rig boundary: entering the
        // bone tool on a child layer must not cut the parent rig off before the
        // first bone exists.
        if (nested && nested != this && !nested->isEmpty()) {
            return;
        }
        if (TimeKeyBlender::getAreaBone(aNode, aTime)) {
            return;
        }
    }

    // A rigid binding is not envelope-influenced; it travels with its bone and
    // its subtree is outside this map.
    if (aRest.isBinding(aNode)) {
        return;
    }

    if (useMe) {
        aTargets.push_back(&aNode);
    }
    for (auto child : aNode.children()) {
        collectInfluenceTargetsRecursive(aTime, aRest, *child, aTargets);
    }
}

void Skeleton::collectInfluenceTargets(
    const TimeInfo& aTime, ObjectNode& aOwner, QVector<ObjectNode*>& aTargets
) const {
    collectInfluenceTargets(variantIndexAt(aTime), aTime, aOwner, aTargets);
}

void Skeleton::collectInfluenceTargets(
    int aVariantIndex, const TimeInfo& aTime, ObjectNode& aOwner,
    QVector<ObjectNode*>& aTargets
) const {
    aTargets.clear();
    const int index = std::max(0, std::min(variantCount() - 1, aVariantIndex));
    collectInfluenceTargetsRecursive(aTime, variantKey(index).data(), aOwner, aTargets);
}

void Skeleton::updateCaches(
    Project& aProject, ObjectNode& aOwner, const TimeInfo& aTime,
    const BoneKey::Data& aRest, const QList<BoneKey::Cache*>& aTargets
) {
    // The bind field is built against the rig's bind frame, not the playhead.
    TimeInfo bindTime = aTime;
    bindTime.frame = Frame(mBindFrame);

    QWriteLocker lock(&aProject.objectTree().timeCacheLock().working);

    // A rig with NO influence target can still have RIGID BINDINGS (a socketed
    // prop is a binding outside the rig's subtree): the binding caches below must
    // rebuild even when the influence list is empty, so this loop is conditional
    // and the early return is gone.
    for (BoneKey::Cache* cache : aTargets) {
        XC_PTR_ASSERT(cache->node());
        ObjectNode& node = *cache->node();

        const LayerMesh* mesh = TimeKeyBlender::getAreaMesh(node, bindTime);
        if (!mesh) {
            continue;
        }
        cache->setFrameSign(mesh->frameSign());
        if (mesh->vertexCount() <= 0) {
            continue;
        }

        cache->setInnerMatrix(TimeKeyBlender::getRelativeMatrix(node, bindTime, &aOwner));
        const QMatrix4x4 mapMtx =
            TimeKeyBlender::getInfluenceMapMatrix(cache->innerMatrix(), node, bindTime);

        BoneInfluenceMap& map = cache->influence();
        map.allocate(mesh->vertexCount(), false);

        const SkinWeights::NodeWeights* baked = aOwner.skinWeights().find(node);
        map.writeAsync(aProject, aRest.topBones(), mapMtx, *mesh, baked);
    }

#ifndef UNUSE_PARALLEL
    if (!aTargets.isEmpty()) {
        aProject.paralleler().wakeAll();
    }
#endif

    mBindingCaches.clear();
    for (const Bone2* top : aRest.topBones()) {
        for (Bone2::ConstIterator itr(top); itr.hasNext();) {
            const Bone2* bone = itr.next();
            for (ObjectNode* node : bone->bindingNodes()) {
                BoneKey::BindingCache bc;
                bc.node = node;
                bc.boneIndex = PosePalette::getBoneIndex(aRest, *bone);
                XC_ASSERT(bc.boneIndex >= 0);
                bc.innerMtx = TimeKeyBlender::getRelativeMatrix(*node, bindTime, &aOwner);
                mBindingCaches.push_back(bc);
            }
        }
    }
}

void Skeleton::resetCaches(Project& aProject, ObjectNode& aOwner, const TimeInfo& aTime) {
    TimeInfo bindTime = aTime;
    bindTime.frame = Frame(mBindFrame);
    mRuntimeVariant = variantIndexAt(bindTime);
    mCacheVariant = mRuntimeVariant;
    const BoneKey::Data& activeRest = variantKey(mRuntimeVariant).data();
    QVector<ObjectNode*> targets;
    collectInfluenceTargetsRecursive(bindTime, activeRest, aOwner, targets);

    // Reuse the cache object for a node that is still a target: an incremental
    // edit must not delete a map while the worker pool is still filling it.
    QList<BoneKey::Cache*> old;
    old.swap(mCaches);
    QList<BoneKey::Cache*> next;
    next.reserve(targets.size());
    for (ObjectNode* node : targets) {
        XC_PTR_ASSERT(node);
        BoneKey::Cache* reused = nullptr;
        for (int i = 0; i < old.size(); ++i) {
            if (old.at(i) && old.at(i)->node() == node) {
                reused = old.takeAt(i);
                break;
            }
        }
        if (!reused) {
            reused = new BoneKey::Cache();
            reused->setNode(*node);
        }
        next.push_back(reused);
    }
    qDeleteAll(old);
    mCaches = next;

    updateCaches(aProject, aOwner, aTime, activeRest, mCaches);
}

void Skeleton::updateCaches(
    Project& aProject, ObjectNode& aOwner, const TimeInfo& aTime,
    const QVector<ObjectNode*>& aUniqueRoots
) {
    mRuntimeVariant = variantIndexAt(aTime);
    mCacheVariant = mRuntimeVariant;
    const BoneKey::Data& activeRest = variantKey(mRuntimeVariant).data();
    QList<BoneKey::Cache*> targets;
    for (ObjectNode* root : aUniqueRoots) {
        XC_PTR_ASSERT(root);
        if (!util::TreeUtil::leftContainsRight(aOwner, *root)) {
            continue;
        }
        for (ObjectNode::Iterator itr(root); itr.hasNext();) {
            ObjectNode* node = itr.next();
            XC_PTR_ASSERT(node);
            BoneKey::Cache* cache = findCache(*node);
            if (cache && !targets.contains(cache)) {
                targets.push_back(cache);
            }
        }
    }
    updateCaches(aProject, aOwner, aTime, activeRest, targets);
}

//-------------------------------------------------------------------------------------------------
bool Skeleton::serializeBone(Serializer& aOut, const Bone2& aBone) const {
    aOut.write(static_cast<int>(aBone.children().size()));
    if (!aBone.serialize(aOut, kSkeletonBlockVersion)) {
        return false;
    }
    for (const Bone2* child : aBone.children()) {
        if (!serializeBone(aOut, *child)) {
            return false;
        }
    }
    return true;
}

bool Skeleton::deserializeBone(Deserializer& aIn, Bone2& aBone, int aBlockVersion) {
    int childCount = 0;
    aIn.read(childCount);
    if (childCount < 0) {
        return aIn.errored(QStringLiteral("invalid bone child count"));
    }
    if (!aBone.deserialize(aIn, aBlockVersion)) {
        return false;
    }
    for (int i = 0; i < childCount; ++i) {
        auto* child = new Bone2();
        aBone.children().pushBack(child);
        if (!deserializeBone(aIn, *child, aBlockVersion)) {
            return false;
        }
    }
    return true;
}

bool Skeleton::serialize(Serializer& aOut) const {
    aOut.write(kSkeletonBlockVersion);
    aOut.write(mBindFrame);

    aOut.write(static_cast<int>(mVariants.size()));
    for (const RigVariant& variant : mVariants) {
        aOut.write(variant.id);
        aOut.write(variant.name);
        const BoneKey::Data& data = variant.key->data();
        aOut.write(static_cast<int>(data.topBones().count()));
        for (const Bone2* top : data.topBones()) {
            XC_PTR_ASSERT(top);
            if (!serializeBone(aOut, *top)) {
                return false;
            }
        }
    }

    int boneChannelCount = 0;
    for (const auto& channels : mChannels) {
        // A bone deleted from every variant leaves its channel set behind until
        // a prune; writing an orphan would make the file fail on load.
        if (channels.second && channels.second->hasAuthoredData()
            && hasBone(channels.first)) {
            ++boneChannelCount;
        }
    }
    aOut.write(boneChannelCount);
    for (auto itr = mChannels.begin(); itr != mChannels.end(); ++itr) {
        const BoneChannels* channels = itr->second.get();
        if (!channels || !channels->hasAuthoredData() || !hasBone(itr->first)) {
            continue;
        }
        aOut.write(itr->first);
        if (!channels->serialize(aOut)) {
            return false;
        }
    }

    aOut.write(static_cast<int>(mPosePresets.size()));
    for (const PosePreset& preset : mPosePresets) {
        aOut.write(preset.name);
        aOut.write(static_cast<int>(preset.bones.size()));
        for (auto itr = preset.bones.constBegin(); itr != preset.bones.constEnd(); ++itr) {
            aOut.write(itr.key());
            aOut.write(itr.value().rotate);
            aOut.write(itr.value().translate);
            aOut.write(itr.value().scale);
            if (kCurrentBlockVersion >= kIkWeightVersion) {
                aOut.write(itr.value().ikWeight);
            }
        }
    }

    if (!mVariantSwitch.serialize(aOut)) {
        return false;
    }

    int displayCount = 0;
    for (auto itr = mBoneDisplay.constBegin(); itr != mBoneDisplay.constEnd(); ++itr) {
        if (hasBone(itr.key()) && (itr.value().hidden || itr.value().locked)) {
            ++displayCount;
        }
    }
    aOut.write(displayCount);
    for (auto itr = mBoneDisplay.constBegin(); itr != mBoneDisplay.constEnd(); ++itr) {
        if (!hasBone(itr.key()) || (!itr.value().hidden && !itr.value().locked)) {
            continue;
        }
        aOut.write(itr.key());
        aOut.write(itr.value().hidden);
        aOut.write(itr.value().locked);
    }
    return aOut.checkStream();
}

bool Skeleton::deserialize(Deserializer& aIn) {
    destroyCaches();
    mChannels.clear();
    mSlotKeys.clear();
    mSlotLookup.clear();
    mNextSlot = kVariantSlot + 1;
    mVariants.clear();
    mVariantSwitch.clearKeys();
    mVariantSwitch.setSpec(variantSpec());
    mVariantSwitch.setBaseValue(0.0f);
    mAuthoringVariant = 0;
    mNextVariantId = 2;
    mRuntimeVariant = 0;
    mCacheVariant = -1;
    mPosePresets.clear();
    mBoneDisplay.clear();

    aIn.pushLogScope(QStringLiteral("Skeleton"));
    int version = 0;
    aIn.read(version);
    if (version < kOldestBlockVersion || kCurrentBlockVersion < version) {
        return aIn.errored(QStringLiteral("unsupported skeleton block version"));
    }
    aIn.read(mBindFrame);

    if (version >= kRigVariantVersion) {
        int variantCount = 0;
        aIn.read(variantCount);
        if (variantCount <= 0 || 256 < variantCount) {
            return aIn.errored(QStringLiteral("invalid rig variant count"));
        }
        mVariants.reserve(variantCount);
        for (int v = 0; v < variantCount; ++v) {
            int id = v + 1;
            if (version >= kStableVariantIdVersion) {
                aIn.read(id);
                if (id <= 0 || id > kMaxVariantId || variantIndexById(id) >= 0) {
                    return aIn.errored(QStringLiteral("invalid or duplicate rig variant id"));
                }
            }
            QString name;
            aIn.read(name, 128);
            if (name.isEmpty() || variantNames().contains(name)) {
                return aIn.errored(QStringLiteral("invalid rig variant name"));
            }
            auto key = std::make_unique<BoneKey>();
            key->setFrame(mBindFrame);
            int topCount = 0;
            aIn.read(topCount);
            if (topCount < 0) {
                return aIn.errored(QStringLiteral("invalid skeleton bone count"));
            }
            for (int i = 0; i < topCount; ++i) {
                auto* top = new Bone2();
                key->data().topBones().push_back(top);
                if (!deserializeBone(aIn, *top, version)) {
                    return false;
                }
            }
            QSet<int> ids;
            for (const Bone2* top : key->data().topBones()) {
                for (Bone2::ConstIterator itr(top); itr.hasNext();) {
                    const int id = itr.next()->boneId();
                    if (id <= 0 || ids.contains(id)) {
                        return aIn.errored(QStringLiteral("invalid or duplicate variant bone id"));
                    }
                    ids.insert(id);
                }
            }
            mVariants.push_back(RigVariant(id, name, std::move(key)));
            mNextVariantId = std::max(mNextVariantId, id + 1);
        }
        updateVariantSpec();
    } else {
        auto key = std::make_unique<BoneKey>();
        key->setFrame(mBindFrame);
        int topCount = 0;
        aIn.read(topCount);
        if (topCount < 0) {
            return aIn.errored(QStringLiteral("invalid skeleton bone count"));
        }
        // Version 3 writes the per-bone animation fields. Each later version gates
        // the next field in Bone2, so an in-tree file from any stage stays readable.
        for (int i = 0; i < topCount; ++i) {
            auto* top = new Bone2();
            key->data().topBones().push_back(top);
            if (!deserializeBone(aIn, *top, version)) {
                return false;
            }
        }
        mVariants.push_back(RigVariant(1, QStringLiteral("Base"), std::move(key)));
    }

    int boneChannelCount = 0;
    aIn.read(boneChannelCount);
    if (boneChannelCount < 0) {
        return aIn.errored(QStringLiteral("invalid animated bone count"));
    }
    for (int i = 0; i < boneChannelCount; ++i) {
        int boneId = 0;
        aIn.read(boneId);
        if (boneId <= 0) {
            return aIn.errored(QStringLiteral("invalid animated bone id"));
        }
        if (!hasBone(boneId)) {
            // An orphan channel (a bone deleted before the save). Consume its
            // payload and drop it: the rest tree no longer has a consumer.
            int trackCount = 0;
            aIn.read(trackCount);
            if (trackCount < 0 || Channel_TERM * 4 < trackCount) {
                return aIn.errored(QStringLiteral("invalid orphan channel count"));
            }
            for (int t = 0; t < trackCount; ++t) {
                int channel = 0;
                aIn.read(channel);
                ChannelTrack discard(TimeKeyType_Skeleton, 0, channelSpecFor(channel));
                if (!discard.deserialize(aIn)) {
                    return false;
                }
            }
            continue;
        }
        if (!ensureChannels(boneId).deserialize(aIn, *this)) {
            return false;
        }
    }

    mPosePresets.clear();
    if (version >= kPosePresetVersion) {
        int presetCount = 0;
        aIn.read(presetCount);
        if (presetCount < 0 || 4096 < presetCount) {
            return aIn.errored(QStringLiteral("invalid pose preset count"));
        }
        mPosePresets.reserve(presetCount);
        for (int i = 0; i < presetCount; ++i) {
            PosePreset preset;
            aIn.read(preset.name, 128);
            if (preset.name.isEmpty() || posePresetIndex(preset.name) >= 0) {
                return aIn.errored(QStringLiteral("invalid pose preset name"));
            }
            int boneCount = 0;
            aIn.read(boneCount);
            if (boneCount < 0 || 65536 < boneCount) {
                return aIn.errored(QStringLiteral("invalid pose preset bone count"));
            }
            for (int b = 0; b < boneCount; ++b) {
                int boneId = 0;
                PoseValue value;
                aIn.read(boneId);
                aIn.read(value.rotate);
                aIn.read(value.translate);
                aIn.read(value.scale);
                if (version >= kIkWeightVersion) {
                    aIn.read(value.ikWeight);
                    if (!std::isfinite(value.ikWeight) || value.ikWeight < 0.0f
                        || 1.0f < value.ikWeight) {
                        return aIn.errored(QStringLiteral("invalid pose preset IK weight"));
                    }
                }
                if (boneId <= 0) {
                    return aIn.errored(QStringLiteral("invalid pose preset bone id"));
                }
                preset.bones.insert(boneId, value);
            }
            mPosePresets.push_back(preset);
        }
    }
    if (version >= kRigVariantVersion && !mVariantSwitch.deserialize(aIn)) {
        return false;
    }
    if (version >= kBoneDisplayVersion) {
        int displayCount = 0;
        aIn.read(displayCount);
        if (displayCount < 0 || 65536 < displayCount) {
            return aIn.errored(QStringLiteral("invalid bone display count"));
        }
        for (int i = 0; i < displayCount; ++i) {
            int boneId = 0;
            BoneDisplayState state;
            aIn.read(boneId);
            aIn.read(state.hidden);
            aIn.read(state.locked);
            if (boneId <= 0 || mBoneDisplay.contains(boneId)
                || (!state.hidden && !state.locked)) {
                return aIn.errored(QStringLiteral("invalid or duplicate bone display state"));
            }
            mBoneDisplay.insert(boneId, state);
        }
    }
    projectRestBoneDisplayState();
    aIn.popLogScope();
    touch();
    return aIn.checkStream();
}

void Skeleton::copyFrom(const Skeleton& aRhs) {
    if (this == &aRhs) {
        return;
    }
    destroyCaches();
    mChannels.clear();
    mSlotKeys.clear();
    mSlotLookup.clear();
    mNextSlot = kVariantSlot + 1;
    mBindFrame = aRhs.mBindFrame;
    mVariants.clear();
    mVariants.reserve(aRhs.mVariants.size());
    for (const RigVariant& variant : aRhs.mVariants) {
        auto key = std::make_unique<BoneKey>();
        key->data() = variant.key->data();
        key->setFrame(mBindFrame);
        mVariants.push_back(RigVariant(variant.id, variant.name, std::move(key)));
        mNextVariantId = std::max(mNextVariantId, variant.id + 1);
    }
    updateVariantSpec();
    mVariantSwitch.copyKeysFrom(aRhs.mVariantSwitch);
    mPosePresets = aRhs.mPosePresets;
    mBoneDisplay = aRhs.mBoneDisplay;
    mAuthoringVariant = 0;
    mNextVariantId = 2;
    mRuntimeVariant = 0;
    mCacheVariant = -1;

    for (int slot : aRhs.authoredSlots()) {
        if (slot == kVariantSlot) {
            continue;
        }
        const ChannelTrack* source = aRhs.trackAtSlot(slot);
        if (!source) {
            continue;
        }
        const int boneId = aRhs.slotBoneId(slot);
        const int channel = aRhs.slotChannel(slot);
        if (boneId <= 0 || channel < 0) {
            continue;
        }
        ensureTrack(boneId, channel).copyKeysFrom(*source);
    }
    projectRestBoneDisplayState();
    touch();
}

QVector<Skeleton::ValidationIssue> Skeleton::validationIssues() const {
    QVector<ValidationIssue> issues;
    if (isEmpty()) {
        return issues;
    }
    const auto tr = [](const char* aText) {
        return QCoreApplication::translate("Skeleton", aText);
    };
    const auto add = [&issues](IssueSeverity aSeverity, int aBoneId, const QString& aMessage) {
        issues.push_back(ValidationIssue{aSeverity, aBoneId, aMessage});
    };

    QSet<int> allBoneIds;
    QSet<QString> variantNames;
    for (int variantIndex = 0; variantIndex < variantCount(); ++variantIndex) {
        const RigVariant& variant = mVariants.at(variantIndex);
        const BoneKey::Data& rest = variant.key->data();
        if (variantNames.contains(variant.name)) {
            add(IssueSeverity::Warning, 0,
                tr("Variant name \"%1\" is duplicated.").arg(variant.name));
        }
        variantNames.insert(variant.name);

        QSet<int> ids;
        QHash<QString, int> names;
        int boneCount = 0;
        for (const Bone2* top : rest.topBones()) {
            for (Bone2::ConstIterator itr(top); itr.hasNext();) {
                const Bone2* bone = itr.next();
                ++boneCount;
                const int id = bone->boneId();
                allBoneIds.insert(id);
                if (id <= 0) {
                    add(IssueSeverity::Error, id, tr("A bone has an invalid id."));
                } else if (ids.contains(id)) {
                    add(IssueSeverity::Error, id,
                        tr("Bone id %1 appears more than once in this variant.").arg(id));
                }
                ids.insert(id);

                if (!bone->name().isEmpty()) {
                    if (names.contains(bone->name())) {
                        add(IssueSeverity::Warning, id,
                            tr("Bone name \"%1\" is duplicated in this variant.").arg(bone->name()));
                    }
                    names.insert(bone->name(), id);
                }

                const QVector2D local = bone->localPos();
                if (!std::isfinite(local.x()) || !std::isfinite(local.y())
                    || !std::isfinite(bone->localAngle())
                    || !std::isfinite(bone->worldPos().x())
                    || !std::isfinite(bone->worldPos().y())
                    || !std::isfinite(bone->worldAngle())) {
                    add(IssueSeverity::Error, id, tr("Rest transform contains a non-finite value."));
                }

                if (bone->hasRotateLimit()
                    && (!std::isfinite(bone->rotateLimitMin())
                        || !std::isfinite(bone->rotateLimitMax())
                        || bone->rotateLimitMin() > bone->rotateLimitMax())) {
                    add(IssueSeverity::Error, id, tr("Rotation limit has an invalid range."));
                }

                if (bone->ikTargetBoneId() != 0) {
                    const Bone2* target = findBoneIn(rest, bone->ikTargetBoneId());
                    if (!target) {
                        add(IssueSeverity::Error, id,
                            tr("IK target bone %1 is missing from this variant.")
                                .arg(bone->ikTargetBoneId()));
                    } else if (!ikTargetIsValid(*bone, *target)) {
                        add(IssueSeverity::Error, id,
                            tr("IK target is inside the effector's chain or subtree."));
                    }
                    if (bone->ikChainLength() <= 0) {
                        add(IssueSeverity::Error, id, tr("IK chain length must be positive."));
                    } else if (ikChainFor(*bone).size() < bone->ikChainLength()) {
                        add(IssueSeverity::Warning, id,
                            tr("IK chain requests %1 bones, but only %2 are available.")
                                .arg(bone->ikChainLength())
                                .arg(ikChainFor(*bone).size()));
                    }
                }

                if (bone->ikPoleTargetBoneId() != 0) {
                    const Bone2* pole = findBoneIn(rest, bone->ikPoleTargetBoneId());
                    if (!pole) {
                        add(IssueSeverity::Error, id,
                            tr("IK pole bone %1 is missing from this variant.")
                                .arg(bone->ikPoleTargetBoneId()));
                    } else if (!ikPoleTargetIsValid(*bone, *pole)) {
                        add(IssueSeverity::Error, id, tr("IK pole is not a valid branch target."));
                    }
                }

                if (bone->hasCopyRotation()) {
                    const Bone2* target = findBoneIn(rest, bone->copyRotationTargetBoneId());
                    if (!target) {
                        add(IssueSeverity::Error, id,
                            tr("Follow target bone %1 is missing from this variant.")
                                .arg(bone->copyRotationTargetBoneId()));
                    } else if (!copyRotationTargetIsValid(*bone, *target, rest)) {
                        add(IssueSeverity::Error, id,
                            tr("Follow target would create a cycle or depends on the bone's subtree."));
                    }
                    if (!std::isfinite(bone->copyRotationWeight())
                        || bone->copyRotationWeight() < 0.0f
                        || bone->copyRotationWeight() > 1.0f) {
                        add(IssueSeverity::Error, id, tr("Follow weight is outside 0 to 1."));
                    }
                    if (!std::isfinite(bone->copyRotationOffset())) {
                        add(IssueSeverity::Error, id, tr("Follow offset is not finite."));
                    }
                }
            }
        }
        if (boneCount > int(PosePalette::kMaxCount)) {
            add(IssueSeverity::Error, 0,
                tr("Variant \"%1\" has %2 bones; the deformation limit is %3.")
                    .arg(variant.name)
                    .arg(boneCount)
                    .arg(int(PosePalette::kMaxCount)));
        }
    }

    for (const auto& channel : mChannels) {
        if (!allBoneIds.contains(channel.first)) {
            add(IssueSeverity::Warning, channel.first,
                tr("Channels reference bone %1, which no variant contains.").arg(channel.first));
        }
    }
    for (auto itr = mBoneDisplay.constBegin(); itr != mBoneDisplay.constEnd(); ++itr) {
        if (!allBoneIds.contains(itr.key())) {
            add(IssueSeverity::Warning, itr.key(),
                tr("Display state references bone %1, which no variant contains.").arg(itr.key()));
        }
    }
    for (int slot : authoredSlots()) {
        if (slot == kVariantSlot) {
            continue;
        }
        const ChannelTrack* track = trackAtSlot(slot);
        if (!track) {
            continue;
        }
        const QString label = slotLabel(slot);
        if (!std::isfinite(track->baseValue())) {
            add(IssueSeverity::Error, slotBoneId(slot),
                tr("Channel \"%1\" has a non-finite base value.").arg(label));
        } else if (slotChannel(slot) == Channel_IkWeight
                   && (track->baseValue() < 0.0f || 1.0f < track->baseValue())) {
            add(IssueSeverity::Error, slotBoneId(slot),
                tr("IK weight must be between 0 and 1."));
        }
        for (auto itr = track->keys().constBegin(); itr != track->keys().constEnd(); ++itr) {
            const auto* key = static_cast<const ChannelKey*>(itr.value());
            if (!key || !std::isfinite(key->value())) {
                add(IssueSeverity::Error, slotBoneId(slot),
                    tr("Channel \"%1\" has a non-finite value at frame %2.")
                        .arg(label)
                        .arg(itr.key()));
            } else if (slotChannel(slot) == Channel_IkWeight
                       && (key->value() < 0.0f || 1.0f < key->value())) {
                add(IssueSeverity::Error, slotBoneId(slot),
                    tr("IK weight at frame %1 must be between 0 and 1.").arg(itr.key()));
            }
        }
    }
    const float baseVariantValue = mVariantSwitch.baseValue();
    const int baseVariantId = std::isfinite(baseVariantValue)
        ? int(std::lround(baseVariantValue)) : 0;
    if (!std::isfinite(baseVariantValue)
        || (baseVariantId != 0 && variantIndexById(baseVariantId) < 0)) {
        add(IssueSeverity::Error, 0,
            tr("Variant selector names missing variant %1.").arg(baseVariantId));
    }
    for (auto itr = mVariantSwitch.keys().constBegin();
         itr != mVariantSwitch.keys().constEnd(); ++itr) {
        const auto* key = static_cast<const ChannelKey*>(itr.value());
        const float value = key ? key->value() : 0.0f;
        const int id = std::isfinite(value) ? int(std::lround(value)) : 0;
        if (!key || !std::isfinite(value) || (id != 0 && variantIndexById(id) < 0)) {
            add(IssueSeverity::Error, 0,
                tr("Variant selector at frame %1 names missing variant %2.").arg(itr.key()).arg(id));
        }
    }
    for (const PosePreset& preset : mPosePresets) {
        for (auto itr = preset.bones.constBegin(); itr != preset.bones.constEnd(); ++itr) {
            if (!allBoneIds.contains(itr.key())) {
                add(IssueSeverity::Warning, itr.key(),
                    tr("Pose preset \"%1\" references bone %2, which no variant contains.")
                        .arg(preset.name)
                        .arg(itr.key()));
            }
        }
    }
    return issues;
}

std::unique_ptr<Skeleton> Skeleton::fromLegacy(
    const BoneKey& aRest, const QMap<int, TimeKey*>& aPoses, QString* aError
) {
    if (aRest.data().topBones().isEmpty()) {
        if (aError) {
            *aError = QStringLiteral("The legacy bone key has no skeleton.");
        }
        return nullptr;
    }

    auto skeleton = std::make_unique<Skeleton>();
    skeleton->variantKey(0).data() = aRest.data();
    skeleton->mBindFrame = aRest.frame();
    for (Bone2* top : skeleton->variantKey(0).data().topBones()) {
        for (Bone2::Iterator itr(top); itr.hasNext();) {
            // A legacy BoneKey's own rotate is the rest geometry's storage
            // convention (setWorldPos() subtracts it), so it stays on the rest
            // bone and is the default an unauthored rotation channel reads. The
            // rest tree has no pose scale.
            auto* bone = itr.next();
            bone->setTranslate(QVector2D());
            bone->setScale(QVector2D(1.0f, 1.0f));
        }
        top->updateWorldTransform();
    }

    for (auto itr = aPoses.constBegin(); itr != aPoses.constEnd(); ++itr) {
        const auto* poseKey = dynamic_cast<const PoseKey*>(itr.value());
        if (!poseKey) {
            continue;
        }
        const int frame = poseKey->frame();
        const util::Easing::Param easing = poseKey->data().easing(0);

        for (const Bone2* poseTop : poseKey->data().topBones()) {
            for (Bone2::ConstIterator poseItr(poseTop); poseItr.hasNext();) {
                const Bone2* poseBone = poseItr.next();
                const int boneId = poseBone->boneId();
                const Bone2* restBone = skeleton->findBone(boneId);
                if (!restBone) {
                    continue;
                }
                // The legacy PoseKey stores an ABSOLUTE pose rotation (the pose
                // editor writes target.rotate() + delta into it), and the channel
                // is absolute too: an unauthored channel falls back to the rest
                // bone's own rotate. Writing the delta here would lose the rest
                // offset whenever a legacy rest key carried one.
                skeleton->ensureTrack(boneId, Channel_Rotate)
                    .insertKey(frame, poseBone->rotate(), easing);
            }
        }
    }
    skeleton->touch();
    return skeleton;
}

} // namespace core
