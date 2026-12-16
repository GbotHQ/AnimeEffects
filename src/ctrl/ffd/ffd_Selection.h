#ifndef CTRL_FFD_SELECTION_H
#define CTRL_FFD_SELECTION_H

#include <QVector>
#include <QVector2D>
#include <QtGlobal>
#include "gl/Vector3.h"
#include "ctrl/FFDParam.h"

namespace core {
class ObjectNode;
class LayerMesh;
}

namespace ctrl {
namespace ffd {

    class Target;
    class Targets;

    struct VertexRef {
        int target = -1;
        int vertex = -1;
        bool isValid() const { return target >= 0 && vertex >= 0; }
        bool operator==(const VertexRef& aRhs) const {
            return target == aRhs.target && vertex == aRhs.vertex;
        }
    };

    struct SelectionTarget {
        core::ObjectNode* node = nullptr;
        int vertexCount = 0;
        quint64 topology = 0;
        // Explicit geometric selection (clicks, inside a box/lasso). Its points
        // always have weight 1, independent of falloff.
        QVector<quint8> selected;
        // Vertices removed/toggled off: no shape or falloff may re-select them
        // until a new selection replaces or adds them.
        QVector<quint8> muted;
        // The current weighted field used by move/rotate/scale (max of the
        // explicit flags and the Falloff field; never double-counted).
        QVector<float> weights;
    };

    struct PolygonSource {
        // World/document-space polygon (a screen box/lasso converted through the
        // camera at the gesture's end), so its feather stays in document pixels.
        QVector<QVector2D> world;
    };

    // Persistent weighted selection across all target layers. Tool/editor state:
    // never a document edit, never serialized, no undo entry.
    struct SelectionState {
        QVector<SelectionTarget> targets;
        // Point sources are stored as vertex references, so their radial falloff
        // follows the vertex if it is moved later.
        QVector<VertexRef> pointSources;
        QVector<PolygonSource> polygons;
        int activeTarget = -1;
        int activeVertex = -1;
        QVector2D pivotWorld;
        bool hasPivot = false;
        bool pivotManual = false;

        bool empty() const;
        int selectedCount() const;
        bool hasSelectionField() const;
        bool isSelected(int aTarget, int aVertex) const;
        void clearGeometry();
        void resetAll();
        // Reconciles the per-target metadata; preserves the geometric selection
        // and weights when the node list and every topology signature match, and
        // clears it on any target/topology change.
        void configure(
            const QVector<core::ObjectNode*>& aNodes,
            const QVector<int>& aCounts,
            const QVector<quint64>& aTopologies
        );
        void refreshWeightArrays();
    };

    quint64 topologySignature(const core::LayerMesh& aMesh);

    // Recomputes targets[i].weights from the explicit flags, point sources and
    // polygon sources with the shared ctrl::brushFalloff law in WORLD pixels.
    void recomputeSelectionWeights(SelectionState& aSelection, const Targets& aTargets, const FFDParam& aParam);
    // Weighted centroid of the current selection field in world space. False when
    // the selection is empty.
    bool selectionCentroid(const SelectionState& aSelection, const Targets& aTargets, QVector2D& aCentroid);
    // Updates the default pivot to the weighted centroid; keeps a manually dragged
    // pivot only when aKeepManual is true.
    void resetSelectionPivot(SelectionState& aSelection, const Targets& aTargets, bool aKeepManual);

    bool pointInPolygon(const QVector<QVector2D>& aPolygon, const QVector2D& aPoint);
    float distanceToPolygon(const QVector<QVector2D>& aPolygon, const QVector2D& aPoint);

} // namespace ffd
} // namespace ctrl

#endif // CTRL_FFD_SELECTION_H
