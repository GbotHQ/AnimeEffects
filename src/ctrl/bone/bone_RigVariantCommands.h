#ifndef CTRL_BONE_RIGVARIANTCOMMANDS_H
#define CTRL_BONE_RIGVARIANTCOMMANDS_H

#include <utility>
#include "cmnd/Stable.h"
#include "core/Skeleton.h"

namespace ctrl {
namespace bone {

class AddRigVariant: public cmnd::Stable {
public:
    AddRigVariant(
        core::Skeleton& aSkeleton, int aIndex, int aId, QString aName,
        core::BoneKey::Data aRest
    ):
        mSkeleton(aSkeleton), mIndex(aIndex), mId(aId), mName(std::move(aName)),
        mRest(std::move(aRest)), mDone(false) {}

    void exec() override { redo(); }

    void undo() override {
        if (mDone && mSkeleton.variantId(mIndex) == mId) {
            mSkeleton.removeVariant(mIndex);
            mDone = false;
        }
    }

    void redo() override {
        if (mSkeleton.insertVariant(mIndex, mName, mRest, mId)) {
            mSkeleton.setAuthoringVariant(mIndex);
            mDone = true;
        }
    }

private:
    core::Skeleton& mSkeleton;
    int mIndex;
    int mId;
    QString mName;
    core::BoneKey::Data mRest;
    bool mDone;
};

class RemoveRigVariant: public cmnd::Stable {
public:
    explicit RemoveRigVariant(core::Skeleton& aSkeleton, int aIndex):
        mSkeleton(aSkeleton), mIndex(aIndex), mId(0), mName(), mRest(),
        mAuthoringVariant(0), mDone(false) {}

    void exec() override {
        if (mIndex <= 0 || mIndex >= mSkeleton.variantCount()) {
            return;
        }
        mId = mSkeleton.variantId(mIndex);
        mName = mSkeleton.variantName(mIndex);
        mAuthoringVariant = mSkeleton.authoringVariant();
        mSkeleton.removeVariant(mIndex, &mRest);
        mDone = true;
    }

    void undo() override {
        if (mDone && mSkeleton.insertVariant(mIndex, mName, mRest, mId)) {
            mSkeleton.setAuthoringVariant(mAuthoringVariant);
            mDone = false;
        }
    }

    void redo() override {
        if (mIndex > 0 && mIndex < mSkeleton.variantCount()
            && mSkeleton.variantId(mIndex) == mId
            && mSkeleton.variantName(mIndex) == mName) {
            mSkeleton.removeVariant(mIndex);
            mDone = true;
        }
    }

private:
    core::Skeleton& mSkeleton;
    int mIndex;
    int mId;
    QString mName;
    core::BoneKey::Data mRest;
    int mAuthoringVariant;
    bool mDone;
};

class RenameRigVariant: public cmnd::Stable {
public:
    RenameRigVariant(core::Skeleton& aSkeleton, int aIndex, QString aName):
        mSkeleton(aSkeleton), mIndex(aIndex), mOldName(), mNewName(std::move(aName)), mDone(false) {}

    void exec() override {
        if (mIndex < 0 || mIndex >= mSkeleton.variantCount()) {
            return;
        }
        mOldName = mSkeleton.variantName(mIndex);
        redo();
    }

    void undo() override {
        if (mDone && mSkeleton.renameVariant(mIndex, mOldName)) {
            mDone = false;
        }
    }

    void redo() override {
        if (mSkeleton.renameVariant(mIndex, mNewName)) {
            mDone = true;
        }
    }

private:
    core::Skeleton& mSkeleton;
    int mIndex;
    QString mOldName;
    QString mNewName;
    bool mDone;
};

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_RIGVARIANTCOMMANDS_H
