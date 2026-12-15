#ifndef CTRL_SRT_TARGETROOTS_H
#define CTRL_SRT_TARGETROOTS_H

#include <QVector>

namespace core {
class ObjectNode;
}

namespace ctrl {
namespace srt {

// The Transform tool's selection roots. `aSelection` is the object tree's
// whole selection in document order; an empty selection falls back to
// `aRepresent` for older direct callers. Null pointers and nodes without a
// timeline are not editable SRT owners. Any selected node that has a selected
// ancestor is dropped (the ancestor's transform already carries it), and
// duplicates collapse. Input order is preserved.
QVector<core::ObjectNode*> targetRoots(
    core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
);

} // namespace srt
} // namespace ctrl

#endif // CTRL_SRT_TARGETROOTS_H
