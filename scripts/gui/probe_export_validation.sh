#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# INLINE VALIDATION (review D18): a correctable field error is a sentence beside
# the field and beside the Export button, never a modal wall of developer text.
# Clearing the name is the smallest correctable error: the Export button refuses,
# the row named "File" carries its message, and nothing is written.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

rm -f /tmp/val_ok.txt /tmp/val_bad.txt

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
export_last_dir=$AE_PROBE_DIR
export_last_name=validation.mp4
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_validation_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.5
  ae_report /tmp/val_ok.txt "File name" "Export"
  ae set "File name" ""
  sleep 1.2
  ae_report /tmp/val_bad.txt "Give the export a name." "Critical errors" "Export Error"
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/validation_01_inline.png
  ae_activate "Cancel" "the window closes"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

assert_showing /tmp/val_ok.txt "File name" "the settings page carries the File row"
assert_showing /tmp/val_bad.txt "Give the export a name." "D18: an empty name is an inline sentence"
assert_absent /tmp/val_bad.txt "Critical errors" "D18: not a modal error wall"
assert_absent /tmp/val_bad.txt "Export Error" "D18: and not a modal dialog"
assert_rendered "$SHOTS/validation_01_inline.png" "the inline validation"
summary probe_export_validation
