#include "gl/Global.h"
#include "XC.h"

#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace {
// One registration PER THREAD. The viewport paints from the GUI thread while an
// export may render from a worker with its own shared context; a single global
// pointer would make the two see each other's context (and the old
// `setContext` assertion refused the second one outright).
thread_local gl::Global::Functions* gGLGlobalFunctions = nullptr;
thread_local QOpenGLContext* gGLGlobalContext = nullptr;
thread_local QSurface* gGLGlobalSurface = nullptr;
thread_local QOpenGLWidget* gGLGlobalWidget = nullptr;

// AE_GL_DEVICE_LOG: state the device once per process, from the first context
// installed. tests/support/headless-x.sh exports it and then FAILS a gate whose
// output names a software renderer (TEST-RULES R5: a gate renders on the asserted
// device or not at all), so every gate that renders says which device it rendered
// on. setFunctions() is the seam every GL bootstrap goes through - the gate's and
// the application's - and it is called with the context current. Unset, this
// prints nothing: the application names its device in Help > About instead.
void reportDeviceIfAsked(gl::Global::Functions& aFunctions) {
    const char* asked = std::getenv("AE_GL_DEVICE_LOG");
    if (!asked || !*asked)
        return;
    static std::once_flag once;
    std::call_once(once, [&aFunctions]() {
        const auto* renderer = reinterpret_cast<const char*>(aFunctions.glGetString(GL_RENDERER));
        if (!renderer)   // not current yet: the caller has nothing to report, and no line
            return;      // is better than an (unknown) the gate would read as a fact
        const auto* vendor = reinterpret_cast<const char*>(aFunctions.glGetString(GL_VENDOR));
        const auto* version = reinterpret_cast<const char*>(aFunctions.glGetString(GL_VERSION));
        std::fprintf(
            stderr, "GL renderer: %s (vendor: %s, version: %s)\n", renderer,
            vendor ? vendor : "(unknown)", version ? version : "(unknown)"
        );
    });
}
} // namespace

namespace gl {

void Global::setFunctions(Functions& aFunctions) {
    // Replacing a stale table is legitimate when a widget's context was recreated;
    // keeping the old pointer would call functions belonging to a dead context.
    gGLGlobalFunctions = &aFunctions;
    reportDeviceIfAsked(aFunctions);
}

void Global::clearFunctions() { gGLGlobalFunctions = nullptr; }

bool Global::hasFunctions() { return gGLGlobalFunctions != nullptr; }

Global::Functions& Global::functions() {
    XC_PTR_ASSERT(gGLGlobalFunctions);
    return *gGLGlobalFunctions;
}

void Global::setContext(QOpenGLContext& aContext, QSurface& aSurface) {
    gGLGlobalContext = &aContext;
    gGLGlobalSurface = &aSurface;
    gGLGlobalWidget = nullptr;
}

void Global::setContext(QOpenGLWidget& aWidget) {
    gGLGlobalWidget = &aWidget;
    gGLGlobalContext = nullptr;
    gGLGlobalSurface = nullptr;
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

bool Global::isCurrentContext() {
    if (gGLGlobalContext)
        return QOpenGLContext::currentContext() == gGLGlobalContext;
    if (gGLGlobalWidget && gGLGlobalWidget->context())
        return QOpenGLContext::currentContext() == gGLGlobalWidget->context();
    return false;
}

bool Global::makeCurrentIfReady() {
    if (!gGLGlobalFunctions)
        return false;
    if (gGLGlobalContext) {
        if (!gGLGlobalContext->isValid() || !gGLGlobalSurface)
            return false;
        if (QOpenGLContext::currentContext() != gGLGlobalContext
            && !gGLGlobalContext->makeCurrent(gGLGlobalSurface))
            return false;
        return QOpenGLContext::currentContext() == gGLGlobalContext;
    }
    if (!gGLGlobalWidget || !gGLGlobalWidget->isVisible() || !gGLGlobalWidget->context()
        || !gGLGlobalWidget->context()->isValid())
        return false;
    if (QOpenGLContext::currentContext() != gGLGlobalWidget->context())
        gGLGlobalWidget->makeCurrent();
    return QOpenGLContext::currentContext() == gGLGlobalWidget->context();
}

bool Global::ensureCurrent() {
    if (!hasFunctions())
        return false;
    if (isCurrentContext())
        return true;
    return makeCurrentIfReady();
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
