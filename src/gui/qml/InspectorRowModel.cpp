#include "gui/qml/InspectorRowModel.h"

#include <QCoreApplication>
#include <QVector2D>
#include <cmath>

#include "core/BlurKey.h"
#include "core/ChannelKey.h"
#include "core/ChannelTrack.h"
#include "core/Constant.h"
#include "core/ImageKey.h"
#include "core/ObjectNode.h"
#include "core/Project.h"
#include "core/StateKey.h"
#include "core/TimeKey.h"
#include "core/TimeLine.h"
#include "ctrl/prop/PropertyBatch.h"
#include "ctrl/prop/PropertyDefinition.h"
#include "ctrl/prop/PropertyRead.h"
#include "ctrl/prop/StructuralActions.h"
#include "gui/qml/InspectorViewModel.h"
#include "gui/theme/Colors.h"
#include "util/MathUtil.h"

namespace gui {

namespace {
using ctrl::prop::PropertyId;

QString trRow(const char* aText) {
    return QCoreApplication::translate("gui::prop::InspectorViewModel", aText);
}

} // namespace

InspectorRowModel::InspectorRowModel(Kind aKind, InspectorViewModel& aOwner, QObject* aParent):
    QObject(aParent), mOwner(aOwner), mKind(aKind) {}

QString InspectorRowModel::kind() const {
    switch (mKind) {
    case Kind::Move: return QStringLiteral("move");
    case Kind::Rotate: return QStringLiteral("rotate");
    case Kind::Scale: return QStringLiteral("scale");
    case Kind::Shear: return QStringLiteral("shear");
    case Kind::Depth: return QStringLiteral("depth");
    case Kind::Opacity: return QStringLiteral("opacity");
    case Kind::Image: return QStringLiteral("image");
    case Kind::Pose: return QStringLiteral("pose");
    case Kind::FFD: return QStringLiteral("ffd");
    }
    return QString();
}

QString InspectorRowModel::label() const {
    switch (mKind) {
    case Kind::Move: return QCoreApplication::translate("gui::prop::MoveKeyGroup", "Position");
    case Kind::Rotate: return QCoreApplication::translate("gui::prop::RotateKeyGroup", "Rotation");
    case Kind::Scale: return QCoreApplication::translate("gui::prop::ScaleKeyGroup", "Scale");
    case Kind::Shear: return QCoreApplication::translate("gui::prop::ShearKeyGroup", "Shear");
    case Kind::Depth: return QCoreApplication::translate("gui::prop::DepthKeyGroup", "Depth");
    case Kind::Opacity: return QCoreApplication::translate("gui::prop::OpacityKeyGroup", "Opacity");
    case Kind::Image: return QCoreApplication::translate("gui::prop::ImageKeyGroup", "Image");
    case Kind::Pose: return QCoreApplication::translate("gui::prop::PoseKeyGroup", "Pose");
    case Kind::FFD: return QCoreApplication::translate("gui::prop::FFDKeyGroup", "FFD");
    }
    return QString();
}

core::TimeKeyType InspectorRowModel::type() const {
    switch (mKind) {
    case Kind::Move: return core::TimeKeyType_Move;
    case Kind::Rotate: return core::TimeKeyType_Rotate;
    case Kind::Scale: return core::TimeKeyType_Scale;
    case Kind::Shear: return core::TimeKeyType_Shear;
    case Kind::Depth: return core::TimeKeyType_Depth;
    case Kind::Opacity: return core::TimeKeyType_Opacity;
    case Kind::Image: return core::TimeKeyType_Image;
    case Kind::Pose: return core::TimeKeyType_Pose;
    case Kind::FFD: return core::TimeKeyType_FFD;
    }
    return core::TimeKeyType_TERM;
}

QVector<core::ObjectNode*> InspectorRowModel::allTargets() const {
    return mOwner.targets();
}

QVector<core::ObjectNode*> InspectorRowModel::rowSupportTargets() const {
    QVector<core::ObjectNode*> out;
    const int frame = mOwner.frame();
    for (core::ObjectNode* node : allTargets()) {
        if (!node || !node->timeLine())
            continue;
        bool supported = false;
        switch (mKind) {
        case Kind::Move:
        case Kind::Rotate:
        case Kind::Scale:
        case Kind::Shear:
        case Kind::Depth:
        case Kind::Opacity:
            supported = true;
            break;
        case Kind::Image:
            supported = ctrl::prop::rowSupports(PropertyId::ImageOffset, node, frame);
            break;
        case Kind::Pose:
            supported = ctrl::prop::rowSupports(PropertyId::Pose, node, frame);
            break;
        case Kind::FFD:
            supported = ctrl::prop::rowSupports(PropertyId::Ffd, node, frame);
            break;
        }
        if (supported)
            out.append(node);
    }
    return out;
}

QVector<core::ObjectNode*> InspectorRowModel::editTargets(int aComponent) const {
    Q_UNUSED(aComponent);
    QVector<core::ObjectNode*> out;
    const int frame = mOwner.frame();
    for (core::ObjectNode* node : allTargets()) {
        if (!node || !node->timeLine())
            continue;
        bool supported = false;
        switch (mKind) {
        case Kind::Image: {
            // Real Image edits require an ImageKey payload. A LayerNode
            // advertises hasAnyImage() on its own, so a bare layer is a scope
            // skip (never a crash). A plain node that does not advertise an
            // image at all keeps the legacy single-target channel edit.
            if (mOwner.targetCount() > 1) {
                supported = ctrl::prop::supportsImagePayload(node, frame);
            } else {
                supported = ctrl::prop::supportsImagePayload(node, frame)
                    || !node->hasAnyImage();
            }
            break;
        }
        case Kind::Pose:
            supported = ctrl::prop::editSupports(PropertyId::Pose, node, frame);
            break;
        case Kind::FFD:
            supported = ctrl::prop::editSupports(PropertyId::Ffd, node, frame);
            break;
        default:
            supported = true;
            break;
        }
        if (supported)
            out.append(node);
    }
    return out;
}

void InspectorRowModel::clearValues() {
    mX = 0.0;
    mY = 0.0;
    mCentroidX = 0.0;
    mCentroidY = 0.0;
    mSmooth = false;
    mAngle = 0.0;
    mScaleX = 1.0;
    mScaleY = 1.0;
    mShear = 0.0;
    mDepth = 0.0;
    mOpacity = 1.0;
    mAssetName.clear();
    mCenterX = 0.0;
    mCenterY = 0.0;
    mCellSize = 0;
}

void InspectorRowModel::readTargets() {
    clearValues();
    if (!mOwner.project())
        return;
    const int frame = mOwner.frame();
    core::TimeInfo time = mOwner.project()->currentTimeInfo();
    time.frame = core::Frame(frame);
    const QVector<core::ObjectNode*> support = rowSupportTargets();
    if (support.isEmpty())
        return;

    mMixedFields.clear();
    const auto readChannel = [&](core::TimeKeyType aType, int aComp, bool aAngle,
                                 double aAnchor, double* aValue) {
        QVector<float> values;
        for (core::ObjectNode* node : support) {
            if (!node->timeLine())
                continue;
            values.append(ctrl::prop::readChannelValue(
                *node->timeLine(), time, aType, aComp
            ));
        }
        float first = 0.0f;
        const bool uniform = ctrl::prop::allEqual(values, &first);
        if (aAngle)
            *aValue = uniform ? util::MathUtil::getDegreeFromRadian(first) : aAnchor;
        else
            *aValue = uniform ? double(first) : aAnchor;
        return uniform;
    };

    switch (mKind) {
    case Kind::Move: {
        const bool ux = readChannel(core::TimeKeyType_Move, 0, false, 0.0, &mX);
        const bool uy = readChannel(core::TimeKeyType_Move, 1, false, 0.0, &mY);
        const bool ucx = readChannel(core::TimeKeyType_Move, 2, false, 0.0, &mCentroidX);
        const bool ucy = readChannel(core::TimeKeyType_Move, 3, false, 0.0, &mCentroidY);
        mMixedFields.insert(QStringLiteral("x"), !ux);
        mMixedFields.insert(QStringLiteral("y"), !uy);
        mMixedFields.insert(QStringLiteral("centroidX"), !ucx);
        mMixedFields.insert(QStringLiteral("centroidY"), !ucy);
        QVector<int> smoothValues;
        for (core::ObjectNode* node : support) {
            smoothValues.append(ctrl::prop::readStateFieldBool(
                *node->timeLine(), time, ctrl::prop::StateFieldId::MoveSmooth
            ) ? 1 : 0);
        }
        bool uniformSmooth = true;
        for (int v : smoothValues)
            uniformSmooth = uniformSmooth && v == smoothValues.first();
        mSmooth = uniformSmooth && !smoothValues.isEmpty() && smoothValues.first() != 0;
        mMixedFields.insert(QStringLiteral("smooth"), !uniformSmooth);
        break;
    }
    case Kind::Rotate: {
        const bool uniform = readChannel(
            core::TimeKeyType_Rotate, 0, true, 0.0, &mAngle
        );
        mMixedFields.insert(QStringLiteral("angle"), !uniform);
        break;
    }
    case Kind::Scale: {
        const bool ux = readChannel(core::TimeKeyType_Scale, 0, false, 1.0, &mScaleX);
        const bool uy = readChannel(core::TimeKeyType_Scale, 1, false, 1.0, &mScaleY);
        mMixedFields.insert(QStringLiteral("scaleX"), !ux);
        mMixedFields.insert(QStringLiteral("scaleY"), !uy);
        break;
    }
    case Kind::Shear: {
        const bool uniform = readChannel(core::TimeKeyType_Shear, 0, false, 0.0, &mShear);
        mMixedFields.insert(QStringLiteral("shear"), !uniform);
        break;
    }
    case Kind::Depth: {
        const bool uniform = readChannel(core::TimeKeyType_Depth, 0, false, 0.0, &mDepth);
        mMixedFields.insert(QStringLiteral("depth"), !uniform);
        break;
    }
    case Kind::Opacity: {
        const bool uniform = readChannel(core::TimeKeyType_Opacity, 0, false, 1.0, &mOpacity);
        mMixedFields.insert(QStringLiteral("opacity"), !uniform);
        break;
    }
    case Kind::Image: {
        const bool ux = readChannel(core::TimeKeyType_Image, 0, false, 0.0, &mCenterX);
        const bool uy = readChannel(core::TimeKeyType_Image, 1, false, 0.0, &mCenterY);
        // Center is the negated stored offset; the aggregate anchor of a mixed
        // center is still 0, so negate only the uniform value.
        if (!ux)
            mCenterX = 0.0;
        else
            mCenterX = -mCenterX;
        if (!uy)
            mCenterY = 0.0;
        else
            mCenterY = -mCenterY;
        mMixedFields.insert(QStringLiteral("centerX"), !ux);
        mMixedFields.insert(QStringLiteral("centerY"), !uy);

        QVector<core::ObjectNode*> payload;
        for (core::ObjectNode* node : allTargets()) {
            if (node && node->timeLine()
                && ctrl::prop::supportsImagePayload(node, frame)) {
                payload.append(node);
            }
        }
        QVector<QString> names;
        QVector<int> cells;
        for (core::ObjectNode* node : payload) {
            names.append(ctrl::prop::readImageAssetName(*node->timeLine(), frame));
            cells.append(ctrl::prop::readImageCellSize(*node->timeLine(), frame));
        }
        bool uniformName = !names.isEmpty();
        bool uniformCell = !cells.isEmpty();
        for (int i = 1; i < names.size(); ++i)
            uniformName = uniformName && names.at(i) == names.first();
        for (int i = 1; i < cells.size(); ++i)
            uniformCell = uniformCell && cells.at(i) == cells.first();
        mAssetName = uniformName ? names.first() : QString();
        mCellSize = uniformCell ? cells.first() : core::ImageKey::kDefaultMeshCellSize;
        mMixedFields.insert(QStringLiteral("assetName"), !uniformName && names.size() > 1);
        mMixedFields.insert(QStringLiteral("cellSize"), !uniformCell && cells.size() > 1);
        break;
    }
    case Kind::Pose:
    case Kind::FFD:
        break;
    }
}

void InspectorRowModel::refresh() {
    const QVariantList before{
        mX, mY, mCentroidX, mCentroidY, mSmooth, mAngle, mScaleX, mScaleY, mShear,
        mDepth, mOpacity, mAssetName, mCenterX, mCenterY, mCellSize
    };
    const QVariantMap previousMixed = mMixedFields;
    const QVector<core::ObjectNode*> support = rowSupportTargets();
    const int frame = mOwner.frame();
    const int totalTargets = mOwner.targets().size();
    const bool visible = mOwner.project() && !support.isEmpty();
    const QString typeName = kind();
    Q_UNUSED(typeName);

    int editSupportCount = 0;
    if (mKind == Kind::Image) {
        for (core::ObjectNode* node : allTargets()) {
            if (node && node->timeLine()
                && ctrl::prop::supportsImagePayload(node, frame)) {
                ++editSupportCount;
            }
        }
    } else if (mKind == Kind::Pose || mKind == Kind::FFD) {
        editSupportCount = support.size();
    } else {
        editSupportCount = support.size();
    }
    const bool legacyBareFolder = mKind == Kind::Image && mOwner.targetCount() == 1
        && !support.isEmpty() && !support.first()->hasAnyImage();
    const bool enabled = visible && !mOwner.playbackActive()
        && (editSupportCount > 0 || legacyBareFolder);

    // Key state aggregate over the supporting rows.
    QVector<const core::TimeLine*> lines;
    for (core::ObjectNode* node : support) {
        if (node && node->timeLine())
            lines.append(node->timeLine());
    }
    const core::TimeKeyType keyType = type();
    const ctrl::prop::KeyStateCounts counts = ctrl::prop::aggregateKeyState(
        lines, keyType, frame, keyType == core::TimeKeyType_Image
    );
    QString keyState = visible ? ctrl::prop::keyStateString(counts) : QString();
    QVariantMap countMap;
    countMap.insert(QStringLiteral("static"), counts.staticCount);
    countMap.insert(QStringLiteral("animated"), counts.animatedCount);
    countMap.insert(QStringLiteral("keyed"), counts.keyedCount);
    countMap.insert(QStringLiteral("supported"), counts.supported);
    const QString countsText = ctrl::prop::keyStateCountsText(counts);
    const QColor keyColor = visible
        ? theme::keyTypeColor(theme::Colors::current(), keyType)
        : QColor();

    QString scopeNote;
    if (visible && totalTargets > 0 && editSupportCount < totalTargets) {
        scopeNote = QCoreApplication::translate(
            "gui::prop::InspectorViewModel", "Applies to %1 of %2 selected layers"
        ).arg(editSupportCount).arg(totalTargets);
    }

    readTargets();
    const QVariantList after{
        mX, mY, mCentroidX, mCentroidY, mSmooth, mAngle, mScaleX, mScaleY, mShear,
        mDepth, mOpacity, mAssetName, mCenterX, mCenterY, mCellSize
    };
    bool dirty = before != after || previousMixed != mMixedFields;
    const auto set = [&dirty](auto& aTarget, const auto& aValue) {
        if (aTarget == aValue)
            return;
        aTarget = aValue;
        dirty = true;
    };
    set(mVisible, visible);
    set(mEnabled, enabled);
    set(mKeyEnabled, enabled);
    set(mKeyState, keyState);
    set(mKeyColor, keyColor);
    set(mKeyStateCounts, countMap);
    set(mKeyStateCountsText, countsText);
    set(mScopeNote, scopeNote);
    if (dirty)
        emit changed();
}

void InspectorRowModel::refreshTheme() {
    const QColor color = mVisible && type() != core::TimeKeyType_TERM
        ? theme::keyTypeColor(theme::Colors::current(), type()) : QColor();
    if (color != mKeyColor) {
        mKeyColor = color;
        emit changed();
    }
}

bool InspectorRowModel::isStateChannelRow() const { return mKind == Kind::Move; }

bool InspectorRowModel::fieldRequest(int aComponent, const QVector<core::ObjectNode*>& aTargets,
                                     QVector<int>* aComponents, QVector<double>* aValues,
                                     bool* aState, int* aStateField, double* aStateValue) const {
    Q_UNUSED(aTargets);
    if (aState)
        *aState = false;
    if (aComponent < 0)
        return false;
    switch (mKind) {
    case Kind::Move:
        if (aComponent < 0 || 4 <= aComponent)
            return false;
        aComponents->append(aComponent);
        aValues->append(0.0); // caller fills the value
        return true;
    case Kind::Rotate:
        if (aComponent != 0)
            return false;
        aComponents->append(0);
        aValues->append(0.0);
        return true;
    case Kind::Scale:
        if (aComponent < 0 || 2 <= aComponent)
            return false;
        aComponents->append(aComponent);
        aValues->append(0.0);
        return true;
    case Kind::Shear:
    case Kind::Depth:
    case Kind::Opacity:
        if (aComponent != 0)
            return false;
        aComponents->append(0);
        aValues->append(0.0);
        return true;
    case Kind::Image:
        if (aComponent < 0 || 2 <= aComponent)
            return false;
        aComponents->append(aComponent);
        aValues->append(0.0);
        return true;
    case Kind::Pose:
    case Kind::FFD:
        return false;
    }
    (void)aState;
    (void)aStateField;
    (void)aStateValue;
    return false;
}

void InspectorRowModel::applyChannelField(int aComponent, double aValue, const QString& aName) {
    if (!mOwner.project() || mOwner.targets().isEmpty())
        return;
    const QVector<core::ObjectNode*> targets = editTargets(aComponent);
    if (targets.isEmpty())
        return;
    const core::TimeKeyType keyType = type();
    QVector<int> comps;
    QVector<double> vals;
    switch (mKind) {
    case Kind::Move:
        comps = {aComponent};
        vals = {aValue};
        break;
    case Kind::Rotate:
        comps = {0};
        vals = {util::MathUtil::getRadianFromDegree(aValue)};
        break;
    case Kind::Scale:
        comps = {aComponent};
        vals = {aValue};
        break;
    case Kind::Shear:
    case Kind::Depth:
    case Kind::Opacity:
        comps = {0};
        vals = {aValue};
        break;
    case Kind::Image:
        comps = {aComponent};
        vals = {-aValue};
        break;
    default:
        return;
    }
    auto& session = mOwner.liveSession();
    if (session.isActive() && session.isChannel() && session.channelType() == keyType
        && session.components() == comps && session.targets() == targets) {
        session.commitChannelValues(vals);
        mGestureEpoch = -1;
        mOwner.refreshKeys();
        return;
    }
    if (session.isActive())
        session.end();
    ctrl::prop::applyChannelBatch(
        *mOwner.project(), targets, mOwner.frame(), mOwner.autoKey(), keyType, comps, vals, aName
    );
    mGestureEpoch = -1;
    mOwner.refreshKeys();
}

void InspectorRowModel::applyStateField(int aStateField, double aValue, const QString& aName) {
    if (!mOwner.project() || mOwner.targets().isEmpty())
        return;
    const auto field = ctrl::prop::StateFieldId(aStateField);
    const QVector<core::ObjectNode*> targets = editTargets(0);
    if (targets.isEmpty())
        return;
    auto& session = mOwner.liveSession();
    const QVector<ctrl::prop::StateFieldUpdate> updates{{field, aValue}};
    if (session.isActive() && session.isState()
        && session.matchesState({field}, targets)) {
        session.commitStateFields(updates);
        mGestureEpoch = -1;
        mOwner.refreshKeys();
        return;
    }
    if (session.isActive())
        session.end();
    ctrl::prop::applyStateBatch(
        *mOwner.project(), targets, mOwner.frame(), updates, aName
    );
    mGestureEpoch = -1;
    mOwner.refreshKeys();
}

double InspectorRowModel::currentComponentValue(int aComponent) const {
    switch (mKind) {
    case Kind::Move:
        return aComponent == 0 ? mX : aComponent == 1 ? mY
             : aComponent == 2 ? mCentroidX : mCentroidY;
    case Kind::Rotate: return mAngle;
    case Kind::Scale: return aComponent == 0 ? mScaleX : mScaleY;
    case Kind::Shear: return mShear;
    case Kind::Depth: return mDepth;
    case Kind::Opacity: return mOpacity;
    case Kind::Image: return aComponent == 0 ? mCenterX : mCenterY;
    default: return 0.0;
    }
}

void InspectorRowModel::beginFieldEdit(int aComponent) {
    if (!mOwner.project() || mOwner.playbackActive())
        return;
    if (mKind == Kind::Pose || mKind == Kind::FFD)
        return;
    const QVector<core::ObjectNode*> targets = editTargets(aComponent);
    if (targets.isEmpty())
        return;
    const core::TimeKeyType keyType = type();
    const double anchor = currentComponentValue(aComponent);

    QVector<int> comps;
    QVector<double> vals;
    switch (mKind) {
    case Kind::Move:
        comps = {aComponent};
        vals = {anchor};
        break;
    case Kind::Rotate:
        comps = {0};
        vals = {util::MathUtil::getRadianFromDegree(anchor)};
        break;
    case Kind::Scale:
        comps = {aComponent};
        vals = {anchor};
        break;
    case Kind::Shear:
    case Kind::Depth:
    case Kind::Opacity:
        comps = {0};
        vals = {anchor};
        break;
    case Kind::Image:
        comps = {aComponent};
        vals = {-anchor};
        break;
    default:
        return;
    }
    auto& session = mOwner.liveSession();
    if (session.isActive())
        session.end();
    session.beginChannel(
        *mOwner.project(), targets, mOwner.frame(), mOwner.autoKey(), keyType, comps, vals,
        QStringLiteral("Update value")
    );
    mGestureEpoch = mOwner.editEpoch();
    mGestureComponent = aComponent;
}

void InspectorRowModel::previewValue(int aComponent, double aValue) {
    if (!mOwner.project() || mOwner.playbackActive())
        return;
    if (mGestureEpoch >= 0 && mGestureEpoch != mOwner.editEpoch())
        return;
    if (mOwner.liveSession().isRejected())
        return;
    const QVector<core::ObjectNode*> targets = editTargets(aComponent);
    if (targets.isEmpty())
        return;
    const core::TimeKeyType keyType = type();
    QVector<int> comps;
    QVector<double> vals;
    switch (mKind) {
    case Kind::Move:
        comps = {aComponent};
        vals = {aValue};
        break;
    case Kind::Rotate:
        if (aComponent != 0)
            return;
        comps = {0};
        vals = {util::MathUtil::getRadianFromDegree(aValue)};
        break;
    case Kind::Scale:
        if (aComponent < 0 || 2 <= aComponent)
            return;
        comps = {aComponent};
        vals = {aValue};
        break;
    case Kind::Shear:
    case Kind::Depth:
    case Kind::Opacity:
        if (aComponent != 0)
            return;
        comps = {0};
        vals = {aValue};
        break;
    case Kind::Image:
        if (aComponent < 0 || 2 <= aComponent)
            return;
        comps = {aComponent};
        vals = {-aValue};
        break;
    default:
        return;
    }
    auto& session = mOwner.liveSession();
    if (!session.isActive() || !session.matchesChannel(keyType, comps, targets)) {
        if (session.isActive())
            session.end();
        if (!session.beginChannel(
                *mOwner.project(), targets, mOwner.frame(), mOwner.autoKey(), keyType, comps,
                vals, QStringLiteral("Update value")
            )) {
            return;
        }
        mGestureEpoch = mOwner.editEpoch();
        mGestureComponent = aComponent;
    }
    if (session.previewChannelValues(vals)) {
        refresh();
    }
}

void InspectorRowModel::commitFieldEdit(int aComponent, double aValue) {
    if (mGestureEpoch >= 0 && mGestureEpoch != mOwner.editEpoch())
        return;
    if (mOwner.playbackActive())
        return;
    // Route through the same request mapping as the setters (one-shot when no
    // session is open; commits the live command when one is).
    switch (mKind) {
    case Kind::Move:
        if (aComponent < 0 || 4 <= aComponent)
            return;
        if (aComponent == 0) setX(aValue);
        else if (aComponent == 1) setY(aValue);
        else if (aComponent == 2) setCentroidX(aValue);
        else setCentroidY(aValue);
        return;
    case Kind::Rotate: setAngle(aValue); return;
    case Kind::Scale:
        if (aComponent == 0) setScaleX(aValue);
        else setScaleY(aValue);
        return;
    case Kind::Shear: setShear(aValue); return;
    case Kind::Depth: setDepth(aValue); return;
    case Kind::Opacity: setOpacity(aValue); return;
    case Kind::Image:
        if (aComponent == 0) setCenterX(aValue);
        else setCenterY(aValue);
        return;
    default:
        return;
    }
}

void InspectorRowModel::cancelFieldEdit(int aComponent) {
    Q_UNUSED(aComponent);
    if (mGestureEpoch >= 0 && mGestureEpoch != mOwner.editEpoch())
        return;
    auto& session = mOwner.liveSession();
    if (session.isActive())
        session.cancel();
    mGestureEpoch = -1;
    mGestureComponent = -1;
    mOwner.refresh();
}

bool InspectorRowModel::channelKeyExists(int aComponent) const {
    if (!mOwner.project())
        return false;
    const core::TimeKeyType keyType = type();
    if ((!core::TimeLine::usesChannelTracks(keyType) && keyType != core::TimeKeyType_Image)
        || aComponent < 0 || core::propertyChannelCount(keyType) <= aComponent) {
        return false;
    }
    const QVector<core::ObjectNode*> targets = editTargets(aComponent);
    if (targets.isEmpty())
        return false;
    const int frame = mOwner.frame();
    for (core::ObjectNode* node : targets) {
        if (!node->timeLine() || !node->timeLine()->hasChannelKey(keyType, aComponent, frame))
            return false;
    }
    return true;
}

QString InspectorRowModel::channelKeyAction(int aComponent) const {
    if (!mOwner.project())
        return QString();
    const core::TimeKeyType keyType = type();
    if ((!core::TimeLine::usesChannelTracks(keyType) && keyType != core::TimeKeyType_Image)
        || aComponent < 0 || core::propertyChannelCount(keyType) <= aComponent) {
        return QString();
    }
    const QVector<core::ObjectNode*> targets = editTargets(aComponent);
    if (targets.isEmpty())
        return QString();
    for (core::ObjectNode* node : targets) {
        if (!node->timeLine() || !node->timeLine()->channelTrack(keyType, aComponent))
            return QString();
    }
    QString name;
    switch (mKind) {
    case Kind::Move:
        name = aComponent < 2 ? (aComponent == 0 ? QStringLiteral("X") : QStringLiteral("Y"))
                              : (aComponent == 2 ? QStringLiteral("Centroid X") : QStringLiteral("Centroid Y"));
        break;
    case Kind::Scale:
        name = aComponent == 0 ? QStringLiteral("X") : QStringLiteral("Y");
        break;
    case Kind::Shear: name = QStringLiteral("Shear"); break;
    case Kind::Rotate: name = QStringLiteral("Angle"); break;
    case Kind::Depth: name = QStringLiteral("Depth"); break;
    case Kind::Opacity: name = QStringLiteral("Opacity"); break;
    case Kind::Image:
        name = aComponent == 0 ? QStringLiteral("Center X") : QStringLiteral("Center Y");
        break;
    default: return QString();
    }
    const QString action = channelKeyExists(aComponent)
        ? trRow("Remove %1 Key") : trRow("Add %1 Key");
    return action.arg(name);
}

void InspectorRowModel::toggleChannelKey(int aComponent) {
    if (!mOwner.project())
        return;
    const core::TimeKeyType keyType = type();
    if ((!core::TimeLine::usesChannelTracks(keyType) && keyType != core::TimeKeyType_Image)
        || aComponent < 0 || core::propertyChannelCount(keyType) <= aComponent) {
        return;
    }
    const QVector<core::ObjectNode*> targets = editTargets(aComponent);
    if (targets.isEmpty())
        return;
    ctrl::prop::toggleChannelKey(
        *mOwner.project(), targets, mOwner.frame(), keyType, aComponent
    );
    mOwner.refreshKeys();
}

void InspectorRowModel::toggleKey() {
    if (!mOwner.project() || !mKeyEnabled)
        return;
    const int frame = mOwner.frame();
    const core::TimeKeyType keyType = type();
    if (mKind == Kind::Image) {
        QVector<core::ObjectNode*> payload;
        for (core::ObjectNode* node : allTargets()) {
            if (node && node->timeLine()
                && ctrl::prop::supportsImagePayload(node, frame)) {
                payload.append(node);
            }
        }
        if (payload.isEmpty())
            return;
        bool allKeyed = true;
        for (core::ObjectNode* node : payload) {
            if (!node->timeLine()->hasTimeKey(core::TimeKeyType_Image, frame))
                allKeyed = false;
        }
        if (allKeyed) {
            ctrl::prop::removeImageStructuralKeys(*mOwner.project(), payload, frame);
        } else {
            mOwner.addImageKey();
        }
    } else if (mKind == Kind::Pose || mKind == Kind::FFD) {
        ctrl::prop::toggleStructuralKey(
            *mOwner.project(), rowSupportTargets(), frame, keyType
        );
    } else {
        ctrl::prop::togglePropertyValueKey(
            *mOwner.project(), allTargets(), frame, keyType
        );
    }
    mOwner.refreshKeys();
}

void InspectorRowModel::browseAsset() { mOwner.browseImageAsset(); }

// ---- one-shot setters ------------------------------------------------------------
void InspectorRowModel::setX(double aValue) { applyChannelField(0, aValue, QStringLiteral("Update position")); }
void InspectorRowModel::setY(double aValue) { applyChannelField(1, aValue, QStringLiteral("Update position")); }
void InspectorRowModel::setCentroidX(double aValue) { applyChannelField(2, aValue, QStringLiteral("Update centroid")); }
void InspectorRowModel::setCentroidY(double aValue) { applyChannelField(3, aValue, QStringLiteral("Update centroid")); }
void InspectorRowModel::setSmooth(bool aValue) {
    if (mKind != Kind::Move || !mOwner.project() || mOwner.targets().isEmpty())
        return;
    applyStateField(int(ctrl::prop::StateFieldId::MoveSmooth), aValue ? 1.0 : 0.0,
                    QStringLiteral("Update move spline"));
}
void InspectorRowModel::setAngle(double aValue) { applyChannelField(0, aValue, QStringLiteral("Update rotation")); }
void InspectorRowModel::setScaleX(double aValue) { applyChannelField(0, aValue, QStringLiteral("Update scale")); }
void InspectorRowModel::setScaleY(double aValue) { applyChannelField(1, aValue, QStringLiteral("Update scale")); }
void InspectorRowModel::setShear(double aValue) { applyChannelField(0, aValue, QStringLiteral("Update shear")); }
void InspectorRowModel::setDepth(double aValue) { applyChannelField(0, aValue, QStringLiteral("Update depth")); }
void InspectorRowModel::setOpacity(double aValue) {
    applyChannelField(0, qBound(0.0, aValue, 1.0), QStringLiteral("Update opacity"));
}
void InspectorRowModel::setCenterX(double aValue) { applyChannelField(0, aValue, QStringLiteral("Update image offset")); }
void InspectorRowModel::setCenterY(double aValue) { applyChannelField(1, aValue, QStringLiteral("Update image offset")); }
void InspectorRowModel::setCellSize(int aValue) {
    if (mKind != Kind::Image || !mOwner.project())
        return;
    const int frame = mOwner.frame();
    QVector<core::ObjectNode*> payload;
    for (core::ObjectNode* node : allTargets()) {
        if (node && node->timeLine()
            && ctrl::prop::supportsImagePayload(node, frame)) {
            payload.append(node);
        }
    }
    if (payload.isEmpty())
        return;
    const int cell = qBound(
        core::Constant::imageCellSizeMin(), aValue, core::Constant::imageCellSizeMax()
    );
    ctrl::prop::assignImageCellSizes(*mOwner.project(), payload, frame, cell);
    mOwner.refreshKeys();
}

} // namespace gui
