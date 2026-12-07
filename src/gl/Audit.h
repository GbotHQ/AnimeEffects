#ifndef GL_AUDIT_H
#define GL_AUDIT_H

#include <QtGlobal>
#include <QtOpenGL/QtOpenGL>

namespace gl {

/// THE DRAW'S SAMPLED INPUTS, CHECKED WHERE THE DRAW IS MADE.
///
/// A sampler naming texture 0 is INCOMPLETE in a core profile: what the fragment reads is
/// undefined, and a driver's own meta code acting on the application binding (a blit, an upload
/// path, a mipmap build) can fault on the descriptor instead of returning a colour. That is
/// measured here, not hypothetical: on 2026-12-07 the `ffd_selection` binary took the amdgpu
/// driver down with `VM fault (0x02, vmid 5) at page 1049096, read from 'TC6'`, then
/// `ring comp_1.2.1 timeout` and `flip_done timed out`, on a fault address near zero - the
/// signature of a null or freed descriptor. A zero buffer bound to a transform-feedback slot is
/// the same mistake the other way round: `glBeginTransformFeedback` then writes nowhere.
///
/// So every draw names what it is about to sample. The check is one comparison, it changes no GL
/// state, and it stays on in release; a null is reported once per (owner, binding), so a
/// per-frame draw cannot flood the log. In a debug build the default handler also asserts - a
/// null binding must fail a test, not reach the driver.
///
/// A caller that checks the return value and skips its draw is the fix; the report is the record
/// that it happened. `tests/gl_sampler_audit` is the gate: it injects a null and reads the
/// report back, and it asserts the audit saw a real draw, so removing a call site fails a test
/// instead of rotting into a comment.
namespace audit {

enum Report {
    Report_NullTexture,
    Report_NullBuffer,
};

/// Called once per (owner, binding) whose id was null. `aOwner` and `aBinding` are the caller's
/// text, transient: the handler must copy whatever it keeps.
using Handler = void (*)(Report aReport, const char* aOwner, const char* aBinding);

/// What THIS THREAD has seen since its last reset(), so a gate can assert that it saw a draw and
/// that it saw the null it injected. Per thread because two threads render (the viewport and an
/// export worker); a gate reads the thread that drew.
struct Counts {
    int checked;
    int nulls;
};

/// Installs a handler (nullptr restores the default) and returns the previous one.
Handler setHandler(Handler aHandler);
Counts counts();
/// Forgets the once-per-site facts and zeroes the counts.
void reset();

/// A texture about to be sampled on `aUnit`, `aBinding` being the shader uniform that reads it.
/// Returns false when `aId` is 0: a draw must not be made with that binding.
bool texture(int aUnit, GLuint aId, const char* aBinding, const char* aOwner);

/// A buffer about to be bound as a transform-feedback output at `aIndex` of `aTarget`. Returns
/// false when `aId` is 0.
bool buffer(GLenum aTarget, int aIndex, GLuint aId, const char* aOwner);

} // namespace audit
} // namespace gl

#endif // GL_AUDIT_H
