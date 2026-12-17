#include "core/ObjectNode.h"
#include "ctrl/srt/srt_TargetRoots.h"

namespace ctrl {
namespace srt {

QVector<core::ObjectNode*> targetRoots(
    core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
) {
    QVector<core::ObjectNode*> pool;
    if (!aSelection.isEmpty()) {
        pool = aSelection;
    } else if (aRepresent) {
        pool.push_back(aRepresent);
    }

    QVector<core::ObjectNode*> editable;
    for (core::ObjectNode* node : pool) {
        if (!node || !node->timeLine()) {
            continue;
        }
        if (!editable.contains(node)) {
            editable.push_back(node);
        }
    }

    QVector<core::ObjectNode*> roots;
    for (core::ObjectNode* node : editable) {
        bool covered = false;
        for (core::ObjectNode* parent = node->parent(); parent; parent = parent->parent()) {
            if (editable.contains(parent)) {
                covered = true;
                break;
            }
        }
        if (!covered && !roots.contains(node)) {
            roots.push_back(node);
        }
    }
    return roots;
}

} // namespace srt
} // namespace ctrl
