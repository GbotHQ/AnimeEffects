#include "ctrl/srt/srt_ContentBounds.h"

#include <algorithm>

#include "core/ImageKey.h"
#include "core/LayerMesh.h"
#include "core/MeshKey.h"
#include "core/ObjectNode.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"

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

QRectF vertexBounds(
    const gl::Vector3* aPositions, int aCount, const QVector2D& aOffset
) {
    if (!aPositions || aCount <= 0) {
        return QRectF();
    }
    qreal minX = 0.0;
    qreal minY = 0.0;
    qreal maxX = 0.0;
    qreal maxY = 0.0;
    for (int i = 0; i < aCount; ++i) {
        const qreal x = aPositions[i].x + aOffset.x();
        const qreal y = aPositions[i].y + aOffset.y();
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

QRectF meshBounds(const core::MeshKey& aKey) {
    const core::LayerMesh& mesh = aKey.data();
    return vertexBounds(mesh.positions(), mesh.vertexCount(), mesh.originOffset());
}

// Post-FFD vertices (the blender always fills TimeKeyExpans::ffd() for the
// current area mesh, shifted by that mesh's origin offset). Used for a mesh
// area key always, and for an image key once FFD keys exist on its timeline.
QRectF ffdBounds(const core::TimeKeyExpans& aExpans) {
    const core::LayerMesh* mesh = aExpans.ffdMesh();
    const core::FFDKey::Data& ffd = aExpans.ffd();
    if (!mesh || mesh->vertexCount() <= 0 || !ffd.positions() || ffd.count() <= 0) {
        return QRectF();
    }
    return vertexBounds(
        ffd.positions(), std::min(ffd.count(), mesh->vertexCount()), mesh->originOffset()
    );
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
    const bool ffdAuthored = !timeLine->map(core::TimeKeyType_FFD).isEmpty();
    if (imageKey && (!meshKey || imageKey->frame() > meshKey->frame())) {
        QRectF rect = imageBounds(expans);
        if (ffdAuthored) {
            const QRectF deformed = ffdBounds(expans);
            if (deformed.isValid()) {
                rect = deformed;
            }
        }
        out.rect = rect;
        out.valid = out.rect.isValid();
        if (out.valid) {
            return out;
        }
    }
    if (meshKey) {
        QRectF rect = meshBounds(*meshKey);
        const QRectF deformed = ffdBounds(expans);
        if (deformed.isValid()) {
            rect = deformed;
        }
        out.rect = rect;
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

WorldBounds groupContentBounds(const QVector<core::ObjectNode*>& aRoots) {
    WorldBounds out;
    bool hasAny = false;
    qreal minX = 0.0;
    qreal minY = 0.0;
    qreal maxX = 0.0;
    qreal maxY = 0.0;
    const auto includePoint = [&](const QPointF& point) {
        if (!hasAny) {
            minX = maxX = point.x();
            minY = maxY = point.y();
            hasAny = true;
            return;
        }
        minX = std::min(minX, point.x());
        minY = std::min(minY, point.y());
        maxX = std::max(maxX, point.x());
        maxY = std::max(maxY, point.y());
    };

    for (core::ObjectNode* node : aRoots) {
        if (!node || !node->timeLine()) {
            continue;
        }
        const ContentBounds bounds = contentBoundsForNode(*node);
        if (bounds.valid && bounds.rect.width() > 0.0 && bounds.rect.height() > 0.0) {
            const QPointF corners[4] = {
                bounds.world.map(bounds.rect.topLeft()),
                bounds.world.map(bounds.rect.topRight()),
                bounds.world.map(bounds.rect.bottomRight()),
                bounds.world.map(bounds.rect.bottomLeft())
            };
            for (const QPointF& corner : corners) {
                includePoint(corner);
            }
        } else {
            includePoint(bounds.world.map(QPointF(0.0, 0.0)));
        }
    }
    if (hasAny) {
        out.rect = QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
        out.valid = true;
    }
    return out;
}

} // namespace srt
} // namespace ctrl
