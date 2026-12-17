#ifndef CTRL_POSE_SKELETONCOMMAND_H
#define CTRL_POSE_SKELETONCOMMAND_H

#include <utility>
#include "core/Skeleton.h"
#include "core/ChannelTrack.h"
#include "ctrl/pose/pose_PoseCommand.h"
#include "util/Easing.h"

namespace ctrl {
namespace pose {

// One pose edit written to a rest rig's per-bone channels.
//
// The pose mode edits a scratch PoseKey::Data for focus/render (the existing
// modes and the bone renderer read it). This command is the document half: it
// writes each touched (bone, channel) to its playhead key or static base value.
// A drag rewrites the same command through modifyValues, so the whole stroke is
// one undo step - a scale gesture writes Scale X and Scale Y together and still
// undoes in one step.
class SkeletonPoseCommand: public PoseCommand {
public:
    struct Edit {
        int boneId = 0;
        int channel = 0;
        bool writesKey = true;
        bool hadTrack = false;
        bool hadKey = false;
        float previous = 0.0f;        // channel value before the gesture
        util::Easing::Param previousEasing;
        float next = 0.0f;            // absolute pose value to write
    };

    SkeletonPoseCommand(core::Skeleton& aSkeleton, int aFrame, QVector<Edit> aEdits):
        mSkeleton(aSkeleton), mFrame(aFrame), mEdits(std::move(aEdits)), mDone(false) {}

    // The channel is ABSOLUTE, the same number samplePose() would read: an
    // unauthored rotation falls back to the rest bone's own rotate, and an
    // unauthored scale to one. A gesture therefore writes target.rotate() (or
    // the pose scale) unchanged, never a delta that would drop the rest offset.
    static Edit capture(
        core::Skeleton& aSkeleton, const core::Bone2& aBone, int aFrame,
        int aChannel, float aNext, bool aWritesKey = true
    ) {
        Edit edit;
        edit.boneId = aBone.boneId();
        edit.channel = aChannel;
        edit.writesKey = aWritesKey;
        edit.next = aNext;
        edit.previousEasing = util::Easing::defaultParam();
        if (const auto* channels = aSkeleton.channels(edit.boneId)) {
            if (const core::ChannelTrack* track = channels->track(aChannel)) {
                edit.hadTrack = true;
                if (const core::ChannelKey* key = track->keyAt(aFrame)) {
                    edit.hadKey = true;
                    edit.previous = key->value();
                    edit.previousEasing = key->easing();
                } else {
                    edit.previous = track->baseValue();
                }
            }
        }
        if (!edit.hadTrack) {
            edit.previous = core::Skeleton::channelSpecFor(aChannel).defaultValue;
        }
        return edit;
    }

    bool createsKey() const {
        for (const Edit& edit : mEdits) {
            if (edit.writesKey && !edit.hadKey) {
                return true;
            }
        }
        return false;
    }

    void modifyValue(float aValue) override {
        if (mEdits.isEmpty()) {
            return;
        }
        mEdits[0].next = aValue;
        if (mDone) {
            redo();
        }
    }

    void modifyValues(const QVector<float>& aValues) override {
        for (int i = 0; i < mEdits.size() && i < aValues.size(); ++i) {
            mEdits[i].next = aValues.at(i);
        }
        if (mDone) {
            redo();
        }
    }

    void exec() override { redo(); }

    void undo() override {
        for (const Edit& edit : mEdits) {
            if (edit.writesKey) {
                if (core::ChannelTrack* track = trackFor(edit.boneId, edit.channel)) {
                    if (edit.hadKey) {
                        if (core::ChannelKey* key = track->keyAt(mFrame)) {
                            key->setValue(edit.previous);
                            key->easing() = edit.previousEasing;
                        } else {
                            track->insertKey(mFrame, edit.previous, edit.previousEasing);
                        }
                    } else if (track->hasKey(mFrame)) {
                        track->removeKey(mFrame);
                    }
                }
            } else if (core::ChannelTrack* track = trackFor(edit.boneId, edit.channel)) {
                track->setBaseValue(edit.previous);
                if (!edit.hadTrack && !track->hasAuthoredData()) {
                    mSkeleton.removeTrack(edit.boneId, edit.channel);
                }
            }
        }
        mSkeleton.touch();
        mDone = false;
    }

    void redo() override {
        for (const Edit& edit : mEdits) {
            if (edit.writesKey) {
                core::ChannelTrack& track = mSkeleton.ensureTrack(edit.boneId, edit.channel);
                if (core::ChannelKey* key = track.keyAt(mFrame)) {
                    key->setValue(edit.next);
                } else {
                    track.insertKey(mFrame, edit.next, util::Easing::defaultParam());
                }
            } else if (edit.hadTrack
                       || edit.next != core::Skeleton::channelSpecFor(edit.channel).defaultValue) {
                mSkeleton.ensureTrack(edit.boneId, edit.channel).setBaseValue(edit.next);
            }
        }
        mSkeleton.touch();
        mDone = true;
    }

private:
    core::ChannelTrack* trackFor(int aBoneId, int aChannel) {
        auto* channels = mSkeleton.channels(aBoneId);
        return channels ? channels->track(aChannel) : nullptr;
    }

    core::Skeleton& mSkeleton;
    int mFrame;
    QVector<Edit> mEdits;
    bool mDone;
};

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_SKELETONCOMMAND_H
