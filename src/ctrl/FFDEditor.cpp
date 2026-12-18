#include <cmath>
#include <QPainter>
#include <QLineF>
#include <QSet>
#include "gl/Global.h"
#include "core/MeshTransformerResource.h"
#include "core/Constant.h"
#include "core/MeshKey.h"
#include "core/ImageKey.h"
#include "core/FFDKey.h"
#include "core/TimeLine.h"
#include "core/TimeKeyExpans.h"
#include "cmnd/ScopedMacro.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/CmndName.h"
#include "ctrl/FFDEditor.h"
#include "ctrl/ffd/ffd_BrushMode.h"
#include "ctrl/ffd/ffd_DragMode.h"
#include "ctrl/ffd/ffd_PositionsCommand.h"
#include "ctrl/ffd/ffd_Selection.h"
#include "ctrl/ffd/ffd_Space.h"
#include "gl/Util.h"
#include "gl/ComputeTexture1D.h"
#include "gui/theme/Colors.h"

using namespace core;

namespace ctrl {

namespace {

bool positionsDiffer(const gl::Vector3& a, const gl::Vector3& b) {
    return std::fabs(a.x - b.x) > 1.0e-6f || std::fabs(a.y - b.y) > 1.0e-6f
        || std::fabs(a.z - b.z) > 1.0e-6f;
}

int countSkippedRecursive(core::ObjectNode* aNode) {
    if (!aNode)
        return 0;
    int count = 0;
    if (core::TimeLine* line = aNode->timeLine()) {
        core::LayerMesh* mesh = line->current().ffdMesh();
        const bool hasMesh = mesh && mesh->vertexCount() > 0;
        if (!hasMesh && aNode->children().empty())
            ++count;
    }
    for (core::ObjectNode* child : aNode->children())
        count += countSkippedRecursive(child);
    return count;
}

QColor withAlpha(QColor aColor, float aAlpha) {
    aColor.setAlphaF(std::max(0.0f, std::min(1.0f, aAlpha)));
    return aColor;
}

} // namespace

//-------------------------------------------------------------------------------------------------
FFDEditor::FFDEditor(Project& aProject, DriverResources& aDriverResources, UILogger& aUILogger):
    mProject(aProject),
    mDriverResources(aDriverResources),
    mUILogger(aUILogger),
    mParam(),
    mCurrent(),
    mRootTargets(),
    mTargets(),
    mSelection() {
    // setup shader
    if (!mDriverResources.meshTransformerResource()) {
        gl::Global::makeCurrent();
        mDriverResources.grabMeshTransformerResoure(new core::MeshTransformerResource());
        mDriverResources.meshTransformerResource()->setup(QStringLiteral(":/shaders/MeshTransformVert.glsl"));
    }
    if (!mDriverResources.ffdTaskResource()) {
        gl::Global::makeCurrent();
        mDriverResources.grabFFDTaskResource(new ffd::TaskResource());
        mDriverResources.ffdTaskResource()->setup(
            QStringLiteral(":/shaders/FreeFormDeformVert.glsl"),
            QStringLiteral(":/shaders/FFDEraseVert.glsl"),
            QStringLiteral(":/shaders/FFDFocusVertexVert.glsl"),
            QStringLiteral(":/shaders/FFDBlurVert.glsl"),
            QStringLiteral(":/shaders/FFDSmoothVert.glsl")
        );
    }
}

FFDEditor::~FFDEditor() { finalize(); }

void FFDEditor::finalize() {
    mCurrent.reset();
    qDeleteAll(mTargets);
    mTargets.clear();
    mRootTargets.clear();
    mSelection.resetAll();
    mSkippedCount = 0;
}

bool FFDEditor::setTarget(ObjectNode* aTarget) { return setSelection(aTarget, {}); }

bool FFDEditor::setSelection(
    ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
) {
    const QVector<core::ObjectNode*> roots = ffd::targetRoots(aRepresent, aSelection);

    // THE SAME SELECTION SAID TWICE IS NOT A NEW SCOPE. A key push rebuilds the
    // tree's rows, and MainWindow re-announces the (unchanged) selection after
    // that rebuild; restarting the editor here would delete the mode that is in
    // the middle of a stroke. A tree RESTRUCTURE is different: it runs
    // updateEvent(EventType_Tree), which clears the current target, so the
    // re-announce below re-walks and picks up added/removed layers.
    if (mCurrent && roots == mRootTargets) {
        return !mTargets.isEmpty();
    }

    finalize();

    mRootTargets = roots;
    if (mRootTargets.isEmpty()) {
        notifyStateChanged();
        return false;
    }

    QString message;
    if (!resetCurrentTarget(&message)) {
        if (!message.isEmpty()) {
            mUILogger.pushLog(UILog::tr("FFD Editor : ") + message, UILogType_Warn);
        }
        notifyStateChanged();
        return false;
    }
    return true;
}

QVector<core::ObjectNode*> FFDEditor::targetNodes() const {
    QVector<core::ObjectNode*> nodes;
    nodes.reserve(mTargets.size());
    for (ffd::Target* target : mTargets) {
        if (target && target->node) {
            nodes.push_back(target->node);
        }
    }
    return nodes;
}

int FFDEditor::currentFrame() const {
    return mProject.animator().currentFrame().get();
}

void FFDEditor::notifyStateChanged() { onStateChanged(); }

void FFDEditor::updateParam(const FFDParam& aParam) {
    const auto prevType = mParam.type;
    const bool falloffChanged = mParam.falloff != aParam.falloff
        || mParam.falloffRadius != aParam.falloffRadius
        || mParam.falloffHardness != aParam.falloffHardness;
    mParam = aParam;

    if (prevType != mParam.type) {
        resetCurrentTarget();
        return;
    }
    if (falloffChanged && !(mCurrent && mCurrent->isEditing())) {
        recomputeSelectionWeights();
        if (!mSelection.pivotManual)
            updateSelectionPivot(false);
        notifyStateChanged();
    }
    if (mCurrent) {
        mCurrent->updateParam(aParam);
    }
}

bool FFDEditor::updateCursor(const CameraInfo& aCamera, const AbstractCursor& aCursor) {
    if (!mCurrent)
        return false;

    return mCurrent->updateCursor(aCamera, aCursor);
}

Qt::CursorShape FFDEditor::cursorShape() const {
    return mCurrent ? mCurrent->cursorShape() : Qt::ArrowCursor;
}

bool FFDEditor::cancelEdit() {
    return mCurrent && mCurrent->cancelEdit();
}

void FFDEditor::flushPendingWork() {
    if (mCurrent)
        mCurrent->flushPendingWork();
}

void FFDEditor::updateEvent(EventType aType) {
    if (aType == EventType_Tree) {
        // A RESTRUCTURE MAY HAVE DELETED ONE OF THE ROOTS. They are raw pointers
        // and resetCurrentTarget() would walk them; drop the whole target set
        // (and the selection it scoped) before touching it. The tree
        // re-announces the surviving selection after its rebuild.
        finalize();
        notifyStateChanged();
        return;
    }
    // The edit-points/brush modes write a command on every sample and announce
    // it; that event is OUR OWN edit, not news that should recreate the mode and
    // drop the press anchor between samples (the reported FFD/SRT rubber-band).
    if (mCurrent && mCurrent->isEditing()) return;
    resetCurrentTarget();
}

void FFDEditor::restoreSelection(const ffd::SelectionState& aSelection) {
    if (mTargets.isEmpty())
        return;
    mSelection = aSelection;
    QVector<core::ObjectNode*> nodes;
    QVector<int> counts;
    QVector<quint64> topologies;
    nodes.reserve(mTargets.size());
    counts.reserve(mTargets.size());
    topologies.reserve(mTargets.size());
    for (ffd::Target* target : mTargets) {
        nodes.push_back(target ? target->node : nullptr);
        const core::LayerMesh* mesh = target && target->node && target->node->timeLine()
            ? target->node->timeLine()->current().ffdMesh() : nullptr;
        counts.push_back(mesh ? mesh->vertexCount() : 0);
        topologies.push_back(mesh ? ffd::topologySignature(*mesh) : 0);
    }
    mSelection.configure(nodes, counts, topologies);
    recomputeSelectionWeights();
    if (!mSelection.pivotManual)
        updateSelectionPivot(false);
    notifyStateChanged();
}

void FFDEditor::recomputeSelectionWeights() {
    ffd::recomputeSelectionWeights(mSelection, mTargets, mParam);
}

void FFDEditor::updateSelectionPivot(bool aKeepManual) {
    ffd::resetSelectionPivot(mSelection, mTargets, aKeepManual);
}

void FFDEditor::setActiveTarget(int aTargetIndex) {
    if (aTargetIndex < -1 || aTargetIndex >= mTargets.size())
        return;
    if (mSelection.activeTarget == aTargetIndex)
        return;
    mSelection.activeTarget = aTargetIndex;
    notifyStateChanged();
}

ffd::Target* FFDEditor::activeTarget() const {
    int index = mSelection.activeTarget;
    if (index < 0 || index >= mTargets.size())
        index = mTargets.isEmpty() ? -1 : 0;
    return index >= 0 ? mTargets.at(index) : nullptr;
}

int FFDEditor::countSkipped(const QVector<core::ObjectNode*>& aRoots) const {
    int count = 0;
    for (core::ObjectNode* root : aRoots)
        count += countSkippedRecursive(root);
    return count;
}

bool FFDEditor::resetCurrentTarget(QString* aMessage) {
    mCurrent.reset();
    QVector<ffd::Target*> prevTargets = mTargets;
    mTargets.clear();

    gl::Global::makeCurrent();

    const QVector<core::ObjectNode*> nodes = ffd::targetNodes(mRootTargets);
    mSkippedCount = countSkipped(mRootTargets);

    QVector<int> counts;
    QVector<quint64> topologies;
    counts.reserve(nodes.size());
    topologies.reserve(nodes.size());

    for (core::ObjectNode* node : nodes) {
        ffd::Target* target = nullptr;
        for (int i = 0; i < prevTargets.size(); ++i) {
            if (prevTargets[i]->node == node) {
                target = prevTargets.takeAt(i);
                break;
            }
        }
        if (!target) {
            target = new ffd::Target(node);
            target->task.reset(
                new ffd::Task(*mDriverResources.ffdTaskResource(), *mDriverResources.meshTransformerResource())
            );
        }

        core::LayerMesh* mesh = node->timeLine()->current().ffdMesh();
        XC_ASSERT(mesh && mesh->vertexCount() > 0);
        const int count = mesh ? mesh->vertexCount() : 0;
        counts.push_back(count);
        topologies.push_back(mesh ? ffd::topologySignature(*mesh) : 0);

        mTargets.push_back(target);
        target->task->resetDst(count);
        if (mesh)
            target->space.reset(new ffd::WorldSpace(*node, *mesh, count));
        else
            target->space.reset();
    }

    // Reconcile the persistent selection BEFORE the mode is created: matching
    // targets/topologies preserve it; any target or topology change clears it.
    mSelection.configure(nodes, counts, topologies);

    updateTargetsKeys();
    qDeleteAll(prevTargets);

    if (mTargets.hasValidTarget()) {
        recomputeSelectionWeights();
        if (!mSelection.pivotManual)
            updateSelectionPivot(false);
        createMode();
    } else if (aMessage) {
        *aMessage = UILog::tr("There are no objects with meshes.");
    }

    notifyStateChanged();
    return !mTargets.isEmpty();
}

void FFDEditor::updateTargetsKeys() {
    // initialize each target
    for (int i = 0; i < mTargets.size(); ++i) {
        ObjectNode* node = mTargets[i]->node;
        TimeLine* line = node->timeLine();
        XC_PTR_ASSERT(line);

        const int frame = currentFrame();

        LayerMesh* mesh = line->current().ffdMesh();
        XC_ASSERT(mesh && mesh->vertexCount() > 0);
        TimeKey* areaKey = line->current().ffdMeshParent();

        // get key (existing key, or a temporary owned key in the displayed shape)
        mTargets[i]->keyOwner.createKey(*line, *mesh, areaKey, frame);
    }
}

void FFDEditor::createMode() {
    mCurrent.reset();

    if (!mTargets.hasValidTarget())
        return;

    switch (mParam.type) {
    case FFDParam::Type_Drag:
        mCurrent.reset(new ffd::DragMode(*this));
        break;
    case FFDParam::Type_Pencil:
    case FFDParam::Type_Eraser:
    case FFDParam::Type_Smooth:
        mCurrent.reset(new ffd::BrushMode(mProject, mTargets));
        break;
    default:
        break;
    }

    if (mCurrent) {
        mCurrent->updateParam(mParam);
    }
}

bool FFDEditor::allTargetsHaveKey() const {
    if (mTargets.isEmpty())
        return false;
    const int frame = currentFrame();
    for (ffd::Target* target : mTargets) {
        if (!target || !target->node || !target->node->timeLine())
            return false;
        if (!target->node->timeLine()->map(TimeKeyType_FFD).contains(frame))
            return false;
    }
    return true;
}

FFDViewState FFDEditor::panelState() const {
    FFDViewState state;
    state.hasTreeSelection = !mRootTargets.isEmpty();
    state.ready = !mTargets.isEmpty() && mTargets.hasValidTarget();
    state.targetCount = mTargets.size();
    state.skippedCount = mSkippedCount;
    state.frame = currentFrame();
    state.editingKey = state.ready && allTargetsHaveKey();
    state.selectedPoints = mSelection.selectedCount();
    state.canResetSelected = canResetSelectedPoints();
    state.canResetDeformation = canResetDeformation();
    if (state.ready) {
        const int activeIdx = (mSelection.activeTarget >= 0 && mSelection.activeTarget < mTargets.size())
            ? mSelection.activeTarget : 0;
        ffd::Target* active = mTargets.at(activeIdx);
        if (active && active->node) {
            state.targetName = active->node->name();
            state.activeTargetName = active->node->name();
            core::TimeLine* line = active->node->timeLine();
            if (line) {
                const core::TimeKeyExpans& expans = line->current();
                const core::TimeKey* parent = expans.ffdMeshParent();
                if (parent && parent->type() == core::TimeKeyType_Image) {
                    auto* image = static_cast<const core::ImageKey*>(parent);
                    state.activeIsImageGrid = true;
                    state.imageSpacing = image->data().gridMesh().cellSize();
                } else if (parent && parent->type() == core::TimeKeyType_Mesh) {
                    auto* mesh = static_cast<const core::MeshKey*>(parent);
                    state.activeIsCustomMesh = true;
                    state.customMeshPoints = mesh->data().vertexCount();
                } else {
                    const core::LayerMesh* mesh = expans.ffdMesh();
                    if (mesh) {
                        state.activeIsCustomMesh = true;
                        state.customMeshPoints = mesh->vertexCount();
                    }
                }
            }
        }
    }
    return state;
}

bool FFDEditor::canResetSelectedPoints() const {
    const int frame = currentFrame();
    for (int ti = 0; ti < mTargets.size(); ++ti) {
        ffd::Target* target = mTargets.at(ti);
        if (!target || !target->node || !target->node->timeLine() || !target->keyOwner.key)
            continue;
        const core::LayerMesh* mesh = target->node->timeLine()->current().ffdMesh();
        core::FFDKey* key = target->keyOwner.key;
        if (!mesh || !key || key->data().count() != mesh->vertexCount())
            continue;
        const ffd::SelectionTarget& st = mSelection.targets.value(ti);
        const int count = mesh->vertexCount();
        for (int vi = 0; vi < count; ++vi) {
            const bool selected = vi < st.selected.size() && st.selected.at(vi) != 0;
            if (!selected)
                continue;
            if (positionsDiffer(key->data().positions()[vi], mesh->positions()[vi]))
                return true;
        }
    }
    (void)frame;
    return false;
}

bool FFDEditor::canResetDeformation() const {
    for (ffd::Target* target : mTargets) {
        if (!target || !target->node || !target->node->timeLine() || !target->keyOwner.key)
            continue;
        const core::LayerMesh* mesh = target->node->timeLine()->current().ffdMesh();
        core::FFDKey* key = target->keyOwner.key;
        if (!mesh || !key || key->data().count() != mesh->vertexCount())
            continue;
        for (int vi = 0; vi < mesh->vertexCount(); ++vi) {
            if (positionsDiffer(key->data().positions()[vi], mesh->positions()[vi]))
                return true;
        }
    }
    return false;
}

bool FFDEditor::resetSelectedPoints() {
    return resetPoints(true);
}

bool FFDEditor::resetDeformation() {
    return resetPoints(false);
}

bool FFDEditor::resetPoints(bool aSelectedOnly) {
    if (mTargets.isEmpty() || !mTargets.hasValidTarget())
        return false;
    if (mCurrent && mCurrent->isEditing())
        return false;

    struct Touch {
        int targetIndex = -1;
        core::ObjectNode* node = nullptr;
        core::FFDKey* key = nullptr;
        QVector<gl::Vector3> before;
        QVector<gl::Vector3> after;
    };
    QVector<Touch> touches;
    const int count = mTargets.size();
    for (int ti = 0; ti < count; ++ti) {
        ffd::Target* target = mTargets.at(ti);
        if (!target || !target->node || !target->node->timeLine() || !target->keyOwner.key)
            continue;
        core::LayerMesh* mesh = target->node->timeLine()->current().ffdMesh();
        core::FFDKey* key = target->keyOwner.key;
        const int vtxCount = mesh ? mesh->vertexCount() : 0;
        if (!mesh || !key || vtxCount <= 0 || key->data().count() != vtxCount)
            continue;
        const gl::Vector3* currentPos = key->data().positions();
        const gl::Vector3* restPos = mesh->positions();
        Touch touch;
        touch.targetIndex = ti;
        touch.node = target->node;
        touch.key = key;
        touch.before.resize(vtxCount);
        touch.after.resize(vtxCount);
        bool changed = false;
        const ffd::SelectionTarget& st = mSelection.targets.value(ti);
        for (int vi = 0; vi < vtxCount; ++vi) {
            touch.before[vi] = currentPos[vi];
            touch.after[vi] = currentPos[vi];
            const bool reset = !aSelectedOnly
                || (vi < st.selected.size() && st.selected.at(vi) != 0);
            if (reset && positionsDiffer(touch.after[vi], restPos[vi])) {
                touch.after[vi] = restPos[vi];
                changed = true;
            }
        }
        if (changed)
            touches.push_back(touch);
    }

    if (touches.isEmpty())
        return false;

    cmnd::Stack& stack = mProject.commandStack();
    bool anyOwned = false;
    for (const Touch& touch : touches) {
        if (mTargets.at(touch.targetIndex)->keyOwner.owns())
            anyOwned = true;
    }

    {
        const int frame = currentFrame();
        cmnd::ScopedMacro macro(
            stack,
            aSelectedOnly ? CmndName::tr("Reset selected FFD points")
                          : CmndName::tr("Reset FFD deformation")
        );
        auto* notifier = new TimeLineUtil::Notifier(mProject);
        notifier->event().setType(anyOwned ? core::TimeLineEvent::Type_PushKey
                                           : core::TimeLineEvent::Type_ChangeKeyValue);
        for (const Touch& touch : touches)
            notifier->event().pushTarget(*touch.node, core::TimeKeyType_FFD, frame);
        macro.grabListener(notifier);

        for (const Touch& touch : touches) {
            ffd::Target* target = mTargets.at(touch.targetIndex);
            if (target->keyOwner.owns()) {
                target->keyOwner.pushOwnsKey(stack, *touch.node->timeLine(), frame);
            }
        }

        auto* command = new ffd::PositionsCommand();
        for (const Touch& touch : touches)
            command->add(*touch.key, touch.before, touch.after);
        stack.push(command);
    }

    // The command's own event has already rebuilt the targets (selection kept
    // when the topology matches); refresh the displayed field once more.
    recomputeSelectionWeights();
    if (!mSelection.pivotManual)
        updateSelectionPivot(false);
    notifyStateChanged();
    return true;
}

bool FFDEditor::setImageSpacing(int aSpacing) {
    ffd::Target* target = activeTarget();
    if (!target || !target->node || !target->node->timeLine())
        return false;
    core::TimeLine* line = target->node->timeLine();
    core::TimeKey* parent = line->current().ffdMeshParent();
    if (!parent || parent->type() != core::TimeKeyType_Image)
        return false;
    auto* image = static_cast<core::ImageKey*>(parent);
    const int clamped = std::max(core::Constant::imageCellSizeMin(),
                                 std::min(core::Constant::imageCellSizeMax(), aSpacing));
    if (image->data().gridMesh().cellSize() == clamped)
        return false;

    // The spacing edit uses the existing transition/remap path; the FFD
    // selection clears through the topology signature check in resetCurrentTarget
    // when the grid vertex count/order changes.
    TimeLineUtil::assignImageKeyCellSize(mProject, *target->node, parent->frame(), clamped);
    notifyStateChanged();
    return true;
}

void FFDEditor::selectAllPoints() {
    if (mTargets.isEmpty())
        return;
    const int previousActive = mSelection.activeTarget;
    mSelection.clearGeometry();
    for (ffd::SelectionTarget& st : mSelection.targets) {
        if (st.selected.size() != st.vertexCount)
            st.selected.fill(0, st.vertexCount);
        st.selected.fill(1);
        if (st.muted.size() != st.vertexCount)
            st.muted.fill(0, st.vertexCount);
        st.muted.fill(0);
    }
    mSelection.activeTarget =
        (previousActive >= 0 && previousActive < mSelection.targets.size()) ? previousActive : 0;
    mSelection.activeVertex = -1;
    recomputeSelectionWeights();
    updateSelectionPivot(false);
    notifyStateChanged();
}

void FFDEditor::clearPointSelection() {
    if (mTargets.isEmpty()) {
        mSelection.clearGeometry();
        notifyStateChanged();
        return;
    }
    mSelection.clearGeometry();
    recomputeSelectionWeights();
    notifyStateChanged();
}

//-------------------------------------------------------------------------------------------------
void FFDEditor::drawCageOverlay(const RenderInfo& aInfo, QPainter& aPainter) const {
    if (mTargets.isEmpty())
        return;

    const theme::Colors& colors = theme::Colors::current();
    const int activeIdx = (mSelection.activeTarget >= 0 && mSelection.activeTarget < mTargets.size())
        ? mSelection.activeTarget : 0;

    struct Projected {
        QVector<QPointF> points;
        QVector<QLineF> edges;
        QRectF bounds;
        bool showBulk = false;
        bool showCage = false;
    };
    QVector<Projected> projected;
    projected.reserve(mTargets.size());

    for (int ti = 0; ti < mTargets.size(); ++ti) {
        ffd::Target* target = mTargets.at(ti);
        Projected p;
        if (!target || !target->node || !target->node->timeLine() || !target->keyOwner.key
            || !target->space) {
            projected.push_back(p);
            continue;
        }
        core::LayerMesh* mesh = target->node->timeLine()->current().ffdMesh();
        const core::FFDKey* key = target->keyOwner.key;
        const int count = key->data().count();
        if (!mesh || count <= 0 || count != mesh->vertexCount()) {
            projected.push_back(p);
            continue;
        }
        p.points.reserve(count);
        const gl::Vector3* pos = key->data().positions();
        qreal minX = 0.0, maxX = 0.0, minY = 0.0, maxY = 0.0;
        for (int vi = 0; vi < count; ++vi) {
            const QVector2D world = target->space->worldPoint(vi, pos[vi]);
            const QPointF screen = aInfo.camera.toScreenPos(world).toPointF();
            p.points.push_back(screen);
            if (vi == 0) {
                minX = maxX = screen.x();
                minY = maxY = screen.y();
            } else {
                minX = std::min(minX, screen.x());
                maxX = std::max(maxX, screen.x());
                minY = std::min(minY, screen.y());
                maxY = std::max(maxY, screen.y());
            }
        }
        if (count > 0)
            p.bounds = QRectF(QPointF(minX, minY), QPointF(maxX, maxY));

        // Projected spacing estimate: average edge length over the mesh's own
        // triangles in screen pixels. The bulk-dot floor is ~9 screen px; dense
        // grids keep the cage lines and hide the wall of neutral dots.
        double lengthSum = 0.0;
        int lengthCount = 0;
        const GLuint* indices = mesh->indices();
        const int indexCount = mesh->indexCount();
        if (indices && indexCount >= 3) {
            const int triCount = indexCount / 3;
            const int step = std::max(1, triCount / 512);
            for (int tri = 0; tri < triCount; tri += step) {
                for (int e = 0; e < 3; ++e) {
                    const GLuint a = indices[tri * 3 + e];
                    const GLuint b = indices[tri * 3 + (e + 1) % 3];
                    if (int(a) < count && int(b) < count) {
                        lengthSum += QLineF(p.points.at(int(a)), p.points.at(int(b))).length();
                        ++lengthCount;
                    }
                }
            }
        }
        const double avgLength = lengthCount > 0 ? lengthSum / double(lengthCount) : 0.0;
        // A dense/zoomed-out cage must not emit thousands of individual point
        // ellipses on top of thousands of edges: the selected/weighted handles
        // stay, the neutral wall of dots is dropped. At a sub-12px edge spacing
        // the triangulated cage lines themselves tile into an opaque wall over
        // the artwork, so the full grid is dropped and only the target's bounds
        // and explicit handles remain until the user zooms in to edit points.
        p.showCage = lengthCount == 0 || avgLength >= 12.0;
        p.showBulk = p.showCage && count <= 1024;

        if (p.showCage && indices && indexCount >= 3) {
            QSet<quint64> seen;
            seen.reserve(indexCount);
            p.edges.reserve(indexCount / 2);
            auto addEdge = [&](int a, int b) {
                if (a == b || a < 0 || b < 0 || a >= count || b >= count)
                    return;
                const quint32 lo = quint32(std::min(a, b));
                const quint32 hi = quint32(std::max(a, b));
                const quint64 key = (quint64(lo) << 32) | quint64(hi);
                if (seen.contains(key))
                    return;
                seen.insert(key);
                p.edges.push_back(QLineF(p.points.at(a), p.points.at(b)));
            };
            for (int i = 0; i + 2 < indexCount; i += 3) {
                const int a = int(indices[i]);
                const int b = int(indices[i + 1]);
                const int c = int(indices[i + 2]);
                addEdge(a, b);
                addEdge(b, c);
                addEdge(c, a);
            }
        }
        projected.push_back(p);
    }

    // Dense LOD frame: one thin dashed outline marks the target's extent without
    // covering the artwork; selected and hovered handles draw below.
    for (int ti = 0; ti < mTargets.size(); ++ti) {
        const Projected& p = projected.at(ti);
        if (p.showCage || p.bounds.isNull())
            continue;
        const bool active = (ti == activeIdx);
        const float strength = active ? 1.0f : 0.55f;
        aPainter.setPen(QPen(withAlpha(colors.textMuted, 0.65f * strength), 1.0,
                             Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
        aPainter.drawRect(p.bounds);
    }

    // Cage lines: a two-tone halo + ink using the theme's own surface/text
    // colours, so the cage stays legible on both light and dark artwork.
    for (int pass = 0; pass < 2; ++pass) {
        for (int ti = 0; ti < mTargets.size(); ++ti) {
            const Projected& p = projected.at(ti);
            if (p.edges.isEmpty())
                continue;
            const bool active = (ti == activeIdx);
            const float strength = active ? 1.0f : 0.55f;
            if (pass == 0) {
                aPainter.setPen(QPen(withAlpha(colors.base, 0.72f * strength), 2.6, Qt::SolidLine,
                                     Qt::RoundCap, Qt::RoundJoin));
            } else {
                aPainter.setPen(QPen(withAlpha(active ? colors.text : colors.textMuted,
                                               0.82f * strength),
                                     1.05, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            }
            aPainter.drawLines(p.edges);
        }
    }

    // Point handles (LOD) + states. Selected points are always drawn: they are
    // the user's explicit handles even at a dense zoomed-out grid.
    aPainter.setRenderHint(QPainter::Antialiasing, true);
    for (int ti = 0; ti < mTargets.size(); ++ti) {
        const Projected& p = projected.at(ti);
        if (p.points.isEmpty())
            continue;
        const ffd::SelectionTarget& st = mSelection.targets.value(ti);
        const bool active = (ti == activeIdx);
        const float strength = active ? 1.0f : 0.6f;
        for (int vi = 0; vi < p.points.size(); ++vi) {
            const bool selected = vi < st.selected.size() && st.selected.at(vi) != 0;
            const float weight = vi < st.weights.size() ? st.weights.at(vi) : 0.0f;
            const QPointF pos = p.points.at(vi);

            if (selected) {
                aPainter.setPen(QPen(withAlpha(colors.base, 0.95f), 1.8));
                aPainter.setBrush(withAlpha(colors.accentBright, 0.95f * strength + (1.0f - strength) * 0.1f));
                aPainter.drawEllipse(pos, 3.2, 3.2);
                continue;
            }
            if (weight > 0.001f && weight < 0.999f) {
                if (!p.showBulk)
                    continue;
                const float alpha = (0.25f + 0.6f * weight) * strength;
                aPainter.setPen(QPen(withAlpha(colors.base, 0.7f), 1.2));
                aPainter.setBrush(withAlpha(colors.accentBright, alpha));
                aPainter.drawEllipse(pos, 2.5, 2.5);
                continue;
            }
            if (!p.showBulk)
                continue;
            aPainter.setPen(QPen(withAlpha(colors.text, 0.58f * strength), 0.8));
            aPainter.setBrush(withAlpha(colors.base, 0.85f * strength));
            aPainter.drawEllipse(pos, 1.7, 1.7);
        }
    }
    aPainter.setBrush(Qt::NoBrush);
}

void FFDEditor::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
    if (mTargets.hasValidTarget()) {
        drawCageOverlay(aInfo, aPainter);
    }
    if (mCurrent) {
        mCurrent->renderQt(aInfo, aPainter);
    }
}

} // namespace ctrl
