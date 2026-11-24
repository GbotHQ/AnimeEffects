#include "cmnd/BasicCommands.h"
#include "core/TimeKeyExpans.h"
#include "ctrl/srt/srt_KeyOwner.h"

using namespace core;

namespace ctrl {
namespace srt {

    namespace {

    // A whole MOVE property is four channels in this order: position X/Y, then
    // centroid X/Y. The old typed key stored the same four numbers.
    void pushMoveChannel(
        cmnd::Stack& aStack, TimeLine& aLine, ChannelTrack& aTrack, int aComponent,
        int aFrame, float aValue
    ) {
        auto* key = new ChannelKey(TimeKeyType_Move, aComponent);
        key->setFrame(aFrame);
        key->setValue(aTrack.clamp(aTrack.quantize(aValue)));
        const ChannelKey* before = aTrack.keyBeforeOrAt(aFrame - 1);
        key->easing() = before ? before->easing() : util::Easing::defaultParam();
        aStack.push(new cmnd::GrabNewObject<ChannelKey>(key));
        aStack.push(aLine.createChannelPusher(TimeKeyType_Move, aComponent, aFrame, key));
    }

    } // namespace

    void KeyOwner::pushOwningMoveKey(cmnd::Stack& aStack, TimeLine& aLine, int aFrame) {
        if (moveTarget != KeyTarget::NewKey) {
            return;
        }
        const QVector2D pos = move.pos();
        const QVector2D centroid = move.centroid();
        const float values[4] = { pos.x(), pos.y(), centroid.x(), centroid.y() };
        for (int c = 0; c < 4; ++c) {
            if (ChannelTrack* track = moveTracks[c]) {
                pushMoveChannel(aStack, aLine, *track, c, aFrame, values[c]);
            }
        }
        moveTarget = KeyTarget::ExistingKey;
    }

    void KeyOwner::pushOwningRotateKey(cmnd::Stack& aStack, TimeLine& aLine, int aFrame) {
        if (rotateTarget != KeyTarget::NewKey) {
            return;
        }
        if (!rotateTrack) {
            rotateTarget = KeyTarget::BaseValue;
            return;
        }
        auto* key = new ChannelKey(TimeKeyType_Rotate, 0);
        key->setFrame(aFrame);
        key->setValue(rotateTrack->clamp(rotateTrack->quantize(rotate.rotate())));
        const ChannelKey* before = rotateTrack->keyBeforeOrAt(aFrame - 1);
        key->easing() = before ? before->easing() : util::Easing::defaultParam();
        aStack.push(new cmnd::GrabNewObject<ChannelKey>(key));
        aStack.push(aLine.createChannelPusher(TimeKeyType_Rotate, 0, aFrame, key));
        rotateTarget = KeyTarget::ExistingKey;
    }

    void KeyOwner::pushOwningScaleKey(cmnd::Stack& aStack, TimeLine& aLine, int aFrame) {
        if (scaleTarget != KeyTarget::NewKey) {
            return;
        }
        const QVector2D value = scale.scale();
        for (int c = 0; c < 2; ++c) {
            ChannelTrack* track = scaleTracks[c];
            if (!track) {
                continue;
            }
            auto* key = new ChannelKey(TimeKeyType_Scale, c);
            key->setFrame(aFrame);
            key->setValue(track->clamp(track->quantize(c == 0 ? value.x() : value.y())));
            const ChannelKey* before = track->keyBeforeOrAt(aFrame - 1);
            key->easing() = before ? before->easing() : util::Easing::defaultParam();
            aStack.push(new cmnd::GrabNewObject<ChannelKey>(key));
            aStack.push(aLine.createChannelPusher(TimeKeyType_Scale, c, aFrame, key));
        }
        scaleTarget = KeyTarget::ExistingKey;
    }

    bool KeyOwner::updatePosture(const TimeKeyExpans& aExpans) {
        parentMtx = aExpans.srt().parentMatrix();
        invParentMtx = parentMtx.inverted(&hasInv);

        if (!hasInv) {
            return false;
        }

        invParentSRMtx = invParentMtx;
        invParentSRMtx.setColumn(3, QVector4D(0.0f, 0.0f, 0.0f, 1.0f));

        locSRMtx = aExpans.srt().localSRMatrix();
        locSRTMtx = aExpans.srt().localSRTMatrix();

        return true;
    }

    QMatrix4x4 KeyOwner::localSRTMatrix() const {
        if (!static_cast<bool>(*this))
            return {};

        SRTExpans expans;
        expans.setPos(move.pos());
        expans.setRotate(rotate.rotate());
        expans.setScale(scale.scale());
        return expans.localSRTMatrix();
    }

} // namespace srt
} // namespace ctrl
