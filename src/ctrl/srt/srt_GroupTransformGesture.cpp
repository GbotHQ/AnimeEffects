#include "ctrl/srt/srt_GroupTransformGesture.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"
#include "core/ChannelSpec.h"
#include "core/Constant.h"
#include "core/KeyingPolicy.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyPos.h"
#include "ctrl/CmndName.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/srt/srt_MovePosition.h"
#include "util/Easing.h"
#include "util/MathUtil.h"

namespace ctrl {
namespace srt {

namespace {

constexpr float kValueChangeEpsilon = 1.0e-6f;

bool sameValue(float aLhs, float aRhs) {
    if (aLhs == aRhs) {
        return true;
    }
    const double scale = std::max(
        1.0, std::max(double(std::fabs(aLhs)), double(std::fabs(aRhs)))
    );
    return std::fabs(double(aLhs) - double(aRhs)) <= kValueChangeEpsilon * scale;
}

int slotBit(int aSlot) {
    switch (aSlot) {
    case GroupSlot_MoveX: return kAffineChannelMoveX;
    case GroupSlot_MoveY: return kAffineChannelMoveY;
    case GroupSlot_Rotate: return kAffineChannelRotate;
    case GroupSlot_ScaleX: return kAffineChannelScaleX;
    case GroupSlot_ScaleY: return kAffineChannelScaleY;
    case GroupSlot_Shear: return kAffineChannelShear;
    default: return 0;
    }
}

int typeIndex(core::TimeKeyType aType) {
    switch (aType) {
    case core::TimeKeyType_Move: return 0;
    case core::TimeKeyType_Rotate: return 1;
    case core::TimeKeyType_Scale: return 2;
    case core::TimeKeyType_Shear: return 3;
    default: return -1;
    }
}


} // namespace

GroupTransformGesture::GroupTransformGesture() {}

GroupTransformGesture::~GroupTransformGesture() { end(); }

void GroupTransformGesture::warnSkippedOnce() {
    if (mWarned || !mLogger) {
        return;
    }
    mWarned = true;
    mLogger->pushLog(
        UILog::tr("SRT Editor : ") + UILog::tr(
            "The selected transform is singular or outside the valid range and was skipped."
        ),
        UILogType_Warn
    );
}

bool GroupTransformGesture::valueAllowed(
    const core::ChannelTrack& aTrack, double aValue
) const {
    if (!std::isfinite(aValue)) {
        return false;
    }
    if (aValue > std::numeric_limits<float>::max()
        || aValue < -std::numeric_limits<float>::max()) {
        return false;
    }
    const core::ChannelSpec& spec = aTrack.spec();
    if (spec.valid && (aValue < double(spec.minValue) || aValue > double(spec.maxValue))) {
        return false;
    }
    return std::isfinite(float(aValue));
}

void GroupTransformGesture::setupSlots(GroupGestureTarget& aTarget, int aFrame) {
    core::TimeLine& line = *aTarget.line;
    const core::TimeKeyExpans& current = line.current();

    QVector2D sampledPos = current.srt().pos();
    if (!core::keying::hasKeysInChannels(line, core::TimeKeyType_Move, 0, 2)) {
        sampledPos = QVector2D(
            line.channelBaseValue(core::TimeKeyType_Move, 0),
            line.channelBaseValue(core::TimeKeyType_Move, 1)
        );
    }
    float sampledRotate = current.srt().rotate();
    if (!core::keying::hasKeysInChannels(line, core::TimeKeyType_Rotate, 0, 1)) {
        sampledRotate = line.channelBaseValue(core::TimeKeyType_Rotate, 0);
    }
    QVector2D sampledScale = current.srt().scale();
    if (!core::keying::hasKeysInChannels(line, core::TimeKeyType_Scale, 0, 2)) {
        sampledScale = QVector2D(
            line.channelBaseValue(core::TimeKeyType_Scale, 0),
            line.channelBaseValue(core::TimeKeyType_Scale, 1)
        );
    }
    float sampledShear = current.srt().shear();
    if (!core::keying::hasKeysInChannels(line, core::TimeKeyType_Shear, 0, 1)) {
        sampledShear = line.channelBaseValue(core::TimeKeyType_Shear, 0);
    }

    const bool forceMove = mParam.necessarilyMove;
    const bool forceRotate = mParam.necessarilyRotate;
    const bool forceScale = mParam.necessarilyScale;

    const auto setupOne = [&](int aSlot, core::TimeKeyType aType, int aComponent,
                              int aFirstComponent, int aCount, float aSampled,
                              bool aForce) {
        GroupGestureSlot& slot = aTarget.channels[aSlot];
        slot = GroupGestureSlot();
        slot.type = aType;
        slot.component = aComponent;
        slot.track = line.channelTrack(aType, aComponent);
        slot.linked = line.frameEditIsLinked(aType, aFrame);
        slot.forceKey = aForce;
        slot.createsKey = core::keying::createsKeyOnEdit(
            line, aType, aFirstComponent, aCount, mParam.autoKey, aForce
        );
        slot.key = line.channelKey(aType, aComponent, aFrame);
        if (slot.key) {
            slot.pressValue = slot.key->value();
        } else if (slot.track && !slot.createsKey) {
            slot.pressValue = slot.track->baseValue();
        } else {
            slot.pressValue = aSampled;
        }
    };

    setupOne(GroupSlot_MoveX, core::TimeKeyType_Move, 0, 0, 2,
             sampledPos.x(), forceMove);
    setupOne(GroupSlot_MoveY, core::TimeKeyType_Move, 1, 0, 2,
             sampledPos.y(), forceMove);
    setupOne(GroupSlot_Rotate, core::TimeKeyType_Rotate, 0, 0, 1,
             sampledRotate, forceRotate);
    setupOne(GroupSlot_ScaleX, core::TimeKeyType_Scale, 0, 0, 2,
             sampledScale.x(), forceScale);
    setupOne(GroupSlot_ScaleY, core::TimeKeyType_Scale, 1, 0, 2,
             sampledScale.y(), forceScale);
    setupOne(GroupSlot_Shear, core::TimeKeyType_Shear, 0, 0, 1,
             sampledShear, false);

    // Potential masks are filled in begin() from the solved context (same
    // similarity test as the solver) and the root's position relative to the
    // group pivot.
    for (int i = 0; i < GroupSlot_Count; ++i) {
        aTarget.channels[i].potential = false;
    }

    aTarget.base.pos = QVector2D(
        aTarget.channels[GroupSlot_MoveX].pressValue,
        aTarget.channels[GroupSlot_MoveY].pressValue
    );
    aTarget.base.centroid = current.srt().centroid();
    aTarget.base.rotate = aTarget.channels[GroupSlot_Rotate].pressValue;
    aTarget.base.scale = QVector2D(
        aTarget.channels[GroupSlot_ScaleX].pressValue,
        aTarget.channels[GroupSlot_ScaleY].pressValue
    );
    aTarget.base.shear = aTarget.channels[GroupSlot_Shear].pressValue;
}

bool GroupTransformGesture::begin(
    core::Project& aProject, const SRTParam& aParam,
    const QVector<core::ObjectNode*>& aRoots, GroupGestureKind aKind,
    const QVector2D& aPivotWorld, const QVector2D& aPressWorld,
    UILogger* aLogger
) {
    end();
    mProject = &aProject;
    mLogger = aLogger;
    mParam = aParam;
    mKind = aKind;
    mPinnedFrame = aProject.animator().currentFrame().get();
    mPivotWorld = aPivotWorld;
    mPressWorld = aPressWorld;
    mTargets.clear();
    mCommand = nullptr;
    mMacro = nullptr;
    mEvents.begin(&aProject);
    mEditNext.clear();
    mAborted = false;
    mWarned = false;
    mRotateAccum = 0.0;
    mScaleBase = 0.0;
    mAxis = 0;
    mAxisBase = 0.0;
    mActive = false;

    if (!std::isfinite(aPivotWorld.x()) || !std::isfinite(aPivotWorld.y())
        || !std::isfinite(aPressWorld.x()) || !std::isfinite(aPressWorld.y())) {
        return false;
    }

    int usable = 0;
    bool skippedAny = false;
    for (core::ObjectNode* root : aRoots) {
        GroupGestureTarget target;
        target.node = root;
        target.line = root ? root->timeLine() : nullptr;
        if (!target.line) {
            mTargets.push_back(target);
            continue;
        }
        bool bound = false;
        bool singular = false;
        const bool staticallySkipped = movePositionRootIsSkipped(
            *target.line, true, &bound, &singular
        );
        target.skippedBound = bound;
        target.skippedSingularParent = singular;
        if (staticallySkipped) {
            mTargets.push_back(target);
            continue;
        }

        const QMatrix4x4 parent = target.line->current().srt().parentMatrix();
        setupSlots(target, mPinnedFrame);
        const bool allTracks =
            target.channels[GroupSlot_MoveX].track && target.channels[GroupSlot_MoveY].track
            && target.channels[GroupSlot_Rotate].track
            && target.channels[GroupSlot_ScaleX].track
            && target.channels[GroupSlot_ScaleY].track
            && target.channels[GroupSlot_Shear].track;
        if (mKind == GroupGestureKind::Move) {
            if (!target.channels[GroupSlot_MoveX].track
                || !target.channels[GroupSlot_MoveY].track) {
                skippedAny = true;
                mTargets.push_back(target);
                continue;
            }
        } else if (!allTracks) {
            skippedAny = true;
            target.skippedLocalSingular = true;
            mTargets.push_back(target);
            continue;
        }
        if (!setupAffineSolve(target.base, parent, target.context, false)) {
            skippedAny = true;
            target.skippedLocalSingular = true;
            mTargets.push_back(target);
            continue;
        }
        target.localInvertible = target.context.localInvertible;
        if (mKind != GroupGestureKind::Move && !target.localInvertible) {
            skippedAny = true;
            target.skippedLocalSingular = true;
            mTargets.push_back(target);
            continue;
        }
        // Which linear channels can a gesture of this kind change on this
        // root? Determine it from the same solver/similarity test the samples
        // use, so no channel silently loses its edit slot when a sample crosses
        // a branch or value boundary.
        quint8 linearPotential = 0;
        if (mKind == GroupGestureKind::Rotate) {
            GroupAffineSolved probe;
            if (solveGroupWorldRotation(target.context, aPivotWorld, 0.01, probe)) {
                linearPotential = quint8(probe.activeMask
                    & (kAffineChannelRotate | kAffineChannelScaleX
                       | kAffineChannelScaleY | kAffineChannelShear));
            } else {
                linearPotential = kAffineChannelRotate | kAffineChannelScaleX
                    | kAffineChannelScaleY | kAffineChannelShear;
            }
        } else if (mKind == GroupGestureKind::ScaleUniform) {
            linearPotential = kAffineChannelScaleX | kAffineChannelScaleY;
        } else if (mKind == GroupGestureKind::ScaleAxisX
                   || mKind == GroupGestureKind::ScaleAxisY) {
            linearPotential = kAffineChannelRotate | kAffineChannelScaleX
                | kAffineChannelScaleY | kAffineChannelShear;
        }
        target.channels[GroupSlot_Rotate].potential =
            (linearPotential & kAffineChannelRotate) != 0;
        target.channels[GroupSlot_ScaleX].potential =
            (linearPotential & kAffineChannelScaleX) != 0;
        target.channels[GroupSlot_ScaleY].potential =
            (linearPotential & kAffineChannelScaleY) != 0;
        target.channels[GroupSlot_Shear].potential =
            (linearPotential & kAffineChannelShear) != 0;

        // Move potential: a root whose world position is the pivot (or lies on
        // an axis that the scale gesture fixes) does not move; everything else
        // can activate Move.
        const double posX = double(target.base.pos.x());
        const double posY = double(target.base.pos.y());
        const double wx = target.context.parent[0] * posX
            + target.context.parent[1] * posY + target.context.parent[4];
        const double wy = target.context.parent[2] * posX
            + target.context.parent[3] * posY + target.context.parent[5];
        bool movePotential = true;
        if (mKind != GroupGestureKind::Move) {
            if (mKind == GroupGestureKind::Rotate
                || mKind == GroupGestureKind::ScaleUniform) {
                movePotential = std::hypot(wx - double(aPivotWorld.x()),
                                           wy - double(aPivotWorld.y())) > 1.0e-6;
            } else if (mKind == GroupGestureKind::ScaleAxisX) {
                movePotential = std::abs(wx - double(aPivotWorld.x())) > 1.0e-6;
            } else {
                movePotential = std::abs(wy - double(aPivotWorld.y())) > 1.0e-6;
            }
        }
        target.channels[GroupSlot_MoveX].potential = movePotential;
        target.channels[GroupSlot_MoveY].potential = movePotential;

        target.valid = true;
        ++usable;
        mTargets.push_back(target);
    }

    if (skippedAny) {
        warnSkippedOnce();
    }
    if (usable <= 0) {
        if (!aRoots.isEmpty() && !skippedAny) {
            warnSkippedOnce();
        }
        mTargets.clear();
        return false;
    }

    if (mKind == GroupGestureKind::Rotate) {
        const QVector2D vec = aPressWorld - aPivotWorld;
        const float len = vec.length();
        if (!std::isfinite(vec.x()) || !std::isfinite(vec.y())
            || !std::isfinite(len) || len <= 1.0e-6f) {
            mTargets.clear();
            return false;
        }
        mRotateRadius = double(len);
        mRotateLastVec = vec / len;
        mRotateAccum = 0.0;
    } else if (mKind == GroupGestureKind::ScaleUniform) {
        const QVector2D vec = aPressWorld - aPivotWorld;
        const float len = vec.length();
        if (!std::isfinite(len) || len <= 1.0e-6f) {
            mTargets.clear();
            return false;
        }
        mScaleDir = vec / len;
        mScaleBase = double(len);
    } else if (mKind == GroupGestureKind::ScaleAxisX
               || mKind == GroupGestureKind::ScaleAxisY) {
        mAxis = (mKind == GroupGestureKind::ScaleAxisX) ? 0 : 1;
        const double coord = mAxis == 0
            ? double(aPressWorld.x()) - double(aPivotWorld.x())
            : double(aPressWorld.y()) - double(aPivotWorld.y());
        if (!std::isfinite(coord) || std::abs(coord) <= 1.0e-6) {
            mTargets.clear();
            return false;
        }
        mAxisBase = coord;
    }

    mActive = true;
    return true;
}

core::ChannelKey* GroupTransformGesture::createKey(
    cmnd::Stack& aStack, GroupGestureTarget& aTarget, int aSlot, float aSeed
) {
    GroupGestureSlot& slot = aTarget.channels[aSlot];
    if (!slot.track || !aTarget.line) {
        return nullptr;
    }
    if (core::ChannelKey* existing = aTarget.line->channelKey(
            slot.type, slot.component, mPinnedFrame)) {
        slot.key = existing;
        return existing;
    }
    auto* key = new core::ChannelKey(slot.type, slot.component);
    key->setFrame(mPinnedFrame);
    key->setValue(slot.track->clamp(slot.track->quantize(aSeed)));
    const core::ChannelKey* before = slot.track->keyBeforeOrAt(mPinnedFrame - 1);
    key->easing() = before ? before->easing() : util::Easing::defaultParam();
    key->setLinked(slot.linked);
    aStack.push(new cmnd::GrabNewObject<core::ChannelKey>(key));
    aStack.push(aTarget.line->createChannelPusher(
        slot.type, slot.component, mPinnedFrame, key
    ));
    slot.key = key;
    slot.keyCreated = true;
    return key;
}

void GroupTransformGesture::buildEvent(
    core::TimeLineEvent& aEvent, bool aPushKey
) const {
    aEvent = core::TimeLineEvent();
    aEvent.setType(
        aPushKey ? core::TimeLineEvent::Type_PushKey
                 : core::TimeLineEvent::Type_ChangeKeyValue
    );
    for (const GroupGestureTarget& target : mTargets) {
        if (!target.node || !target.line) {
            continue;
        }
        bool baseWritten[4] = { false, false, false, false };
        for (int i = 0; i < GroupSlot_Count; ++i) {
            const GroupGestureSlot& slot = target.channels[i];
            if (!slot.track || (!slot.touched && !slot.keyCreated)) {
                continue;
            }
            if (slot.editIndex < 0 && !slot.keyCreated) {
                continue;
            }
            if (slot.key) {
                aEvent.pushTarget(
                    *target.node,
                    core::TimeKeyPos(*target.line, slot.type, mPinnedFrame, slot.component)
                );
            } else {
                const int idx = typeIndex(slot.type);
                if (idx >= 0) {
                    baseWritten[idx] = true;
                }
            }
        }
        if (baseWritten[0]) aEvent.pushBaseValueTarget(*target.node, core::TimeKeyType_Move);
        if (baseWritten[1]) aEvent.pushBaseValueTarget(*target.node, core::TimeKeyType_Rotate);
        if (baseWritten[2]) aEvent.pushBaseValueTarget(*target.node, core::TimeKeyType_Scale);
        if (baseWritten[3]) aEvent.pushBaseValueTarget(*target.node, core::TimeKeyType_Shear);
    }
}

GroupTransformGesture::Result GroupTransformGesture::commitFirst(
    const QVector<Sample>& aSamples
) {
    cmnd::Stack& stack = mProject->commandStack();
    bool anyKeyCreated = false;
    bool committed = false;
    core::TimeLineEvent firstEvent;
    {
        const QString name = mKind == GroupGestureKind::Move
            ? CmndName::tr("move multiple layers")
            : CmndName::tr("transform multiple layers");
        cmnd::ScopedMacro macro(stack, name);
        auto* notifier = new TimeLineUtil::Notifier(*mProject, false);
        auto* command = new AffineChannelsCommand();
        mEditNext.clear();

        for (int t = 0; t < mTargets.size(); ++t) {
            GroupGestureTarget& target = mTargets[t];
            if (!target.valid) {
                continue;
            }
            const Sample& sample = aSamples[t];
            for (int i = 0; i < GroupSlot_Count; ++i) {
                GroupGestureSlot& slot = target.channels[i];
                slot.keyCreated = false;
                slot.editIndex = -1;
                slot.touched = false;
                if (!slot.track) {
                    continue;
                }
                const quint8 bit = quint8(slotBit(i));
                const bool active = sample.solvedOk && slot.potential
                    && (sample.mask & bit) != 0;
                const float cand = i == GroupSlot_MoveX ? sample.pos.x()
                    : i == GroupSlot_MoveY ? sample.pos.y()
                    : i == GroupSlot_Rotate ? sample.values.rotate
                    : i == GroupSlot_ScaleX ? sample.values.scale.x()
                    : i == GroupSlot_ScaleY ? sample.values.scale.y()
                    : sample.values.shear;
                // Create missing keys for every potential property on a valid
                // target, even if this first sample is proportional-skipped or
                // unsolved, so a later in-range/valid sample can resume. Forced
                // keys are created even when the property is not potential.
                const bool needCreate = slot.createsKey && !slot.key
                    && (slot.potential || slot.forceKey);
                if (needCreate) {
                    if (createKey(stack, target, i, slot.pressValue)) {
                        slot.keyCreated = true;
                        anyKeyCreated = true;
                        slot.touched = true;
                    }
                }
                if (!slot.potential && !slot.keyCreated) {
                    continue;
                }
                const float initial = (active && !sample.rangeSkipped)
                    ? cand : slot.pressValue;
                slot.editIndex = command->addEdit(slot.track, slot.key, initial);
                slot.written = initial;
                mEditNext.push_back(initial);
                if (active) {
                    // Range-skipped roots still participate in the event with
                    // their press value, so consumers see the whole target set.
                    slot.touched = true;
                }
            }
        }

        if (command->editCount() > 0) {
            core::TimeLineEvent event;
            buildEvent(event, anyKeyCreated);
            firstEvent = event;
            notifier->event() = event;
            macro.grabListener(notifier);
            // Pushed LAST: Stack::isModifiable must name this aggregate command.
            stack.push(command);
            mCommand = command;
            committed = true;
        } else {
            delete command;
            delete notifier;
        }
    }
    if (!committed) {
        return Result::Unchanged;
    }
    mMacro = stack.lastCommand();
    mEvents.push(firstEvent);
    return Result::Changed;
}

GroupTransformGesture::Result GroupTransformGesture::drag(
    const QVector2D& aWorldPos
) {
    if (!mActive || mAborted) {
        return mAborted ? Result::Aborted : Result::Unchanged;
    }
    if (!std::isfinite(aWorldPos.x()) || !std::isfinite(aWorldPos.y())) {
        return Result::Rejected;
    }
    if (mCommand && !mProject->commandStack().isModifiable(mCommand)) {
        mAborted = true;
        return Result::Aborted;
    }

    double rotationAngle = 0.0;
    double factor = 1.0;
    QVector2D delta;
    if (mKind == GroupGestureKind::Move) {
        delta = aWorldPos - mPressWorld;
        if (!std::isfinite(delta.x()) || !std::isfinite(delta.y())) {
            return Result::Rejected;
        }
    } else if (mKind == GroupGestureKind::Rotate) {
        const QVector2D vec = aWorldPos - mPivotWorld;
        if (!std::isfinite(vec.x()) || !std::isfinite(vec.y())) {
            return Result::Rejected;
        }
        const double minRadius = std::max(1.0e-6, mRotateRadius * 1.0e-4);
        if (double(vec.length()) > minRadius) {
            if (mRotateLastVec.length() > core::Constant::normalizable()) {
                mRotateAccum += util::MathUtil::getAngleDifferenceRad(
                    mRotateLastVec, vec
                );
            }
            mRotateLastVec = vec / vec.length();
        }
        rotationAngle = mRotateAccum;
        if (!std::isfinite(rotationAngle)) {
            warnSkippedOnce();
            return Result::Rejected;
        }
    } else if (mKind == GroupGestureKind::ScaleUniform) {
        const QVector2D rel = aWorldPos - mPivotWorld;
        const double projection = double(QVector2D::dotProduct(rel, mScaleDir));
        factor = projection / mScaleBase;
        if (!std::isfinite(factor) || factor == 0.0) {
            warnSkippedOnce();
            return Result::Rejected;
        }
    } else {
        const double coord = mAxis == 0
            ? double(aWorldPos.x()) - double(mPivotWorld.x())
            : double(aWorldPos.y()) - double(mPivotWorld.y());
        factor = coord / mAxisBase;
        if (!std::isfinite(factor) || factor == 0.0) {
            warnSkippedOnce();
            return Result::Rejected;
        }
    }

    QVector<Sample> samples;
    samples.resize(mTargets.size());
    for (int t = 0; t < mTargets.size(); ++t) {
        GroupGestureTarget& target = mTargets[t];
        if (!target.valid) {
            continue;
        }
        target.sampledSkipped = false;
        Sample& sample = samples[t];
        GroupAffineSolved solved;
        bool ok = false;
        if (mKind == GroupGestureKind::Move) {
            ok = solveGroupTranslation(target.context, delta, solved);
        } else if (mKind == GroupGestureKind::Rotate) {
            ok = solveGroupWorldRotation(
                target.context, mPivotWorld, rotationAngle, solved
            );
        } else if (mKind == GroupGestureKind::ScaleUniform) {
            ok = solveGroupUniformScale(target.context, mPivotWorld, factor, solved);
        } else {
            ok = solveGroupAxisScale(
                target.context, mPivotWorld, mAxis, factor, solved
            );
        }
        if (!ok) {
            target.sampledSkipped = true;
            warnSkippedOnce();
            continue;
        }
        sample.solvedOk = true;
        sample.mask = solved.activeMask;
        sample.values = solved.values;
        sample.pos = solved.pos;
        sample.cand[GroupSlot_MoveX] = solved.pos.x();
        sample.cand[GroupSlot_MoveY] = solved.pos.y();
        sample.cand[GroupSlot_Rotate] = solved.values.rotate;
        sample.cand[GroupSlot_ScaleX] = solved.values.scale.x();
        sample.cand[GroupSlot_ScaleY] = solved.values.scale.y();
        sample.cand[GroupSlot_Shear] = solved.values.shear;

        bool inRange = true;
        for (int i = 0; i < GroupSlot_Count; ++i) {
            const quint8 bit = quint8(slotBit(i));
            if ((sample.mask & bit) == 0) {
                continue;
            }
            const GroupGestureSlot& slot = target.channels[i];
            if (!slot.track || !valueAllowed(*slot.track, sample.cand[i])) {
                inRange = false;
                break;
            }
        }
        if (!inRange) {
            target.rangeSkipped = true;
            sample.rangeSkipped = true;
            warnSkippedOnce();
        } else {
            target.rangeSkipped = false;
        }
    }

    if (!mCommand) {
        bool anyChanged = false;
        for (int t = 0; t < mTargets.size(); ++t) {
            const GroupGestureTarget& target = mTargets[t];
            const Sample& sample = samples[t];
            if (!target.valid || !sample.solvedOk || sample.rangeSkipped) {
                continue;
            }
            for (int i = 0; i < GroupSlot_Count; ++i) {
                const GroupGestureSlot& slot = target.channels[i];
                if (!slot.track || !slot.potential
                    || (sample.mask & quint8(slotBit(i))) == 0) {
                    continue;
                }
                if (!sameValue(sample.cand[i], slot.pressValue)) {
                    anyChanged = true;
                    break;
                }
            }
            if (anyChanged) {
                break;
            }
        }
        if (!anyChanged) {
            return Result::Unchanged;
        }
        auto r = commitFirst(samples);
        return r;
    }

    QVector<float> next = mEditNext;
    bool changed = false;
    for (int t = 0; t < mTargets.size(); ++t) {
        GroupGestureTarget& target = mTargets[t];
        const Sample& sample = samples[t];
        if (!target.valid || !sample.solvedOk || sample.rangeSkipped) {
            continue;
        }
        for (int i = 0; i < GroupSlot_Count; ++i) {
            GroupGestureSlot& slot = target.channels[i];
            const quint8 bit = quint8(slotBit(i));
            const bool active = slot.potential && (sample.mask & bit) != 0;
            if (active && !slot.touched && slot.editIndex >= 0) {
                slot.touched = true;
            }
            if (slot.editIndex < 0) {
                continue;
            }
            const float cand = active ? sample.cand[i] : slot.pressValue;
            if (!sameValue(cand, slot.written)) {
                slot.written = cand;
                if (slot.editIndex < next.size()) {
                    next[slot.editIndex] = cand;
                }
                changed = true;
            }
        }
    }
    if (!changed) {
        return Result::Unchanged;
    }
    mEditNext = next;
    mCommand->modifyValues(mEditNext);
    core::TimeLineEvent event;
    buildEvent(event, false);
    mEvents.push(event);
    return Result::Changed;
}

bool GroupTransformGesture::isNetZero() const {
    if (!mCommand) {
        return false;
    }
    for (const GroupGestureTarget& target : mTargets) {
        if (!target.valid) {
            continue;
        }
        for (int i = 0; i < GroupSlot_Count; ++i) {
            const GroupGestureSlot& slot = target.channels[i];
            if (slot.editIndex < 0) {
                continue;
            }
            if (!sameValue(slot.written, slot.pressValue)) {
                return false;
            }
        }
    }
    return true;
}

void GroupTransformGesture::end() {
    if (mActive && mProject) {
        bool discarded = false;
        if (isNetZero() && mMacro) {
            discarded = mProject->commandStack().discardLastEdit(mMacro);
        }
        if (discarded) {
            mEvents.discard();
        } else if (mCommand || !mEvents.isEmpty()) {
            mEvents.flush();
        }
    }
    mEvents.discard();
    mMacro = nullptr;
    mActive = false;
    mAborted = false;
    mCommand = nullptr;
    mProject = nullptr;
    mLogger = nullptr;
    mTargets.clear();
    mEditNext.clear();
}

bool GroupTransformGesture::isSkipped(core::ObjectNode* aNode) const {
    if (!mActive) {
        return false;
    }
    for (const GroupGestureTarget& target : mTargets) {
        if (target.node == aNode) {
            return !target.valid || target.skippedLocalSingular
                || target.rangeSkipped || target.sampledSkipped;
        }
    }
    return false;
}

} // namespace srt
} // namespace ctrl
