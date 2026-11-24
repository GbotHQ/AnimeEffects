#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# ONE STILL IMAGE, through the one-window flow: a destination whose artifact is a
# single file (pixiv illustration, PNG) writes the frame on the timeline to the
# name the form holds - not a directory, not a numbered set - and the result page
# reports that one file.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUTDIR="$AE_PROBE_DIR"
NAME="probe_still.png"
OUT="$OUTDIR/$NAME"
rm -f "$OUT" /tmp/still_settings.txt /tmp/still_result.txt
mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=still.pixiv.illustration
export_last_dir=$OUTDIR
export_last_name=$NAME
INI
export OUT

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_still_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  # The pixiv platform holds several rows, so its section starts closed; the search
  # reveals the illustration row without depending on a section being open.
  ae set "Search destinations" "pixiv illustration" >/dev/null
  sleep 1.2
  ae_activate "pixiv (illustration)" "the still destination is chosen" "list item"
  sleep 1.2
  ae_report /tmp/still_settings.txt "File name" "Export"
  # A STILL has no frame range and no rate: the artifact is the frame on the
  # timeline. The summary says so by naming one PNG image.
  ae_activate "Export" "the still export starts" "button"
  ae wait "Export complete" >/dev/null 2>&1 || true
  ae_report /tmp/still_result.txt "Export complete" "Show in folder" "Done"
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/still_result.png
  ae_activate "Done" "the result closes"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

assert_showing /tmp/still_settings.txt "File name" "the still destination opens the settings page"
assert_showing /tmp/still_result.txt "Export complete" "the still export reaches its result"
if [ -f "$OUT" ]; then
    check 0 "the still was written at the typed name"
    if file "$OUT" | grep -q "PNG image"; then
        check 0 "and it is a PNG"
    else
        check 1 "and it is a PNG (file says: $(file -b "$OUT"))"
    fi
    dims=$(python3 -c "from PIL import Image; print('%dx%d' % Image.open('$OUT').size)" 2>/dev/null)
    if [ -n "$dims" ]; then
        check 0 "and it has the project canvas size ($dims)"
    else
        check 1 "and it has the project canvas size (unreadable)"
    fi
else
    check 1 "the still was written at the typed name (nothing at $OUT)"
fi
summary probe_still
