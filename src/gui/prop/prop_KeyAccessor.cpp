#include "gui/prop/prop_KeyAccessor.h"

#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"

#include "core/ChannelKey.h"
#include "core/AutoEasing.h"
#include "core/ChannelTrack.h"
#include "core/ImageKey.h"
#include "core/MoveKey.h"
#include "core/ObjectNode.h"
#include "core/PropertyTrack.h"
#include "core/StateKey.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/prop/PropertyBatch.h"
#include "ctrl/prop/PropertyDefinition.h"
#include "ctrl/prop/PropertyRead.h"
#include "ctrl/prop/StructuralActions.h"
#include "util/Easing.h"
#include "util/MathUtil.h"

namespace gui {
namespace prop {

namespace {
} // namespace

KeyAccessor::KeyAccessor() = default;

void KeyAccessor::setProject(core::Project* aProject) {
    mLive.end();
    mProject = aProject;
}

void KeyAccessor::setTarget(core::ObjectNode* aTarget) {
    mLive.end();
    mTarget = aTarget;
}

void KeyAccessor::endLivePreview() { mLive.end(); }

bool KeyAccessor::applyChannel(core::TimeKeyType aType, const QVector<int>& aComponents,
                               const QVector<double>& aValues, const QString& aName) {
    if (!isValid())
        return false;
    auto plan = ctrl::prop::buildChannelPlan(
        *mProject, targets(), getFrame(), mAutoKey, aType, aComponents, aValues, aName
    );
    if (!plan || plan->isEmpty())
        return false;
    if (plan->channelEdits.isEmpty() && plan->stateEdits.isEmpty()
        && plan->payloadEdits.isEmpty()) {
        return false;
    }
    cmnd::ScopedMacro macro(mProject->commandStack(), aName);
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(plan->event.type());
    notifier->event().targets() = plan->event.targets();
    notifier->event().baseValueTargets() = plan->event.baseValueTargets();
    macro.grabListener(notifier);
    ctrl::prop::PropertyPlan& ref = *plan;
    ctrl::prop::PropertyBatchCommand* command = ctrl::prop::mountPlan(*mProject, ref);
    return command != nullptr;
}

bool KeyAccessor::applyState(const QVector<ctrl::prop::StateFieldUpdate>& aUpdates,
                             const QString& aName) {
    if (!isValid())
        return false;
    auto plan = ctrl::prop::buildStatePlan(*mProject, targets(), getFrame(), aUpdates, aName);
    if (!plan || plan->isEmpty())
        return false;
    cmnd::ScopedMacro macro(mProject->commandStack(), aName);
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(plan->event.type());
    notifier->event().targets() = plan->event.targets();
    notifier->event().baseValueTargets() = plan->event.baseValueTargets();
    macro.grabListener(notifier);
    ctrl::prop::PropertyPlan& ref = *plan;
    ctrl::prop::PropertyBatchCommand* command = ctrl::prop::mountPlan(*mProject, ref);
    return command != nullptr;
}

bool KeyAccessor::commitOrApplyChannel(core::TimeKeyType aType, const QVector<int>& aComponents,
                                       const QVector<double>& aValues, const QString& aName) {
    if (!isValid())
        return false;
    if (mLive.isActive() && mLive.isChannel() && mLive.channelType() == aType
        && mLive.targets() == targets()) {
        // A preview of this field is open: finish its command instead of opening
        // a second undo entry. Match by component overlap.
        const QVector<int> live = mLive.components();
        bool overlap = false;
        for (int c : aComponents)
            overlap = overlap || live.contains(c);
        if (overlap) {
            QVector<double> finalValues = aValues;
            if (live.size() == 1 && aComponents.size() > 1) {
                const int at = aComponents.indexOf(live.first());
                if (at >= 0)
                    finalValues = QVector<double>{aValues.at(at)};
            }
            mLive.commitChannelValues(finalValues);
            return true;
        }
    }
    if (mLive.isActive())
        mLive.end();
    return applyChannel(aType, aComponents, aValues, aName);
}

bool KeyAccessor::previewChannelValues(core::TimeKeyType aType,
                                       const QVector<int>& aComponents,
                                       const QVector<double>& aValues) {
    if (!isValid())
        return false;
    if (mLive.isActive() && mLive.isChannel() && mLive.channelType() == aType
        && mLive.components() == aComponents && mLive.targets() == targets()) {
        mLive.previewChannelValues(aValues);
        return !mLive.isRejected();
    }
    if (mLive.isActive())
        mLive.end();
    if (!mLive.beginChannel(
            *mProject, targets(), getFrame(), mAutoKey, aType, aComponents, aValues,
            QStringLiteral("Update value")
        )) {
        return false;
    }
    mLive.previewChannelValues(aValues);
    return !mLive.isRejected();
}

// ---- defaults ----------------------------------------------------------------
void KeyAccessor::assignDefaultDepth(float aNext) {
    applyChannel(core::TimeKeyType_Depth, {0}, {double(aNext)}, QStringLiteral("Update depth"));
}
void KeyAccessor::assignDefaultOpacity(float aNext) {
    applyChannel(core::TimeKeyType_Opacity, {0}, {double(aNext)}, QStringLiteral("Update opacity"));
}
void KeyAccessor::assignDefaultHSV(QList<int> aNext) {
    applyChannel(
        core::TimeKeyType_HSV, {0, 1, 2}, {double(aNext.value(0)), double(aNext.value(1)),
                                           double(aNext.value(2))},
        QStringLiteral("Update HSV")
    );
}
void KeyAccessor::assignDefaultImageResource(img::ResourceNode& aNext) {
    if (!isValid())
        return;
    ctrl::prop::assignImageResources(
        *mProject, targets(), core::TimeLine::kBaseValueIndex, aNext
    );
}
void KeyAccessor::assignDefaultImageOffset(const QVector2D& aNext) {
    applyChannel(
        core::TimeKeyType_Image, {0, 1}, {double(aNext.x()), double(aNext.y())},
        QStringLiteral("Update image offset")
    );
}
void KeyAccessor::assignDefaultImageCellSize(int aNext) {
    if (!isValid())
        return;
    ctrl::prop::assignImageCellSizes(
        *mProject, targets(), core::TimeLine::kBaseValueIndex, aNext
    );
}

// ---- easing (not an Inspector row; preserved for the graph and old callers) ----
void KeyAccessor::assignMoveEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam())
        return;
    core::TimeLine& line = currline();
    const int frame = getFrame();
    QVector<int> comps;
    for (int c = 0; c < 4; ++c) {
        if (line.hasChannelKeys(core::TimeKeyType_Move, c))
            comps.append(c);
    }
    if (comps.isEmpty())
        return;
    cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update move key"));
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    macro.grabListener(notifier);
    for (int c : comps) {
        core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Move, c);
        core::ChannelKey* key = track ? track->keyAt(frame) : nullptr;
        if (!key) {
            auto plan = ctrl::prop::buildChannelPlan(
                *mProject, targets(), frame, true, core::TimeKeyType_Move, {c},
                {double(ctrl::prop::readChannelValue(
                    line, mProject->currentTimeInfo(), core::TimeKeyType_Move, c))},
                QStringLiteral("Update move key")
            );
            (void)plan;
            continue; // easing only edits existing keys; creation is out of scope here
        }
        mProject->commandStack().push(
            new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext)
        );
        notifier->event().pushTarget(*mTarget, core::TimeKeyPos(line, core::TimeKeyType_Move, frame, c));
    }
}
void KeyAccessor::assignRotateEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam())
        return;
    core::TimeLine& line = currline();
    const int frame = getFrame();
    core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Rotate, 0);
    core::ChannelKey* key = track ? track->keyAt(frame) : nullptr;
    if (!key)
        return;
    cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update rotation key"));
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Rotate, frame, 0)
    );
    macro.grabListener(notifier);
    mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
}
void KeyAccessor::assignScaleEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam())
        return;
    core::TimeLine& line = currline();
    if (!line.hasChannelKeys(core::TimeKeyType_Scale, 0)
        && !line.hasChannelKeys(core::TimeKeyType_Scale, 1)) {
        return;
    }
    const int frame = getFrame();
    cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update scale key"));
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    macro.grabListener(notifier);
    for (int c = 0; c < 2; ++c) {
        core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Scale, c);
        core::ChannelKey* key = track ? track->keyAt(frame) : nullptr;
        if (!key)
            continue;
        mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
        notifier->event().pushTarget(
            *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Scale, frame, c)
        );
    }
}
void KeyAccessor::assignShearEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam())
        return;
    core::TimeLine& line = currline();
    core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Shear, 0);
    const int frame = getFrame();
    core::ChannelKey* key = track ? track->keyAt(frame) : nullptr;
    if (!key)
        return;
    cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update shear key"));
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Shear, frame, 0)
    );
    macro.grabListener(notifier);
    mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
}
void KeyAccessor::assignDepthEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam())
        return;
    core::TimeLine& line = currline();
    core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Depth, 0);
    const int frame = getFrame();
    core::ChannelKey* key = track ? track->keyAt(frame) : nullptr;
    if (!key)
        return;
    cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update depth key"));
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Depth, frame, 0)
    );
    macro.grabListener(notifier);
    mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
}
void KeyAccessor::assignOpacityEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam())
        return;
    core::TimeLine& line = currline();
    core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Opacity, 0);
    const int frame = getFrame();
    core::ChannelKey* key = track ? track->keyAt(frame) : nullptr;
    if (!key)
        return;
    cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update opacity key"));
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    notifier->event().pushTarget(
        *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Opacity, frame, 0)
    );
    macro.grabListener(notifier);
    mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
}
void KeyAccessor::assignHSVEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam())
        return;
    core::TimeLine& line = currline();
    const int frame = getFrame();
    cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update HSV key"));
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    macro.grabListener(notifier);
    for (int c = 0; c < 3; ++c) {
        core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_HSV, c);
        core::ChannelKey* key = track ? track->keyAt(frame) : nullptr;
        if (!key)
            continue;
        mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
        notifier->event().pushTarget(
            *mTarget, core::TimeKeyPos(line, core::TimeKeyType_HSV, frame, c)
        );
    }
}
void KeyAccessor::assignBlurEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam())
        return;
    core::TimeLine& line = currline();
    const int frame = getFrame();
    cmnd::ScopedMacro macro(mProject->commandStack(), QStringLiteral("Update blur key"));
    auto* notifier = new ctrl::TimeLineUtil::Notifier(*mProject);
    notifier->event().setType(core::TimeLineEvent::Type_ChangeKeyValue);
    macro.grabListener(notifier);
    for (int c = 0; c < 3; ++c) {
        core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Blur, c);
        core::ChannelKey* key = track ? track->keyAt(frame) : nullptr;
        if (!key)
            continue;
        mProject->commandStack().push(new cmnd::Assign<util::Easing::Param>(&key->easing(), aNext));
        notifier->event().pushTarget(
            *mTarget, core::TimeKeyPos(line, core::TimeKeyType_Blur, frame, c)
        );
    }
}
void KeyAccessor::assignPoseEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam()) return;
    ctrl::TimeLineUtil::assignPoseKeyEasing(*mProject, *mTarget, getFrame(), aNext);
}
void KeyAccessor::assignFFDEasing(util::Easing::Param aNext) {
    if (!isValid() || !aNext.isValidParam()) return;
    ctrl::TimeLineUtil::assignFFDKeyEasing(*mProject, *mTarget, getFrame(), aNext);
}

// ---- value writers -------------------------------------------------------------
void KeyAccessor::assignMoveSpline(int aNext) {
    if (!isValid())
        return;
    applyState(
        {{ctrl::prop::StateFieldId::MoveSmooth,
          aNext == core::MoveKey::SplineType_CatmullRom ? 1.0 : 0.0}},
        QStringLiteral("Update move spline")
    );
}
void KeyAccessor::assignMovePosition(const QVector2D& aNewPos, int aComponent) {
    if (!isValid())
        return;
    core::TimeLine& line = currline();
    QVector<int> comps;
    QVector<double> vals;
    if (aComponent < 0) {
        comps = {0, 1};
        vals = {aNewPos.x(), aNewPos.y()};
    } else {
        const int comp = aComponent == 0 ? 0 : 1;
        const bool whole = !line.hasSplitChannelKeys(core::TimeKeyType_Move)
            || line.frameEditIsLinked(core::TimeKeyType_Move, getFrame());
        comps = whole ? QVector<int>{0, 1} : QVector<int>{comp};
        vals = whole ? QVector<double>{aNewPos.x(), aNewPos.y()}
                     : QVector<double>{comp == 0 ? aNewPos.x() : aNewPos.y()};
    }
    commitOrApplyChannel(core::TimeKeyType_Move, comps, vals, QStringLiteral("Update position"));
}
void KeyAccessor::assignMoveCentroid(const QVector2D& aNewCentroid, int aComponent) {
    if (!isValid())
        return;
    core::TimeLine& line = currline();
    QVector<int> comps;
    QVector<double> vals;
    if (aComponent < 0) {
        comps = {2, 3};
        vals = {aNewCentroid.x(), aNewCentroid.y()};
    } else {
        const int comp = aComponent == 2 ? 2 : 3;
        const bool whole = !line.hasSplitChannelKeys(core::TimeKeyType_Move)
            || line.frameEditIsLinked(core::TimeKeyType_Move, getFrame());
        comps = whole ? QVector<int>{2, 3} : QVector<int>{comp};
        vals = whole ? QVector<double>{aNewCentroid.x(), aNewCentroid.y()}
                     : QVector<double>{comp == 2 ? aNewCentroid.x() : aNewCentroid.y()};
    }
    commitOrApplyChannel(core::TimeKeyType_Move, comps, vals, QStringLiteral("Update centroid"));
}
void KeyAccessor::assignRotateAngle(float aAngle) {
    if (!isValid()) return;
    commitOrApplyChannel(
        core::TimeKeyType_Rotate, {0}, {double(aAngle)}, QStringLiteral("Update rotation")
    );
}
void KeyAccessor::assignScaleRate(const QVector2D& aNewScale, int aComponent) {
    if (!isValid()) return;
    core::TimeLine& line = currline();
    QVector<int> comps;
    QVector<double> vals;
    if (aComponent < 0) {
        comps = {0, 1};
        vals = {aNewScale.x(), aNewScale.y()};
    } else {
        const int comp = aComponent == 0 ? 0 : 1;
        const bool whole = !line.hasSplitChannelKeys(core::TimeKeyType_Scale)
            || line.frameEditIsLinked(core::TimeKeyType_Scale, getFrame());
        comps = whole ? QVector<int>{0, 1} : QVector<int>{comp};
        vals = whole ? QVector<double>{aNewScale.x(), aNewScale.y()}
                     : QVector<double>{comp == 0 ? aNewScale.x() : aNewScale.y()};
    }
    commitOrApplyChannel(core::TimeKeyType_Scale, comps, vals, QStringLiteral("Update scale"));
}
void KeyAccessor::assignShear(float aShear) {
    if (!isValid()) return;
    commitOrApplyChannel(
        core::TimeKeyType_Shear, {0}, {double(aShear)}, QStringLiteral("Update shear")
    );
}
void KeyAccessor::assignDepthPosition(float aNext) {
    if (!isValid()) return;
    commitOrApplyChannel(
        core::TimeKeyType_Depth, {0}, {double(aNext)}, QStringLiteral("Update depth")
    );
}
void KeyAccessor::assignOpacity(float aOpacity) {
    if (!isValid()) return;
    commitOrApplyChannel(
        core::TimeKeyType_Opacity, {0}, {double(aOpacity)}, QStringLiteral("Update opacity")
    );
}
void KeyAccessor::assignHSV(int aValue, QString aType) {
    if (!isValid()) return;
    if (aType == QLatin1String("abs")) {
        applyState(
            {{ctrl::prop::StateFieldId::HsvAbsolute, aValue != 0 ? 1.0 : 0.0}},
            QStringLiteral("Update HSV mode")
        );
        return;
    }
    const int comp = aType == QLatin1String("hue") ? 0
        : aType == QLatin1String("sat") ? 1
        : aType == QLatin1String("val") ? 2 : -1;
    if (comp < 0)
        return;
    commitOrApplyChannel(
        core::TimeKeyType_HSV, {comp}, {double(aValue)}, QStringLiteral("Update HSV")
    );
}
void KeyAccessor::assignBlur(float aAmount) {
    if (!isValid()) return;
    commitOrApplyChannel(
        core::TimeKeyType_Blur, {0, 1, 2}, {double(aAmount), double(aAmount), 0.0},
        QStringLiteral("Update blur")
    );
}
core::BlurKey::Data KeyAccessor::blurData() const {
    if (!isValid()) return core::BlurKey::Data();
    return ctrl::prop::readBlurData(*mTarget->timeLine(), mProject->currentTimeInfo());
}
void KeyAccessor::assignBlurEllipse(float aBlurX, float aBlurY, float aAngleDeg, int aComponent) {
    if (!isValid()) return;
    core::TimeLine& line = currline();
    const double values[3] = {aBlurX, aBlurY, aAngleDeg};
    QVector<int> comps;
    QVector<double> vals;
    if (aComponent < 0) {
        comps = {0, 1, 2};
        vals = {values[0], values[1], values[2]};
    } else {
        const int comp = qBound(0, aComponent, 2);
        const bool whole = !line.hasSplitChannelKeys(core::TimeKeyType_Blur)
            || line.frameEditIsLinked(core::TimeKeyType_Blur, getFrame());
        comps = whole ? QVector<int>{0, 1, 2} : QVector<int>{comp};
        vals = whole ? QVector<double>{values[0], values[1], values[2]}
                     : QVector<double>{values[comp]};
    }
    commitOrApplyChannel(core::TimeKeyType_Blur, comps, vals, QStringLiteral("Update blur"));
}
void KeyAccessor::assignBlurDirectional(bool aIsDirectional) {
    if (!isValid()) return;
    applyState(
        {{ctrl::prop::StateFieldId::BlurDirectional, aIsDirectional ? 1.0 : 0.0}},
        QStringLiteral("Update blur mode")
    );
}
void KeyAccessor::assignWave(const core::WaveKey::Data& aData, int aComponent) {
    if (!isValid()) return;
    core::TimeLine& line = currline();
    const double values[5] = {
        aData.strength(), aData.wavelength(), aData.angleDeg(), aData.phase(), aData.mix()
    };
    QVector<int> comps;
    QVector<double> vals;
    if (aComponent < 0) {
        comps = {0, 1, 2, 3, 4};
        vals = {values[0], values[1], values[2], values[3], values[4]};
    } else {
        const int comp = qBound(0, aComponent, 4);
        const bool whole = !line.hasSplitChannelKeys(core::TimeKeyType_Wave)
            || line.frameEditIsLinked(core::TimeKeyType_Wave, getFrame());
        comps = whole ? QVector<int>{0, 1, 2, 3, 4} : QVector<int>{comp};
        vals.clear();
        if (whole) {
            for (double v : values)
                vals.append(v);
        } else {
            vals.append(values[comp]);
        }
    }
    commitOrApplyChannel(core::TimeKeyType_Wave, comps, vals, QStringLiteral("Update wave"));
}
void KeyAccessor::assignWaveShape(const core::WaveKey::Data& aData) {
    if (!isValid()) return;
    if (mLive.isActive() && mLive.isState() && mLive.targets() == targets()) {
        const QVector<ctrl::prop::StateFieldUpdate> updates = {
            {ctrl::prop::StateFieldId::WaveSpeed, aData.speed()},
            {ctrl::prop::StateFieldId::WaveCrest, aData.crest()},
            {ctrl::prop::StateFieldId::WaveDualAngle, aData.dualAngleDeg()},
            {ctrl::prop::StateFieldId::WaveDualScale, aData.dualScale()},
            {ctrl::prop::StateFieldId::WaveRipple, aData.deform() == core::WaveKey::Deform_Ripple ? 1.0 : 0.0},
            {ctrl::prop::StateFieldId::WaveTimeOffset, aData.timeOffset()},
        };
        mLive.commitStateFields(updates);
        return;
    }
    applyState(
        {
            {ctrl::prop::StateFieldId::WaveSpeed, aData.speed()},
            {ctrl::prop::StateFieldId::WaveCrest, aData.crest()},
            {ctrl::prop::StateFieldId::WaveDualAngle, aData.dualAngleDeg()},
            {ctrl::prop::StateFieldId::WaveDualScale, aData.dualScale()},
            {ctrl::prop::StateFieldId::WaveRipple, aData.deform() == core::WaveKey::Deform_Ripple ? 1.0 : 0.0},
            {ctrl::prop::StateFieldId::WaveTimeOffset, aData.timeOffset()},
        },
        QStringLiteral("Update wave shape")
    );
}
core::WaveKey::Data KeyAccessor::waveData() const {
    if (!isValid()) return core::WaveKey::Data();
    return ctrl::prop::readWaveData(*mTarget->timeLine(), mProject->currentTimeInfo());
}
void KeyAccessor::assignOutlineWidth(float aNext) {
    if (!isValid()) return;
    commitOrApplyChannel(
        core::TimeKeyType_Outline, {0}, {double(aNext)}, QStringLiteral("Update outline")
    );
}
void KeyAccessor::assignOutlineOpacity(float aNext) {
    if (!isValid()) return;
    commitOrApplyChannel(
        core::TimeKeyType_Outline, {1}, {double(aNext)}, QStringLiteral("Update outline")
    );
}
void KeyAccessor::assignOutlineColor(float aRed, float aGreen, float aBlue) {
    if (!isValid()) return;
    commitOrApplyChannel(
        core::TimeKeyType_Outline, {2, 3, 4},
        {double(aRed), double(aGreen), double(aBlue)},
        QStringLiteral("Update outline")
    );
}
void KeyAccessor::assignOutlineValues(
    const QVector<int>& aComponents, const QVector<float>& aValues
) {
    if (!isValid() || aComponents.isEmpty() || aComponents.size() != aValues.size()) return;
    QVector<double> values;
    values.reserve(aValues.size());
    for (float value : aValues)
        values.append(double(value));
    commitOrApplyChannel(
        core::TimeKeyType_Outline, aComponents, values, QStringLiteral("Update outline")
    );
}
core::OutlineKey::Data KeyAccessor::outlineData() const {
    if (!isValid()) return core::OutlineKey::Data();
    return ctrl::prop::readOutlineData(*mTarget->timeLine(), mProject->currentTimeInfo());
}
void KeyAccessor::assignImageResource(img::ResourceNode& aNext) {
    if (!isValid()) return;
    core::TimeLine& line = currline();
    const int frame = line.map(core::TimeKeyType_Image).isEmpty()
        ? core::TimeLine::kBaseValueIndex : getFrame();
    ctrl::prop::assignImageResources(*mProject, targets(), frame, aNext);
}
void KeyAccessor::assignImageOffset(const QVector2D& aNext, int aComponent) {
    if (!isValid()) return;
    const QVector<int> comps = aComponent < 0 ? QVector<int>{0, 1}
                                             : QVector<int>{aComponent == 0 ? 0 : 1};
    const QVector<double> vals = aComponent < 0
        ? QVector<double>{aNext.x(), aNext.y()}
        : QVector<double>{aComponent == 0 ? aNext.x() : aNext.y()};
    commitOrApplyChannel(core::TimeKeyType_Image, comps, vals, QStringLiteral("Update image offset"));
}
void KeyAccessor::assignImageCellSize(int aNext) {
    if (!isValid()) return;
    core::TimeLine& line = currline();
    const int frame = line.map(core::TimeKeyType_Image).isEmpty()
        ? core::TimeLine::kBaseValueIndex : getFrame();
    ctrl::prop::assignImageCellSizes(*mProject, targets(), frame, aNext);
}

// ---- previews -----------------------------------------------------------------
bool KeyAccessor::previewChannelValue(core::TimeKeyType aType, int aComponent, float aValue) {
    if (!isValid() || !core::TimeLine::usesChannelTracks(aType) || aComponent < 0
        || core::propertyChannelCount(aType) <= aComponent) {
        return false;
    }
    return previewChannelValues(aType, {aComponent}, {double(aValue)});
}
bool KeyAccessor::previewBlurAmount(float aAmount) {
    if (!isValid()) return false;
    return previewChannelValues(
        core::TimeKeyType_Blur, {0, 1, 2}, {double(aAmount), double(aAmount), 0.0}
    );
}
bool KeyAccessor::previewImageOffset(int aComponent, float aValue) {
    if (!isValid() || aComponent < 0 || 2 <= aComponent)
        return false;
    QVector<int> comps{aComponent};
    QVector<double> vals{double(aValue)};
    if (mLive.isActive() && mLive.isChannel() && mLive.channelType() == core::TimeKeyType_Image
        && mLive.components() == comps && mLive.targets() == targets()) {
        mLive.previewChannelValues(vals);
        return !mLive.isRejected();
    }
    if (mLive.isActive())
        mLive.end();
    mLive.beginChannel(
        *mProject, targets(), getFrame(), mAutoKey, core::TimeKeyType_Image, comps, vals,
        QStringLiteral("Update image offset")
    );
    mLive.previewChannelValues(vals);
    return !mLive.isRejected();
}
bool KeyAccessor::previewWaveShape(const core::WaveKey::Data& aData) {
    if (!isValid()) return false;
    const QVector<ctrl::prop::StateFieldUpdate> updates = {
        {ctrl::prop::StateFieldId::WaveSpeed, aData.speed()},
        {ctrl::prop::StateFieldId::WaveCrest, aData.crest()},
        {ctrl::prop::StateFieldId::WaveDualAngle, aData.dualAngleDeg()},
        {ctrl::prop::StateFieldId::WaveDualScale, aData.dualScale()},
        {ctrl::prop::StateFieldId::WaveRipple, aData.deform() == core::WaveKey::Deform_Ripple ? 1.0 : 0.0},
        {ctrl::prop::StateFieldId::WaveTimeOffset, aData.timeOffset()},
    };
    if (mLive.isActive() && mLive.isState() && mLive.targets() == targets()) {
        mLive.previewStateFields(updates);
        return !mLive.isRejected();
    }
    if (mLive.isActive())
        mLive.end();
    mLive.beginState(
        *mProject, targets(), getFrame(), updates, QStringLiteral("Update wave shape")
    );
    mLive.previewStateFields(updates);
    return !mLive.isRejected();
}

// ---- new keys / removal --------------------------------------------------------
void KeyAccessor::knockNewMove() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Move);
}
void KeyAccessor::knockNewRotate() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Rotate);
}
void KeyAccessor::knockNewScale() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Scale);
}
void KeyAccessor::knockNewShear() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Shear);
}
void KeyAccessor::knockNewDepth() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Depth);
}
void KeyAccessor::knockNewOpacity() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Opacity);
}
void KeyAccessor::knockNewHSV() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_HSV);
}
void KeyAccessor::knockNewBlur() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Blur);
}
void KeyAccessor::knockNewWave() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Wave);
}
void KeyAccessor::knockNewOutline() {
    if (!isValid()) return;
    ctrl::prop::addPropertyValueKeys(*mProject, targets(), getFrame(), core::TimeKeyType_Outline);
}
void KeyAccessor::knockNewPose() {
    if (!isValid()) return;
    ctrl::prop::addStructuralKey(*mProject, targets(), getFrame(), core::TimeKeyType_Pose);
}
void KeyAccessor::knockNewFFD() {
    if (!isValid()) return;
    ctrl::prop::addStructuralKey(*mProject, targets(), getFrame(), core::TimeKeyType_FFD);
}
void KeyAccessor::knockNewImage(const img::ResourceHandle& aHandle) {
    if (!isValid()) return;
    ctrl::prop::addImageStructuralKeys(*mProject, targets(), getFrame(), aHandle);
}
void KeyAccessor::removeKey(core::TimeKeyType aType) {
    if (!isValid()) return;
    ctrl::prop::removePropertyValueKeys(*mProject, targets(), getFrame(), aType);
}

util::Easing::AutoContext autoContextOf(
    const core::TimeLineEvent::Target& aTarget, const core::TimeKey& aKey, int aComponent) {
    const core::TimeLine* line = aTarget.pos.line();
    if (!line)
        return util::Easing::AutoContext();
    if (core::TimeLine::usesChannelTracks(aTarget.pos.type())) {
        const core::ChannelTrack* track =
            line->channelTrack(aTarget.pos.type(), aComponent);
        if (!track)
            return util::Easing::AutoContext();
        const core::ChannelKey* from = track->keyAt(aKey.frame());
        if (!from)
            return util::Easing::AutoContext();
        const core::ChannelKey* to = track->keyAfter(aKey.frame());
        if (!to)
            return util::Easing::AutoContext();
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
        return util::Easing::AutoContext();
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

} // namespace prop
} // namespace gui
