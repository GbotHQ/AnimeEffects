#ifndef CTRL_BRUSHRING_H
#define CTRL_BRUSHRING_H

#include <QPainter>
#include <QPointF>

namespace ctrl {

// THE BRUSH RING IS ONE ITEM WITH TWO STATES (rows 82/83 of the recovery ledger).
//
// It used to be two rings drawn together at all times - the footprint (radius) and the
// hard core (radius * hardness) - so the cursor read as two concentric circles whose
// relationship the artist had to know before it meant anything. The product rule, which
// Mica and Sunder already implement (Mica `shaders/cursor.slang`, Sunder
// `shaders/canvas_cursor.frag.slang`), is that the FOOTPRINT is the cursor and the
// HARDNESS is only shown while the size/hardness is being adjusted: it is a value under
// the hand, not a permanent label.
//
// So exactly one ellipse is ever drawn, and the state decides WHICH:
//
//   Footprint  the painted diameter. The only ring at rest.
//   Core       radius * hardness, where the falloff starts. Only while the Alt+right
//              size/hardness dial is running, beside its alpha-profile preview
//              (ctrl::paintBrushTip), which is the shared "this is what the brush will
//              deposit" cue in all three applications.
//
// The four painting tools (raster mask, FFD, bone influence/weights, pose erase) draw their
// cursor through this one function, and every one of them passes the ONE published fact
// (core::RenderInfo::brushDial, set by the viewport while the gesture runs) rather than a
// state of its own choosing - so no tool can bring the second ring back. The colour pair is
// the theme's (resting / while painting) and the pen style says whether the tool erases.
enum class BrushRingState {
    Footprint,
    Core,
};

// The state the one fact selects. A function so the mapping is read by every caller and
// asserted by a test instead of being repeated as a ternary in four render paths.
inline BrushRingState brushRingState(bool aSizeDialActive) {
    return aSizeDialActive ? BrushRingState::Core : BrushRingState::Footprint;
}

// Draws ONE ring in SCREEN pixels (the caller has already mapped the brush radius through
// core::CameraInfo::toScreenLength). aSizeDialActive is the size/hardness gesture: while it
// is live the ring is the hard core instead of the footprint. aPressed is the tool's "a
// stroke is in flight" focus ink, aDotted an erasing tool, aSmooth the FFD smooth brush
// (dashed: the stroke relaxes the field instead of depositing a displacement or erasing).
// Nothing is drawn for a radius under one pixel: a ring that small is a dot over the
// artwork, not a footprint.
void paintBrushRing(
    QPainter& aPainter, const QPointF& aCenter, float aRadius, float aHardness,
    bool aSizeDialActive, bool aPressed = false, bool aDotted = false, bool aSmooth = false
);

} // namespace ctrl

#endif // CTRL_BRUSHRING_H
