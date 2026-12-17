#include "gui/qml/InspectorViewModel.h"

#include <QCoreApplication>
#include <QSet>
#include <QVariantMap>

#include "cmnd/BasicCommands.h"
#include "cmnd/Listener.h"
#include "cmnd/ScopedMacro.h"
#include "core/BlurKey.h"
#include "core/MaskKey.h"
#include "core/OutlineKey.h"
#include "core/Constant.h"
#include "core/ObjectNode.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
#include "ctrl/prop/PropertyDefinition.h"
#include "ctrl/prop/PropertyRead.h"
#include "ctrl/prop/StructuralActions.h"
#include "gui/ViaPoint.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorRowModel.h"
#include "gui/theme/Colors.h"
#include "img/BlendMode.h"
#include "img/ResourceNode.h"
#include "util/MathUtil.h"

namespace gui {

namespace {
QString trInspector(const char* aText) {
    return QCoreApplication::translate("gui::prop::InspectorViewModel", aText);
}

QVector<img::BlendMode> blendModes() {
    return {
        img::BlendMode_Normal,
        img::BlendMode_Darken,
        img::BlendMode_Multiply,
        img::BlendMode_ColorBurn,
        img::BlendMode_LinearBurn,
        img::BlendMode_DarkerColor,
        img::BlendMode_Lighten,
        img::BlendMode_Screen,
        img::BlendMode_ColorDodge,
        img::BlendMode_GlowDodge,
        img::BlendMode_LinearDodge,
        img::BlendMode_AddGlow,
        img::BlendMode_LighterColor,
        img::BlendMode_Overlay,
        img::BlendMode_SoftLight,
        img::BlendMode_HardLight,
        img::BlendMode_VividLight,
        img::BlendMode_LinearLight,
        img::BlendMode_PinLight,
        img::BlendMode_HardMix,
        img::BlendMode_Difference,
        img::BlendMode_Exclusion,
        img::BlendMode_Subtract,
        img::BlendMode_Divide,
        img::BlendMode_Hue,
        img::BlendMode_Saturation,
        img::BlendMode_Color,
        img::BlendMode_Luminosity,
    };
}

bool endsBlendGroup(img::BlendMode aMode) {
    switch (aMode) {
    case img::BlendMode_Normal:
    case img::BlendMode_DarkerColor:
    case img::BlendMode_LighterColor:
    case img::BlendMode_HardMix:
    case img::BlendMode_Divide:
        return true;
    default:
        return false;
    }
}

bool nodeHasMask(const core::ObjectNode* aNode) {
    const core::TimeLine* line = aNode ? aNode->timeLine() : nullptr;
    return line && (line->baseValue(core::TimeKeyType_Mask)
                    || !line->map(core::TimeKeyType_Mask).isEmpty());
}
} // namespace

InspectorViewModel::InspectorViewModel(ViaPoint* aViaPoint, QObject* aParent): QObject(aParent), mViaPoint(aViaPoint) {
    mMove = new InspectorRowModel(InspectorRowModel::Kind::Move, *this, this);
    mRotate = new InspectorRowModel(InspectorRowModel::Kind::Rotate, *this, this);
    mScale = new InspectorRowModel(InspectorRowModel::Kind::Scale, *this, this);
    mShear = new InspectorRowModel(InspectorRowModel::Kind::Shear, *this, this);
    mDepth = new InspectorRowModel(InspectorRowModel::Kind::Depth, *this, this);
    mOpacity = new InspectorRowModel(InspectorRowModel::Kind::Opacity, *this, this);
    mImage = new InspectorRowModel(InspectorRowModel::Kind::Image, *this, this);
    mPose = new InspectorRowModel(InspectorRowModel::Kind::Pose, *this, this);
    mFFD = new InspectorRowModel(InspectorRowModel::Kind::FFD, *this, this);
    mFilters = new FilterStackModel(*this, this);

    if (mViaPoint) {
        mAutoKey = mViaPoint->autoKey();
        mAccessor.setAutoKey(mAutoKey);
        mAutoKeySlot = mViaPoint->onAutoKeyChanged.connect([this]() {
            mAutoKey = mViaPoint ? mViaPoint->autoKey() : false;
            mAccessor.setAutoKey(mAutoKey);
        });
    }

    for (img::BlendMode mode : blendModes()) {
        QVariantMap option;
        option.insert(QStringLiteral("label"), img::getBlendNameFromBlendMode(mode));
        option.insert(QStringLiteral("value"), int(mode));
        option.insert(QStringLiteral("separatorAfter"), endsBlendGroup(mode));
        mBlendOptions.append(option);
    }
}

InspectorViewModel::~InspectorViewModel() {
    if (mViaPoint)
        mViaPoint->onAutoKeyChanged.disconnect(mAutoKeySlot);
}

QVector<core::ObjectNode*> InspectorViewModel::resolvedTargets(
    core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection) const {
    QVector<core::ObjectNode*> pool;
    if (!aSelection.isEmpty()) {
        pool = aSelection;
    } else if (aRepresent) {
        pool.append(aRepresent);
    }
    QVector<core::ObjectNode*> out;
    QSet<core::ObjectNode*> seen;
    for (core::ObjectNode* node : pool) {
        if (!node || seen.contains(node) || !node->timeLine())
            continue;
        seen.insert(node);
        out.append(node);
    }
    return out;
}

QVector<core::ObjectNode*> InspectorViewModel::targets() const {
    QVector<core::ObjectNode*> out;
    for (const util::LinkPointer<core::ObjectNode>& link : mTargets) {
        if (link)
            out.append(link.get());
    }
    return out;
}

int InspectorViewModel::targetCount() const { return targets().size(); }

core::ObjectNode* InspectorViewModel::target() const {
    const QVector<core::ObjectNode*> list = targets();
    return list.isEmpty() ? nullptr : list.first();
}

core::TimeLine* InspectorViewModel::timeLine() const {
    core::ObjectNode* node = target();
    return node ? node->timeLine() : nullptr;
}

bool InspectorViewModel::hasTarget() const {
    return mProject && !targets().isEmpty();
}

int InspectorViewModel::frame() const {
    return mProject ? mProject->animator().currentFrame().get() : 0;
}

QString InspectorViewModel::selectionSummary() const {
    const int count = targetCount();
    if (count <= 0)
        return QString();
    if (count == 1)
        return QCoreApplication::translate("gui::prop::InspectorViewModel", "1 layer selected");
    return QCoreApplication::translate(
        "gui::prop::InspectorViewModel", "%1 layers selected"
    ).arg(count);
}

QString InspectorViewModel::multipleSelectionText() const {
    return QCoreApplication::translate(
        "gui::prop::InspectorViewModel", "Multiple layers selected"
    );
}

void InspectorViewModel::setTargetsInternal(const QVector<core::ObjectNode*>& aNodes) {
    mTargets.clear();
    for (core::ObjectNode* node : aNodes) {
        if (node)
            mTargets.append(util::LinkPointer<core::ObjectNode>(node->pointee()));
    }
    core::ObjectNode* primary = target();
    mAccessor.setTarget(primary);
    mFilters->setTargets(aNodes);
}

void InspectorViewModel::closeSessionKeeping(int aEpochBump) {
    if (mSession.isActive())
        mSession.end();
    mEditEpoch += aEpochBump;
}

void InspectorViewModel::setProject(core::Project* aProject) {
    if (mSession.isActive())
        mSession.cancel();
    setMeshPreviewActive(false);
    setMaskPaintState(nullptr, false, false, core::TimeKeyType_TERM, core::FilterMaskChannel_Amount);
    mProject = aProject;
    mMaskScopeNote.clear();
    ++mEditEpoch;
    mAccessor.setProject(aProject);
    mAccessor.setTarget(nullptr);
    mFilters->setProject(aProject);
    mTargets.clear();
    mFilters->setTargets({});
    refresh();
}

void InspectorViewModel::setSelection(core::ObjectNode* aRepresent,
                                      const QVector<core::ObjectNode*>& aSelection) {
    const QVector<core::ObjectNode*> resolved = resolvedTargets(aRepresent, aSelection);
    if (resolved == targets()) {
        // A tree rowsUpdated re-announcement of the same selection must not end
        // an in-flight scrub or rebuild anything.
        return;
    }
    closeSessionKeeping(1);
    setMeshPreviewActive(false);
    setMaskPaintState(nullptr, false, false, core::TimeKeyType_TERM, core::FilterMaskChannel_Amount);
    mMaskScopeNote.clear();
    setTargetsInternal(resolved);
    refresh();
}

void InspectorViewModel::setTarget(core::ObjectNode* aTarget) {
    setSelection(aTarget, aTarget ? QVector<core::ObjectNode*>{aTarget}
                                  : QVector<core::ObjectNode*>{});
}

void InspectorViewModel::setMultipleSelection(bool aMultiple) {
    Q_UNUSED(aMultiple);
    // Derived from the target set; kept only for old callers.
}

void InspectorViewModel::onTreeRestructured() {
    if (mSession.isActive())
        mSession.cancel();
    setMeshPreviewActive(false);
    setMaskPaintState(nullptr, false, false, core::TimeKeyType_TERM, core::FilterMaskChannel_Amount);
    mTargets.clear();
    mAccessor.setTarget(nullptr);
    mFilters->setTargets({});
    ++mEditEpoch;
}

void InspectorViewModel::setPlaybackActive(bool aActive) {
    if (mPlaybackActive == aActive)
        return;
    if (aActive && mSession.isActive())
        mSession.cancel();
    mPlaybackActive = aActive;
    ++mEditEpoch;
    refresh();
}

void InspectorViewModel::setMeshPreviewActive(bool aActive) {
    if (!aActive) {
        if (!mMeshPreviewActive)
            return;
        mMeshPreviewActive = false;
        onMeshPreviewRequested(nullptr, false);
        return;
    }
    if (mMeshPreviewActive || targetCount() != 1)
        return;
    core::ObjectNode* node = target();
    if (!node || !node->timeLine())
        return;
    mMeshPreviewActive = true;
    onMeshPreviewRequested(node, true);
}

void InspectorViewModel::setMaskPaintState(
    core::ObjectNode* aNode, bool aLayerMask, bool aFilterInput, core::TimeKeyType aLane,
    core::FilterMaskChannel aChannel
) {
    const bool onTarget = targetCount() == 1 && aNode && aNode == target();
    const bool layer = onTarget && aLayerMask;
    const bool filter = onTarget && aFilterInput;
    const auto lane = filter ? aLane : core::TimeKeyType_TERM;
    const auto channel = filter ? aChannel : core::FilterMaskChannel_Amount;
    if (mMaskPaintActive == layer && mMaskPaintIsFilter == filter && mMaskPaintLane == lane
        && mMaskPaintChannel == channel) {
        return;
    }
    mMaskPaintActive = layer;
    mMaskPaintIsFilter = filter;
    mMaskPaintLane = lane;
    mMaskPaintChannel = channel;
    mFilters->refreshMaskPaintState();
    emit maskPaintStateChanged();
}

// ---- matte aggregation -----------------------------------------------------------

bool InspectorViewModel::maskPresent() const {
    for (core::ObjectNode* node : targets()) {
        if (nodeHasMask(node))
            return true;
    }
    return false;
}

bool InspectorViewModel::maskPresenceMixed() const {
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty())
        return false;
    int present = 0;
    for (core::ObjectNode* node : list) {
        if (nodeHasMask(node))
            ++present;
    }
    return present > 0 && present < list.size();
}

bool InspectorViewModel::maskKeyed() const {
    for (core::ObjectNode* node : targets()) {
        const core::TimeLine* line = node ? node->timeLine() : nullptr;
        if (line && !line->map(core::TimeKeyType_Mask).isEmpty())
            return true;
    }
    return false;
}

bool InspectorViewModel::maskHasKeyAtFrame() const {
    const QVector<core::ObjectNode*> list = targets();
    bool anyPresent = false;
    for (core::ObjectNode* node : list) {
        if (!nodeHasMask(node))
            continue;
        anyPresent = true;
        if (!node->timeLine()->map(core::TimeKeyType_Mask).contains(frame()))
            return false;
    }
    return anyPresent;
}

QString InspectorViewModel::maskKeyState() const {
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty())
        return QString();
    if (maskPresenceMixed())
        return QStringLiteral("mixed");
    QVector<const core::TimeLine*> lines;
    for (core::ObjectNode* node : list) {
        if (nodeHasMask(node))
            lines.append(node->timeLine());
    }
    if (lines.isEmpty())
        return QStringLiteral("static");
    return ctrl::prop::keyStateString(
        ctrl::prop::aggregateKeyState(lines, core::TimeKeyType_Mask, frame())
    );
}

QString InspectorViewModel::maskKeyStateDetails() const {
    ctrl::prop::KeyStateCounts counts;
    for (core::ObjectNode* node : targets()) {
        const core::TimeLine* line = node ? node->timeLine() : nullptr;
        if (!line)
            continue;
        if (!nodeHasMask(node)) {
            ++counts.staticCount;
            ++counts.supported;
            continue;
        }
        const ctrl::prop::TargetKeyState state = ctrl::prop::targetKeyState(
            *line, core::TimeKeyType_Mask, frame()
        );
        ++counts.supported;
        if (state.keyed)
            ++counts.keyedCount;
        else if (state.animated)
            ++counts.animatedCount;
        else
            ++counts.staticCount;
    }
    return ctrl::prop::keyStateCountsText(counts);
}

QString InspectorViewModel::maskScopeNote() const {
    if (!mMaskScopeNote.isEmpty())
        return mMaskScopeNote;
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty() || !maskPresenceMixed())
        return QString();
    int present = 0;
    for (core::ObjectNode* node : list) {
        if (nodeHasMask(node))
            ++present;
    }
    return trInspector("%1 of %2 selected layers have a mask").arg(present).arg(list.size());
}

bool InspectorViewModel::maskThumbnailVisible() const {
    return targetCount() == 1 && maskPresent();
}

int InspectorViewModel::maskKeyCount() const {
    int count = 0;
    for (core::ObjectNode* node : targets()) {
        const core::TimeLine* line = node ? node->timeLine() : nullptr;
        if (line)
            count += line->map(core::TimeKeyType_Mask).size();
    }
    return count;
}

QImage InspectorViewModel::maskThumbnail(const QSize& aRequested) const {
    if (targetCount() != 1)
        return QImage();
    core::ObjectNode* node = target();
    const core::TimeLine* line = node ? node->timeLine() : nullptr;
    if (!line)
        return QImage();

    const core::MaskKey* key = nullptr;
    if (const core::TimeKey* atFrame = line->map(core::TimeKeyType_Mask).value(frame()))
        key = static_cast<const core::MaskKey*>(atFrame);
    else
        key = static_cast<const core::MaskKey*>(line->baseValue(core::TimeKeyType_Mask));
    if (!key || !key->data().isValid())
        return QImage();

    QImage field = key->data().field();
    if (aRequested.isValid() && !aRequested.isEmpty())
        field = field.scaled(aRequested, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return field;
}

void InspectorViewModel::addMask() {
    if (!mProject)
        return;
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty())
        return;
    int added = 0;
    int skipped = 0;
    const bool changed = ctrl::prop::addMasks(*mProject, list, frame(), &added, &skipped);
    if (added > 0 || skipped > 0) {
        mMaskScopeNote = (added < list.size() || skipped > 0)
            ? trInspector("Applies to %1 of %2 selected layers").arg(added).arg(list.size())
            : QString();
    }
    if (changed || (added == 0 && skipped > 0))
        refresh();
    // Creating a matte is asking to paint it: only the single-target tool can
    // arm, so a multi-selection does not broadcast a paint request.
    if (changed && targetCount() == 1)
        onLayerMaskPaintRequested();
}

void InspectorViewModel::removeMask() {
    if (!mProject)
        return;
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty())
        return;
    int removed = 0;
    const bool changed = ctrl::prop::removeMasks(*mProject, list, &removed);
    if (changed && removed < list.size())
        mMaskScopeNote = trInspector("Applies to %1 of %2 selected layers").arg(removed).arg(list.size());
    if (changed)
        refresh();
}

void InspectorViewModel::invertMask() {
    if (!mProject)
        return;
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty())
        return;
    int inverted = 0;
    int skipped = 0;
    const bool changed = ctrl::prop::invertMasks(*mProject, list, frame(), &inverted, &skipped);
    if (changed && (inverted < list.size() || skipped > 0))
        mMaskScopeNote = trInspector("Applies to %1 of %2 selected layers").arg(inverted).arg(list.size());
    if (changed)
        refresh();
}

void InspectorViewModel::toggleMaskKey() {
    if (!mProject)
        return;
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty())
        return;
    int keyed = 0;
    int skipped = 0;
    const bool changed = ctrl::prop::toggleMaskKeys(*mProject, list, frame(), &keyed, &skipped);
    if (changed && (keyed < list.size() || skipped > 0))
        mMaskScopeNote = trInspector("Applies to %1 of %2 selected layers").arg(keyed).arg(list.size());
    if (changed)
        refresh();
}

void InspectorViewModel::requestLayerMaskPaint() {
    if (targetCount() != 1 || !target())
        return;
    onLayerMaskPaintRequested();
}

// ---- attribute aggregation --------------------------------------------------------

void InspectorViewModel::refresh() {
    refreshAttributesImpl(false);
    for (InspectorRowModel* row : {mMove, mRotate, mScale, mShear, mDepth, mOpacity, mImage, mPose, mFFD})
        row->refresh();
    mFilters->refresh();
    ++mMaskRevision;
    emit changed();
}

void InspectorViewModel::refreshAttributes() { refreshAttributesImpl(true); }

void InspectorViewModel::refreshAttributesImpl(bool aEmit) {
    const bool hadBlend = mBlendEnabled;
    const bool hadClip = mClippedEnabled;
    const int oldIndex = mBlendIndex;
    const bool oldClipped = mClipped;
    const bool oldBlendMixed = mBlendMixed;
    const bool oldClipMixed = mClippedMixed;
    const bool oldBlendVisible = mBlendVisible;
    const bool oldClipVisible = mClippedVisible;
    const QString oldBlendScope = mBlendScopeNote;
    const QString oldClipScope = mClippedScopeNote;

    QVector<img::BlendMode> blendValues;
    QVector<bool> clipValues;
    const QVector<core::ObjectNode*> allTargets = targets();
    for (core::ObjectNode* node : allTargets) {
        const core::Renderer* renderer = node ? node->renderer() : nullptr;
        if (!renderer)
            continue;
        clipValues.append(renderer->isClipped());
        if (renderer->hasBlendMode())
            blendValues.append(renderer->blendMode());
    }
    const int total = allTargets.size();
    mBlendScopeNote = (!blendValues.isEmpty() && blendValues.size() < total)
        ? QCoreApplication::translate(
              "gui::prop::InspectorViewModel", "Applies to %1 of %2 selected layers"
          ).arg(blendValues.size()).arg(total)
        : QString();
    mClippedScopeNote = (!clipValues.isEmpty() && clipValues.size() < total)
        ? QCoreApplication::translate(
              "gui::prop::InspectorViewModel", "Applies to %1 of %2 selected layers"
          ).arg(clipValues.size()).arg(total)
        : QString();
    mBlendVisible = !blendValues.isEmpty();
    mClippedVisible = !clipValues.isEmpty();
    mBlendEnabled = mBlendVisible;
    mClippedEnabled = mClippedVisible;
    mBlendMixed = false;
    mClippedMixed = false;
    if (!blendValues.isEmpty()) {
        const img::BlendMode first = blendValues.first();
        for (img::BlendMode mode : blendValues) {
            if (mode != first)
                mBlendMixed = true;
        }
        if (mBlendMixed) {
            mBlendIndex = -1;
        } else {
            int index = 0;
            for (int i = 0; i < mBlendOptions.size(); ++i) {
                if (mBlendOptions.at(i).toMap().value(QStringLiteral("value")).toInt()
                    == int(first)) {
                    index = i;
                    break;
                }
            }
            mBlendIndex = index;
        }
    } else {
        mBlendIndex = 0;
    }
    if (!clipValues.isEmpty()) {
        const bool first = clipValues.first();
        for (bool value : clipValues) {
            if (value != first)
                mClippedMixed = true;
        }
        mClipped = mClippedMixed ? false : first;
    } else {
        mClipped = false;
    }
    if (hadBlend != mBlendEnabled || hadClip != mClippedEnabled || oldIndex != mBlendIndex
        || oldClipped != mClipped || oldBlendMixed != mBlendMixed
        || oldClipMixed != mClippedMixed || oldBlendVisible != mBlendVisible
        || oldClipVisible != mClippedVisible || oldBlendScope != mBlendScopeNote
        || oldClipScope != mClippedScopeNote) {
        if (aEmit)
            emit changed();
    }
}

void InspectorViewModel::refreshKeys() {
    if (mSession.isStarted() && mProject
        && !mProject->commandStack().isModifiable(mSession.command())) {
        // Undo/redo or another edit took the preview command off the stack:
        // abort and reject stale callbacks until a fresh begin.
        mSession.abortStale();
    }
    for (InspectorRowModel* row : {mMove, mRotate, mScale, mShear, mDepth, mOpacity, mImage, mPose, mFFD})
        row->refresh();
    mFilters->refresh();
    notifyMaskState();
}

void InspectorViewModel::notifyMaskState() {
    ++mMaskRevision;
    emit changed();
}

void InspectorViewModel::refreshFrame() {
    if (mSession.isActive() && frame() != mSession.frame()) {
        mSession.end();
        ++mEditEpoch;
    }
    refreshAttributesImpl(false);
    for (InspectorRowModel* row : {mMove, mRotate, mScale, mShear, mDepth, mOpacity, mImage, mPose, mFFD})
        row->refresh();
    mFilters->refresh();
    notifyMaskState();
}

void InspectorViewModel::refreshTheme() {
    for (InspectorRowModel* row : {mMove, mRotate, mScale, mShear, mDepth, mOpacity, mImage, mPose, mFFD})
        row->refreshTheme();
    mFilters->refreshTheme();
    emit changed();
}

bool InspectorViewModel::isOwnLiveEvent(const core::TimeLineEvent& aEvent) const {
    if (!mSession.isActive() || !mSession.isStarted())
        return false;
    // The first key creation (PushKey) is allowed through once so key dots and
    // rows refresh; later value-only samples are the session's own events.
    if (aEvent.type() != core::TimeLineEvent::Type_ChangeKeyValue)
        return false;
    const QVector<core::ObjectNode*> sessionTargets = mSession.targets();
    bool any = false;
    for (const core::TimeLineEvent::Target& target : aEvent.targets()) {
        if (!target.node || !sessionTargets.contains(target.node))
            return false;
        any = true;
    }
    for (const core::TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
        if (!target.node || !sessionTargets.contains(target.node))
            return false;
        any = true;
    }
    return any;
}

// ---- constants -------------------------------------------------------------------
double InspectorViewModel::translateMin() const { return core::Constant::transMin(); }
double InspectorViewModel::translateMax() const { return core::Constant::transMax(); }
double InspectorViewModel::rotateMin() const {
    return util::MathUtil::getDegreeFromRadian(core::Constant::rotateMin());
}
double InspectorViewModel::rotateMax() const {
    return util::MathUtil::getDegreeFromRadian(core::Constant::rotateMax());
}
double InspectorViewModel::scaleMin() const { return core::Constant::scaleMin(); }
double InspectorViewModel::scaleMax() const { return core::Constant::scaleMax(); }
double InspectorViewModel::shearMin() const { return core::Constant::shearMin(); }
double InspectorViewModel::shearMax() const { return core::Constant::shearMax(); }
int InspectorViewModel::imageCellMin() const { return core::Constant::imageCellSizeMin(); }
int InspectorViewModel::imageCellMax() const { return core::Constant::imageCellSizeMax(); }
double InspectorViewModel::blurMax() const { return 512.0; }
double InspectorViewModel::outlineWidthMax() const { return double(core::OutlineKey::kMaxWidth); }
double InspectorViewModel::blurAngleMin() const { return -100000.0; }
double InspectorViewModel::blurAngleMax() const { return 100000.0; }
int InspectorViewModel::hsvHueMax() const { return 360; }
int InspectorViewModel::hsvComponentMax() const { return 200; }
double InspectorViewModel::waveStrengthMin() const { return -512.0; }
double InspectorViewModel::waveStrengthMax() const { return 512.0; }
double InspectorViewModel::waveWavelengthMin() const { return 1.0; }
double InspectorViewModel::waveWavelengthMax() const { return 4096.0; }
double InspectorViewModel::wavePhaseMin() const { return -1000.0; }
double InspectorViewModel::wavePhaseMax() const { return 1000.0; }
double InspectorViewModel::waveMixMax() const { return 1.0; }
double InspectorViewModel::waveSpeedMin() const { return -8.0; }
double InspectorViewModel::waveSpeedMax() const { return 8.0; }
double InspectorViewModel::waveCrestMin() const { return 0.25; }
double InspectorViewModel::waveCrestMax() const { return 4.0; }
double InspectorViewModel::waveDualScaleMin() const { return 0.1; }
double InspectorViewModel::waveDualScaleMax() const { return 4.0; }

void InspectorViewModel::requestMaskPaint(core::TimeKeyType aLane, core::FilterMaskChannel aChannel) {
    if (targetCount() > 1)
        return;
    onMaskPaintRequested(aLane, aChannel);
}

void InspectorViewModel::setBlendIndex(int aIndex) {
    if (!mProject || aIndex < 0 || aIndex >= mBlendOptions.size())
        return;
    const auto mode = img::BlendMode(
        mBlendOptions.at(aIndex).toMap().value(QStringLiteral("value")).toInt()
    );
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty())
        return;
    bool anyChange = false;
    bool allSame = true;
    for (core::ObjectNode* node : list) {
        const core::Renderer* renderer = node ? node->renderer() : nullptr;
        if (!renderer || !renderer->hasBlendMode())
            continue;
        if (renderer->blendMode() != mode)
            anyChange = true;
        if (renderer->blendMode() != mode)
            allSame = false;
    }
    if (!anyChange || allSame)
        return;
    ctrl::prop::setBlendModeBatch(*mProject, list, mode);
    refreshAttributes();
}

void InspectorViewModel::setClipped(bool aValue) {
    if (!mProject)
        return;
    const QVector<core::ObjectNode*> list = targets();
    if (list.isEmpty())
        return;
    bool anyChange = false;
    for (core::ObjectNode* node : list) {
        const core::Renderer* renderer = node ? node->renderer() : nullptr;
        if (renderer && renderer->isClipped() != aValue)
            anyChange = true;
    }
    if (!anyChange)
        return;
    ctrl::prop::setClippedBatch(*mProject, list, aValue);
    refreshAttributes();
}

void InspectorViewModel::browseImageAsset() {
    if (!mProject || !mViaPoint)
        return;
    if (img::ResourceNode* node = mViaPoint->requireOneResource()) {
        QVector<core::ObjectNode*> payload;
        for (core::ObjectNode* targetNode : targets()) {
            if (targetNode && targetNode->timeLine()
                && ctrl::prop::supportsImagePayload(targetNode, frame())) {
                payload.append(targetNode);
            }
        }
        if (!payload.isEmpty()
            && ctrl::prop::assignImageResources(
                *mProject, payload, frame(), *node
            )) {
            refreshKeys();
        }
    }
}

void InspectorViewModel::addImageKey() {
    if (!mProject || !mViaPoint)
        return;
    if (img::ResourceNode* node = mViaPoint->requireOneResource()) {
        QVector<core::ObjectNode*> list = targets();
        if (ctrl::prop::addImageStructuralKeys(
                *mProject, list, frame(), node->handle()
            )) {
            refreshKeys();
        }
    }
}

// ---- labels ----------------------------------------------------------------------
QString InspectorViewModel::blendLabel() const {
    return QCoreApplication::translate("gui::prop::ConstantPanel", "Blend");
}
QString InspectorViewModel::clippedLabel() const {
    return QCoreApplication::translate("gui::prop::ConstantPanel", "Clipped");
}
QString InspectorViewModel::centroidLabel() const {
    return QCoreApplication::translate("gui::prop::MoveKeyGroup", "Centroid");
}
QString InspectorViewModel::pathLabel() const {
    return QCoreApplication::translate("gui::prop::MoveKeyGroup", "Path");
}
QString InspectorViewModel::smoothLabel() const {
    return QCoreApplication::translate("gui::prop::MoveKeyGroup", "Smooth");
}
QString InspectorViewModel::smoothTooltip() const {
    return QCoreApplication::translate("gui::prop::MoveKeyGroup",
        "Curve the position path between keys instead of straight segments.");
}
QString InspectorViewModel::centerLabel() const {
    return QCoreApplication::translate("gui::prop::ImageKeyGroup", "Center");
}
QString InspectorViewModel::meshCellLabel() const {
    return QCoreApplication::translate("gui::prop::ImageKeyGroup", "Mesh spacing");
}
QString InspectorViewModel::meshCellTooltip() const {
    return QCoreApplication::translate("gui::prop::ImageKeyGroup",
        "Distance between mesh vertices, in pixels. Smaller values create a denser mesh.");
}
QString InspectorViewModel::shearTooltip() const {
    return QCoreApplication::translate("gui::prop::InspectorViewModel",
        "Horizontal shear factor k, dimensionless: local linear = Rotate * Scale * Shear. "
        "It shifts X by k times Y and scales with the X scale, so the visible skew angle "
        "depends on scale. No canvas shear handle yet.");
}

} // namespace gui
