#!/bin/bash
# A LIVE free-form-deformation stroke, the way a hand makes one.
#
# The reported crash was "FFD crashes on ffd_task.cpp" with no stack, so the only
# honest way to try to reproduce it is the sequence that reaches the task: select a
# subtree, take the deform tool, drag the canvas, and undo/redo the result. The
# headless `tests/ffd_selection` gate drives the same editor through the Driver; this
# probe differs where a crash report lives - real pointer samples, the blended frame
# loop, the panel's own param path, and the BLUR texture (the pencil's smoothing
# builds a connection texture; it is the part of Task that only runs with blur > 0).
#
# A pass means: the tool and its modes are reachable, a drag visibly deforms, one
# undo restores the canvas pixel-exactly, redo reapplies it pixel-exactly, ten more
# drags with blur on leave the process alive, and undoing those returns the canvas
# to the starting state. A crash fails at the step that died, with the app log tail.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"

# THE FIXTURE IS NAMED, NOT INHERITED. The drag needs a real illustration whose
# torso sits under the canvas centre; `pagedoll.anie` is the one this tree sizes
# its probes against. An explicit argument or AE_PROJECT still wins.
PAGEDOLL_FIXTURE="$HOME/Downloads/ANIE/pagedoll.anie"
if [ -z "${1:-}" ] && [ -z "${AE_PROJECT:-}" ] && [ -f "$PAGEDOLL_FIXTURE" ]; then
    PROJ="$PAGEDOLL_FIXTURE"
fi

WORK="$AE_PROBE_DIR/ffd_stroke.anie"
cp "$PROJ" "$WORK"
SHOTDIR="$SHOTS/ffd"
mkdir -p "$SHOTDIR"
rm -f "$SHOTDIR"/f_*.png
export SHOTDIR WORK

headless_x bash -c '
  set -u
  cd "$AE_PROBE_DIR"
  "$APP" "$WORK" >/tmp/probe_ffd.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  trap "kill $app 2>/dev/null" EXIT
  wait_ready 180 || { echo "no main window" >&2; exit 1; }
  W=$(xwininfo -root -tree 2>/dev/null | grep -m1 "1440x900+0+0" | awk "{print \$1}")
  xdotool windowactivate --sync "$W" 2>/dev/null
  sleep 1
  ae_guard_display
  eval "$(xdotool getwindowgeometry --shell "$W")"

  # THE POINTER IS PARKED ON ONE CANVAS POINT BEFORE EVERY CAPTURE. The FFD brush
  # draws its own ring at the last hover, and that ring is not part of the document:
  # a capture taken with the ring at the drag end against one with it elsewhere
  # differs by exactly the ring (measured 2026-11-23: 869 px on a byte-identical
  # document). One fixed point makes the transient hint the same in every frame.
  CX=$((X + WIDTH * 45 / 100))
  CY=$((Y + HEIGHT * 45 / 100))
  # The wiggle guarantees a MOTION event: an undo recreates the mode with the cursor
  # at its own default, and xdotool sends nothing when the pointer is already parked.
  shot() {
    xdotool mousemove --sync $((CX + 2)) $((CY + 2))
    xdotool mousemove --sync "$CX" "$CY"
    sleep 0.4
    import -window root "$1"
  }
  # The canvas, without the bottom dock or the right inspector: 620x500 from the
  # window origin down to the timeline dock top. The FFD mesh lines live inside it.
  crop() { magick "$1" -crop 620x500+$((X + 280))+$((Y + 40)) +repage "$2"; }
  alive() { kill -0 "$app" 2>/dev/null; }
  stroke() { # stroke <x0> <y0> <x1> <y1>
    local x0=$1 y0=$2 x1=$3 y1=$4 i
    xdotool mousemove --sync "$x0" "$y0"
    xdotool mousedown 1
    for i in $(seq 1 40); do
      xdotool mousemove --sync $((x0 + (x1 - x0) * i / 40)) $((y0 + (y1 - y0) * i / 40))
      sleep 0.02
    done
    xdotool mouseup 1
  }

  # wait_ready means the main window is up, not that OUR project is loaded: the
  # bundled sample.psd opens first.
  loaded=0
  for i in $(seq 1 30); do
    if ae extents "Folder 1" "table cell" >/dev/null 2>&1; then loaded=1; break; fi
    sleep 1
  done
  [ "$loaded" = 1 ] || {
    echo "the fixture project never published Folder 1 (is $PROJ the pagedoll rig?)" >&2
    exit 1
  }

  # ---- 1. a subtree, the deform tool, its modes ----------------------------
  # Folder 1 is collapsed: its own row is a table cell, and the branch indicator
  # at the row start expands it. body is then a visible folder; selecting it gives
  # the FFD editor the whole torso as targets, which is what the report describes.
  r=$(ae extents "Folder 1" "table cell" 2>/dev/null) || { echo "Folder 1 has no rect" >&2; exit 1; }
  read -r x y w h <<< "$r"
  xdotool mousemove --sync 10 $((y + h / 2)) click 1
  sleep 1.2
  r=$(ae extents "Hide body" 2>/dev/null) || { echo "body is not reachable after expanding Folder 1" >&2; exit 1; }
  read -r x y w h <<< "$r"
  BODY_Y=$((y + h / 2))
  xdotool mousemove --sync 60 "$BODY_Y" click 1
  sleep 1

  ae_activate "Free-form deformation" "the free-form deformation tool is reachable"
  sleep 1.5
  ae extents "Deform mesh" >/dev/null 2>&1
  check $? "the deform-mesh mode is offered"
  ae extents "Move vertex" >/dev/null 2>&1
  check $? "the move-vertex mode is offered"

  # THE BLUR PATH IS THE ONE THE HEADLESS GATE CANNOT REACH. Blur > 0 makes Task
  # build the connection texture and run the work buffers; if the reported crash
  # needed that state, this is where it shows. The field is the panel own numeric
  # field (accessible name Blur), so the write goes through the model.
  ae set Blur 30 >/dev/null 2>&1
  sleep 0.5
  BLUR=$(ae value Blur 2>/dev/null || true)
  # The field holds a QML real, so the readback is 30.000001192092896, not "30":
  # compare the number, never the formatted string.
  BLUR_OK=$(awk -v v="${BLUR:-nan}" "BEGIN { print (v > 29.99 && v < 30.01) ? 0 : 1 }")
  check "$BLUR_OK" "the pencil blur reads 30 (panel $BLUR)"

  shot "$SHOTDIR/f_00_start.png"
  MEAN=$(magick "$SHOTDIR/f_00_start.png" -format "%[fx:mean]" info: 2>/dev/null || echo 0)
  check "$(awk -v m="$MEAN" "BEGIN { print (m > 0.001) ? 0 : 1 }")" "the canvas before the stroke rendered (mean brightness $MEAN)"

  # THE DOCUMENT IS THE ORACLE for the undo count: one stroke must leave ONE command,
  # so the save after one undo must be byte-identical to the save before the stroke.
  # A split stroke (the release stamp opening a second command) passes a rough pixel
  # check and fails this one.
  save_doc() { # save_doc <path>
    local before after
    before=$(stat -c %.9Y "$WORK")
    xdotool key --clearmodifiers ctrl+s
    sleep 3
    after=$(stat -c %.9Y "$WORK")
    if [ "$after" = "$before" ]; then
      ae_press "File" "the File menu opens for Save" >/dev/null 2>&1
      sleep 0.6
      ae_press "Save" "Save is offered in the File menu" >/dev/null 2>&1
      sleep 3
    fi
    cp "$WORK" "$1"
  }
  save_doc "$SHOTDIR/f_before.anie"
  crop "$SHOTDIR/f_00_start.png" "$SHOTDIR/f_before.png"

  # ---- 2. one stroke deforms, undo and redo are exact ----------------------
  # Centre of the character torso at 45% of the window, set above for the captures.
  stroke $((CX - 100)) $((CY - 60)) $((CX + 100)) $((CY + 60))
  sleep 2
  alive
  check $? "the process is alive after the first deform stroke"
  shot "$SHOTDIR/f_01_stroke.png"
  crop "$SHOTDIR/f_01_stroke.png" "$SHOTDIR/f_stroke.png"
  firstDiff=$(compare -metric AE "$SHOTDIR/f_before.png" "$SHOTDIR/f_stroke.png" null: 2>&1 | awk "{print \$1}")
  check "$(awk -v n="${firstDiff:-0}" "BEGIN { print (n > 100) ? 0 : 1 }")" "the deform stroke changes the canvas (${firstDiff:-?} differing pixels)"

  xdotool key --clearmodifiers ctrl+z
  sleep 2.5
  alive
  check $? "the process is alive after undo"
  shot "$SHOTDIR/f_02_undone.png"
  crop "$SHOTDIR/f_02_undone.png" "$SHOTDIR/f_undone.png"
  undoDiff=$(compare -metric AE "$SHOTDIR/f_before.png" "$SHOTDIR/f_undone.png" null: 2>&1 | awk "{print \$1}")
  check "$([ "${undoDiff:-1}" = "0" ] && echo 0 || echo 1)" "one undo restores the canvas exactly (${undoDiff:-?} differing pixels)"
  save_doc "$SHOTDIR/f_undone.anie"
  cmp -s "$SHOTDIR/f_before.anie" "$SHOTDIR/f_undone.anie"
  check $? "one undo restores the saved document byte-exactly (the stroke was ONE command, keys included)"

  xdotool key --clearmodifiers ctrl+shift+z
  sleep 1.5
  alive
  check $? "the process is alive after redo"
  shot "$SHOTDIR/f_03_redone.png"
  crop "$SHOTDIR/f_03_redone.png" "$SHOTDIR/f_redone.png"
  redoDiff=$(compare -metric AE "$SHOTDIR/f_stroke.png" "$SHOTDIR/f_redone.png" null: 2>&1 | awk "{print \$1}")
  check "$([ "${redoDiff:-1}" = "0" ] && echo 0 || echo 1)" "redo reapplies the stroke exactly (${redoDiff:-?} differing pixels)"

  # ---- 3. ten more strokes, then ten undos ---------------------------------
  # The crash reports come from hands, not from one scripted line: repeated
  # strokes keep the task, the frame blending and the undo stack busy together.
  for i in $(seq 1 10); do
    stroke $((CX - 120 + i * 12)) $((CY - 70 + i * 9)) $((CX + 90 - i * 6)) $((CY + 50 - i * 4))
    sleep 0.4
  done
  sleep 2
  alive
  check $? "the process survives ten deform strokes"
  shot "$SHOTDIR/f_04_ten.png"
  crop "$SHOTDIR/f_04_ten.png" "$SHOTDIR/f_ten.png"
  tenDiff=$(compare -metric AE "$SHOTDIR/f_redone.png" "$SHOTDIR/f_ten.png" null: 2>&1 | awk "{print \$1}")
  check "$(awk -v n="${tenDiff:-0}" "BEGIN { print (n > 100) ? 0 : 1 }")" "ten strokes keep deforming (${tenDiff:-?} differing pixels)"

  for i in $(seq 1 10); do
    xdotool key --clearmodifiers ctrl+z
    sleep 0.35
  done
  sleep 1.5
  alive
  check $? "the process is alive after ten undos"
  shot "$SHOTDIR/f_05_undone_all.png"
  crop "$SHOTDIR/f_05_undone_all.png" "$SHOTDIR/f_undone_all.png"
  allDiff=$(compare -metric AE "$SHOTDIR/f_redone.png" "$SHOTDIR/f_undone_all.png" null: 2>&1 | awk "{print \$1}")
  check "$([ "${allDiff:-1}" = "0" ] && echo 0 || echo 1)" "ten undos return the canvas to the redone state exactly (${allDiff:-?} differing pixels)"

  # ---- 4. the eraser: the same brush with the other sign -------------------
  # The eraser is the same ffd::BrushMode and therefore the same release/command
  # rule; a split command there would show as a partial undo on the canvas.
  ae_activate "Erase deformations" "the erase mode is reachable"
  sleep 1.5
  shot "$SHOTDIR/f_06_erase_start.png"
  crop "$SHOTDIR/f_06_erase_start.png" "$SHOTDIR/f_erase_before.png"
  stroke $((CX - 80)) $((CY - 40)) $((CX + 80)) $((CY + 40))
  sleep 2
  alive
  check $? "the process is alive after an erase stroke"
  shot "$SHOTDIR/f_07_erased.png"
  crop "$SHOTDIR/f_07_erased.png" "$SHOTDIR/f_erase_after.png"
  eraseDiff=$(compare -metric AE "$SHOTDIR/f_erase_before.png" "$SHOTDIR/f_erase_after.png" null: 2>&1 | awk "{print \$1}")
  check "$(awk -v n="${eraseDiff:-0}" "BEGIN { print (n > 100) ? 0 : 1 }")" "the erase stroke changes the canvas (${eraseDiff:-?} differing pixels)"

  xdotool key --clearmodifiers ctrl+z
  sleep 2.5
  alive
  check $? "the process is alive after undoing the erase stroke"
  shot "$SHOTDIR/f_08_erase_undone.png"
  crop "$SHOTDIR/f_08_erase_undone.png" "$SHOTDIR/f_erase_undone.png"
  eraseUndo=$(compare -metric AE "$SHOTDIR/f_erase_before.png" "$SHOTDIR/f_erase_undone.png" null: 2>&1 | awk "{print \$1}")
  check "$([ "${eraseUndo:-1}" = "0" ] && echo 0 || echo 1)" "one undo restores the erase stroke exactly (${eraseUndo:-?} differing pixels)"

  # ---- 5. Smooth deformations: Strength row, live stroke, exact undo --------
  # The standalone smooth brush relaxes the existing deformation field. Its shared
  # Flow control is labelled Strength in this mode; the live path exercises the
  # smoothing-only task (no deformer pass) and the same one-command stroke rule.
  ae_activate "Smooth deformations" "the smooth-deformations mode is reachable"
  sleep 1.5
  ae set Strength 80 >/dev/null 2>&1
  sleep 0.5
  STRENGTH=$(ae value Strength 2>/dev/null || true)
  check "$(awk -v v="${STRENGTH:-nan}" "BEGIN { print (v > 79.9 && v < 80.1) ? 0 : 1 }")" "the smooth strength reads 80 (panel ${STRENGTH})"
  shot "$SHOTDIR/f_09_smooth_start.png"
  crop "$SHOTDIR/f_09_smooth_start.png" "$SHOTDIR/f_smooth_before.png"
  stroke $((CX - 90)) $((CY - 50)) $((CX + 90)) $((CY + 50))
  sleep 2
  alive
  check $? "the process is alive after a smooth stroke"
  shot "$SHOTDIR/f_10_smoothed.png"
  crop "$SHOTDIR/f_10_smoothed.png" "$SHOTDIR/f_smooth_after.png"
  smoothDiff=$(compare -metric AE "$SHOTDIR/f_smooth_before.png" "$SHOTDIR/f_smooth_after.png" null: 2>&1 | awk "{print \$1}")
  check "$(awk -v n="${smoothDiff:-0}" "BEGIN { print (n > 100) ? 0 : 1 }")" "the smooth stroke changes the canvas (${smoothDiff:-?} differing pixels)"

  xdotool key --clearmodifiers ctrl+z
  sleep 2.5
  alive
  check $? "the process is alive after undoing the smooth stroke"
  shot "$SHOTDIR/f_11_smooth_undone.png"
  crop "$SHOTDIR/f_11_smooth_undone.png" "$SHOTDIR/f_smooth_undone.png"
  smoothUndo=$(compare -metric AE "$SHOTDIR/f_smooth_before.png" "$SHOTDIR/f_smooth_undone.png" null: 2>&1 | awk "{print \$1}")
  check "$([ "${smoothUndo:-1}" = "0" ] && echo 0 || echo 1)" "one undo restores the smooth stroke exactly (${smoothUndo:-?} differing pixels)"

  if ! alive; then
    echo "--- the application died; its last lines:" >&2
    tail -25 /tmp/probe_ffd.log >&2
  fi
'
summary probe_ffd_stroke
