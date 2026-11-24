#ifndef CTRL_FFDEDITOR_H
#define CTRL_FFDEDITOR_H

#include <QScopedPointer>
#include <QVector>
#include "util/Circle.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/RenderInfo.h"
#include "core/CameraInfo.h"
#include "core/AbstractCursor.h"
#include "core/LayerMesh.h"
#include "ctrl/IEditor.h"
#include "ctrl/DriverResources.h"
#include "ctrl/FFDParam.h"
#include "ctrl/UILogger.h"
#include "ctrl/ffd/ffd_Target.h"
#include "ctrl/ffd/ffd_IMode.h"

namespace ctrl {

class FFDEditor: public IEditor {
public:
    FFDEditor(core::Project& aProject, DriverResources& aDriverResources, UILogger& aUILogger);
    ~FFDEditor();

    bool setTarget(core::ObjectNode* aTarget) override;
    // The object tree's whole selection. An empty selection falls back to
    // `aRepresent`; a multi-selection deforms the union of the selected nodes'
    // subtrees (see ffd::targetRoots). Returns true when at least one editable
    // node was found.
    bool setSelection(
        core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
    );

    // The nodes the current modes deform, in target order (read-only). The
    // target-set gate asserts the selection's resolution through this, without
    // reaching into the editor's private target list.
    QVector<core::ObjectNode*> targetNodes() const;

    void updateParam(const FFDParam& aParam);
    bool updateCursor(const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor) override;
    void updateEvent(EventType) override;

    void renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) override;
    void flushPendingWork() override;

private:
    bool resetCurrentTarget(QString* aMessage = nullptr);
    void updateTargetsKeys();
    void createMode();
    void finalize();

    core::Project& mProject;
    DriverResources& mDriverResources;
    UILogger& mUILogger;
    FFDParam mParam;
    QScopedPointer<ffd::IMode> mCurrent;

    // target info
    // The selection's outermost selected nodes; every reset re-walks these, so
    // an added/removed layer joins/leaves the target set without a new selection.
    QVector<core::ObjectNode*> mRootTargets;
    ffd::Targets mTargets;
};

} // namespace ctrl

#endif // CTRL_FFDEDITOR_H
