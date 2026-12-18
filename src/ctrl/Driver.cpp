#include "util/CollDetect.h"
#include "ctrl/Driver.h"
#include "core/Skeleton.h"
#include "core/VirtualTexture.h"
#include "ctrl/MaskEditor.h"
#include "ctrl/bone/bone_WeightTargets.h"

namespace {

struct ScopeCounter {
    int& count;
    explicit ScopeCounter(int& aCount): count(aCount) { ++count; }
    ~ScopeCounter() { --count; }
};

} // namespace

namespace ctrl {

Driver::Driver(core::Project& aProject, DriverResources& aResources, GraphicStyle& aGraphicStyle, UILogger& aUILogger):
    mProject(aProject),
    mResources(aResources),
    mGraphicStyle(aGraphicStyle),
    mUILogger(aUILogger),
    mToolType(ToolType_TERM),
    mBlender(aProject.objectTree()),
    mEditor(),
    mGraphEditor(new GraphEditor(aProject, aUILogger)),
    mMaskEditor(nullptr),
    mBoneEditor(nullptr),
    mPoseEditor(nullptr),
    mFFDEditor(nullptr),
    mCurrentNode(),
    mSelectionPrimary(),
    mSelection(),
    mOnUpdating(0),
    mRejectedTarget() {
    // initialize blending
    mBlender.updateCurrents(mProject.objectTree().topNode(), mProject.currentTimeInfo());
}

void Driver::setTarget(core::ObjectNode* aNode) {
    ScopeCounter counter(mOnUpdating);
    mCurrentNode = aNode;
    mRejectedTarget = false;

    if (mEditor) {
        mRejectedTarget = !mEditor->setTarget(mCurrentNode);
    }
}

void Driver::setSelection(
    core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
) {
    ScopeCounter counter(mOnUpdating);
    mSelectionPrimary = aRepresent;
    mSelection = aSelection;

    if (mToolType == ToolType_Bone) {
        // THE RIG OUTLIVES A LAYER SELECTION. Clicking a child of the rig the
        // editor is already on must not rebuild the skeleton or drop the
        // selected bone; it scopes the brush. The editor answers whether the
        // selection is still inside its rig.
        if (mBoneEditor && mBoneEditor->retainsTargetFor(aSelection)) {
            mBoneEditor->setPaintSelection(aSelection);
            mRejectedTarget = false;
            return;
        }

        core::ObjectNode* target = aRepresent;
        if (!aSelection.isEmpty()) {
            if (core::ObjectNode* owner =
                    bone::commonRigOwner(aSelection, mProject.currentTimeInfo())) {
                // Selecting descendants directly is enough: the Bone tool edits
                // their rig, not an empty transient key on the clicked layer.
                target = owner;
            } else if (aSelection.size() > 1) {
                // No single rig to anchor on. Refuse rather than silently make
                // one of the layers a new rig owner.
                target = nullptr;
                mUILogger.pushLog(
                    UILog::tr("Bone Editor : ")
                        + UILog::tr("The selected layers do not share a bone rig."),
                    UILogType_Warn
                );
            }
        }
        setTarget(target);
        if (mBoneEditor) {
            mBoneEditor->setPaintSelection(aSelection);
        }
        return;
    }

    if (mToolType == ToolType_Pose) {
        // A pose edits a RIG, not the clicked layer. Selecting a descendant of
        // the rig must resolve to its owner, exactly as the Bone tool does; a
        // multi-selection with no common rig is refused rather than silently
        // posing the first layer.
        core::ObjectNode* target = aRepresent;
        if (!aSelection.isEmpty()) {
            if (core::ObjectNode* owner =
                    bone::commonRigOwner(aSelection, mProject.currentTimeInfo())) {
                target = owner;
            } else if (aSelection.size() > 1) {
                target = nullptr;
                mUILogger.pushLog(
                    UILog::tr("Pose Editor : ")
                        + UILog::tr("The selected layers do not share a bone rig."),
                    UILogType_Warn
                );
            }
        }
        setTarget(target);
        return;
    }

    if (mToolType == ToolType_FFD && mFFDEditor) {
        // FFD DEFORMS A SET, NOT A NODE. A multi-selection has no representative
        // (ObjectTreeWidget publishes null), so routing it through setTarget
        // would drop the tool on every second selected layer. The editor resolves
        // the selection's subtrees and keeps them across frame/key resets.
        mCurrentNode = aRepresent;
        mRejectedTarget = !mFFDEditor->setSelection(aRepresent, aSelection);
        return;
    }

    if (mToolType == ToolType_SRT && mEditor) {
        // The Transform tool edits every selected root's own transform (not a
        // subtree): the whole selection in document order, with the outermost
        // selected ancestor winning. An empty selection is a normal no-target
        // (no ban mark), not a rejection.
        mCurrentNode = aRepresent;
        auto* srt = static_cast<SRTEditor*>(mEditor.data());
        mRejectedTarget = !srt->setSelection(aRepresent, aSelection);
        return;
    }

    setTarget(aRepresent);
}

void Driver::setTool(ToolType aType) {
    ScopeCounter counter(mOnUpdating);
    if (mFFDEditor && mToolType == ToolType_FFD) {
        mFFDSelectionSnapshot = mFFDEditor->selection();
        mHasFFDSelectionSnapshot = true;
    }
    mToolType = aType;
    mEditor.reset();
    // The old editor is gone with mEditor; this must not be readable as the new
    // tool's editor while the new tool is being constructed.
    mFFDEditor = nullptr;
    mPoseEditor = nullptr;

    if (mToolType == ToolType_Cursor) {
    } else if (mToolType == ToolType_SRT) {
        auto* editor = new SRTEditor(mProject, mUILogger);
        mEditor.reset(editor);
    } else if (mToolType == ToolType_Bone) {
        auto* editor = new BoneEditor(mProject, mGraphicStyle, mUILogger);
        mBoneEditor = editor;
        // The editor owns the selected bone; its state changes must reach the
        // panel even when the change came from a canvas click.
        editor->onWeightsStateChanged.connect([this]() { onBoneWeightsStateChanged(); });
        editor->onBoneListChanged.connect([this]() { onBoneListChanged(); });
        mEditor.reset(editor);
    } else if (mToolType == ToolType_Pose) {
        auto* poseEditor = new PoseEditor(mProject, mUILogger);
        mPoseEditor = poseEditor;
        poseEditor->onPosePresetsChanged.connect([this]() { onPosePresetsChanged(); });
        poseEditor->onBoneListChanged.connect([this]() { onBoneListChanged(); });
        mEditor.reset(poseEditor);
    } else if (mToolType == ToolType_Mesh) {
        mEditor.reset(new MeshEditor(mProject, mUILogger));
    } else if (mToolType == ToolType_FFD) {
        auto* editor = new FFDEditor(mProject, mResources, mUILogger);
        mFFDEditor = editor;
        editor->onStateChanged.connect([this]() { onFFDStateChanged(); });
        mEditor.reset(editor);
    } else if (mToolType == ToolType_Mask) {
        // the raster paint tool; it keeps a raw pointer for the panel's Clear, so it
        // is cleared with the editor's lifetime
        mMaskEditor = new MaskEditor(mProject);
        mEditor.reset(mMaskEditor);
    }
    if (mToolType != ToolType_Mask) {
        mMaskEditor = nullptr;
    }
    if (mToolType != ToolType_Bone) {
        mBoneEditor = nullptr;
    }

    if (mToolType == ToolType_Bone) {
        // Resolve the rig from the selection (or keep an established one), and
        // hand the authored-weight mode its scope.
        setSelection(mSelectionPrimary, mSelection);
    } else if (mToolType == ToolType_FFD || mToolType == ToolType_SRT) {
        // The same set the tree published: switching tools must not narrow a
        // multi-selection back to the primary node (there is none), and the
        // Transform tool needs its whole target set too.
        setSelection(mSelectionPrimary, mSelection);
        if (mToolType == ToolType_FFD && mFFDEditor && mHasFFDSelectionSnapshot) {
            mFFDEditor->restoreSelection(mFFDSelectionSnapshot);
            mFFDSelectionSnapshot.resetAll();
            mHasFFDSelectionSnapshot = false;
        }
    } else {
        // The tree's primary node, not the Bone tool's resolved rig anchor:
        // switching from Bone on a selected child must edit that child.
        setTarget(mSelectionPrimary);
    }
}

bool Driver::updateCursor(const core::AbstractCursor& aCursor, const core::CameraInfo& aCamera) {
    ScopeCounter counter(mOnUpdating);

    // stop animation
    if (aCursor.emitsLeftPressedEvent() && mToolType != ToolType_Cursor) {
        mProject.animator().stop();
    }

    // THE VIEWPORT'S events are the TOOLS' alone. The graph panel used to arbitrate
    // here as a viewport overlay, against GraphEditor::currentPanelRect (the WHOLE
    // viewport), so a canvas press could open a graph marquee instead of running the
    // current tool. The panel lives in the dock now: gui::GraphPanelWidget owns its
    // own page's events and is the only thing that routes them to the editor (see
    // its routeCursor), so nothing of the panel's is decided here - no rect test, no
    // visibility flag, and no press the user aimed at the canvas can be swallowed by
    // it.
    if (mEditor) {
        return mEditor->updateCursor(aCamera, aCursor);
    }

    return false;
}

bool Driver::cancelActiveEdit() {
    return mEditor && mEditor->cancelEdit();
}

Qt::CursorShape Driver::cursorShape() const {
    return mEditor ? mEditor->cursorShape() : Qt::ArrowCursor;
}

QCursor Driver::cursor() const {
    return mEditor ? mEditor->cursor() : QCursor(Qt::ArrowCursor);
}

void Driver::updateFrame() {
    ScopeCounter counter(mOnUpdating);

    const core::TimeInfo time = mProject.currentTimeInfo();
    for (core::ObjectNode::Iterator itr(mProject.objectTree().topNode()); itr.hasNext();) {
        core::ObjectNode* node = itr.next();
        if (!node->timeLine()) {
            continue;
        }
        if (core::Skeleton* skeleton = node->timeLine()->skeleton()) {
            if (skeleton->variantIndexAt(time) != skeleton->cacheVariant()) {
                mBlender.clearCaches(node);
                skeleton->resetCaches(mProject, *node, time);
            }
        }
    }

    // update blending
    mBlender.updateCurrents(mProject.objectTree().topNode(), time);

    if (mEditor) {
        mEditor->updateEvent(IEditor::EventType_Frame);
    }
}

void Driver::markPendingBlend(core::TimeLineEvent& aEvent) {
    if (mPendingBlend) {
        for (core::TimeLineEvent::Target& target : aEvent.targets())
            mPendingEvent.targets().append(target);
        for (core::TimeLineEvent::Target& target : aEvent.baseValueTargets())
            mPendingEvent.baseValueTargets().append(target);
        if (mPendingEvent.type() < aEvent.type())
            mPendingEvent.setType(aEvent.type());
    } else {
        mPendingEvent = aEvent;
        mPendingBlend = true;
    }
}

void Driver::previewKey(core::TimeLineEvent& aEvent) {
    markPendingBlend(aEvent);
}

void Driver::updateKey(core::TimeLineEvent& aEvent, bool aUndo) {
#if 0
    qDebug() << "type: " << aEvent.type() << (aUndo ? " undo" : " redo");
    for (const TimeLineEvent::Target& target : aEvent.targets())
    {
        qDebug() << target.pos.index() << target.subIndex;
    }
#endif
    (void)aUndo;

    // MARK DIRTY, DO NOT RE-BLEND. Re-blending here means once per mouse sample, and a drag
    // delivers dozens: the loop is then busy in the blend instead of draining the pointer, and the
    // platform collapses the motion it could not deliver (measured: 40 of 40 moves with no drag in
    // flight, 8-10 of 40 during one, handler 0.4ms). The pan had the same shape and was fixed the
    // same way - mark, and do the work once per painted frame (flushPendingBlend).
    markPendingBlend(aEvent);

    if (mOnUpdating > 0)
        return;

    // An undo/redo arrives as a key event. Resolve deferred drag samples first so
    // editors rebuilding their scratch state copy the settled document, not the
    // pre-undo blended cache (this was the FFD undo snap-back).
    flushPendingBlend();
    if (mEditor) {
        mEditor->updateEvent(IEditor::EventType_TimeKey);
    }
}

void Driver::frameTick() {
    // THE EDITOR'S DEFERRED WORK IS DRAINED HERE, INDEPENDENT OF THE BLEND. Measured on an FFD stroke:
    // 22 drag updates reached `ffd::BrushMode` in State_Draw with a valid target and queued their
    // stamps, while `flushPendingWork` never ran (26 calls of flushPendingBlend all had pending=0 and
    // returned first) - so every stamp stayed in the queue and the brush did nothing. The frame drains
    // it unconditionally; blending is a separate duty that still only happens when something changed.
    //
    // THE DRAIN IS THE EDITOR'S OWN WORK, so a key event it pushes must not route back as news. The
    // FFD stroke pushes its key's command here; without this scope, updateKey() would reset the
    // editor in the middle of flushPendingWork(), deleting the mode that is draining its queue (and
    // splitting one stroke into a PushKey command plus a ChangeKeyValue command). The pending blend
    // is still marked - updateKey does that before the guard - so the frame lands.
    ScopeCounter counter(mOnUpdating);
    if (mEditor)
        mEditor->flushPendingWork();
}

void Driver::updateSkinWeights(core::ObjectNode& aOwner) {
    // The owner's BoneKey caches were already rebuilt by BoneKeyUpdater (the
    // Project signal that got us here); the blend only has to re-derive the
    // per-node expans pointers and matrices from them. No editor event: this is
    // not a key edit, and a mode reset here would end the stroke that asked for
    // it. The next paint's flushPendingBlend does the work once.
    core::TimeLineEvent event;
    event.setType(core::TimeLineEvent::Type_ChangeKeyValue);
    event.pushTarget(aOwner, core::TimeKeyType_Bone, mProject.animator().currentFrame().get());
    markPendingBlend(event);
    // An undo/redo of an authored-weight command reaches the document without
    // the mode, so the panel's state has to be re-read here too.
    onBoneWeightsStateChanged();
}

bool Driver::selectBone(int aBoneId, bool aAdditive) {
    if (auto* editor = dynamic_cast<PoseEditor*>(mEditor.data())) {
        return editor->selectBone(aBoneId, aAdditive);
    }
    return mBoneEditor && mBoneEditor->selectBone(aBoneId);
}

bool Driver::selectBoneRange(int aBoneId, bool aAdditive) {
    if (auto* editor = dynamic_cast<PoseEditor*>(mEditor.data())) {
        return editor->selectBoneRange(aBoneId, aAdditive);
    }
    return false;
}

bool Driver::renameBone(int aBoneId, const QString& aName) {
    QString error;
    if (mBoneEditor && mBoneEditor->renameBone(aBoneId, aName, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setBoneHidden(int aBoneId, bool aHidden) {
    ScopeCounter counter(mOnUpdating);
    QString error;
    if (auto* editor = dynamic_cast<PoseEditor*>(mEditor.data())) {
        if (editor->setBoneHidden(aBoneId, aHidden, &error)) return true;
    } else if (mBoneEditor && mBoneEditor->setBoneHidden(aBoneId, aHidden, &error)) {
        return true;
    }
    if (!error.isEmpty()) mUILogger.pushLog(error, UILogType_Warn);
    return false;
}

bool Driver::setBoneLocked(int aBoneId, bool aLocked) {
    ScopeCounter counter(mOnUpdating);
    QString error;
    if (auto* editor = dynamic_cast<PoseEditor*>(mEditor.data())) {
        if (editor->setBoneLocked(aBoneId, aLocked, &error)) return true;
    } else if (mBoneEditor && mBoneEditor->setBoneLocked(aBoneId, aLocked, &error)) {
        return true;
    }
    if (!error.isEmpty()) mUILogger.pushLog(error, UILogType_Warn);
    return false;
}

bool Driver::showAllBones() {
    ScopeCounter counter(mOnUpdating);
    QString error;
    if (auto* editor = dynamic_cast<PoseEditor*>(mEditor.data())) {
        if (editor->showAllBones(&error)) return true;
    } else if (mBoneEditor && mBoneEditor->showAllBones(&error)) {
        return true;
    }
    if (!error.isEmpty()) mUILogger.pushLog(error, UILogType_Warn);
    return false;
}

bool Driver::unlockAllBones() {
    ScopeCounter counter(mOnUpdating);
    QString error;
    if (auto* editor = dynamic_cast<PoseEditor*>(mEditor.data())) {
        if (editor->unlockAllBones(&error)) return true;
    } else if (mBoneEditor && mBoneEditor->unlockAllBones(&error)) {
        return true;
    }
    if (!error.isEmpty()) mUILogger.pushLog(error, UILogType_Warn);
    return false;
}

bool Driver::hideUnselectedBones() {
    ScopeCounter counter(mOnUpdating);
    QString error;
    if (auto* editor = dynamic_cast<PoseEditor*>(mEditor.data())) {
        if (editor->hideUnselectedBones(&error)) return true;
    } else if (mBoneEditor && mBoneEditor->hideUnselectedBones(&error)) {
        return true;
    }
    if (!error.isEmpty()) mUILogger.pushLog(error, UILogType_Warn);
    return false;
}

bool Driver::setBoneWorldPosition(float aX, float aY) {
    ScopeCounter counter(mOnUpdating);
    QString error;
    if (mBoneEditor && mBoneEditor->setBoneWorldPosition(aX, aY, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setBoneLocalAngle(float aDegrees) {
    ScopeCounter counter(mOnUpdating);
    QString error;
    if (mBoneEditor && mBoneEditor->setBoneLocalAngle(aDegrees, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setBoneEnvelope(int aEnd, int aComponent, double aValue) {
    ScopeCounter counter(mOnUpdating);
    QString error;
    if (mBoneEditor && mBoneEditor->setBoneEnvelope(aEnd, aComponent, float(aValue), &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setBoneRotateLimit(bool aEnabled, double aMinDeg, double aMaxDeg) {
    QString error;
    if (mBoneEditor && mBoneEditor->setRotateLimit(
            aEnabled, float(aMinDeg), float(aMaxDeg), &error
        )) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setBoneCopyRotation(int aTargetBoneId, double aWeight, double aOffsetDeg) {
    QString error;
    if (mBoneEditor && mBoneEditor->setCopyRotation(
            aTargetBoneId, float(aWeight), float(aOffsetDeg), &error
        )) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setBoneIkTarget(int aTargetBoneId, int aChainLength) {
    QString error;
    if (mBoneEditor && mBoneEditor->setIkConstraint(aTargetBoneId, aChainLength, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setBoneIkChain(int aChainLength) {
    if (!mBoneEditor) {
        return false;
    }
    const ctrl::BoneEditor::IkState state = mBoneEditor->selectedIk();
    if (!state.hasConstraint) {
        return true;
    }
    return setBoneIkTarget(state.targetBoneId, aChainLength);
}

bool Driver::setIkPoleTarget(int aTargetBoneId) {
    QString error;
    if (mBoneEditor && mBoneEditor->setIkPoleTarget(aTargetBoneId, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

QStringList Driver::posePresetNames() const {
    const auto* editor = dynamic_cast<const PoseEditor*>(mEditor.data());
    return editor ? editor->posePresetNames() : QStringList();
}

bool Driver::posePresetsAvailable() const {
    const auto* editor = dynamic_cast<const PoseEditor*>(mEditor.data());
    return editor && editor->targetHasRestRig();
}

bool Driver::applyPosePreset(int aIndex) {
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->applyPosePreset(aIndex, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::savePosePreset(const QString& aName) {
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->savePosePreset(aName, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::deletePosePreset(int aIndex) {
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->deletePosePreset(aIndex, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::socketSelectionToBone() {
    QString error;
    if (mBoneEditor && mBoneEditor->socketSelectionToBone(&error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::updatePosePreset(int aIndex) {
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->updatePosePreset(aIndex, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::keyWholePose() {
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->keyWholePose(&error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::duplicateBone() {
    QString error;
    if (mBoneEditor && mBoneEditor->duplicateSelectedBone(&error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

QStringList Driver::rigVariantNames() const {
    if (mToolType == ToolType_Bone && mBoneEditor) {
        return mBoneEditor->rigVariantNames();
    }
    if (auto* editor = dynamic_cast<const PoseEditor*>(mEditor.data())) {
        return editor->rigVariantNames();
    }
    return QStringList();
}

int Driver::rigVariantIndex() const {
    if (mToolType == ToolType_Bone && mBoneEditor) {
        return mBoneEditor->authoringRigVariant();
    }
    if (auto* editor = dynamic_cast<const PoseEditor*>(mEditor.data())) {
        return editor->currentRigVariant();
    }
    return -1;
}

bool Driver::selectRigVariant(int aIndex) {
    QString error;
    if (mBoneEditor && mBoneEditor->selectRigVariant(aIndex, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::duplicateRigVariant() {
    QString error;
    if (mBoneEditor && mBoneEditor->duplicateRigVariant(&error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::removeRigVariant() {
    QString error;
    if (mBoneEditor && mBoneEditor->removeRigVariant(&error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::renameRigVariant(const QString& aName) {
    QString error;
    if (mBoneEditor && mBoneEditor->renameRigVariant(aName, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::keyRigVariant(int aIndex) {
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->keyRigVariant(aIndex, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::resetPose() {
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->resetPoseAtPlayhead(&error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::copyPose() {
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->copyPose(&error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::pastePose() {
    ScopeCounter counter(mOnUpdating);
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->pastePose(&error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setPoseBoneChannel(int aChannel, double aValue) {
    ScopeCounter counter(mOnUpdating);
    auto* editor = dynamic_cast<PoseEditor*>(mEditor.data());
    QString error;
    if (editor && editor->setSelectedPoseChannel(aChannel, float(aValue), &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::setBoneParent(int aParentBoneId) {
    QString error;
    if (mBoneEditor && mBoneEditor->setBoneParent(aParentBoneId, &error)) {
        return true;
    }
    if (!error.isEmpty()) {
        mUILogger.pushLog(error, UILogType_Warn);
    }
    return false;
}

bool Driver::bakeBoneWeights(bool aReplace, QString* aError) {
    return mBoneEditor && mBoneEditor->bakeWeights(aReplace, aError);
}

bool Driver::revertBoneWeights(QString* aError) {
    return mBoneEditor && mBoneEditor->revertWeights(aError);
}

bool Driver::clearBoneWeights(QString* aError) {
    return mBoneEditor && mBoneEditor->clearWeights(aError);
}

bool Driver::pruneBoneWeights(QString* aError) {
    return mBoneEditor && mBoneEditor->pruneWeights(aError);
}

void Driver::flushPendingBlend() {
    if (!mPendingBlend)
        return;
    mPendingBlend = false;
    // ONE reset for the union of everything the frame asked for: clearCaches walks targets, so a
    // merged list is the same answer as the sum of the parts.
    mBlender.clearCaches(mPendingEvent);
    mPendingEvent = core::TimeLineEvent();
    mBlender.updateCurrents(mProject.objectTree().topNode(), mProject.currentTimeInfo());
}

void Driver::updateTree(core::ObjectTreeEvent& aEvent, bool aUndo) {
    (void)aUndo;
    ScopeCounter counter(mOnUpdating);

    // reset blending
    for (auto root : aEvent.roots()) {
        mBlender.clearCaches(root);
    }

    mBlender.updateCurrents(mProject.objectTree().topNode(), mProject.currentTimeInfo());

    // A restructure may delete nodes the remembered FFD selection points at.
    mFFDSelectionSnapshot.resetAll();
    mHasFFDSelectionSnapshot = false;

    if (mEditor) {
        mEditor->updateEvent(IEditor::EventType_Tree);
    }
}

void Driver::updateResource(core::ResourceEvent& aEvent, bool aUndo) {
    (void)aEvent;
    (void)aUndo;
    ScopeCounter counter(mOnUpdating);

    // reset blending
    mBlender.clearCaches(mProject.objectTree().topNode());
    mBlender.updateCurrents(mProject.objectTree().topNode(), mProject.currentTimeInfo());

    if (mEditor) {
        mEditor->updateEvent(IEditor::EventType_Resource);
    }
}

void Driver::updateProjectAttribute() {
    ScopeCounter counter(mOnUpdating);

    // reset blending
    mBlender.clearCaches(mProject.objectTree().topNode());
    mBlender.updateCurrents(mProject.objectTree().topNode(), mProject.currentTimeInfo());

    if (mEditor) {
        mEditor->updateEvent(IEditor::EventType_ProjectAttribute);
    }
}

void Driver::renderGL(const core::RenderInfo& aRenderInfo, core::ObjectNode* aGridTarget) const {
    // THE PAGED TEXTURES' FRAME: map last frame's demand, upload what this frame will sample,
    // then draw; afterwards issue this frame's demand readbacks. Both are no-ops with the
    // switch off, and both are inside this one call so the viewport, the exporter and the
    // headless render tool share one frame boundary.
    core::VirtualTexture::beginFrame();

    auto& tree = mProject.objectTree();
    auto info = aRenderInfo;
    if (mToolType == ToolType_Bone) {
        info.nonPosed = true;
    } else if (mToolType == ToolType_Mesh) {
        info.originMesh = true;
    }

    tree.render(info, false);

    if (aGridTarget && aGridTarget->renderer()) {
        info.isGrid = true;
        core::TimeCacheAccessor accessor(*aGridTarget, tree.timeCacheLock(), info.time, false);
        aGridTarget->renderer()->render(info, accessor);
    }

    core::VirtualTexture::endFrame();
}

void Driver::renderQt(const core::RenderInfo& aRenderInfo, QPainter& aPainter) const {
    auto info = aRenderInfo;
    if (mToolType == ToolType_Bone) {
        info.nonPosed = true;
    }

    // draw editor
    if (mEditor) {
        mEditor->renderQt(info, aPainter);
    }

    // draw outline
    drawOutline(info, aPainter);

    // draw ban mark
    if (mRejectedTarget) {
        drawBanMark(info, aPainter);
    }

    // The animation graph is not painted here: it is the timeline dock's Graph page
    // (gui::GraphPanelWidget), which composes its own frame from the shared editor.
    // This pass is the viewport's canvas and tools only; the graph's old QPainter
    // renderer (ctrl::graph::Renderer) and GraphEditor::renderQt were removed with the
    // cutover.
}

void Driver::setGraphTargets(const QVector<core::ObjectNode*>& aTargets) {
    mGraphEditor->setTargets(aTargets);
}

void Driver::setGraphModifiers(Qt::KeyboardModifiers aModifiers) {
    mGraphEditor->setModifiers(aModifiers);
}

void Driver::drawOutline(const core::RenderInfo& aRenderInfo, QPainter& aPainter) {
    aPainter.setBrush(Qt::NoBrush);
    {
        QPen pen(QBrush(QColor(255, 255, 255, 128)), 1.5f, Qt::CustomDashLine);
        QVector<qreal> dashes;
        dashes << 4 << 4;
        pen.setDashPattern(dashes);
        aPainter.setPen(pen);
    }
    aPainter.setRenderHint(QPainter::Antialiasing);

    auto quad = aRenderInfo.camera.screenImageQuadangle();

#if 0 // qpainter bug? Some strange lines are rendered when very big values are assigned.
    aPainter.drawLine(quad[0].toPointF(), quad[1].toPointF());
    aPainter.drawLine(quad[1].toPointF(), quad[2].toPointF());
    aPainter.drawLine(quad[2].toPointF(), quad[3].toPointF());
    aPainter.drawLine(quad[3].toPointF(), quad[0].toPointF());
#elif 0
    const QPointF poly[5] = {
        quad[0].toPointF(), quad[1].toPointF(), quad[2].toPointF(), quad[3].toPointF(), quad[0].toPointF()};
    aPainter.drawConvexPolygon(poly, 5);
#else
    const QRectF scrRect(QPointF(0, 0), aRenderInfo.camera.screenSize());

    for (int i = 0; i < 4; ++i) {
        const int k = (i + 1) % 4;
        if (util::CollDetect::intersects(scrRect, util::Segment2D(quad[i], quad[k] - quad[i]))) {
            aPainter.drawLine(quad[i].toPointF(), quad[k].toPointF());
        }
    }
#endif
}

void Driver::drawBanMark(const core::RenderInfo& aRenderInfo, QPainter& aPainter) {
    aPainter.setRenderHint(QPainter::Antialiasing);
#if 0
    aPainter.setBrush(QBrush(QColor(0, 0, 0, 128)));
    aPainter.setPen(Qt::NoPen);

    const QPointF c = aRenderInfo.camera.screenCenter().toPointF();
    const QSize scrSize = aRenderInfo.camera.screenSize();
    const float r = std::min(scrSize.width(), scrSize.height());
    const float r1 = r * 0.04f;
    const float r2 = r * 0.20f;

    const QPointF a[4] = { c + QPointF(0.0f, -r1), c + QPointF(r1, 0.0f), c + QPointF(0.0f, r1), c + QPointF(-r1, 0.0f) };
    aPainter.drawConvexPolygon(a, 4);

    const QPointF x[4] = { QPointF(r2, -r2), QPointF(r2, r2), QPointF(-r2, r2), QPointF(-r2, -r2) };

    for (int i = 0; i < 4; ++i)
    {
        auto k = (i + 1) % 4;
        const QPointF b[4] = { a[k], a[i], a[i] + x[i], a[k] + x[i] };
        aPainter.drawConvexPolygon(b, 4);
    }
#elif 1
    aPainter.setBrush(Qt::NoBrush);
    aPainter.setPen(QPen(QColor(0, 0, 0, 128)));
    auto quad = aRenderInfo.camera.screenImageQuadangle();
    aPainter.drawLine(quad[1].toPointF(), quad[3].toPointF());
#endif
}

void Driver::updateParam(const SRTParam& aParam) {
    XC_ASSERT(mToolType == ToolType_SRT);

    auto* editor = static_cast<SRTEditor*>(mEditor.data());
    editor->updateParam(aParam);
    if (mRejectedTarget) {
        // A param change can make a previously refused selection valid, e.g.
        // the tools model auto-correcting a group selection from Move Centroid
        // to Transform. Re-evaluate so the ban mark does not outlive the reason.
        mRejectedTarget = !editor->setSelection(mSelectionPrimary, mSelection);
    }
}

void Driver::updateParam(const FFDParam& aParam) {
    XC_ASSERT(mToolType == ToolType_FFD);

    ((FFDEditor*)mEditor.data())->updateParam(aParam);
}

void Driver::updateParam(const BoneParam& aParam) {
    XC_ASSERT(mToolType == ToolType_Bone);

    ((BoneEditor*)mEditor.data())->updateParam(aParam);
}

void Driver::updateParam(const PoseParam& aParam) {
    XC_ASSERT(mToolType == ToolType_Pose);

    ((PoseEditor*)mEditor.data())->updateParam(aParam);
}

void Driver::updateParam(const MeshParam& aParam) {
    XC_ASSERT(mToolType == ToolType_Mesh);

    ((MeshEditor*)mEditor.data())->updateParam(aParam);
}

void Driver::updateParam(const MaskParam& aParam) {
    XC_ASSERT(mToolType == ToolType_Mask);
    if (!mMaskEditor)
        return;

    mMaskEditor->setParam(aParam);
}

void Driver::clearMask() {
    if (mMaskEditor)
        mMaskEditor->clearMask();
}

bool Driver::ffdSelectAllPoints() {
    if (!mFFDEditor || mFFDEditor->param().type != FFDParam::Type_Drag)
        return false;
    mFFDEditor->selectAllPoints();
    return true;
}

bool Driver::ffdClearPointSelection() {
    if (!mFFDEditor || mFFDEditor->param().type != FFDParam::Type_Drag)
        return false;
    mFFDEditor->clearPointSelection();
    return true;
}

bool Driver::ffdResetSelectedPoints() {
    return mFFDEditor && mFFDEditor->param().type == FFDParam::Type_Drag
        && mFFDEditor->resetSelectedPoints();
}

bool Driver::ffdResetDeformation() {
    return mFFDEditor && mFFDEditor->param().type == FFDParam::Type_Drag
        && mFFDEditor->resetDeformation();
}

bool Driver::ffdSetImageSpacing(int aSpacing) {
    return mFFDEditor && mFFDEditor->param().type == FFDParam::Type_Drag
        && mFFDEditor->setImageSpacing(aSpacing);
}

} // namespace ctrl
