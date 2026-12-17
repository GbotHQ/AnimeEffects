#ifndef CTRL_FFDEDITOR_H
#define CTRL_FFDEDITOR_H

#include <QScopedPointer>
#include <QVector>
#include "util/Circle.h"
#include "util/Signaler.h"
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
#include "ctrl/ffd/ffd_Selection.h"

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
    bool cancelEdit() override;
    Qt::CursorShape cursorShape() const override;

    // ---- Edit points shared state (tool/editor state, never the document) ----
    ffd::SelectionState& selection() { return mSelection; }
    const ffd::SelectionState& selection() const { return mSelection; }
    // Restores tool-state selection after the target set has been established
    // (used when switching back to the FFD tool). Drops it unless every target
    // and topology still matches, then recomputes the weights and pivot.
    void restoreSelection(const ffd::SelectionState& aSelection);
    ffd::Targets& targets() { return mTargets; }
    const ffd::Targets& targets() const { return mTargets; }
    const FFDParam& param() const { return mParam; }
    core::Project& project() { return mProject; }
    int currentFrame() const;

    void recomputeSelectionWeights();
    void updateSelectionPivot(bool aKeepManual = false);
    void notifyStateChanged();
    void setActiveTarget(int aTargetIndex);

    // Panel facts / verbs.
    FFDViewState panelState() const;
    bool allTargetsHaveKey() const;
    int skippedCount() const { return mSkippedCount; }
    bool setImageSpacing(int aSpacing);
    void selectAllPoints();
    void clearPointSelection();
    bool resetSelectedPoints();
    bool resetDeformation();
    bool canResetSelectedPoints() const;
    bool canResetDeformation() const;

    util::Signaler<void()> onStateChanged;

private:
    bool resetCurrentTarget(QString* aMessage = nullptr);
    void updateTargetsKeys();
    void createMode();
    void finalize();
    bool resetPoints(bool aSelectedOnly);
    ffd::Target* activeTarget() const;
    int countSkipped(const QVector<core::ObjectNode*>& aRoots) const;
    void drawCageOverlay(const core::RenderInfo& aInfo, QPainter& aPainter) const;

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
    int mSkippedCount = 0;

    // Persistent weighted selection across all effective targets. It lives on
    // the editor so frame/key/undo rebuilds of the mode do not lose it while
    // the target set and topologies still match.
    ffd::SelectionState mSelection;
};

} // namespace ctrl

#endif // CTRL_FFDEDITOR_H
