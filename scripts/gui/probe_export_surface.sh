#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# THE BASE/ADVANCED SPLIT, which is the review's D15: the base view describes the
# DELIVERABLE and never names a codec, a container option or a CRF; those are
# Advanced's rows. Custom format is an explicit row at the bottom of the
# destination page, not a hidden fallback, and when it is chosen its Format and
# Codec controls live in Advanced - because the whole mode is advanced.
#
# Run with a project open. No file is written.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

rm -f /tmp/surface_page.txt /tmp/surface_base.txt /tmp/surface_adv.txt /tmp/surface_text.txt

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_surface_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  ae_report /tmp/surface_page.txt "Search destinations" "Most used"
  # The custom row is the last row of the list; scroll it into existence first.
  xdotool mousemove 700 500
  xdotool click --repeat 60 --delay 15 5
  sleep 1.2
  ae_report /tmp/surface_custom.txt "Custom format (advanced)"
  ae_activate "Custom format (advanced)" "the custom format row is chosen" "list item"
  sleep 1.5
  ae_report /tmp/surface_base.txt "File name" "Size" "Quality" "Format" "Codec"
  ae text > /tmp/surface_text.txt
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/surface_01_base.png
  ae_activate "Advanced" "Advanced opens in custom mode"
  sleep 1
  ae_report /tmp/surface_adv.txt "Format" "Codec" "Frame rate" "Width"
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/surface_02_advanced.png
  # The collision-policy row is below the first screenful: scroll the form, then
  # report it. (A control outside the Flickable viewport is not "showing", which
  # is exactly what the accessibility filter refuses to target.)
  xdotool mousemove 700 500
  xdotool click --repeat 16 --delay 20 5
  sleep 1
  ae_report /tmp/surface_policy.txt "If the file exists" "Size cap (MB)"
  import -window root "$SHOTS"/surface_03_policy.png
  # A frameless card has no native close box: the header carries its own, and it
  # must be reachable by name (and therefore by a screen reader).
  ae_report /tmp/surface_close.txt "Close"
  ae_activate "Close" "the header close button closes the window"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

assert_showing /tmp/surface_page.txt "Most used" "the destination page opens on the short block"
assert_showing /tmp/surface_custom.txt "Custom format (advanced)" "with Custom format as an explicit row"
assert_showing /tmp/surface_base.txt "File name" "the custom settings page carries the base rows"
assert_showing /tmp/surface_base.txt "Size" "including Size"
assert_showing /tmp/surface_base.txt "Quality" "and Quality"
# The Advanced body is built when it opens, so the base view has no such
# control in the accessibility tree at all (not merely a hidden one); the
# reports after the disclosure prove it appears.
assert_absent /tmp/surface_base.txt "Format" "D15: the base view offers no Format control"
assert_absent /tmp/surface_base.txt "Codec" "D15: and no Codec control"
assert_showing /tmp/surface_adv.txt "Format" "Advanced holds the Format row"
assert_showing /tmp/surface_adv.txt "Codec" "and the Codec row"
assert_showing /tmp/surface_adv.txt "Frame rate" "and the exact rate"
assert_showing /tmp/surface_adv.txt "Width" "and the exact size"
assert_showing /tmp/surface_policy.txt "If the file exists" "and the collision policy's own row"
assert_showing /tmp/surface_policy.txt "Size cap (MB)" "beside the size cap it belongs to"
assert_showing /tmp/surface_close.txt "Close" "the header offers its own close button"
assert_rendered "$SHOTS/surface_01_base.png" "the custom format's base page"
assert_rendered "$SHOTS/surface_02_advanced.png" "its Advanced section"
assert_rendered "$SHOTS/surface_03_policy.png" "the collision policy's row"
summary probe_export_surface
