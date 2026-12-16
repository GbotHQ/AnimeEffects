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
// Bounds use the node's content-space geometry: a mesh area key's vertices
// plus origin offset, an image key's texture rect plus image offset (or, once
// FFD keys are authored, the post-FFD area-mesh vertices from TimeKeyExpans),
// and a folder's visible-child union mapped through the current world CSRT.
//
// LIMITS (shared with the group frame): TimeKeyExpans::ffd() gives cheap
// CPU-blended post-FFD vertices, which these bounds include. Bone/skeleton
// skinning (MeshTransformer output lives on the GPU), filters, masks, wave and
// clipping silhouettes are NOT included, and under rotation/non-uniform
// scale/shear the AABB is conservative (larger than the art). Hidden children
// of a folder are skipped, but an explicitly selected hidden root still
// contributes its own bounds.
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
