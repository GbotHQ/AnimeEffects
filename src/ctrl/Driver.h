#ifndef CTRL_DRIVER_H
#define CTRL_DRIVER_H

#include "core/Project.h"
#include "core/AbstractCursor.h"
#include "core/RenderInfo.h"
#include "core/ObjectNode.h"
#include "core/TimeKeyBlender.h"
#include <QVector>
#include "ctrl/ToolType.h"
#include "ctrl/IEditor.h"
#include "ctrl/SRTEditor.h"
#include "ctrl/FFDEditor.h"
#include "ctrl/BoneEditor.h"
#include "ctrl/PoseEditor.h"
#include "ctrl/MaskEditor.h"
#include "ctrl/MaskParam.h"
#include "ctrl/MeshEditor.h"
#include "ctrl/GraphEditor.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/DriverResources.h"
#include "ctrl/UILogger.h"
#include "util/Signaler.h"

namespace ctrl {

class Driver {
public:
    Driver(core::Project& aProject, DriverResources& aResources, GraphicStyle& aGraphicStyle, UILogger& aUILogger);

    void setTarget(core::ObjectNode* aNode);
    // The object tree's selection: `aRepresent` is its single-node face (null
    // for a multi-selection, exactly as ObjectTreeWidget publishes it), and
    // `aSelection` is the whole set in document order (a collapsed folder does
    // not narrow it). The Bone tool resolves the rig from the set and keeps it
    // while the selection stays inside; the FFD tool deforms the union of the
    // selected nodes' subtrees.
    void setSelection(core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection);
    core::ObjectNode* currentTarget() const { return mCurrentNode; }
    // True when the current tool refused the last selection/target (the
    // viewport paints the ban mark). Cleared when a param update fixes it.
    bool targetRejected() const { return mRejectedTarget; }
    void setTool(ToolType aType);
    bool updateCursor(const core::AbstractCursor& aCursor, const core::CameraInfo& aCamera);
    // Escape hook: lets the active editor cancel an in-flight gesture before
    // any global command handling. True when the key was consumed.
    bool cancelActiveEdit();
    Qt::CursorShape cursorShape() const;
    QCursor cursor() const;
    void updateFrame();
    void updateKey(core::TimeLineEvent& aEvent, bool aUndo);
    // Preview-only blend marker for an in-flight SRT gesture: same dirty
    // marking as updateKey, but no editor reset and no committed timeline
    // event. The gesture announces its queued events on release.
    void previewKey(core::TimeLineEvent& aEvent);
    // Performs the re-blend a key update asked for. updateKey only MARKS: a drag delivers dozens of
    // updates, and blending in each one starves the event loop until the platform collapses the
    // pointer's motion (the pan had the same shape and the same fix). The viewport calls this once
    // at the start of a paint, and a release calls it too, so the document is never left stale.
    void flushPendingBlend();
    // drains the editor's deferred brush work (see the .cpp): the viewport calls this EVERY frame,
    // before flushPendingBlend()
    void frameTick();
    void updateTree(core::ObjectTreeEvent& aEvent, bool aUndo);
    void updateResource(core::ResourceEvent& aEvent, bool aUndo);
    void updateProjectAttribute();

    void renderGL(const core::RenderInfo& aRenderInfo, core::ObjectNode* aGridTarget) const;
    void renderQt(const core::RenderInfo& aRenderInfo, QPainter& aPainter) const;

    // The animation graph editor. The Driver owns it for the same reason it owns
    // the tools (one owner per project), but nothing of the panel's is routed
    // through here: the panel's dock page (gui::GraphPanelWidget) feeds it its own
    // page's cursor and wheel events, and these setters are the non-event state the
    // window feeds in - the shown targets and the modifier state.
    void setGraphTargets(const QVector<core::ObjectNode*>& aTargets);
    // The modifier state the panel's own gestures read. The widget feeds it in
    // before it routes a cursor or wheel event, because neither
    // core::AbstractCursor nor the panel's own updateCursor signature carries
    // modifiers (see GraphEditor::setModifiers for what each one means).
    void setGraphModifiers(Qt::KeyboardModifiers aModifiers);
    GraphEditor* graphEditor() { return mGraphEditor.data(); }
    MaskEditor* maskEditor() { return mMaskEditor; }
    // The Bone editor the current tool routes to (null unless ToolType_Bone).
    // The paint-weights panel asks it for the selected bone's state and sends it
    // the Bake/Revert/Rebake/Clear actions; the editor owns the selection.
    BoneEditor* boneEditor() { return mBoneEditor; }
    const BoneEditor* boneEditor() const { return mBoneEditor; }
    // The Pose tool's read-only rig outliner and selected bone.
    PoseEditor* poseEditor() { return mPoseEditor; }
    const PoseEditor* poseEditor() const { return mPoseEditor; }
    bool ffdSelectAllPoints();
    bool ffdClearPointSelection();
    bool ffdResetSelectedPoints();
    bool ffdResetDeformation();
    bool ffdSetImageSpacing(int aSpacing);
    // The FFD editor's selection/key/target state changed (or the editor was
    // rebuilt): the dock re-reads FFDEditor::panelState().
    util::Signaler<void()> onFFDStateChanged;
    // The FFD editor the current tool routes to (null unless ToolType_FFD).
    // Its target set comes from the tree selection, not from `currentTarget()`:
    // a multi-selection has no representative but still deforms every selected
    // layer.
    FFDEditor* ffdEditor() { return mFFDEditor; }
    const FFDEditor* ffdEditor() const { return mFFDEditor; }
    // A SkinWeights change (a stroke frame, a bake, an undo) needs one thing from
    // the driver: a re-blend before the next frame reads the rebuilt map. The
    // owner's key caches were already rebuilt by BoneKeyUpdater.
    void updateSkinWeights(core::ObjectNode& aOwner);
    // the editor the current tool routes to (the mask editor among them): the viewport asks it for
    // the band a stroke changed, so a frame can repaint only that band
    IEditor* editor() { return mEditor.get(); }
    SRTEditor* srtEditor() { return mToolType == ToolType_SRT ? static_cast<SRTEditor*>(mEditor.get()) : nullptr; }
    const SRTEditor* srtEditor() const { return mToolType == ToolType_SRT ? static_cast<const SRTEditor*>(mEditor.get()) : nullptr; }
    // the tool this driver routes to: the ONE source of truth (the viewport used to cache it, and a
    // cache that only a tool SWITCH updates is uninitialised until the user switches something)
    ToolType toolType() const { return mToolType; }

    void updateParam(const SRTParam& aParam);
    void updateParam(const FFDParam& aParam);
    void updateParam(const BoneParam& aParam);
    void updateParam(const PoseParam& aParam);
    void updateParam(const MeshParam& aParam);
    void updateParam(const MaskParam& aParam);
    // clears the mask the mask tool is editing (one undo step)
    void clearMask();

    // The PaintWeights panel's actions. Each refuses (and the editor logs why)
    // unless the Bone editor is up with a selected bone and a document key.
    bool bakeBoneWeights(bool aReplace, QString* aError = nullptr);
    // The rig outliner's actions. A failed rename is logged, not thrown.
    bool selectBone(int aBoneId, bool aAdditive = false);
    bool selectBoneRange(int aBoneId, bool aAdditive = false);
    bool renameBone(int aBoneId, const QString& aName);
    bool setBoneHidden(int aBoneId, bool aHidden);
    bool setBoneLocked(int aBoneId, bool aLocked);
    bool showAllBones();
    bool unlockAllBones();
    bool hideUnselectedBones();
    bool setBoneWorldPosition(float aX, float aY);
    bool setBoneLocalAngle(float aDegrees);
    bool setBoneEnvelope(int aEnd, int aComponent, double aValue);
    bool setBoneRotateLimit(bool aEnabled, double aMinDeg, double aMaxDeg);
    bool setBoneCopyRotation(int aTargetBoneId, double aWeight, double aOffsetDeg);
    bool setBoneIkTarget(int aTargetBoneId, int aChainLength);
    bool setBoneIkChain(int aChainLength);
    bool setIkPoleTarget(int aTargetBoneId);
    bool setBoneParent(int aParentBoneId);
    bool socketSelectionToBone();
    bool duplicateBone();
    // Named rest variants: Bone authors the selected tree; Pose keys the switch.
    QStringList rigVariantNames() const;
    int rigVariantIndex() const;
    bool selectRigVariant(int aIndex);
    bool duplicateRigVariant();
    bool removeRigVariant();
    bool renameRigVariant(const QString& aName);
    bool keyRigVariant(int aIndex);
    // The Pose tool's preset library. Empty/unsupported for a legacy PoseKey rig.
    QStringList posePresetNames() const;
    bool posePresetsAvailable() const;
    bool applyPosePreset(int aIndex);
    bool savePosePreset(const QString& aName);
    bool deletePosePreset(int aIndex);
    bool updatePosePreset(int aIndex);
    bool keyWholePose();
    bool resetPose();
    bool copyPose();
    bool pastePose();
    bool setPoseBoneChannel(int aChannel, double aValue);
    bool revertBoneWeights(QString* aError = nullptr);
    bool clearBoneWeights(QString* aError = nullptr);
    bool pruneBoneWeights(QString* aError = nullptr);

    // The selected bone or its authored state changed: the dock re-reads
    // boneEditor()->weightsState().
    util::Signaler<void()> onBoneWeightsStateChanged;
    // The rig outliner's rows or selection changed (a target/mode rebuild, a
    // canvas click, a rename, an IK assignment, an undo).
    util::Signaler<void()> onBoneListChanged;
    // The Pose tool's preset library changed (a save/delete, or its undo/redo).
    util::Signaler<void()> onPosePresetsChanged;

private:
    static void drawOutline(const core::RenderInfo& aRenderInfo, QPainter& aPainter) ;
    static void drawBanMark(const core::RenderInfo& aRenderInfo, QPainter& aPainter);
    // Merge an event into the pending blend without notifying the editor (the
    // weight path is not a key edit; recreating the mode mid-stroke would drop
    // the stroke's target set).
    void markPendingBlend(core::TimeLineEvent& aEvent);

    core::Project& mProject;
    DriverResources& mResources;
    GraphicStyle& mGraphicStyle;
    UILogger& mUILogger;
    ToolType mToolType;
    core::TimeKeyBlender mBlender;
    // the merged key update a paint will blend
    core::TimeLineEvent mPendingEvent;
    bool mPendingBlend = false;
    QScopedPointer<IEditor> mEditor;
    // Unlike mEditor this is not owned by the tool: the graph is a HUD that
    // outlives every tool switch, so it is created once and never reset.
    QScopedPointer<GraphEditor> mGraphEditor;
    MaskEditor* mMaskEditor;
    // raw: like mMaskEditor, cleared when the Bone tool's editor is destroyed
    BoneEditor* mBoneEditor;
    // raw: the Pose tool's outliner, cleared with its editor.
    PoseEditor* mPoseEditor;
    // raw: the FFD tool needs its selection-wide API, not IEditor::setTarget
    FFDEditor* mFFDEditor;
    // The FFD point selection is tool state, not a document edit, so it survives
    // switching away and back: the editor is recreated per tool switch, but
    // SelectionState::configure() still drops it if the target set or topology
    // changed in the meantime. A tree restructure clears this snapshot because
    // its node pointers may be gone.
    ffd::SelectionState mFFDSelectionSnapshot;
    bool mHasFFDSelectionSnapshot = false;
    core::ObjectNode* mCurrentNode;
    // The tree's primary node and whole selection. `mCurrentNode` is the tool's
    // target, which the Bone tool resolves to a rig owner; these keep what the
    // tree actually selected, so switching away from Bone returns to the layer
    // the user picked rather than the rig anchor.
    core::ObjectNode* mSelectionPrimary;
    QVector<core::ObjectNode*> mSelection;
    int mOnUpdating;
    bool mRejectedTarget;
};

} // namespace ctrl

#endif // CTRL_DRIVER_H
