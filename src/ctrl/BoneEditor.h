#ifndef CTRL_BONEEDITOR_H
#define CTRL_BONEEDITOR_H

#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/AbstractCursor.h"
#include "core/BoneKey.h"
#include "core/Skeleton.h"
#include "ctrl/BoneEditMode.h"
#include "ctrl/BoneParam.h"
#include "ctrl/IEditor.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/UILogger.h"
#include "ctrl/bone/bone_IMode.h"
#include "ctrl/bone/bone_KeyOwner.h"
#include "ctrl/bone/bone_RigRow.h"
#include "ctrl/bone/bone_Target.h"
#include "ctrl/bone/bone_WeightState.h"
#include "util/Signaler.h"
#include <QVector>

namespace ctrl {
namespace bone {
    class SetCopyRotation;
    class SetRotateLimit;
    class SetRestTransform;
    class SetBoneEnvelope;
}
}

namespace ctrl {

class BoneEditor: public IEditor {
public:
    BoneEditor(core::Project& aProject, GraphicStyle& aStyle, UILogger& aUILogger);
    ~BoneEditor();

    virtual bool setTarget(core::ObjectNode* aTarget);

    // The object tree's current selection. The Bone editor keeps the rig it was
    // entered with while the selection stays inside it, and the authored-weight
    // mode scopes its actions to the selected layers. The host calls this on
    // every selection change and re-applies it after a mode reset.
    void setPaintSelection(const QVector<core::ObjectNode*>& aSelection);
    // Whether the current target can stay while the selection is this one: a
    // document rig whose owner (or one of its descendants) is selected.
    bool retainsTargetFor(const QVector<core::ObjectNode*>& aSelection) const;

    void updateParam(const BoneParam& aParam);
    virtual bool updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor);
    virtual void updateEvent(EventType);
    // Drains the PaintWeights stroke's queued stamps once per painted frame.
    virtual void flushPendingWork();

    virtual void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter);

    // The authored-weight panel's state and its actions, forwarded to the mode
    // that owns the selected bone. Outside PaintWeights every query is empty and
    // every action refuses.
    bone::WeightState weightsState() const;
    bool bakeWeights(bool aReplace, QString* aError = nullptr);
    bool revertWeights(QString* aError = nullptr);
    bool clearWeights(QString* aError = nullptr);
    // Owner-wide dormant-data cleanup; not scoped by the paint selection.
    bool pruneWeights(QString* aError = nullptr);

    // The selected bone or the field it names changed: the host re-reads
    // weightsState(). Emitted by the mode (right-click selection, an action, the
    // first stroke's implicit selection) and after a target/key reset.
    util::Signaler<void()> onWeightsStateChanged;

    // The rig outliner's row model. Name is the authored name or the pre-order
    // fallback; selected is THIS bone; ikDriven says the bone's rotation is
    // solved from a target rather than an FK channel.
    using BoneRow = bone::RigBoneRow;
    QVector<BoneRow> boneRows() const;
    int selectedBoneId() const { return mSelectedBoneId; }
    // The outliner's click: selects the bone in the editor and in the current
    // mode's focuser, so the canvas highlight follows the row.
    bool selectBone(int aBoneId);
    // One undo step. An empty name clears the authored name. Returns false (and
    // sets aError) when the bone is gone or the name is too long.
    bool renameBone(int aBoneId, const QString& aName, QString* aError = nullptr);
    // Persistent outliner state shared by every rest variant. Hiding a bone hides
    // its subtree in the rig overlay; locking protects it from canvas and precise
    // rest edits. Both are ordinary undoable rig commands, not animation keys.
    bool setBoneHidden(int aBoneId, bool aHidden, QString* aError = nullptr);
    bool setBoneLocked(int aBoneId, bool aLocked, QString* aError = nullptr);
    bool showAllBones(QString* aError = nullptr);
    bool unlockAllBones(QString* aError = nullptr);
    bool hideUnselectedBones(QString* aError = nullptr);

    // Precise rest geometry. Position is shown/edited in world space; Rotation is
    // the bone's local rest angle. Both derive local values once and replay those
    // exact values through one command per field scrub.
    struct RestTransformState {
        bool hasBone = false;
        QVector2D worldPos;
        float localAngleDeg = 0.0f;
    };
    RestTransformState selectedRestTransform() const;
    bool setBoneWorldPosition(float aX, float aY, QString* aError = nullptr);
    bool setBoneLocalAngle(float aDegrees, QString* aError = nullptr);

    // Numeric influence envelope radii. End 0 is the parent joint, end 1 is the
    // bone's own joint; component 0 is width and 1 is height.
    struct EnvelopeState {
        bool hasBone = false;
        bool hasEnvelope = false;
        QVector2D start;
        QVector2D end;
    };
    EnvelopeState selectedBoneEnvelope() const;
    bool setBoneEnvelope(int aEnd, int aComponent, float aValue, QString* aError = nullptr);
    // The rig or the selection changed: the host rebuilds the outliner.
    util::Signaler<void()> onBoneListChanged;

    // Document-level rig health and legacy-state guidance for the Bone panel.
    // Validation is read-only; selecting an issue selects its bone when one is
    // named. A multi-BoneKey timeline deliberately stays on the legacy renderer
    // because its independent pose streams cannot be merged into shared variant
    // channels without baking or changing the document model.
    QVector<core::Skeleton::ValidationIssue> validationIssues() const;
    bool hasRestRig() const;
    bool isLegacyMultiRig() const;
    int legacyBoneKeyCount() const;

    // The selected bone's hard rotation limit, in DEGREES for the panel (the
    // document stores radians). hasBone is false when nothing is selected.
    struct RotateLimitState {
        bool hasBone = false;
        bool enabled = false;
        float minDeg = -180.0f;
        float maxDeg = 180.0f;
    };
    RotateLimitState selectedRotateLimit() const;
    // One command per slider drag: a second call while the stack still holds the
    // first as modifiable rewrites it. Values are clamped to +/-360 degrees; a
    // swapped pair is normalized. False (with aError) when no bone is selected.
    bool setRotateLimit(bool aEnabled, float aMinDeg, float aMaxDeg, QString* aError = nullptr);

    // The selected bone's copy-rotation link. offsetDeg is the panel's unit; the
    // document stores radians.
    struct CopyRotationState {
        bool hasBone = false;
        int targetBoneId = 0;
        float weight = 1.0f;
        float offsetDeg = 0.0f;
    };
    CopyRotationState selectedCopyRotation() const;
    // targetBoneId 0 clears the link. An invalid target (self, a descendant, or a
    // copy cycle) is refused with aError; a swap pair/weight is clamped.
    bool setCopyRotation(
        int aTargetBoneId, float aWeight, float aOffsetDeg, QString* aError = nullptr
    );

    // The selected bone's IK assignment. The target chooser and the canvas tool
    // share the same command and prospective-chain validity rule.
    struct IkState {
        bool hasBone = false;
        bool hasConstraint = false;
        int targetBoneId = 0;
        int chainLength = 0;
    };
    IkState selectedIk() const;
    bool setIkConstraint(int aTargetBoneId, int aChainLength, QString* aError = nullptr);

    // The selected IK effector's optional pole target. Zero clears it; the pole
    // must be outside the chain/effector subtree and different from the IK target.
    struct IkPoleState {
        bool hasBone = false;
        bool hasConstraint = false;
        int targetBoneId = 0;
    };
    IkPoleState selectedIkPole() const;
    bool setIkPoleTarget(int aTargetBoneId, QString* aError = nullptr);

    // The selected bone's rest parent (0 = top level), and a reparent that KEEPS
    // the bone's world rest transform. One undo step; the bone Notifier rebuilds
    // the envelope and the influence caches.
    struct BoneParentState {
        bool hasBone = false;
        int parentBoneId = 0;
    };
    BoneParentState selectedBoneParent() const;
    bool setBoneParent(int aParentBoneId, QString* aError = nullptr);

    // Bind the object tree's selection to the selected bone: the SOCKET action.
    // The nodes may be outside the rig's subtree (a sibling prop follows a hand);
    // the owner and its ancestors are refused, and a node already bound is a
    // no-op. One undo step; the bone Notifier rebuilds the caches.
    bool hasPaintSelection() const { return !mPaintSelection.isEmpty(); }
    bool socketSelectionToBone(QString* aError = nullptr);
    // Duplicate the selected rest bone's subtree under the same parent; the
    // outliner selection moves to the copy. Fresh ids, no channels, internal
    // IK/copy targets remapped.
    bool duplicateSelectedBone(QString* aError = nullptr);

    // Named rest variants. The Bone tool opens one for authoring; duplicating
    // clones that tree with the same bone ids, while remove/rename are ordinary
    // value-replayed library commands. Base (index zero) is permanent.
    QStringList rigVariantNames() const;
    int authoringRigVariant() const;
    bool selectRigVariant(int aIndex, QString* aError = nullptr);
    bool duplicateRigVariant(QString* aError = nullptr);
    bool removeRigVariant(QString* aError = nullptr);
    bool renameRigVariant(const QString& aName, QString* aError = nullptr);

private:
    void finalize();
    void resetCurrentTarget(QString* aMessage = nullptr);
    void refreshRigVariants();
    void notifyBoneList();
    void createMode();
    void initializeKey(core::TimeLine& aLine);
    void notifyWeightsState();
    bool commitBoneEnvelope(const QVector2D& aStart, const QVector2D& aEnd, QString* aError);
    bool commitRestTransform(
        const QVector2D& aLocalPos, float aLocalAngle, bool aPosition, QString* aError
    );
    bool ensureEditableBone(int aBoneId, QString* aError);
    bool commitBoneDisplay(int aBoneId, const core::Skeleton::BoneDisplayState& aState,
                           QString* aError);
    bool commitAllBoneDisplay(bool aShow, bool aUnlock, QString* aError);

    core::Project& mProject;
    GraphicStyle& mGraphicStyle;
    UILogger& mUILogger;
    BoneParam mParam;
    QScopedPointer<bone::IMode> mCurrent;
    bone::Target mTarget;
    bone::KeyOwner mKeyOwner;
    // The tree selection in the authored-weight mode's own terms. It survives a
    // frame/key rebuild (the tree selection did not change) but not a target
    // change or a tree restructure, both of which invalidate its node pointers
    // or its rig; the host re-announces it after the tree rebuild.
    QVector<core::ObjectNode*> mPaintSelection;
    // The outliner's selection. It outlives a mode rebuild (a rig edit or a key
    // change recreates the mode) while the bone is still in the rig; a target
    // change clears it.
    int mSelectedBoneId;
    // The top of the rotate-limit edit; reused while the stack calls it modifiable.
    bone::SetRotateLimit* mRotateLimitCommand;
    bone::SetCopyRotation* mCopyRotationCommand;
    bone::SetRestTransform* mRestPositionCommand;
    int mRestPositionBoneId = 0;
    bone::SetRestTransform* mRestAngleCommand;
    int mRestAngleBoneId = 0;
    bone::SetBoneEnvelope* mEnvelopeCommand;
    int mEnvelopeBoneId = 0;
    util::LifeLink mValidity;
};

} // namespace ctrl

#endif // CTRL_BONEEDITOR_H
