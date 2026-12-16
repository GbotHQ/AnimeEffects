#ifndef GUI_QML_TOOLVIEWMODEL_H
#define GUI_QML_TOOLVIEWMODEL_H

#include <QAbstractListModel>
#include <QObject>
#include "util/Signaler.h"
#include <QString>
#include <QVariantList>

#include "core/FilterMask.h"
#include "core/TimeKeyType.h"
#include "ctrl/BoneEditMode.h"
#include "ctrl/BoneParam.h"
#include "ctrl/Brush.h"
#include "ctrl/bone/bone_WeightState.h"
#include "ctrl/FFDParam.h"
#include "ctrl/MaskParam.h"
#include "ctrl/MeshParam.h"
#include "ctrl/PoseParam.h"
#include "ctrl/SRTParam.h"
#include "ctrl/ToolType.h"

namespace gui {

// One field the Mask tool may paint, derived by the HOST from the current node and
// frame. The model owns selection and labels; it deliberately does not own the
// document walk, so it can be tested (and reused) without linking the project.
// The model's EFFECTIVE target is always one of these entries, or none while the
// list is empty (see ToolViewModel::reconcileMaskTarget).
struct MaskField {
    ctrl::MaskTargetKind kind = ctrl::MaskTargetKind_FilterInput;
    core::TimeKeyType lane = core::TimeKeyType_TERM;
    core::FilterMaskChannel channel = core::FilterMaskChannel_Amount;
    QString label;
    bool operator==(const MaskField& aRhs) const {
        return kind == aRhs.kind && lane == aRhs.lane && channel == aRhs.channel
            && label == aRhs.label;
    }
};

// The rig outliner's rows: the rest rig in pre-order, with the authored name (or
// the bone's own number), its depth and the two flags a row draws. The HOST fills
// it from ctrl::BoneEditor::boneRows(); the model owns no document and the row
// click travels back as a request, exactly like the mask chooser.
class ToolBoneListModel: public QAbstractListModel {
    Q_OBJECT

public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        NameRole,
        DepthRole,
        SelectedRole,
        IkDrivenRole,
        IkUnreachableRole,
        IkTextRole,
        HiddenRole,
        HiddenByAncestorRole,
        LockedRole,
        DisplayEditableRole,
    };
    struct Row {
        int id = 0;
        QString name;
        int depth = 0;
        bool selected = false;
        bool ikDriven = false;
        bool ikUnreachable = false;
        QString ikText;
        bool hidden = false;
        bool hiddenByAncestor = false;
        bool locked = false;
        bool displayEditable = false;
    };

    explicit ToolBoneListModel(QObject* aParent = nullptr);

    int rowCount(const QModelIndex& aParent = QModelIndex()) const override;
    QVariant data(const QModelIndex& aIndex, int aRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setRows(const QVector<Row>& aRows, int aSelectedId);
    int selectedId() const { return mSelectedId; }
    QString selectedName() const;
    bool selectedHidden() const;
    bool selectedHiddenByAncestor() const;
    bool selectedLocked() const;
    bool hasHiddenBones() const;
    bool hasLockedBones() const;

private:
    QVector<Row> mRows;
    int mSelectedId = 0;
};

// THE SHARED BRUSH, as one Qt Quick object that RETARGETS with the tool.
//
// The brush is one model in ctrl (ctrl/Brush.h): size, hardness, flow, opacity, the
// two pressure switches, and every painting tool owns its own copy so switching from
// the bone brush to the mask brush does not lose either. The dock, though, shows ONE
// set of rows - the active tool's - so this object points at whichever copy is up and
// announces when that pointer moves.
//
// Row VISIBILITY is the tool's decision, not the row's: a tool that cannot honour a
// row hides it rather than changing what the row means (the FFD mesh brush has no
// per-stroke cap, so it shows Flow and hides Opacity). Carrying the flag here is what
// keeps the one QML brush section from needing to know which tool is up.
class ToolBrushModel: public QObject {
    Q_OBJECT

    Q_PROPERTY(double radius READ radius WRITE setRadius NOTIFY valuesChanged)
    Q_PROPERTY(double hardness READ hardness WRITE setHardness NOTIFY valuesChanged)
    Q_PROPERTY(double flow READ flow WRITE setFlow NOTIFY valuesChanged)
    Q_PROPERTY(double opacity READ opacity WRITE setOpacity NOTIFY valuesChanged)
    Q_PROPERTY(bool pressureSize READ pressureSize WRITE setPressureSize NOTIFY valuesChanged)
    Q_PROPERTY(bool pressureFlow READ pressureFlow WRITE setPressureFlow NOTIFY valuesChanged)


    // Field limits, from ctrl/BrushLimits.h - the ONE place the brush's range is written (Size
    // 1..2500 px, the percentages 0..100 with the opacity floored at 1 so a stroke cannot be
    // invisible). QML must not invent its own, and neither may the keyboard's notches or the
    // drag's clamp.
    Q_PROPERTY(double radiusMin READ radiusMin CONSTANT)
    Q_PROPERTY(double radiusMax READ radiusMax CONSTANT)
    Q_PROPERTY(double opacityMin READ opacityMin CONSTANT)

public:
    explicit ToolBrushModel(QObject* aParent = nullptr);

    // Point at the active tool's brush. aShowOpacity says whether that tool can honour
    // a per-stroke cap (Bone and Pose can; the FFD mesh brush and the mask brush write
    // a value that already converges, so they cannot).
    void retarget(ctrl::BrushParam* aParam);

    double radius() const;
    double hardness() const;
    double flow() const;
    double opacity() const;
    bool pressureSize() const;
    bool pressureFlow() const;

    void setRadius(double aValue);
    void setHardness(double aValue);
    void setFlow(double aValue);
    void setOpacity(double aValue);
    void setPressureSize(bool aValue);
    void setPressureFlow(bool aValue);

    double radiusMin() const { return ctrl::kBrushRadiusMin; }
    double radiusMax() const { return ctrl::kBrushRadiusMax; }
    double opacityMin() const { return 1.0; }
    // the percentage rows' scale, from the SAME constant the tool rows use
    double percentMax() const { return 100.0; }

    // THE KEYBOARD'S NOTCH, and only the keyboard's: one step is x1.1 on the size and 5 points on
    // the hardness, per press, clamped to the 1..2500 px and 0..1 the fields offer. The Alt drag
    // does NOT come through here - it writes absolute values from brush-core's dial through
    // ctrl::BrushDrag, which owns this tree's unit (a content-pixel radius) and range. The notches
    // live here rather than in the QML for the same reason the stroke does - one gesture is one
    // policy - and they write the ACTIVE tool's brush, so a step taken while the mask brush is up
    // does not move the bone brush.
    void adjustSize(int aSteps);
    void adjustHardness(int aSteps);

signals:
    // Every value AND the visibility flag notify here: a QML binding must re-read them
    // when the ACTIVE BRUSH moves (a tool switch), which is not an edit.
    void valuesChanged();
    // A SETTER actually changed a value. Kept apart from valuesChanged because the host
    // reacts to it by pushing the param to the driver and repainting the viewport, and a
    // tool switch is already followed by an explicit push - one signal for both would
    // push a param for a tool whose editor does not exist yet.
    void edited();

private:
    ctrl::BrushParam* mParam = nullptr;
};

// The live key bindings the dock SPEAKS. Every one of them is rebindable, so the
// tooltips that name a key and the hint under the brush rows read them from the
// application's key map rather than assuming the defaults.
class ToolKeyHints {
public:
    QString brushSizeDecrease;
    QString brushSizeIncrease;
    QString brushHardnessDecrease;
    QString brushHardnessIncrease;
    // the mask brush's value swap (the painter's X)
    QString swapMaskValue;
};

// The widget-free model behind ToolsPanel.qml, and the counterpart of
// gui::InspectorViewModel on the other side of the dock.
//
// WHAT IT OWNS. One ctrl param object per tool (the same structs the widget panels
// held as members) and the current tool. It owns NO widget, no
// driver and no project: the host (gui::ToolWidget) answers its requests with its
// driver. That is what lets tests/tool_view_model.cpp ask every question the dock can
// answer without a window, and it is the split the inspector took. The window's view
// settings moved to gui::ViewSettingsModel when they left this dock for the header.
//
// WHAT IT DECIDES, and why here rather than in the QML:
//   * which rows a tool shows (brush, blur, weight, the SRT key checkboxes, the mask
//     pickers). The widget panels each re-derived this in their own updateTypeParam;
//     one function now owns it, so a tool cannot show a row its editor ignores;
//   * the mode's NAME, because a mode row is icons and something has to say what the
//     highlighted one is. The widget version had tooltips only, which is why four
//     unlabeled glyphs were the only way to tell which field the mask brush writes;
//   * every string, through the ORIGINAL translation contexts. The catalogs carry
//     gui::tool::BonePanel, gui::tool::SRTPanel and so on, and a context is a CATALOG
//     KEY: re-spelling these in QML would silently ship English in five languages
//     until every catalog is re-extracted and re-translated.
class ToolViewModel: public QObject {
    Q_OBJECT

    // ---- the toolbox ---------------------------------------------------------
    // The current ctrl::ToolType as an int (QML has no C++ enums); ToolType_TERM is
    // "no tool", which is the state the dock opens in and the one the toolbox shows
    // as nothing checked.
    Q_PROPERTY(int tool READ tool NOTIFY toolChanged)
    // False until a project's driver exists: the toolbox is disabled then, exactly as
    // the widget's setPanelActivity(false) disabled every button.
    Q_PROPERTY(bool driverActive READ driverActive NOTIFY driverActiveChanged)
    // [{type, name, tip, icon}] for the seven tools, in the fixed order the toolbox has
    // always had.
    Q_PROPERTY(QVariantList tools READ tools CONSTANT)

    // ---- the active tool's panel --------------------------------------------
    // The panel's heading: the tool's own name ("Transform", "Bone editor"), or
    // "Layer mask"/"Filter mask" for the mask tool, which names what it writes.
    Q_PROPERTY(QString title READ title NOTIFY stateChanged)
    // [{label, icon}] the tool's modes; empty for the mask tool, which picks a TARGET
    // and a CHANNEL instead of a mode.
    Q_PROPERTY(QVariantList modes READ modes NOTIFY stateChanged)
    Q_PROPERTY(int modeIndex READ modeIndex NOTIFY modeChanged)
    // The active mode's label, shown at the end of the heading: the mode row is icons,
    // and a caption is what makes it readable without hovering.
    Q_PROPERTY(QString modeName READ modeName NOTIFY modeChanged)

    // ---- which rows are up ---------------------------------------------------
    Q_PROPERTY(bool brushVisible READ brushVisible NOTIFY stateChanged)
    // Opacity is a TOOL decision, not a brush one: exactly one target reads it.
    Q_PROPERTY(bool opacityVisible READ opacityVisible NOTIFY stateChanged)
    Q_PROPERTY(bool blurVisible READ blurVisible NOTIFY stateChanged)
    // The FFD smooth brush's per-stamp amount is its strength; the shared Flow row is
    // labelled Strength in that mode (detail/rendering only, the value stays brush.flow).
    Q_PROPERTY(bool strengthBrush READ strengthBrush NOTIFY stateChanged)
    Q_PROPERTY(bool weightVisible READ weightVisible NOTIFY stateChanged)
    // The bone field modes can paint the selected bone's weight field over the
    // layers it skips; the toggle is offered only where that is meaningful.
    Q_PROPERTY(bool weightHeatmapVisible READ weightHeatmapVisible NOTIFY stateChanged)
    Q_PROPERTY(bool weightHeatmap READ weightHeatmap WRITE setWeightHeatmap NOTIFY changed)
    Q_PROPERTY(bool constraintsToggleVisible READ constraintsToggleVisible NOTIFY stateChanged)
    Q_PROPERTY(bool showConstraints READ showConstraints WRITE setShowConstraints NOTIFY changed)
    Q_PROPERTY(bool onionSkin READ onionSkin WRITE setOnionSkin NOTIFY changed)
    Q_PROPERTY(bool onionSkinVisible READ onionSkinVisible NOTIFY stateChanged)
    Q_PROPERTY(int onionSkinBefore READ onionSkinBefore WRITE setOnionSkinBefore NOTIFY changed)
    Q_PROPERTY(int onionSkinAfter READ onionSkinAfter WRITE setOnionSkinAfter NOTIFY changed)

    // ---- Paint weights -------------------------------------------------------
    // The authored-weight mode's state panel. The editor owns the selected bone;
    // the host copies its WeightState here after every selection/action/stroke,
    // and this model turns it into the one line the panel shows and the action
    // rows that are legal in it.
    Q_PROPERTY(bool weightsStateVisible READ weightsStateVisible NOTIFY weightsChanged)
    Q_PROPERTY(QString weightsStateText READ weightsStateText NOTIFY weightsChanged)
    // "baked" / "mixed" / "envelope" / "select" / "none" / "no-targets": the
    // panel's state ink, without exposing the ctrl enum's numeric values to QML.
    Q_PROPERTY(QString weightsStateRole READ weightsStateRole NOTIFY weightsChanged)
    // The state's explanation, in a TOOLTIP: the dock has no visible hint lines
    // (the reported "too busy" verdict), and the state line is the control.
    Q_PROPERTY(QString weightsStateTip READ weightsStateTip NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsMeshWarningVisible READ weightsMeshWarningVisible NOTIFY weightsChanged)
    Q_PROPERTY(QString weightsError READ weightsError NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsActionsVisible READ weightsActionsVisible NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsBakeVisible READ weightsBakeVisible NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsBakeEnabled READ weightsBakeEnabled NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsRebakeVisible READ weightsRebakeVisible NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsRebakeEnabled READ weightsRebakeEnabled NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsRevertVisible READ weightsRevertVisible NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsRevertEnabled READ weightsRevertEnabled NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsClearVisible READ weightsClearVisible NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsClearEnabled READ weightsClearEnabled NOTIFY weightsChanged)
    // Owner-wide maintenance: dormant records for bones/layers no key uses. It
    // is not the selected bone's action, so it is offered while the owner has
    // authored data even when the selected bone is still Envelope.
    Q_PROPERTY(bool weightsPruneVisible READ weightsPruneVisible NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsPruneEnabled READ weightsPruneEnabled NOTIFY weightsChanged)
    Q_PROPERTY(bool weightsPaintEnabled READ weightsPaintEnabled NOTIFY weightsChanged)
    // The shared brush rows are visible in this mode even when painting is not
    // legal yet: they are disabled and the state panel says why (a control that
    // silently does nothing is worse than one that explains itself).
    Q_PROPERTY(bool brushEnabled READ brushEnabled NOTIFY weightsChanged)
    // Add / Subtract / Replace: one list and one index, so the chooser cannot
    // describe a mode the editor does not have.
    Q_PROPERTY(QVariantList weightModes READ weightModes CONSTANT)
    Q_PROPERTY(int weightPaintMode READ weightPaintMode WRITE setWeightPaintMode NOTIFY changed)
    // One envelope brush: Size/Hardness are the footprint, Flow the rate, and
    // Value the envelope range it paints toward (below it shrinks, above it grows).
    Q_PROPERTY(bool envelopeBrushVisible READ envelopeBrushVisible NOTIFY stateChanged)
    Q_PROPERTY(double envelopeValue READ envelopeValue WRITE setEnvelopeValue NOTIFY changed)
    Q_PROPERTY(int envelopeValueMin READ envelopeValueMin CONSTANT)
    Q_PROPERTY(int envelopeValueMax READ envelopeValueMax CONSTANT)
    // The IK mode's chain length and its row visibility. 1 = aim the effector's
    // own segment, N = also bend its N-1 nearest ancestors.
    Q_PROPERTY(bool boneIkVisible READ boneIkVisible NOTIFY stateChanged)
    Q_PROPERTY(int boneIkChain READ boneIkChain WRITE setBoneIkChain NOTIFY changed)
    Q_PROPERTY(int boneIkChainMin READ boneIkChainMin CONSTANT)
    Q_PROPERTY(int boneIkChainMax READ boneIkChainMax CONSTANT)
    Q_PROPERTY(bool boneIkTargetVisible READ boneIkTargetVisible NOTIFY boneIkTargetChanged)
    Q_PROPERTY(QVariantList boneIkTargetOptions READ boneIkTargetOptions NOTIFY boneIkTargetChanged)
    Q_PROPERTY(int boneIkTargetIndex READ boneIkTargetIndex WRITE setBoneIkTargetIndex NOTIFY boneIkTargetChanged)
    // The rig outliner: rows in pre-order, the selected bone's authored name, and
    // whether the name field is up (the Bone tool with a selected bone).
    Q_PROPERTY(QAbstractItemModel* boneList READ boneList CONSTANT)
    Q_PROPERTY(bool selectedBoneHidden READ selectedBoneHidden NOTIFY boneListChanged)
    Q_PROPERTY(bool selectedBoneHiddenByAncestor READ selectedBoneHiddenByAncestor NOTIFY boneListChanged)
    Q_PROPERTY(bool selectedBoneLocked READ selectedBoneLocked NOTIFY boneListChanged)
    Q_PROPERTY(bool boneEditingEnabled READ boneEditingEnabled NOTIFY boneListChanged)
    Q_PROPERTY(bool hasHiddenBones READ hasHiddenBones NOTIFY boneListChanged)
    Q_PROPERTY(bool hasLockedBones READ hasLockedBones NOTIFY boneListChanged)
    Q_PROPERTY(bool canHideUnselected READ canHideUnselected NOTIFY boneListChanged)
    Q_PROPERTY(bool boneListVisible READ boneListVisible NOTIFY stateChanged)
    Q_PROPERTY(bool boneNameEditable READ boneNameEditable NOTIFY boneListChanged)
    Q_PROPERTY(QString boneName READ boneName NOTIFY boneListChanged)
    Q_PROPERTY(bool boneRestVisible READ boneRestVisible NOTIFY boneListChanged)
    Q_PROPERTY(double boneRestX READ boneRestX WRITE setBoneRestX NOTIFY boneListChanged)
    Q_PROPERTY(double boneRestY READ boneRestY WRITE setBoneRestY NOTIFY boneListChanged)
    Q_PROPERTY(double boneRestRotation READ boneRestRotation WRITE setBoneRestRotation NOTIFY boneListChanged)
    Q_PROPERTY(double boneRestPositionMin READ boneRestPositionMin CONSTANT)
    Q_PROPERTY(double boneRestPositionMax READ boneRestPositionMax CONSTANT)
    Q_PROPERTY(double boneRestRotationMin READ boneRestRotationMin CONSTANT)
    Q_PROPERTY(double boneRestRotationMax READ boneRestRotationMax CONSTANT)
    Q_PROPERTY(bool boneEnvelopeVisible READ boneEnvelopeVisible NOTIFY boneListChanged)
    Q_PROPERTY(double boneEnvelopeStartX READ boneEnvelopeStartX WRITE setBoneEnvelopeStartX NOTIFY boneListChanged)
    Q_PROPERTY(double boneEnvelopeStartY READ boneEnvelopeStartY WRITE setBoneEnvelopeStartY NOTIFY boneListChanged)
    Q_PROPERTY(double boneEnvelopeEndX READ boneEnvelopeEndX WRITE setBoneEnvelopeEndX NOTIFY boneListChanged)
    Q_PROPERTY(double boneEnvelopeEndY READ boneEnvelopeEndY WRITE setBoneEnvelopeEndY NOTIFY boneListChanged)
    Q_PROPERTY(double boneEnvelopeMin READ boneEnvelopeMin CONSTANT)
    Q_PROPERTY(double boneEnvelopeMax READ boneEnvelopeMax CONSTANT)
    // Read-only rig health. Issues carry {severity, message, boneId}; selecting
    // one asks the host to select its bone. A legacy multi-pose rig gets its own
    // explanatory state instead of pretending the new rest-rig tools apply.
    Q_PROPERTY(bool rigHealthVisible READ rigHealthVisible NOTIFY boneListChanged)
    Q_PROPERTY(bool rigHealthValid READ rigHealthValid NOTIFY boneListChanged)
    Q_PROPERTY(bool rigHealthHasError READ rigHealthHasError NOTIFY boneListChanged)
    Q_PROPERTY(int rigIssueCount READ rigIssueCount NOTIFY boneListChanged)
    Q_PROPERTY(QVariantList rigIssues READ rigIssues NOTIFY boneListChanged)
    Q_PROPERTY(bool legacyRigVisible READ legacyRigVisible NOTIFY boneListChanged)
    Q_PROPERTY(int legacyRigCount READ legacyRigCount NOTIFY boneListChanged)
    // Precise selected-bone pose channels. Rotation is shown in degrees; the
    // document write is radians. IK-driven bones and legacy PoseKeys are read-only.
    Q_PROPERTY(bool poseBoneFieldsVisible READ poseBoneFieldsVisible NOTIFY boneListChanged)
    Q_PROPERTY(QString poseBoneName READ poseBoneName NOTIFY boneListChanged)
    Q_PROPERTY(int poseSelectionCount READ poseSelectionCount NOTIFY boneListChanged)
    Q_PROPERTY(QString poseSelectionText READ poseSelectionText NOTIFY boneListChanged)
    Q_PROPERTY(bool poseBoneFieldsEnabled READ poseBoneFieldsEnabled NOTIFY boneListChanged)
    Q_PROPERTY(QString poseBoneFieldsTip READ poseBoneFieldsTip NOTIFY boneListChanged)
    Q_PROPERTY(bool poseTransformEnabled READ poseTransformEnabled NOTIFY boneListChanged)
    Q_PROPERTY(bool poseIkWeightVisible READ poseIkWeightVisible NOTIFY boneListChanged)
    Q_PROPERTY(double poseIkWeight READ poseIkWeight WRITE setPoseIkWeight NOTIFY boneListChanged)
    Q_PROPERTY(double poseRotate READ poseRotate WRITE setPoseRotate NOTIFY boneListChanged)
    Q_PROPERTY(double posePositionX READ posePositionX WRITE setPosePositionX NOTIFY boneListChanged)
    Q_PROPERTY(double posePositionY READ posePositionY WRITE setPosePositionY NOTIFY boneListChanged)
    Q_PROPERTY(double poseScaleX READ poseScaleX WRITE setPoseScaleX NOTIFY boneListChanged)
    Q_PROPERTY(double poseScaleY READ poseScaleY WRITE setPoseScaleY NOTIFY boneListChanged)
    Q_PROPERTY(double poseRotateMin READ poseRotateMin CONSTANT)
    Q_PROPERTY(double poseRotateMax READ poseRotateMax CONSTANT)
    Q_PROPERTY(double poseTranslateMin READ poseTranslateMin CONSTANT)
    Q_PROPERTY(double poseTranslateMax READ poseTranslateMax CONSTANT)
    Q_PROPERTY(double poseScaleMin READ poseScaleMin CONSTANT)
    Q_PROPERTY(double poseScaleMax READ poseScaleMax CONSTANT)
    // The selected bone's hard rotation limit, in degrees. The panel's toggle and
    // two fields are the only way to author it; each setter asks the host for one
    // command (a slider drag rewrites the same command).
    Q_PROPERTY(bool boneLimitVisible READ boneLimitVisible NOTIFY boneLimitChanged)
    Q_PROPERTY(bool boneLimitEnabled READ boneLimitEnabled WRITE setBoneLimitEnabled NOTIFY boneLimitChanged)
    Q_PROPERTY(double boneLimitMin READ boneLimitMin WRITE setBoneLimitMin NOTIFY boneLimitChanged)
    Q_PROPERTY(double boneLimitMax READ boneLimitMax WRITE setBoneLimitMax NOTIFY boneLimitChanged)
    Q_PROPERTY(int boneLimitRange READ boneLimitRange CONSTANT)
    // The selected bone's copy-rotation link. The target chooser is a list of the
    // rig's bones with "None" first; the ids travel beside the labels so the scene
    // never re-derives one from the other.
    Q_PROPERTY(bool boneFollowVisible READ boneFollowVisible NOTIFY boneFollowChanged)
    Q_PROPERTY(QVariantList boneFollowOptions READ boneFollowOptions NOTIFY boneFollowChanged)
    Q_PROPERTY(int boneFollowIndex READ boneFollowIndex WRITE setBoneFollowIndex NOTIFY boneFollowChanged)
    Q_PROPERTY(double boneFollowWeight READ boneFollowWeight WRITE setBoneFollowWeight NOTIFY boneFollowChanged)
    Q_PROPERTY(double boneFollowOffset READ boneFollowOffset WRITE setBoneFollowOffset NOTIFY boneFollowChanged)
    // The selected IK effector's optional pole target. It uses the same None+bones
    // chooser grammar as Follow and is visible only while an IK constraint exists.
    Q_PROPERTY(bool boneIkPoleVisible READ boneIkPoleVisible NOTIFY boneIkPoleChanged)
    Q_PROPERTY(QVariantList boneIkPoleOptions READ boneIkPoleOptions NOTIFY boneIkPoleChanged)
    Q_PROPERTY(int boneIkPoleIndex READ boneIkPoleIndex WRITE setBoneIkPoleIndex NOTIFY boneIkPoleChanged)
    // The selected bone's rest parent. The chooser shares the rig's bone list with
    // Follow ("None" = top level); the ids travel beside the labels.
    Q_PROPERTY(bool boneParentVisible READ boneParentVisible NOTIFY boneParentChanged)
    Q_PROPERTY(int boneParentIndex READ boneParentIndex WRITE setBoneParentIndex NOTIFY boneParentChanged)
    // The cross-rig socket action: the selected bone drives the object tree's
    // selected nodes (a sibling prop follows a hand).
    Q_PROPERTY(bool boneSocketVisible READ boneSocketVisible NOTIFY boneSocketChanged)
    Q_PROPERTY(bool boneDuplicateVisible READ boneDuplicateVisible NOTIFY boneDuplicateChanged)
    Q_PROPERTY(bool srtCreateVisible READ srtCreateVisible NOTIFY stateChanged)
    Q_PROPERTY(bool srtCentroidVisible READ srtCentroidVisible NOTIFY stateChanged)
    // Multiple resolved Transform roots: exact group transform mode. Move
    // Centroid remains a single-target mode. The host feeds this from the
    // driver's SRTEditor target set.
    Q_PROPERTY(bool srtGroupMode READ srtGroupMode NOTIFY stateChanged)
    Q_PROPERTY(QString srtGroupStatus READ srtGroupStatus NOTIFY stateChanged)
    // Kept for callers that still ask: the old translation-only restriction
    // is gone; what remains single-target is the Move Centroid mode. In group
    // mode Alt-drag moves the session pivot, stated in the visible status copy.
    Q_PROPERTY(QString srtGroupRestrictionTip READ srtGroupRestrictionTip NOTIFY stateChanged)
    Q_PROPERTY(bool maskPickersVisible READ maskPickersVisible NOTIFY stateChanged)
    Q_PROPERTY(bool panelVisible READ panelVisible NOTIFY stateChanged)

    // ---- the shared brush ----------------------------------------------------
    Q_PROPERTY(ToolBrushModel* brush READ brush CONSTANT)

    // ---- SRT -----------------------------------------------------------------
    // [{label, tip, key}] the four toggle rows, and their state in the same order.
    // A list rather than eight properties because the row set is fixed and the labels
    // are catalog strings; the STATE is a separate list so the binding reads a
    // PROPERTY (`srtCheckValues[index]`) and not a call, which would register no
    // dependency and freeze at its first value (a measured trap in this tree).
    Q_PROPERTY(QVariantList srtChecks READ srtChecks CONSTANT)
    Q_PROPERTY(QVariantList srtCheckValues READ srtCheckValues NOTIFY changed)

    // ---- FFD -----------------------------------------------------------------
    // The pencil's smoothing pass, 0..1 (shown as a percentage). The standalone Smooth
    // mode uses the shared brush's Flow as its Strength instead of this field.
    Q_PROPERTY(double blur READ blur WRITE setBlur NOTIFY changed)
    Q_PROPERTY(QString blurLabel READ blurLabel CONSTANT)
    // Edit points: the selection/falloff controls live in the tool's param (tool
    // session state); the status rows are host-pushed from FFDEditor.
    Q_PROPERTY(bool ffdEditPointsVisible READ ffdEditPointsVisible NOTIFY stateChanged)
    Q_PROPERTY(bool ffdReady READ ffdReady NOTIFY stateChanged)
    Q_PROPERTY(bool ffdFalloff READ ffdFalloff WRITE setFFDFalloff NOTIFY changed)
    Q_PROPERTY(double ffdFalloffRadius READ ffdFalloffRadius WRITE setFFDFalloffRadius NOTIFY changed)
    Q_PROPERTY(double ffdFalloffHardness READ ffdFalloffHardness WRITE setFFDFalloffHardness NOTIFY changed)
    Q_PROPERTY(double ffdFalloffRadiusMin READ ffdFalloffRadiusMin CONSTANT)
    Q_PROPERTY(double ffdFalloffRadiusMax READ ffdFalloffRadiusMax CONSTANT)
    Q_PROPERTY(int ffdSelectionShape READ ffdSelectionShape WRITE setFFDSelectionShape NOTIFY changed)
    Q_PROPERTY(QVariantList ffdSelectionShapes READ ffdSelectionShapes CONSTANT)
    Q_PROPERTY(QString ffdTargetText READ ffdTargetText NOTIFY ffdStateChanged)
    Q_PROPERTY(QString ffdEmptyText READ ffdEmptyText NOTIFY ffdStateChanged)
    Q_PROPERTY(QString ffdKeyText READ ffdKeyText NOTIFY ffdStateChanged)
    Q_PROPERTY(QString ffdKeyTip READ ffdKeyTip NOTIFY ffdStateChanged)
    Q_PROPERTY(int ffdSelectionCount READ ffdSelectionCount NOTIFY ffdStateChanged)
    Q_PROPERTY(QString ffdSelectionText READ ffdSelectionText NOTIFY ffdStateChanged)
    Q_PROPERTY(bool ffdHasSelection READ ffdHasSelection NOTIFY ffdStateChanged)
    Q_PROPERTY(bool ffdSpacingVisible READ ffdSpacingVisible NOTIFY stateChanged)
    Q_PROPERTY(bool ffdCustomMeshVisible READ ffdCustomMeshVisible NOTIFY stateChanged)
    Q_PROPERTY(int ffdSpacing READ ffdSpacing NOTIFY ffdStateChanged)
    Q_PROPERTY(int ffdSpacingMin READ ffdSpacingMin CONSTANT)
    Q_PROPERTY(int ffdSpacingMax READ ffdSpacingMax CONSTANT)
    Q_PROPERTY(QString ffdCustomMeshText READ ffdCustomMeshText NOTIFY ffdStateChanged)
    Q_PROPERTY(bool ffdCanResetSelected READ ffdCanResetSelected NOTIFY ffdStateChanged)
    Q_PROPERTY(bool ffdCanResetDeformation READ ffdCanResetDeformation NOTIFY ffdStateChanged)

    // ---- Rig variants --------------------------------------------------------
    // One named rest-variant chooser shared by Bone and Pose. Bone opens the
    // selected tree for rest authoring; Pose writes the step-held switch key.
    Q_PROPERTY(bool rigVariantsVisible READ rigVariantsVisible NOTIFY rigVariantsChanged)
    Q_PROPERTY(QVariantList rigVariantNames READ rigVariantNames NOTIFY rigVariantsChanged)
    Q_PROPERTY(int rigVariantIndex READ rigVariantIndex WRITE setRigVariantIndex NOTIFY rigVariantsChanged)
    Q_PROPERTY(bool rigVariantEditing READ rigVariantEditing NOTIFY rigVariantsChanged)
    Q_PROPERTY(QString rigVariantName READ rigVariantName NOTIFY rigVariantsChanged)

    // ---- Pose ----------------------------------------------------------------
    // The rig's named pose library: names, the selected row, and the three
    // requests. The Save name is the scene's field, so it never round-trips
    // through this model.
    Q_PROPERTY(bool posePresetsVisible READ posePresetsVisible NOTIFY posePresetsChanged)
    Q_PROPERTY(QVariantList posePresetNames READ posePresetNames NOTIFY posePresetsChanged)
    Q_PROPERTY(int posePresetIndex READ posePresetIndex WRITE setPosePresetIndex NOTIFY posePresetsChanged)
    Q_PROPERTY(bool canCopyPose READ canCopyPose NOTIFY boneListChanged)
    Q_PROPERTY(bool canPastePose READ canPastePose NOTIFY boneListChanged)
    // The drawing pressure, 0..1 (shown as a percentage).
    Q_PROPERTY(double weight READ weight WRITE setWeight NOTIFY changed)
    Q_PROPERTY(QString weightLabel READ weightLabel CONSTANT)

    // ---- Mask ----------------------------------------------------------------
    // ONE derived chooser. A mask is addressed as (filter lane, channel) or as the node's
    // own matte. The list is NOT a fixed catalog: it is rebuilt from the current node and
    // frame, so a lane the layer does not have, a disabled filter, a time-offset mask no
    // filter consumes, or a layer mask with no key at this frame is never offered. When
    // nothing can be painted, maskEmptyText says why.
    Q_PROPERTY(QVariantList maskFields READ maskFields NOTIFY maskChanged)
    Q_PROPERTY(int maskFieldIndex READ maskFieldIndex NOTIFY maskChanged)
    Q_PROPERTY(QString maskFieldLabel READ maskFieldLabel NOTIFY maskChanged)
    Q_PROPERTY(bool maskPaintable READ maskPaintable NOTIFY maskChanged)
    Q_PROPERTY(QString maskEmptyText READ maskEmptyText NOTIFY maskChanged)
    // What the brush paints TOWARD, 0..1 (shown as a percentage). A stamp moves a texel
    // toward this, so one value both reduces an amount mask and restores it.
    Q_PROPERTY(double maskValue READ maskValue WRITE setMaskValue NOTIFY maskChanged)
    Q_PROPERTY(QString maskValueHint READ maskValueHint NOTIFY keyHintsChanged)

    // The percentage-derived rows' limits: blur and weight are 0..1, the mask value
    // 0..1, and the field shows them as 0..100.
    Q_PROPERTY(double percentMax READ percentMax CONSTANT)

    // The brush's two notches, for the Size and Hardness rows' tooltips.
    Q_PROPERTY(QString sizeKeyTip READ sizeKeyTip NOTIFY keyHintsChanged)
    Q_PROPERTY(QString hardnessKeyTip READ hardnessKeyTip NOTIFY keyHintsChanged)

public:
    explicit ToolViewModel(QObject* aParent = nullptr);

    // The host wires these in; nothing here reaches a driver or a project through them.
    void setDriverActive(bool aActive);
    void setKeyHints(const ToolKeyHints& aHints);

    int tool() const { return int(mTool); }
    bool driverActive() const { return mDriverActive; }
    QVariantList tools() const;
    QString title() const;
    QVariantList modes() const;
    int modeIndex() const;
    QString modeName() const;
    bool brushVisible() const;
    bool opacityVisible() const;
    bool blurVisible() const;
    bool strengthBrush() const;
    bool weightVisible() const;
    bool weightHeatmapVisible() const;
    bool weightHeatmap() const;
    void setWeightHeatmap(bool aValue);
    bool constraintsToggleVisible() const;
    bool showConstraints() const;
    void setShowConstraints(bool aValue);
    bool onionSkin() const { return mPose.onionSkin; }
    bool onionSkinVisible() const { return mTool == ctrl::ToolType_Pose && mPosePresetsVisible; }
    void setOnionSkin(bool aValue);
    int onionSkinBefore() const { return mPose.onionSkinBefore; }
    void setOnionSkinBefore(int aValue);
    int onionSkinAfter() const { return mPose.onionSkinAfter; }
    void setOnionSkinAfter(int aValue);
    bool weightsStateVisible() const;
    QString weightsStateText() const;
    QString weightsStateRole() const;
    QString weightsStateTip() const;
    bool weightsMeshWarningVisible() const;
    QString weightsError() const;
    bool weightsActionsVisible() const;
    bool weightsBakeVisible() const;
    bool weightsBakeEnabled() const;
    bool weightsRebakeVisible() const;
    bool weightsRebakeEnabled() const;
    bool weightsRevertVisible() const;
    bool weightsRevertEnabled() const;
    bool weightsClearVisible() const;
    bool weightsClearEnabled() const;
    bool weightsPruneVisible() const;
    bool weightsPruneEnabled() const;
    bool weightsPaintEnabled() const;
    bool brushEnabled() const;
    QVariantList weightModes() const;
    int weightPaintMode() const;
    void setWeightPaintMode(int aMode);
    bool envelopeBrushVisible() const;
    double envelopeValue() const;
    void setEnvelopeValue(double aValue);
    int envelopeValueMin() const;
    int envelopeValueMax() const;
    bool boneIkVisible() const;
    int boneIkChain() const;
    void setBoneIkChain(int aValue);
    int boneIkChainMin() const;
    int boneIkChainMax() const;
    bool boneIkTargetVisible() const { return mBoneIkTargetVisible; }
    QVariantList boneIkTargetOptions() const { return mBoneIkTargetOptions; }
    int boneIkTargetIndex() const { return mBoneIkTargetIndex; }
    void setBoneIkTargetIndex(int aIndex);
    void setBoneIkState(bool aHasBone, int aTargetBoneId, const QVariantList& aBones);
    QAbstractItemModel* boneList() { return mBoneList; }
    bool boneListVisible() const;
    bool selectedBoneHidden() const;
    bool selectedBoneHiddenByAncestor() const;
    bool selectedBoneLocked() const;
    bool boneEditingEnabled() const;
    bool hasHiddenBones() const;
    bool hasLockedBones() const;
    bool canHideUnselected() const;
    bool boneNameEditable() const;
    QString boneName() const;
    void setBoneRestState(bool aHasBone, double aX, double aY, double aRotationDeg);
    bool boneRestVisible() const { return mBoneRestVisible; }
    double boneRestX() const { return mBoneRestX; }
    void setBoneRestX(double aValue);
    double boneRestY() const { return mBoneRestY; }
    void setBoneRestY(double aValue);
    double boneRestRotation() const { return mBoneRestRotation; }
    void setBoneRestRotation(double aValue);
    double boneRestPositionMin() const { return -1000000.0; }
    double boneRestPositionMax() const { return 1000000.0; }
    double boneRestRotationMin() const { return -360.0; }
    double boneRestRotationMax() const { return 360.0; }
    void setBoneEnvelopeState(bool aVisible, double aStartX, double aStartY,
                              double aEndX, double aEndY);
    bool boneEnvelopeVisible() const { return mBoneEnvelopeVisible; }
    double boneEnvelopeStartX() const { return mBoneEnvelopeStartX; }
    void setBoneEnvelopeStartX(double aValue);
    double boneEnvelopeStartY() const { return mBoneEnvelopeStartY; }
    void setBoneEnvelopeStartY(double aValue);
    double boneEnvelopeEndX() const { return mBoneEnvelopeEndX; }
    void setBoneEnvelopeEndX(double aValue);
    double boneEnvelopeEndY() const { return mBoneEnvelopeEndY; }
    void setBoneEnvelopeEndY(double aValue);
    double boneEnvelopeMin() const { return 0.0; }
    double boneEnvelopeMax() const { return 100000.0; }
    int selectedBoneId() const;
    bool rigHealthVisible() const { return mRigHealthVisible; }
    bool rigHealthValid() const { return mRigIssues.isEmpty(); }
    bool rigHealthHasError() const;
    int rigIssueCount() const { return mRigIssues.size(); }
    QVariantList rigIssues() const { return mRigIssues; }
    bool legacyRigVisible() const { return mLegacyRigVisible; }
    int legacyRigCount() const { return mLegacyRigCount; }
    bool poseBoneFieldsVisible() const {
        return mTool == ctrl::ToolType_Pose && mPoseBoneHasBone;
    }
    QString poseBoneName() const { return mPoseBoneName; }
    int poseSelectionCount() const { return mPoseSelectionCount; }
    QString poseSelectionText() const;
    bool poseBoneFieldsEnabled() const { return mPoseBoneEditable; }
    QString poseBoneFieldsTip() const;
    bool poseTransformEnabled() const { return mPoseBoneEditable && mPoseSupportsTransform; }
    bool poseIkWeightVisible() const { return mPoseIkWeightVisible; }
    double poseIkWeight() const { return mPoseIkWeight; }
    void setPoseIkWeight(double aValue);
    void setPoseIkWeightState(bool aVisible, double aValue);
    double poseRotate() const { return mPoseRotate; }
    void setPoseRotate(double aValue);
    double posePositionX() const { return mPosePositionX; }
    void setPosePositionX(double aValue);
    double posePositionY() const { return mPosePositionY; }
    void setPosePositionY(double aValue);
    double poseScaleX() const { return mPoseScaleX; }
    void setPoseScaleX(double aValue);
    double poseScaleY() const { return mPoseScaleY; }
    void setPoseScaleY(double aValue);
    double poseRotateMin() const;
    double poseRotateMax() const;
    double poseTranslateMin() const;
    double poseTranslateMax() const;
    double poseScaleMin() const;
    double poseScaleMax() const;
    bool boneLimitVisible() const;
    bool boneLimitEnabled() const { return mBoneLimitEnabled; }
    void setBoneLimitEnabled(bool aEnabled);
    double boneLimitMin() const { return mBoneLimitMin; }
    void setBoneLimitMin(double aValue);
    double boneLimitMax() const { return mBoneLimitMax; }
    void setBoneLimitMax(double aValue);
    int boneLimitRange() const { return 180; }
    bool boneFollowVisible() const;
    QVariantList boneFollowOptions() const { return mBoneFollowOptions; }
    int boneFollowIndex() const { return mBoneFollowIndex; }
    void setBoneFollowIndex(int aIndex);
    double boneFollowWeight() const { return mBoneFollowWeight; }
    void setBoneFollowWeight(double aValue);
    double boneFollowOffset() const { return mBoneFollowOffset; }
    void setBoneFollowOffset(double aValue);
    bool boneIkPoleVisible() const { return mBoneIkPoleVisible; }
    QVariantList boneIkPoleOptions() const { return mBoneIkPoleOptions; }
    int boneIkPoleIndex() const { return mBoneIkPoleIndex; }
    void setBoneIkPoleIndex(int aIndex);
    void setBoneIkPoleState(bool aHasConstraint, int aTargetBoneId, const QVariantList& aBones);
    bool boneParentVisible() const;
    int boneParentIndex() const { return mBoneParentIndex; }
    void setBoneParentIndex(int aIndex);
    void setBoneParentState(bool aHasBone, int aParentBoneId, const QVariantList& aBones);
    bool boneSocketVisible() const { return mBoneSocketVisible; }
    void setBoneSocketState(bool aHasBone, bool aHasSelection);
    Q_INVOKABLE void socketSelection();
    bool boneDuplicateVisible() const { return mBoneDuplicateVisible; }
    void setBoneDuplicateState(bool aVisible);
    Q_INVOKABLE void duplicateBone();
    // The host's push: the selected bone's link plus the whole rig's bones as
    // {id, name} maps. "None" is the model's own first row.
    void setBoneCopyState(
        bool aHasBone, int aTargetBoneId, double aWeight, double aOffsetDeg,
        const QVariantList& aBones
    );
    // The host's push of ctrl::BoneEditor::selectedRotateLimit(). A push never
    // echoes a request back to the editor.
    void setBoneLimitState(bool aHasBone, bool aEnabled, double aMinDeg, double aMaxDeg);
    // The host's push of ctrl::BoneEditor::boneRows() after onBoneListChanged.
    // Each map carries id/name/depth/selected/ikDriven; the model derives the row's
    // IK label so the panel does not spell the chain rule twice.
    void setBoneRows(const QVariantList& aRows, int aSelectedId);
    void setRigHealth(bool aVisible, const QVariantList& aIssues);
    void setLegacyRigState(bool aVisible, int aKeyCount);
    void setPoseBoneState(bool aHasBone, const QString& aName, bool aEditable,
                          bool aSupportsTransform, double aRotateDeg,
                          double aPositionX, double aPositionY,
                          double aScaleX, double aScaleY);
    Q_INVOKABLE void selectBone(int aBoneId, bool aAdditive = false);
    Q_INVOKABLE void selectBoneRange(int aBoneId, bool aAdditive = false);
    Q_INVOKABLE void selectRigIssue(int aBoneId);
    Q_INVOKABLE void commitBoneName(const QString& aName);
    // The host's push of the editor's answer. Ignored when equal, so a stroke's
    // per-frame re-read does not churn every binding in the panel.
    void setWeightsState(const ctrl::bone::WeightState& aState);
    const ctrl::bone::WeightState& weightsState() const { return mWeights; }

    // The five state actions, as one index so the scene has one verb and the
    // host one switch.
    enum WeightAction {
        WeightAction_Bake,
        WeightAction_Rebake,
        WeightAction_Revert,
        WeightAction_Clear,
        WeightAction_Prune,
    };
    Q_ENUM(WeightAction)
    Q_INVOKABLE void requestWeightsAction(int aAction);
    bool srtCreateVisible() const;
    bool srtCentroidVisible() const;
    bool srtGroupMode() const { return mSRTGroup; }
    QString srtGroupStatus() const;
    QString srtGroupRestrictionTip() const;
    void setSRTGroupMode(bool aGroup);
    void setSRTAutoKey(bool aValue);
    bool maskPickersVisible() const;
    bool panelVisible() const { return mTool != ctrl::ToolType_TERM; }

    ToolBrushModel* brush() const { return mBrush; }
    // the ACTIVE tool's brush parameter, or null when the tool has none: the viewport's adjustment
    // HUD reads it (gui::MainDisplayWidget), and nothing else may write through it
    const ctrl::BrushParam* activeBrush() const;

    QVariantList srtChecks() const;
    QVariantList srtCheckValues() const;
    Q_INVOKABLE void setSrtCheck(int aIndex, bool aValue);
    // The four writers behind setSrtCheck. Private: the row set is the SCENE's, so a
    // single index-addressed verb is the only way in and one list stays the one order.
    void setNecessarilyMove(bool aValue);
    void setNecessarilyRotate(bool aValue);
    void setNecessarilyScale(bool aValue);
    void setAdjustPosition(bool aValue);

    double blur() const { return double(mFFD.blur); }
    void setBlur(double aValue);
    QString blurLabel() const;

    bool ffdEditPointsVisible() const;
    bool ffdReady() const { return mFFDView.ready; }
    bool ffdFalloff() const { return mFFD.falloff; }
    void setFFDFalloff(bool aValue);
    double ffdFalloffRadius() const { return double(mFFD.falloffRadius); }
    void setFFDFalloffRadius(double aValue);
    double ffdFalloffRadiusMin() const { return 0.0; }
    double ffdFalloffRadiusMax() const { return 2500.0; }
    double ffdFalloffHardness() const { return double(mFFD.falloffHardness); }
    void setFFDFalloffHardness(double aValue);
    int ffdSelectionShape() const { return int(mFFD.selectionShape); }
    void setFFDSelectionShape(int aShape);
    QVariantList ffdSelectionShapes() const;
    QString ffdTargetText() const;
    QString ffdEmptyText() const;
    QString ffdKeyText() const;
    QString ffdKeyTip() const;
    int ffdSelectionCount() const { return mFFDView.selectedPoints; }
    QString ffdSelectionText() const;
    bool ffdHasSelection() const { return mFFDView.selectedPoints > 0; }
    bool ffdSpacingVisible() const { return mFFDView.ready && mFFDView.activeIsImageGrid; }
    bool ffdCustomMeshVisible() const { return mFFDView.ready && mFFDView.activeIsCustomMesh; }
    int ffdSpacing() const { return mFFDView.imageSpacing; }
    int ffdSpacingMin() const;
    int ffdSpacingMax() const;
    QString ffdCustomMeshText() const;
    bool ffdCanResetSelected() const { return mFFDView.ready && mFFDView.canResetSelected; }
    bool ffdCanResetDeformation() const { return mFFDView.ready && mFFDView.canResetDeformation; }
    void setFFDState(const ctrl::FFDViewState& aState);
    Q_INVOKABLE void requestFFDResetSelected();
    Q_INVOKABLE void requestFFDResetDeformation();
    Q_INVOKABLE void requestFFDSelectAll();
    Q_INVOKABLE void requestFFDClearSelection();
    Q_INVOKABLE void requestFFDSpacing(int aSpacing);
    bool rigVariantsVisible() const { return mRigVariantsVisible; }
    QVariantList rigVariantNames() const;
    int rigVariantIndex() const { return mRigVariantIndex; }
    void setRigVariantIndex(int aIndex);
    bool rigVariantEditing() const { return mRigVariantEditing; }
    QString rigVariantName() const;
    void setRigVariants(const QStringList& aNames, int aIndex, bool aEditing);
    Q_INVOKABLE void duplicateRigVariant();
    Q_INVOKABLE void removeRigVariant();
    Q_INVOKABLE void commitRigVariantName(const QString& aName);
    Q_INVOKABLE void keyRigVariant();

    bool posePresetsVisible() const { return mPosePresetsVisible; }
    // [{label}] in the combo's own shape (a plain string would be an undefined label).
    QVariantList posePresetNames() const;
    const QStringList& posePresetNameList() const { return mPosePresetNames; }
    int posePresetIndex() const { return mPosePresetIndex; }
    void setPosePresetIndex(int aIndex);
    // The host's push after onPosePresetsChanged. The index is preserved by NAME
    // across a list rebuild (a delete shifts the rows, an undo restores them).
    void setPosePresets(const QStringList& aNames, bool aVisible);
    void setPoseClipboardState(bool aCanCopy, bool aCanPaste);
    bool canCopyPose() const { return mCanCopyPose; }
    bool canPastePose() const { return mCanPastePose; }
    Q_INVOKABLE void applyPosePreset();
    Q_INVOKABLE void savePosePreset(const QString& aName);
    Q_INVOKABLE void deletePosePreset();
    Q_INVOKABLE void updatePosePreset();
    Q_INVOKABLE void keyWholePose();
    Q_INVOKABLE void resetPose();
    Q_INVOKABLE void copyPose();
    Q_INVOKABLE void pastePose();
    double weight() const { return double(mPose.diWeight); }
    void setWeight(double aValue);
    QString weightLabel() const;

    QVariantList maskFields() const;
    int maskFieldIndex() const;
    Q_INVOKABLE void setMaskField(int aIndex);
    QString maskFieldLabel() const;
    bool maskPaintable() const { return maskFieldIndex() >= 0; }
    QString maskEmptyText() const;
    // The Mask tool is up AND its target is a LAYER's own matte (not a filter lane's input):
    // the card that offers "Paint this layer's matte" is only redundant in that case.
    bool maskPaintingLayerMask() const {
        return mTool == ctrl::ToolType_Mask && mMask.kind == ctrl::MaskTargetKind_LayerMask;
    }
    bool maskToolActive() const { return mTool == ctrl::ToolType_Mask; }
    core::TimeKeyType maskLane() const { return mMask.lane; }
    core::FilterMaskChannel maskChannel() const { return mMask.channel; }
    // The host's derived target set and the explanation to show when it is empty.
    // Idempotent: it only notifies when the list or the explanation actually moves.
    void setMaskFields(const QVector<MaskField>& aFields, const QString& aEmptyText);
    double maskValue() const { return double(mMask.value); }
    void setMaskValue(double aValue);
    // THE mask keyboard verb: swap the paint value between the two ends, the way every
    // painter swaps its fore/background inks with one key (Photoshop's, Clip Studio's and
    // Krita's X). An in-between value snaps to the far end.
    Q_INVOKABLE void swapMaskValue();
    QString maskValueHint() const;
    double percentMax() const { return 100.0; }

    QString sizeKeyTip() const;
    QString hardnessKeyTip() const;

    // The params, for the host's push to the driver. One accessor per tool rather than
    // a variant, so the host's switch stays a switch and each updateParam overload keeps
    // its own type.
    const ctrl::SRTParam& srtParam() const { return mSRT; }
    const ctrl::FFDParam& ffdParam() const { return mFFD; }
    const ctrl::BoneParam& boneParam() const { return mBone; }
    const ctrl::PoseParam& poseParam() const { return mPose; }
    const ctrl::MeshParam& meshParam() const { return mMesh; }
    const ctrl::MaskParam& maskParam() const { return mMask; }

    // ---- the scene's verbs ---------------------------------------------------
    // A press on a toolbox button. Doing nothing when the type is already up is
    // deliberate: the widget version re-ran setTool() (which RECREATES the editor) when
    // the active tool was pressed again, throwing the editor's state away for no reason.
    // A real change still finalizes the OLD tool and then switches - see ToolWidget.
    Q_INVOKABLE void activate(int aType);
    Q_INVOKABLE void setMode(int aIndex);
    Q_INVOKABLE void requestBoneHidden(int aBoneId, bool aHidden);
    Q_INVOKABLE void requestBoneLocked(int aBoneId, bool aLocked);
    Q_INVOKABLE void requestShowAllBones();
    Q_INVOKABLE void requestUnlockAllBones();
    Q_INVOKABLE void requestHideUnselectedBones();
    // (setMaskTarget / setMaskChannel are above, beside the properties they write;
    // both are Q_INVOKABLE for the scene's combos.)
    // The temporary eyedropper: Alt+click on the canvas samples the field.
    Q_INVOKABLE void sampleMaskValue(double aValue);
    // "Clear mask" - the host owns the driver, so this is a request.
    Q_INVOKABLE void requestClearMask();
    // A filter card's "paint mask" (InspectorViewModel::onMaskPaintRequested) and the
    // card's own Paint: select what is painted, PIN it (the card named it) and switch to
    // the Mask tool in one step, so no caller has to remember the order.
    void beginFilterMaskPaint(core::TimeKeyType aLane, core::FilterMaskChannel aChannel);
    void beginLayerMaskPaint();
    // The [ ] notches, for the ACTIVE tool's brush.
    void adjustBrush(int aSizeSteps, int aHardnessSteps);
    // Ctrl+I while the Mask tool is in hand: ASK for the matte to be inverted. The inspector owns
    // the document edit, so this is a request and the two routes cannot drift.
    void invertMask();
    util::Signaler<void()> onInvertMaskRequested;

signals:
    // The tool changed. The OLD type comes along because the host must finalize it
    // BEFORE it calls Driver::setTool - finalizing is what commits a gesture still in
    // flight, and setTool destroys the editor that holds it.
    void toolChanged(int aOldType, int aNewType);
    // the tool's structure changed (title, modes, which rows are up)
    void stateChanged();
    // the active mode changed (also a param write, so `changed` follows it)
    void modeChanged();
    // a parameter changed: the host pushes the active tool's param and repaints.
    // `changed` is the ONLY cue the host uses to push, so every path that moves the
    // EFFECTIVE target must emit it - not only an explicit chooser choice.
    void changed();
    // the mask chooser's list, labels or current field moved. A list refresh alone is
    // not a param change; `changed` follows only when the effective target moved.
    void maskChanged();
    // The rig outliner's rows or selected bone changed.
    void boneListChanged();
    // Row click and name commit; the host answers with the editor's commands.
    void boneSelectRequested(int aBoneId, bool aAdditive);
    void boneSelectRangeRequested(int aBoneId, bool aAdditive);
    void boneVisibilityRequested(int aBoneId, bool aHidden);
    void boneLockRequested(int aBoneId, bool aLocked);
    void boneShowAllRequested();
    void boneUnlockAllRequested();
    void boneHideUnselectedRequested();
    void rigIssueSelected(int aBoneId);
    void poseBoneChannelRequested(int aChannel, double aValue);
    void boneRenameRequested(const QString& aName);
    void boneRestPositionRequested(int aComponent, double aValue);
    void boneRestRotationRequested(double aValue);
    void boneEnvelopeRequested(int aEnd, int aComponent, double aValue);
    // The three limit controls. enabled/minDeg/maxDeg is the whole state, so the
    // host needs one request shape whatever the user touched.
    void boneLimitChanged();
    void boneRotateLimitRequested(bool aEnabled, double aMinDeg, double aMaxDeg);
    void boneFollowChanged();
    void boneCopyRotationRequested(int aTargetBoneId, double aWeight, double aOffsetDeg);
    void boneIkTargetChanged();
    void boneIkTargetRequested(int aTargetBoneId);
    void boneIkChainRequested(int aChainLength);
    void boneIkPoleChanged();
    void boneIkPoleRequested(int aTargetBoneId);
    void boneParentChanged();
    void boneParentRequested(int aParentBoneId);
    void boneSocketChanged();
    void boneSocketRequested();
    void boneDuplicateChanged();
    void boneDuplicateRequested();
    void rigVariantsChanged();
    void rigVariantSelectRequested(int aIndex);
    void rigVariantDuplicateRequested();
    void rigVariantRemoveRequested();
    void rigVariantRenameRequested(const QString& aName);
    void rigVariantKeyRequested(int aIndex);
    void posePresetsChanged();
    void posePresetApplyRequested(int aIndex);
    void posePresetSaveRequested(const QString& aName);
    void posePresetDeleteRequested(int aIndex);
    void posePresetUpdateRequested(int aIndex);
    void poseKeyWholeRequested();
    void poseResetRequested();
    void poseCopyRequested();
    void posePasteRequested();
    // the authored-weight state or one of its action's availability changed
    void weightsChanged();
    // one of the four state actions was asked for (the host owns the driver)
    void weightsActionRequested(int aAction);
    void driverActiveChanged();
    // every tooltip (they all read the same key map)
    void keyHintsChanged();
    void clearMaskRequested();
    void ffdStateChanged();
    void ffdResetSelectedRequested();
    void ffdResetDeformationRequested();
    void ffdSelectAllRequested();
    void ffdClearSelectionRequested();
    void ffdSpacingRequested(int aSpacing);

private:
    void retargetBrush();
    // The state tooltip's authored count, with a numerus form: the visible line
    // carries no number, so this is the only place the count is worded.
    QString authoredVertexCountText() const;

    ctrl::ToolType mTool = ctrl::ToolType_TERM;
    bool mDriverActive = false;
    ToolKeyHints mKeyHints;

    // One param object per tool, exactly as the widget panels held them: switching
    // tools and coming back keeps the mode, the checkbox states and the brush.
    ctrl::SRTParam mSRT;
    bool mSRTGroup = false;
    ctrl::FFDParam mFFD;
    ctrl::FFDViewState mFFDView;
    ctrl::BoneParam mBone;
    ctrl::PoseParam mPose;
    ToolBoneListModel* mBoneList = nullptr;
    bool mBoneRestVisible = false;
    double mBoneRestX = 0.0;
    double mBoneRestY = 0.0;
    double mBoneRestRotation = 0.0;
    bool mBoneEnvelopeVisible = false;
    double mBoneEnvelopeStartX = 0.0;
    double mBoneEnvelopeStartY = 0.0;
    double mBoneEnvelopeEndX = 0.0;
    double mBoneEnvelopeEndY = 0.0;
    bool mRigHealthVisible = false;
    QVariantList mRigIssues;
    bool mLegacyRigVisible = false;
    int mLegacyRigCount = 0;
    bool mPoseBoneHasBone = false;
    QString mPoseBoneName;
    int mPoseSelectionCount = 0;
    bool mPoseBoneEditable = false;
    bool mPoseSupportsTransform = false;
    bool mPoseIkWeightVisible = false;
    double mPoseIkWeight = 1.0;
    double mPoseRotate = 0.0;
    double mPosePositionX = 0.0;
    double mPosePositionY = 0.0;
    double mPoseScaleX = 1.0;
    double mPoseScaleY = 1.0;
    bool mBoneLimitHasBone = false;
    bool mBoneLimitEnabled = false;
    double mBoneLimitMin = -180.0;
    double mBoneLimitMax = 180.0;
    bool mBoneFollowHasBone = false;
    QVariantList mBoneFollowOptions;
    QVector<int> mBoneFollowIds;
    int mBoneFollowIndex = 0;
    double mBoneFollowWeight = 1.0;
    double mBoneFollowOffset = 0.0;
    bool mBoneIkTargetVisible = false;
    QVariantList mBoneIkTargetOptions;
    QVector<int> mBoneIkTargetIds;
    int mBoneIkTargetIndex = 0;
    bool mBoneIkPoleVisible = false;
    QVariantList mBoneIkPoleOptions;
    QVector<int> mBoneIkPoleIds;
    int mBoneIkPoleIndex = 0;
    bool mBoneParentHasBone = false;
    int mBoneParentIndex = 0;
    bool mBoneSocketVisible = false;
    bool mBoneDuplicateVisible = false;
    bool mRigVariantsVisible = false;
    QStringList mRigVariantNames;
    int mRigVariantIndex = -1;
    bool mRigVariantEditing = false;
    bool mPosePresetsVisible = false;
    bool mCanCopyPose = false;
    bool mCanPastePose = false;
    QStringList mPosePresetNames;
    int mPosePresetIndex = -1;
    ctrl::MeshParam mMesh;
    int findMaskField(ctrl::MaskTargetKind aKind, core::TimeKeyType aLane,
                      core::FilterMaskChannel aChannel) const;
    // THE ONE WRITE OF THE EFFECTIVE TARGET. Every user path and every host-derived
    // re-aim goes through here, so the preference and the param cannot disagree about
    // what the brush writes. Returns true when kind/lane/channel actually moved.
    bool writeMaskTarget(const MaskField& aField);
    // Re-aims the effective target after the offered list changed: the current field
    // when it is still offered, else the remembered field, else the first one. With
    // no fields the brush has NO target (MaskParam::clearTarget), so a stroke cannot
    // write a lane the panel never showed. Returns true when the param moved.
    bool reconcileMaskTarget();

    ctrl::MaskParam mMask;
    // The last effective target, kept while the document cannot offer it (another
    // project's lane, a disabled filter, a matte between keys). The effective target
    // is always one of mMaskFieldEntries or none; this is what comes back when the
    // list offers it again.
    MaskField mMaskRemembered;
    QVector<MaskField> mMaskFieldEntries;
    QString mMaskEmptyText;

    ToolBrushModel* mBrush = nullptr;
    ctrl::bone::WeightState mWeights;
};

} // namespace gui

#endif // GUI_QML_TOOLVIEWMODEL_H
