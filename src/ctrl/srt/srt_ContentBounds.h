#ifndef CTRL_SRT_CONTENTBOUNDS_H
#define CTRL_SRT_CONTENTBOUNDS_H

#include <QMatrix4x4>
#include <QRectF>
#include <QVector>

namespace core {
class ObjectNode;
}

namespace ctrl {
namespace srt {

// A node's content rectangle in the node's own content space, plus the world
// matrix that maps it. Folder bounds are the union of their visible descendants
// expressed in the folder's content space; the matrix is kept so a parent can do
// the same mapping without rebuilding the hierarchy.
//
// LIMITS (shared with the group frame): these bounds use the raw image/mesh
// rectangle plus image offset or a folder's visible-child union. They do NOT
// include FFD, bone/mesh deformation, masks or filter silhouettes; under
// rotation/non-uniform scale/shear the AABB is conservative (larger than the
// art). Hidden children of a folder are skipped, but an explicitly selected
// hidden root still contributes its own bounds.
struct ContentBounds {
    QRectF rect;
    QMatrix4x4 world;
    bool valid = false;
};

ContentBounds contentBoundsForNode(core::ObjectNode& aNode);

// World-aligned AABB of the roots' content bounds: each root's content rect
// corners are mapped by its world CSRT matrix and unioned. A root with no
// usable content rect contributes its world origin point (deterministic, and
// it does not inflate the box to a whole canvas); zero-size unions remain valid
// with a zero width/height. Rejects null/nodeless entries.
struct WorldBounds {
    QRectF rect;
    bool valid = false;
};

WorldBounds groupContentBounds(const QVector<core::ObjectNode*>& aRoots);

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_CONTENTBOUNDS_H
