#ifndef GUI_EXPORT_EXPORTWORKERGL_H
#define GUI_EXPORT_EXPORTWORKERGL_H

#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QSurfaceFormat>
#include <QOpenGLFunctions_4_0_Core>
#include <QString>

namespace gui {
namespace worker_gl {

// The offscreen GL bootstrap for every export worker (the job queue and the
// settings preview). WGL creates a context against a window/DC, and Qt's
// Windows offscreen surface is backed by a hidden QWindow; both must be created
// while the GUI thread is current. The context is then moved to the worker,
// where it makes the surface current. Creating either inside the worker logs
// "Attempting to create QWindow-based QOffscreenSurface outside the gui thread"
// and yields a context that draws nothing.
//
// Export workers and previews render frozen in-memory document clones, so their GL
// contexts are INDEPENDENT of the viewport's: createIndependent() needs no own
// background GL context and does not share textures. The old shared-context
// create() remains for compatibility with callers that still pass a viewport
// context.
//
// Call createIndependent() on the GUI thread, move the context with
// moveToThread() before starting the worker, and delete the surface on the GUI
// thread after the worker has finished. The worker deletes the context after
// doneCurrent().
inline QSurfaceFormat independentFormat() {
    QSurfaceFormat format;
    format.setRenderableType(QSurfaceFormat::OpenGL);
    format.setVersion(4, 0);
    format.setProfile(QSurfaceFormat::CoreProfile);
    return format;
}

inline bool createIndependent(QOffscreenSurface** oSurface,
                              QOpenGLContext** oContext, QString* oError) {
    if (oSurface) *oSurface = nullptr;
    if (oContext) *oContext = nullptr;
    const QSurfaceFormat format = independentFormat();
    QOffscreenSurface* surface = new QOffscreenSurface;
    surface->setFormat(format);
    surface->create();
    QOpenGLContext* context = new QOpenGLContext;
    context->setFormat(format);
    if (!surface->isValid() || !context->create()) {
        delete context;
        delete surface;
        if (oError) *oError = QStringLiteral("The export could not create an offscreen GL context.");
        return false;
    }
    if (oSurface) {
        *oSurface = surface;
    } else {
        delete surface;
    }
    if (oContext) {
        *oContext = context;
    } else {
        delete context;
    }
    return true;
}

inline bool create(QOpenGLContext* aShare, QOffscreenSurface** oSurface,
                   QOpenGLContext** oContext, QString* oError) {
    if (oSurface) *oSurface = nullptr;
    if (oContext) *oContext = nullptr;
    if (!aShare) {
        if (oError) *oError = QStringLiteral("The preview has no shared GL context.");
        return false;
    }
    QOffscreenSurface* surface = new QOffscreenSurface;
    surface->setFormat(aShare->format());
    surface->create();
    QOpenGLContext* context = new QOpenGLContext;
    context->setFormat(aShare->format());
    context->setShareContext(aShare);
    if (!surface->isValid() || !context->create()) {
        delete context;
        delete surface;
        if (oError) *oError = QStringLiteral("The preview could not create a GL context.");
        return false;
    }
    if (oSurface) {
        *oSurface = surface;
    } else {
        delete surface;
    }
    if (oContext) {
        *oContext = context;
    } else {
        delete context;
    }
    return true;
}

inline bool makeCurrent(QOpenGLContext* aContext, QOffscreenSurface* aSurface,
                        QOpenGLFunctions_4_0_Core* aFunctions, QString* oError) {
    if (!aContext || !aSurface || !aContext->makeCurrent(aSurface)) {
        if (oError) *oError = QStringLiteral("The preview could not use an offscreen surface.");
        return false;
    }
    if (!aFunctions || !aFunctions->initializeOpenGLFunctions()) {
        aContext->doneCurrent();
        if (oError) *oError = QStringLiteral("The preview could not initialize GL.");
        return false;
    }
    return true;
}

} // namespace worker_gl
} // namespace gui

#endif // GUI_EXPORT_EXPORTWORKERGL_H
