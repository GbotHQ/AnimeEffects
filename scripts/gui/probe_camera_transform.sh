#!/bin/bash
# THE TRANSFORM CACHE, MEASURED.
#
# A camera move must not re-run the skinning pass for a layer whose transform inputs did not
# change (`LayerNode::transformShape` caches on the expansion's rebuild stamp). The app writes one
# line per painted frame to AE_FRAME_STATS (gl::FrameStats); this probe pans and zooms the canvas -
# camera only - and asks how many of the frames THAT caused skipped the pass.
#
# The control is a DOCUMENT change (one frame forward): it must re-run the pass, or the skip above
# would only prove that nothing is ever transformed.
#
#   scripts/gui/probe_camera_transform.sh [project]
#
# Exit: 0 ok, 1 the pass still runs on camera-only frames (or the control did not run it),
#       97 no binary / the app never painted / memory guard fired, and the display
#       wrapper's own 77 when this machine has no render device.
set -u
here=$(cd "$(dirname "$0")" && pwd)
# Debug, like every other probe (`scripts/gui/_lib.sh`); AE_APP overrides.
APP=${AE_APP:-$here/../../build/src/gui/Debug/AnimeEffects}
PROJ=${1:-$HOME/Downloads/test.anie}
OUT=${AE_PROBE_ROOT:-/tmp/ae-probe-transform}
CAP_KB=${AE_MAX_RSS_KB:-4194304}   # a guard, far above this project

[ -x "$APP" ] || { echo "probe: no binary at $APP"; exit 97; }
[ -f "$PROJ" ] || { echo "probe: no project at $PROJ"; exit 97; }

# A PRIVATE HEADLESS DISPLAY, WITH THE DEVICE ASSERTED (TEST-RULES R5). This probe is
# about painted frames and their cost, so it must not run on a software rasteriser:
# tests/support/headless-x.sh puts Xwayland on a private headless sway (DRI3 present),
# runs device_probe before the probe and refuses a llvmpipe/softpipe/swrast renderer.
# It re-enters this script with AE_HEADLESS_X_DISPLAY set.
if [ -z "${AE_HEADLESS_X_DISPLAY:-}" ]; then
    "$here/../../tests/support/headless-x.sh" --size 1440x900 --rootful \
        --device-probe "$here/../../build/tests/Debug/device_probe" -- bash "$0" "$@"
    exit $?
fi

rm -rf "$OUT"; mkdir -p "$OUT"/{config,cache,data}
LOG="$OUT/frames.log"

env QT_QPA_PLATFORM=xcb QT_QPA_PLATFORMTHEME=generic \
    XDG_CONFIG_HOME="$OUT/config" XDG_CACHE_HOME="$OUT/cache" XDG_DATA_HOME="$OUT/data" \
    AE_FRAME_STATS="$LOG" \
    "$APP" "$PROJ" > "$OUT/app.log" 2>&1 &
APID=$!

( while kill -0 "$APID" 2>/dev/null; do
    rss=$(awk '/VmRSS/{print $2}' "/proc/$APID/status" 2>/dev/null)
    if [ -n "${rss:-}" ] && [ "$rss" -gt "$CAP_KB" ]; then
        echo "probe: memory guard killed the app at ${rss}kB"; kill -9 "$APID" 2>/dev/null; break
    fi
    sleep 1
  done ) &

lines() { wc -l "$LOG" 2>/dev/null | awk '{print $1+0}'; }

for i in $(seq 1 120); do
    # THE LARGEST WINDOW NAMED AnimeEffects, never the first. The application owns a 1x1
    # helper and a selection-owner window under the same name; `head -1` took whichever X
    # listed first, so the resize below went to a 1x1 and the probe measured the
    # pre-layout 568x358 viewport (MEASURED 2026-11-20: "viewport 568x358" in its log).
    wid=""; best=0
    for id in $(xwininfo -root -tree 2>/dev/null \
                | grep '"AnimeEffects": ("' | awk '{print $1}'); do
        area=$(xwininfo -id "$id" 2>/dev/null \
               | awk '/Width:/{w=$2} /Height:/{h=$2} END{print (w+0)*(h+0)}')
        if [ "${area:-0}" -gt "$best" ]; then best=$area; wid=$id; fi
    done
    # BREAK ONLY ON A REAL VIEWPORT. The 1x1 helper maps FIRST, so accepting any
    # non-empty id resized the helper and left the probe on the pre-layout 568x358
    # window (MEASURED 2026-11-20). 100x100 is far above the helper and far below any
    # window a user would test.
    [ "$best" -ge 10000 ] && break
    sleep 0.5
done
if [ -z "${wid:-}" ] || [ "${best:-0}" -lt 10000 ]; then
    echo "probe: no usable main window (largest area ${best:-0})"
    kill "$APID" 2>/dev/null; exit 97
fi
xdotool windowsize "$wid" 1440 900 2>/dev/null

# SETTLED: at least two frames and no new line for a second. The load's first paints and a resize
# both rebuild the state, and those are not the camera's.
last=-1; stable=0
for i in $(seq 1 240); do
    n=$(lines)
    if [ "$n" -ge 2 ] && [ "$n" -eq "$last" ]; then stable=$((stable + 1)); else stable=0; fi
    last=$n
    [ "$stable" -ge 2 ] && break
    sleep 0.5
done
BASE=$(lines)
if [ "$BASE" -lt 2 ]; then echo "probe: the app never painted"; kill "$APID" 2>/dev/null; exit 97; fi
echo "probe: settled after $BASE frame(s)"

# A CAMERA-ONLY PAN, aimed at the window's own centre (no window manager sizes it, so a
# guessed coordinate can land outside it and silently do nothing), then a camera-only ZOOM.
# THE SIZE IS APPLIED AFTER THE SETTLE, NOT WHEN THE WINDOW APPEARS: the application adopts its
# own restored geometry once the project it was handed is open, so a resize sent during startup
# was overwritten back to the pre-layout 568x358 (MEASURED 2026-11-20: xwininfo read 1440x900
# right after the resize, and the geometry read after the settle was 568x358 again).
xdotool windowsize "$wid" 1440 900 2>/dev/null
sleep 1
eval "$(xdotool getwindowgeometry --shell "$wid")"
if [ "${WIDTH:-0}" -lt 1000 ] || [ "${HEIGHT:-0}" -lt 700 ]; then
    echo "probe: the main window did not reach the test size (${WIDTH:-?}x${HEIGHT:-?})"
    kill "$APID" 2>/dev/null; exit 97
fi
CX=$((WIDTH / 2)); CY=$((HEIGHT / 2))
echo "probe: viewport ${WIDTH}x${HEIGHT}, panning from $CX,$CY"
xdotool mousemove "$CX" "$CY" mousedown 2
# ONE SAMPLE PER FRAME'S WORTH OF TIME. Ten instant mousemoves are compressed into one or two
# painted frames (MEASURED 2026-11-20: 3 frames for the whole pan+zoom), so the run below had
# nothing to count; a small pause per step makes the pan a real sequence of camera frames.
for i in $(seq 1 10); do xdotool mousemove_relative -- 12 6; sleep 0.15; done
xdotool mouseup 2
sleep 1
for i in 1 2 3; do xdotool click 4; sleep 0.1; done
# WAIT FOR THE GESTURE TO HAVE PAINTED, not a fixed two seconds. A loaded machine (a software
# upload, another job) can paint these frames a second apart, and the run then read three frames
# and failed a threshold of five (MEASURED 2026-11-20: longest run 3, every one of them mesh=0).
# The measurement is the frame lines, so stop when they have arrived.
for i in $(seq 1 240); do
    [ "$(($(lines) - BASE))" -ge 5 ] && break
    sleep 0.25
done

CAM=$(tail -n +$((BASE + 1)) "$LOG")
echo "$CAM" | tail -3
# A STEADY CAMERA IS A RUN OF FRAMES WITH mesh=0. A stray re-skin is reported, not failed: a
# background event (a thumbnail, a pending edit) can legitimately rebuild the state once. Before
# the cache there was no such run at all.
read -r RUN STRAYS <<< "$(echo "$CAM" | awk '
    { m=-1; for (i=1;i<=NF;i++) if ($i ~ /^mesh=/) { split($i,a,"="); m=a[2] }
      if (m==0) { cur++; if (cur>best) best=cur } else { cur=0; if (m>0) bad++ } }
    END { print (best+0), (bad+0) }')"
echo "probe: longest camera-only run without a skinning pass: $RUN frame(s); strays: $STRAYS"

# THE CONTROL: one frame forward is a DOCUMENT change and must re-run the pass.
TWOBASE=$(lines)
xdotool key --clearmodifiers ctrl+Right
sleep 2
MOVED=$(tail -n +$((TWOBASE + 1)) "$LOG" 2>/dev/null | awk '
    { for (i=1;i<=NF;i++) if ($i ~ /^mesh=/) { split($i,a,"="); if (a[2] > 0) c++ } }
    END { print c+0 }')
echo "probe: after one frame step, $MOVED frame(s) re-ran the skinning pass"

kill "$APID" 2>/dev/null
sleep 1


if [ "${RUN:-0}" -lt 5 ]; then
    echo "probe: FAIL - the camera does not get 5 consecutive frames without a skinning pass"
    exit 1
fi
if [ "${MOVED:-0}" -eq 0 ]; then
    echo "probe: FAIL - a frame step did NOT re-run the pass (the skip is too eager)"
    exit 1
fi
echo "probe: ok - the camera skips the pass ($RUN consecutive frames), a frame step re-runs it"
exit 0
