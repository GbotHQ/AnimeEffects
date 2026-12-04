#ifndef CTRL_SRT_CONTENTBOUNDS_H
#define CTRL_SRT_CONTENTBOUNDS_H

#include <QMatrix4x4>
#include <QRectF>

namespace core {
class ObjectNode;
}

namespace ctrl {
namespace srt {

// A node's content rectangle in the node's own content space, plus the world
// matrix that maps it. Folder bounds are the union of their visible descendants
// expressed in the folder's content space; the matrix is kept so a parent can do
// the same mapping without rebuilding the hierarchy.
struct ContentBounds {
    QRectF rect;
    QMatrix4x4 world;
    bool valid = false;
};

ContentBounds contentBoundsForNode(core::ObjectNode& aNode);

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_CONTENTBOUNDS_H
