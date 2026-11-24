#ifndef CTRL_BONE_IMODE
#define CTRL_BONE_IMODE

#include "core/CameraInfo.h"
#include "core/AbstractCursor.h"
#include "core/RenderInfo.h"
#include "ctrl/BoneParam.h"
#include "ctrl/bone/bone_WeightState.h"
#include <QVector>

namespace core {
class ObjectNode;
}

namespace ctrl {
namespace bone {

    class IMode {
    public:
        virtual ~IMode() {}
        virtual void updateParam(const BoneParam&) {}
        virtual bool updateCursor(const core::CameraInfo&, const core::AbstractCursor&) = 0;
        virtual void renderQt(const core::RenderInfo&, QPainter&) = 0;

        // The object tree's selection, as the host last announced it. Only the
        // authored-weight mode uses it (to scope the brush and its actions);
        // every other mode ignores it. The host re-applies it after a mode reset,
        // because the selection outlives a frame/key rebuild.
        virtual void setPaintSelection(const QVector<core::ObjectNode*>&) {}

        // Per-frame deferred work (IEditor::flushPendingWork reaches this).
        virtual void flushPendingWork() {}

        // The authored-weight panel's questions. Only PaintWeights answers
        // anything other than "not this mode"; keeping them on the one mode
        // interface is what lets BoneEditor forward a panel request without a
        // dynamic cast or a second editor.
        virtual WeightState weightState() const { return WeightState(); }
        virtual bool bakeWeights(bool, QString*) { return false; }
        virtual bool revertWeights(QString*) { return false; }
        virtual bool clearWeights(QString*) { return false; }
        virtual bool pruneWeights(QString*) { return false; }
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_IMODE
