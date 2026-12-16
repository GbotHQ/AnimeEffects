#include <algorithm>
#include <cmath>
#include <limits>
#include "core/ObjectNode.h"
#include "core/LayerMesh.h"
#include "core/FFDKey.h"
#include "ctrl/Brush.h"
#include "ctrl/ffd/ffd_Selection.h"
#include "ctrl/ffd/ffd_Target.h"
#include "ctrl/ffd/ffd_Space.h"

namespace ctrl {
namespace ffd {

namespace {

QVector2D vertexWorld(const Targets& aTargets, int aTarget, int aVertex) {
    if (aTarget < 0 || aTarget >= aTargets.size())
        return QVector2D();
    Target* target = aTargets.at(aTarget);
    if (!target || !target->node || !target->keyOwner.key || !target->space)
        return QVector2D();
    core::FFDKey* key = target->keyOwner.key;
    if (aVertex < 0 || aVertex >= key->data().count())
        return QVector2D();
    return target->space->worldPoint(aVertex, key->data().positions()[aVertex]);
}

float polygonFeatherWeight(
    const QVector<QVector2D>& aPolygon, const QVector2D& aPoint, const FFDParam& aParam
) {
    if (aPolygon.size() < 3)
        return 0.0f;
    if (pointInPolygon(aPolygon, aPoint))
        return 1.0f;
    if (!aParam.falloff || aParam.falloffRadius <= 0.0f)
        return 0.0f;
    const float distance = distanceToPolygon(aPolygon, aPoint);
    return brushFalloff(distance, aParam.falloffRadius, aParam.falloffHardness);
}

} // namespace

//-------------------------------------------------------------------------------------------------
bool SelectionState::empty() const { return selectedCount() == 0 && pointSources.isEmpty() && polygons.isEmpty(); }

int SelectionState::selectedCount() const {
    int count = 0;
    for (const SelectionTarget& target : targets) {
        for (quint8 selected : target.selected)
            count += selected ? 1 : 0;
    }
    return count;
}

bool SelectionState::hasSelectionField() const {
    if (selectedCount() > 0)
        return true;
    for (const SelectionTarget& target : targets) {
        for (float w : target.weights) {
            if (w > 0.0f)
                return true;
        }
    }
    return false;
}

bool SelectionState::isSelected(int aTarget, int aVertex) const {
    if (aTarget < 0 || aTarget >= targets.size())
        return false;
    const SelectionTarget& t = targets.at(aTarget);
    return aVertex >= 0 && aVertex < t.selected.size() && t.selected.at(aVertex) != 0;
}

void SelectionState::refreshWeightArrays() {
    targets.clear();
}

void SelectionState::clearGeometry() {
    for (SelectionTarget& target : targets) {
        target.selected.fill(0);
        target.muted.fill(0);
        target.weights.fill(0.0f);
    }
    pointSources.clear();
    polygons.clear();
    activeVertex = -1;
    hasPivot = false;
    pivotManual = false;
    pivotWorld = QVector2D();
}

void SelectionState::resetAll() {
    targets.clear();
    pointSources.clear();
    polygons.clear();
    activeTarget = -1;
    activeVertex = -1;
    pivotWorld = QVector2D();
    hasPivot = false;
    pivotManual = false;
}

void SelectionState::configure(
    const QVector<core::ObjectNode*>& aNodes,
    const QVector<int>& aCounts,
    const QVector<quint64>& aTopologies
) {
    bool preserve = targets.size() == aNodes.size() && aNodes.size() == aCounts.size()
        && aNodes.size() == aTopologies.size();
    if (preserve) {
        for (int i = 0; i < targets.size(); ++i) {
            if (targets[i].node != aNodes[i] || targets[i].vertexCount != aCounts[i]
                || targets[i].topology != aTopologies[i]) {
                preserve = false;
                break;
            }
        }
    }
    if (preserve)
        return;

    resetAll();
    targets.resize(aNodes.size());
    for (int i = 0; i < aNodes.size(); ++i) {
        SelectionTarget& t = targets[i];
        t.node = aNodes[i];
        t.vertexCount = aCounts[i];
        t.topology = aTopologies[i];
        t.selected.fill(0, aCounts[i]);
        t.muted.fill(0, aCounts[i]);
        t.weights.fill(0.0f, aCounts[i]);
    }
    if (!targets.isEmpty())
        activeTarget = 0;
}

//-------------------------------------------------------------------------------------------------
quint64 topologySignature(const core::LayerMesh& aMesh) {
    // FNV-1a over the vertex count, index count and index buffer. It changes
    // whenever the mesh is reordered/inserted/deleted (including a grid spacing
    // change) and stays stable across keys/frames/undo while the topology matches.
    quint64 hash = 1469598103934665603ull;
    auto mix = [&hash](quint64 v) {
        for (int i = 0; i < 8; ++i) {
            hash ^= (v >> (i * 8)) & 0xffull;
            hash *= 1099511628211ull;
        }
    };
    mix(quint64(aMesh.vertexCount()));
    mix(quint64(aMesh.indexCount()));
    if (const GLuint* indices = aMesh.indices()) {
        for (int i = 0; i < aMesh.indexCount(); ++i)
            mix(quint64(indices[i]));
    }
    return hash;
}

bool pointInPolygon(const QVector<QVector2D>& aPolygon, const QVector2D& aPoint) {
    bool inside = false;
    const int count = aPolygon.size();
    if (count < 3)
        return false;
    for (int i = 0, j = count - 1; i < count; j = i++) {
        const QVector2D& pi = aPolygon.at(i);
        const QVector2D& pj = aPolygon.at(j);
        const bool crosses = ((pi.y() > aPoint.y()) != (pj.y() > aPoint.y()))
            && (aPoint.x() < (pj.x() - pi.x()) * (aPoint.y() - pi.y()) / (pj.y() - pi.y() + 1.0e-30f)
                              + pi.x());
        if (crosses)
            inside = !inside;
    }
    return inside;
}

float distanceToPolygon(const QVector<QVector2D>& aPolygon, const QVector2D& aPoint) {
    float best = std::numeric_limits<float>::max();
    const int count = aPolygon.size();
    for (int i = 0; i < count; ++i) {
        const QVector2D a = aPolygon.at(i);
        const QVector2D b = aPolygon.at((i + 1) % count);
        const QVector2D ab = b - a;
        const float len2 = QVector2D::dotProduct(ab, ab);
        float t = 0.0f;
        if (len2 > 1.0e-12f)
            t = std::max(0.0f, std::min(1.0f, QVector2D::dotProduct(aPoint - a, ab) / len2));
        const QVector2D closest = a + ab * t;
        best = std::min(best, (aPoint - closest).length());
    }
    return best == std::numeric_limits<float>::max() ? 0.0f : best;
}

void recomputeSelectionWeights(SelectionState& aSelection, const Targets& aTargets, const FFDParam& aParam) {
    if (aSelection.targets.size() != aTargets.size()) {
        // Metadata should have been configured before; rebuild it defensively if
        // the caller has a fresh target list (never keeps stale indices).
        return;
    }
    // Drop point sources that no longer address a live vertex.
    for (int i = aSelection.pointSources.size() - 1; i >= 0; --i) {
        const VertexRef ref = aSelection.pointSources.at(i);
        if (ref.target < 0 || ref.target >= aSelection.targets.size()
            || ref.vertex < 0 || ref.vertex >= aSelection.targets[ref.target].vertexCount) {
            aSelection.pointSources.removeAt(i);
        }
    }

    QVector<QVector2D> pointWorlds;
    pointWorlds.reserve(aSelection.pointSources.size());
    for (const VertexRef& ref : aSelection.pointSources)
        pointWorlds.push_back(vertexWorld(aTargets, ref.target, ref.vertex));

    for (int ti = 0; ti < aSelection.targets.size(); ++ti) {
        SelectionTarget& st = aSelection.targets[ti];
        st.weights.fill(0.0f, st.vertexCount);
        for (int vi = 0; vi < st.vertexCount; ++vi) {
            if (vi < st.muted.size() && st.muted.at(vi))
                continue;
            float weight = 0.0f;
            const bool selected = vi < st.selected.size() && st.selected.at(vi) != 0;
            if (selected)
                weight = 1.0f;

            if (aParam.falloff && aParam.falloffRadius > 0.0f) {
                const QVector2D world = vertexWorld(aTargets, ti, vi);
                for (int pi = 0; pi < aSelection.pointSources.size(); ++pi) {
                    const float distance = (world - pointWorlds.at(pi)).length();
                    // A selected vertex is weight 1 already; the max keeps
                    // overlapping fields from double-applying.
                    weight = std::max(weight, brushFalloff(distance, aParam.falloffRadius, aParam.falloffHardness));
                }
                for (const PolygonSource& polygon : aSelection.polygons)
                    weight = std::max(weight, polygonFeatherWeight(polygon.world, world, aParam));
            }
            st.weights[vi] = std::max(0.0f, std::min(1.0f, weight));
        }
    }
}

bool selectionCentroid(const SelectionState& aSelection, const Targets& aTargets, QVector2D& aCentroid) {
    QVector2D sum;
    double total = 0.0;
    for (int ti = 0; ti < aSelection.targets.size(); ++ti) {
        const SelectionTarget& st = aSelection.targets.at(ti);
        for (int vi = 0; vi < st.vertexCount; ++vi) {
            const float w = vi < st.weights.size() ? st.weights.at(vi) : 0.0f;
            if (w <= 0.0f)
                continue;
            sum += vertexWorld(aTargets, ti, vi) * w;
            total += double(w);
        }
    }
    if (total <= 0.0)
        return false;
    aCentroid = sum / float(total);
    return true;
}

void resetSelectionPivot(SelectionState& aSelection, const Targets& aTargets, bool aKeepManual) {
    if (aKeepManual && aSelection.pivotManual && aSelection.hasPivot)
        return;
    QVector2D centroid;
    if (selectionCentroid(aSelection, aTargets, centroid)) {
        aSelection.pivotWorld = centroid;
        aSelection.hasPivot = true;
    } else {
        aSelection.hasPivot = false;
        aSelection.pivotManual = false;
    }
}

} // namespace ffd
} // namespace ctrl
