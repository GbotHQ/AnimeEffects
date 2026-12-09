#!/bin/bash
# THE RESIZE DIAL'S TWO FACTS, MEASURED LIVE: its DIRECTION and its CENTRE.
#
# The unit gates pin the arithmetic (tests/tst_dial.cpp in brush-core is the law itself;
# tests/brush_stroke.cpp drives this tree's adapter over it, and tests/viewport_input.cpp
# drives the router: a dial sample reaches the dial and never the tool). This probe is the
# application's own wiring, on a real screen:
#
#   * DIRECTION - dragging UP makes the brush SOFTER (down = harder), which is both Photoshop's
#     reading of the gesture and photocraft's (craft-libs
#     `crates/ui-canvas/src/canvas_controls/brush/resize.rs`, photocraft
#     `crates/ui-egui/src/tools/brush_resize.rs`). This tree used to read the sign the other
#     way, so the same hand hardened a brush here and softened one there.
#   * RATE - the level moves dy/400, i.e. 0.25 percentage points per screen point, accumulated
#     from the press with no slop to cross (brush-core's `brush::Dial`; the law is the library's and
#     this tree only maps its radius onto the dial's document-unit diameter). A 200 px upward drag
#     is therefore exactly 50 points softer, which this probe measures through the Tools dock's own
#     Hardness field.
#   * ESCAPE - cancels back to the press's values (the gesture writes the brush as it runs, so
#     a cancel is a RESTORE); the release commits what the drag reached.
#   * CENTRE - the preview disc stays on the PRESS POINT for the whole gesture; only the
#     numeric readout follows the pointer. The disc's centre is measured from PIXELS (the
#     blob the "dial running" and "dial over" shots differ by, in a crop around the press
#     point), and the readout is measured where it stands - in a crop around the pointer,
#     200 px away.
#
# Both numbers come from the application, not from the model: the hardness is read through
# the accessibility tree (the Tools dock's own Hardness field, which is the brush parameter
# the dial writes), and the disc's position from the screen. A test that read the model
# alone would pass on a dial that never repainted.
#
# THE REVIEW CAPTURE. Two crops are composed into one sheet, $SHOTS/brush_dial/
# brush-dial-direction.png: the gesture pressed ("Hardness 50") and with the pointer 200 px
# up ("Hardness 27", the disc in the same place). The committed copy is
# docs/review/shots/brush-dial-direction.png; re-run this probe and copy the file to refresh
# it (a live capture cannot be produced by a unit test - the HUD is the application's).
#
# The tool is the FFD editor: it owns a brush (so the dial claims Alt+right) and needs no
# target, so the gesture works on any project. The size is set through the panel instead of
# being inherited, so the disc is large enough to measure on any fixture.
#
# Run it directly (probes hold the exclusive lane; one at a time):
#   scripts/gui/probe_brush_dial.sh [project.anie]
# Exit: 0 all checks passed, 1 a check failed, 96 the fixture/window is not reachable,
# 97 no display (the wrapper's 77 when this machine has no render device is passed
# through unchanged).
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

source "$SCRIPT_DIR/_lib.sh" "$@"

# THE WHOLE PROBE RUNS INSIDE THE PRIVATE DISPLAY. Its assertions are about the
# server's own screen (the preview disc's pixels, the X pointer's position and the
# keyboard focus), so the display has to be this process tree's, not a wrapper's
# around one command: headless_x (tests/support/headless-x.sh, Xwayland over a
# headless sway with the device asserted) re-enters this script with
# AE_HEADLESS_X_DISPLAY set.
if [ -z "${AE_HEADLESS_X_DISPLAY:-}" ]; then
    headless_x bash "$0" "$@"
    exit $?
fi

# A SESSION BUS OF OUR OWN, BECAUSE THE PROBE ADDRESSES WIDGETS BY NAME. `ae` speaks
# AT-SPI, whose bus (/run/user/<uid>/at-spi/bus_0) is not up in a session without a
# screen reader - measured on this machine while writing the probe: the directory was
# empty and every `ae` call answered nothing. dbus-run-session gives the run its own, and
# _lib.sh's QT_LINUX_ACCESSIBILITY_ALWAYS_ON makes the application publish the tree.
#
# THE ORDER MATTERS: the display is entered FIRST, so the display wrapper and its `tee`
# are OUTSIDE this private bus. `summary` tears the session down by killing everything
# attached to it (the portal and a11y services a Qt app activates here), and the wrapper
# is not one of those. With the bus outermost, that teardown killed the wrapper instead:
# MEASURED 2026-12-09, the probe's verdict arrived and the job reported rc=143.
if [ -z "${AE_PROBE_BUS:-}" ]; then
    if ! command -v dbus-run-session > /dev/null; then
        echo "FAIL  dbus-run-session is missing: the probe cannot address widgets by name" >&2
        exit 96
    fi
    if ! command -v dbus-update-activation-environment > /dev/null; then
        echo "FAIL  dbus-update-activation-environment is missing: the probe cannot keep its portal off /run/user/$UID/doc" >&2
        exit 96
    fi
    export AE_PROBE_BUS=1
    # THE SERVICES ACTIVATED HERE GET THEIR OWN RUNTIME DIR; THE APPLICATION KEEPS THE
    # REAL ONE. A nested xdg-document-portal otherwise unmounts the user session's live
    # FUSE mount at /run/user/$UID/doc before mounting its own (xdg-desktop-portal
    # 1.21.1; upstream git refuses instead), which stops the session portal (exit 21,
    # "fuse fs unmounted externally") and breaks every flatpak's
    # /run/user/$UID/doc/by-app bind until it is restarted. MEASURED 2026-12-09.
    exec dbus-run-session -- sh -c '
        rt=$(mktemp -d /tmp/ae-probe-activation-rt.XXXXXX) || exit 1
        dbus-update-activation-environment XDG_RUNTIME_DIR="$rt" || exit 1
        exec "$0" "$@"
    ' "$0" "$@"
fi

# THE FIXTURE IS NAMED, NOT INHERITED: the disc has to be drawn over artwork and the canvas
# has to be big enough for a 200 px upward drag plus the disc. pagedoll is the project this
# tree's probes size their gestures against. An explicit argument or AE_PROJECT still wins.
PAGEDOLL_FIXTURE="$HOME/Downloads/ANIE/pagedoll.anie"
if [ -z "${1:-}" ] && [ -z "${AE_PROJECT:-}" ] && [ -f "$PAGEDOLL_FIXTURE" ]; then
    PROJ="$PAGEDOLL_FIXTURE"
fi

SHOTDIR="$SHOTS/brush_dial"
mkdir -p "$SHOTDIR"
# A STALE CAPTURE IS A FALSE PASS: every comparison below reads one of these, so a shot
# that was never taken must fail loudly instead of matching the previous run's picture.
rm -f "$SHOTDIR"/*.png
export SHOTDIR

# NO WINDOW MANAGER, ON PURPOSE: openbox binds Alt+right-drag to resize its window,
# which is exactly the gesture under test. Nothing here needs a WM: every gesture is a
# pointer one.
APP_PID=""
cleanup() {
    [ -n "$APP_PID" ] && kill "$APP_PID" 2>/dev/null
    return 0
}
trap cleanup EXIT

# the screen, minus nothing: the disc and the HUD are the application's own paint, the X
# cursor is a separate object and never appears in this capture
shot() { import -window root "$1"; }

# a crop, as a raw RGB file for ae_pix.py
raw_of() { # raw_of <png> <w> <h> <x> <y> <raw>
    magick "$1" -crop "${2}x${3}+${4}+${5}" +repage -depth 8 "rgb:$6" 2>/dev/null
}

hardness() { ae value "Hardness" 2>/dev/null; }

cd "$ROOT" || exit 1
"$APP" "$PROJ" >/tmp/probe_brush_dial.log 2>&1 &
APP_PID=$!
export AE_UI_PID=$APP_PID

wait_ready 180 || { echo "FAIL  the application never published its window" >&2; exit 96; }

# THE TOOL: FFD owns a brush and needs no target, so Alt+right claims the press for the dial
# on any project.
ae_activate "Free-form deformation" "the free-form deformation tool is reachable" || exit 96
sleep 1

# THE VALUES ARE SET, NOT INHERITED: the disc has to be big enough to measure, and the level has to
# start high enough that a 200 px drag (50 points at 0.25/px) lands in the middle of the range
# instead of on the floor. Both are read back, so a refused write fails here rather than quietly
# shrinking the capture to nothing.
ae set "Size" 300 >/dev/null 2>&1
ae set "Hardness" 90 >/dev/null 2>&1
SIZE0=$(ae value "Size" 2>/dev/null)
echo "MEASURED brush size=$SIZE0 hardness=$(hardness)"
check "$([ "${SIZE0%%.*}" = "300" ] && echo 0 || echo 1)" "the brush size was set to 300 (got ${SIZE0:-nothing})"
check "$(awk -v h="$(hardness)" 'BEGIN { print (h > 89.99 && h < 90.01) ? 0 : 1 }')" \
    "the brush hardness was set to 90 (got $(hardness))"


CANVAS_BOX=$(ae extents "Canvas" 2>/dev/null) || CANVAS_BOX=""
[ -n "$CANVAS_BOX" ] || { echo "FAIL  the viewport is not addressable as 'Canvas'" >&2; exit 96; }
read -r VX VY VW VH <<< "$CANVAS_BOX"
PX=$((VX + VW / 2))
PY=$((VY + VH / 2))
echo "MEASURED canvas ${VW}x${VH}+${VX}+${VY} press point $PX,$PY"

# One pointer position, ONE event: xdotool sends nothing when the pointer is already there,
# so the hover that puts the tool's cursor on the press point is a two-step move.
xdotool mousemove --sync $((PX + 6)) $((PY + 6))
sleep 0.3
xdotool mousemove --sync "$PX" "$PY"
sleep 0.8

# KEYBOARD INPUT NEEDS THE X FOCUS, and no WM is here to give it: `xdotool windowfocus` sets it
# directly (windowactivate is an EWMH request only a WM honours). Without this the Escape below is
# delivered to nothing and the cancel check fails for a reason that has nothing to do with the dial.
WIN=$(xwininfo -root -tree 2>/dev/null | awk '
    /[0-9]+x[0-9]+[+-]/ {
        g = ""
        for (i = 1; i <= NF; ++i) if ($i ~ /^[0-9]+x[0-9]+[+-]/) g = $i
        split(g, a, "x"); w = a[1] + 0; h = a[2]; sub(/[+-].*/, "", h); h += 0
        if (w * h > best) { best = w * h; b = $1 }
    }
    END { print b }')
check "$([ -n "$WIN" ] && echo 0 || echo 1)" "the application window was found for the keyboard focus"
xdotool windowfocus "$WIN" 2>/dev/null
sleep 0.3

# THE ESCAPE GESTURE COMES FIRST, so the value the capture starts from is a value this probe put
# there: press, drag 100 px up (25 points softer), Escape, release - the level must be back.
xdotool keydown alt
sleep 0.2
xdotool mousedown 3
sleep 0.8
ESC_START=$(hardness)
xdotool mousemove --sync "$PX" $((PY - 100))
sleep 0.6
ESC_DRAGGED=$(hardness)
xdotool key Escape
sleep 0.5
xdotool mouseup 3
sleep 0.3
xdotool keyup alt
sleep 0.6
ESC_AFTER=$(hardness)
echo "MEASURED escape: at press ${ESC_START:-nothing} -> dragged ${ESC_DRAGGED:-nothing} -> after Escape ${ESC_AFTER:-nothing}"
check "$(awk -v a="${ESC_START:-0}" -v b="${ESC_DRAGGED:-0}" 'BEGIN { print (b < a - 20) ? 0 : 1 }')" \
    "100 px up moved the level about 25 points toward softer (${ESC_START} -> ${ESC_DRAGGED})"
check "$(awk -v a="${ESC_START:-0}" -v b="${ESC_AFTER:-0}" 'BEGIN { print (b > a - 0.01 && b < a + 0.01) ? 0 : 1 }')" \
    "ESCAPE put the press's level back (${ESC_DRAGGED} -> ${ESC_AFTER}, press was ${ESC_START})"


# ---- the gesture -----------------------------------------------------------------------
# THE POINTER IS PARKED ON THE PRESS POINT FIRST. The escape gesture ended 100 px above it, and a
# press happens where the pointer is: without this the second gesture starts 100 px up and travels
# 100 px, not 200 (measured: it did exactly that, and reported half the rate).
xdotool mousemove --sync "$PX" "$PY"
sleep 0.4
# the baseline the press is measured against: the parked pointer, the dial not yet pressed
shot "$SHOTDIR/0a-before.png"
xdotool keydown alt
sleep 0.2
xdotool mousedown 3
sleep 0.8
shot "$SHOTDIR/0-pressed.png"
H0=$(hardness)
echo "MEASURED hardness at the press: ${H0:-nothing}"

# 200 px UP in ten steps: the direction under test, at the reference's rate and with NO slop - the
# travel that counts is all 200 px, so the level must fall by exactly 50 points (0.25 per px).
# A vertical hand is the hardness's own movement (|dy| > 3|dx|), so the size must not budge.
i=1
while [ "$i" -le 10 ]; do
    xdotool mousemove --sync "$PX" $((PY - 20 * i))
    sleep 0.12
    i=$((i + 1))
done
sleep 0.8
shot "$SHOTDIR/1-dragged-up.png"
H1=$(hardness)
SIZE1=$(ae value "Size" 2>/dev/null)
echo "MEASURED with the pointer 200 px up: hardness ${H1:-nothing}, size ${SIZE1:-nothing}"

xdotool mouseup 3
sleep 0.3
xdotool keyup alt
sleep 0.8
shot "$SHOTDIR/2-released.png"
H2=$(hardness)
echo "MEASURED hardness after the release: ${H2:-nothing}"

[ -n "${H0:-}" ] && [ -n "${H1:-}" ] || { echo "FAIL  the Hardness field is not readable" >&2; exit 1; }
# The panel's value is a fraction times 100 (0.275 -> 27.4999...), and the application's own
# readout rounds it ("Hardness 27"). Report and label the same number the artist is shown, so
# a log line and the committed capture cannot disagree.
round0() { awk -v h="$1" 'BEGIN { printf "%d", int(h + 0.5) }'; }
H0R=$(round0 "$H0")
H1R=$(round0 "$H1")
check "$(awk -v a="$H0" -v b="$H1" 'BEGIN { print (b < a) ? 0 : 1 }')" \
    "DRAGGING UP MADE THE BRUSH SOFTER (hardness $H0R -> $H1R: down = harder, up = softer)"
check "$(awk -v a="$H0" -v b="$H1" 'BEGIN { d = a - b; print (d > 49.0 && d < 51.0) ? 0 : 1 }')" \
    "and by the reference's rate: 200 px is dy/400, i.e. 50 points (measured fall $H0R -> $H1R)"
check "$([ "${SIZE1%%.*}" = "${SIZE0%%.*}" ] && echo 0 || echo 1)" \
    "a vertical drag moved NO size (${SIZE0} -> ${SIZE1}): the axis is per movement"
check "$([ "${H2:-}" = "$H1" ] && echo 0 || echo 1)" \
    "the release COMMITS the value the drag reached ($H1R kept, got ${H2:-nothing})"

# ---- from pixels: one crop around the PRESS POINT ---------------------------------------
# The disc is inside it; the readout is 200 px above the press point and too high to reach this
# box, so a blob here is the disc (and, on the press's own frame, the readout sitting on the
# pointer that equals the press point). The crop is ASYMMETRIC on purpose - the readout's box
# ends ~172 px above the press point, so the top edge sits between the two and a changed readout
# cannot leak into the centre measurement (it did with a square box: its bottom row clipped the HUD).
BOXW=360
BOXH=320
BOXTY=160  # how far above the press point the crop reaches
BX=$((PX - BOXW / 2))
BY=$((PY - BOXTY))

# ---- the press itself, from pixels -----------------------------------------------------
# A DIAL THAT PAINTS NOTHING UNTIL THE HAND MOVES IS NOT A PREVIEW: the disc and the readout are
# drawn on the press's own frame (measured before this check existed: 0 px differed at press, and a
# movement inside the dead band changed no value, so no later frame asked for a repaint either).
raw_of "$SHOTDIR/0-pressed.png" "$BOXW" "$BOXH" "$BX" "$BY" "$SHOTDIR/press.raw"
raw_of "$SHOTDIR/0a-before.png" "$BOXW" "$BOXH" "$BX" "$BY" "$SHOTDIR/press_rest.raw"
read -r PN PCX PCY <<< "$(python3 "$ROOT/scripts/gui/ae_pix.py" blob \
    "$SHOTDIR/press.raw" "$SHOTDIR/press_rest.raw" "$BOXW" "$BOXH" 24 | awk '{ print $1, $6, $7 }')"
echo "MEASURED press blob n=$PN centroid=$PCX,$PCY (crop $BOXW x $BOXH, press point at $((BOXW / 2)),$BOXTY)"
check "$([ "${PN:-0}" -gt 4000 ] && echo 0 || echo 1)" \
    "the dial is drawn on the PRESS's own frame ($PN px, before it 0)"
check "$(awk -v cx="$PCX" -v cy="$PCY" -v ex="$((BOXW / 2))" -v ey="$BOXTY" \
    'BEGIN { d = (cx - ex) * (cx - ex) + (cy - ey) * (cy - ey); print (d <= 64) ? 0 : 1 }')" \
    "and at the PRESS POINT ($PCX,$PCY vs $((BOXW / 2)),$BOXTY: within 8 px)"

# ---- the centre, from pixels -----------------------------------------------------------
# The crop around the PRESS POINT: the disc is inside it, the readout is 200 px above it
# and too high to reach this box, so the blob is the disc alone and its centroid is the
# disc's centre. The crop is ASYMMETRIC on purpose - the readout's box ends ~172 px above
# the press point, so the top edge sits between the two and a changed readout cannot leak
# into the measurement (it did with a square box: its bottom row clipped the HUD).
raw_of "$SHOTDIR/1-dragged-up.png" "$BOXW" "$BOXH" "$BX" "$BY" "$SHOTDIR/up.raw"
raw_of "$SHOTDIR/2-released.png" "$BOXW" "$BOXH" "$BX" "$BY" "$SHOTDIR/rest.raw"
read -r N X0 Y0 X1 Y1 CX CY <<< "$(python3 "$ROOT/scripts/gui/ae_pix.py" blob \
    "$SHOTDIR/up.raw" "$SHOTDIR/rest.raw" "$BOXW" "$BOXH" 24)"
echo "MEASURED disc blob n=$N bbox=$X0,$Y0..$X1,$Y1 centroid=$CX,$CY (crop ${BOXW}x${BOXH}, press point at $((BOXW / 2)),$BOXTY)"
check "$([ "${N:-none}" != "none" ] && [ "${N:-0}" -gt 1000 ] && echo 0 || echo 1)" \
    "the preview disc is on screen while the dial runs ($N px differ)"
# the bbox must be INSIDE the crop, or a clipped disc would report a centre that is not one
check "$([ "${X0:-0}" -gt 2 ] && [ "${Y0:-0}" -gt 2 ] && [ "${X1:-0}" -lt $((BOXW - 3)) ] \
    && [ "${Y1:-0}" -lt $((BOXH - 3)) ] && echo 0 || echo 1)" \
    "the disc is wholly inside the measured window (bbox $X0,$Y0..$X1,$Y1)"
check "$(awk -v cx="$CX" -v cy="$CY" -v ex="$((BOXW / 2))" -v ey="$BOXTY" \
    'BEGIN { d = (cx - ex) * (cx - ex) + (cy - ey) * (cy - ey); print (d <= 64) ? 0 : 1 }')" \
    "the disc's CENTRE is still the press point with the pointer 200 px away (centroid $CX,$CY vs $((BOXW / 2)),$BOXTY: within 8 px)"

# ...and the READOUT is where the POINTER is: a small blob in a crop 200 px up, which holds
# nothing else that changed.
HX=$((PX - 40))
HY=$((PY - 230))
raw_of "$SHOTDIR/1-dragged-up.png" 200 70 "$HX" "$HY" "$SHOTDIR/hud.raw"
raw_of "$SHOTDIR/2-released.png" 200 70 "$HX" "$HY" "$SHOTDIR/hud_rest.raw"
read -r HN HX0 HY0 HX1 HY1 HCX HCY <<< "$(python3 "$ROOT/scripts/gui/ae_pix.py" blob \
    "$SHOTDIR/hud.raw" "$SHOTDIR/hud_rest.raw" 200 70 24)"
echo "MEASURED readout blob n=$HN near the pointer, at ${HX},${HY}"
check "$([ "${HN:-none}" != "none" ] && [ "${HN:-0}" -gt 200 ] && echo 0 || echo 1)" \
    "the numeric readout is drawn at the POINTER, 200 px from the disc's centre ($HN px)"

# ---- the review capture ----------------------------------------------------------------
# Two cells of the SAME window: pressed, then with the pointer 200 px up. The HUD carries
# the numbers, so the sheet shows the direction without a caption that could be wrong; the
# disc sits in the same place in both, which is the centre rule.
TALL=420
TY=$((PY - 260))
magick "$SHOTDIR/0-pressed.png" -crop "360x${TALL}+${BX}+${TY}" +repage \
    -background '#26262c' -gravity north -splice 0x26 -fill '#e8e8e8' -pointsize 15 \
    -annotate +0+5 "pressed: hardness $H0R" "$SHOTDIR/cell-a.png"
magick "$SHOTDIR/1-dragged-up.png" -crop "360x${TALL}+${BX}+${TY}" +repage \
    -background '#26262c' -gravity north -splice 0x26 -fill '#e8e8e8' -pointsize 15 \
    -annotate +0+5 "pointer 200 px up: hardness $H1R" "$SHOTDIR/cell-b.png"
magick "$SHOTDIR/cell-a.png" "$SHOTDIR/cell-b.png" -background '#26262c' \
    -bordercolor '#26262c' -border 6 +append "$SHOTDIR/brush-dial-direction.png"
check "$([ -s "$SHOTDIR/brush-dial-direction.png" ] && echo 0 || echo 1)" \
    "the review capture was written"
echo "MEASURED capture $SHOTDIR/brush-dial-direction.png"

summary probe_brush_dial

# AN EXPLICIT EXIT, because this probe starts its own session bus (dbus-run-session
# waits for the processes in it) instead of being wrapped by one command: without it
# the shell stays alive on the memory-cap watcher `wait_ready` started.
if [ "$FAILURES" -eq 0 ]; then
    exit 0
fi
exit 1
