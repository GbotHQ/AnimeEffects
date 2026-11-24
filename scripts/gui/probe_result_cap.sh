#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# THE RESULT STATES THE SIZE AGAINST THE LIMIT. A user's size cap is set in
# Advanced, one short export fits under it on the first attempt, and the result
# page says so in the same units it reported the file in: "1.5 KB, within your
# 10 KB size cap." A one-attempt fit must not claim "Fitted in N attempts".
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUT="$AE_PROBE_DIR/cap.mp4"
rm -f "$OUT" /tmp/cap_result.txt /tmp/cap_result_report.txt

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
export_last_dir=$AE_PROBE_DIR
export_last_name=cap.mp4
export_overwrite=keepBoth
export_inputs/untitled/ranges=[[0,0]]
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_result_cap_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.5
  ae_activate "Advanced" "Advanced opens"
  sleep 1
  xdotool mousemove 700 500
  xdotool click --repeat 16 --delay 20 5
  sleep 1
  ae set "Size cap (MB)" 0.01
  sleep 1
  ae_activate "Export" "the capped export starts" "button"
  ae wait "Export complete" >/dev/null 2>&1 || true
  ae text > /tmp/cap_result.txt
  ae_report /tmp/cap_result_report.txt "Export complete" "Done"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/cap_01_result.png
  ae_activate "Done" "the result page closes"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

assert_showing /tmp/cap_result_report.txt "Export complete" "the capped export reaches its result"
grep -q "within your" /tmp/cap_result.txt
check $? "the result says the file is within the user's cap"
grep -q "size cap" /tmp/cap_result.txt
check $? "in the words of the cap the user set"
grep -q "Fitted in" /tmp/cap_result.txt
if [ $? -eq 0 ]; then
    check 1 "a one-attempt fit is not reported as a multi-attempt fit"
else
    check 0 "a one-attempt fit is not reported as a multi-attempt fit"
fi
assert_rendered "$SHOTS/cap_01_result.png" "the result page with its cap line"
if [ -f "$OUT" ] && file "$OUT" | grep -q "ISO Media"; then
    check 0 "the capped export wrote a real MP4"
else
    check 1 "the capped export wrote a real MP4 (got: $(ls "$AE_PROBE_DIR" | tr '\n' ' '))"
fi
summary probe_result_cap
