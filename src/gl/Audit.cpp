#include "gl/Audit.h"
#include <QByteArray>
#include <QSet>
#include "XC.h"

namespace gl {
namespace audit {
namespace {

/// Installed once, before any draw (a gate installs its own); assigning a function pointer is the
/// one thing here that is not per thread.
gl::audit::Handler gHandler = nullptr;

/// PER THREAD, because two threads render: the viewport, and an export worker with its own
/// context (the exporter holds the viewport's write lock, so they do not draw at the same time,
/// but a QSet is not safe to share and a counter that is not is worse than useless).
/// The (owner, binding) pairs already reported are only ever filled by a failure, so a healthy run
/// leaves them empty: a per-frame draw that has a null costs one set lookup, not a log.
QSet<QByteArray>& reported() {
    static thread_local QSet<QByteArray> sReported;
    return sReported;
}

gl::audit::Counts& counters() {
    static thread_local gl::audit::Counts sCounts{0, 0};
    return sCounts;
}

void defaultHandler(Report aReport, const char* aOwner, const char* aBinding) {
    qWarning(
        "GL draw audit: %s is 0 (owner: %s, %s); a sampler or a transform-feedback output must "
        "never name nothing",
        aBinding, aOwner, aReport == Report_NullTexture ? "texture unit" : "buffer"
    );
#ifndef QT_NO_DEBUG
    // A debug build must not reach the driver with it. The report above is what a release build
    // keeps; this is what a test build gets, so a null fails a test instead of the GPU.
    XC_ASSERT(0);
#endif
}

void report(Report aReport, const char* aBinding, const char* aOwner) {
    ++counters().nulls;
    const QByteArray key = QByteArray(aOwner) + '\x1f' + QByteArray(aBinding);
    if (reported().contains(key))
        return;
    reported().insert(key);
    if (gHandler)
        gHandler(aReport, aOwner, aBinding);
    else
        defaultHandler(aReport, aOwner, aBinding);
}

} // namespace

Handler setHandler(Handler aHandler) {
    Handler previous = gHandler;
    gHandler = aHandler;
    return previous;
}

Counts counts() { return counters(); }

void reset() {
    reported().clear();
    counters() = Counts{0, 0};
}

bool texture(int aUnit, GLuint aId, const char* aBinding, const char* aOwner) {
    (void)aUnit;
    ++counters().checked;
    if (aId != 0)
        return true;
    report(Report_NullTexture, aBinding, aOwner);
    return false;
}

bool buffer(GLenum aTarget, int aIndex, GLuint aId, const char* aOwner) {
    (void)aTarget;
    ++counters().checked;
    if (aId != 0)
        return true;
    static thread_local char sBinding[64];
    qsnprintf(sBinding, sizeof(sBinding), "binding %d", aIndex);
    report(Report_NullBuffer, sBinding, aOwner);
    return false;
}

} // namespace audit
} // namespace gl
