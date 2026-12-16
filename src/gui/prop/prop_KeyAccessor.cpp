#include "cmnd/ScopedMacro.h"
#include "cmnd/BasicCommands.h"
#include "core/AutoEasing.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/MoveStateKey.h"
#include "core/TimeKeyExpans.h"
#include "core/BlurKey.h"
#include "core/KeyingPolicy.h"
#include "core/BlurStateKey.h"
#include "core/HSVStateKey.h"
#include "core/WaveStateKey.h"
#include "core/OutlineKey.h"
#include "ctrl/TimeLineUtil.h"
#include "gui/prop/prop_KeyAccessor.h"

namespace {

// Centralised, null-tolerant key-data accessor shared by every key type: reads
// the explicit key at aFrame, falls back to the base value, and only then to a
// static empty Data. This keeps all getters consistent (a stale/unkeyed frame
// must never hard-assert) without duplicating the logic per key type.
template<class TKey, core::TimeKeyType TType>
const typename TKey::Data& getKeyData(const core::ObjectNode& aTarget, int aFrame) {
    const core::TimeLine& timeLine = *aTarget.timeLine();
    auto key = timeLine.timeKey(TType, aFrame);
    if (!key) {
        key = timeLine.baseValue(TType);
    }
    if (key) {
        return static_cast<const TKey*>(key)->data();
    }
    static const typename TKey::Data sEmpty;
    return sEmpty;
}

// Seed a freshly auto-created key from the timeline's live (interpolated) value
// at the edited frame, so editing one channel on an unkeyed frame doesn't snap
// the other channels to zero — the same seeding the "add a key" buttons use.
void seedKey(core::MoveKey* aKey, const core::TimeKeyExpans& aCurrent) {
    aKey->setPos(aCurrent.srt().pos());
    aKey->setCentroid(aCurrent.srt().centroid());
}
void seedKey(core::RotateKey* aKey, const core::TimeKeyExpans& aCurrent) {
    aKey->setRotate(aCurrent.srt().rotate());
}
void seedKey(core::ScaleKey* aKey, const core::TimeKeyExpans& aCurrent) {
    aKey->setScale(aCurrent.srt().scale());
}
void seedKey(core::DepthKey* aKey, const core::TimeKeyExpans& aCurrent) {
    aKey->setDepth(aCurrent.depth());
}
void seedKey(core::OpacityKey* aKey, const core::TimeKeyExpans& aCurrent) {
    aKey->data() = aCurrent.opacity();
}
void seedKey(core::HSVKey* aKey, const core::TimeKeyExpans& aCurrent) {
    aKey->data() = aCurrent.hsv();
}
void seedKey(core::BlurKey* aKey, const core::TimeKeyExpans& aCurrent) {
    aKey->data().setBlurX(aCurrent.blurX());
    aKey->data().setBlurY(aCurrent.blurY());
    aKey->data().setAngleDeg(aCurrent.angleDeg());
}
void seedKey(core::WaveKey* aKey, const core::TimeKeyExpans& aCurrent) {
    aKey->data() = aCurrent.wave();
}
void seedKey(core::OutlineKey* aKey, const core::TimeKeyExpans& aCurrent) {
    const core::OutlineKey::Data& outline = aCurrent.outline();
    aKey->setWidth(outline.width());
    aKey->setOpacity(outline.opacity());
    aKey->setRed(outline.red());
    aKey->setGreen(outline.green());
    aKey->setBlue(outline.blue());
}

// Shared "ensure an explicit key of the given type exists at aFrame before
// writing" helper. If the key is absent it auto-creates one so a stale/unkeyed
// frame can be edited instead of dereferencing a missing key; if present it is a
// no-op. Used uniformly by every key type's writers.
template<class TKey, core::TimeKeyType TType>
void ensureKey(core::Project& aProject, core::ObjectNode& aTarget, int aFrame) {
    core::TimeLine& timeLine = *aTarget.timeLine();
    if (timeLine.hasTimeKey(TType, aFrame)) {
        return;
    }
    auto* newKey = new TKey();
    seedKey(newKey, timeLine.current());
    newKey->setFrame(aFrame);
    {
        cmnd::ScopedMacro macro(aProject.commandStack(), QStringLiteral("Add new key"));
        auto* notifier = new ctrl::TimeLineUtil::Notifier(aProject);
        notifier->event().setType(core::TimeLineEvent::Type_PushKey);
        notifier->event().pushTarget(aTarget, TType, aFrame);
        macro.grabListener(notifier);
        auto& stack = aProject.commandStack();
        stack.push(new cmnd::GrabNewObject<TKey>(newKey));
        stack.push(timeLine.createPusher(TType, aFrame, newKey));
    }
}

// The channel-track equivalent of ensureKey: a migrated property's value lives
// in a ChannelKey, not in a typed bundle. The key is seeded from the live value
// so editing one channel never snaps another.
core::ChannelKey* ensureChannelKey(
    core::Project& aProject, core::ObjectNode& aTarget, core::TimeKeyType aType,
    int aComponent, int aFrame, float aSeedValue, bool aLinked = true, bool* aCreated = nullptr
) {
    core::TimeLine& line = *aTarget.timeLine();
    core::ChannelTrack* track = line.channelTrack(aType, aComponent);
    if (!track) {
        return nullptr;
    }
    if (core::ChannelKey* existing = track->keyAt(aFrame)) {
        return existing;
    }
    if (aCreated) {
        *aCreated = true;
    }

    auto* key = new core::ChannelKey(aType, aComponent);
    key->setValue(track->clamp(track->quantize(aSeedValue)));
    key->easing() = util::Easing::defaultParam();
    key->setLinked(aLinked);
    auto& stack = aProject.commandStack();
    stack.push(new cmnd::GrabNewObject<core::ChannelKey>(key));
    stack.push(line.createChannelPusher(aType, aComponent, aFrame, key));
    return key;
}

// Model 2: a property with no explicit keys is STATIC, so editing it changes the
// base value rather than silently creating animation. Once any explicit key
// exists the property is animated and edits land on the current frame (creating
// one when needed). The base values for Move/Rotate/Scale/Depth/Opacity/Image are
// created with their nodes, so the static branch always has a target.
template<class TKey, core::TimeKeyType TType>
int editFrame(const core::TimeLine& aTimeLine, int aFrame, bool aAutoKey) {
    return aTimeLine.map(TType).isEmpty() && !aAutoKey ? core::TimeLine::kBaseValueIndex : aFrame;
}

// The values a live scrub's key creation seeds its sibling keys from: the
// property's PLAYED value at the playhead, which is what the one-shot writers
// seed from too (line.current()).
float liveSeedValue(const core::TimeLine& aLine, core::TimeKeyType aType, int aComponent) {
    const core::TimeKeyExpans& current = aLine.current();
    switch (aType) {
    case core::TimeKeyType_Move:
        switch (aComponent) {
        case 0: return current.srt().pos().x();
        case 1: return current.srt().pos().y();
        case 2: return current.srt().centroid().x();
        default: return current.srt().centroid().y();
        }
    case core::TimeKeyType_Rotate:
        return current.srt().rotate();
    case core::TimeKeyType_Scale:
        return aComponent == 0 ? current.srt().scale().x() : current.srt().scale().y();
    case core::TimeKeyType_Depth:
        return current.depth();
    case core::TimeKeyType_Opacity:
        return current.opacity().opacity();
    case core::TimeKeyType_HSV:
        return float(current.hsv().hsv().value(aComponent, aComponent == 0 ? 0 : 100));
    case core::TimeKeyType_Image: {
        const QVector2D offset = current.imageOffset();
        return aComponent == 0 ? offset.x() : offset.y();
    }
    // The seeds the one-shot filter writers use for the siblings of a linked key
    // (assignBlurEllipse's `current` vector, assignWave's `current` Data).
    case core::TimeKeyType_Blur:
        if (aComponent == 0) return current.blurX();
        if (aComponent == 1) return current.blurY();
        return current.angleDeg();
    case core::TimeKeyType_Wave: {
        const core::WaveKey::Data& data = current.wave();
        switch (aComponent) {
        case 0: return data.strength();
        case 1: return data.wavelength();
        case 2: return data.angleDeg();
        case 3: return data.phase();
        default: return data.mix();
        }
    }
    case core::TimeKeyType_Outline: {
        const core::OutlineKey::Data& data = current.outline();
        switch (aComponent) {
        case 0: return data.width();
        case 1: return data.opacity();
        case 2: return data.red();
        case 3: return data.green();
        default: return data.blue();
        }
    }
    default:
        return 0.0f;
    }
}

// A frame-linked property key owns every channel of its property, so an edit at
// that frame materialises the sibling keys as well - exactly the set the
// one-shot writers create (Move's centroid pair is its own key, not part of
// the position pair).
QVector<int> liveGroupComponents(core::TimeKeyType aType, int aComponent) {
    switch (aType) {
    case core::TimeKeyType_Move:
        return aComponent < 2 ? QVector<int>{0, 1} : QVector<int>{2, 3};
    case core::TimeKeyType_Scale:
        return {0, 1};
    case core::TimeKeyType_HSV:
        return {0, 1, 2};
    // A blur is one ellipse and a wave one Data: the one-shot writers
    // (assignBlur/assignBlurEllipse/assignWave) materialise the whole property at
    // a linked frame, so their live gestures do too. The set is also the
    // "is this property animated at all?" probe, which is how the setters decide
    // between a key and the base value.
    case core::TimeKeyType_Blur:
        return {0, 1, 2};
    case core::TimeKeyType_Wave:
        return {0, 1, 2, 3, 4};
    case core::TimeKeyType_Outline:
        return {0, 1, 2, 3, 4};
    default:
        return {aComponent};
    }
}

QString liveEditName(core::TimeKeyType aType) {
    switch (aType) {
    case core::TimeKeyType_Move: return QStringLiteral("Update position");
    case core::TimeKeyType_Rotate: return QStringLiteral("Update rotation");
    case core::TimeKeyType_Scale: return QStringLiteral("Update scale");
    case core::TimeKeyType_Depth: return QStringLiteral("Update depth");
    case core::TimeKeyType_Opacity: return QStringLiteral("Update opacity");
    case core::TimeKeyType_HSV: return QStringLiteral("Update HSV");
    case core::TimeKeyType_Blur: return QStringLiteral("Update blur");
    case core::TimeKeyType_Wave: return QStringLiteral("Update wave");
    case core::TimeKeyType_Outline: return QStringLiteral("Update outline");
    default: return QStringLiteral("Update value");
    }
}

// One live gesture's channel write: N channels of ONE property, rewritten on
// every pointer sample (ctrl::TimeLineUtil::RewriteAnnounce keeps the gesture one
// undo step). The refs are the destination the gesture writes - a channel's base
// value, or the value of the key it created/found at the playhead - so the
// command is the same for a static property and an animated one. The blur
// AMOUNT needs it (X = Y = amount, angle 0 is three channels); the single-channel
// fields go through it too, so there is one write shape and one undo shape.
class ChannelValueSetLiveCommand: public cmnd::Stable {
    std::shared_ptr<QVector<float*>> mTargets;
    std::shared_ptr<QVector<float>> mNext;
    QVector<float> mPrev;
    bool mDone = false;

    void write(const QVector<float>& aValues) {
        for (int i = 0; i < mTargets->size() && i < aValues.size(); ++i)
            *(*mTargets)[i] = aValues.at(i);
    }

public:
    ChannelValueSetLiveCommand(
        std::shared_ptr<QVector<float*>> aTargets, const QVector<float>& aNext,
        const QVector<float>& aPrev
    ): mTargets(std::move(aTargets)), mNext(std::make_shared<QVector<float>>(aNext)),
       mPrev(aPrev) {}

    void modifyValue(const QVector<float>& aValues) {
        *mNext = aValues;
        if (mDone)
            write(*mNext);
    }

    void exec() override {
        write(*mNext);
        mDone = true;
    }
    void undo() override {
        write(mPrev);
        mDone = false;
    }
    void redo() override {
        write(*mNext);
        mDone = true;
    }
};

// The image offset's live command: one gesture, TWO stores. The property
// channels are what playback samples once the offset is authored, and the base
// ImageKey's own field is what an older fixture/reader still sees. Both move on
// every step, and one undo puts both back.
class ImageOffsetLiveCommand: public cmnd::Stable {
    core::TimeLine* mLine;
    core::ImageKey* mKey;
    std::shared_ptr<QVector2D> mNext;
    QVector2D mPrevChannels;
    QVector2D mPrevKey;
    bool mDone = false;

    void write(const QVector2D& aValue) {
        if (mLine) {
            mLine->setChannelBaseValue(core::TimeKeyType_Image, 0, aValue.x());
            mLine->setChannelBaseValue(core::TimeKeyType_Image, 1, aValue.y());
        }
        if (mKey) {
            mKey->data().setImageOffset(aValue);
        }
    }

public:
    ImageOffsetLiveCommand(
        core::TimeLine* aLine, core::ImageKey* aKey, std::shared_ptr<QVector2D> aNext,
        const QVector2D& aPrevChannels, const QVector2D& aPrevKey
    ): mLine(aLine), mKey(aKey), mNext(std::move(aNext)), mPrevChannels(aPrevChannels),
       mPrevKey(aPrevKey) {}

    void modifyValue(const QVector2D& aValue) {
        *mNext = aValue;
        if (mDone)
            write(*mNext);
    }

    void exec() override {
        write(*mNext);
        mDone = true;
    }
    void undo() override {
        if (mLine) {
            mLine->setChannelBaseValue(core::TimeKeyType_Image, 0, mPrevChannels.x());
            mLine->setChannelBaseValue(core::TimeKeyType_Image, 1, mPrevChannels.y());
        }
        if (mKey) {
            mKey->data().setImageOffset(mPrevKey);
        }
        mDone = false;
    }
    void redo() override {
        write(*mNext);
        mDone = true;
    }
};

// The write set the wave's SHAPE gesture reports. No graph channel is negative,
// so one entry names the whole step-held object, and the gesture machinery around
// it (livePreviewMatches/continues/end) is the channel path's unchanged.
constexpr int kWaveShapeChannel = -1;

// THE WAVE'S SHAPE IS ONE STATE, NOT FIVE CHANNELS. Speed, crest, the second
// wave's relative angle and scale, the time-offset scale and the deform mode are
// step-held decisions (core::WaveKey's own doc), so they live on the property's
// STATE track as a core::WaveStateKey - the object TimeKeyBlender::blendWaveKey
// samples and the wave pass receives. Everything below writes a whole state,
// exactly as assignBlurDirectional writes a core::BlurStateKey; the difference is
// that a wave state carries six numbers, so the live gesture rewrites them.
using WaveShape = core::WaveKey::Data;

core::WaveStateKey* waveStateKeyAt(core::PropertyTrack& aProp, int aFrame) {
    return dynamic_cast<core::WaveStateKey*>(aProp.state().keyAt(aFrame));
}

// The shape a state carries; null when there is no state at all (a property that
// never had one, or a track whose first write is this edit).
std::shared_ptr<WaveShape> waveShapeOf(const core::StateKey* aState) {
    const auto* state = dynamic_cast<const core::WaveStateKey*>(aState);
    if (!state) {
        return nullptr;
    }
    auto shape = std::make_shared<WaveShape>();
    shape->setSpeed(state->speed());
    shape->setCrest(state->crest());
    shape->setDualAngleDeg(state->dualAngleDeg());
    shape->setDualScale(state->dualScale());
    shape->setTimeOffset(state->timeOffset());
    shape->setDeform(state->deform());
    return shape;
}

void writeWaveShapeInto(core::WaveStateKey& aState, const WaveShape& aShape) {
    aState.setSpeed(aShape.speed());
    aState.setCrest(aShape.crest());
    aState.setDualAngleDeg(aShape.dualAngleDeg());
    aState.setDualScale(aShape.dualScale());
    aState.setTimeOffset(aShape.timeOffset());
    aState.setDeform(aShape.deform());
}

// The shape as comparable numbers, so a live step that changed nothing is not a
// write (the gesture skips it; the same rule previewChannelValues follows).
QVector<float> waveShapeValues(const WaveShape& aShape) {
    return QVector<float>{
        aShape.speed(), aShape.crest(), aShape.dualAngleDeg(), aShape.dualScale(),
        aShape.timeOffset(), float(int(aShape.deform()))
    };
}

// WHERE a STATE write lands, and why it is not always the base state. A document
// migrated from the legacy bundle keys carries a STATE KEY at every old frame of a
// step-held property (TimeLine::migrateLegacyKeyMapsToTracks), and StateTrack::sampleState
// takes such a key over the base - so a base write there is SHADOWED: the field would move
// in the panel while the render kept the old shape, which is the defect this write exists
// to fix. A track that carries state keys therefore takes the write at the PLAYHEAD (a
// state is step-held, so a key at the playhead is "from this frame on" - the destination a
// value edit takes on a keyed channel too), and a track with no state keys writes the base
// state.
//
// ONE placement rule for every step-held property: the wave's shape (six numbers) and the
// blur's directional mode (one bit) differ in what they carry, not in where the track puts
// them.
struct StatePlacement {
    int frame = core::TimeLine::kBaseValueIndex;
    bool hasKey = false; // a state key already sits at `frame`
    bool writesKey() const { return frame != core::TimeLine::kBaseValueIndex; }
};

StatePlacement statePlacement(const core::PropertyTrack& aProp, int aPlayhead) {
    StatePlacement place;
    if (aProp.state().keyCount() <= 0) {
        return place;
    }
    place.frame = aPlayhead;
    place.hasKey = aProp.state().keyAt(aPlayhead) != nullptr;
    return place;
}

// What one undo puts back: the state the placement overwrites, or nothing when
// this edit is the one that creates it.
std::shared_ptr<WaveShape> waveShapeBefore(
    core::PropertyTrack& aProp, const StatePlacement& aPlace
) {
    if (aPlace.writesKey()) {
        return aPlace.hasKey ? waveShapeOf(aProp.state().keyAt(aPlace.frame)) : nullptr;
    }
    return waveShapeOf(aProp.state().baseState());
}

// One wave shape edit: the one-shot setter's command and a live scrub's, which is
// rewritten on every pointer step (modifyValue) and stays ONE undo entry. Its undo
// removes the state key it created, so it never borrows a neighbour's key.
class WaveShapeSetCommand: public cmnd::Stable {
    core::PropertyTrack* mProp;
    StatePlacement mPlace;
    std::shared_ptr<WaveShape> mNext;
    std::shared_ptr<WaveShape> mPrevious; // null: no state existed at that place
    bool mDone = false;

    void write(const WaveShape& aShape) {
        if (!mPlace.writesKey()) {
            auto state = std::make_unique<core::WaveStateKey>();
            writeWaveShapeInto(*state, aShape);
            mProp->state().setBaseState(std::move(state));
            return;
        }
        if (core::WaveStateKey* key = waveStateKeyAt(*mProp, mPlace.frame)) {
            writeWaveShapeInto(*key, aShape);
            return;
        }
        auto state = std::make_unique<core::WaveStateKey>();
        writeWaveShapeInto(*state, aShape);
        // A frame that gained a key behind this command's back is not overwritten:
        // StateTrack::insertKey refuses, and the edit then leaves that key alone.
        mProp->state().insertKey(mPlace.frame, std::move(state));
    }

public:
    WaveShapeSetCommand(
        core::PropertyTrack& aProp, const StatePlacement& aPlace, const WaveShape& aShape,
        std::shared_ptr<WaveShape> aPrevious
    ): mProp(&aProp), mPlace(aPlace), mNext(std::make_shared<WaveShape>(aShape)),
       mPrevious(std::move(aPrevious)) {}

    void modifyValue(const WaveShape& aShape) {
        *mNext = aShape;
        if (mDone)
            write(*mNext);
    }

    void exec() override {
        write(*mNext);
        mDone = true;
    }
    void undo() override {
        mDone = false;
        if (!mPlace.writesKey()) {
            if (mPrevious) {
                auto state = std::make_unique<core::WaveStateKey>();
                writeWaveShapeInto(*state, *mPrevious);
                mProp->state().setBaseState(std::move(state));
            } else {
                mProp->state().setBaseState(nullptr);
            }
            return;
        }
        if (!mPlace.hasKey) {
            mProp->state().removeKey(mPlace.frame); // this edit created the key
            return;
        }
        if (core::WaveStateKey* key = waveStateKeyAt(*mProp, mPlace.frame); key && mPrevious) {
            writeWaveShapeInto(*key, *mPrevious);
        }
    }
    void redo() override {
        write(*mNext);
        mDone = true;
    }
};

// THE BLUR'S DIRECTIONAL MODE, at the same placement. It is ONE BIT, so there is no live
// scrub and no modifyValue: the toggle is a single command, and its undo puts back the bit the
// track held at that place (or removes the key / clears the base state this edit created).
core::BlurStateKey* blurStateKeyAt(core::PropertyTrack& aProp, int aFrame) {
    return dynamic_cast<core::BlurStateKey*>(aProp.state().keyAt(aFrame));
}

// What the property READS at the placement: the state key's bit, or the base state's, or none.
bool blurDirectionalAt(core::PropertyTrack& aProp, const StatePlacement& aPlace, bool* aPresent) {
    const core::BlurStateKey* state = nullptr;
    if (aPlace.writesKey()) {
        state = aPlace.hasKey
            ? static_cast<const core::BlurStateKey*>(aProp.state().keyAt(aPlace.frame))
            : nullptr;
    } else {
        state = static_cast<const core::BlurStateKey*>(aProp.state().baseState());
    }
    if (aPresent) {
        *aPresent = state != nullptr;
    }
    return state && state->directional();
}

class BlurDirectionalSetCommand: public cmnd::Stable {
    core::PropertyTrack* mProp;
    StatePlacement mPlace;
    bool mNext = false;
    bool mPrevious = false;   // the bit the track held at that place
    bool mHadPrevious = false; // was there a state there at all

    void write(bool aDirectional) {
        if (!mPlace.writesKey()) {
            auto state = std::make_unique<core::BlurStateKey>();
            state->setDirectional(aDirectional);
            mProp->state().setBaseState(std::move(state));
            return;
        }
        if (core::BlurStateKey* key = blurStateKeyAt(*mProp, mPlace.frame)) {
            key->setDirectional(aDirectional);
            return;
        }
        auto state = std::make_unique<core::BlurStateKey>();
        state->setDirectional(aDirectional);
        // A frame that gained a key behind this command's back is not overwritten:
        // StateTrack::insertKey refuses, and the edit then leaves that key alone.
        mProp->state().insertKey(mPlace.frame, std::move(state));
    }

public:
    BlurDirectionalSetCommand(
        core::PropertyTrack& aProp, const StatePlacement& aPlace, bool aDirectional,
        bool aPrevious, bool aHadPrevious
    ): mProp(&aProp), mPlace(aPlace), mNext(aDirectional), mPrevious(aPrevious),
       mHadPrevious(aHadPrevious) {}

    void exec() override { write(mNext); }
    void undo() override {
        if (!mPlace.writesKey()) {
            if (!mHadPrevious) {
                mProp->state().setBaseState(nullptr); // this edit created the base state
                return;
            }
            auto state = std::make_unique<core::BlurStateKey>();
            state->setDirectional(mPrevious);
            mProp->state().setBaseState(std::move(state));
            return;
        }
        if (!mPlace.hasKey) {
            mProp->state().removeKey(mPlace.frame); // this edit created the key
            return;
        }
        if (core::BlurStateKey* key = blurStateKeyAt(*mProp, mPlace.frame)) {
            key->setDirectional(mPrevious);
        }
    }
    void redo() override { write(mNext); }
};

} // namespace

namespace gui {
namespace prop {

    KeyAccessor::KeyAccessor(): mProject(), mTarget(), mAutoKey(false) {}

    void KeyAccessor::setProject(core::Project* aProject) {
        endLivePreview();
        mProject = aProject;
    }

    void KeyAccessor::setTarget(core::ObjectNode* aTarget) {
        endLivePreview();
        mTarget = aTarget;
    }

    bool KeyAccessor::livePreviewMatches(core::TimeKeyType aType, int aComponent) const {
        return livePreviewMatches(aType, QVector<int>{aComponent});
    }

    bool KeyAccessor::livePreviewMatches(core::TimeKeyType aType, const QVector<int>& aWrite) const {
        return mLiveActive && mLiveType == aType && mLiveChannels == aWrite;
    }

    void KeyAccessor::endLivePreview() {
        // The commands stay on the stack holding their last value; this only
        // drops the gesture's handle, so the next scrub opens its own command.
        mLiveWrite.end();
        mLiveActive = false;
        mLiveBase = false;
        mLiveType = core::TimeKeyType_TERM;
        mLiveChannels.clear();
        mLiveLast.clear();
    }

    bool KeyAccessor::finishLivePreview(core::TimeKeyType aType, int aComponent, float aValue) {
        return finishLivePreview(aType, QVector<int>{aComponent}, QVector<float>{aValue});
    }

    bool KeyAccessor::finishLivePreview(
        core::TimeKeyType aType, const QVector<int>& aWrite, const QVector<float>& aValues
    ) {
        if (!mLiveActive)
            return false;
        if (!livePreviewMatches(aType, aWrite)) {
            endLivePreview();
            return false;
        }
        // Re-apply the field's FINAL value through the same command, then close
        // the gesture. A commit that follows an undo mid-drag has already been
        // refused by RewriteAnnounce and opens a fresh command inside here.
        if (aType == core::TimeKeyType_Image) {
            previewImageOffset(aWrite.value(0), aValues.value(0));
        } else {
            // The gesture's own channel sets are the ones it opened with; a
            // re-apply writes what it already writes, so nothing new is created.
            previewChannelValues(aType, aWrite, aWrite, aValues);
        }
        endLivePreview();
        return true;
    }

    bool KeyAccessor::previewChannelValue(core::TimeKeyType aType, int aComponent, float aValue) {
        if (!isValid() || aComponent < 0
            || core::propertyChannelCount(aType) <= aComponent
            || !core::TimeLine::usesChannelTracks(aType)) {
            return false;
        }
        // The channels whose KEYS the gesture must materialise: a frame-linked
        // property key owns its whole group, an unlinked one the edited channel.
        const QVector<int> group = liveGroupComponents(aType, aComponent);
        const QVector<int> create =
            currline().frameEditIsLinked(aType, getFrame()) ? group : QVector<int>{aComponent};
        return previewChannelValues(
            aType, create, QVector<int>{aComponent}, QVector<float>{aValue}
        );
    }

    bool KeyAccessor::previewBlurAmount(float aAmount) {
        // BlurKey::Data::setAmount: a circle of this radius, i.e. all three
        // channels, which is the set assignBlur() commits on release.
        return previewChannelValues(
            core::TimeKeyType_Blur, QVector<int>{0, 1, 2}, QVector<int>{0, 1, 2},
            QVector<float>{aAmount, aAmount, 0.0f}
        );
    }

    bool KeyAccessor::previewWaveShape(const WaveShape& aData) {
        if (!isValid() || !core::TimeLine::usesChannelTracks(core::TimeKeyType_Wave)) {
            return false;
        }
        core::TimeLine& line = currline();
        core::PropertyTrack* prop = line.property(core::TimeKeyType_Wave);
        if (!prop) {
            return false;
        }
        const QVector<int> write{kWaveShapeChannel};
        const QVector<float> values = waveShapeValues(aData);

        if (livePreviewMatches(core::TimeKeyType_Wave, write)) {
            if (!mLiveWrite.continues()) {
                // An undo/redo (or another edit) took the command off the top:
                // open a fresh gesture instead of corrupting the history.
                endLivePreview();
                return previewWaveShape(aData);
            }
            if (values == mLiveLast) {
                return true;
            }
            mLiveLast = values;
            const WaveShape shape = aData;
            return mLiveWrite.step([this, shape] {
                mLiveWrite.commandAs<WaveShapeSetCommand>()->modifyValue(shape);
                return true;
            });
        }

        endLivePreview();

        const StatePlacement place = statePlacement(*prop, getFrame());
        std::shared_ptr<WaveShape> previous = waveShapeBefore(*prop, place);

        // The announcement the canvas re-blends from: the whole property at the
        // playhead when the write is a state key, else the property's base value.
        core::TimeLineEvent targets;
        targets.setType(
            place.writesKey() && !place.hasKey ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue
        );
        if (place.writesKey()) {
            // kStateComponent: the target names the property's STATE track, which is
            // the currency ctrl::TimeLineUtil resolves to TimeLine::stateMap().
            targets.pushTarget(
                *mTarget,
                core::TimeKeyPos(
                    line, core::TimeKeyType_Wave, place.frame, core::TimeKeyPos::kStateComponent
                )
            );
        } else {
            targets.pushBaseValueTarget(*mTarget, core::TimeKeyType_Wave);
        }

        const bool began = mLiveWrite.begin(
            *mProject, mProject->commandStack(), liveEditName(core::TimeKeyType_Wave), targets,
            [this, prop, place, aData, previous]() -> cmnd::Base* {
                auto* command = new WaveShapeSetCommand(*prop, place, aData, previous);
                mProject->commandStack().push(command);
                return command;
            }
        );
        if (!began) {
            return false;
        }
        mLiveActive = true;
        mLiveBase = !place.writesKey();
        mLiveType = core::TimeKeyType_Wave;
        mLiveChannels = write;
        mLiveLast = values;
        return true;
    }

    bool KeyAccessor::finishWaveShapePreview(const WaveShape& aData) {
        if (!mLiveActive
            || !livePreviewMatches(core::TimeKeyType_Wave, QVector<int>{kWaveShapeChannel})) {
            return false;
        }
        // Re-apply the field's FINAL value through the same command, then close the
        // gesture: a commit after an undo mid-drag opens its own command inside here.
        previewWaveShape(aData);
        endLivePreview();
        return true;
    }

    bool KeyAccessor::previewChannelValues(
        core::TimeKeyType aType, const QVector<int>& aCreate, const QVector<int>& aWrite,
        const QVector<float>& aValues
    ) {
        if (!isValid() || aWrite.isEmpty() || aWrite.size() != aValues.size()
            || !core::TimeLine::usesChannelTracks(aType)) {
            return false;
        }
        for (int component : aWrite) {
            if (component < 0 || core::propertyChannelCount(aType) <= component)
                return false;
        }
        core::TimeLine& line = currline();
        for (int component : aWrite) {
            if (!line.channelTrack(aType, component))
                return false;
        }
        QVector<float> values;
        values.reserve(aValues.size());
        for (int i = 0; i < aWrite.size(); ++i) {
            const core::ChannelTrack* track = line.channelTrack(aType, aWrite.at(i));
            values.append(track->clamp(track->quantize(aValues.at(i))));
        }

        if (livePreviewMatches(aType, aWrite)) {
            if (!mLiveWrite.continues()) {
                // An undo/redo (or another edit) took the command off the top:
                // open a fresh gesture instead of corrupting the history.
                const QVector<int> create = aCreate;
                const QVector<int> write = aWrite;
                endLivePreview();
                return previewChannelValues(aType, create, write, aValues);
            }
            if (values == mLiveLast)
                return true;
            mLiveLast = values;
            return mLiveWrite.step([this, values] {
                mLiveWrite.commandAs<ChannelValueSetLiveCommand>()->modifyValue(values);
                return true;
            });
        }

        endLivePreview();

        // The property's OWN group decides whether it is animated: a keyed
        // blur radius must not turn a static wave edit into a key (and the
        // reverse), which is the pair the one-shot writers also test.
        bool keyed = mAutoKey;
        for (int component : liveGroupComponents(aType, aWrite.value(0))) {
            keyed = keyed || line.hasChannelKeys(aType, component);
        }

        core::TimeLineEvent targets;
        targets.setType(core::TimeLineEvent::Type_ChangeKeyValue);

        // The channel refs the gesture writes. STATIC: the base values. ANIMATED
        // / auto-key: the value of the key at the playhead, which the build hook
        // creates under the same macro (a frame-linked one materialises its
        // siblings too, so the key keeps the shape the one-shot writers give it).
        auto refs = std::make_shared<QVector<float*>>();
        auto previous = std::make_shared<QVector<float>>();

        if (!keyed) {
            targets.pushBaseValueTarget(*mTarget, aType);
            for (int component : aWrite) {
                core::ChannelTrack* track = line.channelTrack(aType, component);
                refs->append(&track->baseValueRef());
                previous->append(track->baseValue());
            }
            const bool began = mLiveWrite.begin(
                *mProject, mProject->commandStack(), liveEditName(aType), targets,
                [this, refs, previous, values]() -> cmnd::Base* {
                    auto* command = new ChannelValueSetLiveCommand(refs, values, *previous);
                    mProject->commandStack().push(command);
                    return command;
                }
            );
            if (!began)
                return false;
            mLiveActive = true;
            mLiveBase = true;
            mLiveType = aType;
            mLiveChannels = aWrite;
            mLiveLast = values;
            return true;
        }

        const int frame = getFrame();
        const bool linked = line.frameEditIsLinked(aType, frame);
        QVector<int> create = aCreate;
        if (linked) {
            for (int component : liveGroupComponents(aType, aWrite.value(0))) {
                if (!create.contains(component))
                    create.append(component);
            }
        }
        for (int component : create) {
            targets.pushTarget(*mTarget, core::TimeKeyPos(line, aType, frame, component));
        }

        const bool began = mLiveWrite.begin(
            *mProject, mProject->commandStack(), liveEditName(aType), targets,
            [this, &line, aType, aWrite, create, linked, frame, refs, previous, values]()
                -> cmnd::Base* {
                // The key POINTERS, not a keyAt() lookup: inside this macro the
                // pushers have not run yet, so the track does not hold the keys
                // it is about to hold.
                QVector<core::ChannelKey*> keys;
                keys.reserve(create.size());
                for (int component : create) {
                    core::ChannelKey* key = ensureChannelKey(
                        *mProject, *mTarget, aType, component, frame,
                        liveSeedValue(line, aType, component), linked, nullptr
                    );
                    if (!key)
                        return nullptr;
                    keys.append(key);
                }
                for (int component : aWrite) {
                    const int at = create.indexOf(component);
                    core::ChannelKey* key =
                        at >= 0 ? keys.at(at) : line.channelTrack(aType, component)->keyAt(frame);
                    if (!key)
                        return nullptr;
                    refs->append(&key->valueRef());
                    previous->append(key->value());
                }
                auto* command = new ChannelValueSetLiveCommand(refs, values, *previous);
                mProject->commandStack().push(command);
                return command;
            }
        );
        if (!began)
            return false;
        mLiveActive = true;
        mLiveBase = false;
        mLiveType = aType;
        mLiveChannels = aWrite;
        mLiveLast = values;
        return true;
    }

    bool KeyAccessor::previewImageOffset(int aComponent, float aValue) {
        if (!isValid() || aComponent < 0 || 2 <= aComponent)
            return false;
        core::TimeLine& line = currline();
        core::PropertyTrack* prop = line.property(core::TimeKeyType_Image);
        core::ChannelTrack* track = prop ? prop->channel(aComponent) : nullptr;
        if (!track)
            return false;
        const float value = track->clamp(track->quantize(aValue));

        if (livePreviewMatches(core::TimeKeyType_Image, aComponent)) {
            if (!mLiveWrite.continues()) {
                endLivePreview();
                return previewImageOffset(aComponent, aValue);
            }
            if (mLiveLast == QVector<float>{value})
                return true;
            mLiveLast = QVector<float>{value};
            return mLiveWrite.step([this, prop, aComponent, value] {
                if (mLiveBase) {
                    QVector2D next(prop->channel(0)->baseValue(), prop->channel(1)->baseValue());
                    if (aComponent == 0)
                        next.setX(value);
                    else
                        next.setY(value);
                    mLiveWrite.commandAs<ImageOffsetLiveCommand>()->modifyValue(next);
                } else {
                    mLiveWrite.commandAs<cmnd::ModifiableAssign<float>>()->modifyValue(value);
                }
                return true;
            });
        }

        endLivePreview();

        bool keyed = mAutoKey || !line.map(core::TimeKeyType_Image).isEmpty();
        for (int c = 0; c < 2; ++c) {
            keyed = keyed || line.hasChannelKeys(core::TimeKeyType_Image, c);
        }

        core::TimeLineEvent targets;
        targets.setType(core::TimeLineEvent::Type_ChangeKeyValue);

        if (!keyed) {
            targets.pushBaseValueTarget(*mTarget, core::TimeKeyType_Image);
            const QVector2D previousChannels(
                prop->channel(0)->baseValue(), prop->channel(1)->baseValue()
            );
            auto* baseKey = static_cast<core::ImageKey*>(
                line.baseValue(core::TimeKeyType_Image)
            );
            const QVector2D previousKey = baseKey ? baseKey->data().imageOffset() : QVector2D();
            QVector2D next = previousChannels;
            if (aComponent == 0)
                next.setX(value);
            else
                next.setY(value);
            auto sharedNext = std::make_shared<QVector2D>(next);
            const bool began = mLiveWrite.begin(
                *mProject, mProject->commandStack(), QStringLiteral("Update image offset"),
                targets,
                [this, &line, baseKey, sharedNext, previousChannels, previousKey]() -> cmnd::Base* {
                    auto* command = new ImageOffsetLiveCommand(
                        &line, baseKey, sharedNext, previousChannels, previousKey
                    );
                    mProject->commandStack().push(command);
                    return command;
                }
            );
            if (!began)
                return false;
            mLiveActive = true;
            mLiveBase = true;
            mLiveType = core::TimeKeyType_Image;
            mLiveChannels = QVector<int>{aComponent};
            mLiveLast = QVector<float>{value};
            return true;
        }

        const int frame = getFrame();
        targets.pushTarget(
            *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Image, frame, aComponent)
        );
        const bool began = mLiveWrite.begin(
            *mProject, mProject->commandStack(), QStringLiteral("Update image offset"), targets,
            [this, &line, aComponent, frame, value]() -> cmnd::Base* {
                bool created = false;
                core::ChannelKey* key = ensureChannelKey(
                    *mProject, *mTarget, core::TimeKeyType_Image, aComponent, frame,
                    liveSeedValue(line, core::TimeKeyType_Image, aComponent), false, &created
                );
                if (!key)
                    return nullptr;
                auto* command = new cmnd::ModifiableAssign<float>(&key->valueRef(), value);
                mProject->commandStack().push(command);
                return command;
            }
        );
        if (!began)
            return false;
        mLiveActive = true;
        mLiveBase = false;
        mLiveType = core::TimeKeyType_Image;
        mLiveChannels = QVector<int>{aComponent};
        mLiveLast = QVector<float>{value};
        return true;
    }

//-------------------------------------------------------------------------------------------------
#define ASSERT_AND_RETURN_INVALID_TARGET() \
    XC_ASSERT(isValid()); \
    if (!isValid()) \
        return;


    //-------------------------------------------------------------------------------------------------
    void KeyAccessor::assignDefaultDepth(float aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Depth)) {
            core::TimeLine* line = &currline();
            core::ChannelTrack* track = line->channelTrack(core::TimeKeyType_Depth, 0);
            if (!track) {
                return;
            }
            const float value = track->clamp(track->quantize(aNext));
            const float previous = track->baseValue();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update depth"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Depth);
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Delegatable(
                [line, value]() { line->setChannelBaseValue(core::TimeKeyType_Depth, 0, value); },
                [line, previous]() { line->setChannelBaseValue(core::TimeKeyType_Depth, 0, previous); }
            ));
            return;
        }

        auto key = (const core::DepthKey*)currline().baseValue(core::TimeKeyType_Depth);
        XC_PTR_ASSERT(key);
        core::DepthKey::Data newData = key->data();
        newData.setDepth(aNext);
        ctrl::TimeLineUtil::assignDepthKeyData(*mProject, *mTarget, core::TimeLine::kBaseValueIndex, newData);
    }

    void KeyAccessor::assignDefaultOpacity(float aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Opacity)) {
            core::TimeLine* line = &currline();
            core::ChannelTrack* track = line->channelTrack(core::TimeKeyType_Opacity, 0);
            if (!track) {
                return;
            }
            const float value = track->clamp(track->quantize(aNext));
            const float previous = track->baseValue();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update opacity"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Opacity);
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Delegatable(
                [line, value]() { line->setChannelBaseValue(core::TimeKeyType_Opacity, 0, value); },
                [line, previous]() { line->setChannelBaseValue(core::TimeKeyType_Opacity, 0, previous); }
            ));
            return;
        }

        auto key = (const core::OpacityKey*)currline().baseValue(core::TimeKeyType_Opacity);
        XC_PTR_ASSERT(key);
        core::OpacityKey::Data newData = key->data();
        newData.setOpacity(aNext);
        ctrl::TimeLineUtil::assignOpacityKeyData(*mProject, *mTarget, core::TimeLine::kBaseValueIndex, newData);
    }

    void KeyAccessor::assignDefaultHSV(QList<int> aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        auto key = (const core::HSVKey*)currline().baseValue(core::TimeKeyType_HSV);
        XC_PTR_ASSERT(key);
        core::HSVKey::Data newData = key->data();
        newData.setHSV(aNext);
        ctrl::TimeLineUtil::assignHSVKeyData(*mProject, *mTarget, core::TimeLine::kBaseValueIndex, newData);
    }

    void KeyAccessor::assignDefaultImageResource(img::ResourceNode& aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        ctrl::TimeLineUtil::assignImageKeyResource(*mProject, *mTarget, core::TimeLine::kBaseValueIndex, aNext);
    }

    void KeyAccessor::assignDefaultImageOffset(const QVector2D& aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        ctrl::TimeLineUtil::assignImageKeyOffset(*mProject, *mTarget, core::TimeLine::kBaseValueIndex, aNext);
    }

    void KeyAccessor::assignDefaultImageCellSize(int aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        ctrl::TimeLineUtil::assignImageKeyCellSize(*mProject, *mTarget, core::TimeLine::kBaseValueIndex, aNext);
    }

    //-------------------------------------------------------------------------------------------------
    void KeyAccessor::assignMoveEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Move)) {
            core::TimeLine& line = currline();
            bool animated = false;
            for (int c = 0; c < 4; ++c) {
                animated = animated || line.hasChannelKeys(core::TimeKeyType_Move, c);
            }
            if (!animated) {
                return;
            }
            const int frame = getFrame();
            const QVector2D pos = line.current().srt().pos();
            const QVector2D centroid = line.current().srt().centroid();
            const float values[4] = { pos.x(), pos.y(), centroid.x(), centroid.y() };
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update move key"));
            bool created = false;
            core::ChannelKey* keys[4] = {};
            for (int c = 0; c < 4; ++c) {
                keys[c] = ensureChannelKey(
                    *mProject, *mTarget, core::TimeKeyType_Move, c, frame, values[c], true, &created
                );
                if (!keys[c]) {
                    return;
                }
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            for (int c = 0; c < 4; ++c) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Move, frame, c)
                );
            }
            macro.grabListener(notifier);
            for (int c = 0; c < 4; ++c) {
                mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&keys[c]->easing(), aNext));
            }
            return;
        }

        const int frame = editFrame<core::MoveKey, core::TimeKeyType_Move>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::MoveKey, core::TimeKeyType_Move>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::MoveKey, core::TimeKeyType_Move>(*mTarget, frame);
        for (int component = 0; component < core::MoveKey::kComponents; ++component) {
            newData.easing(component) = aNext;
        }

        ctrl::TimeLineUtil::assignMoveKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignMoveSpline(int aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(0 <= aNext && aNext < core::MoveKey::SplineType_TERM);

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Move)) {
            core::TimeLine& line = currline();
            core::PropertyTrack* prop = line.property(core::TimeKeyType_Move);
            if (!prop) {
                return;
            }
            std::shared_ptr<core::StateKey> next(new core::MoveStateKey());
            static_cast<core::MoveStateKey*>(next.get())->setSpline(
                static_cast<core::MoveKey::SplineType>(aNext)
            );
            const core::StateKey* previousState = prop->state().baseState();
            std::shared_ptr<core::StateKey> previous(
                previousState ? previousState->cloneState() : nullptr
            );
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update move spline"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Move);
            macro.grabListener(notifier);
            core::PropertyTrack* live = prop;
            // Each exec/redo builds a fresh state from the captured value: undo
            // may have cleared the base state (and deleted the previous object).
            mProject->commandStack().push(new cmnd::Delegatable(
                [live, next]() {
                    live->state().setBaseState(
                        std::unique_ptr<core::StateKey>(next->cloneState())
                    );
                },
                [live, prevState = std::move(previous)]() {
                    live->state().setBaseState(std::unique_ptr<core::StateKey>(
                        prevState ? prevState->cloneState() : nullptr
                    ));
                }
            ));
            return;
        }

        const int frame = editFrame<core::MoveKey, core::TimeKeyType_Move>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::MoveKey, core::TimeKeyType_Move>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::MoveKey, core::TimeKeyType_Move>(*mTarget, frame);
        newData.setSpline((core::MoveKey::SplineType)aNext);

        ctrl::TimeLineUtil::assignMoveKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignMovePosition(const QVector2D& aNewPos, int aComponent) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (aComponent == 0 && finishLivePreview(core::TimeKeyType_Move, 0, aNewPos.x()))
            return;
        if (aComponent == 1 && finishLivePreview(core::TimeKeyType_Move, 1, aNewPos.y()))
            return;

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Move)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* x = line.channelTrack(core::TimeKeyType_Move, 0);
            core::ChannelTrack* y = line.channelTrack(core::TimeKeyType_Move, 1);
            if (!x || !y) {
                return;
            }
            const QVector2D value(
                x->clamp(x->quantize(aNewPos.x())), y->clamp(y->quantize(aNewPos.y()))
            );
            const bool keyed = line.hasChannelKeys(core::TimeKeyType_Move, 0)
                || line.hasChannelKeys(core::TimeKeyType_Move, 1);
            if (!keyed && !mAutoKey) {
                const QVector2D previous(x->baseValue(), y->baseValue());
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update position"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Move);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, value]() {
                        live->setChannelBaseValue(core::TimeKeyType_Move, 0, value.x());
                        live->setChannelBaseValue(core::TimeKeyType_Move, 1, value.y());
                    },
                    [live, previous]() {
                        live->setChannelBaseValue(core::TimeKeyType_Move, 0, previous.x());
                        live->setChannelBaseValue(core::TimeKeyType_Move, 1, previous.y());
                    }
                ));
                return;
            }
            const int frame = getFrame();
            const bool whole = aComponent < 0 || line.frameEditIsLinked(core::TimeKeyType_Move, frame);
            if (whole) {
                const QVector2D pos = line.current().srt().pos();
                const float values[2] = { pos.x(), pos.y() };
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update move key"));
                bool created = false;
                core::ChannelKey* keys[2] = {};
                for (int c = 0; c < 2; ++c) {
                    keys[c] = ensureChannelKey(
                        *mProject, *mTarget, core::TimeKeyType_Move, c, frame, values[c], true, &created
                    );
                    if (!keys[c]) {
                        return;
                    }
                }
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                                  : core::TimeLineEvent::Type_ChangeKeyValue);
                for (int c = 0; c < 2; ++c) {
                    notifier->event().pushTarget(
                        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Move, frame, c)
                    );
                }
                macro.grabListener(notifier);
                mProject->commandStack().push(new cmnd::Assign<float>(&keys[0]->valueRef(), value.x()));
                mProject->commandStack().push(new cmnd::Assign<float>(&keys[1]->valueRef(), value.y()));
                return;
            }
            const int component = aComponent == 0 ? 0 : 1;
            const float seed = component == 0 ? value.x() : value.y();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update move channel key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Move, component, frame, seed, false, &created
            );
            if (!key) return;
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Move, frame, component)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), seed));
            return;
        }

        const int frame = editFrame<core::MoveKey, core::TimeKeyType_Move>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::MoveKey, core::TimeKeyType_Move>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::MoveKey, core::TimeKeyType_Move>(*mTarget, frame);
        newData.setPos(aNewPos);

        ctrl::TimeLineUtil::assignMoveKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignMoveCentroid(const QVector2D& aNewCentroid, int aComponent) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (aComponent == 2 && finishLivePreview(core::TimeKeyType_Move, 2, aNewCentroid.x()))
            return;
        if (aComponent == 3 && finishLivePreview(core::TimeKeyType_Move, 3, aNewCentroid.y()))
            return;

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Move)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* x = line.channelTrack(core::TimeKeyType_Move, 2);
            core::ChannelTrack* y = line.channelTrack(core::TimeKeyType_Move, 3);
            if (!x || !y) {
                return;
            }
            const QVector2D value(
                x->clamp(x->quantize(aNewCentroid.x())), y->clamp(y->quantize(aNewCentroid.y()))
            );
            const bool keyed = line.hasChannelKeys(core::TimeKeyType_Move, 2)
                || line.hasChannelKeys(core::TimeKeyType_Move, 3);
            if (!keyed && !mAutoKey) {
                const QVector2D previous(x->baseValue(), y->baseValue());
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update centroid"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Move);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, value]() {
                        live->setChannelBaseValue(core::TimeKeyType_Move, 2, value.x());
                        live->setChannelBaseValue(core::TimeKeyType_Move, 3, value.y());
                    },
                    [live, previous]() {
                        live->setChannelBaseValue(core::TimeKeyType_Move, 2, previous.x());
                        live->setChannelBaseValue(core::TimeKeyType_Move, 3, previous.y());
                    }
                ));
                return;
            }
            const int frame = getFrame();
            const bool whole = aComponent < 0
                || line.frameEditIsLinked(core::TimeKeyType_Move, frame);
            if (whole) {
                const QVector2D centroid = line.current().srt().centroid();
                const float values[2] = { centroid.x(), centroid.y() };
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update centroid key"));
                bool created = false;
                core::ChannelKey* keys[2] = {};
                for (int i = 0; i < 2; ++i) {
                    keys[i] = ensureChannelKey(
                        *mProject, *mTarget, core::TimeKeyType_Move, 2 + i, frame, values[i], true, &created
                    );
                    if (!keys[i]) {
                        return;
                    }
                }
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                                  : core::TimeLineEvent::Type_ChangeKeyValue);
                for (int i = 0; i < 2; ++i) {
                    notifier->event().pushTarget(
                        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Move, frame, 2 + i)
                    );
                }
                macro.grabListener(notifier);
                mProject->commandStack().push(
                    new cmnd::Assign<float>(&keys[0]->valueRef(), value.x())
                );
                mProject->commandStack().push(
                    new cmnd::Assign<float>(&keys[1]->valueRef(), value.y())
                );
                return;
            }
            const int component = aComponent == 2 ? 2 : 3;
            const float seed = component == 2 ? value.x() : value.y();
            cmnd::ScopedMacro macro(
                mProject->commandStack(), QStringLiteral("Update centroid channel key")
            );
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Move, component, frame, seed, false, &created
            );
            if (!key) return;
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Move, frame, component)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), seed));
            return;
        }

        const int frame = editFrame<core::MoveKey, core::TimeKeyType_Move>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::MoveKey, core::TimeKeyType_Move>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::MoveKey, core::TimeKeyType_Move>(*mTarget, frame);
        newData.setCentroid(aNewCentroid);

        ctrl::TimeLineUtil::assignMoveKeyData(*mProject, *mTarget, frame, newData);
    }

    //-------------------------------------------------------------------------------------------------
    void KeyAccessor::assignRotateEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Rotate)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Rotate, 0);
            if (!track || !line.hasChannelKeys(core::TimeKeyType_Rotate, 0)) {
                return;
            }
            const int frame = getFrame();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update rotation key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Rotate, 0, frame,
                line.current().srt().rotate(), true, &created
            );
            if (!key) {
                return;
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Rotate, frame, 0)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
            return;
        }

        const int frame = editFrame<core::RotateKey, core::TimeKeyType_Rotate>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::RotateKey, core::TimeKeyType_Rotate>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::RotateKey, core::TimeKeyType_Rotate>(*mTarget, frame);
        for (int component = 0; component < core::RotateKey::kComponents; ++component) {
            newData.easing(component) = aNext;
        }

        ctrl::TimeLineUtil::assignRotateKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignRotateAngle(float aAngle) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (finishLivePreview(core::TimeKeyType_Rotate, 0, aAngle))
            return;

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Rotate)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Rotate, 0);
            if (!track) {
                return;
            }
            const float value = track->clamp(track->quantize(aAngle));
            if (!line.hasChannelKeys(core::TimeKeyType_Rotate, 0) && !mAutoKey) {
                const float previous = track->baseValue();
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update rotation"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Rotate);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, value]() { live->setChannelBaseValue(core::TimeKeyType_Rotate, 0, value); },
                    [live, previous]() { live->setChannelBaseValue(core::TimeKeyType_Rotate, 0, previous); }
                ));
                return;
            }
            const int frame = getFrame();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update rotation key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Rotate, 0, frame,
                line.current().srt().rotate(), true, &created
            );
            if (!key) {
                return;
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Rotate, frame, 0)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), value));
            return;
        }

        const int frame = editFrame<core::RotateKey, core::TimeKeyType_Rotate>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::RotateKey, core::TimeKeyType_Rotate>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::RotateKey, core::TimeKeyType_Rotate>(*mTarget, frame);
        newData.setRotate(aAngle);

        ctrl::TimeLineUtil::assignRotateKeyData(*mProject, *mTarget, frame, newData);
    }

    //-------------------------------------------------------------------------------------------------
    void KeyAccessor::assignScaleEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Scale)) {
            core::TimeLine& line = currline();
            if (!line.hasChannelKeys(core::TimeKeyType_Scale, 0)
                && !line.hasChannelKeys(core::TimeKeyType_Scale, 1)) {
                return;
            }
            const int frame = getFrame();
            const QVector2D current = line.current().srt().scale();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update scale key"));
            bool created = false;
            core::ChannelKey* x = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Scale, 0, frame, current.x(), true, &created
            );
            core::ChannelKey* y = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Scale, 1, frame, current.y(), true, &created
            );
            if (!x || !y) {
                return;
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            for (int component = 0; component < 2; ++component) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Scale, frame, component)
                );
            }
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&x->easing(), aNext));
            mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&y->easing(), aNext));
            return;
        }

        const int frame = editFrame<core::ScaleKey, core::TimeKeyType_Scale>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::ScaleKey, core::TimeKeyType_Scale>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::ScaleKey, core::TimeKeyType_Scale>(*mTarget, frame);
        for (int component = 0; component < core::ScaleKey::kComponents; ++component) {
            newData.easing(component) = aNext;
        }
        ctrl::TimeLineUtil::assignScaleKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignScaleRate(const QVector2D& aNewScale, int aComponent) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (aComponent == 0 && finishLivePreview(core::TimeKeyType_Scale, 0, aNewScale.x()))
            return;
        if (aComponent == 1 && finishLivePreview(core::TimeKeyType_Scale, 1, aNewScale.y()))
            return;

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Scale)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* xTrack = line.channelTrack(core::TimeKeyType_Scale, 0);
            core::ChannelTrack* yTrack = line.channelTrack(core::TimeKeyType_Scale, 1);
            if (!xTrack || !yTrack) {
                return;
            }
            const QVector2D value(
                xTrack->clamp(xTrack->quantize(aNewScale.x())),
                yTrack->clamp(yTrack->quantize(aNewScale.y()))
            );
            const bool keyed = line.hasChannelKeys(core::TimeKeyType_Scale, 0)
                || line.hasChannelKeys(core::TimeKeyType_Scale, 1);
            if (!keyed && !mAutoKey) {
                const QVector2D previous(xTrack->baseValue(), yTrack->baseValue());
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update scale"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Scale);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, value]() {
                        live->setChannelBaseValue(core::TimeKeyType_Scale, 0, value.x());
                        live->setChannelBaseValue(core::TimeKeyType_Scale, 1, value.y());
                    },
                    [live, previous]() {
                        live->setChannelBaseValue(core::TimeKeyType_Scale, 0, previous.x());
                        live->setChannelBaseValue(core::TimeKeyType_Scale, 1, previous.y());
                    }
                ));
                return;
            }

            const int frame = getFrame();
            const bool whole = aComponent < 0 || line.frameEditIsLinked(core::TimeKeyType_Scale, frame);
            if (whole) {
                const QVector2D current = line.current().srt().scale();
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update scale key"));
                bool created = false;
                core::ChannelKey* x = ensureChannelKey(
                    *mProject, *mTarget, core::TimeKeyType_Scale, 0, frame, current.x(), true, &created
                );
                core::ChannelKey* y = ensureChannelKey(
                    *mProject, *mTarget, core::TimeKeyType_Scale, 1, frame, current.y(), true, &created
                );
                if (!x || !y) {
                    return;
                }
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                                  : core::TimeLineEvent::Type_ChangeKeyValue);
                for (int component = 0; component < 2; ++component) {
                    notifier->event().pushTarget(
                        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Scale, frame, component)
                    );
                }
                macro.grabListener(notifier);
                mProject->commandStack().push(new cmnd::Assign<float>(&x->valueRef(), value.x()));
                mProject->commandStack().push(new cmnd::Assign<float>(&y->valueRef(), value.y()));
                return;
            }
            const int component = aComponent == 0 ? 0 : 1;
            const float seed = component == 0 ? value.x() : value.y();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update scale channel key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Scale, component, frame, seed, false, &created
            );
            if (!key) return;
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Scale, frame, component)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), seed));
            return;
        }

        const int frame = editFrame<core::ScaleKey, core::TimeKeyType_Scale>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::ScaleKey, core::TimeKeyType_Scale>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::ScaleKey, core::TimeKeyType_Scale>(*mTarget, frame);
        newData.setScale(aNewScale);

        ctrl::TimeLineUtil::assignScaleKeyData(*mProject, *mTarget, frame, newData);
    }

    //-------------------------------------------------------------------------------------------------
    void KeyAccessor::assignDepthEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Depth)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Depth, 0);
            if (!track || !line.hasChannelKeys(core::TimeKeyType_Depth, 0)) {
                return;
            }
            const int frame = getFrame();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update depth key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Depth, 0, frame,
                line.current().depth(), true, &created
            );
            if (!key) {
                return;
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Depth, frame, 0)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
            return;
        }

        const int frame = editFrame<core::DepthKey, core::TimeKeyType_Depth>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::DepthKey, core::TimeKeyType_Depth>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::DepthKey, core::TimeKeyType_Depth>(*mTarget, frame);
        for (int component = 0; component < core::DepthKey::kComponents; ++component) {
            newData.easing(component) = aNext;
        }

        ctrl::TimeLineUtil::assignDepthKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignDepthPosition(float aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (finishLivePreview(core::TimeKeyType_Depth, 0, aNext))
            return;

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Depth)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Depth, 0);
            if (!track) {
                return;
            }
            const float value = track->clamp(track->quantize(aNext));
            if (!line.hasChannelKeys(core::TimeKeyType_Depth, 0) && !mAutoKey) {
                const float previous = track->baseValue();
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update depth"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Depth);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, value]() { live->setChannelBaseValue(core::TimeKeyType_Depth, 0, value); },
                    [live, previous]() { live->setChannelBaseValue(core::TimeKeyType_Depth, 0, previous); }
                ));
                return;
            }
            const int frame = getFrame();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update depth key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Depth, 0, frame,
                line.current().depth(), true, &created
            );
            if (!key) {
                return;
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Depth, frame, 0)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), value));
            return;
        }

        const int frame = editFrame<core::DepthKey, core::TimeKeyType_Depth>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::DepthKey, core::TimeKeyType_Depth>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::DepthKey, core::TimeKeyType_Depth>(*mTarget, frame);
        newData.setDepth(aNext);

        ctrl::TimeLineUtil::assignDepthKeyData(*mProject, *mTarget, frame, newData);
    }

    //-------------------------------------------------------------------------------------------------
    void KeyAccessor::assignOpacity(float aOpacity) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (finishLivePreview(core::TimeKeyType_Opacity, 0, aOpacity))
            return;

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Opacity)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Opacity, 0);
            if (!track) {
                return;
            }
            const float value = track->clamp(track->quantize(aOpacity));

            if (!line.hasChannelKeys(core::TimeKeyType_Opacity, 0) && !mAutoKey) {
                // Static: the channel's base value is the edited value. The
                // undoable command carries both sides, like every other edit.
                const float previous = track->baseValue();
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update opacity"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Opacity);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, value]() { live->setChannelBaseValue(core::TimeKeyType_Opacity, 0, value); },
                    [live, previous]() { live->setChannelBaseValue(core::TimeKeyType_Opacity, 0, previous); }
                ));
                return;
            }

            const int frame = getFrame();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update opacity key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Opacity, 0, frame,
                line.current().opacity().opacity(), true, &created
            );
            if (!key) {
                return;
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(*mTarget, core::TimeKeyPos(line, core::TimeKeyType_Opacity, frame, 0));
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), value));
            return;
        }

        const int frame = editFrame<core::OpacityKey, core::TimeKeyType_Opacity>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::OpacityKey, core::TimeKeyType_Opacity>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::OpacityKey, core::TimeKeyType_Opacity>(*mTarget, frame);
        newData.setOpacity(aOpacity);

        ctrl::TimeLineUtil::assignOpacityKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignHSV(int aValue, QString aType) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        const int component = aType == QLatin1String("hue") ? 0
            : aType == QLatin1String("sat")                 ? 1
            : aType == QLatin1String("val")                 ? 2
                                                            : -1;
        if (component >= 0 && finishLivePreview(core::TimeKeyType_HSV, component, float(aValue)))
            return;

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_HSV)) {
            core::TimeLine& line = currline();
            if (aType == QLatin1String("abs")) {
                core::PropertyTrack* prop = line.property(core::TimeKeyType_HSV);
                if (!prop) return;
                const core::StateKey* previousState = prop->state().baseState();
                std::shared_ptr<core::StateKey> previous(
                    previousState ? previousState->cloneState() : nullptr
                );
                std::shared_ptr<core::StateKey> next(new core::HSVStateKey());
                static_cast<core::HSVStateKey*>(next.get())->setAbsolute(aValue != 0);
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update HSV mode"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_HSV);
                macro.grabListener(notifier);
                core::PropertyTrack* live = prop;
                // Each exec/redo builds a fresh state from the captured value:
                // undo may have cleared the base state (and deleted the
                // previous object).
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, next]() {
                        live->state().setBaseState(
                            std::unique_ptr<core::StateKey>(next->cloneState())
                        );
                    },
                    [live, prevState = std::move(previous)]() {
                        live->state().setBaseState(std::unique_ptr<core::StateKey>(
                            prevState ? prevState->cloneState() : nullptr
                        ));
                    }
                ));
                return;
            }
            int component = 0;
            if (aType == QLatin1String("sat")) component = 1;
            else if (aType == QLatin1String("val")) component = 2;
            bool keyed = false;
            for (int c = 0; c < 3; ++c) {
                keyed = keyed || line.hasChannelKeys(core::TimeKeyType_HSV, c);
            }
            if (!keyed && !mAutoKey) {
                const float previous = line.channelBaseValue(core::TimeKeyType_HSV, component);
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update HSV"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_HSV);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, component, aValue]() { live->setChannelBaseValue(core::TimeKeyType_HSV, component, float(aValue)); },
                    [live, component, previous]() { live->setChannelBaseValue(core::TimeKeyType_HSV, component, previous); }
                ));
                return;
            }
            const int frame = getFrame();
            const QList<int> current = line.current().hsv().hsv();
            const bool whole = line.frameEditIsLinked(core::TimeKeyType_HSV, frame);
            if (whole) {
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update HSV key"));
                bool created = false;
                core::ChannelKey* keys[3] = {
                    ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_HSV, 0, frame, float(current.value(0)), true, &created),
                    ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_HSV, 1, frame, float(current.value(1, 100)), true, &created),
                    ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_HSV, 2, frame, float(current.value(2, 100)), true, &created),
                };
                if (!keys[0] || !keys[1] || !keys[2]) return;
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                                  : core::TimeLineEvent::Type_ChangeKeyValue);
                for (int c = 0; c < 3; ++c) {
                    notifier->event().pushTarget(
                        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_HSV, frame, c)
                    );
                }
                macro.grabListener(notifier);
                mProject->commandStack().push(
                    new cmnd::Assign<float>(&keys[component]->valueRef(), float(aValue))
                );
                return;
            }
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update HSV channel key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_HSV, component, frame,
                float(current.value(component, component == 0 ? 0 : 100)), false, &created
            );
            if (!key) return;
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_HSV, frame, component)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), float(aValue)));
            return;
        }

        const int frame = editFrame<core::HSVKey, core::TimeKeyType_HSV>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::HSVKey, core::TimeKeyType_HSV>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::HSVKey, core::TimeKeyType_HSV>(*mTarget, frame);
        if (aType == QLatin1String("hue")) {
            newData.setHue(aValue);
        } else if (aType == QLatin1String("sat")) {
            newData.setSaturation(aValue);
        } else if (aType == QLatin1String("val")) {
            newData.setValue(aValue);
        } else if (aType == QLatin1String("abs")) {
            newData.setAbsolute(aValue);
        }

        ctrl::TimeLineUtil::assignHSVKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignOpacityEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Opacity)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Opacity, 0);
            if (!track || !line.hasChannelKeys(core::TimeKeyType_Opacity, 0)) {
                return;
            }
            const int frame = getFrame();
            core::ChannelKey* key = track->keyAt(frame);
            if (!key) {
                return;
            }
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update opacity key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(*mTarget, core::TimeKeyPos(line, core::TimeKeyType_Opacity, frame, 0));
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
            return;
        }

        const int frame = editFrame<core::OpacityKey, core::TimeKeyType_Opacity>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::OpacityKey, core::TimeKeyType_Opacity>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::OpacityKey, core::TimeKeyType_Opacity>(*mTarget, frame);
        for (int component = 0; component < core::OpacityKey::kComponents; ++component) {
            newData.easing(component) = aNext;
        }

        ctrl::TimeLineUtil::assignOpacityKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignHSVEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_HSV)) {
            core::TimeLine& line = currline();
            bool keyed = false;
            for (int c = 0; c < 3; ++c) keyed = keyed || line.hasChannelKeys(core::TimeKeyType_HSV, c);
            if (!keyed) return;
            const int frame = getFrame();
            const QList<int> current = line.current().hsv().hsv();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update HSV key"));
            bool created = false;
            core::ChannelKey* keys[3] = {
                ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_HSV, 0, frame, float(current.value(0)), true, &created),
                ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_HSV, 1, frame, float(current.value(1, 100)), true, &created),
                ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_HSV, 2, frame, float(current.value(2, 100)), true, &created),
            };
            if (!keys[0] || !keys[1] || !keys[2]) return;
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            for (int c = 0; c < 3; ++c) {
                notifier->event().pushTarget(*mTarget, core::TimeKeyPos(line, core::TimeKeyType_HSV, frame, c));
            }
            macro.grabListener(notifier);
            for (int c = 0; c < 3; ++c) {
                mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&keys[c]->easing(), aNext));
            }
            return;
        }

        const int frame = editFrame<core::HSVKey, core::TimeKeyType_HSV>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::HSVKey, core::TimeKeyType_HSV>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::HSVKey, core::TimeKeyType_HSV>(*mTarget, frame);
        for (int component = 0; component < core::HSVKey::kComponents; ++component) {
            newData.easing(component) = aNext;
        }

        ctrl::TimeLineUtil::assignHSVKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignPoseEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());
        ctrl::TimeLineUtil::assignPoseKeyEasing(*mProject, *mTarget, getFrame(), aNext);
    }

    void KeyAccessor::assignFFDEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());
        ctrl::TimeLineUtil::assignFFDKeyEasing(*mProject, *mTarget, getFrame(), aNext);
    }

    void KeyAccessor::assignImageResource(img::ResourceNode& aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        const int frame = editFrame<core::ImageKey, core::TimeKeyType_Image>(currline(), getFrame(), false);
        ctrl::TimeLineUtil::assignImageKeyResource(*mProject, *mTarget, frame, aNext);
    }

    void KeyAccessor::assignImageOffset(const QVector2D& aNext, int aComponent) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (aComponent == 0 && finishLivePreview(core::TimeKeyType_Image, 0, aNext.x()))
            return;
        if (aComponent == 1 && finishLivePreview(core::TimeKeyType_Image, 1, aNext.y()))
            return;

        core::TimeLine& line = currline();
        const core::PropertyTrack* prop = line.property(core::TimeKeyType_Image);
        const bool animated = !line.map(core::TimeKeyType_Image).isEmpty()
            || (prop && (!prop->channel(0)->isEmpty() || !prop->channel(1)->isEmpty()))
            || mAutoKey;
        const int frame = animated ? getFrame() : core::TimeLine::kBaseValueIndex;
        ctrl::TimeLineUtil::assignImageKeyOffset(*mProject, *mTarget, frame, aNext, aComponent);
    }

    void KeyAccessor::assignImageCellSize(int aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        const int frame = editFrame<core::ImageKey, core::TimeKeyType_Image>(currline(), getFrame(), false);
        ctrl::TimeLineUtil::assignImageKeyCellSize(*mProject, *mTarget, frame, aNext);
    }

    void KeyAccessor::removeKey(core::TimeKeyType aType) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        const int frame = getFrame();

        if (core::TimeLine::usesChannelTracks(aType)) {
            core::TimeLine* line = &currline();
            QVector<int> components;
            for (int component = 0; component < core::propertyChannelCount(aType); ++component) {
                const core::ChannelTrack* track = line->channelTrack(aType, component);
                if (track && track->hasKey(frame)) {
                    components.append(component);
                }
            }
            if (components.isEmpty()) {
                return;
            }
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Remove key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
            for (int component : components) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(*line, aType, frame, component)
                );
            }
            macro.grabListener(notifier);
            for (int component : components) {
                mProject->commandStack().push(line->createChannelRemover(aType, component, frame, true));
            }
            return;
        }

        if (!currline().hasTimeKey(aType, frame))
            return;
        cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Remove key"));
        auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
        notifier->event().setType(core::TimeLineEvent::Type_RemoveKey);
        notifier->event().pushTarget(*mTarget, aType, frame);
        macro.grabListener(notifier);
        mProject->commandStack().push(currline().createRemover(aType, frame, true));
    }

    //-------------------------------------------------------------------------------------------------

    template<typename T>
    void assignParam(T* key) {
        // One reader of the stored defaults, so a retired Auto default becomes
        // the automatic (CLAMPED) pair and every new-key path agrees.
        const util::Easing::Param aNext = util::Easing::defaultParam();
        // A new key starts with every component on the same default curve; each
        // component then owns its own copy, so editing one cannot warp another.
        for (int component = 0; component < T::kComponents; ++component) {
            key->data().easing(component) = aNext;
        }
    }

    //-------------------------------------------------------------------------------------------------

    util::Easing::AutoContext autoContextOf(
        const core::TimeLineEvent::Target& aTarget, const core::TimeKey& aKey, int aComponent) {
        const core::TimeLine* line = aTarget.pos.line();
        if (!line)
            return util::Easing::AutoContext();

        if (core::TimeLine::usesChannelTracks(aTarget.pos.type())) {
            const core::ChannelTrack* track =
                line->channelTrack(aTarget.pos.type(), aComponent);
            if (!track) {
                return util::Easing::AutoContext();
            }
            const core::ChannelKey* from = track->keyAt(aKey.frame());
            if (!from) {
                return util::Easing::AutoContext();
            }
            const core::ChannelKey* to = track->keyAfter(aKey.frame());
            if (!to) {
                return util::Easing::AutoContext(); // a lane's last key has no segment
            }
            const core::ChannelKey* prev = track->keyBeforeOrAt(aKey.frame() - 1);
            const core::ChannelKey* next = track->keyAfter(to->frame());
            return core::autoEasingContext(*from, *to, aComponent, prev, next);
        }

        const core::TimeLine::MapType& map = line->map(aTarget.pos.type());
        auto from = map.constFind(aKey.frame());
        if (from == map.constEnd())
            return util::Easing::AutoContext();
        auto to = from;
        ++to;
        if (to == map.constEnd())
            return util::Easing::AutoContext(); // a lane's last key has no segment to shape

        const core::TimeKey* prev = nullptr;
        if (from != map.constBegin()) {
            auto p = from;
            --p;
            prev = p.value();
        }
        const core::TimeKey* next = nullptr;
        {
            auto n = to;
            ++n;
            if (n != map.constEnd())
                next = n.value();
        }
        return core::autoEasingContext(*from.value(), *to.value(), aComponent, prev, next);
    }

    //-------------------------------------------------------------------------------------------------

    void KeyAccessor::knockNewMove() {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Move)) {
            core::TimeLine& line = currline();
            const int frame = getFrame();
            const QVector2D currentPos = line.current().srt().pos();
            const QVector2D currentCentroid = line.current().srt().centroid();
            const float values[4] = {
                line.hasChannelKeys(core::TimeKeyType_Move, 0) ? currentPos.x()
                                                               : line.channelBaseValue(core::TimeKeyType_Move, 0),
                line.hasChannelKeys(core::TimeKeyType_Move, 1) ? currentPos.y()
                                                               : line.channelBaseValue(core::TimeKeyType_Move, 1),
                line.hasChannelKeys(core::TimeKeyType_Move, 2) ? currentCentroid.x()
                                                               : line.channelBaseValue(core::TimeKeyType_Move, 2),
                line.hasChannelKeys(core::TimeKeyType_Move, 3) ? currentCentroid.y()
                                                               : line.channelBaseValue(core::TimeKeyType_Move, 3),
            };
            core::ChannelTrack* tracks[4] = {};
            for (int c = 0; c < 4; ++c) {
                tracks[c] = line.channelTrack(core::TimeKeyType_Move, c);
                if (!tracks[c] || tracks[c]->hasKey(frame)) {
                    return;
                }
            }
            core::ChannelKey* keys[4] = {};
            for (int c = 0; c < 4; ++c) {
                keys[c] = new core::ChannelKey(core::TimeKeyType_Move, c);
                keys[c]->setFrame(frame);
                keys[c]->setValue(tracks[c]->clamp(tracks[c]->quantize(values[c])));
                keys[c]->easing() = util::Easing::defaultParam();
            }
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new move key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            for (int c = 0; c < 4; ++c) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Move, frame, c)
                );
            }
            macro.grabListener(notifier);
            auto& stack = mProject->commandStack();
            for (int c = 0; c < 4; ++c) {
                stack.push(new cmnd::GrabNewObject<core::ChannelKey>(keys[c]));
                stack.push(line.createChannelPusher(core::TimeKeyType_Move, c, frame, keys[c]));
            }
            return;
        }

        auto newKey = new core::MoveKey();
        newKey->setPos(currline().current().srt().pos());
        newKey->setCentroid(currline().current().srt().centroid());
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewMoveKey(*mProject, *mTarget, getFrame(), newKey);
    }
    void KeyAccessor::knockNewRotate() {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Rotate)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Rotate, 0);
            const int frame = getFrame();
            if (!track || track->hasKey(frame)) {
                return;
            }
            auto* key = new core::ChannelKey(core::TimeKeyType_Rotate, 0);
            key->setValue(track->clamp(track->quantize(line.current().srt().rotate())));
            key->easing() = util::Easing::defaultParam();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new rotation key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Rotate, frame, 0)
            );
            macro.grabListener(notifier);
            auto& stack = mProject->commandStack();
            stack.push(new cmnd::GrabNewObject<core::ChannelKey>(key));
            stack.push(line.createChannelPusher(core::TimeKeyType_Rotate, 0, frame, key));
            return;
        }

        auto newKey = new core::RotateKey();
        newKey->setRotate(currline().current().srt().rotate());
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewRotateKey(*mProject, *mTarget, getFrame(), newKey);
    }
    void KeyAccessor::knockNewScale() {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Scale)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* xTrack = line.channelTrack(core::TimeKeyType_Scale, 0);
            core::ChannelTrack* yTrack = line.channelTrack(core::TimeKeyType_Scale, 1);
            const int frame = getFrame();
            if (!xTrack || !yTrack || xTrack->hasKey(frame) || yTrack->hasKey(frame)) {
                return;
            }
            const QVector2D value = line.current().srt().scale();
            auto* x = new core::ChannelKey(core::TimeKeyType_Scale, 0);
            x->setFrame(frame);
            x->setValue(xTrack->clamp(xTrack->quantize(value.x())));
            x->easing() = util::Easing::defaultParam();
            auto* y = new core::ChannelKey(core::TimeKeyType_Scale, 1);
            y->setFrame(frame);
            y->setValue(yTrack->clamp(yTrack->quantize(value.y())));
            y->easing() = util::Easing::defaultParam();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new scale key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            for (int component = 0; component < 2; ++component) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Scale, frame, component)
                );
            }
            macro.grabListener(notifier);
            auto& stack = mProject->commandStack();
            stack.push(new cmnd::GrabNewObject<core::ChannelKey>(x));
            stack.push(new cmnd::GrabNewObject<core::ChannelKey>(y));
            stack.push(line.createChannelPusher(core::TimeKeyType_Scale, 0, frame, x));
            stack.push(line.createChannelPusher(core::TimeKeyType_Scale, 1, frame, y));
            return;
        }

        auto newKey = new core::ScaleKey();
        newKey->setScale(currline().current().srt().scale());
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewScaleKey(*mProject, *mTarget, getFrame(), newKey);
    }

    void KeyAccessor::knockNewDepth() {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Depth)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Depth, 0);
            const int frame = getFrame();
            if (!track || track->hasKey(frame)) {
                return;
            }
            auto* key = new core::ChannelKey(core::TimeKeyType_Depth, 0);
            key->setValue(track->clamp(track->quantize(line.current().depth())));
            key->easing() = util::Easing::defaultParam();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new depth key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Depth, frame, 0)
            );
            macro.grabListener(notifier);
            auto& stack = mProject->commandStack();
            stack.push(new cmnd::GrabNewObject<core::ChannelKey>(key));
            stack.push(line.createChannelPusher(core::TimeKeyType_Depth, 0, frame, key));
            return;
        }

        auto newKey = new core::DepthKey();
        newKey->setDepth(currline().current().depth());
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewDepthKey(*mProject, *mTarget, getFrame(), newKey);
    }

    void KeyAccessor::knockNewOpacity() {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Opacity)) {
            core::TimeLine& line = currline();
            core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Opacity, 0);
            const int frame = getFrame();
            if (!track || track->hasKey(frame)) {
                return;
            }
            auto* key = new core::ChannelKey(core::TimeKeyType_Opacity, 0);
            key->setValue(track->clamp(track->quantize(line.current().opacity().opacity())));
            key->easing() = util::Easing::defaultParam();

            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new opacity key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Opacity, frame, 0)
            );
            macro.grabListener(notifier);

            auto& stack = mProject->commandStack();
            stack.push(new cmnd::GrabNewObject<core::ChannelKey>(key));
            stack.push(line.createChannelPusher(core::TimeKeyType_Opacity, 0, frame, key));
            return;
        }

        auto newKey = new core::OpacityKey();
        newKey->data() = currline().current().opacity();
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewOpacityKey(*mProject, *mTarget, getFrame(), newKey);
    }

    void KeyAccessor::knockNewHSV() {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_HSV)) {
            core::TimeLine& line = currline();
            const int frame = getFrame();
            if (line.hasChannelKey(core::TimeKeyType_HSV, 0, frame)) return;
            const QList<int> values = line.current().hsv().hsv();
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new HSV key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            for (int c = 0; c < 3; ++c) {
                notifier->event().pushTarget(*mTarget, core::TimeKeyPos(line, core::TimeKeyType_HSV, frame, c));
            }
            macro.grabListener(notifier);
            for (int c = 0; c < 3; ++c) {
                auto* key = new core::ChannelKey(core::TimeKeyType_HSV, c);
                key->setFrame(frame);
                key->setValue(float(values.value(c, c == 0 ? 0 : 100)));
                key->easing() = util::Easing::defaultParam();
                mProject->commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
                mProject->commandStack().push(line.createChannelPusher(core::TimeKeyType_HSV, c, frame, key));
            }
            return;
        }

        auto newKey = new core::HSVKey();
        newKey->data() = currline().current().hsv();
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewHSVKey(*mProject, *mTarget, getFrame(), newKey);
    }

    void KeyAccessor::assignBlur(float aAmount) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        // The blur card's Amount field is ONE scrub gesture: previewBlurAmount()
        // wrote X, Y and angle through a single command, so the release finishes
        // that command (no second undo step) and the committed state is exactly
        // what the drag showed.
        if (finishLivePreview(
                core::TimeKeyType_Blur, QVector<int>{0, 1, 2},
                QVector<float>{aAmount, aAmount, 0.0f}
            )) {
            return;
        }

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Blur)) {
            core::TimeLine& line = currline();
            bool keyed = false;
            for (int c = 0; c < 3; ++c) {
                keyed = keyed || line.hasChannelKeys(core::TimeKeyType_Blur, c);
            }
            const float value = line.channelTrack(core::TimeKeyType_Blur, 0)
                ? line.channelTrack(core::TimeKeyType_Blur, 0)->clamp(aAmount) : aAmount;
            if (!keyed && !mAutoKey) {
                const float prevX = line.channelBaseValue(core::TimeKeyType_Blur, 0);
                const float prevY = line.channelBaseValue(core::TimeKeyType_Blur, 1);
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update blur"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Blur);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, value]() {
                        live->setChannelBaseValue(core::TimeKeyType_Blur, 0, value);
                        live->setChannelBaseValue(core::TimeKeyType_Blur, 1, value);
                        live->setChannelBaseValue(core::TimeKeyType_Blur, 2, 0.0f);
                    },
                    [live, prevX, prevY]() {
                        live->setChannelBaseValue(core::TimeKeyType_Blur, 0, prevX);
                        live->setChannelBaseValue(core::TimeKeyType_Blur, 1, prevY);
                        live->setChannelBaseValue(core::TimeKeyType_Blur, 2, 0.0f);
                    }
                ));
                return;
            }
            const int frame = getFrame();
            const QVector3D current(
                line.current().blurX(), line.current().blurY(), line.current().angleDeg()
            );
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update blur key"));
            bool created = false;
            core::ChannelKey* x = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Blur, 0, frame, current.x(), true, &created);
            core::ChannelKey* y = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Blur, 1, frame, current.y(), true, &created);
            core::ChannelKey* angle = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Blur, 2, frame, current.z(), true, &created);
            if (!x || !y || !angle) {
                return;
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            for (int c = 0; c < 3; ++c) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Blur, frame, c)
                );
            }
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&x->valueRef(), value));
            mProject->commandStack().push(new cmnd::Assign<float>(&y->valueRef(), value));
            mProject->commandStack().push(new cmnd::Assign<float>(&angle->valueRef(), 0.0f));
            return;
        }

        const int frame = editFrame<core::BlurKey, core::TimeKeyType_Blur>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::BlurKey, core::TimeKeyType_Blur>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::BlurKey, core::TimeKeyType_Blur>(*mTarget, frame);
        newData.setAmount(aAmount);

        ctrl::TimeLineUtil::assignBlurKeyData(*mProject, *mTarget, frame, newData);
    }

    core::BlurKey::Data KeyAccessor::blurData() const {
        if (!isValid()) {
            return core::BlurKey::Data();
        }
        const int frame = getFrame();
        const core::TimeLine& timeLine = *mTarget->timeLine();
        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Blur)) {
            core::BlurKey::Data data;
            const auto* x = timeLine.channelKey(core::TimeKeyType_Blur, 0, frame);
            const auto* y = timeLine.channelKey(core::TimeKeyType_Blur, 1, frame);
            const auto* angle = timeLine.channelKey(core::TimeKeyType_Blur, 2, frame);
            if (x || y || angle) {
                data.setBlurX(x ? x->value() : timeLine.current().blurX());
                data.setBlurY(y ? y->value() : timeLine.current().blurY());
                data.setAngleDeg(angle ? angle->value() : timeLine.current().angleDeg());
            } else {
                const auto& current = timeLine.current();
                data.setBlurX(current.blurX());
                data.setBlurY(current.blurY());
                data.setAngleDeg(current.angleDeg());
            }
            const core::PropertyTrack* prop = timeLine.property(core::TimeKeyType_Blur);
            if (prop) {
                if (const auto* state = static_cast<const core::BlurStateKey*>(
                        prop->state().sampleState(frame))) {
                    data.setDirectional(state->directional());
                }
            }
            return data;
        }
        if (!timeLine.hasTimeKey(core::TimeKeyType_Blur, frame)) {
            // No explicit blur key at this frame: report the live (blended)
            // value so editing one axis doesn't reset the others. The blended
            // value is the panel's "current" read when between keys.
            core::BlurKey::Data data;
            const core::TimeKeyExpans& current = timeLine.current();
            data.setBlurX(current.blurX());
            data.setBlurY(current.blurY());
            data.setAngleDeg(current.angleDeg());
            return data;
        }
        return getKeyData<core::BlurKey, core::TimeKeyType_Blur>(*mTarget, frame);
    }

    void KeyAccessor::assignBlurEllipse(float aBlurX, float aBlurY, float aAngleDeg, int aComponent) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        // X, Y and angle each scrub through their own live gesture; the release
        // finishes that gesture's command, which is the only channel it wrote.
        if (0 <= aComponent && aComponent < 3) {
            const float edited[3] = { aBlurX, aBlurY, aAngleDeg };
            if (finishLivePreview(
                    core::TimeKeyType_Blur, QVector<int>{aComponent},
                    QVector<float>{edited[aComponent]}
                )) {
                return;
            }
        }

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Blur)) {
            core::TimeLine& line = currline();
            const float values[3] = { aBlurX, aBlurY, aAngleDeg };
            bool keyed = false;
            for (int c = 0; c < 3; ++c) {
                keyed = keyed || line.hasChannelKeys(core::TimeKeyType_Blur, c);
            }
            if (!keyed && !mAutoKey) {
                const float previous[3] = {
                    line.channelBaseValue(core::TimeKeyType_Blur, 0),
                    line.channelBaseValue(core::TimeKeyType_Blur, 1),
                    line.channelBaseValue(core::TimeKeyType_Blur, 2)
                };
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update blur"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Blur);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, values]() {
                        for (int c = 0; c < 3; ++c)
                            live->setChannelBaseValue(core::TimeKeyType_Blur, c, values[c]);
                    },
                    [live, previous]() {
                        for (int c = 0; c < 3; ++c)
                            live->setChannelBaseValue(core::TimeKeyType_Blur, c, previous[c]);
                    }
                ));
                return;
            }
            const int frame = getFrame();
            const bool whole = aComponent < 0 || line.frameEditIsLinked(core::TimeKeyType_Blur, frame);
            const QVector3D current(
                line.current().blurX(), line.current().blurY(), line.current().angleDeg()
            );
            if (whole) {
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update blur key"));
                bool created = false;
                core::ChannelKey* keys[3] = {
                    ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_Blur, 0, frame, current.x(), true, &created),
                    ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_Blur, 1, frame, current.y(), true, &created),
                    ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_Blur, 2, frame, current.z(), true, &created),
                };
                if (!keys[0] || !keys[1] || !keys[2]) {
                    return;
                }
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                                  : core::TimeLineEvent::Type_ChangeKeyValue);
                for (int c = 0; c < 3; ++c) {
                    notifier->event().pushTarget(
                        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Blur, frame, c)
                    );
                }
                macro.grabListener(notifier);
                for (int c = 0; c < 3; ++c) {
                    mProject->commandStack().push(
                        new cmnd::Assign<float>(&keys[c]->valueRef(), values[c])
                    );
                }
                return;
            }
            const int component = qBound(0, aComponent, 2);
            const float seed = values[component];
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update blur channel key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Blur, component, frame, seed, false, &created
            );
            if (!key) return;
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Blur, frame, component)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), seed));
            return;
        }

        const int frame = editFrame<core::BlurKey, core::TimeKeyType_Blur>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::BlurKey, core::TimeKeyType_Blur>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::BlurKey, core::TimeKeyType_Blur>(*mTarget, frame);
        newData.setBlurX(aBlurX);
        newData.setBlurY(aBlurY);
        newData.setAngleDeg(aAngleDeg);

        ctrl::TimeLineUtil::assignBlurKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignBlurDirectional(bool aIsDirectional) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Blur)) {
            core::TimeLine& line = currline();
            core::PropertyTrack* prop = line.property(core::TimeKeyType_Blur);
            if (!prop) {
                return;
            }
            // Directional is a step-held mode, not a value: it lives in the property's STATE
            // track (core::BlurStateKey) - the same track the wave's shape fields write. WHERE it
            // lands is one rule for every step-held property (StatePlacement): at the playhead
            // when the track already carries state keys, on the base state otherwise. A base
            // write on a track that has a state key is SHADOWED by StateTrack::sampleState, so
            // the toggle used to move nothing at all on a document migrated from the legacy
            // bundle keys - not the panel's field set, not the render.
            const StatePlacement place = statePlacement(*prop, getFrame());
            bool hadPrevious = false;
            const bool previous = blurDirectionalAt(*prop, place, &hadPrevious);
            if (hadPrevious && previous == aIsDirectional) {
                return; // nothing to write: the frame already reads this mode
            }

            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update blur mode"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(
                place.writesKey() && !place.hasKey ? core::TimeLineEvent::Type_PushKey
                                                   : core::TimeLineEvent::Type_ChangeKeyValue
            );
            if (place.writesKey()) {
                notifier->event().pushTarget(
                    *mTarget,
                    core::TimeKeyPos(
                        line, core::TimeKeyType_Blur, place.frame, core::TimeKeyPos::kStateComponent
                    )
                );
            } else {
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Blur);
            }
            macro.grabListener(notifier);
            mProject->commandStack().push(new BlurDirectionalSetCommand(
                *prop, place, aIsDirectional, previous, hadPrevious
            ));
            return;
        }

        const int frame = editFrame<core::BlurKey, core::TimeKeyType_Blur>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::BlurKey, core::TimeKeyType_Blur>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::BlurKey, core::TimeKeyType_Blur>(*mTarget, frame);
        newData.setDirectional(aIsDirectional);
        // opening the directional mode keeps the current size as the initial X/Y radius
        if (aIsDirectional) {
            newData.setBlurY(newData.blurX());
        }

        ctrl::TimeLineUtil::assignBlurKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignBlurEasing(util::Easing::Param aNext) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        XC_ASSERT(aNext.isValidParam());

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Blur)) {
            core::TimeLine& line = currline();
            bool keyed = false;
            for (int c = 0; c < 3; ++c) {
                keyed = keyed || line.hasChannelKeys(core::TimeKeyType_Blur, c);
            }
            if (!keyed) {
                return;
            }
            const int frame = getFrame();
            const QVector3D current(
                line.current().blurX(), line.current().blurY(), line.current().angleDeg()
            );
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update blur key"));
            bool created = false;
            core::ChannelKey* keys[3] = {
                ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_Blur, 0, frame, current.x(), true, &created),
                ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_Blur, 1, frame, current.y(), true, &created),
                ensureChannelKey(*mProject, *mTarget, core::TimeKeyType_Blur, 2, frame, current.z(), true, &created),
            };
            if (!keys[0] || !keys[1] || !keys[2]) {
                return;
            }
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            for (int c = 0; c < 3; ++c) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Blur, frame, c)
                );
            }
            macro.grabListener(notifier);
            for (int c = 0; c < 3; ++c) {
                mProject->commandStack().push(
                    new cmnd::Assign<util::Easing::Param>(&keys[c]->easing(), aNext)
                );
            }
            return;
        }

        const int frame = editFrame<core::BlurKey, core::TimeKeyType_Blur>(currline(), getFrame(), false);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::BlurKey, core::TimeKeyType_Blur>(*mProject, *mTarget, frame);
        }
        auto newData = getKeyData<core::BlurKey, core::TimeKeyType_Blur>(*mTarget, frame);
        for (int component = 0; component < core::BlurKey::kComponents; ++component) {
            newData.easing(component) = aNext;
        }

        ctrl::TimeLineUtil::assignBlurKeyData(*mProject, *mTarget, frame, newData);
    }

    void KeyAccessor::assignWave(const core::WaveKey::Data& aData, int aComponent) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        // The five graph channels scrub live; the release finishes the gesture's
        // own command with its final value.
        if (0 <= aComponent && aComponent < 5) {
            const float edited[5] = {
                aData.strength(), aData.wavelength(), aData.angleDeg(), aData.phase(),
                aData.mix()
            };
            if (finishLivePreview(
                    core::TimeKeyType_Wave, QVector<int>{aComponent},
                    QVector<float>{edited[aComponent]}
                )) {
                return;
            }
        }

        // This function writes the five GRAPH channels and nothing else; the
        // wave's SHAPE fields (speed, crest, ripple-vs-sway, the dual wave's angle
        // and scale) are step-held DATA on the property's state track and have
        // their own write (assignWaveShape).
        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Wave)) {
            core::TimeLine& line = currline();
            const float values[5] = {
                aData.strength(), aData.wavelength(), aData.angleDeg(), aData.phase(), aData.mix()
            };
            bool keyed = false;
            for (int c = 0; c < 5; ++c) keyed = keyed || line.hasChannelKeys(core::TimeKeyType_Wave, c);
            if (!keyed && !mAutoKey) {
                float previous[5] = {};
                for (int c = 0; c < 5; ++c) previous[c] = line.channelBaseValue(core::TimeKeyType_Wave, c);
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update wave"));
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
                notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Wave);
                macro.grabListener(notifier);
                core::TimeLine* live = &line;
                mProject->commandStack().push(new cmnd::Delegatable(
                    [live, values]() {
                        for (int c = 0; c < 5; ++c) live->setChannelBaseValue(core::TimeKeyType_Wave, c, values[c]);
                    },
                    [live, previous]() {
                        for (int c = 0; c < 5; ++c) live->setChannelBaseValue(core::TimeKeyType_Wave, c, previous[c]);
                    }
                ));
                return;
            }
            const int frame = getFrame();
            const core::WaveKey::Data current = line.current().wave();
            const float seed[5] = {
                current.strength(), current.wavelength(), current.angleDeg(), current.phase(), current.mix()
            };
            const bool whole = aComponent < 0 || line.frameEditIsLinked(core::TimeKeyType_Wave, frame);
            if (whole) {
                cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update wave key"));
                bool created = false;
                core::ChannelKey* keys[5] = {};
                for (int c = 0; c < 5; ++c) {
                    keys[c] = ensureChannelKey(
                        *mProject, *mTarget, core::TimeKeyType_Wave, c, frame, seed[c], true, &created
                    );
                    if (!keys[c]) return;
                }
                auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
                notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                                  : core::TimeLineEvent::Type_ChangeKeyValue);
                for (int c = 0; c < 5; ++c) {
                    notifier->event().pushTarget(
                        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Wave, frame, c)
                    );
                }
                macro.grabListener(notifier);
                for (int c = 0; c < 5; ++c) {
                    mProject->commandStack().push(
                        new cmnd::Assign<float>(&keys[c]->valueRef(), values[c])
                    );
                }
                return;
            }
            const int component = qBound(0, aComponent, 4);
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update wave channel key"));
            bool created = false;
            core::ChannelKey* key = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Wave, component, frame, seed[component], false, &created
            );
            if (!key) return;
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Wave, frame, component)
            );
            macro.grabListener(notifier);
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), values[component]));
            return;
        }

        const int frame = editFrame<core::WaveKey, core::TimeKeyType_Wave>(currline(), getFrame(), mAutoKey);
        if (frame != core::TimeLine::kBaseValueIndex) {
            ensureKey<core::WaveKey, core::TimeKeyType_Wave>(*mProject, *mTarget, frame);
        }
        ctrl::TimeLineUtil::assignWaveKeyData(*mProject, *mTarget, frame, aData);
    }

    bool KeyAccessor::writeWaveShape(const WaveShape& aData) {
        core::TimeLine& line = currline();
        core::PropertyTrack* prop = line.property(core::TimeKeyType_Wave);
        if (!prop) {
            return false;
        }
        const StatePlacement place = statePlacement(*prop, getFrame());
        std::shared_ptr<WaveShape> previous = waveShapeBefore(*prop, place);

        cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update wave shape"));
        auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
        notifier->event().setType(
            place.writesKey() && !place.hasKey ? core::TimeLineEvent::Type_PushKey
                                              : core::TimeLineEvent::Type_ChangeKeyValue
        );
        if (place.writesKey()) {
            notifier->event().pushTarget(
                *mTarget,
                core::TimeKeyPos(
                    line, core::TimeKeyType_Wave, place.frame, core::TimeKeyPos::kStateComponent
                )
            );
        } else {
            notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Wave);
        }
        macro.grabListener(notifier);
        // Each exec/redo builds a fresh state from the captured shape: undo may have
        // removed the key (and deleted the object) this edit wrote.
        mProject->commandStack().push(
            new WaveShapeSetCommand(*prop, place, aData, std::move(previous))
        );
        return true;
    }

    void KeyAccessor::assignWaveShape(const core::WaveKey::Data& aData) {
        ASSERT_AND_RETURN_INVALID_TARGET();

        // A shape scrub's release finishes the gesture's OWN command (ONE undo
        // step) instead of pushing a second one.
        if (finishWaveShapePreview(aData)) {
            return;
        }
        if (!core::TimeLine::usesChannelTracks(core::TimeKeyType_Wave)) {
            // A legacy bundle key carries the shape in its own payload: 0.18-0.22
            // projects write it the only way their layout allows.
            const int frame = editFrame<core::WaveKey, core::TimeKeyType_Wave>(
                currline(), getFrame(), mAutoKey
            );
            if (frame != core::TimeLine::kBaseValueIndex) {
                ensureKey<core::WaveKey, core::TimeKeyType_Wave>(*mProject, *mTarget, frame);
            }
            ctrl::TimeLineUtil::assignWaveKeyData(*mProject, *mTarget, frame, aData);
            return;
        }
        writeWaveShape(aData);
    }

    core::WaveKey::Data KeyAccessor::waveData() const {
        if (!isValid()) {
            return core::WaveKey::Data();
        }
        const int frame = getFrame();
        const core::TimeLine& timeLine = *mTarget->timeLine();
        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Wave)) {
            core::WaveKey::Data data = timeLine.current().wave();
            bool exact = false;
            for (int c = 0; c < 5; ++c) {
                exact = exact || timeLine.hasChannelKey(core::TimeKeyType_Wave, c, frame);
            }
            if (exact) {
                const auto* s0 = timeLine.channelKey(core::TimeKeyType_Wave, 0, frame);
                const auto* s1 = timeLine.channelKey(core::TimeKeyType_Wave, 1, frame);
                const auto* s2 = timeLine.channelKey(core::TimeKeyType_Wave, 2, frame);
                const auto* s3 = timeLine.channelKey(core::TimeKeyType_Wave, 3, frame);
                const auto* s4 = timeLine.channelKey(core::TimeKeyType_Wave, 4, frame);
                data.setStrength(s0 ? s0->value() : data.strength());
                data.setWavelength(s1 ? s1->value() : data.wavelength());
                data.setAngleDeg(s2 ? s2->value() : data.angleDeg());
                data.setPhase(s3 ? s3->value() : data.phase());
                data.setMix(s4 ? s4->value() : data.mix());
            }
            if (const core::PropertyTrack* prop = timeLine.property(core::TimeKeyType_Wave)) {
                if (const auto* state = static_cast<const core::WaveStateKey*>(
                        prop->state().sampleState(frame))) {
                    data.setSpeed(state->speed());
                    data.setCrest(state->crest());
                    data.setDualAngleDeg(state->dualAngleDeg());
                    data.setDualScale(state->dualScale());
                    data.setTimeOffset(state->timeOffset());
                    data.setDeform(state->deform());
                }
            }
            return data;
        }
        if (!timeLine.hasTimeKey(core::TimeKeyType_Wave, frame)) {
            // Between keys the played value is the blended one; editing a field
            // there must keep the fields it does not name (the same rule
            // blurData() follows).
            return timeLine.current().wave();
        }
        return getKeyData<core::WaveKey, core::TimeKeyType_Wave>(*mTarget, frame);
    }

    core::OutlineKey::Data KeyAccessor::outlineData() const {
        if (!isValid()) return core::OutlineKey::Data();
        const int frame = getFrame();
        const core::TimeLine& line = *mTarget->timeLine();
        core::OutlineKey::Data data = line.current().outline();
        if (!core::TimeLine::usesChannelTracks(core::TimeKeyType_Outline)) {
            if (const auto* key = static_cast<const core::OutlineKey*>(
                    line.baseValue(core::TimeKeyType_Outline))) {
                return key->data();
            }
            return data;
        }
        const auto* w = line.channelKey(core::TimeKeyType_Outline, 0, frame);
        const auto* o = line.channelKey(core::TimeKeyType_Outline, 1, frame);
        const auto* r = line.channelKey(core::TimeKeyType_Outline, 2, frame);
        const auto* g = line.channelKey(core::TimeKeyType_Outline, 3, frame);
        const auto* b = line.channelKey(core::TimeKeyType_Outline, 4, frame);
        const bool anyHere = w || o || r || g || b;
        if (anyHere) {
            if (w) data.setWidth(w->value());
            if (o) data.setOpacity(o->value());
            if (r) data.setRed(r->value());
            if (g) data.setGreen(g->value());
            if (b) data.setBlue(b->value());
            return data;
        }
        bool anyKeys = false;
        for (int c = 0; c < 5; ++c)
            anyKeys = anyKeys || line.hasChannelKeys(core::TimeKeyType_Outline, c);
        if (!anyKeys) {
            // Static property: the base values are the truth even before the next
            // render re-blends the timeline's cached current expansion.
            data.setWidth(line.channelBaseValue(core::TimeKeyType_Outline, 0));
            data.setOpacity(line.channelBaseValue(core::TimeKeyType_Outline, 1));
            data.setRed(line.channelBaseValue(core::TimeKeyType_Outline, 2));
            data.setGreen(line.channelBaseValue(core::TimeKeyType_Outline, 3));
            data.setBlue(line.channelBaseValue(core::TimeKeyType_Outline, 4));
        }
        return data;
    }

    void KeyAccessor::assignOutlineValues(
        const QVector<int>& aComponents, const QVector<float>& aValues
    ) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        if (aComponents.isEmpty() || aComponents.size() != aValues.size())
            return;
        if (!core::TimeLine::usesChannelTracks(core::TimeKeyType_Outline)) {
            // Legacy bundle storage is not written by the current editor; keep a
            // value-replay fallback for an old session constructed in memory.
            core::OutlineKey::Data data = currline().current().outline();
            for (int i = 0; i < aComponents.size(); ++i) {
                switch (aComponents.at(i)) {
                case 0: data.setWidth(aValues.at(i)); break;
                case 1: data.setOpacity(aValues.at(i)); break;
                case 2: data.setRed(aValues.at(i)); break;
                case 3: data.setGreen(aValues.at(i)); break;
                case 4: data.setBlue(aValues.at(i)); break;
                default: return;
                }
            }
            const int frame = editFrame<core::OutlineKey, core::TimeKeyType_Outline>(
                currline(), getFrame(), mAutoKey
            );
            if (frame != core::TimeLine::kBaseValueIndex)
                ensureKey<core::OutlineKey, core::TimeKeyType_Outline>(*mProject, *mTarget, frame);
            ctrl::TimeLineUtil::assignOutlineKeyData(*mProject, *mTarget, frame, data);
            return;
        }

        core::TimeLine& line = currline();
        for (int c : aComponents) {
            if (c < 0 || 5 <= c)
                return;
        }
        QVector<float> values;
        values.reserve(aValues.size());
        for (int i = 0; i < aComponents.size(); ++i) {
            const core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Outline, aComponents.at(i));
            if (!track)
                return;
            values.append(track->clamp(track->quantize(aValues.at(i))));
        }
        bool keyed = false;
        for (int c = 0; c < 5; ++c)
            keyed = keyed || line.hasChannelKeys(core::TimeKeyType_Outline, c);

        if (!keyed && !mAutoKey) {
            QVector<float> previous;
            previous.reserve(aComponents.size());
            for (int c : aComponents)
                previous.append(line.channelBaseValue(core::TimeKeyType_Outline, c));
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update outline"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
            notifier->event().pushBaseValueTarget(*mTarget, core::TimeKeyType_Outline);
            macro.grabListener(notifier);
            core::TimeLine* live = &line;
            const QVector<int> components = aComponents;
            mProject->commandStack().push(new cmnd::Delegatable(
                [live, components, values]() {
                    for (int i = 0; i < components.size(); ++i)
                        live->setChannelBaseValue(core::TimeKeyType_Outline, components.at(i), values.at(i));
                },
                [live, components, previous]() {
                    for (int i = 0; i < components.size(); ++i)
                        live->setChannelBaseValue(core::TimeKeyType_Outline, components.at(i), previous.at(i));
                }
            ));
            return;
        }

        const int frame = getFrame();
        const bool linked = line.frameEditIsLinked(core::TimeKeyType_Outline, frame);
        const core::OutlineKey::Data current = line.current().outline();
        const float currentValues[5] = {
            current.width(), current.opacity(), current.red(), current.green(), current.blue()
        };
        QVector<int> create = aComponents;
        if (linked) {
            create.clear();
            for (int c = 0; c < 5; ++c) create.append(c);
        }
        cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update outline key"));
        bool created = false;
        core::ChannelKey* keys[5] = {};
        for (int c : create) {
            keys[c] = ensureChannelKey(
                *mProject, *mTarget, core::TimeKeyType_Outline, c, frame, currentValues[c], linked, &created
            );
            if (!keys[c])
                return;
        }
        auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
        notifier->event().setType(created ? core::TimeLineEvent::Type_PushKey
                                          : core::TimeLineEvent::Type_ChangeKeyValue);
        for (int c : create) {
            notifier->event().pushTarget(
                *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Outline, frame, c)
            );
        }
        macro.grabListener(notifier);
        for (int i = 0; i < aComponents.size(); ++i) {
            const int c = aComponents.at(i);
            core::ChannelKey* key = keys[c];
            if (!key)
                key = line.channelTrack(core::TimeKeyType_Outline, c)->keyAt(frame);
            if (!key)
                return;
            mProject->commandStack().push(new cmnd::Assign<float>(&key->valueRef(), values.at(i)));
        }
    }

    void KeyAccessor::assignOutlineWidth(float aWidth) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        if (finishLivePreview(core::TimeKeyType_Outline, 0, aWidth))
            return;
        assignOutlineValues(QVector<int>{0}, QVector<float>{aWidth});
    }

    void KeyAccessor::assignOutlineOpacity(float aOpacity) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        if (finishLivePreview(core::TimeKeyType_Outline, 1, aOpacity))
            return;
        assignOutlineValues(QVector<int>{1}, QVector<float>{aOpacity});
    }

    void KeyAccessor::assignOutlineColor(float aRed, float aGreen, float aBlue) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        const QVector<int> comps{2, 3, 4};
        const QVector<float> vals{aRed, aGreen, aBlue};
        if (finishLivePreview(core::TimeKeyType_Outline, comps, vals))
            return;
        assignOutlineValues(comps, vals);
    }

    void KeyAccessor::knockNewOutline() {
        ASSERT_AND_RETURN_INVALID_TARGET();
        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Outline)) {
            core::TimeLine& line = currline();
            const int frame = getFrame();
            if (line.hasChannelKey(core::TimeKeyType_Outline, 0, frame))
                return;
            const core::OutlineKey::Data data = line.current().outline();
            const float values[5] = {
                data.width(), data.opacity(), data.red(), data.green(), data.blue()
            };
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new outline key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            for (int c = 0; c < 5; ++c) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Outline, frame, c)
                );
            }
            macro.grabListener(notifier);
            for (int c = 0; c < 5; ++c) {
                auto* key = new core::ChannelKey(core::TimeKeyType_Outline, c);
                key->setFrame(frame);
                key->setValue(values[c]);
                key->easing() = util::Easing::defaultParam();
                mProject->commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
                mProject->commandStack().push(
                    line.createChannelPusher(core::TimeKeyType_Outline, c, frame, key)
                );
            }
            return;
        }
        auto* key = new core::OutlineKey();
        key->data() = currline().current().outline();
        assignParam(key);
        ctrl::TimeLineUtil::pushNewOutlineKey(*mProject, *mTarget, getFrame(), key);
    }

    void KeyAccessor::knockNewWave() {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Wave)) {
            core::TimeLine& line = currline();
            const int frame = getFrame();
            if (line.hasChannelKey(core::TimeKeyType_Wave, 0, frame)) return;
            const core::WaveKey::Data data = line.current().wave();
            const float values[5] = {
                data.strength(), data.wavelength(), data.angleDeg(), data.phase(), data.mix()
            };
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new wave key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            for (int c = 0; c < 5; ++c) {
                notifier->event().pushTarget(*mTarget, core::TimeKeyPos(line, core::TimeKeyType_Wave, frame, c));
            }
            macro.grabListener(notifier);
            for (int c = 0; c < 5; ++c) {
                auto* key = new core::ChannelKey(core::TimeKeyType_Wave, c);
                key->setFrame(frame);
                key->setValue(values[c]);
                key->easing() = util::Easing::defaultParam();
                mProject->commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
                mProject->commandStack().push(line.createChannelPusher(core::TimeKeyType_Wave, c, frame, key));
            }
            return;
        }

        auto newKey = new core::WaveKey();
        newKey->data() = currline().current().wave();
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewWaveKey(*mProject, *mTarget, getFrame(), newKey);
    }

    void KeyAccessor::knockNewBlur() {
        ASSERT_AND_RETURN_INVALID_TARGET();

        if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Blur)) {
            core::TimeLine& line = currline();
            const int frame = getFrame();
            if (line.hasChannelKey(core::TimeKeyType_Blur, 0, frame)) {
                return;
            }
            const float values[3] = {
                line.current().blurX(), line.current().blurY(), line.current().angleDeg()
            };
            cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Add new blur key"));
            auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
            notifier->event().setType(core::TimeLineEvent::Type_PushKey);
            for (int c = 0; c < 3; ++c) {
                notifier->event().pushTarget(
                    *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Blur, frame, c)
                );
            }
            macro.grabListener(notifier);
            for (int c = 0; c < 3; ++c) {
                auto* key = new core::ChannelKey(core::TimeKeyType_Blur, c);
                key->setFrame(frame);
                key->setValue(values[c]);
                key->easing() = util::Easing::defaultParam();
                mProject->commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
                mProject->commandStack().push(
                    line.createChannelPusher(core::TimeKeyType_Blur, c, frame, key)
                );
            }
            return;
        }

        auto newKey = new core::BlurKey();
        newKey->setBlurX(currline().current().blurX());
        newKey->setBlurY(currline().current().blurY());
        newKey->setAngleDeg(currline().current().angleDeg());
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewBlurKey(*mProject, *mTarget, getFrame(), newKey);
    }

    void KeyAccessor::knockNewPose() {
        ASSERT_AND_RETURN_INVALID_TARGET();
        auto newKey = new core::PoseKey();
        core::BoneKey* parentKey = currline().current().bone().areaKey();
        XC_PTR_ASSERT(parentKey);
        if (parentKey == currline().current().poseParent()) {
            newKey->data() = currline().current().pose();
        } else {
            newKey->data().createBonesBy(*parentKey);
        }
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewPoseKey(*mProject, *mTarget, getFrame(), newKey, parentKey);
    }

    void KeyAccessor::knockNewFFD() {
        ASSERT_AND_RETURN_INVALID_TARGET();
        auto newKey = new core::FFDKey();
        newKey->data() = currline().current().ffd();
        core::TimeKey* parentKey = currline().current().ffdMeshParent();
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewFFDKey(*mProject, *mTarget, getFrame(), newKey, parentKey);
    }

    void KeyAccessor::knockNewImage(const img::ResourceHandle& aHandle) {
        ASSERT_AND_RETURN_INVALID_TARGET();
        auto newKey = new core::ImageKey();
        newKey->setImage(aHandle);
        newKey->resetGridMesh();
        newKey->setImageOffsetByCenter();
        assignParam(newKey);
        ctrl::TimeLineUtil::pushNewImageKey(*mProject, *mTarget, getFrame(), newKey);
    }

} // namespace prop
} // namespace gui
