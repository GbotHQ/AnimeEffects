#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# THE REPEAT, which is the whole iteration loop of an animation tool: the same
# sticker gets exported a dozen times while the art is adjusted. "Export again"
# repeats the remembered export - destination, quality, size, range, sound - with
# NO destination page and NO settings page, and the collision policy appends
# " (2)" rather than destroying the previous file.
#
# The one export that enables the repeat writes repeat1.mp4; the repeat writes
# repeat1 (2).mp4 beside it. Both are asserted, and so is the first file being
# untouched - a repeat is not a replace.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUT="$AE_PROBE_DIR"
rm -f "$OUT/repeat1.mp4" "$OUT/repeat1 (2).mp4"
rm -f /tmp/re_page.txt /tmp/re_result.txt /tmp/re_again.txt

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
export_last_dir=$OUT
export_last_name=repeat1.mp4
# The repeat meets its own first file; Keep both is the policy this probe is
# about (it asserts "repeat1 (2).mp4"), and a saved policy keeps the repeat a
# one-click action rather than a question.
export_overwrite=keepBoth
export_inputs/untitled/ranges=[[0,0]]
INI
export OUT

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_reexport_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  # 1. One real export, so the repeat has something to repeat.
  open_export_dialog || true
  require_export_flow
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.2
  ae_activate "Export" "the first export starts" "button"
  ae wait "Export complete" >/dev/null 2>&1 || true
  ae_activate "Done" "the result page closes the window"
  sleep 1
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/re_01_first.png

  # 2. The repeat: File > Export again (New, Open, Open recent, Save, Save as,
  #    Export project as, Quickly export as..., Export again = eight Downs).
  export_menu_entry 8
  # The quick path starts on the next pass of the event loop, so what is asserted
  # is the state AFTER the job: the destination page must never have been shown.
  ae wait "Export complete" >/dev/null 2>&1 || true
  ae_report /tmp/re_result.txt "Search destinations" "Export complete" "Done"
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/re_02_repeat.png
  ae_activate "Done" "the repeat result closes"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

if [ -f "$OUT/repeat1.mp4" ]; then
    check 0 "the first export wrote repeat1.mp4"
else
    check 1 "the first export wrote repeat1.mp4"
fi
if [ -f "$OUT/repeat1 (2).mp4" ]; then
    check 0 "the repeat wrote a second file beside it ('repeat1 (2).mp4')"
else
    check 1 "the repeat wrote a second file beside it (got: $(ls "$OUT" | tr '\n' ' '))"
fi
# The repeat must not re-ask where it is going: the destination page is the
# picker, and its search field is the one name only that page has.
assert_hidden /tmp/re_result.txt "Search destinations" "Export again asks for no destination"
assert_showing /tmp/re_result.txt "Export complete" "the repeat reaches its result page"
assert_rendered "$SHOTS/re_01_first.png" "the first export"
assert_rendered "$SHOTS/re_02_repeat.png" "the repeat's result"
summary probe_reexport
