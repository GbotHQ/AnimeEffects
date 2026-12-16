#ifndef CTRL_FFD_TARGET_H
#define CTRL_FFD_TARGET_H

#include <QScopedPointer>
#include <QVector>
#include <memory>
#include "ctrl/ffd/ffd_KeyOwner.h"
#include "ctrl/ffd/ffd_Task.h"

namespace core {
class ObjectNode;
}

namespace ctrl {
namespace ffd {

    class WorldSpace;

    // WHICH NODES THE FFD TOOL DEFORMS, derived from the object tree's selection.
    //
    // The tool has always edited a whole SUBTREE: selecting a character's root
    // folder warps every layer under it. A multi-selection extends that rule
    // rather than replacing it - the roots are deduped to their outermost
    // selected nodes (a selected child of another selected node is already
    // covered by that ancestor's walk) and the union of their subtrees is the
    // target set. An empty selection falls back to the representative, which is
    // the single-node path every non-tree caller uses.
    QVector<core::ObjectNode*> targetRoots(
        core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
    );

    // Every node under aRoots (each root included) whose current frame carries an
    // FFD area mesh with vertices, in document pre-order and without duplicates.
    // A node without a timeline, without an area mesh at this frame, or with an
    // empty mesh is not editable and is skipped; the FFD modes never see it.
    QVector<core::ObjectNode*> targetNodes(const QVector<core::ObjectNode*>& aRoots);

    class Target {
    public:
        Target();
        Target(core::ObjectNode* aNode);
        ~Target();
        bool isValid() const;
        core::ObjectNode* node;
        ffd::KeyOwner keyOwner;
        QScopedPointer<ffd::Task> task;
        // The target's content -> world mapping, mirrored from the renderer
        // (SRT / bone skinning / mesh origin offset). Refreshed whenever the
        // target set is rebuilt.
        std::unique_ptr<WorldSpace> space;
    };

    class Targets: public QVector<Target*> {
    public:
        bool hasValidTarget() const;
    };

} // namespace ffd
} // namespace ctrl

#endif // CTRL_FFD_TARGET_H
