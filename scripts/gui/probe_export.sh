#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# ONE REAL EXPORT, END TO END, THROUGH THE ONE-WINDOW FLOW: File > Export project
# as, the destination page, the settings page that destination dictates, the
# Export button, and the file that lands on disk - then the result page, which is
# where a serious exporter reports what it wrote instead of a status-bar sentence.
#
# The output folder and name are pre-seeded in the probe's SANDBOXED settings, so
# the platform save dialog is not part of this probe (it has its own coverage and
# cannot be addressed by name). The destination is pre-seeded too: it preselects
# the row the probe then activates, so the navigation is a name, not a row number.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUTDIR="$AE_PROBE_DIR"
OUTNAME="probe_export.mp4"
OUT="$OUTDIR/$OUTNAME"
rm -f "$OUT"
rm -f /tmp/exp_page.txt /tmp/exp_settings.txt /tmp/exp_result.txt

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_last_dir=$OUTDIR
export_last_name=$OUTNAME
export_destination=generic.video
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  # The remembered destination is preselected; choosing it turns the page.
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.2
  ae_report /tmp/exp_settings.txt "File name" "Size" "Export"
  ae_activate "Export" "the Export button starts the job" "button"
  sleep 1
  # The progress page is a page of the same window; a short export can pass it in
  # under a second, so what is waited for is the RESULT.
  ae wait "Export complete" >/dev/null 2>&1 || true
  ae_report /tmp/exp_result.txt "Export complete" "Show in folder" "Export again" "Done"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/exp_01_result.png
  ae_activate "Done" "the result page closes the window"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

assert_showing /tmp/exp_settings.txt "File name" "the settings page opens on the remembered destination"
assert_showing /tmp/exp_settings.txt "Export" "with the Export action"
assert_showing /tmp/exp_result.txt "Export complete" "the export reaches its result page"
assert_showing /tmp/exp_result.txt "Show in folder" "the result offers the file's folder"
assert_showing /tmp/exp_result.txt "Export again" "and a repeat through the same engine"
assert_rendered "$SHOTS/exp_01_result.png" "the result page"

if [ -f "$OUT" ]; then
    check 0 "the file was written at the remembered name"
    if file "$OUT" | grep -q "ISO Media"; then
        check 0 "and it is an MP4 (file says ISO Media)"
    else
        check 1 "and it is an MP4 (file says: $(file -b "$OUT"))"
    fi
    dims=$(ffprobe -v error -select_streams v -show_entries stream=width,height -of csv=p=0 "$OUT" 2>/dev/null | head -1)
    if [ -n "$dims" ]; then
        check 0 "and it has a video stream ($dims)"
    else
        check 1 "and it has a video stream (ffprobe found none)"
    fi
else
    check 1 "the file was written at the remembered name (nothing at $OUT)"
fi
summary probe_export
