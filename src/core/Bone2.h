#ifndef CORE_BONE2_H
#define CORE_BONE2_H

#include <array>
#include <QVector2D>
#include <QMatrix4x4>

#include "Project.h"
#include "util/LifeLink.h"
#include "util/TreeNodeBase.h"
#include "util/TreeIterator.h"
#include "core/BoneShape.h"
#include "core/Linear2.h"
#include "core/Serializer.h"
#include "core/Deserializer.h"
namespace core {
class ObjectNode;
}

namespace core {

class Bone2: public util::TreeNodeBase<Bone2> {
public:
    typedef util::TreeNodeBase<Bone2>::Children ChildrenType;
    typedef util::TreeIterator<Bone2, ChildrenType::Iterator> Iterator;
    typedef util::TreeIterator<const Bone2, ChildrenType::ConstIterator> ConstIterator;

    Bone2();
    explicit Bone2(const Bone2& aRhs);
    ~Bone2();

    // for original bone
    void setWorldPos(const QVector2D& aWorldPos, const Bone2* aParent);
    // The raw rest geometry (the local offset/angle as stored). Authoring goes
    // through setWorldPos(); a reparent command's undo restores the captured
    // fields verbatim rather than re-deriving them.
    void setLocalGeometry(const QVector2D& aLocalPos, float aLocalAngle);
    void setRange(int aIndex, const QVector2D& aRange);
    void setShape(const BoneShape& aShape);
    QList<ObjectNode*>& bindingNodes();
    const QList<ObjectNode*>& bindingNodes() const;
    bool isBinding(const ObjectNode& aNode) const;

    // geometry info
    const QVector2D& localPos() const;
    float localAngle() const;
    const QVector2D& range(int aIndex) const;
    bool hasValidRange() const;
    // Whether the influence build can evaluate this bone's envelope at all:
    // a parentless bone is a rig anchor, not an envelope, and an empty range
    // means the same. The build and the bake share this one predicate so a new
    // rule cannot land in one path only.
    bool hasInfluenceEnvelope() const { return parent() && hasValidRange(); }
    QVector2D blendedRange(float aRate) const;
    const BoneShape& shape() const;

    // Stable identity of an authored bone within a project. It is the key
    // authored skin weights address: the influence map's uint8 index is a GPU
    // attribute and follows tree order, which edits and undo can change.
    //
    // Assigned from a file-local counter on construction, preserved by the copy
    // constructor (a cloned BoneKey addresses the same bones) and restored from
    // the file on load. A shadow reports its origin's id: it is the same bone
    // posed at another frame. Ids start at 1 and 0 is never valid.
    int boneId() const { return mOrigin ? mOrigin->mBoneId : mBoneId; }
    // A sampled pose is a shadow of one specific rest tree. Variants share bone
    // ids and topology, so cache reuse must also compare this origin.
    const Bone2* origin() const { return mOrigin; }
    // Raise the id counter so stored ids stay unique. Non-positive values are
    // not stored ids and never move the counter.
    static void reserveBoneId(int aValue);

    // Whether this and aRhs are the same authored envelope. This is the bake's
    // shared-rig test across the BoneKeys of one owner: the same id on two keys
    // may only share one baked field when this is true. Poses (mRotate) do not
    // count; the envelope is built from the rest geometry only.
    bool hasSameAuthoredGeometry(const Bone2& aRhs) const;

    // shadow bone
    Bone2* createShadow() const;

    // transform
    void setRotate(float aRotate);
    float rotate() const;
    // A parent-local offset applied before the rest direction. It is the
    // per-bone translation channel's runtime field; the rest tree keeps it at
    // zero. A root bone translates its own origin.
    void setTranslate(const QVector2D& aTranslate);
    const QVector2D& translate() const;

    // The pose scale of this bone's own frame: x stretches along the bone, y
    // across it. One is the rest scale. The scale channel's runtime value lands
    // here; the rest tree keeps it at one. A scale is NOT a rigid transform,
    // so a skeleton whose pose carries one is skinned through the matrix
    // palette (see PosePalette).
    void setScale(const QVector2D& aScale);
    const QVector2D& scale() const;

    // IK (rest data). This bone's TAIL is the effector; the solver rotates the
    // bone and up to aChainLength-1 ancestors so the tail lands on the target
    // bone's position. A chain of 0, or a target id of 0, disables it; a chain of
    // 1 is the aim/look-at case (a non-root bone turns its tail toward the
    // target). The target is a bone in the same rig and must not be the effector,
    // one of its ancestors in the chain, or a descendant of it (the solve would
    // move its own target).
    //
    // The constraint is EVALUATION, not a channel: it is applied to the sampled
    // pose and never written back, so turning it off restores the FK animation
    // exactly. A parentless control bone's tail does not move when it rotates,
    // which is why a control handle is animated through its translate channels.
    void setIkConstraint(int aTargetBoneId, int aChainLength);
    int ikTargetBoneId() const;
    int ikChainLength() const;
    bool hasIkConstraint() const;
    // Whether this effector's current chain can reach the target's current origin.
    // The parentless root is the fixed base, not a segment; the tolerance is the
    // same one the canvas warning uses.
    bool ikTargetReachable(const Bone2& aTarget) const;
    // Optional pole target selects which side the chain bends toward. It is
    // evaluation data like IK itself and never writes a channel.
    void setIkPoleTarget(int aTargetBoneId);
    int ikPoleTargetBoneId() const;
    bool hasIkPoleTarget() const;

    // The authored name. Empty means "unnamed": the UI falls back to the bone's
    // pre-order number, so a rig without names still reads sensibly and a file
    // never needs names written. Rest data (a shadow reports its origin's name).
    void setName(const QString& aName);
    const QString& name() const;

    // A hard local-rotation limit (radians, rest data). The pose's mRotate is
    // clamped to [min, max] after every sample - including the IK solve - so an
    // over-bent chain stops at the authored range. The range is the pose delta
    // itself, not an offset from the rest rotate; the UI shows degrees.
    void setRotateLimit(bool aEnabled, float aMin, float aMax);
    bool hasRotateLimit() const;
    float rotateLimitMin() const;
    float rotateLimitMax() const;

    // A copy-rotation ("follow") link: this bone's WORLD rotation follows the
    // target bone's world rotation plus an offset, blended by weight (0..1).
    // Rest data; the target must be outside this bone's subtree and must not form
    // a copy cycle. The solve runs after IK, so a prop follows the solved pose.
    void setCopyRotation(int aTargetBoneId, float aWeight, float aOffset);
    int copyRotationTargetBoneId() const;
    float copyRotationWeight() const;
    float copyRotationOffset() const;
    bool hasCopyRotation() const;

    // cache
    void updateWorldTransform();
    const QVector2D& worldPos() const;
    float worldAngle() const;
    // The world linear part: rotation and every ancestor's scale composed
    // through this bone's frame. It is a pure rotation (and exact) while no
    // scale is authored anywhere above the bone; worldScaled() is the flag that
    // says the general form is in effect.
    const Linear2& worldLinear() const;
    bool worldScaled() const { return mWorldScaled; }
    QMatrix4x4 transformationMatrix(const QVector2D& aToPos, float aToAngle) const;
    QMatrix4x4 transformationMatrix(const Bone2& aTo) const;
    QMatrix4x4 transformationMatrix(const QMatrix4x4& aToMtx) const;

    // Runtime display state projected from the owning Skeleton. Hidden is
    // effective (a hidden parent hides its subtree); locked is per bone. Neither
    // is serialized on Bone2: the Skeleton's stable-id display table is authored.
    void setHidden(bool aHidden) { mHidden = aHidden; }
    bool isHidden() const { return mHidden; }
    void setLocked(bool aLocked) { mLocked = aLocked; }
    bool isLocked() const { return mLocked; }
    // Runtime IK/FK blend for this effector. Authored on the Skeleton's
    // Channel_IkWeight track, projected here for overlay/outliner reads.
    void setIkWeightRuntime(float aWeight) { mIkWeightRuntime = aWeight; }
    float ikWeightRuntime() const { return mIkWeightRuntime; }

    // focus
    bool isFocused() const { return mFocus.isLinking(); }
    void setFocus(util::LifeLink& aLink) { mFocus = aLink; }

    // select
    bool isSelected() const { return mSelect.isLinking(); }
    void setSelect(util::LifeLink& aLink) { mSelect = aLink; }

    // serialize
    // aAnimationVersion is the owning Skeleton block version. Zero keeps the
    // historical BoneKey/PoseKey layout; 3+ gates each authored animation field
    // at the minor that introduced it.
    bool serialize(Serializer& aOut, int aAnimationVersion = 0) const;
    void deserializeFromJson(QJsonObject json, Project *aProject, const Bone2 *origin);
    QJsonObject serializeToJson();
    util::IDAssigner<const void*> boneIDAssigner;
    bool deserialize(Deserializer& aIn, int aAnimationVersion = 0);

private:
    // for shadow
    const Bone2* mOrigin;
    // identity (see boneId())
    int mBoneId;
    // geometry
    QVector2D mLocalPos;
    float mLocalAngle;
    std::array<QVector2D, 2> mRange;
    BoneShape mShape;
    // bind
    QList<ObjectNode*> mBindingNodes;
    // cache
    QVector2D mWorldPos;
    float mWorldAngle;
    Linear2 mWorldLinear;
    bool mWorldScaled;
    // transform
    float mRotate;
    QVector2D mTranslate;
    QVector2D mScale;
    int mIkTargetBoneId;
    int mIkChainLength;
    int mIkPoleTargetBoneId;
    QString mName;
    bool mRotateLimitEnabled;
    float mRotateLimitMin;
    float mRotateLimitMax;
    int mCopyRotationTargetBoneId;
    float mCopyRotationWeight;
    float mCopyRotationOffset;
    bool mHidden;
    bool mLocked;
    float mIkWeightRuntime;
    // focusing
    util::LifeLink::Node mFocus;
    util::LifeLink::Node mSelect;
};

} // namespace core

#endif // CORE_BONE2_H
