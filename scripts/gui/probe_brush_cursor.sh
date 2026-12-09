#!/bin/bash
# THE POINTER OVER THE CANVAS IS A CROSSHAIR (recovery ledger row 83), and the arrow comes
# back over a dock.
#
# The ring half of rows 82/83 is gated pixel-for-pixel by tests/brush_ring.cpp (which ring,
# at which radius, from the painter's own output) and the two states are committed as an
# image, docs/review/shots/brush-ring-states.png. It is NOT captured here, and the reason is
# measured rather than assumed: in this session (Xvfb, no WM) the viewport's QPainter overlay
# did not repaint on hover OR on a press in the FFD / bone-paint-weights / mask-paint states -
# two screenshots of different pointer positions came back byte-identical, and the same
# reproduction on the unmodified binary before this change behaved the same way, so it is not
# a regression of the cursor work and is recorded in .agent-work/UNFINISHED.md. The size/
# hardness dial DOES repaint (its own frame request), and its capture shows the falloff
# preview disc, which is the state the ring is meant to accompany.
#
# WHAT THIS PROBE CAN PROVE, AND ONLY IN A PICTURE. The pointer is an X server object, not
# part of the frame the application renders, so no model or QML property can answer it:
#   * `ffmpeg -f x11grab -draw_mouse 1` and the same screen with `-draw_mouse 0`, subtracted:
#     what is left is the cursor itself.
#   * that difference is counted in eight directions from the hotspot. A crosshair has ink on
#     BOTH sides of it in BOTH axes; an arrow has none up or left of its tip.
#
# Run it directly (probes hold the exclusive lane; one at a time):
#   scripts/gui/probe_brush_cursor.sh
# Exits 0 with "=== probe_brush_cursor: OK ===", 96 when the fixture is not reachable, 97
# when there is no display to drive (the wrapper's 77 passes through when this machine
# has no render device).
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

source "$SCRIPT_DIR/_lib.sh" "$@"

# THE WHOLE PROBE RUNS INSIDE THE PRIVATE DISPLAY. Its subject IS the X pointer, so
# every picture is of the server's own screen and the display has to be this process
# tree's, not a wrapper's around one command: headless_x (tests/support/headless-x.sh,
# Xwayland over a headless sway with the device asserted) re-enters this script with
# AE_HEADLESS_X_DISPLAY set.
if [ -z "${AE_HEADLESS_X_DISPLAY:-}" ]; then
    headless_x bash "$0" "$@"
    exit $?
fi

# A SESSION BUS OF OUR OWN, BECAUSE THE PROBE ADDRESSES WIDGETS BY NAME. `ae` speaks
# AT-SPI, whose bus (`/run/user/<uid>/at-spi/bus_0`) is not up in a session without a
# screen reader (measured: the directory was empty and pyatspi died with "Couldn't
# connect to accessibility bus"). dbus-run-session gives this run its own, and
# _lib.sh's QT_LINUX_ACCESSIBILITY_ALWAYS_ON makes the application publish the tree
# without a screen reader present.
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

# THE FIXTURE IS NAMED, NOT INHERITED. The canvas has to be up and addressable for the
# pointer to be over it; pagedoll is the project this tree's probes size their gestures
# against. An explicit argument or AE_PROJECT still wins.
PAGEDOLL_FIXTURE="$HOME/Downloads/ANIE/pagedoll.anie"
if [ -z "${1:-}" ] && [ -z "${AE_PROJECT:-}" ] && [ -f "$PAGEDOLL_FIXTURE" ]; then
    PROJ="$PAGEDOLL_FIXTURE"
fi

SHOTDIR="$SHOTS/cursor"
mkdir -p "$SHOTDIR"
rm -f "$SHOTDIR"/*.png
export SHOTDIR

# NO WINDOW MANAGER, ON PURPOSE: openbox binds Alt+right-drag to resize its window,
# which is exactly the gesture under test - and every widget here is addressed by name or
# by a measured rectangle, so nothing needs a WM.
APP_PID=""
cleanup() {
    [ -n "$APP_PID" ] && kill "$APP_PID" 2>/dev/null
    return 0
}
trap cleanup EXIT

# A screenshot of the whole screen. `import -window root` is the app's own pixels; the
# POINTER is not in it, which is why the pointer cases use ffmpeg below.
shot() { import -window root "$1"; }

# The screen with and without the X cursor drawn, so their difference is the cursor.
pointer_shot() { # pointer_shot <prefix>
    ffmpeg -hide_banner -loglevel error -f x11grab -video_size 1440x900 \
        -draw_mouse 1 -i "$DISPLAY+0,0" -frames:v 1 "$1-with.png" || return 1
    ffmpeg -hide_banner -loglevel error -f x11grab -video_size 1440x900 \
        -draw_mouse 0 -i "$DISPLAY+0,0" -frames:v 1 "$1-without.png" || return 1
    return 0
}

# a crop, as a raw RGB file for ae_pix.py
raw_of() { # raw_of <png> <w> <h> <x> <y> <raw>
    magick "$1" -crop "${2}x${3}+${4}+${5}" +repage -depth 8 "rgb:$6" 2>/dev/null
}

cd "$ROOT" || exit 1
"$APP" "$PROJ" >/tmp/probe_brush_cursor.log 2>&1 &
APP_PID=$!
export AE_UI_PID=$APP_PID
trap cleanup EXIT

wait_ready 180 || { echo "FAIL  the application never published its window" >&2; exit 96; }
eval "$(xwininfo -root -tree 2>/dev/null | awk '
    /[0-9]+x[0-9]+[+-]/ {
        g = ""
        for (i = 1; i <= NF; ++i) if ($i ~ /^[0-9]+x[0-9]+[+-]/) g = $i
        split(g, a, "x"); w = a[1] + 0; h = a[2]; sub(/[+-].*/, "", h); h += 0
        if (w * h > best) { best = w * h; b = $1 }
    }
    END { print "WIN=" b }')"
[ -n "${WIN:-}" ] || { echo "FAIL  no application window" >&2; exit 96; }
eval "$(xdotool getwindowgeometry --shell "$WIN")"

# ---- the canvas's own rectangle -------------------------------------------
# The curve is drawn wherever the pointer is, so the two cases below only need a point
# inside the viewport - but a percentage of the window is a guess (the docks have moved
# once already), and the viewport is named for exactly this.
CANVAS_BOX=$(ae extents "Canvas" 2>/dev/null) || CANVAS_BOX=""
if [ -z "$CANVAS_BOX" ]; then
    echo "FAIL  the viewport is not addressable as 'Canvas'" >&2
    exit 96
fi
read -r VX VY VW VH <<< "$CANVAS_BOX"
echo "canvas: ${VW}x${VH}+${VX}+${VY}"
A_X=$((VX + VW * 45 / 100)); A_Y=$((VY + VH * 45 / 100))

# One pointer position, ONE event: xdotool sends nothing when the pointer is already
# there, and a stale hover frame would be compared against a fresh one.
park() { # park <x> <y>
    xdotool mousemove --sync $(($1 + 3)) $(($2 + 3))
    xdotool mousemove --sync "$1" "$2"
    sleep 0.5
}

# ---- the pointer: a crosshair over the canvas, the arrow over a dock ----
# THE PAN TOOL IS THE ONE EXCEPTION AND IT MUST NOT BE THE STATE UNDER TEST: its own name
# is "Pan tool" and the hand is what the pointer does there (the application opens with
# it). Every other tool's canvas pointer is the crosshair, so the tool is switched to the
# Transform editor - which needs no target to have its cursor.
ae_activate "Transform" "the Transform tool is reachable (it keeps no target either)" || exit 96
sleep 1
park "$A_X" "$A_Y"
pointer_shot "$SHOTDIR/pointer_canvas"
raw_of "$SHOTDIR/pointer_canvas-with.png" 40 40 $((A_X - 20)) $((A_Y - 20)) "$SHOTDIR/pointer_canvas_with.raw"
raw_of "$SHOTDIR/pointer_canvas-without.png" 40 40 $((A_X - 20)) $((A_Y - 20)) "$SHOTDIR/pointer_canvas_without.raw"
read -r L Rr U D UL UR DL DR PCANVAS <<< "$(python3 "$ROOT/scripts/gui/ae_pix.py" mark \
    "$SHOTDIR/pointer_canvas_with.raw" "$SHOTDIR/pointer_canvas_without.raw" 40 40 20 20 40 9)"
echo "pointer over the canvas: left=$L right=$Rr up=$U down=$D ul=$UL ur=$UR dl=$DL dr=$DR total=$PCANVAS"

# A row of the timeline dock: outside the canvas, so the application's own cursor is the
# platform's again.
park "$((X + WIDTH / 2))" "$((Y + HEIGHT - 60))"
pointer_shot "$SHOTDIR/pointer_dock"
raw_of "$SHOTDIR/pointer_dock-with.png" 40 40 $((X + WIDTH / 2 - 20)) $((Y + HEIGHT - 60 - 20)) "$SHOTDIR/pointer_dock_with.raw"
raw_of "$SHOTDIR/pointer_dock-without.png" 40 40 $((X + WIDTH / 2 - 20)) $((Y + HEIGHT - 60 - 20)) "$SHOTDIR/pointer_dock_without.raw"
read -r L2 R2 U2 D2 UL2 UR2 DL2 DR2 PDOCK <<< "$(python3 "$ROOT/scripts/gui/ae_pix.py" mark \
    "$SHOTDIR/pointer_dock_with.raw" "$SHOTDIR/pointer_dock_without.raw" 40 40 20 20 40 9)"
echo "pointer over the dock: left=$L2 right=$R2 up=$U2 down=$D2 ul=$UL2 ur=$UR2 dl=$DL2 dr=$DR2 total=$PDOCK"

check "$([ "$PCANVAS" -ge 6 ] && echo 0 || echo 1)" \
    "the pointer is drawn over the canvas ($PCANVAS px)"
check "$([ "$L" -ge 1 ] && [ "$Rr" -ge 1 ] && [ "$U" -ge 1 ] && [ "$D" -ge 1 ] && echo 0 || echo 1)" \
    "OVER THE CANVAS THE POINTER IS A CROSSHAIR: ink both sides of the hotspot, both axes (l=$L r=$Rr u=$U d=$D)"
check "$([ "$PDOCK" -ge 6 ] && echo 0 || echo 1)" \
    "the pointer is drawn over the dock ($PDOCK px)"
check "$([ "$L2" -eq 0 ] && [ "$U2" -eq 0 ] && echo 0 || echo 1)" \
    "over a dock the pointer is the platform's arrow again (no ink left/up: l=$L2 u=$U2)"

summary probe_brush_cursor

# AN EXPLICIT EXIT, because this probe starts its own session bus (dbus-run-session waits
# for the processes in it) instead of being wrapped by one command: without it the shell
# stays alive on the memory-cap watcher `wait_ready` started. Measured: the run printed its
# OK line and had to be killed by the caller's timeout.
if [ "$FAILURES" -eq 0 ]; then
    exit 0
fi
exit 1
