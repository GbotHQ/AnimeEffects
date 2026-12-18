#ifndef CTRL_BONE_FOCUSER_H
#define CTRL_BONE_FOCUSER_H

#include <QMatrix4x4>
#include <QVector>
#include <memory>
#include <vector>
#include "core/CameraInfo.h"
#include "core/BoneKey.h"

namespace ctrl {
namespace bone {

    class Focuser {
    public:
        Focuser();

        void setTopBones(QList<core::Bone2*>& aTopBones);
        void setFocusConnector(bool aFocus);
        void setTargetMatrix(const QMatrix4x4& aMtx);

        core::Bone2* update(const core::CameraInfo& aCamera, const QVector2D& aPos);
        void clearFocus();
        bool focusChanged() const;
        float focusRate() const { return mFocusRate; }
        // True when the cursor is on a bone joint or its drawn body, rather
        // than merely in the connector halo around it.
        bool isDirectHit() const { return mDirectHit; }

        void select(core::Bone2& aBone);
        void toggleSelect(core::Bone2& aBone);
        core::Bone2* selectingBone();
        QVector<core::Bone2*> selectingBones() const;
        void clearSelection();

    private:
        struct Selection {
            util::LifeLink link;
            util::LifeLink::Pointee<core::Bone2> bone;

            explicit Selection(core::Bone2* aBone):
                link(), bone(link.pointee(aBone)) {}
        };

        core::Bone2* updateImpl(const core::CameraInfo& aCamera, const QVector2D& aPos);

        QList<core::Bone2*>* mTopBones;
        util::LifeLink mFocusLink;
        std::vector<std::unique_ptr<Selection>> mSelections;
        core::Bone2* mLastFocus;
        bool mFocusChanged;
        bool mFocusConnector;
        float mFocusRate;
        bool mDirectHit;
        QMatrix4x4 mTargetMtx;
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_FOCUSER_H
