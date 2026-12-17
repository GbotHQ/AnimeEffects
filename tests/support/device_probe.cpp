// The GL device a display can give, printed for the wrapper that owns it.
// R10-ok: a support tool the wrapper runs, not a test - it prints the GL device
// and exits; it asserts nothing about the application.
//
//   device_probe
//
// Run by tests/support/headless-x.sh, on the X server that is about to run a
// display gate, BEFORE that gate: it is how the gate states which device it used
// even when the gate itself creates no GL context of its own (the Canvas Painter
// hosts make theirs through Qt's RHI). The wrapper refuses a renderer that is
// software (TEST-RULES R5: a gate renders on the asserted device or not at all),
// and prints this line in the gate's own log, so a hardware claim is never a
// guess.
//
// It is a HARNESS, not a gate: it asserts nothing about the application and ctest
// never runs it on its own (ae_test_binary(tool ...) builds it and registers
// nothing). Only two things can go wrong here and both are about the machine:
// no context (exit 2) or a software renderer (which the wrapper judges from the
// line below, so the list of rasteriser spellings lives in ONE place).
//
// The context it asks for is the application's own request (gl::Global::kVersion,
// 4.0 core, in src/gl/Global.h). The values are repeated rather than linked so
// the probe does not need the application's libraries to answer; a display that
// cannot give this probe a 4.0 core context cannot run these gates either, and
// the wrapper reports that as a failure instead of a quieter fallback.
#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QSurfaceFormat>
#include <cstdio>

int main(int argc, char** argv) {
    QSurfaceFormat format;
    format.setVersion(4, 0);
    format.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(format);

    QGuiApplication app(argc, argv);

    QOffscreenSurface surface;
    surface.setFormat(format);
    surface.create();
    if (!surface.isValid()) {
        std::fprintf(stderr, "device_probe: no offscreen surface on this platform\n");
        return 2;
    }

    QOpenGLContext context;
    context.setFormat(format);
    if (!context.create()) {
        std::fprintf(stderr, "device_probe: no OpenGL context on this display\n");
        return 2;
    }
    if (!context.makeCurrent(&surface)) {
        std::fprintf(stderr, "device_probe: the OpenGL context could not be made current\n");
        return 2;
    }

    QOpenGLFunctions* functions = context.functions();
    const auto* renderer = reinterpret_cast<const char*>(functions->glGetString(GL_RENDERER));
    const auto* vendor = reinterpret_cast<const char*>(functions->glGetString(GL_VENDOR));
    const auto* version = reinterpret_cast<const char*>(functions->glGetString(GL_VERSION));
    if (!renderer) {
        std::fprintf(stderr, "device_probe: the driver reported no GL_RENDERER\n");
        return 2;
    }
    // The same shape render_probe prints, so one grep rule reads both.
    std::fprintf(stderr, "GL renderer: %s\n", renderer);
    std::fprintf(
        stderr, "GL vendor: %s (version: %s)\n", vendor ? vendor : "(unknown)",
        version ? version : "(unknown)");

    context.doneCurrent();
    return 0;
}
