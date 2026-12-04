#include "ctrl/srt/srt_ContentBounds.h"

#include <algorithm>

#include "core/ImageKey.h"
#include "core/MeshKey.h"
#include "core/ObjectNode.h"
#include "core/TimeKeyExpans.h"

namespace ctrl {
namespace srt {

namespace {

QRectF imageBounds(const core::TimeKeyExpans& aExpans) {
    const QSize size = aExpans.areaTextureSize();
    if (!size.isValid()) {
        return QRectF();
    }
    const QVector2D offset = aExpans.imageOffset();
    return QRectF(offset.x(), offset.y(), size.width(), size.height());
}

QRectF meshBounds(const core::MeshKey& aKey) {
    const core::LayerMesh& mesh = aKey.data();
    const gl::Vector3* positions = mesh.positions();
    if (!positions || mesh.vertexCount() <= 0) {
        return QRectF();
    }
    const QVector2D offset = mesh.originOffset();
    qreal minX = 0.0;
    qreal minY = 0.0;
    qreal maxX = 0.0;
    qreal maxY = 0.0;
    for (int i = 0; i < mesh.vertexCount(); ++i) {
        const qreal x = positions[i].x + offset.x();
        const qreal y = positions[i].y + offset.y();
        if (i == 0) {
            minX = maxX = x;
            minY = maxY = y;
        } else {
            minX = std::min(minX, x);
            minY = std::min(minY, y);
            maxX = std::max(maxX, x);
            maxY = std::max(maxY, y);
        }
    }
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

} // namespace

ContentBounds contentBoundsForNode(core::ObjectNode& aNode) {
    ContentBounds out;
    const core::TimeLine* timeLine = aNode.timeLine();
    if (!timeLine) {
        return out;
    }
    const core::TimeKeyExpans& expans = timeLine->current();
    out.world = expans.srt().worldCSRTMatrix();

    const core::MeshKey* meshKey = expans.areaMeshKey();
    const core::ImageKey* imageKey = expans.areaImageKey();
    if (imageKey && (!meshKey || imageKey->frame() > meshKey->frame())) {
        out.rect = imageBounds(expans);
        out.valid = out.rect.isValid();
        if (out.valid) {
            return out;
        }
    }
    if (meshKey) {
        out.rect = meshBounds(*meshKey);
        out.valid = out.rect.isValid();
        if (out.valid) {
            return out;
        }
    }

    if (aNode.canHoldChild()) {
        bool invertible = false;
        const QMatrix4x4 inverse = out.world.inverted(&invertible);
        if (invertible) {
            // A QRectF built from points has zero width/height, and QRectF::isValid()
            // is false for exactly those. Accumulate the extent explicitly; using
            // isValid() here made EVERY folder union fail and fall through to the
            // folder's fallback rect.
            bool hasUnion = false;
            qreal minX = 0.0;
            qreal minY = 0.0;
            qreal maxX = 0.0;
            qreal maxY = 0.0;
            for (core::ObjectNode* child : aNode.children()) {
                if (!child || !child->isVisible()) {
                    continue;
                }
                const ContentBounds childBounds = contentBoundsForNode(*child);
                if (!childBounds.valid) {
                    continue;
                }
                const QPointF points[4] = {
                    childBounds.world.map(childBounds.rect.topLeft()),
                    childBounds.world.map(childBounds.rect.topRight()),
                    childBounds.world.map(childBounds.rect.bottomRight()),
                    childBounds.world.map(childBounds.rect.bottomLeft())
                };
                for (const QPointF& point : points) {
                    const QPointF local = inverse.map(point);
                    if (!hasUnion) {
                        minX = maxX = local.x();
                        minY = maxY = local.y();
                        hasUnion = true;
                    } else {
                        minX = std::min(minX, local.x());
                        minY = std::min(minY, local.y());
                        maxX = std::max(maxX, local.x());
                        maxY = std::max(maxY, local.y());
                    }
                }
            }
            if (hasUnion) {
                out.rect = QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
                out.valid = true;
                return out;
            }
        }
    }

    const QRect initial = aNode.initialRect();
    if (initial.isValid()) {
        out.rect = QRectF(initial);
        out.valid = true;
    }
    return out;
}

} // namespace srt
} // namespace ctrl
