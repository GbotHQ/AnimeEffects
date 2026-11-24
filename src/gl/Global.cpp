#include "gl/Global.h"
#include "XC.h"

namespace {
// One registration PER THREAD. The viewport paints from the GUI thread while an
// export may render from a worker with its own shared context; a single global
// pointer would make the two see each other's context (and the old
// `setContext` assertion refused the second one outright).
thread_local gl::Global::Functions* gGLGlobalFunctions = nullptr;
thread_local QOpenGLContext* gGLGlobalContext = nullptr;
thread_local QSurface* gGLGlobalSurface = nullptr;
thread_local QOpenGLWidget* gGLGlobalWidget = nullptr;
} // namespace

namespace gl {

void Global::setFunctions(Functions& aFunctions) {
    XC_ASSERT(!gGLGlobalFunctions);
    gGLGlobalFunctions = &aFunctions;
}

void Global::clearFunctions() { gGLGlobalFunctions = nullptr; }

Global::Functions& Global::functions() {
    XC_PTR_ASSERT(gGLGlobalFunctions);
    return *gGLGlobalFunctions;
}

void Global::setContext(QOpenGLContext& aContext, QSurface& aSurface) {
    XC_ASSERT(!gGLGlobalContext && !gGLGlobalWidget);
    gGLGlobalContext = &aContext;
    gGLGlobalSurface = &aSurface;
}

void Global::setContext(QOpenGLWidget& aWidget) {
    XC_ASSERT(!gGLGlobalWidget);
    gGLGlobalWidget = &aWidget;
}

void Global::clearContext() {
    gGLGlobalContext = nullptr;
    gGLGlobalSurface = nullptr;
    gGLGlobalWidget = nullptr;
}

void Global::makeCurrent() {
    if (gGLGlobalContext) {
        XC_PTR_ASSERT(gGLGlobalSurface);
        gGLGlobalContext->makeCurrent(gGLGlobalSurface);
        return;
    }
    XC_PTR_ASSERT(gGLGlobalWidget);
    gGLGlobalWidget->makeCurrent();
}

bool Global::makeCurrentIfReady() {
    if (gGLGlobalContext)
        return true; // an offscreen context is always ready
    if (!gGLGlobalWidget || !gGLGlobalWidget->isVisible())
        return false;
    gGLGlobalWidget->makeCurrent();
    return true;
}

void Global::doneCurrent() {
    if (gGLGlobalContext) {
        gGLGlobalContext->doneCurrent();
        return;
    }
    XC_PTR_ASSERT(gGLGlobalWidget);
    gGLGlobalWidget->doneCurrent();
}

} // namespace gl

const QPair<int, int> gl::Global::kVersion{4, 0};
