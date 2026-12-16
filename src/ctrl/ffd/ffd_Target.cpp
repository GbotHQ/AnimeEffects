#include "gl/Global.h"
#include "core/LayerMesh.h"
#include "core/ObjectNode.h"
#include "core/TimeLine.h"
#include "ctrl/ffd/ffd_Target.h"
#include "ctrl/ffd/ffd_Space.h"

namespace ctrl {
namespace ffd {

    QVector<core::ObjectNode*> targetRoots(
        core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
    ) {
        QVector<core::ObjectNode*> pool = aSelection;
        if (pool.isEmpty() && aRepresent) {
            pool.push_back(aRepresent);
        }

        QVector<core::ObjectNode*> roots;
        for (core::ObjectNode* node : pool) {
            if (!node) {
                continue;
            }
            // A selected node that has a selected ancestor is already inside that
            // ancestor's subtree: two roots would walk it twice and a mode would
            // write it twice.
            bool covered = false;
            for (core::ObjectNode* parent = node->parent(); parent; parent = parent->parent()) {
                if (pool.contains(parent)) {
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

    QVector<core::ObjectNode*> targetNodes(const QVector<core::ObjectNode*>& aRoots) {
        QVector<core::ObjectNode*> nodes;
        for (core::ObjectNode* root : aRoots) {
            if (!root) {
                continue;
            }
            for (core::ObjectNode::Iterator itr(root); itr.hasNext();) {
                core::ObjectNode* node = itr.next();
                if (!node || !node->timeLine()) {
                    continue;
                }
                core::LayerMesh* mesh = node->timeLine()->current().ffdMesh();
                if (!mesh || mesh->vertexCount() <= 0) {
                    continue;
                }
                if (!nodes.contains(node)) {
                    nodes.push_back(node);
                }
            }
        }
        return nodes;
    }

    //-------------------------------------------------------------------------------------------------
    Target::Target(): node(), keyOwner(), task() {}

    Target::Target(core::ObjectNode* aNode): node(aNode), keyOwner(), task() {}

    Target::~Target() {
        keyOwner.deleteOwnsKey();

        gl::Global::makeCurrent();
        task.reset();
    }

    bool Target::isValid() const { return (bool)node && (bool)keyOwner; }

    //-------------------------------------------------------------------------------------------------
    bool Targets::hasValidTarget() const {
        for (int i = 0; i < this->size(); ++i) {
            if ((*this)[i]->isValid())
                return true;
        }
        return false;
    }


} // namespace ffd
} // namespace ctrl
