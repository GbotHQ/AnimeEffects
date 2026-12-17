#ifndef CTRL_PROJECTTHUMBNAIL_H
#define CTRL_PROJECTTHUMBNAIL_H

#include <QImage>

namespace core {
class Project;
}

namespace ctrl {

// Longest edge of the PNG thumbnail a project file stores in its THMB block.
inline constexpr int kProjectThumbnailMaxSide = 256;

// Renders the first frame of the project's frame range through the same export
// renderer the exporter uses, at most aMaxSide pixels on its longest edge (a
// smaller canvas keeps its native size). The result keeps the artwork's alpha:
// a project without a background layer has transparent pixels.
//
// Returns a null QImage when no GL context is ready, the project has no valid
// canvas, or the render fails. Saving a project must never depend on this: the
// caller omits the image and ProjectSaver writes the empty THMB form instead.
QImage renderProjectThumbnail(core::Project& aProject, int aMaxSide = kProjectThumbnailMaxSide);

} // namespace ctrl

#endif // CTRL_PROJECTTHUMBNAIL_H
