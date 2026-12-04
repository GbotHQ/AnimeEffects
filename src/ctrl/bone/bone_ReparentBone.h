#ifndef CTRL_BONE_REPARENTBONE_H
#define CTRL_BONE_REPARENTBONE_H

#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

    // Move a rest bone under a different parent (or to the top level) WITHOUT
    // moving it in the world: the command captures the world rest transform and
    // re-derives the local geometry under the new parent. Undo restores the old
    // parent and the exact captured local fields (no re-derivation drift).
    //
    // The caller validates with Skeleton::reparentTargetIsValid and wraps the
    // command in the bone Notifier (a Bone timeline event rebuilds the envelope
    // and the influence caches).
    class ReparentBone: public cmnd::Stable {
        core::Skeleton& mSkeleton;
        int mBoneId;
        int mOldParentId;
        int mNewParentId;
        // The old local state, restored verbatim on undo.
        QVector2D mOldLocalPos;
        float mOldLocalAngle;
        float mOldRotate;
        QVector2D mOldTranslate;
        // The world rest transform to preserve on redo.
        QVector2D mWorldPos;
        float mWorldAngle;
        bool mDone;

        core::Bone2* find(int aBoneId) const { return aBoneId > 0 ? mSkeleton.findBone(aBoneId) : nullptr; }

        bool detach(core::Bone2& aBone) {
            if (core::Bone2* parent = aBone.parent()) {
                auto& children = parent->children();
                for (auto itr = children.begin(); itr != children.end(); ++itr) {
                    if (*itr == &aBone) {
                        children.erase(itr);
                        return true;
                    }
                }
                return false;
            }
            for (int i = 0; i < mSkeleton.topBones().size(); ++i) {
                if (mSkeleton.topBones().at(i) == &aBone) {
                    mSkeleton.topBones().removeAt(i);
                    return true;
                }
            }
            return false;
        }

        void attach(core::Bone2& aBone, core::Bone2* aParent) {
            if (aParent) {
                aParent->children().pushBack(&aBone);
            } else {
                mSkeleton.topBones().push_back(&aBone);
            }
        }

        void applyTo(int aParentId, bool aUseWorld) {
            core::Bone2* bone = find(mBoneId);
            if (!bone) {
                return;
            }
            detach(*bone);
            core::Bone2* parent = find(aParentId);
            attach(*bone, parent);
            if (aUseWorld) {
                // The parent's cache is the rest world; setWorldPos() derives this
                // bone's local angle/offset from it.
                if (parent) {
                    parent->updateWorldTransform();
                }
                bone->setWorldPos(mWorldPos, parent);
            }
            bone->updateWorldTransform();
            mSkeleton.touch();
        }

    public:
        ReparentBone(core::Skeleton& aSkeleton, int aBoneId, int aNewParentId):
            mSkeleton(aSkeleton),
            mBoneId(aBoneId),
            mOldParentId(0),
            mNewParentId(aNewParentId),
            mOldLocalPos(),
            mOldLocalAngle(0.0f),
            mOldRotate(0.0f),
            mOldTranslate(),
            mWorldPos(),
            mWorldAngle(0.0f),
            mDone(false) {}

        void exec() override {
            if (const core::Bone2* bone = find(mBoneId)) {
                mOldParentId = bone->parent() ? bone->parent()->boneId() : 0;
                mOldLocalPos = bone->localPos();
                mOldLocalAngle = bone->localAngle();
                mOldRotate = bone->rotate();
                mOldTranslate = bone->translate();
                mWorldPos = bone->worldPos();
                mWorldAngle = bone->worldAngle();
            }
            redo();
        }

        void undo() override {
            core::Bone2* bone = find(mBoneId);
            if (!bone) {
                mDone = false;
                return;
            }
            detach(*bone);
            attach(*bone, find(mOldParentId));
            // The exact captured locals, not a re-derivation: a parent chain edits
            // after this command must not make the undo land elsewhere.
            bone->setLocalGeometry(mOldLocalPos, mOldLocalAngle);
            bone->setRotate(mOldRotate);
            bone->setTranslate(mOldTranslate);
            bone->updateWorldTransform();
            mSkeleton.touch();
            mDone = false;
        }

        void redo() override {
            applyTo(mNewParentId, true);
            mDone = true;
        }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_REPARENTBONE_H
