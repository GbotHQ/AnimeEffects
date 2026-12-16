#include "ctrl/srt/srt_MovePosition.h"

#include <cmath>
#include <limits>
#include <QMatrix4x4>

#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"
#include "core/ChannelKey.h"
#include "core/ChannelSpec.h"
#include "core/ChannelTrack.h"
#include "core/Linear2.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyPos.h"
#include "core/KeyingPolicy.h"
#include "ctrl/CmndName.h"
#include "ctrl/TimeLineUtil.h"

namespace ctrl {
namespace srt {

namespace {

bool allFinite(const QMatrix4x4& aMatrix) {
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            if (!std::isfinite(aMatrix(row, column))) {
                return false;
            }
        }
    }
    return true;
}

bool linearInverse(const QMatrix4x4& aParent, double aInv[4]) {
    if (!allFinite(aParent)) {
        return false;
    }
    const double a = aParent(0, 0);
    const double b = aParent(0, 1);
    const double c = aParent(1, 0);
    const double d = aParent(1, 1);
    // One shared finite/relative-invertibility guard for every SRT path.
    return core::invertLinear2(a, b, c, d, aInv);
}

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

bool samePosition(const QVector2D& aLhs, const QVector2D& aRhs) {
    return sameValue(aLhs.x(), aRhs.x()) && sameValue(aLhs.y(), aRhs.y());
}

bool valueAllowed(const core::ChannelTrack& aTrack, double aValue) {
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

core::ChannelKey* pushNewPositionKey(
    cmnd::Stack& aStack, core::TimeLine& aLine, int aComponent, int aFrame,
    float aSeed, bool aLinked
) {
    core::ChannelTrack* track = aLine.channelTrack(core::TimeKeyType_Move, aComponent);
    if (!track) {
        return nullptr;
    }
    if (core::ChannelKey* existing = aLine.channelKey(core::TimeKeyType_Move, aComponent, aFrame)) {
        return existing;
    }
    auto* key = new core::ChannelKey(core::TimeKeyType_Move, aComponent);
    key->setFrame(aFrame);
    key->setValue(track->clamp(track->quantize(aSeed)));
    const core::ChannelKey* before = track->keyBeforeOrAt(aFrame - 1);
    key->easing() = before ? before->easing() : util::Easing::defaultParam();
    key->setLinked(aLinked);
    aStack.push(new cmnd::GrabNewObject<core::ChannelKey>(key));
    aStack.push(aLine.createChannelPusher(core::TimeKeyType_Move, aComponent, aFrame, key));
    return key;
}

} // namespace

bool movePositionRootIsSkipped(
    core::TimeLine& aLine, bool aGroupMode, bool* aBound, bool* aSingular
) {
    const bool bound = aLine.current().bone().isUnderOfBinding()
        || aLine.working().bone().isUnderOfBinding();
    double inv[4] = {1.0, 0.0, 0.0, 1.0};
    const bool singular = !linearInverse(aLine.current().srt().parentMatrix(), inv)
        || !aLine.channelTrack(core::TimeKeyType_Move, 0)
        || !aLine.channelTrack(core::TimeKeyType_Move, 1);
    if (aBound) {
        *aBound = bound;
    }
    if (aSingular) {
        *aSingular = singular;
    }
    return aGroupMode ? (bound || singular) : singular;
}

//-------------------------------------------------------------------------------------------------
int MovePositionCommand::addEdit(
    core::ChannelTrack* aTrack, core::ChannelKey* aKey, float aNext
) {
    Edit edit;
    edit.track = aTrack;
    edit.key = aKey;
    edit.next = aNext;
    mEdits.push_back(edit);
    return mEdits.size() - 1;
}

void MovePositionCommand::modifyValues(const QVector<float>& aNextValues) {
    for (int i = 0; i < mNext.size() && i < aNextValues.size(); ++i) {
        mNext[i] = aNextValues[i];
        if (i < mEdits.size()) {
            mEdits[i].next = aNextValues[i];
        }
    }
    if (mDone) {
        redo();
    }
}

void MovePositionCommand::exec() {
    mNext.resize(mEdits.size());
    for (int i = 0; i < mEdits.size(); ++i) {
        Edit& edit = mEdits[i];
        edit.previous = edit.key ? edit.key->value()
                                 : (edit.track ? edit.track->baseValue() : 0.0f);
        mNext[i] = edit.next;
    }
    redo();
}

void MovePositionCommand::undo() {
    QVector<float> previous;
    previous.reserve(mEdits.size());
    for (const Edit& edit : mEdits) {
        previous.push_back(edit.previous);
    }
    write(previous);
    mDone = false;
}

void MovePositionCommand::redo() {
    write(mNext);
    mDone = true;
}

void MovePositionCommand::write(const QVector<float>& aValues) {
    for (int i = 0; i < mEdits.size() && i < aValues.size(); ++i) {
        const Edit& edit = mEdits[i];
        if (!edit.track) {
            continue;
        }
        const float value = edit.track->clamp(edit.track->quantize(aValues[i]));
        if (edit.key) {
            edit.key->setValue(value);
        } else {
            edit.track->setBaseValue(value);
        }
    }
}

//-------------------------------------------------------------------------------------------------
MovePositionGesture::MovePositionGesture() {}

MovePositionGesture::~MovePositionGesture() { end(); }

bool MovePositionGesture::begin(
    core::Project& aProject, const SRTParam& aParam,
    const QVector<core::ObjectNode*>& aRoots, const QVector2D& aPressWorld,
    bool aGroupMode, UILogger* aLogger, ExtraCommit aExtra
) {
    end();
    mProject = &aProject;
    mParam = aParam;
    mGroupMode = aGroupMode;
    mLogger = aLogger;
    mExtra = std::move(aExtra);
    mTargets.clear();
    mWritten.clear();
    mEditNext.clear();
    mPinnedFrame = aProject.animator().currentFrame().get();
    mPressWorld = aPressWorld;
    mCommand = nullptr;
    mMacro = nullptr;
    mActive = false;
    mAborted = false;
    mRangeWarned = false;
    mEvents.begin(&aProject);

    int writableCount = 0;
    for (core::ObjectNode* root : aRoots) {
        MovePositionTarget target;
        target.node = root;
        target.line = root ? root->timeLine() : nullptr;
        if (!target.line) {
            target.writable = false;
            target.skippedSingular = true;
            mTargets.push_back(target);
            mWritten.push_back(QVector2D());
            continue;
        }
        core::TimeLine& line = *target.line;
        bool bound = false;
        bool singular = false;
        const bool skipped = movePositionRootIsSkipped(line, mGroupMode, &bound, &singular);
        target.skippedBound = bound && mGroupMode;
        target.skippedSingular = singular;
        target.writable = !skipped;
        if (!target.writable) {
            mTargets.push_back(target);
            mWritten.push_back(QVector2D());
            continue;
        }
        if (!linearInverse(line.current().srt().parentMatrix(), target.inv)) {
            target.writable = false;
            target.skippedSingular = true;
            mTargets.push_back(target);
            mWritten.push_back(QVector2D());
            continue;
        }
        target.keyLinked = line.frameEditIsLinked(core::TimeKeyType_Move, mPinnedFrame);

        QVector2D sampled = line.current().srt().pos();
        if (!core::keying::hasKeysInChannels(line, core::TimeKeyType_Move, 0, 2)) {
            sampled = QVector2D(
                line.channelBaseValue(core::TimeKeyType_Move, 0),
                line.channelBaseValue(core::TimeKeyType_Move, 1)
            );
        }

        const bool createsKey = core::keying::createsKeyOnEdit(
            line, core::TimeKeyType_Move, 0, 2, mParam.autoKey, mParam.necessarilyMove
        );
        bool missingTrack = false;
        for (int c = 0; c < 2; ++c) {
            MovePositionChannel& channel = target.channel[c];
            channel.track = line.channelTrack(core::TimeKeyType_Move, c);
            if (!channel.track) {
                missingTrack = true;
                continue;
            }
            core::ChannelKey* existing = line.channelKey(
                core::TimeKeyType_Move, c, mPinnedFrame
            );
            channel.key = existing;
            if (existing) {
                channel.createsKey = false;
                channel.valueAtPress = existing->value();
            } else if (createsKey) {
                channel.createsKey = true;
                channel.valueAtPress = c == 0 ? sampled.x() : sampled.y();
            } else {
                channel.createsKey = false;
                channel.valueAtPress = channel.track->baseValue();
            }
        }
        if (missingTrack) {
            target.writable = false;
            target.skippedSingular = true;
            mTargets.push_back(target);
            mWritten.push_back(QVector2D());
            continue;
        }
        target.pressPos = QVector2D(
            target.channel[0].valueAtPress, target.channel[1].valueAtPress
        );
        mTargets.push_back(target);
        mWritten.push_back(target.pressPos);
        ++writableCount;
    }

    mActive = writableCount > 0;
    return mActive;
}

void MovePositionGesture::warnRangeOnce() {
    if (mRangeWarned || !mLogger) {
        return;
    }
    mRangeWarned = true;
    mLogger->pushLog(
        UILog::tr("SRT Editor : ") + UILog::tr(
            "A selected layer moves outside the valid position range and was skipped."
        ),
        UILogType_Warn
    );
}

bool MovePositionGesture::drag(const QVector2D& aWorldPos) {
    if (!mActive || mAborted) {
        return false;
    }
    cmnd::Stack& stack = mProject->commandStack();
    if (mCommand && !stack.isModifiable(mCommand)) {
        // An undo/redo or another edit took the modifiable slot mid-drag. Abort
        // further writes: never open a second macro or split one gesture into
        // two undo entries.
        mAborted = true;
        return false;
    }

    const double dx = double(aWorldPos.x()) - double(mPressWorld.x());
    const double dy = double(aWorldPos.y()) - double(mPressWorld.y());

    QVector<QVector2D> next = mWritten;
    bool anyChanged = false;
    bool rangeSkippedAny = false;
    for (int i = 0; i < mTargets.size(); ++i) {
        MovePositionTarget& target = mTargets[i];
        if (!target.writable) {
            continue;
        }
        const double lx = target.inv[0] * dx + target.inv[1] * dy;
        const double ly = target.inv[2] * dx + target.inv[3] * dy;
        const double nx = double(target.pressPos.x()) + lx;
        const double ny = double(target.pressPos.y()) + ly;
        if (!valueAllowed(*target.channel[0].track, nx)
            || !valueAllowed(*target.channel[1].track, ny)) {
            if (!target.rangeSkipped) {
                target.rangeSkipped = true;
                rangeSkippedAny = true;
                warnRangeOnce();
            }
            continue;
        }
        // Returning in range within the same gesture resumes the root from its
        // press snapshot; a skip is a property of this sample, not a lockout.
        target.rangeSkipped = false;
        const QVector2D candidate = QVector2D(float(nx), float(ny));
        if (candidate != mWritten[i]) {
            next[i] = candidate;
            anyChanged = true;
        }
    }

    if (!mCommand) {
        if (!anyChanged) {
            return rangeSkippedAny;
        }
        return commitFirst(next);
    }

    if (!anyChanged) {
        return rangeSkippedAny;
    }

    // Later samples rewrite the aggregate command and announce one event with
    // all affected targets (never a notifier per target, never a new macro).
    QVector<float> editValues = mEditNext;
    bool editChanged = false;
    for (int i = 0; i < mTargets.size(); ++i) {
        MovePositionTarget& target = mTargets[i];
        if (target.editIndex[0] < 0) {
            continue;
        }
        if (!target.writable || target.rangeSkipped) {
            continue;
        }
        if (next[i] == mWritten[i]) {
            continue;
        }
        const float values[2] = { next[i].x(), next[i].y() };
        for (int c = 0; c < 2; ++c) {
            const int index = target.editIndex[c];
            if (index >= 0 && index < editValues.size()) {
                editValues[index] = values[c];
                editChanged = true;
            }
        }
        mWritten[i] = next[i];
    }
    if (!editChanged) {
        return rangeSkippedAny;
    }
    mEditNext = editValues;
    mCommand->modifyValues(mEditNext);

    core::TimeLineEvent event;
    buildMoveEvent(event, core::TimeLineEvent::Type_ChangeKeyValue);
    mEvents.push(event);
    return true;
}

bool MovePositionGesture::commitFirst(const QVector<QVector2D>& aNext) {
    // At least one writable, in-range target changed from its press value.
    QVector<int> participants;
    for (int i = 0; i < mTargets.size(); ++i) {
        const MovePositionTarget& target = mTargets[i];
        if (!target.writable) {
            continue;
        }
        // Include every writable root even if this first committing sample was
        // range-skipped/unchanged: the aggregate command must own its edit slots
        // so a later in-range sample in the same gesture can resume it.
        participants.push_back(i);
    }
    if (participants.isEmpty()) {
        return false;
    }

    cmnd::Stack& stack = mProject->commandStack();
    core::TimeLineEvent firstEvent;
    {
        cmnd::ScopedMacro macro(
            stack, mGroupMode ? CmndName::tr("move multiple layers") : CmndName::tr("update a move key")
        );
        auto* notifier = new TimeLineUtil::Notifier(*mProject, false);
        auto* command = new MovePositionCommand();
        bool anyKeyCreated = false;
        mEditNext.clear();

        for (int index : participants) {
            MovePositionTarget& target = mTargets[index];
            const float values[2] = { aNext[index].x(), aNext[index].y() };
            for (int c = 0; c < 2; ++c) {
                MovePositionChannel& channel = target.channel[c];
                core::ChannelKey* key = channel.key;
                if (!key && channel.createsKey) {
                    key = pushNewPositionKey(
                        stack, *target.line, c, mPinnedFrame,
                        channel.valueAtPress, target.keyLinked
                    );
                    if (key) {
                        anyKeyCreated = true;
                        channel.key = key;
                    }
                }
                const int editIndex = command->addEdit(channel.track, key, values[c]);
                target.editIndex[c] = editIndex;
                mEditNext.push_back(values[c]);
            }
        }

        core::TimeLineEvent event;
        buildMoveEvent(event, core::TimeLineEvent::Type_ChangeKeyValue);

        if (mExtra) {
            core::TimeLine* line = nullptr;
            for (const MovePositionTarget& target : mTargets) {
                if (target.line) {
                    line = target.line;
                    break;
                }
            }
            if (line) {
                mExtra(stack, *line, mPinnedFrame, event, anyKeyCreated);
            }
        }

        event.setType(
            anyKeyCreated ? core::TimeLineEvent::Type_PushKey
                          : core::TimeLineEvent::Type_ChangeKeyValue
        );
        firstEvent = event;
        notifier->event() = event;
        macro.grabListener(notifier);

        // The aggregate command is pushed LAST so Stack::isModifiable names it.
        stack.push(command);
        mCommand = command;
    }
    // The macro has executed now; its outer command is the stack top.
    mMacro = stack.lastCommand();
    mEvents.push(firstEvent);
    for (int i = 0; i < mTargets.size(); ++i) {
        if (mTargets[i].editIndex[0] >= 0) {
            mWritten[i] = aNext[i];
        }
    }
    return true;
}

void MovePositionGesture::buildMoveEvent(
    core::TimeLineEvent& aEvent, core::TimeLineEvent::Type aType
) const {
    aEvent = core::TimeLineEvent();
    aEvent.setType(aType);
    for (const MovePositionTarget& target : mTargets) {
        if (!target.node || !target.line || target.editIndex[0] < 0) {
            continue;
        }
        bool anyBase = false;
        bool anyKey = false;
        for (int c = 0; c < 2; ++c) {
            const MovePositionChannel& channel = target.channel[c];
            if (channel.key) {
                aEvent.pushTarget(
                    *target.node,
                    core::TimeKeyPos(*target.line, core::TimeKeyType_Move, mPinnedFrame, c)
                );
                anyKey = true;
            } else {
                anyBase = true;
            }
        }
        (void)anyKey;
        if (anyBase) {
            aEvent.pushBaseValueTarget(*target.node, core::TimeKeyType_Move);
        }
    }
}

bool MovePositionGesture::isNetZero() const {
    if (!mCommand) {
        return false;
    }
    for (int i = 0; i < mTargets.size(); ++i) {
        const MovePositionTarget& target = mTargets[i];
        if (target.editIndex[0] < 0) {
            continue;
        }
        if (!samePosition(mWritten[i], target.pressPos)) {
            return false;
        }
    }
    return true;
}

void MovePositionGesture::end() {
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
}

bool MovePositionGesture::isSkipped(core::ObjectNode* aNode) const {
    // The dynamic range/skip state belongs to the in-flight gesture. Once the
    // gesture ends, a root skipped at an extreme pointer position must not stay
    // marked skipped or block the next press in a group mode.
    if (!mActive) {
        return false;
    }
    for (const MovePositionTarget& target : mTargets) {
        if (target.node == aNode) {
            return !target.writable || target.rangeSkipped;
        }
    }
    return false;
}

QVector2D MovePositionGesture::positionFor(core::ObjectNode* aNode) const {
    for (int i = 0; i < mTargets.size(); ++i) {
        if (mTargets[i].node == aNode) {
            return mWritten[i];
        }
    }
    return QVector2D();
}

} // namespace srt
} // namespace ctrl
