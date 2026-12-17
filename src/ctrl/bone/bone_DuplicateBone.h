#ifndef CTRL_BONE_DUPLICATEBONE_H
#define CTRL_BONE_DUPLICATEBONE_H

#include <QHash>
#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

    // Duplicate a rest bone's SUBTREE under the same parent. The copy gets fresh
    // bone ids, the authored rest geometry (local offset/angle, ranges, shape,
    // limits) and no animation channels; node bindings are not copied (two bones
    // must not drive one prop), and IK/copy targets that point INSIDE the copied
    // subtree are remapped to the copies. The copy is owned by the command only
    // while it is detached, so closing the project with the duplicate attached
    // cannot double-delete it.
    class DuplicateBone: public cmnd::Stable {
        core::Skeleton& mSkeleton;
        core::Bone2* mSource;
        core::Bone2* mCopy;
        bool mDetached;
        QHash<int, int> mIdMap;

        static core::Bone2* cloneRest(const core::Bone2& aSource, QHash<int, int>& aIdMap) {
            auto* copy = new core::Bone2();
            copy->setLocalGeometry(aSource.localPos(), aSource.localAngle());
            copy->setRotate(aSource.rotate());
            copy->setTranslate(QVector2D());
            copy->setScale(QVector2D(1.0f, 1.0f));
            for (int i = 0; i < 2; ++i) {
                copy->setRange(i, aSource.range(i));
            }
            copy->setShape(aSource.shape());
            copy->setRotateLimit(
                aSource.hasRotateLimit(), aSource.rotateLimitMin(), aSource.rotateLimitMax()
            );
            // The constraint TARGETS are copied raw; remapTargets() rewrites the
            // internal ones once the whole id map exists.
            copy->setIkConstraint(aSource.ikTargetBoneId(), aSource.ikChainLength());
            copy->setIkPoleTarget(aSource.ikPoleTargetBoneId());
            copy->setCopyRotation(
                aSource.copyRotationTargetBoneId(), aSource.copyRotationWeight(),
                aSource.copyRotationOffset()
            );
            copy->setName(aSource.name().isEmpty() ? QString() : aSource.name() + QStringLiteral(" Copy"));
            aIdMap.insert(aSource.boneId(), copy->boneId());
            for (const core::Bone2* child : aSource.children()) {
                copy->children().pushBack(cloneRest(*child, aIdMap));
            }
            return copy;
        }

        static void remapTargets(core::Bone2& aCopy, const QHash<int, int>& aIdMap) {
            if (aCopy.hasIkConstraint()) {
                const int target = aIdMap.value(aCopy.ikTargetBoneId(), aCopy.ikTargetBoneId());
                aCopy.setIkConstraint(target, aCopy.ikChainLength());
            }
            if (aCopy.hasIkPoleTarget()) {
                const int pole = aIdMap.value(aCopy.ikPoleTargetBoneId(), aCopy.ikPoleTargetBoneId());
                aCopy.setIkPoleTarget(pole);
            }
            if (aCopy.copyRotationTargetBoneId() > 0) {
                const int target = aIdMap.value(
                    aCopy.copyRotationTargetBoneId(), aCopy.copyRotationTargetBoneId()
                );
                aCopy.setCopyRotation(target, aCopy.copyRotationWeight(), aCopy.copyRotationOffset());
            }
            for (core::Bone2* child : aCopy.children()) {
                remapTargets(*child, aIdMap);
            }
        }

        void replaceCopyTargets(const core::Bone2& aSource) {
            // The IK/copy constraints are copied by the clone; remap the internal
            // ones AFTER the whole id map exists.
            remapTargets(*mCopy, mIdMap);
            (void)aSource;
        }

        void attach() {
            if (core::Bone2* parent = mSource->parent()) {
                parent->children().pushBack(mCopy);
            } else {
                mSkeleton.topBones().push_back(mCopy);
            }
            mCopy->updateWorldTransform();
            mSkeleton.touch();
            mDetached = false;
        }

        void detach() {
            if (core::Bone2* parent = mCopy->parent()) {
                auto& children = parent->children();
                for (auto itr = children.begin(); itr != children.end(); ++itr) {
                    if (*itr == mCopy) {
                        children.erase(itr);
                        break;
                    }
                }
            } else {
                for (int i = 0; i < mSkeleton.topBones().size(); ++i) {
                    if (mSkeleton.topBones().at(i) == mCopy) {
                        mSkeleton.topBones().removeAt(i);
                        break;
                    }
                }
            }
            mDetached = true;
        }

    public:
        DuplicateBone(core::Skeleton& aSkeleton, core::Bone2& aSource):
            mSkeleton(aSkeleton), mSource(&aSource), mCopy(nullptr), mDetached(true), mIdMap() {}

        ~DuplicateBone() override {
            if (mDetached && mCopy) {
                delete mCopy;
            }
        }

        core::Bone2* copy() const { return mCopy; }

        void exec() override {
            if (!mCopy) {
                mCopy = cloneRest(*mSource, mIdMap);
                replaceCopyTargets(*mSource);
            }
            redo();
        }

        void undo() override {
            if (mCopy && !mDetached) {
                detach();
            }
        }

        void redo() override {
            if (mCopy && mDetached) {
                attach();
            }
        }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_DUPLICATEBONE_H
