// The QML tools panel's MODEL contract: the tool registry, every tool's parameters,
// which rows each tool shows, the mask targets, the view settings and the signals the
// host acts on.
//
// The dock itself is verified live and by tests/tools_panel.cpp (the scene); this gate
// keeps the DECISIONS from depending on whether a delegate happened to load. It is the
// tools side of tests/inspector_view_model.cpp, and like that one it needs no widget,
// no project and no GL context.
//
// WHAT IS WORTH PINNING HERE, and why each one is a behaviour rather than a tautology:
//   * the ROW VISIBILITY per mode - the widget panels each re-derived it in their own
//     updateTypeParam, so "the FFD mesh brush hides Opacity", "the pose eraser shows a
//     brush" and "the SR centroid mode swaps three checkboxes for one" were three
//     separate code paths that could (and did) drift;
//   * the brush RETARGETING - one object points at the active tool's copy, and a step
//     taken on the bone brush must not move the pose brush;
//   * the mask's target/channel SEEDING, which is ctrl::MaskParam's own rule (an amount
//     mask starts at 0, a time offset at 1, a matte at 0) and the one thing that makes a
//     fresh mask stroke useful;
//   * the SIGNAL ORDER the host depends on: toolChanged carries the OLD tool because the
//     host finalizes it before Driver::setTool destroys the editor.
//
// harness: Catch2 v3 (QCoreApplication; widget-free model). ONE case: the blocks
// share one ToolViewModel and its cumulative signal counters, so their order is a
// real dependency; splitting them would invent an order contract.
#include <QCoreApplication>
#include <QTextStream>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <cmath>

#include "gui/qml/ToolViewModel.h"
#include "core/SkeletonChannel.h"

namespace {

std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }

QString describe(const QVariantList& aList) {
    QStringList out;
    for (const QVariant& value : aList)
        out << value.toMap().value(QStringLiteral("label")).toString();
    return out.join(QStringLiteral(", "));
}

bool near(double aLhs, double aRhs) { return std::fabs(aLhs - aRhs) < 1.0e-5; }

} // namespace

#define check(ok, what)               \
    do {                              \
        INFO(aeCheckMessage(what));    \
        CHECK(static_cast<bool>(ok));  \
    } while (false)

TEST_CASE("the tools model's contract") {
    gui::ToolViewModel model;

    // ---- signal bookkeeping ----------------------------------------------------
    int toolChangedCount = 0;
    int lastOld = -1;
    int lastNew = -1;
    int changedCount = 0;
    int maskChangedCount = 0;
    int stateCount = 0;
    int modeCount = 0;
    int clearCount = 0;
    int driverCount = 0;
    int lastWeightAction = -1;
    int lastRigIssueBone = -1;
    int lastPoseChannel = -1;
    double lastPoseValue = 0.0;
    QObject::connect(&model, &gui::ToolViewModel::toolChanged, [&](int aOld, int aNew) {
        ++toolChangedCount;
        lastOld = aOld;
        lastNew = aNew;
    });
    QObject::connect(&model, &gui::ToolViewModel::changed, [&]() { ++changedCount; });
    QObject::connect(&model, &gui::ToolViewModel::maskChanged, [&]() { ++maskChangedCount; });
    QObject::connect(&model, &gui::ToolViewModel::stateChanged, [&]() { ++stateCount; });
    QObject::connect(&model, &gui::ToolViewModel::modeChanged, [&]() { ++modeCount; });
    QObject::connect(&model, &gui::ToolViewModel::clearMaskRequested, [&]() { ++clearCount; });
    QObject::connect(&model, &gui::ToolViewModel::driverActiveChanged, [&]() { ++driverCount; });
    QObject::connect(
        &model, &gui::ToolViewModel::weightsActionRequested,
        [&](int aAction) { lastWeightAction = aAction; }
    );
    QObject::connect(
        &model, &gui::ToolViewModel::rigIssueSelected,
        [&](int aBoneId) { lastRigIssueBone = aBoneId; }
    );
    QObject::connect(
        &model, &gui::ToolViewModel::poseBoneChannelRequested,
        [&](int aChannel, double aValue) { lastPoseChannel = aChannel; lastPoseValue = aValue; }
    );

    // ---- the tool registry -----------------------------------------------------
    const QVariantList tools = model.tools();
    check(tools.size() == 7, QStringLiteral("the toolbox has seven tools (%1)").arg(tools.size()));
    for (int i = 0; i < tools.size(); ++i) {
        const QVariantMap entry = tools.at(i).toMap();
        check(entry.value(QStringLiteral("type")).toInt() == i,
              QStringLiteral("tool %1 is ctrl::ToolType %1 in the dock's order").arg(i));
        check(!entry.value(QStringLiteral("icon")).toString().isEmpty(),
              QStringLiteral("tool %1 has an icon").arg(i));
        check(!entry.value(QStringLiteral("name")).toString().isEmpty(),
              QStringLiteral("tool %1 has a name").arg(i));
    }
    check(tools.at(6).toMap().value(QStringLiteral("name")).toString() == QStringLiteral("Mask paint"),
          QStringLiteral("the seventh tool is the mask paint tool"));

    // ---- no tool yet -----------------------------------------------------------
    check(model.tool() == int(ctrl::ToolType_TERM), QStringLiteral("the dock opens with no tool"));
    check(!model.panelVisible(), QStringLiteral("and no tool panel"));
    check(model.title().isEmpty(), QStringLiteral("the heading is empty with no tool"));
    check(model.modes().isEmpty(), QStringLiteral("and there are no modes"));
    check(model.modeIndex() == -1, QStringLiteral("modeIndex reports -1 with no tool"));
    check(!model.driverActive(), QStringLiteral("no driver yet, so the toolbox is disabled"));
    model.setDriverActive(true);
    model.setDriverActive(true);
    check(driverCount == 1, QStringLiteral("driverActive notifies ONCE for a repeated value (%1)").arg(driverCount));

    // ---- SR transform ----------------------------------------------------------
    model.activate(int(ctrl::ToolType_SRT));
    check(toolChangedCount == 1 && lastOld == int(ctrl::ToolType_TERM)
              && lastNew == int(ctrl::ToolType_SRT),
          QStringLiteral("activate reports (old, new) = (no tool, SRT)"));
    check(stateCount >= 1, QStringLiteral("and a structural change"));
    check(changedCount == 0, QStringLiteral("activating a tool is not a PARAM change"));
    check(model.title() == QStringLiteral("Transform"), QStringLiteral("the heading names the tool"));
    check(describe(model.modes()) == QStringLiteral("Transform, Move Centroid"),
          QStringLiteral("SRT's two modes: %1").arg(describe(model.modes())));
    check(model.modeIndex() == 0, QStringLiteral("it opens in Transform mode"));
    check(model.modeName() == QStringLiteral("Transform"), QStringLiteral("and the mode caption agrees"));
    check(model.srtCreateVisible() && !model.srtCentroidVisible(),
          QStringLiteral("Transform mode shows the key-creation toggles"));

    const QVariantList checks = model.srtChecks();
    check(checks.size() == 4, QStringLiteral("four toggle rows (%1)").arg(checks.size()));
    check(checks.at(0).toMap().value(QStringLiteral("label")).toString() == QStringLiteral("Always key Move"),
          QStringLiteral("the first toggle is Always key Move"));
    check(checks.at(3).toMap().value(QStringLiteral("label")).toString() == QStringLiteral("Adjust centroid position"),
          QStringLiteral("the fourth is Adjust centroid position"));
    check(checks.at(3).toMap().value(QStringLiteral("key")).toString() == QStringLiteral("centroid"),
          QStringLiteral("and it is the CENTROID family"));
    check(!checks.at(0).toMap().value(QStringLiteral("tip")).toString().isEmpty(),
          QStringLiteral("every toggle carries its tooltip"));
    QVariantList values = model.srtCheckValues();
    check(values.size() == 4 && !values.at(0).toBool() && !values.at(1).toBool()
              && !values.at(2).toBool() && values.at(3).toBool(),
          QStringLiteral("the defaults are the three unticked key toggles and the ticked centroid offset"));

    const int beforeToggle = changedCount;
    model.setSrtCheck(0, true);
    values = model.srtCheckValues();
    check(values.at(0).toBool() && model.srtParam().necessarilyMove,
          QStringLiteral("ticking a row writes the param"));
    check(changedCount == beforeToggle + 1, QStringLiteral("and notifies once"));
    model.setSrtCheck(0, true);
    check(changedCount == beforeToggle + 1, QStringLiteral("writing the same value notifies nothing"));
    model.setSrtCheck(3, false);
    check(!model.srtParam().adjustPosition, QStringLiteral("only Always key Move is on"));

    model.setMode(1);
    check(model.modeIndex() == 1 && model.modeName() == QStringLiteral("Move Centroid"),
          QStringLiteral("the mode switches to Move Centroid"));
    check(model.srtCentroidVisible() && !model.srtCreateVisible(),
          QStringLiteral("and the row set follows the mode"));
    check(model.srtParam().mode == 1, QStringLiteral("the param carries the mode"));
    check(modeCount >= 1, QStringLiteral("a mode change notifies"));
    model.setMode(1);
    check(model.srtParam().mode == 1, QStringLiteral("re-selecting the same mode is harmless"));

    model.setMode(0);
    check(model.modes().size() == 2 && model.modeIndex() == 0,
          QStringLiteral("Transform has exactly two peer modes"));
    // The Alt-drag pivot hint is the CENTROID toggle's hover help, not a line under the
    // toggles: the copy lives where the gesture belongs, and a screen reader hears it
    // through the checkbox's description (tests/tooltip_copy.cpp gates that route).
    check(checks.at(3).toMap().value(QStringLiteral("tip")).toString().contains(QStringLiteral("Alt-drag")),
          QStringLiteral("the centroid toggle documents the Alt-drag pivot gesture"));
    model.setSRTAutoKey(true);
    check(model.srtParam().autoKey,
          QStringLiteral("the global auto-key state reaches the SRT param"));
    model.setSRTAutoKey(false);
    model.setMode(1);

    // A multi-root Transform selection uses the exact group transform: Move
    // Centroid remains single-target, while Rotation/Scale key forcing is a
    // real group option and the status copy states no false restriction.
    {
        check(model.srtParam().mode == 1, QStringLiteral("centroid mode is active before group"));
        const int changedBefore = changedCount;
        model.setSRTGroupMode(true);
        check(model.srtGroupMode(), QStringLiteral("group mode is published"));
        check(model.srtParam().mode == 0 && model.modeIndex() == 0,
              QStringLiteral("entering group mode forces the Transform mode"));
        check(changedCount > changedBefore,
              QStringLiteral("the forced mode is a param change the host pushes"));
        check(describe(model.modes()) == QStringLiteral("Transform"),
              QStringLiteral("Move Centroid is not offered for a group: %1").arg(describe(model.modes())));
        check(model.srtGroupStatus() == QStringLiteral("Multiple layers selected; Alt-drag the pivot"),
              QStringLiteral("the status line is honest group copy (%1)").arg(model.srtGroupStatus()));
        check(model.srtGroupStatus().contains(QStringLiteral("Alt-drag")),
              QStringLiteral("the group status documents the Alt pivot gesture"));
        check(!model.srtGroupStatus().contains(QStringLiteral("move only"), Qt::CaseInsensitive),
              QStringLiteral("no false move-only status remains"));
        check(!model.srtGroupRestrictionTip().contains(QStringLiteral("Only translation")),
              QStringLiteral("no stale translation-only restriction tip remains"));
        check(model.srtGroupRestrictionTip().contains(QStringLiteral("Move Centroid")),
              QStringLiteral("the remaining group restriction is the single-target centroid mode"));
        model.setMode(1);
        check(model.modeIndex() == 0 && model.srtParam().mode == 0,
              QStringLiteral("setMode refuses Move Centroid in group mode"));
        model.setSrtCheck(1, true);
        model.setSrtCheck(2, true);
        check(model.srtParam().necessarilyRotate && model.srtParam().necessarilyScale,
              QStringLiteral("Always key Rotation/Scale are usable in group mode"));
        model.setSrtCheck(1, false);
        model.setSrtCheck(2, false);
        model.setSRTGroupMode(false);
        check(!model.srtGroupMode()
                  && describe(model.modes()) == QStringLiteral("Transform, Move Centroid"),
              QStringLiteral("leaving group mode restores both modes"));
        model.setMode(1);
    }

    // ---- bone ------------------------------------------------------------------
    model.activate(int(ctrl::ToolType_Bone));
    check(model.title() == QStringLiteral("Bone editor"), QStringLiteral("bone: heading"));
    check(!model.rigHealthVisible() && !model.legacyRigVisible(),
          QStringLiteral("rig health and legacy guidance start hidden"));
    model.setRigHealth(true, QVariantList());
    check(model.rigHealthVisible() && model.rigHealthValid() && model.rigIssueCount() == 0,
          QStringLiteral("a healthy rest rig reports valid"));
    QVariantMap issue;
    issue.insert(QStringLiteral("severity"), QStringLiteral("error"));
    issue.insert(QStringLiteral("message"), QStringLiteral("Broken IK target"));
    issue.insert(QStringLiteral("boneId"), 42);
    model.setRigHealth(true, QVariantList{issue});
    check(!model.rigHealthValid() && model.rigHealthHasError() && model.rigIssueCount() == 1,
          QStringLiteral("rig issues expose count and error severity"));
    model.selectRigIssue(42);
    check(lastRigIssueBone == 42, QStringLiteral("selecting an issue asks for its bone"));
    model.setLegacyRigState(true, 3);
    check(model.legacyRigVisible() && model.legacyRigCount() == 3,
          QStringLiteral("legacy multi-pose guidance carries its BoneKey count"));
    model.setRigHealth(false, QVariantList());
    model.setLegacyRigState(false, 0);
    check(!model.rigHealthVisible() && !model.legacyRigVisible(),
          QStringLiteral("rig guidance clears with the target"));
    QVariantMap poseBone;
    poseBone.insert(QStringLiteral("id"), 7);
    poseBone.insert(QStringLiteral("name"), QStringLiteral("Hand"));
    poseBone.insert(QStringLiteral("depth"), 1);
    poseBone.insert(QStringLiteral("selected"), true);
    poseBone.insert(QStringLiteral("ikDriven"), false);
    poseBone.insert(QStringLiteral("ikText"), QString());
    model.setBoneRows(QVariantList{poseBone}, 7);
    model.activate(int(ctrl::ToolType_Pose));
    check(model.boneListVisible(), QStringLiteral("the Pose tool shows the rig outliner"));
    check(!model.boneNameEditable(), QStringLiteral("but pose bones are not renamed as rest data"));
    model.setPoseBoneState(true, QStringLiteral("Hand"), true, true, 30.0, 4.0, -2.0, 1.5, 0.75);
    check(model.poseBoneFieldsVisible() && model.poseBoneFieldsEnabled()
              && model.poseTransformEnabled() && model.poseRotate() == 30.0
              && model.posePositionX() == 4.0 && model.poseScaleY() == 0.75,
          QStringLiteral("the selected pose bone publishes precise channel values"));
    model.setPoseIkWeightState(true, 0.35);
    check(model.poseIkWeightVisible() && std::abs(model.poseIkWeight() - 0.35) < 1e-6,
          QStringLiteral("an IK effector publishes its animatable weight"));
    model.setPoseIkWeight(0.6);
    check(lastPoseChannel == core::SkeletonChannel_IkWeight && std::abs(lastPoseValue - 0.6) < 1e-6,
          QStringLiteral("the IK weight field requests the semantic channel"));
    model.setPoseIkWeightState(false, 1.0);
    model.setPoseRotate(45.0);
    check(lastPoseChannel == core::SkeletonChannel_Rotate
              && std::abs(lastPoseValue - 0.7853982) < 1e-4,
          QStringLiteral("a rotation field edit requests radians"));
    model.setPosePositionX(9.0);
    check(lastPoseChannel == core::SkeletonChannel_TranslateX && lastPoseValue == 9.0,
          QStringLiteral("a position field edit requests its channel"));
    model.setPoseBoneState(false, QString(), false, false, 0.0, 0.0, 0.0, 1.0, 1.0);
    model.setBoneLimitState(true, true, -30.0, 45.0);
    check(!model.boneLimitVisible(), QStringLiteral("rest-rig controls stay hidden in Pose"));
    check(model.constraintsToggleVisible() && model.showConstraints(),
          QStringLiteral("Pose offers the constraint overlay and starts visible"));
    model.setShowConstraints(false);
    check(!model.poseParam().showConstraints,
          QStringLiteral("the Pose overlay toggle writes the Pose parameter"));
    check(!model.onionSkin() && model.onionSkinBefore() == 1 && model.onionSkinAfter() == 1,
          QStringLiteral("Pose onion skin starts off with one frame on each side"));
    model.setPosePresets({QStringLiteral("Rest")}, true);
    check(model.onionSkinVisible(), QStringLiteral("and is offered on a rest-rig Pose tool"));
    model.setOnionSkin(true);
    model.setOnionSkinBefore(9);
    model.setOnionSkinAfter(-3);
    check(model.poseParam().onionSkin && model.onionSkinBefore() == 5 && model.onionSkinAfter() == 0,
          QStringLiteral("onion-skin counts clamp to the supported range"));
    model.activate(int(ctrl::ToolType_Bone));
    check(model.constraintsToggleVisible() && model.showConstraints(),
          QStringLiteral("Bone keeps an independent overlay toggle"));
    check(!model.onionSkinVisible(), QStringLiteral("Bone hides animation onion skin"));
    model.setShowConstraints(false);
    check(!model.boneParam().showConstraints,
          QStringLiteral("the Bone overlay toggle writes the Bone parameter"));
    model.activate(int(ctrl::ToolType_Pose));
    check(!model.showConstraints(),
          QStringLiteral("switching back restores Pose's own overlay choice"));
    model.activate(int(ctrl::ToolType_Bone));
    model.setBoneRows(QVariantList(), 0);
    check(model.modes().size() == 8, QStringLiteral("bone: eight modes (%1)").arg(model.modes().size()));
    check(model.modeIndex() == int(ctrl::BoneEditMode_Create), QStringLiteral("bone: opens on Add bones"));
    check(!model.brushVisible(), QStringLiteral("bone: Add bones has no brush"));
    check(!model.blurVisible() && !model.weightVisible(), QStringLiteral("bone: no blur and no weight"));
    check(near(model.brush()->radius(), 50.0), QStringLiteral("bone: the brush points at the BONE copy (50)"));

    model.setMode(int(ctrl::BoneEditMode_PaintInfl));
    check(model.brushVisible(), QStringLiteral("bone: Envelope brush shows the brush"));
    check(model.modeName() == QStringLiteral("Envelope brush"), QStringLiteral("bone: the caption names it"));
    check(model.envelopeBrushVisible(), QStringLiteral("bone: the Value row is offered"));
    check(near(model.envelopeValue(), 50.0), QStringLiteral("bone: the envelope brush starts at value 50"));
    model.setEnvelopeValue(123.0);
    check(near(model.envelopeValue(), 123.0) && near(model.boneParam().envelopeValue, 123.0),
          QStringLiteral("bone: the Value row reaches the param"));
    model.setEnvelopeValue(2000.0);
    check(near(model.envelopeValue(), model.envelopeValueMax()),
          QStringLiteral("bone: Value clamps at its maximum (%1)").arg(model.envelopeValueMax()));
    model.setEnvelopeValue(50.0);
    // NOT shown: nothing in ctrl/bone reads BrushParam::opacity (the influence weight is
    // `stamp.amount * falloff` alone), so the row would do nothing.
    check(!model.opacityVisible(), QStringLiteral("bone: no Opacity row (the influence brush ignores it)"));
    model.brush()->setRadius(123.0);
    model.brush()->setHardness(0.6);
    check(near(model.boneParam().brush.radius, 123.0), QStringLiteral("bone: the write lands on the bone param"));
    check(near(model.poseParam().brush.radius, 200.0),
          QStringLiteral("bone: and the pose brush is untouched (%1)").arg(model.poseParam().brush.radius));

    // ---- paint weights: the state panel and its four actions --------------------
    model.setMode(6);
    check(model.modeName() == QStringLiteral("Paint weights"), QStringLiteral("bone: Paint weights is the seventh mode"));
    check(model.modeIndex() == 6, QStringLiteral("bone: the weights index is 6 in the seven-entry row"));
    check(!model.envelopeBrushVisible(), QStringLiteral("bone: the envelope Value row is gone on weights"));
    check(model.brushVisible(), QStringLiteral("weights: the shared brush is shown"));
    check(model.weightHeatmapVisible(), QStringLiteral("weights: the heatmap toggle is offered"));
    check(model.weightsStateVisible(), QStringLiteral("weights: the state panel is shown"));
    check(model.weightsState().kind == ctrl::bone::WeightState::Kind_None,
          QStringLiteral("weights: the model starts from the editor's empty state"));
    check(model.weightsStateText() == QStringLiteral("No bone key"),
          QStringLiteral("weights: the empty state is a status word, not a sentence"));
    check(model.weightsStateRole() == QStringLiteral("none"),
          QStringLiteral("weights: the empty state has no status ink"));
    check(!model.brushEnabled() && !model.weightsBakeVisible() && !model.weightsActionsVisible(),
          QStringLiteral("weights: no actions before a bone is selected"));
    {
        ctrl::bone::WeightState state;
        state.kind = ctrl::bone::WeightState::Kind_Envelope;
        state.boneIndex = 2;
        state.liveNodes = 3;
        model.setWeightsState(state);
        check(model.weightsStateText() == QStringLiteral("Envelope"),
              QStringLiteral("weights: the envelope state is named"));
        check(model.weightsStateRole() == QStringLiteral("envelope"),
              QStringLiteral("weights: and gets the neutral status ink"));
        check(model.weightsStateTip().contains(QStringLiteral("bakes")),
              QStringLiteral("weights: the explanation lives in the state tooltip"));
        check(model.weightsBakeVisible() && model.weightsBakeEnabled(),
              QStringLiteral("weights: an envelope bone offers an enabled Bake"));
        check(!model.weightsRebakeVisible() && !model.weightsClearVisible(),
              QStringLiteral("weights: and no baked-field actions"));
        check(!model.weightsPruneVisible(),
              QStringLiteral("weights: no cleanup while the owner has no authored data"));
        lastWeightAction = -1;
        model.requestWeightsAction(int(gui::ToolViewModel::WeightAction_Prune));
        check(lastWeightAction == -1,
              QStringLiteral("weights: and a request for it is refused"));
        check(model.brushEnabled() && model.weightsPaintEnabled(),
              QStringLiteral("weights: the brush is enabled on an envelope bone (its first stroke bakes)"));
        const int before = model.weightPaintMode();
        model.setWeightPaintMode(int(ctrl::WeightPaint_Replace));
        check(model.weightPaintMode() == int(ctrl::WeightPaint_Replace)
                  && model.boneParam().weightMode == ctrl::WeightPaint_Replace,
              QStringLiteral("weights: the chooser writes the shared param"));
        model.setWeightPaintMode(before);
    }
    {
        // The cleanup is owner-wide: a baked field for ANOTHER bone must not hide
        // it while the selected bone is still Envelope.
        ctrl::bone::WeightState state;
        state.kind = ctrl::bone::WeightState::Kind_Envelope;
        state.boneIndex = 3;
        state.liveNodes = 1;
        state.hasAuthoredData = true;
        model.setWeightsState(state);
        check(model.weightsPruneVisible() && model.weightsPruneEnabled(),
              QStringLiteral("weights: an envelope bone still offers the owner-wide cleanup"));
        check(!model.weightsRebakeVisible(),
              QStringLiteral("weights: without pretending the selected bone is baked"));
        lastWeightAction = -1;
        model.requestWeightsAction(int(gui::ToolViewModel::WeightAction_Prune));
        check(lastWeightAction == int(gui::ToolViewModel::WeightAction_Prune),
              QStringLiteral("weights: and the cleanup request reaches the host"));
    }
    {
        ctrl::bone::WeightState state;
        state.kind = ctrl::bone::WeightState::Kind_Baked;
        state.boneIndex = 0;
        state.bakedNodes = 2;
        state.bakedVertices = 12;
        state.meshMismatch = true;
        state.hasAuthoredData = true;
        model.setWeightsState(state);
        check(model.weightsStateText() == QStringLiteral("Baked"),
              QStringLiteral("weights: the baked state is one word (%1)").arg(model.weightsStateText()));
        check(!model.weightsStateText().contains(QStringLiteral("·")),
              QStringLiteral("weights: the state is not a dot-separated token (%1)")
                  .arg(model.weightsStateText()));
        // The count is a diagnostic, not a state: it belongs to the tooltip, where
        // a reader can ask for it, never to the row.
        check(model.weightsStateTip().contains(QStringLiteral("12"))
                  && model.weightsStateTip().contains(QStringLiteral("vert")),
              QStringLiteral("weights: the authored count is in the state tooltip (%1)")
                  .arg(model.weightsStateTip()));
        check(model.weightsStateRole() == QStringLiteral("baked"),
              QStringLiteral("weights: and gets the authored status ink"));
        check(model.weightsRebakeVisible() && model.weightsRevertVisible() && model.weightsClearVisible(),
              QStringLiteral("weights: a baked bone offers Rebake/Revert/Clear"));
        check(!model.weightsBakeVisible(),
              QStringLiteral("weights: and Bake is not offered (it would do nothing)"));
        check(model.brushEnabled() && model.weightsPaintEnabled(),
              QStringLiteral("weights: the brush is enabled on a baked field"));
        check(model.weightsMeshWarningVisible(),
              QStringLiteral("weights: a mesh-signature mismatch is surfaced"));
        check(model.weightsPruneVisible() && model.weightsPruneEnabled(),
              QStringLiteral("weights: a baked owner offers the owner-wide cleanup"));
        lastWeightAction = -1;
        model.requestWeightsAction(int(gui::ToolViewModel::WeightAction_Prune));
        check(lastWeightAction == int(gui::ToolViewModel::WeightAction_Prune),
              QStringLiteral("weights: and the cleanup reaches the host"));
    }
    {
        ctrl::bone::WeightState state;
        state.kind = ctrl::bone::WeightState::Kind_Mixed;
        state.hasAuthoredData = true;
        state.bakedNodes = 1;
        state.liveNodes = 2;
        state.bakedVertices = 5;
        model.setWeightsState(state);
        check(model.weightsStateText() == QStringLiteral("Partly baked"),
              QStringLiteral("weights: a mixed rig names the state in words (%1)").arg(model.weightsStateText()));
        check(model.weightsStateTip().contains(QStringLiteral("2"))
                  && model.weightsStateTip().contains(QStringLiteral("layer")),
              QStringLiteral("weights: and counts the nodes still live in its tooltip (%1)")
                  .arg(model.weightsStateTip()));
        check(model.weightsBakeVisible() && model.weightsBakeEnabled(),
              QStringLiteral("weights: a mixed rig offers Bake for its live layers"));
        check(model.weightsRebakeVisible() && model.weightsClearVisible(),
              QStringLiteral("weights: and the baked-field actions"));
    }
    {
        // The selection narrowed the panel to some layers: the state word stays
        // one word, and the tooltip says it describes the selected layers.
        ctrl::bone::WeightState state;
        state.kind = ctrl::bone::WeightState::Kind_Baked;
        state.bakedNodes = 2;
        state.bakedVertices = 7;
        state.scoped = true;
        model.setWeightsState(state);
        check(model.weightsStateText() == QStringLiteral("Baked"),
              QStringLiteral("weights: a scoped baked state is still one word"));
        check(model.weightsStateTip().contains(QStringLiteral("selected")),
              QStringLiteral("weights: the scoped tooltip names the selected layers (%1)")
                  .arg(model.weightsStateTip()));
    }
    {
        ctrl::bone::WeightState state;
        state.kind = ctrl::bone::WeightState::Kind_OutsideSelection;
        state.scoped = true;
        state.outsideNodes = 2;
        model.setWeightsState(state);
        check(model.weightsStateText() == QStringLiteral("Not in this rig"),
              QStringLiteral("weights: an out-of-rig selection is its own state"));
        check(model.weightsStateRole() == QStringLiteral("outside"),
              QStringLiteral("weights: with warning ink"));
        check(!model.weightsActionsVisible() && !model.weightsBakeVisible()
                  && !model.weightsPaintEnabled(),
              QStringLiteral("weights: and no actions (nothing this rig skins is selected)"));
        check(model.weightsStateTip().contains(QStringLiteral("not skinned")),
              QStringLiteral("weights: the tooltip says why (%1)").arg(model.weightsStateTip()));
    }
    {
        // A PARTIAL out-of-rig selection still edits the in-rig layers; the error
        // line names what was ignored instead of hiding it.
        ctrl::bone::WeightState state;
        state.kind = ctrl::bone::WeightState::Kind_Baked;
        state.bakedNodes = 1;
        state.bakedVertices = 3;
        state.outsideNodes = 2;
        model.setWeightsState(state);
        check(model.weightsActionsVisible() && model.weightsPaintEnabled(),
              QStringLiteral("weights: the in-rig part of a partial selection is editable"));
        check(model.weightsError().contains(QStringLiteral("outside"))
                  && model.weightsError().contains(QStringLiteral("2")),
              QStringLiteral("weights: and the ignored count is explained (%1)").arg(model.weightsError()));
    }
    model.setWeightsState(ctrl::bone::WeightState());
    model.setMode(int(ctrl::BoneEditMode_PaintInfl));
    check(!model.weightsStateVisible(), QStringLiteral("weights: leaving the mode hides the state panel"));
    check(model.brushEnabled(), QStringLiteral("weights: the brush enablement does not leak into other modes"));

    // the [ ] notches, on the ACTIVE tool's brush
    model.adjustBrush(+1, -1);
    check(near(model.brush()->radius(), 123.0 * 1.1),
          QStringLiteral("one size notch is x1.1 (%1)").arg(model.brush()->radius()));

    // THE KEYBOARD'S NOTCH IS THE ONLY STEP LAW LEFT. The Alt drag used to come through here with a
    // sqrt(radius) "equal effort" step; it now writes ABSOLUTE values from brush-core's dial through
    // ctrl::BrushDrag (the library pins the law in tests/tst_dial.cpp; tests/brush_stroke.cpp [5]
    // pins only this tree's unit and range), and the drag no longer has a step size at all. What
    // remains below is the notch: one press, one x1.1 (checked above) and 5 points.
    check(near(model.brush()->radius(), 123.0 * 1.1),
          QStringLiteral("the size notch is the whole story: %1").arg(model.brush()->radius()));
    check(near(model.brush()->hardness(), 0.55), QStringLiteral("one hardness notch is 5 %% (%1)")
                                                    .arg(model.brush()->hardness()));

    // ---- pose ------------------------------------------------------------------
    model.activate(int(ctrl::ToolType_Pose));
    check(model.title() == QStringLiteral("Pose editor"), QStringLiteral("pose: heading"));
    check(model.modes().size() == 5, QStringLiteral("pose: five modes (%1)").arg(model.modes().size()));
    check(describe(model.modes())
              == QStringLiteral("Rotate bone, Move bone, Scale bone, Pull bones, Erase bone pose"),
          QStringLiteral("pose: the transform gestures come first: %1").arg(describe(model.modes())));
    check(!model.weightVisible() && !model.brushVisible(),
          QStringLiteral("pose: Rotate bone shows neither the weight nor the brush"));
    model.setMode(1);
    check(model.modeIndex() == 1 && model.poseParam().mode == ctrl::PoseEditMode_Translate,
          QStringLiteral("pose: row 2 is the translate gesture, not the enum value"));
    model.setMode(2);
    check(model.poseParam().mode == ctrl::PoseEditMode_Scale,
          QStringLiteral("pose: row 3 is the scale gesture"));
    model.setMode(3);
    check(model.poseParam().mode == ctrl::PoseEditMode_Draw,
          QStringLiteral("pose: row 4 maps to the pull mode"));
    check(model.weightVisible() && !model.brushVisible(),
          QStringLiteral("pose: Pull bones shows the WEIGHT only"));
    check(model.weightLabel() == QStringLiteral("Weight"), QStringLiteral("pose: the row is named Weight"));
    model.setWeight(0.4);
    check(near(model.poseParam().diWeight, 0.4), QStringLiteral("pose: the weight writes the param"));
    model.setWeight(4.0);
    check(near(model.poseParam().diWeight, 1.0), QStringLiteral("pose: and it clamps at 1"));
    model.setMode(4);
    check(model.brushVisible() && !model.weightVisible(),
          QStringLiteral("pose: Erase shows the BRUSH only"));
    check(model.poseParam().mode == ctrl::PoseEditMode_Erase,
          QStringLiteral("pose: row 5 is the erase mode"));
    check(near(model.poseParam().brush.radius, 200.0), QStringLiteral("pose: still its own brush"));
    check(!model.opacityVisible(), QStringLiteral("pose: no Opacity row either (the erase brush ignores it)"));

    // ---- mesh ------------------------------------------------------------------
    model.activate(int(ctrl::ToolType_Mesh));
    check(model.title() == QStringLiteral("Mesh editor") && model.modes().size() == 3,
          QStringLiteral("mesh: heading and three modes"));
    check(!model.brushVisible() && !model.blurVisible() && !model.weightVisible(),
          QStringLiteral("mesh: no parameter rows at all"));
    model.setMode(2);
    check(model.meshParam().mode == 2, QStringLiteral("mesh: the mode writes the param"));

    // ---- FFD -------------------------------------------------------------------
    model.activate(int(ctrl::ToolType_FFD));
    check(model.title() == QStringLiteral("FFD"), QStringLiteral("ffd: heading"));
    check(model.modeIndex() == 0, QStringLiteral("ffd: opens on Edit points"));
    check(describe(model.modes())
              == QStringLiteral("Edit points, Deform brush, Smooth deformations, Erase deformations"),
          QStringLiteral("ffd: Edit points leads, Deform brush is second, Smooth sits before Erase (%1)")
              .arg(describe(model.modes())));
    check(model.modeName() == QStringLiteral("Edit points"), QStringLiteral("ffd: caption names Edit points"));
    check(model.ffdEditPointsVisible(), QStringLiteral("ffd: Edit points panel is up"));
    check(!model.brushVisible() && !model.blurVisible() && !model.strengthBrush(),
          QStringLiteral("ffd: Edit points shows neither brush nor blur"));
    check(model.activeBrush() == nullptr,
          QStringLiteral("ffd: Edit points has no brush dial (Alt+right is not a hidden resize)"));
    check(model.ffdFalloff(), QStringLiteral("ffd: Falloff defaults on"));
    check(near(model.ffdFalloffRadius(), 96.0), QStringLiteral("ffd: default falloff radius is 96 px (%1)")
                                                  .arg(model.ffdFalloffRadius()));
    check(near(model.ffdFalloffHardness(), 0.5), QStringLiteral("ffd: default falloff hardness is 50%%"));
    check(model.ffdSelectionShape() == int(ctrl::FFDParam::Selection_Box),
          QStringLiteral("ffd: default selection shape is Box"));
    check(model.ffdSelectionShapes().size() == 2
              && model.ffdSelectionShapes().at(0).toMap().value(QStringLiteral("label")).toString()
                     == QStringLiteral("Box")
              && model.ffdSelectionShapes().at(1).toMap().value(QStringLiteral("label")).toString()
                     == QStringLiteral("Lasso"),
          QStringLiteral("ffd: Box/Lasso selector options"));
    model.setFFDFalloff(false);
    check(!model.ffdParam().falloff && !model.ffdFalloff(),
          QStringLiteral("ffd: turning Falloff off writes the param"));
    model.setFFDFalloff(true);
    model.setFFDFalloffRadius(140.0);
    check(near(model.ffdParam().falloffRadius, 140.0), QStringLiteral("ffd: radius writes the param"));
    model.setFFDFalloffRadius(5000.0);
    check(near(model.ffdFalloffRadius(), model.ffdFalloffRadiusMax()),
          QStringLiteral("ffd: radius clamps at its maximum"));
    model.setFFDFalloffRadius(96.0);
    model.setFFDFalloffHardness(0.25);
    check(near(model.ffdParam().falloffHardness, 0.25),
          QStringLiteral("ffd: hardness writes the param"));
    model.setFFDFalloffHardness(2.0);
    check(near(model.ffdFalloffHardness(), 1.0), QStringLiteral("ffd: hardness clamps at 1"));
    model.setFFDFalloffHardness(0.5);
    model.setFFDSelectionShape(int(ctrl::FFDParam::Selection_Lasso));
    check(model.ffdParam().selectionShape == ctrl::FFDParam::Selection_Lasso,
          QStringLiteral("ffd: shape writes the param"));

    // Host-pushed Edit points state: terse target/key/selection text, empty states,
    // reset availability and the action requests the host handles.
    {
        int resetSelected = 0;
        int resetDeformation = 0;
        int selectAll = 0;
        int clearSelection = 0;
        int spacingRequested = -1;
        QObject::connect(&model, &gui::ToolViewModel::ffdResetSelectedRequested,
                         [&]() { ++resetSelected; });
        QObject::connect(&model, &gui::ToolViewModel::ffdResetDeformationRequested,
                         [&]() { ++resetDeformation; });
        QObject::connect(&model, &gui::ToolViewModel::ffdSelectAllRequested,
                         [&]() { ++selectAll; });
        QObject::connect(&model, &gui::ToolViewModel::ffdClearSelectionRequested,
                         [&]() { ++clearSelection; });
        QObject::connect(&model, &gui::ToolViewModel::ffdSpacingRequested,
                         [&](int aSpacing) { spacingRequested = aSpacing; });

        check(model.ffdEmptyText() == QStringLiteral("Select a layer with artwork to deform."),
              QStringLiteral("ffd: no tree selection has the select-a-layer empty state (%1)")
                  .arg(model.ffdEmptyText()));
        model.requestFFDResetSelected();
        model.requestFFDResetDeformation();
        check(resetSelected == 0 && resetDeformation == 0,
              QStringLiteral("ffd: no target, no reset request"));

        ctrl::FFDViewState state;
        state.hasTreeSelection = true;
        state.ready = false;
        model.setFFDState(state);
        check(model.ffdEmptyText() == QStringLiteral("The selected layers have no deformable artwork."),
              QStringLiteral("ffd: a non-mesh selection names the empty state (%1)")
                  .arg(model.ffdEmptyText()));
        check(model.ffdTargetText().isEmpty() && model.ffdKeyText().isEmpty(),
              QStringLiteral("ffd: no target, no status rows"));

        state.ready = true;
        state.targetCount = 1;
        state.targetName = QStringLiteral("Hip");
        state.frame = 12;
        state.editingKey = false;
        state.selectedPoints = 0;
        state.activeIsImageGrid = true;
        state.imageSpacing = 16;
        model.setFFDState(state);
        check(model.ffdTargetText() == QStringLiteral("Target: Hip"),
              QStringLiteral("ffd: single target names the layer (%1)").arg(model.ffdTargetText()));
        check(model.ffdKeyText() == QStringLiteral("Drag creates an FFD key at frame 12"),
              QStringLiteral("ffd: missing key states that a drag creates one (%1)")
                  .arg(model.ffdKeyText()));
        check(model.ffdKeyTip().contains(QStringLiteral("shape shown now")),
              QStringLiteral("ffd: the key tooltip explains the shape source"));
        check(model.ffdSelectionCount() == 0 && !model.ffdHasSelection(),
              QStringLiteral("ffd: empty selection"));
        check(model.ffdSelectionText() == QStringLiteral("0 points selected"),
              QStringLiteral("ffd: zero summary"));
        check(model.ffdSpacingVisible() && !model.ffdCustomMeshVisible()
                  && model.ffdSpacing() == 16,
              QStringLiteral("ffd: image grid exposes Spacing"));
        state.editingKey = true;
        state.selectedPoints = 1;
        state.canResetSelected = true;
        state.canResetDeformation = false;
        model.setFFDState(state);
        check(model.ffdKeyText() == QStringLiteral("Editing FFD key at frame 12"),
              QStringLiteral("ffd: existing key states editing (%1)").arg(model.ffdKeyText()));
        check(model.ffdSelectionText() == QStringLiteral("1 point selected"),
              QStringLiteral("ffd: singular selection summary"));
        check(model.ffdCanResetSelected() && !model.ffdCanResetDeformation(),
              QStringLiteral("ffd: reset availability follows the pushed state"));
        model.requestFFDResetSelected();
        model.requestFFDResetDeformation();
        model.requestFFDClearSelection();
        model.requestFFDSelectAll();
        check(resetSelected == 1 && resetDeformation == 0 && clearSelection == 1 && selectAll == 1,
              QStringLiteral("ffd: enabled actions ask the host, disabled reset is refused"));
        model.requestFFDSpacing(32);
        check(spacingRequested == 32, QStringLiteral("ffd: Spacing asks the host (%1)").arg(spacingRequested));
        model.requestFFDSpacing(16);
        check(spacingRequested == 32, QStringLiteral("ffd: an unchanged spacing is not requested"));

        state.targetCount = 3;
        state.skippedCount = 1;
        state.selectedPoints = 4;
        state.activeIsImageGrid = false;
        state.activeIsCustomMesh = true;
        state.customMeshPoints = 42;
        model.setFFDState(state);
        check(model.ffdTargetText() == QStringLiteral("Target: 3 layers (1 skipped)"),
              QStringLiteral("ffd: multi-target count + explicit skipped count (%1)")
                  .arg(model.ffdTargetText()));
        check(model.ffdSelectionText() == QStringLiteral("4 points selected"),
              QStringLiteral("ffd: plural selection summary (%1)").arg(model.ffdSelectionText()));
        check(!model.ffdSpacingVisible() && model.ffdCustomMeshVisible()
                  && model.ffdCustomMeshText() == QStringLiteral("Custom mesh (42 points)"),
              QStringLiteral("ffd: custom mesh read-only readout (%1)").arg(model.ffdCustomMeshText()));
        model.requestFFDSpacing(32);
        check(spacingRequested == 32, QStringLiteral("ffd: no spacing request on a custom mesh"));
        model.setFFDState(ctrl::FFDViewState());
    }

    model.setMode(1);
    check(model.ffdParam().type == ctrl::FFDParam::Type_Pencil, QStringLiteral("ffd: Deform brush mode"));
    check(model.modeName() == QStringLiteral("Deform brush"), QStringLiteral("ffd: caption names Deform brush"));
    check(model.brushVisible() && model.blurVisible(), QStringLiteral("ffd: Deform brush shows the brush and the blur"));
    check(model.activeBrush() == &model.ffdParam().brush,
          QStringLiteral("ffd: Deform brush owns the brush dial"));
    check(!model.strengthBrush(), QStringLiteral("ffd: Deform brush keeps the Flow row's label"));
    check(!model.opacityVisible(),
          QStringLiteral("ffd: the mesh brush has no per-stroke cap, so Opacity is hidden"));
    check(near(model.brush()->radius(), 100.0), QStringLiteral("ffd: its own brush default (100)"));
    model.setMode(2);
    check(model.ffdParam().type == ctrl::FFDParam::Type_Smooth, QStringLiteral("ffd: Smooth mode"));
    check(model.modeName() == QStringLiteral("Smooth deformations"),
          QStringLiteral("ffd: the caption names Smooth"));
    check(model.brushVisible() && !model.blurVisible(),
          QStringLiteral("ffd: Smooth shows the brush and no Pencil blur row"));
    check(!model.ffdParam().brush.erase, QStringLiteral("ffd: Smooth never carries erase"));
    check(model.strengthBrush(), QStringLiteral("ffd: Smooth labels the shared Flow row Strength"));
    check(model.activeBrush() == &model.ffdParam().brush,
          QStringLiteral("ffd: Smooth owns the brush dial"));
    model.setMode(3);
    check(model.ffdParam().type == ctrl::FFDParam::Type_Eraser, QStringLiteral("ffd: eraser mode"));
    check(model.ffdParam().brush.erase, QStringLiteral("ffd: and brush.erase follows the mode"));
    check(model.brushVisible() && !model.blurVisible(),
          QStringLiteral("ffd: the eraser shows the brush and no blur"));
    check(!model.strengthBrush(), QStringLiteral("ffd: the eraser goes back to Flow"));
    check(model.activeBrush() == &model.ffdParam().brush,
          QStringLiteral("ffd: Erase deformations owns the brush dial"));
    model.setMode(0);
    check(model.ffdParam().type == ctrl::FFDParam::Type_Drag, QStringLiteral("ffd: Edit points mode"));
    check(!model.brushVisible() && !model.blurVisible() && !model.strengthBrush(),
          QStringLiteral("ffd: Edit points shows neither"));
    check(model.activeBrush() == nullptr,
          QStringLiteral("ffd: Edit points has no brush dial (its right-button gesture is not a hidden resize)"));
    model.setMode(1);
    check(!model.ffdParam().brush.erase, QStringLiteral("ffd: coming back to the pencil clears erase"));
    model.setBlur(0.35);
    check(near(model.ffdParam().blur, 0.35), QStringLiteral("ffd: the blur writes the param"));
    check(model.blurLabel() == QStringLiteral("Blur"), QStringLiteral("ffd: the row is named Blur"));

    // ---- mask ------------------------------------------------------------------
    model.activate(int(ctrl::ToolType_Mask));
    check(model.title() == QStringLiteral("Mask"), QStringLiteral("mask: the heading names the tool"));
    // The chooser is host-fed: the host derives it from the node/frame, the model
    // owns selection and labels. With no fields nothing is paintable and the empty
    // state says why; a field the document cannot paint is never offered.
    check(model.maskFields().isEmpty(), QStringLiteral("mask: no host fields, no choices"));
    check(!model.maskPaintable(), QStringLiteral("mask: and nothing is paintable"));
    check(model.maskFieldIndex() == -1, QStringLiteral("mask: no field is selected"));
    check(model.maskFieldLabel().isEmpty(), QStringLiteral("mask: and no label is invented"));
    check(model.maskEmptyText() == QStringLiteral("Select a layer to paint a mask."),
          QStringLiteral("mask: the empty state names the missing context (%1)").arg(model.maskEmptyText()));
    // MaskEditor.cpp:319 DOES read brush.opacity (`amount * opacity`), so this row is
    // reachable and must be offered - it used to be hidden while working.
    check(model.brushVisible() && model.opacityVisible(),
          QStringLiteral("mask: the brush is up WITH its Opacity row (MaskEditor reads it)"));

    QVector<gui::MaskField> fields;
    fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_HSV,
                                 core::FilterMaskChannel_Amount, QStringLiteral("HSV amount")});
    fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_Wave,
                                 core::FilterMaskChannel_Amount, QStringLiteral("Wave Deform amount")});
    fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_Wave,
                                 core::FilterMaskChannel_TimeOffset,
                                 QStringLiteral("Wave Deform time offset")});
    model.setMaskFields(fields, QString());
    check(describe(model.maskFields())
              == QStringLiteral("HSV amount, Wave Deform amount, Wave Deform time offset"),
          QStringLiteral("mask: the host's derived list is the chooser: %1")
              .arg(describe(model.maskFields())));
    check(model.maskPaintable() && model.maskEmptyText().isEmpty(),
          QStringLiteral("mask: a non-empty list is paintable and has no empty text"));
    check(model.maskFieldIndex() == 1 && model.maskFieldLabel() == QStringLiteral("Wave Deform amount"),
          QStringLiteral("mask: the current valid field keeps its place (%1)")
              .arg(model.maskFieldLabel()));
    check(model.maskParam().lane == core::TimeKeyType_Wave
              && model.maskParam().channel == core::FilterMaskChannel_Amount,
          QStringLiteral("mask: still Wave amount"));

    model.setMaskValue(0.42);
    check(near(model.maskParam().value, 0.42), QStringLiteral("mask: the value writes the param"));

    model.setMaskField(2);
    check(model.maskParam().channel == core::FilterMaskChannel_TimeOffset,
          QStringLiteral("mask: choosing the time-offset row changes the channel"));
    check(near(model.maskParam().value, 1.0),
          QStringLiteral("mask: a time offset mask starts at 1 (add the delay), not 0 (%1)")
              .arg(model.maskParam().value));
    check(model.maskFieldIndex() == 2, QStringLiteral("mask: and the chooser follows"));
    model.setMaskField(1);
    check(near(model.maskParam().value, 0.0),
          QStringLiteral("mask: an amount mask starts at 0 (reduce the effect)"));

    {
        // A list refresh that still offers the effective target is a chooser update,
        // NOT a param change: the host pushes the driver's param on `changed` alone,
        // and a key edit or a frame change must not manufacture a push.
        const int beforeChanged = changedCount;
        const int beforeMask = maskChangedCount;
        fields.append(gui::MaskField{ctrl::MaskTargetKind_LayerMask, core::TimeKeyType_TERM,
                                     core::FilterMaskChannel_Amount, QStringLiteral("Layer mask")});
        model.setMaskFields(fields, QString());
        check(changedCount == beforeChanged,
              QStringLiteral("mask: a list that still offers the target is not a param change"));
        check(maskChangedCount == beforeMask + 1,
              QStringLiteral("mask: but the chooser still re-reads its list"));
    }
    model.setMaskField(3);
    check(model.maskParam().isLayerMask(), QStringLiteral("mask: the matte is the last addressable field"));
    check(near(model.maskParam().value, 0.0), QStringLiteral("mask: a matte starts at 0 (hide)"));

    // A list that no longer contains the current field must not leave the brush aimed
    // at it: the model takes the first remaining target, and that IS a parameter
    // change - the host has to push it to the editor, or the panel and the brush
    // disagree and every stroke silently no-ops.
    QVector<gui::MaskField> onlyAmount;
    onlyAmount.append(fields.first());
    {
        const int beforeChanged = changedCount;
        model.setMaskFields(onlyAmount, QString());
        check(changedCount == beforeChanged + 1,
              QStringLiteral("mask: a vanished target is a param change (the host must push it)"));
    }
    check(model.maskFieldIndex() == 0 && !model.maskParam().isLayerMask()
              && model.maskParam().lane == core::TimeKeyType_HSV,
          QStringLiteral("mask: a vanished target falls back to the first paintable field"));

    // The host explains an empty list (missing filter, disabled filter, unkeyed matte).
    // With nothing offered the brush has NO target - not a stale one - and the
    // remembered field returns when the document offers it again.
    const QString emptyWhy = QStringLiteral("Enable a filter to paint its mask.");
    // A NON-FIRST field in hand, so the restore below proves the REMEMBERED choice
    // returns rather than the first row.
    model.setMaskFields(fields, QString());
    model.setMaskField(2);
    check(model.maskFieldIndex() == 2 && model.maskParam().channel == core::FilterMaskChannel_TimeOffset,
          QStringLiteral("mask: the time-offset field is in hand before the empty list"));
    {
        const int beforeChanged = changedCount;
        model.setMaskFields({}, emptyWhy);
        check(!model.maskPaintable() && model.maskFields().isEmpty(),
              QStringLiteral("mask: an empty derived list is not paintable"));
        check(!model.maskParam().hasTarget(),
              QStringLiteral("mask: nothing offered means the brush has NO target"));
        check(changedCount == beforeChanged + 1,
              QStringLiteral("mask: dropping the target is a param change too"));
        check(model.maskEmptyText() == emptyWhy,
              QStringLiteral("mask: the host's reason is the visible explanation (%1)")
                  .arg(model.maskEmptyText()));
        model.setMaskField(0);
        check(model.maskFields().isEmpty(), QStringLiteral("mask: choosing from an empty list is a no-op"));
    }
    {
        const int beforeChanged = changedCount;
        model.setMaskFields(fields, QString());
        check(model.maskFieldIndex() == 2
                  && model.maskParam().channel == core::FilterMaskChannel_TimeOffset,
              QStringLiteral("mask: the remembered target returns, not the first row"));
        check(changedCount == beforeChanged + 1,
              QStringLiteral("mask: restoring it is a param change too"));
    }
    {
        // The neutral state must not defeat the CHANNEL's seeding: leaving a
        // time-offset field through "nothing offered" into an amount field still
        // starts at 0, not at the old 1.
        model.setMaskValue(1.0);
        model.setMaskFields({}, emptyWhy);
        model.setMaskFields(onlyAmount, QString());
        check(model.maskFieldIndex() == 0 && near(model.maskParam().value, 0.0),
              QStringLiteral("mask: a neutral gap does not defeat the channel's seeding (%1)")
                  .arg(model.maskParam().value));
    }

    // The card entries select the right lane/channel and seed the channel's useful
    // value even when the host has no target list yet.
    model.activate(int(ctrl::ToolType_SRT));
    model.beginFilterMaskPaint(core::TimeKeyType_Blur, core::FilterMaskChannel_TimeOffset);
    check(model.tool() == int(ctrl::ToolType_Mask), QStringLiteral("beginFilterMaskPaint switches the tool"));
    check(model.maskParam().lane == core::TimeKeyType_Blur
              && model.maskParam().channel == core::FilterMaskChannel_TimeOffset
              && !model.maskParam().isLayerMask(),
          QStringLiteral("mask: beginFilterMaskPaint selects Blur time offset"));
    check(near(model.maskParam().value, 1.0),
          QStringLiteral("mask: a time offset mask starts at 1 (add the delay), not 0 (%1)")
              .arg(model.maskParam().value));
    check(model.title() == QStringLiteral("Mask"),
          QStringLiteral("mask: a card entry keeps the one Target control (%1)").arg(model.title()));

    model.activate(int(ctrl::ToolType_SRT));
    model.beginLayerMaskPaint();
    check(model.maskParam().isLayerMask(), QStringLiteral("mask: the mask card's Paint selects the matte"));
    check(near(model.maskParam().value, 0.0), QStringLiteral("mask: a matte starts at 0 (hide)"));
    check(model.title() == QStringLiteral("Mask"),
          QStringLiteral("mask: and the heading still names the tool (%1)").arg(model.title()));
    model.requestClearMask();
    check(clearCount == 1, QStringLiteral("mask: Clear asks the host"));
    check(!model.maskValueHint().isEmpty(), QStringLiteral("mask: the eyedropper hint exists"));

    // ---- the value: the keyboard swap is the painter's X ----------------------
    model.setMaskValue(0.0);
    model.swapMaskValue();
    check(near(model.maskParam().value, 1.0),
          QStringLiteral("swap: from 0%% the value goes to 100%% (%1)").arg(model.maskParam().value));
    model.swapMaskValue();
    check(near(model.maskParam().value, 0.0), QStringLiteral("swap: and back"));
    model.setMaskValue(0.37);
    model.swapMaskValue();
    check(near(model.maskParam().value, 1.0),
          QStringLiteral("swap: an in-between value goes to the FAR end, not to a mirrored "
                         "number (%1)").arg(model.maskParam().value));

    // ---- tool memory -----------------------------------------------------------
    model.activate(int(ctrl::ToolType_SRT));
    check(model.modeIndex() == 1, QStringLiteral("each tool remembers its own mode"));
    check(model.srtParam().necessarilyMove && !model.srtParam().adjustPosition,
          QStringLiteral("and its own toggles"));

    // ---- activating the ACTIVE tool does nothing --------------------------------
    {
        const int count = toolChangedCount;
        model.activate(model.tool());
        check(toolChangedCount == count,
              QStringLiteral("re-pressing the active tool emits nothing (the widget rebuilt the "
                             "editor, throwing its state away)"));
    }
    check(lastOld == int(ctrl::ToolType_Mask) && lastNew == int(ctrl::ToolType_SRT),
          QStringLiteral("the last change still carried its (old, new) pair"));

    // ---- the key hints the dock speaks -----------------------------------------
    gui::ToolKeyHints hints;
    hints.brushSizeDecrease = QStringLiteral("[");
    hints.brushSizeIncrease = QStringLiteral("]");
    hints.brushHardnessDecrease = QStringLiteral("Shift+[");
    hints.brushHardnessIncrease = QStringLiteral("Shift+]");
    model.setKeyHints(hints);
    check(model.sizeKeyTip().contains(QStringLiteral("[")) && model.sizeKeyTip().contains(QStringLiteral("]")),
          QStringLiteral("the Size row's tooltip names both notches: %1").arg(model.sizeKeyTip()));
    check(model.hardnessKeyTip().contains(QStringLiteral("Shift+]")),
          QStringLiteral("the Hardness row's tooltip names the shifted pair: %1").arg(model.hardnessKeyTip()));

    // ---- the rig outliner ------------------------------------------------------
    {
        int selectRequested = 0;
        int rangeRequested = 0;
        bool rangeAdditive = false;
        int restPositionComponent = -1;
        double restPositionValue = 0.0;
        double restRotationValue = 0.0;
        int envelopeEnd = -1;
        int envelopeComponent = -1;
        double envelopeValue = 0.0;
        QObject::connect(&model, &gui::ToolViewModel::boneEnvelopeRequested,
                         [&](int aEnd, int aComponent, double aValue) {
                             envelopeEnd = aEnd;
                             envelopeComponent = aComponent;
                             envelopeValue = aValue;
                         });
        QObject::connect(&model, &gui::ToolViewModel::boneRestPositionRequested,
                         [&](int aComponent, double aValue) {
                             restPositionComponent = aComponent;
                             restPositionValue = aValue;
                         });
        QObject::connect(&model, &gui::ToolViewModel::boneRestRotationRequested,
                         [&](double aValue) { restRotationValue = aValue; });
        QString renamed;
        int boneListChanges = 0;
        bool selectAdditive = false;
        QObject::connect(&model, &gui::ToolViewModel::boneSelectRequested,
                         [&](int aId, bool aAdditive) { selectRequested = aId; selectAdditive = aAdditive; });
        QObject::connect(&model, &gui::ToolViewModel::boneSelectRangeRequested,
                         [&](int aId, bool aAdditive) { rangeRequested = aId; rangeAdditive = aAdditive; });
        int visibilityId = 0;
        bool visibilityValue = false;
        int lockId = 0;
        bool lockValue = false;
        int showAllRequests = 0;
        int unlockAllRequests = 0;
        int hideUnselectedRequests = 0;
        QObject::connect(&model, &gui::ToolViewModel::boneHideUnselectedRequested,
                         [&]() { ++hideUnselectedRequests; });
        QObject::connect(&model, &gui::ToolViewModel::boneShowAllRequested,
                         [&]() { ++showAllRequests; });
        QObject::connect(&model, &gui::ToolViewModel::boneUnlockAllRequested,
                         [&]() { ++unlockAllRequests; });
        QObject::connect(&model, &gui::ToolViewModel::boneVisibilityRequested,
                         [&](int aId, bool aHidden) { visibilityId = aId; visibilityValue = aHidden; });
        QObject::connect(&model, &gui::ToolViewModel::boneLockRequested,
                         [&](int aId, bool aLocked) { lockId = aId; lockValue = aLocked; });
        QObject::connect(&model, &gui::ToolViewModel::boneRenameRequested,
                         [&](const QString& aName) { renamed = aName; });
        QObject::connect(&model, &gui::ToolViewModel::boneListChanged,
                         [&]() { ++boneListChanges; });

        model.activate(int(ctrl::ToolType_Bone));
        check(model.boneListVisible(), QStringLiteral("the Bone tool shows the rig outliner"));
        check(!model.boneNameEditable(), QStringLiteral("with no selection, the name field is down"));
        check(model.boneList() && model.boneList()->rowCount() == 0,
              QStringLiteral("an empty push leaves an empty list"));

        QVariantList rows;
        QVariantMap root;
        root.insert(QStringLiteral("id"), 10);
        root.insert(QStringLiteral("name"), QStringLiteral("Hip"));
        root.insert(QStringLiteral("depth"), 0);
        root.insert(QStringLiteral("selected"), false);
        root.insert(QStringLiteral("ikDriven"), false);
        root.insert(QStringLiteral("displayEditable"), true);
        rows.append(root);
        QVariantMap child = root;
        child.insert(QStringLiteral("id"), 11);
        child.insert(QStringLiteral("name"), QStringLiteral("Thigh"));
        child.insert(QStringLiteral("depth"), 1);
        child.insert(QStringLiteral("selected"), true);
        child.insert(QStringLiteral("ikDriven"), true);
        child.insert(QStringLiteral("ikUnreachable"), true);
        child.insert(QStringLiteral("ikText"), QStringLiteral("IK!"));
        child.insert(QStringLiteral("displayEditable"), true);
        rows.append(child);
        const int before = boneListChanges;
        model.setBoneRows(rows, 11);
        check(boneListChanges == before + 1, QStringLiteral("a push notifies the list"));

        QAbstractItemModel* list = model.boneList();
        check(list && list->rowCount() == 2, QStringLiteral("the model carries both rows"));
        const QModelIndex second = list->index(1, 0);
        check(second.data(gui::ToolBoneListModel::IdRole).toInt() == 11,
              QStringLiteral("a row carries its bone id"));
        check(second.data(gui::ToolBoneListModel::NameRole).toString() == QStringLiteral("Thigh"),
              QStringLiteral("a row carries its name"));
        check(second.data(gui::ToolBoneListModel::DepthRole).toInt() == 1,
              QStringLiteral("a row carries its depth"));
        check(second.data(gui::ToolBoneListModel::SelectedRole).toBool(),
              QStringLiteral("a row carries the selection"));
        check(second.data(gui::ToolBoneListModel::IkDrivenRole).toBool(),
              QStringLiteral("a row carries the IK flag"));
        check(second.data(gui::ToolBoneListModel::IkUnreachableRole).toBool()
              && second.data(gui::ToolBoneListModel::IkTextRole).toString() == QStringLiteral("IK!"),
              QStringLiteral("and an unreachable target carries warning state"));

        check(model.selectedBoneId() == 11, QStringLiteral("the selected id is the pushed one"));
        check(model.canHideUnselected(), QStringLiteral("a selected bone enables Hide unselected"));
        model.requestHideUnselectedBones();
        check(hideUnselectedRequests == 1,
              QStringLiteral("Hide unselected asks the host for one bulk command"));
        check(model.boneEditingEnabled() && !model.selectedBoneHidden()
              && !model.selectedBoneLocked(),
              QStringLiteral("a visible unlocked bone enables rest editing"));
        {
            QVariantList lockedRows = rows;
            QVariantMap locked = lockedRows.at(1).toMap();
            locked.insert(QStringLiteral("locked"), true);
            lockedRows[1] = locked;
            model.setBoneRows(lockedRows, 11);
            check(model.selectedBoneLocked() && !model.boneEditingEnabled()
                  && !model.boneNameEditable(),
                  QStringLiteral("a locked row disables precise rest editing"));
            check(model.hasLockedBones(), QStringLiteral("the outliner advertises locked bones"));
            model.requestUnlockAllBones();
            check(unlockAllRequests == 1,
                  QStringLiteral("Unlock all asks the host for one bulk command"));
            check(list->index(1, 0).data(gui::ToolBoneListModel::LockedRole).toBool(),
                  QStringLiteral("the row model carries lock state"));
            model.requestBoneLocked(11, false);
            check(lockId == 11 && !lockValue,
                  QStringLiteral("the lock button requests the host command"));
        }
        {
            QVariantList hiddenRows = rows;
            QVariantMap hidden = hiddenRows.at(1).toMap();
            hidden.insert(QStringLiteral("hidden"), true);
            hiddenRows[1] = hidden;
            model.setBoneRows(hiddenRows, 11);
            check(model.selectedBoneHidden() && !model.boneEditingEnabled(),
                  QStringLiteral("a hidden row disables precise rest editing"));
            check(model.hasHiddenBones(), QStringLiteral("the outliner advertises hidden bones"));
            model.requestShowAllBones();
            check(showAllRequests == 1,
                  QStringLiteral("Show all asks the host for one bulk command"));
            model.requestBoneHidden(11, false);
            check(visibilityId == 11 && !visibilityValue,
                  QStringLiteral("the visibility button requests the host command"));
        }
        model.setBoneRows(rows, 11);
        model.setBoneRestState(true, 12.0, -4.0, 30.0);
        check(model.boneRestVisible() && model.boneRestX() == 12.0
              && model.boneRestY() == -4.0 && model.boneRestRotation() == 30.0,
              QStringLiteral("the Bone tool publishes precise rest transforms"));
        model.setBoneRestX(18.0);
        model.setBoneRestY(-7.0);
        model.setBoneRestRotation(45.0);
        check(restPositionComponent == 1 && restPositionValue == -7.0
              && restRotationValue == 45.0,
              QStringLiteral("rest transform fields request world/local edits"));
        model.setBoneEnvelopeState(true, 10.0, 5.0, 20.0, 8.0);
        check(model.boneEnvelopeVisible() && model.boneEnvelopeStartX() == 10.0
              && model.boneEnvelopeEndY() == 8.0,
              QStringLiteral("the Bone tool publishes numeric envelope radii"));
        model.setBoneEnvelopeEndX(28.0);
        check(envelopeEnd == 1 && envelopeComponent == 0 && envelopeValue == 28.0,
              QStringLiteral("End width requests the matching envelope field"));
        check(model.poseSelectionCount() == 1,
              QStringLiteral("the Pose panel derives its selection count from the rows"));
        check(model.boneName() == QStringLiteral("Thigh"),
              QStringLiteral("the name field shows the selected row"));
        check(model.boneNameEditable(), QStringLiteral("and is editable"));
        model.setLegacyRigState(true, 2);
        check(!model.boneNameEditable(),
              QStringLiteral("legacy multi-pose bones are not renamed as rest data"));
        model.setLegacyRigState(false, 0);

        model.selectBone(11, true);
        check(selectRequested == 11 && selectAdditive, QStringLiteral("a row click requests additive selection"));
        model.selectBoneRange(11, true);
        check(rangeRequested == 11 && rangeAdditive,
              QStringLiteral("a Shift row click requests an additive range"));
        model.commitBoneName(QStringLiteral("Shin"));
        check(renamed == QStringLiteral("Shin"), QStringLiteral("a commit requests the rename"));

        model.activate(int(ctrl::ToolType_Pose));
        check(model.boneListVisible(), QStringLiteral("the Pose tool keeps the read-only rig outliner"));
        check(!model.boneNameEditable(), QStringLiteral("and the name field is down"));
        check(model.poseSelectionText().contains(QStringLiteral("selected"))
              && model.poseSelectionText().contains(QStringLiteral("Ctrl-click")),
              QStringLiteral("and publishes the multi-selection explanation"));
        model.activate(int(ctrl::ToolType_Bone));
    }

    // ---- the selected bone's rotation limit --------------------------------
    {
        int limitRequests = 0;
        bool lastEnabled = false;
        double lastMin = 0.0;
        double lastMax = 0.0;
        QObject::connect(&model, &gui::ToolViewModel::boneRotateLimitRequested,
                         [&](bool aEnabled, double aMin, double aMax) {
            ++limitRequests;
            lastEnabled = aEnabled;
            lastMin = aMin;
            lastMax = aMax;
        });

        QVariantList rows;
        QVariantMap bone;
        bone.insert(QStringLiteral("id"), 21);
        bone.insert(QStringLiteral("name"), QStringLiteral("Shin"));
        bone.insert(QStringLiteral("depth"), 0);
        bone.insert(QStringLiteral("selected"), true);
        bone.insert(QStringLiteral("ikDriven"), false);
        rows.append(bone);
        model.setBoneRows(rows, 21);
        model.setBoneLimitState(true, true, -30.0, 45.0);
        check(model.boneLimitVisible(), QStringLiteral("a selected bone shows the limit section"));
        check(model.boneLimitEnabled() && near(model.boneLimitMin(), -30.0)
              && near(model.boneLimitMax(), 45.0),
              QStringLiteral("the pushed limit state is the panel's state"));
        check(limitRequests == 0, QStringLiteral("a push does not echo a request"));

        model.setBoneLimitMin(-60.0);
        check(limitRequests == 1 && lastEnabled && near(lastMin, -60.0) && near(lastMax, 45.0),
              QStringLiteral("a min edit requests the whole range"));
        model.setBoneLimitMax(-90.0);
        check(limitRequests == 2 && near(model.boneLimitMin(), -90.0)
              && near(model.boneLimitMax(), -90.0),
              QStringLiteral("a max below the min pulls the min down"));
        model.setBoneLimitEnabled(false);
        check(limitRequests == 3 && !lastEnabled, QStringLiteral("the toggle requests off"));
        model.setBoneLimitMin(-900.0);
        check(near(model.boneLimitMin(), -180.0),
              QStringLiteral("a field clamps to the panel's range"));

        model.setBoneLimitState(false, false, -180.0, 180.0);
        check(!model.boneLimitVisible(), QStringLiteral("no bone, no limit section"));
    }

    // ---- the selected bone's copy rotation ---------------------------------
    {
        int copyRequests = 0;
        int lastTarget = -1;
        double lastWeight = 0.0;
        double lastOffset = 0.0;
        QObject::connect(&model, &gui::ToolViewModel::boneCopyRotationRequested,
                         [&](int aTarget, double aWeight, double aOffset) {
            ++copyRequests;
            lastTarget = aTarget;
            lastWeight = aWeight;
            lastOffset = aOffset;
        });

        QVariantList bones;
        QVariantMap none;
        none.insert(QStringLiteral("id"), 31);
        none.insert(QStringLiteral("name"), QStringLiteral("Hip"));
        bones.append(none);
        QVariantMap shin;
        shin.insert(QStringLiteral("id"), 32);
        shin.insert(QStringLiteral("name"), QStringLiteral("Shin"));
        bones.append(shin);
        model.setBoneCopyState(true, 32, 0.5, 15.0, bones);
        check(model.boneFollowVisible(), QStringLiteral("a selected bone shows the follow rows"));
        check(model.boneFollowOptions().size() == 3
                  && model.boneFollowOptions().at(0).toMap().value(QStringLiteral("label")).toString()
                         == QStringLiteral("None")
                  && model.boneFollowOptions().at(1).toMap().value(QStringLiteral("label")).toString()
                         == QStringLiteral("Hip"),
              QStringLiteral("None leads the target chooser"));
        check(model.boneFollowIndex() == 2, QStringLiteral("the pushed target is selected"));
        check(near(model.boneFollowWeight(), 0.5) && near(model.boneFollowOffset(), 15.0),
              QStringLiteral("the pushed weight and offset are the panel's"));
        check(copyRequests == 0, QStringLiteral("a push does not echo a request"));

        model.setBoneFollowIndex(1);
        check(copyRequests == 1 && lastTarget == 31 && near(lastWeight, 0.5)
                  && near(lastOffset, 15.0),
              QStringLiteral("choosing a target requests the whole link"));
        model.setBoneFollowWeight(0.25);
        check(copyRequests == 2 && lastTarget == 31 && near(lastWeight, 0.25),
              QStringLiteral("the weight requests the whole link"));
        model.setBoneFollowOffset(-45.0);
        check(copyRequests == 3 && near(lastOffset, -45.0),
              QStringLiteral("the offset requests the whole link"));
        model.setBoneFollowWeight(2.0);
        check(near(model.boneFollowWeight(), 1.0), QStringLiteral("the weight clamps at 1"));

        model.setBoneCopyState(false, 0, 1.0, 0.0, bones);
        check(!model.boneFollowVisible(), QStringLiteral("no bone, no follow rows"));
    }

    // ---- the selected IK effector's target and pole -------------------------
    {
        int targetRequests = 0;
        int lastTarget = -1;
        int chainRequests = 0;
        QObject::connect(&model, &gui::ToolViewModel::boneIkChainRequested,
                         [&](int aChain) { ++chainRequests; });
        QObject::connect(&model, &gui::ToolViewModel::boneIkTargetRequested,
                         [&](int aTarget) { ++targetRequests; lastTarget = aTarget; });
        int poleRequests = 0;
        int lastPole = -1;
        QObject::connect(&model, &gui::ToolViewModel::boneIkPoleRequested,
                         [&](int aTarget) { ++poleRequests; lastPole = aTarget; });
        QVariantList bones;
        QVariantMap hip;
        hip.insert(QStringLiteral("id"), 51);
        hip.insert(QStringLiteral("name"), QStringLiteral("Hip"));
        bones.append(hip);
        QVariantMap knee;
        knee.insert(QStringLiteral("id"), 52);
        knee.insert(QStringLiteral("name"), QStringLiteral("Knee"));
        bones.append(knee);
        model.setBoneIkState(false, 0, bones);
        check(!model.boneIkTargetVisible(), QStringLiteral("no selected bone, no IK target chooser"));
        model.setBoneIkState(true, 52, bones);
        check(model.boneIkTargetVisible() && model.boneIkTargetIndex() == 2,
              QStringLiteral("a selected bone shows the pushed IK target"));
        check(targetRequests == 0, QStringLiteral("a target push does not echo"));
        model.setBoneIkTargetIndex(1);
        check(targetRequests == 1 && lastTarget == 51,
              QStringLiteral("choosing an IK target requests its bone id"));
        model.setBoneIkTargetIndex(0);
        check(targetRequests == 2 && lastTarget == 0,
              QStringLiteral("None clears the IK target"));
        model.setBoneIkChain(4);
        check(chainRequests == 1 && model.boneIkChain() == 4,
              QStringLiteral("the Chain row also updates an existing assignment"));
        model.setBoneIkPoleState(false, 0, bones);
        check(!model.boneIkPoleVisible(), QStringLiteral("no IK constraint, no pole chooser"));
        model.setBoneIkPoleIndex(1);
        check(poleRequests == 0, QStringLiteral("and no pole request"));
        model.setBoneIkPoleState(true, 52, bones);
        check(model.boneIkPoleVisible() && model.boneIkPoleIndex() == 2,
              QStringLiteral("a constrained bone shows the pushed pole"));
        check(poleRequests == 0, QStringLiteral("a pole push does not echo"));
        model.setBoneIkPoleIndex(1);
        check(poleRequests == 1 && lastPole == 51,
              QStringLiteral("choosing a pole requests its bone id"));
        model.setBoneIkPoleIndex(0);
        check(poleRequests == 2 && lastPole == 0,
              QStringLiteral("None clears the pole"));
    }

    // ---- the selected bone's rest parent -----------------------------------
    {
        int parentRequests = 0;
        int lastParent = -1;
        QObject::connect(&model, &gui::ToolViewModel::boneParentRequested,
                         [&](int aParent) {
            ++parentRequests;
            lastParent = aParent;
        });
        QVariantList bones;
        QVariantMap hipBone;
        hipBone.insert(QStringLiteral("id"), 41);
        hipBone.insert(QStringLiteral("name"), QStringLiteral("Hip"));
        bones.append(hipBone);
        QVariantMap shinBone;
        shinBone.insert(QStringLiteral("id"), 42);
        shinBone.insert(QStringLiteral("name"), QStringLiteral("Shin"));
        bones.append(shinBone);

        model.setBoneParentState(true, 42, bones);
        check(model.boneParentVisible(), QStringLiteral("a selected bone shows the parent chooser"));
        check(model.boneParentIndex() == 2,
              QStringLiteral("the pushed parent is selected in None+Hip+Shin"));
        check(parentRequests == 0, QStringLiteral("a parent push does not echo"));
        model.setBoneParentIndex(1);
        check(parentRequests == 1 && lastParent == 41,
              QStringLiteral("choosing a parent requests its bone id"));
        model.setBoneParentIndex(0);
        check(parentRequests == 2 && lastParent == 0,
              QStringLiteral("None requests the top level (0)"));
        model.setBoneParentState(false, 0, bones);
        check(!model.boneParentVisible(), QStringLiteral("no bone, no parent chooser"));
    }

    // ---- the pose preset library -------------------------------------------
    {
        int applyRequests = 0;
        QString saveRequested;
        int deleteRequests = 0;
        int lastIndex = -1;
        QObject::connect(&model, &gui::ToolViewModel::posePresetApplyRequested,
                         [&](int aIndex) { ++applyRequests; lastIndex = aIndex; });
        QObject::connect(&model, &gui::ToolViewModel::posePresetSaveRequested,
                         [&](const QString& aName) { saveRequested = aName; });
        QObject::connect(&model, &gui::ToolViewModel::posePresetDeleteRequested,
                         [&](int aIndex) { ++deleteRequests; lastIndex = aIndex; });

        model.setPosePresets({QStringLiteral("Rest"), QStringLiteral("Wave")}, true);
        check(model.posePresetsVisible(), QStringLiteral("a rest rig shows the pose library"));
        check(model.posePresetNames().size() == 2, QStringLiteral("the names are the library"));
        model.setPosePresetIndex(1);
        check(model.posePresetIndex() == 1, QStringLiteral("a row can be selected"));
        model.applyPosePreset();
        check(applyRequests == 1 && lastIndex == 1, QStringLiteral("Apply requests the selection"));
        model.deletePosePreset();
        check(deleteRequests == 1 && lastIndex == 1, QStringLiteral("Delete requests the selection"));
        model.savePosePreset(QStringLiteral("New"));
        check(saveRequested == QStringLiteral("New"), QStringLiteral("Save carries the name"));

        // A rebuild preserves the selection by NAME when the row moves.
        model.setPosePresets({QStringLiteral("Wave"), QStringLiteral("Rest")}, true);
        check(model.posePresetIndex() == 0, QStringLiteral("the selection follows the name"));
        model.setPosePresets({}, false);
        check(!model.posePresetsVisible() && model.posePresetIndex() == -1,
              QStringLiteral("no rig/no list clears the library"));
        int keyWholeRequests = 0;
        QObject::connect(&model, &gui::ToolViewModel::poseKeyWholeRequested,
                         [&]() { ++keyWholeRequests; });
        model.keyWholePose();
        check(keyWholeRequests == 1, QStringLiteral("Key whole pose asks the host"));
        int resetRequests = 0;
        QObject::connect(&model, &gui::ToolViewModel::poseResetRequested,
                         [&]() { ++resetRequests; });
        model.resetPose();
        check(resetRequests == 1, QStringLiteral("Reset pose asks the host"));
        int copyRequests = 0;
        int pasteRequests = 0;
        QObject::connect(&model, &gui::ToolViewModel::poseCopyRequested,
                         [&]() { ++copyRequests; });
        QObject::connect(&model, &gui::ToolViewModel::posePasteRequested,
                         [&]() { ++pasteRequests; });
        model.setPoseClipboardState(true, false);
        check(model.canCopyPose() && !model.canPastePose(),
              QStringLiteral("the host publishes Pose clipboard availability"));
        model.copyPose();
        model.pastePose();
        check(copyRequests == 1 && pasteRequests == 1,
              QStringLiteral("Copy/Paste pose ask the host"));
        int updateRequests = 0;
        QObject::connect(&model, &gui::ToolViewModel::posePresetUpdateRequested,
                         [&](int aIndex) { updateRequests = aIndex + 1; });
        model.setPosePresets({QStringLiteral("Rest"), QStringLiteral("Wave")}, true);
        model.setPosePresetIndex(1);
        model.updatePosePreset();
        check(updateRequests == 2, QStringLiteral("Update asks the host for the selected pose"));
    }

    // ---- the cross-rig socket action ---------------------------------------
    {
        int socketRequests = 0;
        QObject::connect(&model, &gui::ToolViewModel::boneSocketRequested,
                         [&]() { ++socketRequests; });
        model.setBoneSocketState(true, false);
        check(!model.boneSocketVisible(), QStringLiteral("no selection, no socket action"));
        model.socketSelection();
        check(socketRequests == 0, QStringLiteral("and no request"));
        model.setBoneSocketState(true, true);
        check(model.boneSocketVisible(), QStringLiteral("a bone and a selection show the action"));
        model.socketSelection();
        check(socketRequests == 1, QStringLiteral("the action asks the host to bind"));
        model.setBoneSocketState(false, true);
        check(!model.boneSocketVisible(), QStringLiteral("without a bone the action is down"));
    }

    // ---- duplicate the selected bone ---------------------------------------
    {
        int duplicateRequests = 0;
        QObject::connect(&model, &gui::ToolViewModel::boneDuplicateRequested,
                         [&]() { ++duplicateRequests; });
        model.setBoneDuplicateState(false);
        check(!model.boneDuplicateVisible(), QStringLiteral("no bone, no duplicate action"));
        model.duplicateBone();
        check(duplicateRequests == 0, QStringLiteral("and no request"));
        model.setBoneDuplicateState(true);
        check(model.boneDuplicateVisible(), QStringLiteral("a selected bone shows the action"));
        model.duplicateBone();
        check(duplicateRequests == 1, QStringLiteral("the action asks the host to duplicate"));
    }

    // ---- named rig variants -------------------------------------------------
    {
        int selectIndex = -1;
        int duplicateRequests = 0;
        int removeRequests = 0;
        QString renameRequested;
        int keyIndex = -1;
        QObject::connect(&model, &gui::ToolViewModel::rigVariantSelectRequested,
                         [&](int aIndex) { selectIndex = aIndex; });
        QObject::connect(&model, &gui::ToolViewModel::rigVariantDuplicateRequested,
                         [&]() { ++duplicateRequests; });
        QObject::connect(&model, &gui::ToolViewModel::rigVariantRemoveRequested,
                         [&]() { ++removeRequests; });
        QObject::connect(&model, &gui::ToolViewModel::rigVariantRenameRequested,
                         [&](const QString& aName) { renameRequested = aName; });
        QObject::connect(&model, &gui::ToolViewModel::rigVariantKeyRequested,
                         [&](int aIndex) { keyIndex = aIndex; });

        QStringList names;
        names << QStringLiteral("Base") << QStringLiteral("Wide");
        model.setRigVariants(names, 0, true);
        check(model.rigVariantsVisible() && model.rigVariantEditing(),
              QStringLiteral("a rest rig shows the variant authoring rows"));
        check(model.rigVariantNames().size() == 2 && model.rigVariantName() == QStringLiteral("Base"),
              QStringLiteral("the chooser carries the names and selected name"));
        model.removeRigVariant();
        check(removeRequests == 0, QStringLiteral("base removal is not requested"));
        model.setRigVariantIndex(1);
        check(selectIndex == 1, QStringLiteral("choosing a variant asks the host to open it"));
        model.duplicateRigVariant();
        model.removeRigVariant();
        model.commitRigVariantName(QStringLiteral("Wide stance"));
        check(duplicateRequests == 1 && removeRequests == 1
                  && renameRequested == QStringLiteral("Wide stance"),
              QStringLiteral("duplicate, remove and rename carry their requests"));
        model.keyRigVariant();
        check(keyIndex == -1, QStringLiteral("Bone mode does not key the switch"));

        model.setRigVariants(names, 1, false);
        check(!model.rigVariantEditing(), QStringLiteral("Pose mode shows the switch, not rest actions"));
        model.duplicateRigVariant();
        model.removeRigVariant();
        check(duplicateRequests == 1 && removeRequests == 1,
              QStringLiteral("Pose mode cannot edit the variant library"));
        model.keyRigVariant();
        check(keyIndex == 1, QStringLiteral("Key variant asks for the selected index"));
        model.setRigVariants({}, -1, false);
        check(!model.rigVariantsVisible() && model.rigVariantIndex() == -1,
              QStringLiteral("no rig clears the variant chooser"));
    }
}

// THE BRUSH'S SIZE CEILING, at the model and at the Alt drag.
//
// 2500 is a 5000 px DIAMETER: Photoshop's own limit, which photocraft records as
// paint::MAX_BRUSH_SIZE and which Mica (core/brush_limits.h) and Sunder now offer. This tree
// stores the RADIUS, so half of it. The old shared number was 1000 (a 2000 px diameter), which
// is half of a 4K plate and cannot block in a region in one or two strokes.
//
// Both writers are asserted because they clamp in different places: the model's setter and the
// [ ] notches clamp against the field's range, and the drag clamps its travel against the range
// its CALLER hands it (gui::MainDisplayWidget passes the model's own, so a disagreement would
// walk the brush outside what the slider can show).
TEST_CASE("the brush's size range is Photoshop's 5000 px diameter") {
    // The number the panel, the dial and the three applications agree on. Written as a literal
    // on purpose: a test that read the constant could not notice the constant moving.
    constexpr double kExpectedRadiusMax = 2500.0;

    gui::ToolViewModel model;
    model.activate(int(ctrl::ToolType_Bone));
    model.setMode(int(ctrl::BoneEditMode_PaintInfl)); // the envelope brush: a real BrushParam
    check(model.brushVisible(), QStringLiteral("the envelope brush is up, so there is a param to write"));

    // ---- the field the slider reads ----
    check(near(model.brush()->radiusMax(), kExpectedRadiusMax),
          QStringLiteral("the Size field tops out at a 2500 px radius (%1)")
              .arg(model.brush()->radiusMax()));
    check(near(model.brush()->radiusMin(), 1.0),
          QStringLiteral("and floors at 1 px (%1)").arg(model.brush()->radiusMin()));

    // ---- the MODEL's setter accepts it, and still clamps past it ----
    model.brush()->setRadius(kExpectedRadiusMax);
    check(near(model.brush()->radius(), kExpectedRadiusMax),
          QStringLiteral("setRadius accepts the maximum (%1)").arg(model.brush()->radius()));
    check(near(model.brush()->radius(), model.boneParam().brush.radius),
          QStringLiteral("and the write reached the param (%1)").arg(model.boneParam().brush.radius));
    model.brush()->setRadius(kExpectedRadiusMax * 4.0);
    check(near(model.brush()->radius(), kExpectedRadiusMax),
          QStringLiteral("a write past it clamps to it (%1)").arg(model.brush()->radius()));

    // ---- the [ ] notches clamp at the same end ----
    model.brush()->setRadius(kExpectedRadiusMax);
    model.adjustBrush(3, 0); // three x1.1 steps would be 3327
    check(near(model.brush()->radius(), kExpectedRadiusMax),
          QStringLiteral("a size notch past the maximum clamps to it (%1)")
              .arg(model.brush()->radius()));

    // ---- the ALT DRAG, with the range the panel publishes ----
    ctrl::BrushDrag drag;
    drag.begin(
        QPointF(0.0, 0.0), 1.0, 100.0, 0.5, model.brush()->radiusMin(),
        model.brush()->radiusMax()
    );
    // 2px of DIAMETER per screen pixel, so a 2400 px radius climb is 2400 px of travel (1px of
    // radius per screen px at zoom 1) - the same law tests/brush_stroke.cpp [5] pins.
    drag.move(QPointF(kExpectedRadiusMax - 100.0, 0.0));
    check(near(drag.radius(), kExpectedRadiusMax),
          QStringLiteral("the drag reaches the panel's maximum (%1)").arg(drag.radius()));
    drag.move(QPointF(kExpectedRadiusMax + 2000.0, 0.0));
    check(near(drag.radius(), kExpectedRadiusMax),
          QStringLiteral("and further travel past it is discarded (%1)").arg(drag.radius()));

    // ---- and with NO range at all, the drag's own defaults are the same numbers ----
    ctrl::BrushDrag bare;
    bare.begin(QPointF(0.0, 0.0), 1.0, 100.0, 0.5);
    bare.move(QPointF(kExpectedRadiusMax - 100.0, 0.0));
    check(near(bare.radius(), kExpectedRadiusMax),
          QStringLiteral("a drag with no range clamps where the field clamps (%1)")
              .arg(bare.radius()));
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
