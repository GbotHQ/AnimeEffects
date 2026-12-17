#!/bin/bash
# THE CANVAS PICK, LIVE (docs/design/ui/visual-selection.md).
#
# The unit gate (tests/scene_picker) proves the picker agrees with the renderer on
# mattes, filters, clip groups and transforms. This probe proves the WIRING the unit
# gate cannot reach: a plain Cursor-tool click on the canvas selects the layer under
# the pixel in the TREE, Ctrl adds/toggles (the rows own rule), a drag pans instead
# of selecting, and an empty click clears.
#
# The fixture (tests/fixtures/visual_select.anie, written by
# `scene_picker --save-pick-fixture`) is a 128x64 canvas with two 64x64 layers side
# by side: "left" at world x 0..64 and "right" at 64..128, no overlap and no keys -
# the positions are unkeyed BASE values, which is also a save/load gate of its own
# (see tests/channel_timeline section 3b). The click points are computed from the
# Canvas widget's own rectangle and the camera fit (min(w/imgW, h/imgH), centred),
# never guessed: a layout change moves the widget and the points follow it.
#
# Exit: 0 all checks passed, 1 a check failed, 2 no fixture/binary, 97 no display.
set -u
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$SCRIPT_DIR/../../tests/fixtures/visual_select.anie"

if [ "$(basename "$PROJ")" != "visual_select.anie" ]; then
    echo "FAIL  the pick probe needs tests/fixtures/visual_select.anie (got $PROJ)"
    exit 2
fi

headless_x bash -c '
  cd "$AE_PROBE_DIR"
  ae_guard_display
  "$APP" "$PROJ" >/tmp/probe_visual_select_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  if ! wait_ready 120; then
      # check, not echo: an early exit from this body is otherwise INVISIBLE to the
      # outer summary, which then reports OK having tested nothing (MEASURED
      # 2026-12-09: the accessibility bus was down, this branch was taken, and the
      # probe printed "=== probe_visual_select: OK ===").
      check 1 "the application never became ready"
      kill -9 "$app" 2>/dev/null
      exit 1
  fi
  sleep 3

  # The canvas widget reports its own screen rectangle (MainWindow names it
  # "Canvas" for exactly this), so the click points are derived, not hardcoded.
  canvas=$(python3 "$AE_UI" extents "Canvas" 2>/dev/null)
  if [ -z "$canvas" ]; then
      check 1 "no Canvas widget on the accessibility bus"
      kill -9 "$app" 2>/dev/null
      exit 1
  fi
  read -r X Y W H <<< "$canvas"
  echo "MEASURED canvas at $X,$Y size ${W}x${H}"

  # Camera fit: scale = min(W/128, H/64), the image centred. The halves centres are
  # 32 world px from the image centre at that scale, and the empty-canvas point is
  # derived from the fitted image rectangle instead of assumed: the picture touches
  # neither the top nor the bottom (or neither side) by construction.
  read -r LX LY RX RY EX EY <<< "$(awk -v x="$X" -v y="$Y" -v w="$W" -v h="$H" "BEGIN {
      s = w / 128 < h / 64 ? w / 128 : h / 64;
      cx = x + w / 2; cy = y + h / 2;
      iw = 128 * s; ih = 64 * s; ox = x + (w - iw) / 2; oy = y + (h - ih) / 2;
      ex = cx; ey = cy;
      if (ih + 20 < h) ey = oy + ih + 10;
      else if (iw + 20 < w) ex = ox + iw + 10;
      printf \"%d %d %d %d %d %d\", cx - 32 * s, cy, cx + 32 * s, cy, ex, ey
  }")"
  echo "MEASURED click points: left $LX,$LY right $RX,$RY empty $EX,$EY"

  selection() {
      # The tree publishes each row twice on the bus (the QQuickWidget and the
      # scene list), so unique them: the SELECTION is a set of names.
      timeout 20 python3 "$AE_UI" selected "table cell" 2>/dev/null | sort -u | tr "\n" " "
  }
  check_selection() { # expected, message
      local got
      got=$(selection)
      if [ "$got" = "$1" ]; then
          check 0 "$2"
      else
          check 1 "$2 (selected: [$got])"
      fi
  }
  shot() { import -window root "$1"; }

  click_at() {
      xdotool mousemove "$1" "$2"
      sleep 0.3
      xdotool click 1
      sleep 1.2
  }
  ctrl_click_at() {
      xdotool mousemove "$1" "$2"
      sleep 0.3
      xdotool keydown ctrl
      xdotool click 1
      xdotool keyup ctrl
      sleep 1.2
  }

  # 1. a plain click on the left drawing selects that layer
  click_at "$LX" "$LY"
  check_selection "left " "a plain canvas click selects the layer under the pixel"
  shot "$SHOTS/visual_select_left.png"

  # 2. Ctrl+click on the right drawing ADDS it; the tree shows both rows selected
  ctrl_click_at "$RX" "$RY"
  check_selection "left right " "Ctrl+click adds the second layer to the selection"
  shot "$SHOTS/visual_select_both.png"

  # 3. Ctrl+click the same layer again TOGGLES it out, leaving the first
  ctrl_click_at "$RX" "$RY"
  check_selection "left " "Ctrl+click on a selected layer toggles it off"

  # 4. a DRAG is a pan, not a pick: the selection must not move (and the press point
  #    is over a layer, so a lost slop rule would show up as a change here)
  ctrl_click_at "$LX" "$LY"   # clear: toggle the remaining layer off
  check_selection "" "Ctrl+click removed the last layer (empty selection)"
  xdotool mousemove "$LX" "$LY"
  sleep 0.3
  xdotool mousedown 1
  i=0
  while [ "$i" -lt 8 ]; do
      xdotool mousemove_relative -- 15 0
      sleep 0.05
      i=$((i + 1))
  done
  xdotool mouseup 1
  sleep 1.2
  check_selection "" "a drag across a layer pans and does not select"

  # 5. a click on the empty canvas clears the selection. The point is derived from
  #    the fitted image rectangle (never the top strip: the floating project tab bar
  #    covers that edge).
  click_at "$RX" "$RY"
  check_selection "right " "a click selects before the clear"
  click_at "$EX" "$EY"
  check_selection "" "a click outside the artwork clears the selection"

  # 6. the same pixel, a different DOCUMENT: the pick follows the tree selection it
  #    writes, and a second plain click on the other half replaces it (no additive
  #    modifier means exactly one row)
  click_at "$LX" "$LY"
  click_at "$RX" "$RY"
  check_selection "right " "a plain click REPLACES the selection, it does not add"

  kill -9 "$app" 2>/dev/null
  wait "$app" 2>/dev/null
  echo "=== probe body done ==="
'

summary "probe_visual_select"
