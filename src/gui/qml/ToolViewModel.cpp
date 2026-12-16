#include "gui/qml/ToolViewModel.h"

#include <QCoreApplication>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

#include "core/Constant.h"
#include "core/SkeletonChannel.h"
#include "util/MathUtil.h"

namespace gui {

namespace {

// One entry of a {label, icon, tip} list a QML Repeater binds to. `tip` is the mode
// button's hover help and defaults to the label: an icon-only button's label IS its
// hover help, and only a mode that has one more thing to say overrides it.
QVariantMap entry(const QString& aLabel, const QString& aIcon, const QString& aTip = QString()) {
    QVariantMap map;
    map.insert(QStringLiteral("label"), aLabel);
    map.insert(QStringLiteral("icon"), aIcon);
    map.insert(QStringLiteral("tip"), aTip.isEmpty() ? aLabel : aTip);
    return map;
}

// The mask tool addresses a filter's input or the node's matte. Which FILTER lanes
// exist is core::isFilterType's answer (the same three the filter stack knows), not a
// second table here.

// The dock's strings that ALREADY have catalog entries keep their ORIGINAL contexts.
// A context is a catalog key: re-spelling "Add bones" in QML would ship English until
// every catalog is re-extracted AND re-translated, which is what AGENTS.md records
// about the graph panel's frozen context. New strings below use tr() (context
// gui::ToolViewModel) or the scene's own qsTr, and are pending a translation pass.
QString modePanelText(const char* aText) {
    return QCoreApplication::translate("gui::tool::ModePanel", aText);
}

// The pose tool's UI order, mapped explicitly to the persisted enum: Scale was
// appended to the enum (a saved tool mode keeps its old number) but belongs
// beside the other transform gesture, not after the eraser.
constexpr ctrl::PoseEditMode kPoseModeOrder[] = {
    ctrl::PoseEditMode_Move,
    ctrl::PoseEditMode_Translate,
    ctrl::PoseEditMode_Scale,
    ctrl::PoseEditMode_Draw,
    ctrl::PoseEditMode_Erase,
};
constexpr int kPoseModeOrderSize = int(sizeof(kPoseModeOrder) / sizeof(kPoseModeOrder[0]));

// The FFD tool's UI order: Smooth belongs beside Deform mesh, before Erase, while the
// persisted enum appends it after Eraser (so a saved mode keeps its number).
constexpr ctrl::FFDParam::Type kFfdModeOrder[] = {
    ctrl::FFDParam::Type_Drag,
    ctrl::FFDParam::Type_Pencil,
    ctrl::FFDParam::Type_Smooth,
    ctrl::FFDParam::Type_Eraser,
};
constexpr int kFfdModeOrderSize = int(sizeof(kFfdModeOrder) / sizeof(kFfdModeOrder[0]));

} // namespace

//-------------------------------------------------------------------------------------------------
// ToolBrushModel
//-------------------------------------------------------------------------------------------------
ToolBrushModel::ToolBrushModel(QObject* aParent): QObject(aParent) {}

void ToolBrushModel::retarget(ctrl::BrushParam* aParam) {
    mParam = aParam;
    // values only: a tool switch is not an edit, and the host pushes the new tool's
    // param itself once its editor exists.
    emit valuesChanged();
}

double ToolBrushModel::radius() const { return mParam ? double(mParam->radius) : 100.0; }
double ToolBrushModel::hardness() const { return mParam ? double(mParam->hardness) : 0.5; }
double ToolBrushModel::flow() const { return mParam ? double(mParam->flow) : 1.0; }
double ToolBrushModel::opacity() const { return mParam ? double(mParam->opacity) : 1.0; }
bool ToolBrushModel::pressureSize() const { return mParam && mParam->pressureSize; }
bool ToolBrushModel::pressureFlow() const { return mParam && mParam->pressureFlow; }

void ToolBrushModel::setRadius(double aValue) {
    if (!mParam)
        return;
    const float value = float(std::min(std::max(aValue, radiusMin()), radiusMax()));
    if (mParam->radius == value)
        return;
    mParam->radius = value;
    emit valuesChanged();
    emit edited();
}

void ToolBrushModel::setHardness(double aValue) {
    if (!mParam)
        return;
    const float value = float(std::min(std::max(aValue, 0.0), 1.0));
    if (mParam->hardness == value)
        return;
    mParam->hardness = value;
    emit valuesChanged();
    emit edited();
}

void ToolBrushModel::setFlow(double aValue) {
    if (!mParam)
        return;
    const float value = float(std::min(std::max(aValue, 0.0), 1.0));
    if (mParam->flow == value)
        return;
    mParam->flow = value;
    emit valuesChanged();
    emit edited();
}

void ToolBrushModel::setOpacity(double aValue) {
    if (!mParam)
        return;
    const float value = float(std::min(std::max(aValue, opacityMin() / percentMax()), 1.0));
    if (mParam->opacity == value)
        return;
    mParam->opacity = value;
    emit valuesChanged();
    emit edited();
}

void ToolBrushModel::setPressureSize(bool aValue) {
    if (!mParam || mParam->pressureSize == aValue)
        return;
    mParam->pressureSize = aValue;
    emit valuesChanged();
    emit edited();
}

void ToolBrushModel::setPressureFlow(bool aValue) {
    if (!mParam || mParam->pressureFlow == aValue)
        return;
    mParam->pressureFlow = aValue;
    emit valuesChanged();
    emit edited();
}

// The notches, VERBATIM from the deleted widget panel (BrushPanel::adjustSize /
// adjustHardness): one step is x1.1 on the size and 5 points on the hardness, clamped to
// the same limits the fields offer (ctrl/BrushLimits.h). This is the KEYBOARD's law. The Alt drag
// does not come through here: it writes ABSOLUTE values, accumulated by brush-core's dial from the
// press point and the travel since (see ctrl::BrushDrag in ctrl/Brush.h), never a chain of notches.
void ToolBrushModel::adjustSize(int aSteps) {
    if (!mParam || aSteps == 0)
        return;
    mParam->radius = float(ctrl::clampBrushRadius(
        double(mParam->radius) * std::pow(1.1, double(aSteps))
    ));
    emit valuesChanged();
    emit edited();
}

void ToolBrushModel::adjustHardness(int aSteps) {
    if (!mParam || aSteps == 0)
        return;
    mParam->hardness = std::min(std::max(mParam->hardness + 0.05f * float(aSteps), 0.0f), 1.0f);
    emit valuesChanged();
    emit edited();
}

//-------------------------------------------------------------------------------------------------
// ToolViewModel
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
// ToolBoneListModel
//-------------------------------------------------------------------------------------------------
ToolBoneListModel::ToolBoneListModel(QObject* aParent): QAbstractListModel(aParent) {}

int ToolBoneListModel::rowCount(const QModelIndex& aParent) const {
    return aParent.isValid() ? 0 : int(mRows.size());
}

QVariant ToolBoneListModel::data(const QModelIndex& aIndex, int aRole) const {
    if (!aIndex.isValid() || aIndex.row() < 0 || aIndex.row() >= mRows.size()) {
        return QVariant();
    }
    const Row& row = mRows.at(aIndex.row());
    switch (aRole) {
    case IdRole: return row.id;
    case NameRole: return row.name;
    case DepthRole: return row.depth;
    case SelectedRole: return row.selected;
    case IkDrivenRole: return row.ikDriven;
    case IkUnreachableRole: return row.ikUnreachable;
    case IkTextRole: return row.ikText;
    case HiddenRole: return row.hidden;
    case HiddenByAncestorRole: return row.hiddenByAncestor;
    case LockedRole: return row.locked;
    case DisplayEditableRole: return row.displayEditable;
    default: return QVariant();
    }
}

QHash<int, QByteArray> ToolBoneListModel::roleNames() const {
    return {
        {IdRole, "boneId"},
        {NameRole, "name"},
        {DepthRole, "depth"},
        {SelectedRole, "selected"},
        {IkDrivenRole, "ikDriven"},
        {IkUnreachableRole, "ikUnreachable"},
        {IkTextRole, "ikText"},
        {HiddenRole, "hidden"},
        {HiddenByAncestorRole, "hiddenByAncestor"},
        {LockedRole, "locked"},
        {DisplayEditableRole, "displayEditable"},
    };
}

void ToolBoneListModel::setRows(const QVector<Row>& aRows, int aSelectedId) {
    beginResetModel();
    mRows = aRows;
    mSelectedId = aSelectedId;
    endResetModel();
}

QString ToolBoneListModel::selectedName() const {
    for (const Row& row : mRows) {
        if (row.id == mSelectedId) {
            return row.name;
        }
    }
    return QString();
}

bool ToolBoneListModel::selectedHidden() const {
    for (const Row& row : mRows) {
        if (row.id == mSelectedId) return row.hidden || row.hiddenByAncestor;
    }
    return false;
}

bool ToolBoneListModel::selectedHiddenByAncestor() const {
    for (const Row& row : mRows) {
        if (row.id == mSelectedId) return row.hiddenByAncestor;
    }
    return false;
}

bool ToolBoneListModel::selectedLocked() const {
    for (const Row& row : mRows) {
        if (row.id == mSelectedId) return row.locked;
    }
    return false;
}

bool ToolBoneListModel::hasHiddenBones() const {
    for (const Row& row : mRows) {
        if (row.hidden) return true;
    }
    return false;
}

bool ToolBoneListModel::hasLockedBones() const {
    for (const Row& row : mRows) {
        if (row.locked) return true;
    }
    return false;
}

//-------------------------------------------------------------------------------------------------
ToolViewModel::ToolViewModel(QObject* aParent): QObject(aParent) {
    // THE BRUSH HAS NO TARGET UNTIL A DOCUMENT OFFERS ONE. `mMask` is the EFFECTIVE
    // target (always one of the fields the host derived, or none); the remembered
    // field is only a preference, applied when it appears in the offered list. Wave
    // amount is the chooser's historical default preference, not a claim about the
    // document.
    mMaskRemembered = MaskField{
        ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_Wave,
        core::FilterMaskChannel_Amount, QString()};
    mMaskEmptyText = tr("Select a layer to paint a mask.");
    mBrush = new ToolBrushModel(this);
    // an EDIT of the brush is an edit of the active tool's param (a retarget is not)
    connect(mBrush, &ToolBrushModel::edited, this, &ToolViewModel::changed);
    mBoneList = new ToolBoneListModel(this);
    retargetBrush();
}

void ToolViewModel::setDriverActive(bool aActive) {
    if (mDriverActive == aActive)
        return;
    mDriverActive = aActive;
    emit driverActiveChanged();
}

void ToolViewModel::setKeyHints(const ToolKeyHints& aHints) {
    mKeyHints = aHints;
    // The tooltips are built from these, so a rebound key re-spells them; the signal is
    // what makes a long-lived scene re-read.
    // No "brush" in the format: the line sits under the section's own BRUSH heading.
    emit keyHintsChanged();
}

const ctrl::BrushParam* ToolViewModel::activeBrush() const {
    // The Alt+right size/hardness dial belongs to the modes that show the
    // shared brush rows. A tool can have a brush parameter for its other modes
    // (FFD Move vertex, bone rig editing, ...) without that mode owning a brush
    // stroke; handing the dial the pointer there resized hidden state and ate
    // the right-button gesture in a mode that has no brush.
    if (!brushVisible())
        return nullptr;
    switch (mTool) {
    case ctrl::ToolType_Bone: return &mBone.brush;
    case ctrl::ToolType_Pose: return &mPose.brush;
    case ctrl::ToolType_FFD: return &mFFD.brush;
    case ctrl::ToolType_Mask: return &mMask.brush;
    default: return nullptr;
    }
}

void ToolViewModel::retargetBrush() {
    switch (mTool) {
    case ctrl::ToolType_Bone: mBrush->retarget(&mBone.brush); break;
    case ctrl::ToolType_Pose: mBrush->retarget(&mPose.brush); break;
    case ctrl::ToolType_FFD: mBrush->retarget(&mFFD.brush); break;
    case ctrl::ToolType_Mask: mBrush->retarget(&mMask.brush); break;
    default: mBrush->retarget(nullptr); break;
    }
}

//-------------------------------------------------------------------------------------------------
// the toolbox
//-------------------------------------------------------------------------------------------------
QVariantList ToolViewModel::tools() const {
    struct Entry {
        ctrl::ToolType type;
        const char* icon;
        const char* name;
    };
    // The seven tools, in the order the dock has always shown them, with the icons the
    // widget toolbox used. QT_TRANSLATE_NOOP is what keeps these visible to lupdate
    // inside a table (a bare literal in a struct is invisible to the extractor).
    static const Entry kEntries[] = {
        {ctrl::ToolType_Cursor, "hand", QT_TRANSLATE_NOOP("gui::tool::ModePanel", "Pan tool")},
        {ctrl::ToolType_SRT, "arrows-out-cardinal", QT_TRANSLATE_NOOP("gui::tool::ModePanel", "Transform")},
        {ctrl::ToolType_Bone, "bone", QT_TRANSLATE_NOOP("gui::tool::ModePanel", "Bone editor")},
        {ctrl::ToolType_Pose, "pose", QT_TRANSLATE_NOOP("gui::tool::ModePanel", "Pose editor")},
        {ctrl::ToolType_Mesh, "triangle", QT_TRANSLATE_NOOP("gui::tool::ModePanel", "Mesh editor")},
        {ctrl::ToolType_FFD, "ffd", QT_TRANSLATE_NOOP("gui::tool::ModePanel", "Free-form deformation")},
        {ctrl::ToolType_Mask, "paint-brush", QT_TRANSLATE_NOOP("gui::tool::ModePanel", "Mask paint")},
    };
    QVariantList out;
    for (const Entry& entryData : kEntries) {
        QVariantMap map;
        map.insert(QStringLiteral("type"), int(entryData.type));
        map.insert(QStringLiteral("icon"), QString::fromLatin1(entryData.icon));
        const QString name = modePanelText(entryData.name);
        map.insert(QStringLiteral("name"), name);
        map.insert(QStringLiteral("tip"), name);
        out.append(map);
    }
    return out;
}

//-------------------------------------------------------------------------------------------------
// the active tool's panel
//-------------------------------------------------------------------------------------------------
QString ToolViewModel::title() const {
    switch (mTool) {
    case ctrl::ToolType_SRT:
        return QCoreApplication::translate("gui::tool::SRTPanel", "Transform");
    case ctrl::ToolType_Bone:
        return QCoreApplication::translate("gui::tool::BonePanel", "Bone editor");
    case ctrl::ToolType_Pose:
        return QCoreApplication::translate("gui::tool::PosePanel", "Pose editor");
    case ctrl::ToolType_Mesh:
        return QCoreApplication::translate("gui::tool::MeshPanel", "Mesh editor");
    case ctrl::ToolType_FFD:
        return QCoreApplication::translate("gui::tool::FFDPanel", "FFD");
    case ctrl::ToolType_Mask:
        // The heading names the TOOL; the Target row below it is the field's own
        // chooser (and shows the current field as its value). A card entry simply
        // preselects that target - it must not turn the label into a caption plus a
        // separate disclosure, which is the control this replaced.
        return tr("Mask");
    default:
        return QString();
    }
}

QVariantList ToolViewModel::modes() const {
    switch (mTool) {
    case ctrl::ToolType_SRT:
        if (mSRTGroup) {
            return {entry(QCoreApplication::translate("gui::tool::SRTPanel", "Transform"),
                          QStringLiteral("navigation-arrow"))};
        }
        return {entry(QCoreApplication::translate("gui::tool::SRTPanel", "Transform"), QStringLiteral("navigation-arrow")),
                entry(QCoreApplication::translate("gui::tool::SRTPanel", "Move Centroid"), QStringLiteral("crosshair"))};
    case ctrl::ToolType_Bone:
        return {
            entry(QCoreApplication::translate("gui::tool::BonePanel", "Add bones"), QStringLiteral("plus-bold")),
            entry(QCoreApplication::translate("gui::tool::BonePanel", "Remove bones"), QStringLiteral("minus-bold")),
            entry(QCoreApplication::translate("gui::tool::BonePanel", "Move joints"), QStringLiteral("navigation-arrow")),
            entry(QCoreApplication::translate("gui::tool::BonePanel", "Bind bone to node"), QStringLiteral("link")),
            entry(QCoreApplication::translate("gui::tool::BonePanel", "Adjust envelope"), QStringLiteral("envelope")),
            // The bone-scoped brush needs to say how a bone becomes its target: left is
            // always the stroke, so the target is chosen with the other button. This was
            // a muted line under the rows; it belongs to the mode that needs it.
            entry(QCoreApplication::translate("gui::tool::BonePanel", "Envelope brush"),
                  QStringLiteral("paint-envelope"),
                  tr("Right-click a bone to target it; the brush edits only that bone")),
            entry(QCoreApplication::translate("gui::tool::BonePanel", "Paint weights"), QStringLiteral("paint-brush")),
            entry(QCoreApplication::translate("gui::tool::BonePanel", "IK constraint"), QStringLiteral("crosshair")),
        };
    case ctrl::ToolType_Pose:
        // UI order: the two transform gestures first, then the brushes. The
        // enum keeps its historical order (Scale was appended), so setMode and
        // modeIndex map the list index explicitly.
        return {
            entry(QCoreApplication::translate("gui::tool::PosePanel", "Rotate bone"), QStringLiteral("arrows-clockwise")),
            entry(QCoreApplication::translate("gui::tool::PosePanel", "Move bone"), QStringLiteral("navigation-arrow")),
            entry(QCoreApplication::translate("gui::tool::PosePanel", "Scale bone"), QStringLiteral("arrows-out-cardinal")),
            entry(QCoreApplication::translate("gui::tool::PosePanel", "Pull bones"), QStringLiteral("pencil-simple")),
            entry(QCoreApplication::translate("gui::tool::PosePanel", "Erase bone pose"), QStringLiteral("eraser")),
        };
    case ctrl::ToolType_Mesh:
        return {
            entry(QCoreApplication::translate("gui::tool::MeshPanel", "Add vertex"), QStringLiteral("plus-bold")),
            entry(QCoreApplication::translate("gui::tool::MeshPanel", "Delete vertex"), QStringLiteral("minus-bold")),
            entry(QCoreApplication::translate("gui::tool::MeshPanel", "Split polygon"), QStringLiteral("pencil-simple")),
        };
    case ctrl::ToolType_FFD:
        return {
            entry(QCoreApplication::translate("gui::tool::FFDPanel", "Edit points"),
                  QStringLiteral("navigation-arrow"),
                  tr("Select and drag deformation points. Falloff shapes the surrounding area; turn falloff off to move only the selected points.")),
            entry(QCoreApplication::translate("gui::tool::FFDPanel", "Deform brush"),
                  QStringLiteral("pencil-simple"),
                  tr("Push the artwork along a drag. Size and hardness control the footprint.")),
            entry(QCoreApplication::translate("gui::tool::FFDPanel", "Smooth deformations"), QStringLiteral("wave-sine")),
            entry(QCoreApplication::translate("gui::tool::FFDPanel", "Erase deformations"), QStringLiteral("eraser")),
        };
    default:
        // the mask tool picks a TARGET and a CHANNEL instead of a mode
        return {};
    }
}

int ToolViewModel::modeIndex() const {
    switch (mTool) {
    case ctrl::ToolType_SRT:
        return mSRT.mode;
    case ctrl::ToolType_Bone:
        // The UI order has eight entries; the persisted enum keeps PaintWeights and
        // Ik appended, and the retired EraseInfl at its old value, so the list
        // index is mapped explicitly.
        if (mBone.mode == ctrl::BoneEditMode_PaintWeights) return 6;
        if (mBone.mode == ctrl::BoneEditMode_Ik) return 7;
        if (mBone.mode == ctrl::BoneEditMode_EraseInfl) return 5;
        return int(mBone.mode);
    case ctrl::ToolType_Pose:
        for (int i = 0; i < kPoseModeOrderSize; ++i) {
            if (kPoseModeOrder[i] == mPose.mode) return i;
        }
        return -1;
    case ctrl::ToolType_Mesh: return mMesh.mode;
    case ctrl::ToolType_FFD:
        for (int i = 0; i < kFfdModeOrderSize; ++i) {
            if (kFfdModeOrder[i] == mFFD.type) return i;
        }
        return -1;
    default: return -1;
    }
}

QString ToolViewModel::modeName() const {
    const QVariantList list = modes();
    const int index = modeIndex();
    if (index < 0 || index >= list.size())
        return QString();
    return list.at(index).toMap().value(QStringLiteral("label")).toString();
}

bool ToolViewModel::brushVisible() const {
    switch (mTool) {
    case ctrl::ToolType_Bone:
        return mBone.mode == ctrl::BoneEditMode_PaintInfl || mBone.mode == ctrl::BoneEditMode_EraseInfl
            || mBone.mode == ctrl::BoneEditMode_PaintWeights;
    case ctrl::ToolType_Pose: return mPose.mode == ctrl::PoseEditMode_Erase;
    case ctrl::ToolType_FFD:
        return mFFD.type == ctrl::FFDParam::Type_Pencil
            || mFFD.type == ctrl::FFDParam::Type_Eraser
            || mFFD.type == ctrl::FFDParam::Type_Smooth;
    case ctrl::ToolType_Mask: return true;
    default: return false;
    }
}

bool ToolViewModel::blurVisible() const {
    return mTool == ctrl::ToolType_FFD && mFFD.type == ctrl::FFDParam::Type_Pencil;
}

bool ToolViewModel::strengthBrush() const {
    return mTool == ctrl::ToolType_FFD && mFFD.type == ctrl::FFDParam::Type_Smooth;
}

bool ToolViewModel::weightVisible() const {
    return mTool == ctrl::ToolType_Pose && mPose.mode == ctrl::PoseEditMode_Draw;
}

bool ToolViewModel::weightHeatmapVisible() const {
    if (mTool != ctrl::ToolType_Bone)
        return false;
    return mBone.mode == ctrl::BoneEditMode_Influence || mBone.mode == ctrl::BoneEditMode_PaintInfl
        || mBone.mode == ctrl::BoneEditMode_EraseInfl || mBone.mode == ctrl::BoneEditMode_PaintWeights;
}

bool ToolViewModel::envelopeBrushVisible() const {
    return mTool == ctrl::ToolType_Bone
        && (mBone.mode == ctrl::BoneEditMode_PaintInfl || mBone.mode == ctrl::BoneEditMode_EraseInfl);
}

bool ToolViewModel::boneIkVisible() const {
    return mTool == ctrl::ToolType_Bone && mBone.mode == ctrl::BoneEditMode_Ik && !mLegacyRigVisible;
}

int ToolViewModel::boneIkChain() const { return mBone.ikChainLength; }

void ToolViewModel::setBoneIkChain(int aValue) {
    const int clamped = std::min(std::max(aValue, boneIkChainMin()), boneIkChainMax());
    if (mBone.ikChainLength == clamped) {
        return;
    }
    mBone.ikChainLength = clamped;
    emit changed();
    emit boneIkChainRequested(clamped);
}

int ToolViewModel::boneIkChainMin() const { return 1; }

int ToolViewModel::boneIkChainMax() const { return 8; }

bool ToolViewModel::boneListVisible() const {
    return mTool == ctrl::ToolType_Bone || mTool == ctrl::ToolType_Pose;
}

bool ToolViewModel::selectedBoneHidden() const {
    return mBoneList && mBoneList->selectedHidden();
}

bool ToolViewModel::selectedBoneHiddenByAncestor() const {
    return mBoneList && mBoneList->selectedHiddenByAncestor();
}

bool ToolViewModel::selectedBoneLocked() const {
    return mBoneList && mBoneList->selectedLocked();
}

bool ToolViewModel::boneEditingEnabled() const {
    return mBoneList && mBoneList->selectedId() > 0 && !selectedBoneHidden()
        && !selectedBoneLocked();
}

bool ToolViewModel::hasHiddenBones() const {
    return mBoneList && mBoneList->hasHiddenBones();
}

bool ToolViewModel::hasLockedBones() const {
    return mBoneList && mBoneList->hasLockedBones();
}

bool ToolViewModel::canHideUnselected() const {
    return mBoneList && mBoneList->selectedId() > 0;
}

bool ToolViewModel::boneNameEditable() const {
    return mTool == ctrl::ToolType_Bone && !mLegacyRigVisible && boneEditingEnabled();
}

QString ToolViewModel::boneName() const {
    return mBoneList ? mBoneList->selectedName() : QString();
}

void ToolViewModel::setBoneRestState(bool aHasBone, double aX, double aY, double aRotationDeg) {
    if (mBoneRestVisible == aHasBone && mBoneRestX == aX && mBoneRestY == aY
        && mBoneRestRotation == aRotationDeg) {
        return;
    }
    mBoneRestVisible = aHasBone;
    mBoneRestX = aX;
    mBoneRestY = aY;
    mBoneRestRotation = aRotationDeg;
    emit boneListChanged();
}

void ToolViewModel::setBoneRestX(double aValue) {
    if (!mBoneRestVisible) return;
    emit boneRestPositionRequested(0, aValue);
}

void ToolViewModel::setBoneRestY(double aValue) {
    if (!mBoneRestVisible) return;
    emit boneRestPositionRequested(1, aValue);
}

void ToolViewModel::setBoneRestRotation(double aValue) {
    if (!mBoneRestVisible) return;
    emit boneRestRotationRequested(aValue);
}

void ToolViewModel::setBoneEnvelopeState(
    bool aVisible, double aStartX, double aStartY, double aEndX, double aEndY
) {
    if (mBoneEnvelopeVisible == aVisible && mBoneEnvelopeStartX == aStartX
        && mBoneEnvelopeStartY == aStartY && mBoneEnvelopeEndX == aEndX
        && mBoneEnvelopeEndY == aEndY) {
        return;
    }
    mBoneEnvelopeVisible = aVisible;
    mBoneEnvelopeStartX = aStartX;
    mBoneEnvelopeStartY = aStartY;
    mBoneEnvelopeEndX = aEndX;
    mBoneEnvelopeEndY = aEndY;
    emit boneListChanged();
}

void ToolViewModel::setBoneEnvelopeStartX(double aValue) {
    if (mBoneEnvelopeVisible) emit boneEnvelopeRequested(0, 0, aValue);
}
void ToolViewModel::setBoneEnvelopeStartY(double aValue) {
    if (mBoneEnvelopeVisible) emit boneEnvelopeRequested(0, 1, aValue);
}
void ToolViewModel::setBoneEnvelopeEndX(double aValue) {
    if (mBoneEnvelopeVisible) emit boneEnvelopeRequested(1, 0, aValue);
}
void ToolViewModel::setBoneEnvelopeEndY(double aValue) {
    if (mBoneEnvelopeVisible) emit boneEnvelopeRequested(1, 1, aValue);
}

int ToolViewModel::selectedBoneId() const {
    return mBoneList ? mBoneList->selectedId() : 0;
}

void ToolViewModel::setBoneRows(const QVariantList& aRows, int aSelectedId) {
    QVector<ToolBoneListModel::Row> rows;
    rows.reserve(aRows.size());
    for (const QVariant& value : aRows) {
        const QVariantMap map = value.toMap();
        ToolBoneListModel::Row row;
        row.id = map.value(QStringLiteral("id")).toInt();
        row.name = map.value(QStringLiteral("name")).toString();
        row.depth = map.value(QStringLiteral("depth")).toInt();
        row.selected = map.value(QStringLiteral("selected")).toBool();
        row.ikDriven = map.value(QStringLiteral("ikDriven")).toBool();
        row.ikUnreachable = map.value(QStringLiteral("ikUnreachable")).toBool();
        row.ikText = map.value(QStringLiteral("ikText")).toString();
        row.hidden = map.value(QStringLiteral("hidden")).toBool();
        row.hiddenByAncestor = map.value(QStringLiteral("hiddenByAncestor")).toBool();
        row.locked = map.value(QStringLiteral("locked")).toBool();
        row.displayEditable = map.value(QStringLiteral("displayEditable")).toBool();
        rows.push_back(row);
    }
    if (mBoneList) {
        mBoneList->setRows(rows, aSelectedId);
    }
    mPoseSelectionCount = 0;
    for (const ToolBoneListModel::Row& row : rows) {
        if (row.selected) {
            ++mPoseSelectionCount;
        }
    }
    emit boneListChanged();
}

bool ToolViewModel::rigHealthHasError() const {
    for (const QVariant& value : mRigIssues) {
        if (value.toMap().value(QStringLiteral("severity")).toString() == QLatin1String("error")) {
            return true;
        }
    }
    return false;
}

void ToolViewModel::setRigHealth(bool aVisible, const QVariantList& aIssues) {
    if (mRigHealthVisible == aVisible && mRigIssues == aIssues) {
        return;
    }
    mRigHealthVisible = aVisible;
    mRigIssues = aIssues;
    emit boneListChanged();
}

void ToolViewModel::setLegacyRigState(bool aVisible, int aKeyCount) {
    if (mLegacyRigVisible == aVisible && mLegacyRigCount == aKeyCount) {
        return;
    }
    mLegacyRigVisible = aVisible;
    mLegacyRigCount = aKeyCount;
    emit boneListChanged();
}

void ToolViewModel::setPoseBoneState(bool aHasBone, const QString& aName, bool aEditable,
                                     bool aSupportsTransform, double aRotateDeg,
                                     double aPositionX, double aPositionY,
                                     double aScaleX, double aScaleY) {
    if (mPoseBoneHasBone == aHasBone && mPoseBoneName == aName
        && mPoseBoneEditable == aEditable && mPoseSupportsTransform == aSupportsTransform
        && mPoseRotate == aRotateDeg && mPosePositionX == aPositionX
        && mPosePositionY == aPositionY && mPoseScaleX == aScaleX && mPoseScaleY == aScaleY) {
        return;
    }
    mPoseBoneHasBone = aHasBone;
    mPoseBoneName = aName;
    mPoseBoneEditable = aEditable;
    mPoseSupportsTransform = aSupportsTransform;
    mPoseRotate = aRotateDeg;
    mPosePositionX = aPositionX;
    mPosePositionY = aPositionY;
    mPoseScaleX = aScaleX;
    mPoseScaleY = aScaleY;
    emit boneListChanged();
}

QString ToolViewModel::poseSelectionText() const {
    if (mTool != ctrl::ToolType_Pose || mPoseSelectionCount <= 0) {
        return QString();
    }
    return tr(
        "%n bone(s) selected. Ctrl-click toggles, Shift-click selects a range; fields edit the last selected bone.",
        "Pose bone selection", mPoseSelectionCount
    );
}

QString ToolViewModel::poseBoneFieldsTip() const {
    if (selectedBoneLocked()) {
        return tr("This bone is locked. Unlock it in the rig outliner first.");
    }
    if (selectedBoneHidden()) {
        return tr("This bone is hidden. Show it in the rig outliner first.");
    }
    if (mPoseBoneEditable) {
        return tr("Absolute local rotation at the playhead");
    }
    return tr("This bone is driven by IK; pose its target or control bone instead");
}

void ToolViewModel::setPoseIkWeightState(bool aVisible, double aValue) {
    const double value = std::max(0.0, std::min(1.0, aValue));
    if (mPoseIkWeightVisible == aVisible && mPoseIkWeight == value) {
        return;
    }
    mPoseIkWeightVisible = aVisible;
    mPoseIkWeight = value;
    emit boneListChanged();
}

void ToolViewModel::setPoseIkWeight(double aValue) {
    if (!mPoseIkWeightVisible || !boneEditingEnabled()) return;
    const double value = std::max(0.0, std::min(1.0, aValue));
    if (mPoseIkWeight == value) return;
    mPoseIkWeight = value;
    emit boneListChanged();
    emit poseBoneChannelRequested(core::SkeletonChannel_IkWeight, value);
}

void ToolViewModel::setPoseRotate(double aValue) {
    if (!mPoseBoneEditable) return;
    emit poseBoneChannelRequested(
        core::SkeletonChannel_Rotate,
        util::MathUtil::getRadianFromDegree(float(aValue))
    );
}

void ToolViewModel::setPosePositionX(double aValue) {
    if (!poseTransformEnabled()) return;
    emit poseBoneChannelRequested(core::SkeletonChannel_TranslateX, aValue);
}

void ToolViewModel::setPosePositionY(double aValue) {
    if (!poseTransformEnabled()) return;
    emit poseBoneChannelRequested(core::SkeletonChannel_TranslateY, aValue);
}

void ToolViewModel::setPoseScaleX(double aValue) {
    if (!poseTransformEnabled()) return;
    emit poseBoneChannelRequested(core::SkeletonChannel_ScaleX, aValue);
}

void ToolViewModel::setPoseScaleY(double aValue) {
    if (!poseTransformEnabled()) return;
    emit poseBoneChannelRequested(core::SkeletonChannel_ScaleY, aValue);
}

double ToolViewModel::poseRotateMin() const { return core::Constant::rotateMin(); }
double ToolViewModel::poseRotateMax() const { return core::Constant::rotateMax(); }
double ToolViewModel::poseTranslateMin() const { return core::Constant::transMin(); }
double ToolViewModel::poseTranslateMax() const { return core::Constant::transMax(); }
double ToolViewModel::poseScaleMin() const { return core::Constant::scaleMin(); }
double ToolViewModel::poseScaleMax() const { return core::Constant::scaleMax(); }

bool ToolViewModel::boneLimitVisible() const {
    return mTool == ctrl::ToolType_Bone && mBoneLimitHasBone;
}

void ToolViewModel::setBoneLimitEnabled(bool aEnabled) {
    if (!mBoneLimitHasBone || mBoneLimitEnabled == aEnabled) {
        return;
    }
    mBoneLimitEnabled = aEnabled;
    emit boneLimitChanged();
    emit boneRotateLimitRequested(mBoneLimitEnabled, mBoneLimitMin, mBoneLimitMax);
}

void ToolViewModel::setBoneLimitMin(double aValue) {
    if (!mBoneLimitHasBone) {
        return;
    }
    const double value = std::min(std::max(aValue, -double(boneLimitRange())), double(boneLimitRange()));
    const double nextMax = value > mBoneLimitMax ? value : mBoneLimitMax;
    if (value == mBoneLimitMin && nextMax == mBoneLimitMax) {
        return;
    }
    mBoneLimitMin = value;
    mBoneLimitMax = nextMax;
    emit boneLimitChanged();
    emit boneRotateLimitRequested(mBoneLimitEnabled, mBoneLimitMin, mBoneLimitMax);
}

void ToolViewModel::setBoneLimitMax(double aValue) {
    if (!mBoneLimitHasBone) {
        return;
    }
    const double value = std::min(std::max(aValue, -double(boneLimitRange())), double(boneLimitRange()));
    const double nextMin = value < mBoneLimitMin ? value : mBoneLimitMin;
    if (value == mBoneLimitMax && nextMin == mBoneLimitMin) {
        return;
    }
    mBoneLimitMax = value;
    mBoneLimitMin = nextMin;
    emit boneLimitChanged();
    emit boneRotateLimitRequested(mBoneLimitEnabled, mBoneLimitMin, mBoneLimitMax);
}

void ToolViewModel::setBoneLimitState(bool aHasBone, bool aEnabled, double aMinDeg, double aMaxDeg) {
    if (mBoneLimitHasBone == aHasBone && mBoneLimitEnabled == aEnabled
        && mBoneLimitMin == aMinDeg && mBoneLimitMax == aMaxDeg) {
        return;
    }
    mBoneLimitHasBone = aHasBone;
    mBoneLimitEnabled = aEnabled;
    mBoneLimitMin = aMinDeg;
    mBoneLimitMax = aMaxDeg;
    emit boneLimitChanged();
}

bool ToolViewModel::boneParentVisible() const {
    return mTool == ctrl::ToolType_Bone && mBoneParentHasBone;
}

void ToolViewModel::setBoneParentIndex(int aIndex) {
    if (!mBoneParentHasBone || aIndex < 0 || aIndex >= mBoneFollowIds.size()) {
        return;
    }
    if (mBoneParentIndex == aIndex) {
        return;
    }
    mBoneParentIndex = aIndex;
    emit boneParentChanged();
    emit boneParentRequested(mBoneFollowIds.at(aIndex));
}

void ToolViewModel::setBoneParentState(
    bool aHasBone, int aParentBoneId, const QVariantList& aBones
) {
    // The options are the same rig list Follow uses; a push rebuilds it so both
    // choosers name the same bones after a rename/reparent.
    QVariantList options;
    QVector<int> ids;
    QVariantMap none;
    none.insert(QStringLiteral("label"), tr("None"));
    options.append(none);
    ids.append(0);
    for (const QVariant& value : aBones) {
        const QVariantMap map = value.toMap();
        QVariantMap entry;
        entry.insert(QStringLiteral("label"), map.value(QStringLiteral("name")).toString());
        options.append(entry);
        ids.append(map.value(QStringLiteral("id")).toInt());
    }
    int index = 0;
    for (int i = 0; i < ids.size(); ++i) {
        if (ids.at(i) == aParentBoneId) {
            index = i;
            break;
        }
    }
    const bool changed = mBoneParentHasBone != aHasBone || mBoneParentIndex != index
        || mBoneFollowOptions != options;
    mBoneFollowOptions = options;
    mBoneFollowIds = ids;
    mBoneParentHasBone = aHasBone;
    mBoneParentIndex = index;
    if (changed) {
        emit boneParentChanged();
        emit boneFollowChanged();
    }
}

bool ToolViewModel::boneFollowVisible() const {
    return mTool == ctrl::ToolType_Bone && mBoneFollowHasBone;
}

void ToolViewModel::setBoneFollowIndex(int aIndex) {
    if (!mBoneFollowHasBone) {
        return;
    }
    if (aIndex < 0 || aIndex >= mBoneFollowIds.size()) {
        return;
    }
    if (mBoneFollowIndex == aIndex) {
        return;
    }
    mBoneFollowIndex = aIndex;
    emit boneFollowChanged();
    emit boneCopyRotationRequested(
        mBoneFollowIds.at(aIndex), mBoneFollowWeight, mBoneFollowOffset
    );
}

void ToolViewModel::setBoneFollowWeight(double aValue) {
    if (!mBoneFollowHasBone) {
        return;
    }
    const double value = std::min(std::max(aValue, 0.0), 1.0);
    if (value == mBoneFollowWeight) {
        return;
    }
    mBoneFollowWeight = value;
    emit boneFollowChanged();
    emit boneCopyRotationRequested(
        mBoneFollowIds.value(mBoneFollowIndex, 0), mBoneFollowWeight, mBoneFollowOffset
    );
}

void ToolViewModel::setBoneFollowOffset(double aValue) {
    if (!mBoneFollowHasBone) {
        return;
    }
    const double value = std::min(std::max(aValue, -double(boneLimitRange())), double(boneLimitRange()));
    if (value == mBoneFollowOffset) {
        return;
    }
    mBoneFollowOffset = value;
    emit boneFollowChanged();
    emit boneCopyRotationRequested(
        mBoneFollowIds.value(mBoneFollowIndex, 0), mBoneFollowWeight, mBoneFollowOffset
    );
}

void ToolViewModel::setBoneCopyState(
    bool aHasBone, int aTargetBoneId, double aWeight, double aOffsetDeg,
    const QVariantList& aBones
) {
    QVariantList options;
    QVector<int> ids;
    // "None" is the model's own row, so the host sends only real bones. The combo
    // reads `label`, so every entry is a map, never a bare string.
    QVariantMap none;
    none.insert(QStringLiteral("label"), tr("None"));
    options.append(none);
    ids.append(0);
    for (const QVariant& value : aBones) {
        const QVariantMap map = value.toMap();
        QVariantMap entry;
        entry.insert(QStringLiteral("label"), map.value(QStringLiteral("name")).toString());
        options.append(entry);
        ids.append(map.value(QStringLiteral("id")).toInt());
    }

    int index = 0;
    for (int i = 0; i < ids.size(); ++i) {
        if (ids.at(i) == aTargetBoneId) {
            index = i;
            break;
        }
    }

    const bool changed = mBoneFollowHasBone != aHasBone
        || mBoneFollowIndex != index
        || mBoneFollowWeight != aWeight
        || mBoneFollowOffset != aOffsetDeg
        || mBoneFollowOptions != options;
    mBoneFollowHasBone = aHasBone;
    mBoneFollowOptions = options;
    mBoneFollowIds = ids;
    mBoneFollowIndex = index;
    mBoneFollowWeight = std::min(std::max(aWeight, 0.0), 1.0);
    mBoneFollowOffset = aOffsetDeg;
    if (changed) {
        emit boneFollowChanged();
    }
}

void ToolViewModel::setBoneIkState(bool aHasBone, int aTargetBoneId, const QVariantList& aBones) {
    QVariantList options;
    QVector<int> ids;
    QVariantMap none;
    none.insert(QStringLiteral("label"), tr("None"));
    options.append(none);
    ids.append(0);
    for (const QVariant& value : aBones) {
        const QVariantMap map = value.toMap();
        QVariantMap entry;
        entry.insert(QStringLiteral("label"), map.value(QStringLiteral("name")).toString());
        options.append(entry);
        ids.append(map.value(QStringLiteral("id")).toInt());
    }
    int index = 0;
    for (int i = 0; i < ids.size(); ++i) {
        if (ids.at(i) == aTargetBoneId) {
            index = i;
            break;
        }
    }
    const bool changed = mBoneIkTargetVisible != aHasBone
        || mBoneIkTargetIndex != index || mBoneIkTargetOptions != options;
    mBoneIkTargetVisible = aHasBone;
    mBoneIkTargetOptions = options;
    mBoneIkTargetIds = ids;
    mBoneIkTargetIndex = index;
    if (changed) {
        emit boneIkTargetChanged();
    }
}

void ToolViewModel::setBoneIkTargetIndex(int aIndex) {
    if (!mBoneIkTargetVisible) {
        return;
    }
    const int index = aIndex >= 0 && aIndex < mBoneIkTargetIds.size() ? aIndex : 0;
    if (index == mBoneIkTargetIndex) {
        return;
    }
    mBoneIkTargetIndex = index;
    emit boneIkTargetChanged();
    emit boneIkTargetRequested(mBoneIkTargetIds.at(index));
}

void ToolViewModel::setBoneIkPoleState(
    bool aHasConstraint, int aTargetBoneId, const QVariantList& aBones
) {
    QVariantList options;
    QVector<int> ids;
    QVariantMap none;
    none.insert(QStringLiteral("label"), tr("None"));
    options.append(none);
    ids.append(0);
    for (const QVariant& value : aBones) {
        const QVariantMap map = value.toMap();
        QVariantMap entry;
        entry.insert(QStringLiteral("label"), map.value(QStringLiteral("name")).toString());
        options.append(entry);
        ids.append(map.value(QStringLiteral("id")).toInt());
    }
    int index = 0;
    for (int i = 0; i < ids.size(); ++i) {
        if (ids.at(i) == aTargetBoneId) {
            index = i;
            break;
        }
    }
    const bool changed = mBoneIkPoleVisible != aHasConstraint
        || mBoneIkPoleIndex != index || mBoneIkPoleOptions != options;
    mBoneIkPoleVisible = aHasConstraint;
    mBoneIkPoleOptions = options;
    mBoneIkPoleIds = ids;
    mBoneIkPoleIndex = index;
    if (changed) {
        emit boneIkPoleChanged();
    }
}

void ToolViewModel::setBoneIkPoleIndex(int aIndex) {
    if (!mBoneIkPoleVisible) {
        return;
    }
    const int index = aIndex >= 0 && aIndex < mBoneIkPoleIds.size() ? aIndex : 0;
    if (index == mBoneIkPoleIndex) {
        return;
    }
    mBoneIkPoleIndex = index;
    emit boneIkPoleChanged();
    emit boneIkPoleRequested(mBoneIkPoleIds.at(index));
}

QVariantList ToolViewModel::rigVariantNames() const {
    QVariantList out;
    for (const QString& name : mRigVariantNames) {
        QVariantMap entry;
        entry.insert(QStringLiteral("label"), name);
        out.append(entry);
    }
    return out;
}

QString ToolViewModel::rigVariantName() const {
    return mRigVariantIndex >= 0 && mRigVariantIndex < mRigVariantNames.size()
        ? mRigVariantNames.at(mRigVariantIndex)
        : QString();
}

void ToolViewModel::setRigVariantIndex(int aIndex) {
    const int index = aIndex >= 0 && aIndex < mRigVariantNames.size() ? aIndex : -1;
    if (index < 0 || mRigVariantIndex == index) {
        return;
    }
    mRigVariantIndex = index;
    emit rigVariantsChanged();
    emit rigVariantSelectRequested(index);
}

void ToolViewModel::setRigVariants(const QStringList& aNames, int aIndex, bool aEditing) {
    const int index = aIndex >= 0 && aIndex < aNames.size() ? aIndex : -1;
    const bool changed = mRigVariantNames != aNames || mRigVariantIndex != index
        || mRigVariantsVisible != !aNames.isEmpty() || mRigVariantEditing != aEditing;
    mRigVariantNames = aNames;
    mRigVariantIndex = index;
    mRigVariantsVisible = !aNames.isEmpty();
    mRigVariantEditing = aEditing;
    if (changed) {
        emit rigVariantsChanged();
    }
}

void ToolViewModel::duplicateRigVariant() {
    if (mRigVariantEditing) {
        emit rigVariantDuplicateRequested();
    }
}

void ToolViewModel::removeRigVariant() {
    if (mRigVariantEditing && mRigVariantIndex > 0) {
        emit rigVariantRemoveRequested();
    }
}

void ToolViewModel::commitRigVariantName(const QString& aName) {
    if (mRigVariantEditing && !aName.trimmed().isEmpty() && aName.trimmed() != rigVariantName()) {
        emit rigVariantRenameRequested(aName);
    }
}

void ToolViewModel::keyRigVariant() {
    if (!mRigVariantEditing && mRigVariantIndex >= 0) {
        emit rigVariantKeyRequested(mRigVariantIndex);
    }
}

QVariantList ToolViewModel::posePresetNames() const {
    QVariantList out;
    for (const QString& name : mPosePresetNames) {
        QVariantMap entry;
        entry.insert(QStringLiteral("label"), name);
        out.append(entry);
    }
    return out;
}

void ToolViewModel::setBoneSocketState(bool aHasBone, bool aHasSelection) {
    const bool visible = aHasBone && aHasSelection;
    if (mBoneSocketVisible == visible) {
        return;
    }
    mBoneSocketVisible = visible;
    emit boneSocketChanged();
}

void ToolViewModel::socketSelection() {
    if (mBoneSocketVisible) {
        emit boneSocketRequested();
    }
}

void ToolViewModel::setBoneDuplicateState(bool aVisible) {
    if (mBoneDuplicateVisible == aVisible) {
        return;
    }
    mBoneDuplicateVisible = aVisible;
    emit boneDuplicateChanged();
}

void ToolViewModel::duplicateBone() {
    if (mBoneDuplicateVisible) {
        emit boneDuplicateRequested();
    }
}

void ToolViewModel::setPosePresetIndex(int aIndex) {
    const int index = aIndex >= 0 && aIndex < mPosePresetNames.size() ? aIndex : -1;
    if (mPosePresetIndex == index) {
        return;
    }
    mPosePresetIndex = index;
    emit posePresetsChanged();
}

void ToolViewModel::setPosePresets(const QStringList& aNames, bool aVisible) {
    const QString selected = mPosePresetIndex >= 0 && mPosePresetIndex < mPosePresetNames.size()
        ? mPosePresetNames.at(mPosePresetIndex) : QString();
    const bool changed = mPosePresetNames != aNames || mPosePresetsVisible != aVisible
        || mPosePresetIndex != aNames.indexOf(selected);
    mPosePresetNames = aNames;
    mPosePresetsVisible = aVisible;
    mPosePresetIndex = selected.isEmpty() ? -1 : aNames.indexOf(selected);
    if (changed) {
        emit posePresetsChanged();
        emit stateChanged();
    }
}

void ToolViewModel::setPoseClipboardState(bool aCanCopy, bool aCanPaste) {
    if (mCanCopyPose == aCanCopy && mCanPastePose == aCanPaste) {
        return;
    }
    mCanCopyPose = aCanCopy;
    mCanPastePose = aCanPaste;
    emit boneListChanged();
}

void ToolViewModel::applyPosePreset() {
    if (mPosePresetIndex >= 0) {
        emit posePresetApplyRequested(mPosePresetIndex);
    }
}

void ToolViewModel::savePosePreset(const QString& aName) {
    emit posePresetSaveRequested(aName);
}

void ToolViewModel::updatePosePreset() {
    if (mPosePresetIndex >= 0) {
        emit posePresetUpdateRequested(mPosePresetIndex);
    }
}

void ToolViewModel::keyWholePose() { emit poseKeyWholeRequested(); }

void ToolViewModel::resetPose() { emit poseResetRequested(); }

void ToolViewModel::copyPose() { emit poseCopyRequested(); }

void ToolViewModel::pastePose() { emit posePasteRequested(); }

void ToolViewModel::deletePosePreset() {
    if (mPosePresetIndex >= 0) {
        emit posePresetDeleteRequested(mPosePresetIndex);
    }
}

void ToolViewModel::selectBone(int aBoneId, bool aAdditive) {
    emit boneSelectRequested(aBoneId, aAdditive);
}

void ToolViewModel::selectBoneRange(int aBoneId, bool aAdditive) {
    emit boneSelectRangeRequested(aBoneId, aAdditive);
}

void ToolViewModel::selectRigIssue(int aBoneId) { emit rigIssueSelected(aBoneId); }

void ToolViewModel::commitBoneName(const QString& aName) { emit boneRenameRequested(aName); }

double ToolViewModel::envelopeValue() const { return double(mBone.envelopeValue); }

void ToolViewModel::setEnvelopeValue(double aValue) {
    const float clamped = float(std::min(std::max(aValue, double(envelopeValueMin())),
                                         double(envelopeValueMax())));
    if (std::abs(mBone.envelopeValue - clamped) < 1.0e-6f) {
        return;
    }
    mBone.envelopeValue = clamped;
    emit changed();
}

int ToolViewModel::envelopeValueMin() const { return 0; }

int ToolViewModel::envelopeValueMax() const { return 1000; }

bool ToolViewModel::weightHeatmap() const { return mBone.showWeightHeatmap; }

void ToolViewModel::setWeightHeatmap(bool aValue) {
    if (mBone.showWeightHeatmap == aValue)
        return;
    mBone.showWeightHeatmap = aValue;
    emit changed();
}

bool ToolViewModel::constraintsToggleVisible() const {
    return mTool == ctrl::ToolType_Bone || mTool == ctrl::ToolType_Pose;
}

bool ToolViewModel::showConstraints() const {
    if (mTool == ctrl::ToolType_Bone) {
        return mBone.showConstraints;
    }
    if (mTool == ctrl::ToolType_Pose) {
        return mPose.showConstraints;
    }
    return true;
}

void ToolViewModel::setShowConstraints(bool aValue) {
    if (mTool == ctrl::ToolType_Bone) {
        if (mBone.showConstraints == aValue) {
            return;
        }
        mBone.showConstraints = aValue;
    } else if (mTool == ctrl::ToolType_Pose) {
        if (mPose.showConstraints == aValue) {
            return;
        }
        mPose.showConstraints = aValue;
    } else {
        return;
    }
    emit changed();
}

void ToolViewModel::setOnionSkin(bool aValue) {
    if (mPose.onionSkin == aValue) {
        return;
    }
    mPose.onionSkin = aValue;
    emit changed();
}

void ToolViewModel::setOnionSkinBefore(int aValue) {
    const int clamped = std::max(0, std::min(5, aValue));
    if (mPose.onionSkinBefore == clamped) {
        return;
    }
    mPose.onionSkinBefore = clamped;
    emit changed();
}

void ToolViewModel::setOnionSkinAfter(int aValue) {
    const int clamped = std::max(0, std::min(5, aValue));
    if (mPose.onionSkinAfter == clamped) {
        return;
    }
    mPose.onionSkinAfter = clamped;
    emit changed();
}

//-------------------------------------------------------------------------------------------------
// Paint weights
//-------------------------------------------------------------------------------------------------
namespace {
bool sameWeightsState(const ctrl::bone::WeightState& aLhs, const ctrl::bone::WeightState& aRhs) {
    return aLhs.kind == aRhs.kind && aLhs.boneIndex == aRhs.boneIndex
        && aLhs.bakedNodes == aRhs.bakedNodes && aLhs.liveNodes == aRhs.liveNodes
        && aLhs.bakedVertices == aRhs.bakedVertices && aLhs.meshMismatch == aRhs.meshMismatch
        && aLhs.scoped == aRhs.scoped && aLhs.outsideNodes == aRhs.outsideNodes
        && aLhs.hasAuthoredData == aRhs.hasAuthoredData && aLhs.error == aRhs.error;
}
} // namespace

void ToolViewModel::setWeightsState(const ctrl::bone::WeightState& aState) {
    if (sameWeightsState(mWeights, aState))
        return;
    mWeights = aState;
    emit weightsChanged();
}

bool ToolViewModel::weightsStateVisible() const {
    return mTool == ctrl::ToolType_Bone && mBone.mode == ctrl::BoneEditMode_PaintWeights;
}

bool ToolViewModel::weightsActionsVisible() const {
    return weightsStateVisible() && mWeights.kind != ctrl::bone::WeightState::Kind_None
        && mWeights.kind != ctrl::bone::WeightState::Kind_SelectBone
        && mWeights.kind != ctrl::bone::WeightState::Kind_NoTargets
        && mWeights.kind != ctrl::bone::WeightState::Kind_OutsideSelection;
}

QString ToolViewModel::weightsStateText() const {
    using Kind = ctrl::bone::WeightState::Kind;
    switch (mWeights.kind) {
    case Kind::Kind_None: return tr("No bone key");
    case Kind::Kind_SelectBone: return tr("Select a bone");
    case Kind::Kind_NoTargets: return tr("No mesh here");
    case Kind::Kind_OutsideSelection: return tr("Not in this rig");
    case Kind::Kind_Envelope: return tr("Envelope");
    // ONE WORD. The count is a diagnostic, not a state: it lives in the state
    // tooltip, where a reader who wants the number can find it, and never in the
    // row ("Baked · 622" made the number the state and left its unit to guess).
    case Kind::Kind_Baked: return tr("Baked");
    case Kind::Kind_Mixed: return tr("Partly baked");
    }
    return QString();
}

QString ToolViewModel::weightsStateRole() const {
    using Kind = ctrl::bone::WeightState::Kind;
    switch (mWeights.kind) {
    case Kind::Kind_None: return QStringLiteral("none");
    case Kind::Kind_SelectBone: return QStringLiteral("select");
    case Kind::Kind_NoTargets: return QStringLiteral("no-targets");
    case Kind::Kind_OutsideSelection: return QStringLiteral("outside");
    case Kind::Kind_Envelope: return QStringLiteral("envelope");
    case Kind::Kind_Baked: return QStringLiteral("baked");
    case Kind::Kind_Mixed: return QStringLiteral("mixed");
    }
    return QString();
}

QString ToolViewModel::weightsStateTip() const {
    using Kind = ctrl::bone::WeightState::Kind;
    switch (mWeights.kind) {
    case Kind::Kind_None:
        return tr("Create a bone key at this frame to paint weights.");
    case Kind::Kind_SelectBone:
        return tr("Right-click a bone to target it. Left is always the stroke.");
    case Kind::Kind_NoTargets:
        return tr("No layer this key skins has a mesh at this frame.");
    case Kind::Kind_OutsideSelection:
        return tr("The selected layers are not skinned by this bone key. Select a layer this rig paints, or the rig owner for all of them.");
    case Kind::Kind_Envelope:
        return mWeights.scoped
            ? tr("The selected layers use this bone's live envelope. The first stroke bakes it once, then the brush edits the result.")
            : tr("This bone's weights are live. The first stroke bakes its envelope once, then the brush edits the result.");
    case Kind::Kind_Baked:
        return (mWeights.scoped
                    ? tr("The selected layers' field is authored (%1). Rebake replaces it from the envelope.")
                    : tr("The field is authored (%1). Rebake replaces it from the envelope."))
            .arg(authoredVertexCountText());
    case Kind::Kind_Mixed:
        return mWeights.scoped
            ? tr("%n selected layer(s) still use the live envelope; the brush paints the baked ones.", "", mWeights.liveNodes)
            : tr("%n layer(s) still use the live envelope; the brush paints the baked ones.", "", mWeights.liveNodes);
    }
    return QString();
}

QString ToolViewModel::authoredVertexCountText() const {
    // `%n` is the Qt numerus form; the English catalog supplies "vertex"/"vertices".
    return tr("%n vertex(s)", "", mWeights.bakedVertices);
}

bool ToolViewModel::weightsMeshWarningVisible() const {
    return weightsStateVisible() && mWeights.meshMismatch;
}

QString ToolViewModel::weightsError() const {
    if (!weightsStateVisible()) {
        return QString();
    }
    if (!mWeights.error.isEmpty()) {
        return mWeights.error;
    }
    // A partial out-of-rig selection is not a refusal: the in-rig layers are
    // still painted, and silently dropping the rest would be the surprise.
    if (mWeights.kind != ctrl::bone::WeightState::Kind_OutsideSelection
        && mWeights.outsideNodes > 0) {
        return tr(
                   "%n selected layer(s) are outside this bone's rig and are not edited.", "",
                   mWeights.outsideNodes
        );
    }
    return QString();
}

bool ToolViewModel::weightsBakeVisible() const {
    using Kind = ctrl::bone::WeightState::Kind;
    return weightsActionsVisible()
        && (mWeights.kind == Kind::Kind_Envelope || mWeights.kind == Kind::Kind_Mixed);
}

bool ToolViewModel::weightsBakeEnabled() const { return weightsBakeVisible() && mWeights.canBake(); }

bool ToolViewModel::weightsRebakeVisible() const {
    using Kind = ctrl::bone::WeightState::Kind;
    return weightsActionsVisible()
        && (mWeights.kind == Kind::Kind_Baked || mWeights.kind == Kind::Kind_Mixed);
}

bool ToolViewModel::weightsRebakeEnabled() const {
    return weightsRebakeVisible() && mWeights.canRebake();
}

bool ToolViewModel::weightsRevertVisible() const { return weightsRebakeVisible(); }

bool ToolViewModel::weightsRevertEnabled() const {
    return weightsRebakeVisible() && mWeights.canRevert();
}

bool ToolViewModel::weightsClearVisible() const { return weightsRebakeVisible(); }

bool ToolViewModel::weightsClearEnabled() const {
    return weightsRebakeVisible() && mWeights.canClear();
}

bool ToolViewModel::weightsPruneVisible() const {
    // The menu that holds the maintenance verbs is visible while any authored
    // field exists on the owner, not only while the selected bone is baked.
    return weightsActionsVisible() && mWeights.canPrune();
}

bool ToolViewModel::weightsPruneEnabled() const {
    return weightsPruneVisible();
}

bool ToolViewModel::weightsPaintEnabled() const {
    // Painting is available on a live bone too: its first stroke bakes the
    // envelope and paints (see brushEnabled and PaintWeightsMode).
    return weightsStateVisible()
        && (mWeights.canPaint() || mWeights.kind == ctrl::bone::WeightState::Kind_Envelope);
}

bool ToolViewModel::brushEnabled() const {
    if (mTool != ctrl::ToolType_Bone || mBone.mode != ctrl::BoneEditMode_PaintWeights) {
        return true;
    }
    // AN ENVELOPE BONE IS PAINTABLE TOO: its first stroke bakes the envelope and
    // paints (PaintWeightsMode::prepareTargets), the behavior Blender and 3ds Max
    // show. Disabling the rows made the reported "automatic bake" impossible and
    // left Bake as a separate precondition the user had to discover.
    if (mWeights.kind == ctrl::bone::WeightState::Kind_Envelope) {
        return true;
    }
    return mWeights.canPaint();
}

QVariantList ToolViewModel::weightModes() const {
    QVariantList out;
    const char* labels[ctrl::WeightPaintMode_TERM] = {QT_TRANSLATE_NOOP("gui::ToolViewModel", "Add"),
                                                      QT_TRANSLATE_NOOP("gui::ToolViewModel", "Subtract"),
                                                      QT_TRANSLATE_NOOP("gui::ToolViewModel", "Replace")};
    for (int i = 0; i < ctrl::WeightPaintMode_TERM; ++i) {
        QVariantMap map;
        map.insert(QStringLiteral("label"), tr(labels[i]));
        map.insert(QStringLiteral("value"), i);
        out.append(map);
    }
    return out;
}

int ToolViewModel::weightPaintMode() const { return int(mBone.weightMode); }

void ToolViewModel::setWeightPaintMode(int aMode) {
    if (aMode < 0 || aMode >= ctrl::WeightPaintMode_TERM || mBone.weightMode == ctrl::WeightPaintMode(aMode)) {
        return;
    }
    mBone.weightMode = ctrl::WeightPaintMode(aMode);
    emit changed();
}

void ToolViewModel::requestWeightsAction(int aAction) {
    switch (WeightAction(aAction)) {
    case WeightAction_Bake:
        if (!weightsBakeEnabled()) return;
        break;
    case WeightAction_Rebake:
        if (!weightsRebakeEnabled()) return;
        break;
    case WeightAction_Revert:
        if (!weightsRevertEnabled()) return;
        break;
    case WeightAction_Clear:
        if (!weightsClearEnabled()) return;
        break;
    case WeightAction_Prune:
        if (!weightsPruneEnabled()) return;
        break;
    default:
        return;
    }
    emit weightsActionRequested(aAction);
}

bool ToolViewModel::srtCreateVisible() const {
    return mTool == ctrl::ToolType_SRT && mSRT.mode == 0;
}

bool ToolViewModel::srtCentroidVisible() const {
    return mTool == ctrl::ToolType_SRT && mSRT.mode == 1 && !mSRTGroup;
}

QString ToolViewModel::srtGroupStatus() const {
    return QCoreApplication::translate(
        "gui::tool::SRTPanel", "Multiple layers selected; Alt-drag the pivot"
    );
}

QString ToolViewModel::srtGroupRestrictionTip() const {
    return QCoreApplication::translate(
        "gui::tool::SRTPanel", "Move Centroid is available for a single layer only."
    );
}

void ToolViewModel::setSRTGroupMode(bool aGroup) {
    if (mSRTGroup == aGroup) {
        return;
    }
    mSRTGroup = aGroup;
    bool modeChangedNow = false;
    if (aGroup && mTool == ctrl::ToolType_SRT && mSRT.mode != 0) {
        mSRT.mode = 0;
        modeChangedNow = true;
    }
    emit stateChanged();
    if (modeChangedNow) {
        emit modeChanged();
        emit changed();
    }
}

void ToolViewModel::setSRTAutoKey(bool aValue) {
    mSRT.autoKey = aValue;
}

bool ToolViewModel::maskPickersVisible() const { return mTool == ctrl::ToolType_Mask; }

// WHICH TOOLS ACTUALLY READ Opacity - measured by grepping BrushParam::opacity's
// consumers in ctrl, because a row that changes nothing is worse than a missing row:
//   * MaskEditor.cpp:319 multiplies the stamp's amount by brush.opacity, so the mask
//     brush honours it and the row was WRONGLY HIDDEN (the reported "why is there no
//     opacity?" - the knob works, the panel did not offer it);
//   * nothing in ctrl/ffd reads it (a displacement has no per-stroke cap to blend, as
//     FFDParam's own comment says), so the mesh brush hides it;
//   * nothing in ctrl/bone or ctrl/pose reads it either - the influence and pose brushes
//     use `stamp.amount` alone. Their rows are therefore GONE too: they were shown before
//     this round and did nothing. Teaching those two targets to honour a cap is a change
//     to their painting behaviour, not to this panel.
bool ToolViewModel::opacityVisible() const { return mTool == ctrl::ToolType_Mask; }

//-------------------------------------------------------------------------------------------------
// SRT
//-------------------------------------------------------------------------------------------------
void ToolViewModel::setNecessarilyMove(bool aValue) {
    if (mSRT.necessarilyMove == aValue)
        return;
    mSRT.necessarilyMove = aValue;
    emit changed();
}

void ToolViewModel::setNecessarilyRotate(bool aValue) {
    if (mSRT.necessarilyRotate == aValue)
        return;
    mSRT.necessarilyRotate = aValue;
    emit changed();
}

void ToolViewModel::setNecessarilyScale(bool aValue) {
    if (mSRT.necessarilyScale == aValue)
        return;
    mSRT.necessarilyScale = aValue;
    emit changed();
}

void ToolViewModel::setAdjustPosition(bool aValue) {
    if (mSRT.adjustPosition == aValue)
        return;
    mSRT.adjustPosition = aValue;
    emit changed();
}

//-------------------------------------------------------------------------------------------------
// FFD / Pose
//-------------------------------------------------------------------------------------------------
void ToolViewModel::setBlur(double aValue) {
    const float value = float(std::min(std::max(aValue, 0.0), 1.0));
    if (mFFD.blur == value)
        return;
    mFFD.blur = value;
    emit changed();
}

bool ToolViewModel::ffdEditPointsVisible() const {
    return mTool == ctrl::ToolType_FFD && mFFD.type == ctrl::FFDParam::Type_Drag;
}

void ToolViewModel::setFFDFalloff(bool aValue) {
    if (mFFD.falloff == aValue)
        return;
    mFFD.falloff = aValue;
    emit changed();
    emit stateChanged();
}

void ToolViewModel::setFFDFalloffRadius(double aValue) {
    const float value = float(std::min(std::max(aValue, ffdFalloffRadiusMin()), ffdFalloffRadiusMax()));
    if (mFFD.falloffRadius == value)
        return;
    mFFD.falloffRadius = value;
    emit changed();
}

void ToolViewModel::setFFDFalloffHardness(double aValue) {
    const float value = float(std::min(std::max(aValue, 0.0), 1.0));
    if (mFFD.falloffHardness == value)
        return;
    mFFD.falloffHardness = value;
    emit changed();
}

void ToolViewModel::setFFDSelectionShape(int aShape) {
    const ctrl::FFDParam::SelectionShape shape =
        aShape == int(ctrl::FFDParam::Selection_Lasso) ? ctrl::FFDParam::Selection_Lasso
                                                       : ctrl::FFDParam::Selection_Box;
    if (mFFD.selectionShape == shape)
        return;
    mFFD.selectionShape = shape;
    emit changed();
}

QVariantList ToolViewModel::ffdSelectionShapes() const {
    QVariantList out;
    for (int i = 0; i < 2; ++i) {
        QVariantMap map;
        map.insert(QStringLiteral("label"),
                   i == int(ctrl::FFDParam::Selection_Lasso) ? tr("Lasso") : tr("Box"));
        map.insert(QStringLiteral("value"), i);
        out.append(map);
    }
    return out;
}

QString ToolViewModel::ffdTargetText() const {
    if (!mFFDView.ready || mFFDView.targetCount <= 0)
        return QString();
    const int count = mFFDView.targetCount;
    if (count == 1) {
        QString text = tr("Target: %1").arg(mFFDView.targetName);
        if (mFFDView.skippedCount > 0)
            text = tr("Target: %1 (%2 skipped)").arg(mFFDView.targetName).arg(mFFDView.skippedCount);
        return text;
    }
    if (mFFDView.skippedCount > 0)
        return tr("Target: %1 layers (%2 skipped)").arg(count).arg(mFFDView.skippedCount);
    return tr("Target: %1 layers").arg(count);
}

QString ToolViewModel::ffdEmptyText() const {
    if (mFFDView.ready)
        return QString();
    return mFFDView.hasTreeSelection
        ? tr("The selected layers have no deformable artwork.")
        : tr("Select a layer with artwork to deform.");
}

QString ToolViewModel::ffdKeyText() const {
    if (!mFFDView.ready)
        return QString();
    return mFFDView.editingKey
        ? tr("Editing FFD key at frame %1").arg(mFFDView.frame)
        : tr("Drag creates an FFD key at frame %1").arg(mFFDView.frame);
}

QString ToolViewModel::ffdKeyTip() const {
    if (!mFFDView.ready)
        return QString();
    if (mFFDView.editingKey)
        return tr("FFD edits are stored in a whole-deformation key at the playhead.");
    return tr("FFD edits are stored in a whole-deformation key at the playhead. With no key at this frame, the new key starts from the shape shown now.");
}

QString ToolViewModel::ffdSelectionText() const {
    if (mFFDView.selectedPoints == 1)
        return tr("1 point selected");
    return tr("%1 points selected").arg(mFFDView.selectedPoints);
}

int ToolViewModel::ffdSpacingMin() const { return core::Constant::imageCellSizeMin(); }
int ToolViewModel::ffdSpacingMax() const { return core::Constant::imageCellSizeMax(); }

QString ToolViewModel::ffdCustomMeshText() const {
    if (!mFFDView.activeIsCustomMesh)
        return QString();
    return tr("Custom mesh (%1 points)").arg(mFFDView.customMeshPoints);
}

namespace {
bool sameFFDViewState(const ctrl::FFDViewState& a, const ctrl::FFDViewState& b) {
    return a.hasTreeSelection == b.hasTreeSelection && a.ready == b.ready
        && a.targetCount == b.targetCount && a.skippedCount == b.skippedCount
        && a.targetName == b.targetName && a.activeTargetName == b.activeTargetName
        && a.frame == b.frame && a.editingKey == b.editingKey
        && a.selectedPoints == b.selectedPoints && a.canResetSelected == b.canResetSelected
        && a.canResetDeformation == b.canResetDeformation
        && a.activeIsImageGrid == b.activeIsImageGrid && a.imageSpacing == b.imageSpacing
        && a.activeIsCustomMesh == b.activeIsCustomMesh
        && a.customMeshPoints == b.customMeshPoints;
}
} // namespace

void ToolViewModel::setFFDState(const ctrl::FFDViewState& aState) {
    if (sameFFDViewState(mFFDView, aState))
        return;
    const bool oldReady = mFFDView.ready;
    const bool oldSpacing = ffdSpacingVisible();
    const bool oldCustom = ffdCustomMeshVisible();
    mFFDView = aState;
    if (oldReady != mFFDView.ready || oldSpacing != ffdSpacingVisible()
        || oldCustom != ffdCustomMeshVisible()) {
        emit stateChanged();
    }
    emit ffdStateChanged();
}

void ToolViewModel::requestFFDResetSelected() {
    if (mTool == ctrl::ToolType_FFD && mFFD.type == ctrl::FFDParam::Type_Drag
        && mFFDView.ready && mFFDView.canResetSelected)
        emit ffdResetSelectedRequested();
}

void ToolViewModel::requestFFDResetDeformation() {
    if (mTool == ctrl::ToolType_FFD && mFFD.type == ctrl::FFDParam::Type_Drag
        && mFFDView.ready && mFFDView.canResetDeformation)
        emit ffdResetDeformationRequested();
}

void ToolViewModel::requestFFDSelectAll() {
    if (mTool == ctrl::ToolType_FFD && mFFD.type == ctrl::FFDParam::Type_Drag && mFFDView.ready)
        emit ffdSelectAllRequested();
}

void ToolViewModel::requestFFDClearSelection() {
    if (mTool == ctrl::ToolType_FFD && mFFD.type == ctrl::FFDParam::Type_Drag
        && mFFDView.ready && mFFDView.selectedPoints > 0)
        emit ffdClearSelectionRequested();
}

void ToolViewModel::requestFFDSpacing(int aSpacing) {
    if (mTool != ctrl::ToolType_FFD || mFFD.type != ctrl::FFDParam::Type_Drag
        || !mFFDView.ready || !mFFDView.activeIsImageGrid)
        return;
    const int clamped = std::max(ffdSpacingMin(), std::min(ffdSpacingMax(), aSpacing));
    if (clamped == mFFDView.imageSpacing)
        return;
    emit ffdSpacingRequested(clamped);
}

void ToolViewModel::setWeight(double aValue) {
    const float value = float(std::min(std::max(aValue, 0.0), 1.0));
    if (mPose.diWeight == value)
        return;
    mPose.diWeight = value;
    emit changed();
}

//-------------------------------------------------------------------------------------------------
// Mask
//-------------------------------------------------------------------------------------------------
QVariantList ToolViewModel::maskFields() const {
    QVariantList out;
    for (int i = 0; i < mMaskFieldEntries.size(); ++i) {
        const MaskField& field = mMaskFieldEntries.at(i);
        QVariantMap map;
        map.insert(QStringLiteral("label"), field.label);
        map.insert(QStringLiteral("value"), i);
        out.append(map);
    }
    return out;
}

int ToolViewModel::maskFieldIndex() const {
    return findMaskField(mMask.kind, mMask.lane, mMask.channel);
}

int ToolViewModel::findMaskField(ctrl::MaskTargetKind aKind, core::TimeKeyType aLane,
                                 core::FilterMaskChannel aChannel) const {
    for (int i = 0; i < mMaskFieldEntries.size(); ++i) {
        const MaskField& field = mMaskFieldEntries.at(i);
        if (field.kind != aKind)
            continue;
        if (aKind == ctrl::MaskTargetKind_LayerMask || (field.lane == aLane && field.channel == aChannel))
            return i;
    }
    return -1;
}

QString ToolViewModel::maskFieldLabel() const {
    const int index = maskFieldIndex();
    return (0 <= index && index < mMaskFieldEntries.size()) ? mMaskFieldEntries.at(index).label
                                                           : QString();
}

QString ToolViewModel::maskEmptyText() const {
    if (!maskPaintable() && mMaskEmptyText.isEmpty() && !mMaskFieldEntries.isEmpty())
        return tr("Choose a paint target.");
    return mMaskEmptyText;
}

void ToolViewModel::setMaskField(int aIndex) {
    if (aIndex < 0 || aIndex >= mMaskFieldEntries.size() || aIndex == maskFieldIndex())
        return;
    if (!writeMaskTarget(mMaskFieldEntries.at(aIndex)))
        return;
    emit maskChanged();
    emit changed();
}

bool ToolViewModel::writeMaskTarget(const MaskField& aField) {
    const ctrl::MaskTargetKind oldKind = mMask.kind;
    const core::TimeKeyType oldLane = mMask.lane;
    const core::FilterMaskChannel oldChannel = mMask.channel;

    // The preference is the last EFFECTIVE target: whatever the brush writes is what
    // comes back when a later document offers it again. It is written even when the
    // triple does not move, so a list refresh cannot leave the two disagreeing.
    mMaskRemembered = aField;

    if (aField.kind == ctrl::MaskTargetKind_LayerMask) {
        // setKind FIRST: coming back from the matte, the kind change is what makes the
        // next stroke read a filter input at all. A matte has no lane (the kind is its
        // address), so the lane is cleared rather than left naming an unrelated filter.
        mMask.setKind(ctrl::MaskTargetKind_LayerMask);
        mMask.lane = core::TimeKeyType_TERM;
    } else {
        mMask.setKind(ctrl::MaskTargetKind_FilterInput);
        mMask.lane = aField.lane;
        // The channel seeds the useful value for its own mask (amount -> 0, offset -> 1).
        mMask.setChannel(aField.channel);
    }
    return oldKind != mMask.kind || oldLane != mMask.lane || oldChannel != mMask.channel;
}

bool ToolViewModel::reconcileMaskTarget() {
    if (mMaskFieldEntries.isEmpty()) {
        if (!mMask.hasTarget())
            return false;
        // NO TARGET, NOT A STALE ONE. The panel explains why nothing can be painted;
        // the editor must agree, or a stroke would write the lane the previous
        // document/selection offered. The remembered field stays for the next offer.
        mMask.clearTarget();
        return true;
    }

    if (maskFieldIndex() >= 0)
        return false; // the offered list still contains what the brush writes

    int index = findMaskField(mMaskRemembered.kind, mMaskRemembered.lane, mMaskRemembered.channel);
    if (index < 0)
        index = 0; // deterministic fallback: the first field the document offers
    return writeMaskTarget(mMaskFieldEntries.at(index));
}

void ToolViewModel::setMaskFields(const QVector<MaskField>& aFields, const QString& aEmptyText) {
    if (mMaskFieldEntries == aFields && mMaskEmptyText == aEmptyText)
        return;
    mMaskFieldEntries = aFields;
    mMaskEmptyText = aEmptyText;

    const bool moved = reconcileMaskTarget();
    // The chooser always re-reads its list/labels/empty state. The DRIVER only hears
    // about a moved target (`changed`): pushing an unchanged param on every document
    // refresh - a key edit, a frame change, a filter's enable toggle - is noise, and
    // treating a label change as a param change is how the two used to drift.
    emit maskChanged();
    if (moved)
        emit changed();
}

void ToolViewModel::setMaskValue(double aValue) {
    const float value = float(std::min(std::max(aValue, 0.0), 1.0));
    if (mMask.value == value)
        return;
    mMask.value = value;
    emit maskChanged();
    emit changed();
}

void ToolViewModel::swapMaskValue() {
    // The two ends, not "the other end of the slider": the eyedropper may have sampled
    // 37%, and the key means "now paint the opposite of what I was painting".
    setMaskValue(mMask.value < 0.5f ? 1.0 : 0.0);
}

void ToolViewModel::sampleMaskValue(double aValue) { setMaskValue(aValue); }

void ToolViewModel::requestClearMask() { emit clearMaskRequested(); }

void ToolViewModel::beginFilterMaskPaint(core::TimeKeyType aLane, core::FilterMaskChannel aChannel) {
    if (core::isFilterType(aLane)) {
        // A card's Paint is an explicit choice of this field, so it becomes both the
        // effective target and the preference (the chooser returns to it when the
        // card is available again).
        writeMaskTarget(MaskField{
            ctrl::MaskTargetKind_FilterInput, aLane, aChannel, QString()});
    }
    activate(int(ctrl::ToolType_Mask));
    emit stateChanged();
    emit maskChanged();
    emit changed();
}

void ToolViewModel::beginLayerMaskPaint() {
    writeMaskTarget(MaskField{
        ctrl::MaskTargetKind_LayerMask, core::TimeKeyType_TERM,
        core::FilterMaskChannel_Amount, QString()});
    activate(int(ctrl::ToolType_Mask));
    emit stateChanged();
    emit maskChanged();
    emit changed();
}

QString ToolViewModel::sizeKeyTip() const {
    return tr("Brush size (%1 / %2)").arg(mKeyHints.brushSizeDecrease, mKeyHints.brushSizeIncrease);
}

QString ToolViewModel::hardnessKeyTip() const {
    return tr("Brush hardness (%1 / %2)")
        .arg(mKeyHints.brushHardnessDecrease, mKeyHints.brushHardnessIncrease);
}

//-------------------------------------------------------------------------------------------------
// the verbs
//-------------------------------------------------------------------------------------------------
void ToolViewModel::activate(int aType) {
    if (aType < 0 || aType >= ctrl::ToolType_TERM)
        return;
    const ctrl::ToolType type = ctrl::ToolType(aType);
    if (type == mTool)
        return;
    const ctrl::ToolType old = mTool;
    mTool = type;
    retargetBrush();
    // The host finalizes the OLD tool before it switches the driver (see the signal's
    // own note); everything this model derives from the tool is already up to date, so
    // a handler may read any property here.
    emit toolChanged(int(old), int(mTool));
    emit stateChanged();
    emit modeChanged();
    emit weightsChanged();
    emit boneListChanged();
}

void ToolViewModel::setMode(int aIndex) {
    if (aIndex < 0 || aIndex == modeIndex())
        return;
    switch (mTool) {
    case ctrl::ToolType_SRT:
        if (aIndex > 1 || (mSRTGroup && aIndex != 0)) {
            return;
        }
        mSRT.mode = aIndex;
        break;
    case ctrl::ToolType_Bone:
        // The list order is explicit: PaintWeights and Ik were appended to the
        // enum so a persisted mode index stays put, not because they come last
        // in the panel (they do).
        if (aIndex < 0 || aIndex > 7)
            return;
        if (aIndex == 6) {
            mBone.mode = ctrl::BoneEditMode_PaintWeights;
        } else if (aIndex == 7) {
            mBone.mode = ctrl::BoneEditMode_Ik;
        } else {
            mBone.mode = ctrl::BoneEditMode(aIndex);
        }
        break;
    case ctrl::ToolType_Pose:
        if (aIndex < 0 || kPoseModeOrderSize <= aIndex)
            return;
        mPose.mode = kPoseModeOrder[aIndex];
        break;
    case ctrl::ToolType_Mesh:
        if (aIndex > 2)
            return;
        mMesh.mode = aIndex;
        break;
    case ctrl::ToolType_FFD:
        if (aIndex < 0 || aIndex >= kFfdModeOrderSize)
            return;
        // setType, not the bare field: the struct documents that it keeps
        // brush.erase in step with the mode, and the editor's BrushMode does the same
        // when the param arrives - one spelling, both readers.
        mFFD.setType(kFfdModeOrder[aIndex]);
        break;
    default:
        return;
    }
    retargetBrush();
    emit stateChanged();
    emit modeChanged();
    emit weightsChanged();
    emit changed();
}

void ToolViewModel::requestBoneHidden(int aBoneId, bool aHidden) {
    if (aBoneId > 0) emit boneVisibilityRequested(aBoneId, aHidden);
}

void ToolViewModel::requestBoneLocked(int aBoneId, bool aLocked) {
    if (aBoneId > 0) emit boneLockRequested(aBoneId, aLocked);
}

void ToolViewModel::requestShowAllBones() {
    if (hasHiddenBones()) emit boneShowAllRequested();
}

void ToolViewModel::requestUnlockAllBones() {
    if (hasLockedBones()) emit boneUnlockAllRequested();
}

void ToolViewModel::requestHideUnselectedBones() {
    if (canHideUnselected()) emit boneHideUnselectedRequested();
}

void ToolViewModel::invertMask() { onInvertMaskRequested(); }

void ToolViewModel::adjustBrush(int aSizeSteps, int aHardnessSteps) {
    if (aSizeSteps == 0 && aHardnessSteps == 0)
        return;
    mBrush->adjustSize(aSizeSteps);
    mBrush->adjustHardness(aHardnessSteps);
}

//-------------------------------------------------------------------------------------------------
// SRT's key checkboxes and the FFD / Pose labels (catalog strings)
//-------------------------------------------------------------------------------------------------
QVariantList ToolViewModel::srtChecks() const {
    QVariantList out;
    const auto add = [&out](const char* aLabel, const char* aTip, const char* aKey) {
        QVariantMap map;
        map.insert(QStringLiteral("label"), QCoreApplication::translate("gui::tool::SRTPanel", aLabel));
        map.insert(QStringLiteral("tip"), QCoreApplication::translate("gui::tool::SRTPanel", aTip));
        map.insert(QStringLiteral("key"), QString::fromLatin1(aKey));
        out.append(map);
    };
    add(QT_TRANSLATE_NOOP("gui::tool::SRTPanel", "Always key Move"),
        QT_TRANSLATE_NOOP("gui::tool::SRTPanel", "Create a Move key for this gesture even when Auto key is off and Move is static."),
        "move");
    add(QT_TRANSLATE_NOOP("gui::tool::SRTPanel", "Always key Rotation"),
        QT_TRANSLATE_NOOP("gui::tool::SRTPanel", "Create a Rotation key for this gesture even when Auto key is off and Rotation is static."),
        "rotate");
    add(QT_TRANSLATE_NOOP("gui::tool::SRTPanel", "Always key Scale"),
        QT_TRANSLATE_NOOP("gui::tool::SRTPanel", "Create a Scale key for this gesture even when Auto key is off and Scale is static."),
        "scale");
    // The Alt-drag pivot hint used to be a muted line under these toggles; it belongs to
    // the toggle it edits. The OLD wording ("Move the centroid in relation to the image,
    // the opposite will be true when not toggled") was a comma splice that stated the
    // consequence backwards and could not say what "the opposite" is. What the code does
    // (srt_CentroidMover, srt_MoveMode::assignPivot, pinned by tests/srt_keys' "Keep
    // artwork still"): with the offset on, the origin moves and the artwork stays; off,
    // the artwork moves and the origin stays.
    add(QT_TRANSLATE_NOOP("gui::tool::SRTPanel", "Adjust centroid position"),
        QT_TRANSLATE_NOOP("gui::tool::SRTPanel",
                          "Alt-drag the origin to move the pivot. On, the artwork stays still; off, the artwork moves instead."),
        "centroid");
    return out;
}

QVariantList ToolViewModel::srtCheckValues() const {
    return {mSRT.necessarilyMove, mSRT.necessarilyRotate, mSRT.necessarilyScale, mSRT.adjustPosition};
}

void ToolViewModel::setSrtCheck(int aIndex, bool aValue) {
    switch (aIndex) {
    case 0: setNecessarilyMove(aValue); break;
    case 1: setNecessarilyRotate(aValue); break;
    case 2: setNecessarilyScale(aValue); break;
    case 3: setAdjustPosition(aValue); break;
    default: break;
    }
}

QString ToolViewModel::blurLabel() const {
    return QCoreApplication::translate("gui::tool::FFDPanel", "Blur");
}

QString ToolViewModel::weightLabel() const {
    return QCoreApplication::translate("gui::tool::PosePanel", "Weight");
}

QString ToolViewModel::maskValueHint() const {
    // Both facts the row cannot show: the eyedropper gesture, and the swap key (which the
    // panel used to render as visible text).
    return tr("Alt + click samples the value under the pointer; %1 swaps between 0% and 100%")
        .arg(mKeyHints.swapMaskValue);
}

} // namespace gui
