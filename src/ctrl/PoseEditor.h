#ifndef CTRL_POSEEDITOR_H
#define CTRL_POSEEDITOR_H

#include <QMatrix4x4>
#include <QMap>
#include <vector>
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/AbstractCursor.h"
#include "ctrl/IEditor.h"
#include "ctrl/UILogger.h"
#include "ctrl/PoseParam.h"
#include "ctrl/pose/pose_IMode.h"
#include "ctrl/pose/pose_KeyOwner.h"
#include "ctrl/pose/pose_Target.h"
#include "ctrl/bone/bone_RigRow.h"
#include "util/Signaler.h"
namespace ctrl {
namespace pose {
    class TransBoneMode;
    class SkeletonPoseCommand;
}
} // namespace ctrl

namespace ctrl {

class PoseEditor: public IEditor {
public:
    PoseEditor(core::Project& aProject, UILogger& aUILogger);
    ~PoseEditor();

    bool setTarget(core::ObjectNode* aTarget) override;

    void updateParam(const PoseParam& aParam);
    bool updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) override;
    Qt::CursorShape cursorShape() const override;
    QCursor cursor() const override;
    void updateEvent(EventType) override;

    void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;

    // Read-only rig identity for the Pose tool. The sampled scratch pose follows
    // the playhead's variant; selecting a row mirrors into the current mode's
    // focuser so the canvas highlight and the next gesture use the same bone.
    using BoneRow = bone::RigBoneRow;
    QVector<BoneRow> boneRows() const;
    int selectedBoneId() const { return mSelectedBoneId; }
    QVector<int> selectedBoneIds() const { return mSelectedBoneIds; }
    bool selectBone(int aBoneId, bool aAdditive = false);
    bool selectBoneRange(int aBoneId, bool aAdditive = false);
    bool setBoneHidden(int aBoneId, bool aHidden, QString* aError = nullptr);
    bool setBoneLocked(int aBoneId, bool aLocked, QString* aError = nullptr);
    bool showAllBones(QString* aError = nullptr);
    bool unlockAllBones(QString* aError = nullptr);
    bool hideUnselectedBones(QString* aError = nullptr);

    // Precise numeric editing of the selected bone's sampled channels. Values
    // are absolute document values (rotation in radians here); the panel shows
    // degrees. IK-driven bones are read-only because their rotation/position is
    // produced by the solve or belongs to the constraint's target.
    struct PoseChannelState {
        bool hasBone = false;
        bool editable = false;
        bool ikDriven = false;
        bool hasIkConstraint = false;
        float ikWeight = 1.0f;
        bool hidden = false;
        bool locked = false;
        bool supportsTransform = false;
        float rotateDeg = 0.0f;
        QVector2D translate;
        QVector2D scale = QVector2D(1.0f, 1.0f);
    };
    PoseChannelState selectedPoseChannels() const;
    bool setSelectedPoseChannel(int aChannel, float aValue, QString* aError = nullptr);

    util::Signaler<void()> onBoneListChanged;

    // The rig's named pose library. A preset is data on the Skeleton; applying one
    // writes one key per channel (one undo step, value-replayed from the edits, so
    // deleting the preset afterwards does not break the undo).
    QStringList posePresetNames() const;
    // Whether the current target is a rest rig (a preset library can exist).
    bool targetHasRestRig() const { return mKeyOwner.skeleton != nullptr; }
    bool applyPosePreset(int aIndex, QString* aError = nullptr);
    bool savePosePreset(const QString& aName, QString* aError = nullptr);
    bool deletePosePreset(int aIndex, QString* aError = nullptr);
    // Replace the selected preset's VALUES with the current pose (the name stays).
    bool updatePosePreset(int aIndex, QString* aError = nullptr);
    // Materialise the current values of every AUTHORED bone channel as keys at
    // the playhead: the "key whole pose" command of the sparse-channel model. It
    // keys the animation streams (rotation/position/scale a user authored), not
    // every possible channel, so one click cannot explode the graph.
    bool keyWholePose(QString* aError = nullptr);
    // The inverse convenience: write every AUTHORED channel's REST value at the
    // playhead (rotation = the rest bone's own rotate, position 0, scale 1). One
    // undo; the channels stay authored, their keys carry the rest pose.
    bool resetPoseAtPlayhead(QString* aError = nullptr);
    // Selection-aware pose clipboard. With a bone selection only those editable
    // bones are copied/pasted; with none, the whole evaluated pose is used.
    bool canCopyPose() const;
    bool canPastePose() const;
    bool copyPose(QString* aError = nullptr);
    bool pastePose(QString* aError = nullptr);
    // Named rest variants. The Pose tool follows the switch at the playhead;
    // choosing one writes that step-held selector key in one undo step.
    QStringList rigVariantNames() const;
    int currentRigVariant() const;
    bool keyRigVariant(int aIndex, QString* aError = nullptr);
    util::Signaler<void()> onPosePresetsChanged;

private:
    void notifyPosePresets();

    void finalize();
    void resetCurrentTarget(QString* aMessage = nullptr);
    void renderOnionSkin(const core::RenderInfo& aInfo, QPainter& aPainter);
    void invalidateOnionCache();
    bool initializeKey(core::TimeLine& aLine);
    core::Bone2* findPoseBone(int aBoneId) const;
    QVector<int> editablePoseIds() const;
    void applySelectionToFocuser();
    void syncSelectionFromFocuser();
    bool commitBoneDisplay(int aBoneId, const core::Skeleton::BoneDisplayState& aState,
                           QString* aError);
    bool commitAllBoneDisplay(bool aShow, bool aUnlock, QString* aError);

    core::Project& mProject;
    UILogger& mUILogger;
    PoseParam mParam;
    pose::Target mTarget;
    pose::KeyOwner mKeyOwner;
    QScopedPointer<pose::IMode> mCurrent;
    int mUpdating = 0;
    int mSelectedBoneId = 0;
    QVector<int> mSelectedBoneIds;
    pose::SkeletonPoseCommand* mChannelCommand = nullptr;
    int mChannelCommandBoneId = 0;
    int mChannelCommandChannel = -1;
    QMap<int, core::Skeleton::PoseValue> mPoseClipboard;
    struct OnionGhost {
        std::unique_ptr<core::PoseKey::Data> pose;
        float opacity = 0.0f;
    };
    struct OnionCache {
        quint64 revision = 0;
        float frame = 0.0f;
        int rangeMin = 0;
        int rangeMax = 0;
        int before = 0;
        int after = 0;
        std::vector<OnionGhost> ghosts;
    };
    OnionCache mOnionCache;
    util::LifeLink mValidity;
};

} // namespace ctrl

#endif // CTRL_POSEEDITOR_H
