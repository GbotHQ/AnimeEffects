#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# THE ASK POLICY, LIVE: a name that already exists is stated on the settings page
# before Export is pressed, Export opens the window's own confirmation (not a
# modal behind a modal), "Keep both" writes a numbered file and leaves the
# existing file BYTE-FOR-BYTE untouched, and the result page names the new file.
# This is the review's "a collision must never be a silent rename" made visible.
#
# The pre-existing file is deliberately not a video: if the export touched it,
# its contents would change and the probe says so.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUT="$AE_PROBE_DIR"
KEEP="$OUT/collide.mp4"
NEW="$OUT/collide (2).mp4"
rm -f "$KEEP" "$NEW" /tmp/ow_settings.txt /tmp/ow_confirm.txt /tmp/ow_result.txt
printf 'OLD' > "$KEEP"

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
export_last_dir=$OUT
export_last_name=collide.mp4
export_inputs/untitled/ranges=[[0,0]]
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_overwrite_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.5
  ae text > /tmp/ow_settings.txt
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/ow_01_settings.png

  # Export must not start: the Ask policy has a question to settle first.
  ae_activate "Export" "the Export action asks before replacing" "button"
  sleep 1
  ae_report /tmp/ow_confirm.txt "Replace the existing export?" "Keep both" "Replace"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/ow_02_confirm.png

  ae_activate "Keep both" "Keep both starts the numbered export" "button"
  ae wait "Export complete" >/dev/null 2>&1 || true
  ae text > /tmp/ow_result.txt
  ae_report /tmp/ow_result_report.txt "Export complete" "Done"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/ow_03_result.png
  ae_activate "Done" "the result page closes"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

grep -q "already exists" /tmp/ow_settings.txt
check $? "the settings page states the collision before Export"
grep -q "asked before it is replaced" /tmp/ow_settings.txt
check $? "and states what the Ask policy will do"
assert_showing /tmp/ow_confirm.txt "Replace the existing export?" "the confirmation is the window's own question"
assert_showing /tmp/ow_confirm.txt "Keep both" "with the safe answer offered"
assert_showing /tmp/ow_confirm.txt "Replace" "and the destructive one named"
assert_showing /tmp/ow_result_report.txt "Export complete" "the export reaches its result page"
assert_rendered "$SHOTS/ow_01_settings.png" "the settings page"
assert_rendered "$SHOTS/ow_02_confirm.png" "the confirmation"
assert_rendered "$SHOTS/ow_03_result.png" "the result page"

if [ "$(cat "$KEEP" 2>/dev/null)" = "OLD" ]; then
    check 0 "the existing file is untouched, byte for byte"
else
    check 1 "the existing file is untouched, byte for byte (got: $(cat "$KEEP" 2>/dev/null))"
fi
if [ -f "$NEW" ] && file "$NEW" | grep -q "ISO Media"; then
    check 0 "the new file is a real MP4 beside it ('collide (2).mp4')"
else
    check 1 "the new file is a real MP4 beside it (got: $(ls "$OUT" | tr '\n' ' '))"
fi
grep -q "collide (2).mp4" /tmp/ow_result.txt
check $? "the result page names the numbered file it wrote"

summary probe_overwrite
