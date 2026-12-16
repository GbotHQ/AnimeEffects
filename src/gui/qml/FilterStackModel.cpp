#include "gui/qml/FilterStackModel.h"

#include "gui/qml/FilterNames.h"
#include "gui/qml/FuzzyMatch.h"
#include "gui/qml/InspectorViewModel.h"
#include "gui/theme/Colors.h"

#include <QApplication>
#include <QColor>
#include <QColorDialog>
#include <QCoreApplication>
#include <QSet>
#include <QVariant>
#include <algorithm>

#include "core/BlurKey.h"
#include "core/BlurStateKey.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/Constant.h"
#include "core/FilterFrame.h"
#include "core/HsvKey.h"
#include "core/HSVStateKey.h"
#include "core/ObjectNode.h"
#include "core/OutlineKey.h"
#include "core/Project.h"
#include "core/PropertyTrack.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyPos.h"
#include "core/WaveKey.h"
#include "core/WaveStateKey.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/prop/PropertyBatch.h"
#include "ctrl/prop/PropertyDefinition.h"
#include "ctrl/prop/PropertyRead.h"
#include "ctrl/prop/StructuralActions.h"

namespace gui {

namespace {
QString trFilter(const char* aText) {
    return QCoreApplication::translate("gui::prop::FilterStackPanel", aText);
}

bool isStackFilter(core::TimeKeyType aType) { return core::isFilterType(aType); }

QString summaryNumber(double aValue, int aDecimals) {
    QString text = QString::number(aValue, 'f', aDecimals);
    if (text.contains(QLatin1Char('.'))) {
        while (text.endsWith(QLatin1Char('0')))
            text.chop(1);
        if (text.endsWith(QLatin1Char('.')))
            text.chop(1);
    }
    return text == QStringLiteral("-0") ? QStringLiteral("0") : text;
}

QString mixedValue(const QVariantMap& aMixed, const QString& aKey, const QString& aValue) {
    return aMixed.value(aKey).toBool() ? trFilter("Mixed") : aValue;
}
} // namespace

FilterRowModel::FilterRowModel(core::TimeKeyType aType, InspectorViewModel& aOwner, bool aExpanded, QObject* aParent):
    QObject(aParent), mOwner(aOwner), mType(aType), mExpanded(aExpanded) {}

QString FilterRowModel::kind() const {
    if (isHSV()) return QStringLiteral("hsv");
    if (isBlur()) return QStringLiteral("blur");
    if (isWave()) return QStringLiteral("wave");
    if (isOutline()) return QStringLiteral("outline");
    return QString();
}

QString FilterRowModel::name() const { return filterDisplayName(mType); }

QVector<core::ObjectNode*> FilterRowModel::supportingTargets() const {
    QVector<core::ObjectNode*> out;
    for (core::ObjectNode* node : mOwner.targets()) {
        if (node && node->timeLine() && node->timeLine()->hasFilter(mType))
            out.append(node);
    }
    return out;
}

void FilterRowModel::refresh() {
    if (!mOwner.project())
        return;
    const int frame = mOwner.frame();
    core::TimeInfo time = mOwner.project()->currentTimeInfo();
    time.frame = core::Frame(frame);
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;

    // Enabled aggregate: all on -> true, all off -> false, mixed -> flag.
    bool allEnabled = true;
    bool allDisabled = true;
    QVector<const core::TimeLine*> lines;
    for (core::ObjectNode* node : support) {
        const bool on = node->timeLine()->filterEnabled(mType);
        allEnabled = allEnabled && on;
        allDisabled = allDisabled && !on;
        lines.append(node->timeLine());
    }
    const bool enabled = allEnabled;
    const bool enabledMixed = !allEnabled && !allDisabled;

    const QString scopeNote = support.size() < mOwner.targets().size()
        ? (support.size() == 1
            ? trFilter("%1 of %2 selected layers has this filter")
                  .arg(support.size()).arg(mOwner.targets().size())
            : trFilter("%1 of %2 selected layers have this filter")
                  .arg(support.size()).arg(mOwner.targets().size()))
        : QString();

    const ctrl::prop::KeyStateCounts counts = ctrl::prop::aggregateKeyState(lines, mType, frame);
    const QString keyState = ctrl::prop::keyStateString(counts);
    const QColor keyColor = theme::keyTypeColor(theme::Colors::current(), mType);
    QVariantMap keyCounts;
    keyCounts.insert(QStringLiteral("static"), counts.staticCount);
    keyCounts.insert(QStringLiteral("animated"), counts.animatedCount);
    keyCounts.insert(QStringLiteral("keyed"), counts.keyedCount);
    keyCounts.insert(QStringLiteral("supported"), counts.supported);
    const QString keyCountsText = ctrl::prop::keyStateCountsText(counts);

    QVariantMap mixed;
    const auto aggregateFloat = [&](core::TimeKeyType aType, int aComp, double aDefault,
                                    const QString& aKey) -> double {
        QVector<float> values;
        for (core::ObjectNode* node : support) {
            values.append(ctrl::prop::readChannelValue(
                *node->timeLine(), time, aType, aComp
            ));
        }
        float first = 0.0f;
        const bool uniform = ctrl::prop::allEqual(values, &first);
        mixed.insert(aKey, !uniform);
        return uniform ? double(first) : aDefault;
    };
    const auto aggregateStateNumber = [&](ctrl::prop::StateFieldId aField, double aDefault,
                                          const QString& aKey) -> double {
        QVector<double> values;
        for (core::ObjectNode* node : support) {
            values.append(ctrl::prop::readStateField(*node->timeLine(), time, aField));
        }
        bool uniform = !values.isEmpty();
        for (int i = 1; i < values.size(); ++i) {
            if (float(values.at(i)) != float(values.first()))
                uniform = false;
        }
        mixed.insert(aKey, !uniform);
        return uniform ? values.first() : aDefault;
    };
    const auto aggregateStateBool = [&](ctrl::prop::StateFieldId aField, bool aDefault,
                                        const QString& aKey) -> bool {
        QVector<bool> values;
        for (core::ObjectNode* node : support) {
            values.append(ctrl::prop::readStateFieldBool(*node->timeLine(), time, aField));
        }
        bool uniform = !values.isEmpty();
        for (int i = 1; i < values.size(); ++i)
            uniform = uniform && values.at(i) == values.first();
        mixed.insert(aKey, !uniform);
        return uniform ? values.first() : aDefault;
    };

    QVariantList summarySegments;
    const auto addSummary = [&summarySegments](const QString& aLabel, const QString& aValue) {
        QVariantMap segment;
        segment.insert(QStringLiteral("label"), aLabel);
        segment.insert(QStringLiteral("value"), aValue);
        summarySegments.append(segment);
    };

    QString summary;
    if (isHSV()) {
        mHue = qRound(aggregateFloat(core::TimeKeyType_HSV, 0, 0.0, QStringLiteral("hue")));
        mSaturation = qRound(aggregateFloat(core::TimeKeyType_HSV, 1, 100.0, QStringLiteral("saturation")));
        mValue = qRound(aggregateFloat(core::TimeKeyType_HSV, 2, 100.0, QStringLiteral("value")));
        mAbsolute = aggregateStateBool(
            ctrl::prop::StateFieldId::HsvAbsolute, false, QStringLiteral("absolute")
        );
        const QString hue = mixedValue(mixed, QStringLiteral("hue"), QString::number(mHue));
        const QString sat = mixedValue(mixed, QStringLiteral("saturation"), QString::number(mSaturation));
        const QString val = mixedValue(mixed, QStringLiteral("value"), QString::number(mValue));
        summary = trFilter("H %1  S %2  V %3").arg(hue, sat, val);
        addSummary(QStringLiteral("H"), hue);
        addSummary(QStringLiteral("S"), sat);
        addSummary(QStringLiteral("V"), val);
    } else if (isWave()) {
        const core::WaveKey::Data defaults;
        mWave.setStrength(float(aggregateFloat(
            core::TimeKeyType_Wave, 0, 0.0, QStringLiteral("waveStrength"))));
        mWave.setWavelength(float(aggregateFloat(
            core::TimeKeyType_Wave, 1, defaults.wavelength(), QStringLiteral("waveWavelength"))));
        mWave.setAngleDeg(float(aggregateFloat(
            core::TimeKeyType_Wave, 2, defaults.angleDeg(), QStringLiteral("waveDirection"))));
        mWave.setPhase(float(aggregateFloat(
            core::TimeKeyType_Wave, 3, defaults.phase(), QStringLiteral("wavePhase"))));
        mWave.setMix(float(aggregateFloat(
            core::TimeKeyType_Wave, 4, defaults.mix(), QStringLiteral("waveMix"))));
        mWave.setSpeed(float(aggregateStateNumber(
            ctrl::prop::StateFieldId::WaveSpeed, defaults.speed(), QStringLiteral("waveSpeed"))));
        mWave.setCrest(float(aggregateStateNumber(
            ctrl::prop::StateFieldId::WaveCrest, defaults.crest(), QStringLiteral("waveCrest"))));
        mWave.setDualAngleDeg(float(aggregateStateNumber(
            ctrl::prop::StateFieldId::WaveDualAngle, defaults.dualAngleDeg(),
            QStringLiteral("waveDualAngle"))));
        mWave.setDualScale(float(aggregateStateNumber(
            ctrl::prop::StateFieldId::WaveDualScale, defaults.dualScale(),
            QStringLiteral("waveDualScale"))));
        const bool ripple = aggregateStateBool(
            ctrl::prop::StateFieldId::WaveRipple, true, QStringLiteral("waveRipple"));
        mWave.setDeform(ripple ? core::WaveKey::Deform_Ripple : core::WaveKey::Deform_Sway);

        const QString strength = mixedValue(
            mixed, QStringLiteral("waveStrength"), summaryNumber(double(mWave.strength()), 1));
        const QString wavelength = mixedValue(
            mixed, QStringLiteral("waveWavelength"), summaryNumber(double(mWave.wavelength()), 0));
        const QString direction = mixedValue(
            mixed, QStringLiteral("waveDirection"), summaryNumber(double(mWave.angleDeg()), 0));
        summary = trFilter("Strength %1 px  Wavelength %2 px  Direction %3°")
                      .arg(strength, wavelength, direction);
        addSummary(trFilter("Strength"), strength + QStringLiteral(" px"));
        addSummary(trFilter("Wavelength"), wavelength + QStringLiteral(" px"));
        addSummary(trFilter("Direction"), direction + QStringLiteral("°"));
    } else if (isBlur()) {
        mBlurX = aggregateFloat(core::TimeKeyType_Blur, 0, 0.0, QStringLiteral("blurX"));
        mBlurY = aggregateFloat(core::TimeKeyType_Blur, 1, 0.0, QStringLiteral("blurY"));
        mBlurAngle = aggregateFloat(core::TimeKeyType_Blur, 2, 0.0, QStringLiteral("blurAngle"));
        mAmount = mBlurX;
        mixed.insert(QStringLiteral("amount"), mixed.value(QStringLiteral("blurX")));
        mDirectional = aggregateStateBool(
            ctrl::prop::StateFieldId::BlurDirectional, false, QStringLiteral("directional")
        );
        const QString blurX = mixedValue(mixed, QStringLiteral("blurX"), summaryNumber(mBlurX, 1));
        const QString blurY = mixedValue(mixed, QStringLiteral("blurY"), summaryNumber(mBlurY, 1));
        const QString blurAngle = mixedValue(
            mixed, QStringLiteral("blurAngle"), summaryNumber(mBlurAngle, 1));
        const QString amount = mixedValue(mixed, QStringLiteral("amount"), summaryNumber(mAmount, 1));
        if (mDirectional) {
            summary = trFilter("X %1 px  Y %2 px  Angle %3°").arg(blurX, blurY, blurAngle);
            addSummary(QStringLiteral("X"), blurX + QStringLiteral(" px"));
            addSummary(QStringLiteral("Y"), blurY + QStringLiteral(" px"));
            addSummary(trFilter("Angle"), blurAngle + QStringLiteral("°"));
        } else {
            summary = trFilter("Amount %1 px").arg(amount);
            addSummary(trFilter("Amount"), amount + QStringLiteral(" px"));
        }
    } else if (isOutline()) {
        mOutlineWidth = aggregateFloat(core::TimeKeyType_Outline, 0, 0.0, QStringLiteral("outlineWidth"));
        mOutlineOpacity = aggregateFloat(core::TimeKeyType_Outline, 1, 0.0, QStringLiteral("outlineOpacity"));
        QVector<float> reds;
        QVector<float> greens;
        QVector<float> blues;
        for (core::ObjectNode* node : support) {
            reds.append(ctrl::prop::readChannelValue(*node->timeLine(), time, core::TimeKeyType_Outline, 2));
            greens.append(ctrl::prop::readChannelValue(*node->timeLine(), time, core::TimeKeyType_Outline, 3));
            blues.append(ctrl::prop::readChannelValue(*node->timeLine(), time, core::TimeKeyType_Outline, 4));
        }
        float firstRed = 0.0f, firstGreen = 0.0f, firstBlue = 0.0f;
        const bool uniformRed = ctrl::prop::allEqual(reds, &firstRed);
        const bool uniformGreen = ctrl::prop::allEqual(greens, &firstGreen);
        const bool uniformBlue = ctrl::prop::allEqual(blues, &firstBlue);
        const bool uniformColor = uniformRed && uniformGreen && uniformBlue;
        mixed.insert(QStringLiteral("outlineColor"), !uniformColor);
        mOutlineColor = uniformColor
            ? QColor::fromRgbF(firstRed, firstGreen, firstBlue) : QColor(0, 0, 0);
        const QString width = mixedValue(
            mixed, QStringLiteral("outlineWidth"), summaryNumber(mOutlineWidth, 1));
        const QString opacity = mixedValue(
            mixed, QStringLiteral("outlineOpacity"), summaryNumber(mOutlineOpacity * 100.0, 0));
        const QString color = mixedValue(
            mixed, QStringLiteral("outlineColor"), mOutlineColor.name(QColor::HexRgb));
        summary = trFilter("Outer · %1 content px · %2%").arg(width, opacity);
        addSummary(trFilter("Width"), width + QStringLiteral(" content px"));
        addSummary(trFilter("Opacity"), opacity + QStringLiteral("%"));
        addSummary(trFilter("Color"), color);
    }

    // If a non-summary field is mixed, make the summary state it too.
    bool anyMixed = false;
    bool summaryMixed = false;
    for (auto it = mixed.constBegin(); it != mixed.constEnd(); ++it) {
        anyMixed = anyMixed || it.value().toBool();
    }
    for (const QVariant& seg : summarySegments)
        summaryMixed = summaryMixed || seg.toMap().value(QStringLiteral("value")).toString()
            == trFilter("Mixed");
    if (anyMixed && !summaryMixed) {
        addSummary(trFilter("Settings"), trFilter("Mixed"));
        summary = trFilter("Mixed");
    }

    int amtMaskCount = 0;
    int timeMaskCount = 0;
    for (core::ObjectNode* node : support) {
        if (ctrl::TimeLineUtil::hasFilterMask(
                *node, mType, core::FilterMaskChannel_Amount)) {
            ++amtMaskCount;
        }
        if (ctrl::TimeLineUtil::hasFilterMask(
                *node, mType, core::FilterMaskChannel_TimeOffset)) {
            ++timeMaskCount;
        }
    }
    const bool hasAmountMask = amtMaskCount > 0;
    const bool hasTimeMask = timeMaskCount > 0;
    const bool amountMaskMixed = amtMaskCount > 0 && amtMaskCount < support.size();
    const bool timeMaskMixed = timeMaskCount > 0 && timeMaskCount < support.size();
    const bool amountPaintActive = mOwner.maskPaintIsFilter()
        && mOwner.maskPaintLane() == int(mType)
        && mOwner.maskPaintChannel() == int(core::FilterMaskChannel_Amount);
    const bool timePaintActive = mOwner.maskPaintIsFilter()
        && mOwner.maskPaintLane() == int(mType)
        && mOwner.maskPaintChannel() == int(core::FilterMaskChannel_TimeOffset);
    const bool multi = mOwner.targetCount() > 1;
    const bool paintEnabled = !mOwner.playbackActive() && !multi && enabled
        && !amountPaintActive;
    QString paintTooltip;
    if (mOwner.playbackActive()) {
        paintTooltip = trFilter("Stop playback to paint");
    } else if (multi) {
        paintTooltip = trFilter("Painting masks is disabled for multiple selected layers. Select one layer.");
    } else if (!enabled) {
        paintTooltip = trFilter("Enable the filter to paint its mask");
    } else if (amountPaintActive) {
        paintTooltip = trFilter("The Mask tool is already painting this mask");
    } else {
        paintTooltip = trFilter("Paint this mask with the Mask tool");
    }

    const QVariantList before{
        mEnabled, mEnabledMixed, mScopeNote, mKeyState, mKeyColor, mKeyStateCounts,
        mKeyStateCountsText, mSummary, mSummarySegments, mMixedFields, mHasAmountMask,
        mHasTimeMask, mAmountMaskMixed, mTimeMaskMixed, mAmountPaintActive, mTimePaintActive,
        mPaintEnabled, mPaintTooltip, mHue, mSaturation, mValue, mAbsolute, mAmount,
        mDirectional, mBlurX, mBlurY, mBlurAngle,
        mWave.strength(), mWave.wavelength(), mWave.angleDeg(), mWave.phase(), mWave.mix(),
        mWave.speed(), mWave.crest(), mWave.dualAngleDeg(), mWave.dualScale(),
        int(mWave.deform()), mOutlineWidth, mOutlineOpacity, mOutlineColor
    };
    mEnabled = enabled;
    mEnabledMixed = enabledMixed;
    mScopeNote = scopeNote;
    mKeyState = keyState;
    mKeyColor = keyColor;
    mKeyStateCounts = keyCounts;
    mKeyStateCountsText = keyCountsText;
    mSummary = summary;
    mSummarySegments = summarySegments;
    mMixedFields = mixed;
    mHasAmountMask = hasAmountMask;
    mHasTimeMask = hasTimeMask;
    mAmountMaskMixed = amountMaskMixed;
    mTimeMaskMixed = timeMaskMixed;
    mAmountPaintActive = amountPaintActive;
    mTimePaintActive = timePaintActive;
    mPaintEnabled = paintEnabled;
    mPaintTooltip = paintTooltip;
    const QVariantList after{
        mEnabled, mEnabledMixed, mScopeNote, mKeyState, mKeyColor, mKeyStateCounts,
        mKeyStateCountsText, mSummary, mSummarySegments, mMixedFields, mHasAmountMask,
        mHasTimeMask, mAmountMaskMixed, mTimeMaskMixed, mAmountPaintActive, mTimePaintActive,
        mPaintEnabled, mPaintTooltip, mHue, mSaturation, mValue, mAbsolute, mAmount,
        mDirectional, mBlurX, mBlurY, mBlurAngle,
        mWave.strength(), mWave.wavelength(), mWave.angleDeg(), mWave.phase(), mWave.mix(),
        mWave.speed(), mWave.crest(), mWave.dualAngleDeg(), mWave.dualScale(),
        int(mWave.deform()), mOutlineWidth, mOutlineOpacity, mOutlineColor
    };
    if (before != after)
        emit changed();
}

void FilterRowModel::refreshMaskPaintState() {
    const bool amount = mOwner.maskPaintIsFilter() && mOwner.maskPaintLane() == int(mType)
        && mOwner.maskPaintChannel() == int(core::FilterMaskChannel_Amount);
    const bool time = mOwner.maskPaintIsFilter() && mOwner.maskPaintLane() == int(mType)
        && mOwner.maskPaintChannel() == int(core::FilterMaskChannel_TimeOffset);
    if (amount == mAmountPaintActive && time == mTimePaintActive)
        return;
    mAmountPaintActive = amount;
    mTimePaintActive = time;
    emit changed();
}

void FilterRowModel::refreshTheme() {
    const QColor color = theme::keyTypeColor(theme::Colors::current(), mType);
    if (color != mKeyColor) {
        mKeyColor = color;
        emit changed();
    }
}

void FilterRowModel::setExpanded(bool aExpanded) {
    if (mExpanded == aExpanded)
        return;
    mExpanded = aExpanded;
    emit changed();
}

void FilterRowModel::toggleExpanded() { mOwner.filters()->toggleExpanded(int(mType)); }

void FilterRowModel::toggleKey() {
    if (!mOwner.project())
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    ctrl::prop::togglePropertyValueKey(
        *mOwner.project(), support, mOwner.frame(), mType
    );
    mOwner.refreshKeys();
}

void FilterRowModel::toggleEnabled() {
    if (!mOwner.project())
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    // If everything is enabled, disable all; otherwise enable all (a mixed eye
    // resolves to on, matching the "apply to every supporting target" rule).
    const bool target = !(mEnabled && !mEnabledMixed);
    mOwner.filters()->setFilterEnabled(int(mType), target);
}

void FilterRowModel::remove() { mOwner.filters()->removeFilter(int(mType)); }

bool FilterRowModel::channelKeyExists(int aComponent) const {
    if (!core::TimeLine::usesChannelTracks(mType) || !mOwner.project())
        return false;
    if (aComponent < 0 || core::propertyChannelCount(mType) <= aComponent)
        return false;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return false;
    const int frame = mOwner.frame();
    for (core::ObjectNode* node : support) {
        if (!node->timeLine() || !node->timeLine()->hasChannelKey(mType, aComponent, frame))
            return false;
    }
    return true;
}

QString FilterRowModel::channelName(int aComponent) const {
    switch (mType) {
    case core::TimeKeyType_HSV:
        return aComponent == 0 ? QStringLiteral("Hue")
            : aComponent == 1 ? QStringLiteral("Saturation")
                              : QStringLiteral("Value");
    case core::TimeKeyType_Blur:
        return aComponent == 0 ? QStringLiteral("Radius X")
            : aComponent == 1 ? QStringLiteral("Radius Y")
                              : QStringLiteral("Angle");
    case core::TimeKeyType_Wave:
        switch (aComponent) {
        case 0: return QStringLiteral("Strength");
        case 1: return QStringLiteral("Wavelength");
        case 2: return QStringLiteral("Direction");
        case 3: return QStringLiteral("Phase");
        default: return QStringLiteral("Mix");
        }
    case core::TimeKeyType_Outline:
        switch (aComponent) {
        case 0: return QStringLiteral("Width");
        case 1: return QStringLiteral("Opacity");
        case 2: return QStringLiteral("Red");
        case 3: return QStringLiteral("Green");
        default: return QStringLiteral("Blue");
        }
    default:
        return QString();
    }
}

QString FilterRowModel::channelKeyAction(int aComponent) const {
    if (!core::TimeLine::usesChannelTracks(mType) || !mOwner.project())
        return QString();
    if (aComponent < 0 || core::propertyChannelCount(mType) <= aComponent)
        return QString();
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return QString();
    for (core::ObjectNode* node : support) {
        if (!node->timeLine() || !node->timeLine()->channelTrack(mType, aComponent))
            return QString();
    }
    return channelKeyExists(aComponent)
        ? QStringLiteral("Remove %1 Key").arg(channelName(aComponent))
        : QStringLiteral("Add %1 Key").arg(channelName(aComponent));
}

void FilterRowModel::toggleChannelKey(int aComponent) {
    if (!mOwner.project() || !core::TimeLine::usesChannelTracks(mType))
        return;
    if (aComponent < 0 || core::propertyChannelCount(mType) <= aComponent)
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    ctrl::prop::toggleChannelKey(
        *mOwner.project(), support, mOwner.frame(), mType, aComponent
    );
    mOwner.refreshKeys();
}

bool FilterRowModel::fieldRequest(int aComponent, const QVector<core::ObjectNode*>& aTargets,
                                  QVector<int>* aComponents, QVector<double>* aValues,
                                  bool* aState, int* aStateField, double* aStateValue) const {
    Q_UNUSED(aTargets);
    *aComponents = {};
    *aValues = {};
    *aState = false;
    if (isHSV()) {
        if (aComponent < 0 || 3 <= aComponent)
            return false;
        aComponents->append(aComponent);
        aValues->append(0.0);
        return true;
    }
    if (isBlur()) {
        if (aComponent == kAmountChannel) {
            *aComponents = {0, 1, 2};
            *aValues = {0.0, 0.0, 0.0};
            return true;
        }
        if (aComponent < 0 || 3 <= aComponent)
            return false;
        aComponents->append(aComponent);
        aValues->append(0.0);
        return true;
    }
    if (isWave()) {
        if (0 <= aComponent && aComponent < 5) {
            aComponents->append(aComponent);
            aValues->append(0.0);
            return true;
        }
        *aState = true;
        switch (aComponent) {
        case kWaveSpeedField: *aStateField = int(ctrl::prop::StateFieldId::WaveSpeed); break;
        case kWaveCrestField: *aStateField = int(ctrl::prop::StateFieldId::WaveCrest); break;
        case kWaveDualAngleField: *aStateField = int(ctrl::prop::StateFieldId::WaveDualAngle); break;
        case kWaveDualScaleField: *aStateField = int(ctrl::prop::StateFieldId::WaveDualScale); break;
        default: *aState = false; return false;
        }
        *aStateValue = 0.0;
        return true;
    }
    if (isOutline()) {
        if (aComponent < 0 || 5 <= aComponent)
            return false;
        aComponents->append(aComponent);
        aValues->append(0.0);
        return true;
    }
    return false;
}

double FilterRowModel::currentComponentValue(int aComponent) const {
    if (isHSV()) {
        return aComponent == 0 ? mHue : aComponent == 1 ? mSaturation : mValue;
    }
    if (isBlur()) {
        if (aComponent == kAmountChannel) return mAmount;
        return aComponent == 0 ? mBlurX : aComponent == 1 ? mBlurY : mBlurAngle;
    }
    if (isWave()) {
        switch (aComponent) {
        case 0: return mWave.strength();
        case 1: return mWave.wavelength();
        case 2: return mWave.angleDeg();
        case 3: return mWave.phase();
        case 4: return mWave.mix();
        case kWaveSpeedField: return mWave.speed();
        case kWaveCrestField: return mWave.crest();
        case kWaveDualAngleField: return mWave.dualAngleDeg();
        case kWaveDualScaleField: return mWave.dualScale();
        default: return 0.0;
        }
    }
    if (isOutline()) {
        switch (aComponent) {
        case 0: return mOutlineWidth;
        case 1: return mOutlineOpacity;
        case 2: return double(mOutlineColor.redF());
        case 3: return double(mOutlineColor.greenF());
        case 4: return double(mOutlineColor.blueF());
        default: return 0.0;
        }
    }
    return 0.0;
}

void FilterRowModel::applyChannelField(int aComponent, double aValue, const QString& aName) {
    if (!mOwner.project())
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    QVector<int> comps;
    QVector<double> vals;
    bool state = false;
    int stateField = 0;
    double stateValue = 0.0;
    if (!fieldRequest(aComponent, support, &comps, &vals, &state, &stateField, &stateValue)
        || state) {
        return;
    }
    if (isBlur() && aComponent == kAmountChannel) {
        vals = {aValue, aValue, 0.0};
    } else {
        vals = {aValue};
    }
    applyChannelGroup(comps, vals, aName);
}

void FilterRowModel::applyChannelGroup(const QVector<int>& aComponents,
                                       const QVector<double>& aValues, const QString& aName) {
    if (!mOwner.project() || aComponents.isEmpty()) {
        return;
    }
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty()) {
        return;
    }
    const QVector<int> comps = aComponents;
    const QVector<double> vals = aValues;
    auto& session = mOwner.liveSession();
    if (session.isActive() && session.isChannel() && session.channelType() == mType
        && session.components() == comps && session.targets() == support) {
        session.commitChannelValues(vals);
        mGestureEpoch = -1;
        mOwner.refreshKeys();
        return;
    }
    if (session.isActive())
        session.end();
    ctrl::prop::applyChannelBatch(
        *mOwner.project(), support, mOwner.frame(), mOwner.autoKey(), mType, comps, vals, aName
    );
    mGestureEpoch = -1;
    mOwner.refreshKeys();
}

void FilterRowModel::applyStateField(int aStateField, double aValue, const QString& aName) {
    if (!mOwner.project())
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    const auto field = ctrl::prop::StateFieldId(aStateField);
    const QVector<ctrl::prop::StateFieldUpdate> updates{{field, aValue}};
    auto& session = mOwner.liveSession();
    if (session.isActive() && session.isState()
        && session.matchesState({field}, support)) {
        session.commitStateFields(updates);
        mGestureEpoch = -1;
        mOwner.refreshKeys();
        return;
    }
    if (session.isActive())
        session.end();
    ctrl::prop::applyStateBatch(
        *mOwner.project(), support, mOwner.frame(), updates, aName
    );
    mGestureEpoch = -1;
    mOwner.refreshKeys();
}

void FilterRowModel::previewChannelField(int aComponent, double aValue) {
    if (!mOwner.project() || mOwner.playbackActive())
        return;
    if (mGestureEpoch >= 0 && mGestureEpoch != mOwner.editEpoch())
        return;
    if (mOwner.liveSession().isRejected())
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    QVector<int> comps;
    QVector<double> vals;
    bool state = false;
    int stateField = 0;
    double stateValue = 0.0;
    if (!fieldRequest(aComponent, support, &comps, &vals, &state, &stateField, &stateValue)
        || state) {
        return;
    }
    if (isBlur() && aComponent == kAmountChannel) {
        vals = {aValue, aValue, 0.0};
    } else {
        vals = {aValue};
    }
    auto& session = mOwner.liveSession();
    if (!session.isActive() || !session.matchesChannel(mType, comps, support)) {
        if (session.isActive())
            session.end();
        session.beginChannel(
            *mOwner.project(), support, mOwner.frame(), mOwner.autoKey(), mType, comps, vals,
            QStringLiteral("Update filter value")
        );
        mGestureEpoch = mOwner.editEpoch();
    }
    if (session.previewChannelValues(vals)) {
        refresh();
        mOwner.notifyMaskState();
    }
}

void FilterRowModel::previewStateField(int aStateField, double aValue) {
    if (!mOwner.project() || mOwner.playbackActive())
        return;
    if (mGestureEpoch >= 0 && mGestureEpoch != mOwner.editEpoch())
        return;
    if (mOwner.liveSession().isRejected())
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    const auto field = ctrl::prop::StateFieldId(aStateField);
    const QVector<ctrl::prop::StateFieldUpdate> updates{{field, aValue}};
    auto& session = mOwner.liveSession();
    if (!session.isActive() || !session.matchesState({field}, support)) {
        if (session.isActive())
            session.end();
        session.beginState(
            *mOwner.project(), support, mOwner.frame(), updates,
            QStringLiteral("Update filter shape")
        );
        mGestureEpoch = mOwner.editEpoch();
    }
    if (session.previewStateFields(updates)) {
        refresh();
        mOwner.notifyMaskState();
    }
}

void FilterRowModel::beginFieldEdit(int aComponent) {
    if (!mOwner.project() || mOwner.playbackActive())
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    const double anchor = currentComponentValue(aComponent);
    QVector<int> comps;
    QVector<double> vals;
    bool state = false;
    int stateField = 0;
    double stateValue = 0.0;
    if (!fieldRequest(aComponent, support, &comps, &vals, &state, &stateField, &stateValue))
        return;
    auto& session = mOwner.liveSession();
    if (session.isActive())
        session.end();
    if (state) {
        session.beginState(
            *mOwner.project(), support, mOwner.frame(),
            {{{ctrl::prop::StateFieldId(stateField), anchor}}},
            QStringLiteral("Update filter shape")
        );
    } else {
        vals.fill(anchor);
        if (isBlur() && aComponent == kAmountChannel)
            vals = {anchor, anchor, 0.0};
        session.beginChannel(
            *mOwner.project(), support, mOwner.frame(), mOwner.autoKey(), mType, comps, vals,
            QStringLiteral("Update filter value")
        );
    }
    mGestureEpoch = mOwner.editEpoch();
}

void FilterRowModel::previewValue(int aComponent, double aValue) {
    if (!mOwner.project() || mOwner.playbackActive())
        return;
    if (mGestureEpoch >= 0 && mGestureEpoch != mOwner.editEpoch())
        return;
    if (isHSV()) {
        if (aComponent < 0 || 3 <= aComponent)
            return;
        previewChannelField(aComponent, double(qRound(aValue)));
        return;
    }
    if (isBlur()) {
        if (aComponent == kAmountChannel) {
            previewChannelField(kAmountChannel, aValue);
            return;
        }
        if (aComponent < 0 || 3 <= aComponent)
            return;
        previewChannelField(aComponent, aValue);
        return;
    }
    if (isWave()) {
        if (0 <= aComponent && aComponent < 5) {
            previewChannelField(aComponent, aValue);
            return;
        }
        switch (aComponent) {
        case kWaveSpeedField:
            previewStateField(int(ctrl::prop::StateFieldId::WaveSpeed), aValue);
            break;
        case kWaveCrestField:
            previewStateField(int(ctrl::prop::StateFieldId::WaveCrest), aValue);
            break;
        case kWaveDualAngleField:
            previewStateField(int(ctrl::prop::StateFieldId::WaveDualAngle), aValue);
            break;
        case kWaveDualScaleField:
            previewStateField(int(ctrl::prop::StateFieldId::WaveDualScale), aValue);
            break;
        default:
            break;
        }
        return;
    }
    if (isOutline()) {
        if (aComponent < 0 || 5 <= aComponent)
            return;
        previewChannelField(aComponent, aValue);
    }
}

void FilterRowModel::commitFieldEdit(int aComponent, double aValue) {
    if (mGestureEpoch >= 0 && mGestureEpoch != mOwner.editEpoch())
        return;
    if (!mOwner.project() || mOwner.playbackActive())
        return;
    if (isHSV()) {
        if (aComponent == 0) setHue(qRound(aValue));
        else if (aComponent == 1) setSaturation(qRound(aValue));
        else if (aComponent == 2) setValue(qRound(aValue));
        return;
    }
    if (isBlur()) {
        if (aComponent == kAmountChannel) setAmount(aValue);
        else if (aComponent == 0) setBlurX(aValue);
        else if (aComponent == 1) setBlurY(aValue);
        else if (aComponent == 2) setBlurAngle(aValue);
        return;
    }
    if (isWave()) {
        switch (aComponent) {
        case 0: setWaveStrength(aValue); break;
        case 1: setWaveWavelength(aValue); break;
        case 2: setWaveDirection(aValue); break;
        case 3: setWavePhase(aValue); break;
        case 4: setWaveMix(aValue); break;
        case kWaveSpeedField: setWaveSpeed(aValue); break;
        case kWaveCrestField: setWaveCrest(aValue); break;
        case kWaveDualAngleField: setWaveDualAngle(aValue); break;
        case kWaveDualScaleField: setWaveDualScale(aValue); break;
        default: break;
        }
        return;
    }
    if (isOutline()) {
        if (aComponent == 0) setOutlineWidth(aValue);
        else if (aComponent == 1) setOutlineOpacity(aValue);
        else if (2 <= aComponent && aComponent < 5)
            applyChannelField(aComponent, aValue, QStringLiteral("Update outline"));
    }
}

void FilterRowModel::cancelFieldEdit(int aComponent) {
    Q_UNUSED(aComponent);
    if (mGestureEpoch >= 0 && mGestureEpoch != mOwner.editEpoch())
        return;
    auto& session = mOwner.liveSession();
    if (session.isActive())
        session.cancel();
    mGestureEpoch = -1;
    mOwner.refresh();
}

void FilterRowModel::setHue(int aValue) {
    if (!isHSV()) return;
    applyChannelField(0, double(aValue), QStringLiteral("Update HSV"));
}
void FilterRowModel::setSaturation(int aValue) {
    if (!isHSV()) return;
    applyChannelField(1, double(aValue), QStringLiteral("Update HSV"));
}
void FilterRowModel::setValue(int aValue) {
    if (!isHSV()) return;
    applyChannelField(2, double(aValue), QStringLiteral("Update HSV"));
}
void FilterRowModel::setAbsolute(bool aValue) {
    if (!isHSV()) return;
    applyStateField(
        int(ctrl::prop::StateFieldId::HsvAbsolute), aValue ? 1.0 : 0.0,
        QStringLiteral("Update HSV mode")
    );
}
void FilterRowModel::setAmount(double aValue) {
    if (!isBlur()) return;
    applyChannelField(kAmountChannel, aValue, QStringLiteral("Update blur"));
}
void FilterRowModel::setDirectional(bool aValue) {
    if (!isBlur()) return;
    applyStateField(
        int(ctrl::prop::StateFieldId::BlurDirectional), aValue ? 1.0 : 0.0,
        QStringLiteral("Update blur mode")
    );
}
void FilterRowModel::setBlurX(double aValue) {
    if (!isBlur()) return;
    applyChannelField(0, aValue, QStringLiteral("Update blur"));
}
void FilterRowModel::setBlurY(double aValue) {
    if (!isBlur()) return;
    applyChannelField(1, aValue, QStringLiteral("Update blur"));
}
void FilterRowModel::setBlurAngle(double aValue) {
    if (!isBlur()) return;
    applyChannelField(2, aValue, QStringLiteral("Update blur"));
}
void FilterRowModel::setWaveStrength(double aValue) {
    if (!isWave()) return;
    applyChannelField(0, aValue, QStringLiteral("Update wave"));
}
void FilterRowModel::setWaveWavelength(double aValue) {
    if (!isWave()) return;
    applyChannelField(1, aValue, QStringLiteral("Update wave"));
}
void FilterRowModel::setWaveDirection(double aValue) {
    if (!isWave()) return;
    applyChannelField(2, aValue, QStringLiteral("Update wave"));
}
void FilterRowModel::setWavePhase(double aValue) {
    if (!isWave()) return;
    applyChannelField(3, aValue, QStringLiteral("Update wave"));
}
void FilterRowModel::setWaveMix(double aValue) {
    if (!isWave()) return;
    applyChannelField(4, aValue, QStringLiteral("Update wave"));
}
void FilterRowModel::setWaveSpeed(double aValue) {
    if (!isWave()) return;
    applyStateField(
        int(ctrl::prop::StateFieldId::WaveSpeed), aValue, QStringLiteral("Update wave shape")
    );
}
void FilterRowModel::setWaveCrest(double aValue) {
    if (!isWave()) return;
    applyStateField(
        int(ctrl::prop::StateFieldId::WaveCrest), aValue, QStringLiteral("Update wave shape")
    );
}
void FilterRowModel::setWaveDualAngle(double aValue) {
    if (!isWave()) return;
    applyStateField(
        int(ctrl::prop::StateFieldId::WaveDualAngle), aValue,
        QStringLiteral("Update wave shape")
    );
}
void FilterRowModel::setWaveDualScale(double aValue) {
    if (!isWave()) return;
    applyStateField(
        int(ctrl::prop::StateFieldId::WaveDualScale), aValue,
        QStringLiteral("Update wave shape")
    );
}
void FilterRowModel::setWaveRipple(bool aValue) {
    if (!isWave()) return;
    applyStateField(
        int(ctrl::prop::StateFieldId::WaveRipple), aValue ? 1.0 : 0.0,
        QStringLiteral("Update wave shape")
    );
}
void FilterRowModel::setOutlineWidth(double aValue) {
    if (!isOutline()) return;
    applyChannelField(
        0, std::clamp(aValue, 0.0, double(core::OutlineKey::kMaxWidth)),
        QStringLiteral("Update outline")
    );
}
void FilterRowModel::setOutlineOpacity(double aValue) {
    if (!isOutline()) return;
    applyChannelField(
        1, std::clamp(aValue, 0.0, 1.0), QStringLiteral("Update outline")
    );
}
void FilterRowModel::setOutlineColor(const QColor& aColor) {
    if (!isOutline() || !aColor.isValid()) return;
    float red = 0.0f, green = 0.0f, blue = 0.0f, alpha = 1.0f;
    aColor.getRgbF(&red, &green, &blue, &alpha);
    Q_UNUSED(alpha);
    applyChannelGroup(
        {2, 3, 4}, {double(red), double(green), double(blue)},
        QStringLiteral("Update outline")
    );
}
void FilterRowModel::chooseOutlineColor() {
    if (!isOutline() || !mOwner.hasTarget()) return;
    const QColor chosen = QColorDialog::getColor(
        outlineColor(), QApplication::activeWindow(), trFilter("Outline colour"));
    if (chosen.isValid())
        setOutlineColor(chosen);
}
QString FilterRowModel::widthDescription() const {
    const QVector<core::ObjectNode*> support = supportingTargets();
    bool allFolders = !support.isEmpty();
    for (core::ObjectNode* node : support) {
        if (node->type() != core::ObjectType_Folder)
            allFolders = false;
    }
    const bool folder = support.isEmpty()
        ? (mOwner.target() && mOwner.target()->type() == core::ObjectType_Folder)
        : allFolders;
    if (folder) {
        return trFilter(
            "Outline width in this folder's local coordinate space (the space its children are "
            "placed in). It scales with the folder and parent transforms, and stretches under "
            "non-uniform scale and shear. Child transforms change the silhouette, not this width. "
            "Camera zoom, zoom level, display DPR and export size do not change its size relative "
            "to the artwork.");
    }
    return trFilter(
        "Outline width in this layer's image pixels (content space). It scales with the layer "
        "and parent transforms, and stretches under non-uniform scale and shear. Camera zoom, "
        "zoom level, display DPR and export size do not change its size relative to the artwork.");
}

void FilterRowModel::paintMask(int aChannel) {
    if (!mOwner.project() || mOwner.targetCount() > 1)
        return;
    const auto channel = core::FilterMaskChannel(aChannel);
    if (channel < 0 || core::FilterMaskChannel_TERM <= channel)
        return;
    mOwner.requestMaskPaint(mType, channel);
}

void FilterRowModel::clearMask(int aChannel) {
    if (!mOwner.project())
        return;
    const auto channel = core::FilterMaskChannel(aChannel);
    if (channel < 0 || core::FilterMaskChannel_TERM <= channel)
        return;
    const QVector<core::ObjectNode*> support = supportingTargets();
    if (support.isEmpty())
        return;
    if (ctrl::prop::clearFilterMasksBatch(*mOwner.project(), support, mType, channel) > 0)
        mOwner.refreshKeys();
}

//-------------------------------------------------------------------------------------------------
FilterStackModel::FilterStackModel(InspectorViewModel& aOwner, QObject* aParent):
    QObject(aParent), mOwner(aOwner) {}

QVariantList FilterStackModel::rows() const {
    QVariantList out;
    for (FilterRowModel* row : mRows)
        out.append(QVariant::fromValue(row));
    return out;
}

QVariantList FilterStackModel::catalog() const {
    const auto entry = [](const QString& aName, const QString& aDescription, core::TimeKeyType aType,
                          bool aAvailable) {
        QVariantMap map;
        map.insert(QStringLiteral("name"), aName);
        map.insert(QStringLiteral("description"), aDescription);
        map.insert(QStringLiteral("type"), int(aType));
        map.insert(QStringLiteral("available"), aAvailable);
        return map;
    };
    return {
        entry(trFilter("HSV"), trFilter("Hue, saturation and value adjustment."),
              core::TimeKeyType_HSV, true),
        entry(trFilter("Blur"), trFilter("Directional Gaussian blur in the layer's content space."),
              core::TimeKeyType_Blur, true),
        entry(trFilter("Wave Deform"),
              trFilter("Traveling waves that distort the layer in its own content space."),
              core::TimeKeyType_Wave, true),
        entry(trFilter("Outline"),
              trFilter("Outer outline around the layer or folder silhouette, measured in its "
                       "content space."),
              core::TimeKeyType_Outline, true),
        entry(trFilter("Custom GLSL"), trFilter("A fragment shader with a guided, typed interface. Coming soon."),
              core::TimeKeyType_TERM, false),
    };
}

int FilterStackModel::catalogScore(int aIndex, const QString& aQuery) const {
    const QVariantList entries = catalog();
    if (aIndex < 0 || aIndex >= entries.size())
        return fuzzy::kNoMatch;
    const QVariantMap entry = entries.at(aIndex).toMap();
    const QString haystack = entry.value(QStringLiteral("name")).toString()
                           + fuzzy::kFieldSeparator
                           + entry.value(QStringLiteral("description")).toString();
    return fuzzy::queryScore(haystack, aQuery);
}

int FilterStackModel::catalogRowHeight(int aIndex) const {
    const QVariantList entries = catalog();
    if (aIndex < 0 || aIndex >= entries.size())
        return 0;
    return entries.at(aIndex).toMap().value(QStringLiteral("available")).toBool() ? 34 : 38;
}

QString FilterStackModel::noFiltersText() const { return trFilter("No filters"); }
QString FilterStackModel::title() const { return trFilter("Filters"); }
QString FilterStackModel::addLabel() const { return trFilter("Add filter"); }
QString FilterStackModel::searchLabel() const { return trFilter("Search filters"); }
QString FilterStackModel::noMatchLabel() const { return trFilter("No matching filters"); }
QString FilterStackModel::addedLabel() const { return trFilter("Added"); }
QString FilterStackModel::comingSoonLabel() const { return trFilter("Coming soon"); }

QVector<core::ObjectNode*> FilterStackModel::targets() const {
    QVector<core::ObjectNode*> out;
    for (const util::LinkPointer<core::ObjectNode>& link : mTargets) {
        if (link && link->timeLine())
            out.append(link.get());
    }
    return out;
}

void FilterStackModel::setProject(core::Project* aProject) {
    mProject = aProject;
    mExpanded.clear();
    refresh();
}

void FilterStackModel::setTarget(core::ObjectNode* aTarget) {
    setTargets(aTarget ? QVector<core::ObjectNode*>{aTarget}
                       : QVector<core::ObjectNode*>{});
}

void FilterStackModel::setTargets(const QVector<core::ObjectNode*>& aTargets) {
    mTargets.clear();
    for (core::ObjectNode* node : aTargets) {
        if (node)
            mTargets.append(util::LinkPointer<core::ObjectNode>(node->pointee()));
    }
    mExpanded.clear();
    refresh();
}

FilterRowModel* FilterStackModel::rowFor(core::TimeKeyType aType) const {
    for (FilterRowModel* row : mRows) {
        if (core::TimeKeyType(row->type()) == aType)
            return row;
    }
    return nullptr;
}

QVector<core::TimeKeyType> FilterStackModel::unionTypes(bool* aReorderable) const {
    QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty()) {
        if (aReorderable)
            *aReorderable = true;
        return {};
    }
    QVector<QVector<core::TimeKeyType>> sequences;
    for (core::ObjectNode* node : list) {
        QVector<core::TimeKeyType> seq;
        for (const core::FilterEntry& entry : node->timeLine()->filters())
            seq.append(entry.type);
        sequences.append(seq);
    }
    bool identical = true;
    for (int i = 1; i < sequences.size(); ++i) {
        if (sequences.at(i) != sequences.first()) {
            identical = false;
            break;
        }
    }
    if (aReorderable)
        *aReorderable = identical;
    if (identical) {
        if (!sequences.isEmpty())
            return sequences.first();
        return {};
    }
    QVector<core::TimeKeyType> out;
    for (core::TimeKeyType type : {core::TimeKeyType_Blur, core::TimeKeyType_HSV,
                                   core::TimeKeyType_Wave, core::TimeKeyType_Outline}) {
        bool present = false;
        for (core::ObjectNode* node : list)
            present = present || node->timeLine()->hasFilter(type);
        if (present)
            out.append(type);
    }
    return out;
}

void FilterStackModel::rebuildRows(const QVector<core::TimeKeyType>& aTypes) {
    for (FilterRowModel* row : mRows)
        row->deleteLater();
    mRows.clear();

    QVector<core::TimeKeyType> present;
    for (core::TimeKeyType type : aTypes) {
        if (mExpanded.contains(type))
            present.append(type);
    }
    mExpanded = present;
    for (core::TimeKeyType type : aTypes) {
        auto* row = new FilterRowModel(type, mOwner, mExpanded.contains(type), this);
        mRows.append(row);
    }
    emit rowsChanged();
}

void FilterStackModel::refresh() {
    if (!mProject || targets().isEmpty()) {
        if (!mRows.isEmpty()) {
            for (FilterRowModel* row : mRows)
                row->deleteLater();
            mRows.clear();
            emit rowsChanged();
        }
        mExpanded.clear();
        mReorderable = true;
        return;
    }
    bool reorderable = true;
    const QVector<core::TimeKeyType> types = unionTypes(&reorderable);
    mReorderable = reorderable;
    bool structureChanged = types.size() != mRows.size();
    if (!structureChanged) {
        for (int i = 0; i < types.size(); ++i) {
            if (types.at(i) != core::TimeKeyType(mRows.at(i)->type())) {
                structureChanged = true;
                break;
            }
        }
    }
    if (structureChanged)
        rebuildRows(types);
    for (FilterRowModel* row : mRows) {
        row->refresh();
        row->setExpanded(mExpanded.contains(core::TimeKeyType(row->type())));
    }
}

void FilterStackModel::refreshMaskPaintState() {
    for (FilterRowModel* row : mRows)
        row->refreshMaskPaintState();
}

void FilterStackModel::refreshTheme() {
    for (FilterRowModel* row : mRows)
        row->refreshTheme();
}

bool FilterStackModel::hasFilter(int aType) const {
    const auto type = core::TimeKeyType(aType);
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty() || !isStackFilter(type))
        return false;
    for (core::ObjectNode* node : list) {
        if (!node->timeLine()->hasFilter(type))
            return false;
    }
    return true;
}

void FilterStackModel::addFilter(int aType) {
    const auto type = core::TimeKeyType(aType);
    if (!mProject || targets().isEmpty() || !isStackFilter(type))
        return;
    if (!ctrl::prop::addFilterBatch(*mProject, targets(), type))
        return;
    if (!mExpanded.contains(type))
        mExpanded.append(type);
    refresh();
    ++mCatalogRevision;
    emit catalogChanged();
}

void FilterStackModel::removeFilter(int aType) {
    const auto type = core::TimeKeyType(aType);
    if (!mProject || targets().isEmpty() || !isStackFilter(type))
        return;
    if (!ctrl::prop::removeFilterBatch(*mProject, targets(), type))
        return;
    mExpanded.removeAll(type);
    refresh();
    ++mCatalogRevision;
    emit catalogChanged();
}

void FilterStackModel::moveFilter(int aType, int aTargetIndex) {
    const auto type = core::TimeKeyType(aType);
    if (!mProject || targets().isEmpty() || !isStackFilter(type) || !mReorderable)
        return;
    if (!ctrl::prop::moveFilterBatch(*mProject, targets(), type, aTargetIndex))
        return;
    refresh();
}

void FilterStackModel::setFilterEnabled(int aType, bool aEnabled) {
    const auto type = core::TimeKeyType(aType);
    if (!mProject || targets().isEmpty() || !isStackFilter(type))
        return;
    if (!ctrl::prop::setFilterEnabledBatch(*mProject, targets(), type, aEnabled))
        return;
    refresh();
    ++mCatalogRevision;
    emit catalogChanged();
}

void FilterStackModel::toggleExpanded(int aType) {
    const auto type = core::TimeKeyType(aType);
    if (mExpanded.contains(type))
        mExpanded.removeAll(type);
    else
        mExpanded.append(type);
    for (FilterRowModel* row : mRows)
        row->setExpanded(mExpanded.contains(core::TimeKeyType(row->type())));
}

} // namespace gui
