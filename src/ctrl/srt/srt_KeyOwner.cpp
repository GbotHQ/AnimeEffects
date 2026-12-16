#include "cmnd/BasicCommands.h"
#include "core/Linear2.h"
#include "core/TimeKeyExpans.h"
#include "ctrl/srt/srt_KeyOwner.h"

using namespace core;

namespace ctrl {
namespace srt {

    void KeyOwner::pushOwningMoveKey(
        cmnd::Stack& aStack, TimeLine& aLine, int aFrame, ChannelKey** aKeys,
        bool aPosition, bool aCentroid
    ) {
        const QVector2D pos = move.pos();
        const QVector2D centroid = move.centroid();
        const float values[4] = { pos.x(), pos.y(), centroid.x(), centroid.y() };
        const bool linked = aLine.frameEditIsLinked(TimeKeyType_Move, aFrame);
        for (int c = 0; c < 4; ++c) {
            const bool positionPair = c < 2;
            if ((positionPair && !aPosition) || (!positionPair && !aCentroid)) {
                if (aKeys) aKeys[c] = nullptr;
                continue;
            }
            const KeyTarget pairTarget = positionPair ? moveTarget : centroidTarget;
            ChannelKey* key = nullptr;
            if (ChannelTrack* track = moveTracks[c]) {
                // Preserve an existing key at this frame: a translation may have
                // keyed X/Y while centroid is still absent. createChannelPusher
                // replaces an occupied frame, so only create what is missing and
                // only for a channel pair whose keying policy says NewKey.
                key = aLine.channelKey(TimeKeyType_Move, c, aFrame);
                if (!key && pairTarget == KeyTarget::NewKey) {
                    key = new ChannelKey(TimeKeyType_Move, c);
                    key->setFrame(aFrame);
                    key->setValue(track->clamp(track->quantize(values[c])));
                    const ChannelKey* before = track->keyBeforeOrAt(aFrame - 1);
                    key->easing() = before ? before->easing() : util::Easing::defaultParam();
                    key->setLinked(linked);
                    aStack.push(new cmnd::GrabNewObject<ChannelKey>(key));
                    aStack.push(aLine.createChannelPusher(TimeKeyType_Move, c, aFrame, key));
                }
            }
            if (aKeys) {
                aKeys[c] = key;
            }
        }
        if (aPosition && moveTarget == KeyTarget::NewKey) moveTarget = KeyTarget::ExistingKey;
        if (aCentroid && centroidTarget == KeyTarget::NewKey) centroidTarget = KeyTarget::ExistingKey;
    }

    ChannelKey* KeyOwner::pushOwningRotateKey(cmnd::Stack& aStack, TimeLine& aLine, int aFrame) {
        if (rotateTarget != KeyTarget::NewKey) {
            return nullptr;
        }
        if (!rotateTrack) {
            rotateTarget = KeyTarget::BaseValue;
            return nullptr;
        }
        if (aLine.channelKey(TimeKeyType_Rotate, 0, aFrame)) {
            // Never replace an existing key object; only missing keys are created.
            rotateTarget = KeyTarget::ExistingKey;
            return nullptr;
        }
        auto* key = new ChannelKey(TimeKeyType_Rotate, 0);
        key->setFrame(aFrame);
        key->setValue(rotateTrack->clamp(rotateTrack->quantize(rotate.rotate())));
        const ChannelKey* before = rotateTrack->keyBeforeOrAt(aFrame - 1);
        key->easing() = before ? before->easing() : util::Easing::defaultParam();
        aStack.push(new cmnd::GrabNewObject<ChannelKey>(key));
        aStack.push(aLine.createChannelPusher(TimeKeyType_Rotate, 0, aFrame, key));
        rotateTarget = KeyTarget::ExistingKey;
        return key;
    }

    void KeyOwner::pushOwningScaleKey(
        cmnd::Stack& aStack, TimeLine& aLine, int aFrame, ChannelKey** aKeys
    ) {
        if (scaleTarget != KeyTarget::NewKey) {
            return;
        }
        const QVector2D value = scale.scale();
        for (int c = 0; c < 2; ++c) {
            ChannelKey* key = nullptr;
            ChannelTrack* track = scaleTracks[c];
            if (track && !aLine.channelKey(TimeKeyType_Scale, c, aFrame)) {
                key = new ChannelKey(TimeKeyType_Scale, c);
                key->setFrame(aFrame);
                key->setValue(track->clamp(track->quantize(c == 0 ? value.x() : value.y())));
                const ChannelKey* before = track->keyBeforeOrAt(aFrame - 1);
                key->easing() = before ? before->easing() : util::Easing::defaultParam();
                aStack.push(new cmnd::GrabNewObject<ChannelKey>(key));
                aStack.push(aLine.createChannelPusher(TimeKeyType_Scale, c, aFrame, key));
            }
            if (aKeys) {
                aKeys[c] = key;
            }
        }
        scaleTarget = KeyTarget::ExistingKey;
    }

    ChannelKey* KeyOwner::pushOwningShearKey(cmnd::Stack& aStack, TimeLine& aLine, int aFrame) {
        if (shearTarget != KeyTarget::NewKey) {
            return nullptr;
        }
        if (!shearTrack) {
            shearTarget = KeyTarget::BaseValue;
            return nullptr;
        }
        if (aLine.channelKey(TimeKeyType_Shear, 0, aFrame)) {
            shearTarget = KeyTarget::ExistingKey;
            return nullptr;
        }
        auto* key = new ChannelKey(TimeKeyType_Shear, 0);
        key->setFrame(aFrame);
        key->setValue(shearTrack->clamp(shearTrack->quantize(shear)));
        const ChannelKey* before = shearTrack->keyBeforeOrAt(aFrame - 1);
        key->easing() = before ? before->easing() : util::Easing::defaultParam();
        aStack.push(new cmnd::GrabNewObject<ChannelKey>(key));
        aStack.push(aLine.createChannelPusher(TimeKeyType_Shear, 0, aFrame, key));
        shearTarget = KeyTarget::ExistingKey;
        return key;
    }

    bool KeyOwner::updatePosture(const TimeKeyExpans& aExpans) {
        parentMtx = aExpans.srt().parentMatrix();
        // Shared relative-invertibility guard (same rule as Linear2 and the
        // translation gesture): rejects singular/non-finite parents while a
        // uniformly tiny invertible scale remains usable.
        hasInv = invertAffineMatrix4(parentMtx, invParentMtx);

        if (!hasInv) {
            return false;
        }

        invParentSRMtx = invParentMtx;
        invParentSRMtx.setColumn(3, QVector4D(0.0f, 0.0f, 0.0f, 1.0f));

        return true;
    }

    QMatrix4x4 KeyOwner::localSRMatrix() const {
        if (!static_cast<bool>(*this))
            return {};
        return SRTExpans::getLocalSRMatrix(rotate.rotate(), scale.scale(), shear);
    }

    QMatrix4x4 KeyOwner::localSRTMatrix() const {
        if (!static_cast<bool>(*this))
            return {};

        SRTExpans expans;
        expans.setPos(move.pos());
        expans.setRotate(rotate.rotate());
        expans.setScale(scale.scale());
        expans.setShear(shear);
        return expans.localSRTMatrix();
    }

    QMatrix4x4 KeyOwner::localCSRTMatrix() const {
        if (!static_cast<bool>(*this))
            return {};

        SRTExpans expans;
        expans.setPos(move.pos());
        expans.setRotate(rotate.rotate());
        expans.setScale(scale.scale());
        expans.setShear(shear);
        expans.setCentroid(move.centroid());
        return expans.localCSRTMatrix();
    }

} // namespace srt
} // namespace ctrl
