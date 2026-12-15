#include "gl/Global.h"
#include "core/MeshTransformerResource.h"
#include "ctrl/FFDEditor.h"
#include "ctrl/ffd/ffd_BrushMode.h"
#include "ctrl/ffd/ffd_DragMode.h"
#include "gl/Util.h"
#include "gl/ComputeTexture1D.h"

using namespace core;

namespace ctrl {

//-------------------------------------------------------------------------------------------------
FFDEditor::FFDEditor(Project& aProject, DriverResources& aDriverResources, UILogger& aUILogger):
    mProject(aProject),
    mDriverResources(aDriverResources),
    mUILogger(aUILogger),
    mParam(),
    mCurrent(),
    mRootTargets(),
    mTargets() {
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

#if 0
    gl::Global::Functions& ggl = gl::Global::functions();
    gl::EasyShaderProgram program;
    {
        gl::ExtendShader source;

        // parse shader source
        if (!source.openFromFileVert(":/shaders/TestBlurVert.glsl"))
        {
            XC_FATAL_ERROR("OpenGL Error", "Failed to open vertex shader.", source.log());
        }
        if (!source.openFromFileFrag(":/shaders/TestBlurVert.glsl"))
        {
            XC_FATAL_ERROR("OpenGL Error", "Failed to open fragment shader.", source.log());
        }

        // resolve variation
        if (!source.resolveVariationSeparate())
        {
            XC_FATAL_ERROR("OpenGL Error", "Failed to resolve shader variation.",
                           source.log());
        }

        // set shader source
        program.setVertexSource(source);

        // feedback
        static const GLchar* kVaryings[] = {
            "outPosition"
        };
        ggl.glTransformFeedbackVaryings(
                    program.id(), 1, kVaryings, GL_SEPARATE_ATTRIBS);

        // link shader
        if (!program.link())
        {
            XC_FATAL_ERROR("OpenGL Error", "Failed to link shader.", program.log());
        }
        XC_ASSERT(ggl.glGetError() == GL_NO_ERROR);
    }

    static const int inCount = 8;

    gl::BufferObject outPosition(GL_TRANSFORM_FEEDBACK_BUFFER);
    outPosition.resetData<gl::Vector3>(inCount, GL_STREAM_READ);

    gl::ComputeTexture1D texture(gl::ComputeTexture1D::CompoType_F32, 3);
    static const gl::Vector3 texPosition[] = {
        { 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f },
        { 0.0f, 2.0f, 0.0f },
        { 0.0f, 3.0f, 0.0f },
        { 0.0f, 4.0f, 0.0f },
        { 0.0f, 5.0f, 0.0f },
        { 0.0f, 6.0f, 0.0f },
        { 0.0f, 7.0f, 0.0f }
    };
    static const gl::Vector3 texPosition2[] = {
        { 0.0f, 0.0f, 0.0f },
        { 1.0f, 0.0f, 1.0f },
        { 2.0f, 0.0f, 2.0f },
        { 3.0f, 0.0f, 3.0f },
        { 4.0f, 0.0f, 4.0f },
        { 5.0f, 0.0f, 5.0f },
        { 6.0f, 0.0f, 6.0f },
        { 7.0f, 0.0f, 7.0f }
    };
    //texture.create(texPosition, inCount);
    texture.create(texPosition, inCount);
    texture.update(texPosition2);

    gl::Util::resetRenderState();
    ggl.glEnable(GL_RASTERIZER_DISCARD);
    //ggl.glEnable(GL_TEXTURE_1D);
    ggl.glActiveTexture(GL_TEXTURE0);
    ggl.glBindTexture(GL_TEXTURE_1D, texture.id());
    {
        static const gl::Vector3 inPosition[] = {
            { 0.0f, 0.0f, 7.0f },
            { 1.0f, 0.0f, 6.0f },
            { 2.0f, 0.0f, 5.0f },
            { 3.0f, 0.0f, 4.0f },
            { 4.0f, 0.0f, 3.0f },
            { 5.0f, 0.0f, 2.0f },
            { 6.0f, 0.0f, 1.0f },
            { 7.0f, 0.0f, 0.0f }
        };

        static const float inIndex[] = {
            0, 1, 2, 3, 4, 5, 6, 7
        };

        program.bind();

        program.setAttributeArray("inPosition", inPosition);
        program.setAttributeArray("inIndex", inIndex);
        program.setUniformValue("uTexture", 0);
        program.setUniformValue("uCount", inCount);

        ggl.glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, outPosition.id());

        ggl.glBeginTransformFeedback(GL_POINTS);
        ggl.glDrawArrays(GL_POINTS, 0, inCount);
        ggl.glEndTransformFeedback();

        program.release();
    }
    ggl.glDisable(GL_RASTERIZER_DISCARD);
    ggl.glActiveTexture(GL_TEXTURE0);
    ggl.glBindTexture(GL_TEXTURE_1D, 0);
    //ggl.glDisable(GL_TEXTURE_1D);

    XC_ASSERT(ggl.glGetError() == GL_NO_ERROR);

    QScopedArrayPointer<gl::Vector3> destPosition;
    destPosition.reset(new gl::Vector3[inCount]);

    outPosition.bind();
    ggl.glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(gl::Vector3) * inCount, destPosition.data());
    outPosition.release();

    for (int i = 0; i < inCount; ++i)
    {
        qDebug() << "result" << destPosition[i].pos();
    }

    XC_ASSERT(ggl.glGetError() == GL_NO_ERROR);
#endif
}

FFDEditor::~FFDEditor() { finalize(); }

void FFDEditor::finalize() {
    mCurrent.reset();
    qDeleteAll(mTargets);
    mTargets.clear();
    mRootTargets.clear();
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
        return false;
    }

    QString message;
    if (!resetCurrentTarget(&message)) {
        mRootTargets.clear();
        if (!message.isEmpty()) {
            mUILogger.pushLog(UILog::tr("FFD Editor : ") + message, UILogType_Warn);
        }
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

void FFDEditor::updateParam(const FFDParam& aParam) {
    auto prevType = mParam.type;
    mParam = aParam;

    if (prevType != mParam.type) {
        resetCurrentTarget();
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

void FFDEditor::flushPendingWork() {
    if (mCurrent)
        mCurrent->flushPendingWork();
}

void FFDEditor::updateEvent(EventType aType) {
    if (aType == EventType_Tree) {
        // A RESTRUCTURE MAY HAVE DELETED ONE OF THE ROOTS. They are raw pointers
        // and resetCurrentTarget() would walk them; drop the whole target set
        // before touching it. The tree re-announces the surviving selection after
        // its rebuild (MainWindow's rowsUpdated hook), which rebuilds this set.
        finalize();
        return;
    }
    // The drag-vertex mode writes a command on every sample and announces it;
    // that event is OUR OWN edit, not news that should recreate the mode and
    // drop the press anchor between samples (the reported FFD/SRT rubber-band).
    if (mCurrent && mCurrent->isEditing()) return;
    resetCurrentTarget();
}

bool FFDEditor::resetCurrentTarget(QString* aMessage) {
    mCurrent.reset();
    QVector<ffd::Target*> prevTargets = mTargets;
    mTargets.clear();

    gl::Global::makeCurrent();

    // reset targets
    const QVector<core::ObjectNode*> nodes = ffd::targetNodes(mRootTargets);
    for (core::ObjectNode* node : nodes) {
        ffd::Target* target = nullptr;
        for (int i = 0; i < prevTargets.size(); ++i) {
            if (prevTargets[i]->node == node) {
                target = prevTargets.takeAt(i);
                break;
            }
        }
        if (!target) {
            // push target
            target = new ffd::Target(node);
            // create task
            target->task.reset(
                new ffd::Task(*mDriverResources.ffdTaskResource(), *mDriverResources.meshTransformerResource())
            );
        }
        mTargets.push_back(target);
        mTargets.back()->task->resetDst(node->timeLine()->current().ffdMesh()->vertexCount());
    }

    updateTargetsKeys();
    qDeleteAll(prevTargets);

    if (mTargets.hasValidTarget()) {
        createMode();
    } else if (aMessage) {
        *aMessage = UILog::tr("There are no objects with meshes.");
    }

    return !mTargets.isEmpty();
}

void FFDEditor::updateTargetsKeys() {
    // initialize each target
    for (int i = 0; i < mTargets.size(); ++i) {
        ObjectNode* node = mTargets[i]->node;
        TimeLine* line = node->timeLine();
        XC_PTR_ASSERT(line);

        const int frame = mProject.animator().currentFrame().get();

        const LayerMesh* mesh = line->current().ffdMesh();
        XC_ASSERT(mesh && mesh->vertexCount() > 0);
        TimeKey* areaKey = line->current().ffdMeshParent();

        // get key
        mTargets[i]->keyOwner.createKey(*line, *mesh, areaKey, frame);
    }
}

void FFDEditor::createMode() {
    mCurrent.reset();

    if (!mTargets.hasValidTarget())
        return;

    switch (mParam.type) {
    case FFDParam::Type_Drag:
        mCurrent.reset(new ffd::DragMode(mProject, mTargets));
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

void FFDEditor::renderQt(const RenderInfo& aInfo, QPainter& aPainter) {
    if (mCurrent) {
        mCurrent->renderQt(aInfo, aPainter);
    }
}

} // namespace ctrl
