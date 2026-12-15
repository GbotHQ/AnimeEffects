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

bool isSimilarityLinear(const double aMatrix[4]) {
    const double n0 = aMatrix[0] * aMatrix[0] + aMatrix[2] * aMatrix[2];
    const double n1 = aMatrix[1] * aMatrix[1] + aMatrix[3] * aMatrix[3];
    const double dot = aMatrix[0] * aMatrix[1] + aMatrix[2] * aMatrix[3];
    const double scale = std::max(1.0, std::max(n0, n1));
    return std::abs(n0 - n1) <= 1.0e-4 * scale
        && std::abs(dot) <= 1.0e-4 * scale;
}

} // namespace

GroupTransformGesture::GroupTransformGesture() {}

GroupTransformGesture::~GroupTransformGesture() {}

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

void GroupTransformGesture::setupSlots(
    GroupGestureTarget& aTarget, int aFrame, bool aSimilarityParent
) {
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

    const bool similarityRotate = mKind == GroupGestureKind::Rotate && aSimilarityParent;
    const bool affineKind = mKind != GroupGestureKind::Move;
    for (int i = 0; i < GroupSlot_Count; ++i) {
        GroupGestureSlot& slot = aTarget.channels[i];
        switch (i) {
        case GroupSlot_MoveX:
        case GroupSlot_MoveY:
            slot.potential = true;
            break;
        case GroupSlot_Rotate:
            slot.potential = affineKind
                && (mKind == GroupGestureKind::Rotate
                    || mKind == GroupGestureKind::ScaleAxisX
                    || mKind == GroupGestureKind::ScaleAxisY);
            if (similarityRotate) {
                slot.potential = true;
            }
            break;
        case GroupSlot_ScaleX:
        case GroupSlot_ScaleY:
            slot.potential = affineKind
                && !(similarityRotate);
            break;
        case GroupSlot_Shear:
            slot.potential = affineKind
                && mKind != GroupGestureKind::ScaleUniform
                && !similarityRotate;
            break;
        default:
            break;
        }
    }
    // A similarity rotation only rotates: Scale/Shear never change.
    if (similarityRotate) {
        aTarget.channels[GroupSlot_ScaleX].potential = false;
        aTarget.channels[GroupSlot_ScaleY].potential = false;
        aTarget.channels[GroupSlot_Shear].potential = false;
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
        const double parentLin[4] = {
            parent(0, 0), parent(0, 1), parent(1, 0), parent(1, 1)
        };
        const bool similarity = isSimilarityLinear(parentLin);

        setupSlots(target, mPinnedFrame, similarity);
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
        if (!std::isfinite(vec.x()) || !std::isfinite(vec.y())
            || vec.length() <= core::Constant::normalizable()) {
            mTargets.clear();
            return false;
        }
        mRotateLastVec = vec.normalized();
        mRotateAccum = 0.0;
    } else if (mKind == GroupGestureKind::ScaleUniform) {
        const QVector2D vec = aPressWorld - aPivotWorld;
        const float len = vec.length();
        if (!std::isfinite(len) || len <= core::Constant::normalizable()) {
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
        if (!std::isfinite(coord)
            || std::abs(coord) <= double(core::Constant::normalizable())) {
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
    {
        const QString name = mKind == GroupGestureKind::Move
            ? CmndName::tr("move multiple layers")
            : CmndName::tr("transform multiple layers");
        cmnd::ScopedMacro macro(stack, name);
        auto* notifier = new TimeLineUtil::Notifier(*mProject);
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
                const bool active = sample.solvedOk && (sample.mask & bit) != 0;
                const float cand = i == GroupSlot_MoveX ? sample.pos.x()
                    : i == GroupSlot_MoveY ? sample.pos.y()
                    : i == GroupSlot_Rotate ? sample.values.rotate
                    : i == GroupSlot_ScaleX ? sample.values.scale.x()
                    : i == GroupSlot_ScaleY ? sample.values.scale.y()
                    : sample.values.shear;
                const bool needCreate = slot.createsKey && !slot.key && sample.solvedOk
                    && ((active && slot.potential) || slot.forceKey);
                if (needCreate) {
                    if (createKey(stack, target, i, slot.pressValue)) {
                        slot.keyCreated = true;
                        anyKeyCreated = true;
                        slot.touched = true;
                    }
                }
                bool addEdit = false;
                float initial = slot.pressValue;
                if (active && slot.potential) {
                    addEdit = true;
                    // A range-skipped root keeps its press value in the edit
                    // slot (and any created key) so a later in-range sample in
                    // the same gesture can resume from the press snapshot.
                    initial = sample.rangeSkipped ? slot.pressValue : cand;
                    slot.touched = true;
                } else if (slot.potential && slot.key) {
                    addEdit = true;
                    initial = slot.pressValue;
                } else if (slot.potential && !slot.createsKey) {
                    addEdit = true;
                    initial = slot.pressValue;
                }
                if (addEdit) {
                    slot.editIndex = command->addEdit(slot.track, slot.key, initial);
                    slot.written = initial;
                    mEditNext.push_back(initial);
                }
            }
        }

        if (command->editCount() > 0) {
            core::TimeLineEvent event;
            buildEvent(event, anyKeyCreated);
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
        if (vec.length() > 1.0f) {
            if (mRotateLastVec.length() > core::Constant::normalizable()) {
                mRotateAccum += util::MathUtil::getAngleDifferenceRad(
                    mRotateLastVec, vec
                );
            }
            mRotateLastVec = vec.normalized();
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
            const bool active = (sample.mask & bit) != 0;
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
    mProject->onTimeLineModified(event, false);
    return Result::Changed;
}

void GroupTransformGesture::end() {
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
