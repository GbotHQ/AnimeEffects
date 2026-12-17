#ifndef CTRL_POSE_POSECOMMAND_H
#define CTRL_POSE_POSECOMMAND_H

#include <QVector>
#include "cmnd/Stable.h"

namespace ctrl {
namespace pose {

// The one interface a pose-mode gesture rewrites while a drag is open. The
// legacy PoseKey commands and the rest-rig channel command both implement it, so
// a mode does not need two gesture types or a branch around every modify.
class PoseCommand: public cmnd::Stable {
public:
    virtual void modifyValue(float aValue) = 0;
    virtual void modifyValues(const QVector<float>& aValues) = 0;
};

} // namespace pose
} // namespace ctrl

#endif // CTRL_POSE_POSECOMMAND_H
