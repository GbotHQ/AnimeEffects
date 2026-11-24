#!/bin/bash
# THE CARD'S HEIGHT PER PAGE.
#
# The result page used to sit inside the same 520px card as the settings form,
# with its three lines floating in the middle of the empty body. The window now
# sizes the PAGES THAT ARE A STATEMENT (progress, result) to their content and
# restores the user's own size on the pages they work in.
#
# The gate is geometric and external: window heights from xdotool, and the Done
# button's own accessible rectangle against the card's bottom edge (an airy page
# is a large gap below the last control). A per-page height request that only
# resized the scene, or a stale window size, fails it.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUTDIR="$AE_PROBE_DIR"
rm -f "$OUTDIR"/heights_probe.mp4 /tmp/h_*.txt

# The app keys per-project settings by Project::fileName(), which for a file
# opened from an absolute path here is that path WITHOUT the leading slash
# (QSettings writes it as an unescaped group). Seed both spellings so the probe
# is independent of how the project was located.
PROJ_KEY="${PROJ#/}"
mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
export_last_dir=$OUTDIR
export_last_name=heights_probe.mp4
export_overwrite=replace
export_inputs/untitled/ranges=[[0,40]]
export_inputs/$PROJ/ranges=[[0,40]]
INI

geom() { # geom <shell-file>
    local id
    id=$(xdotool search --onlyvisible --name "^Export$" | tail -1)
    [ -n "$id" ] || return 1
    xdotool getwindowgeometry --shell "$id" > "$1" 2>/dev/null
}
export -f geom

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_heights_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  sleep 0.8
  geom /tmp/h_dest.txt

  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.2
  geom /tmp/h_settings.txt
  xdotool mousemove 700 600; sleep 0.3
  import -window root '"$SHOTS"'/heights_01_settings.png

  ae_activate "Export" "the export starts" "button"
  for i in $(seq 1 120); do
    ae text > /tmp/h_done_stage.txt 2>/dev/null
    grep -qE "Export complete|Export failed" /tmp/h_done_stage.txt && break
    sleep 0.5
  done
  sleep 0.8
  geom /tmp/h_result.txt
  ae extents "Done" "button" > /tmp/h_done.txt 2>/dev/null
  ae extents "Show details" > /tmp/h_last.txt 2>/dev/null
  xdotool mousemove 700 600; sleep 0.3
  import -window root '"$SHOTS"'/heights_03_result.png

  # Export again returns to the form, which must get the working height back.
  ae_activate "Export again" "Export again returns to the settings page" "button"
  sleep 1.2
  geom /tmp/h_again.txt
  ae_activate "Close" "the settings page closes the window" "button" || \
    xdotool key --window "$(xdotool search --onlyvisible --name "^Export$" | tail -1)" Escape
  sleep 0.8
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -6

H_DEST=0; H_SET=0; H_RES=0; H_AGAIN=0; RES_Y=0
unset HEIGHT Y X WIDTH
. /tmp/h_dest.txt 2>/dev/null; H_DEST=${HEIGHT:-0}
unset HEIGHT Y X WIDTH
. /tmp/h_settings.txt 2>/dev/null; H_SET=${HEIGHT:-0}
unset HEIGHT Y X WIDTH
. /tmp/h_result.txt 2>/dev/null; H_RES=${HEIGHT:-0}; RES_Y=${Y:-0}
unset HEIGHT Y X WIDTH
. /tmp/h_again.txt 2>/dev/null; H_AGAIN=${HEIGHT:-0}
read -r DONE_X DONE_Y DONE_W DONE_H < /tmp/h_done.txt 2>/dev/null || true
LAST_H=0
if [ -s /tmp/h_last.txt ]; then
    read -r LAST_X LAST_Y LAST_W LAST_H < /tmp/h_last.txt 2>/dev/null || true
fi
if [ "${LAST_H:-0}" -le 0 ]; then
    # No disclosure (a page with no log): the button row is the last content.
    LAST_Y=$DONE_Y
    LAST_H=$DONE_H
fi

[ "$H_DEST" = "$H_SET" ]
check $? "the settings page keeps the user's window height ($H_DEST -> $H_SET)"
[ "$H_RES" -gt 0 ] && [ "$H_RES" -lt "$H_SET" ]
check $? "the result page is smaller than the settings page ($H_RES vs $H_SET)"
[ "$H_RES" -ge 320 ]
check $? "and still tall enough for its content ($H_RES)"

# The page's LAST control must sit near the CARD's bottom (the card is the
# window minus the 24px shadow margin): a large gap is the airy page this gate
# exists for. The last control is the log disclosure under the buttons.
CARD_BOTTOM=$((RES_Y + H_RES - 24))
GAP=$((CARD_BOTTOM - (LAST_Y + LAST_H)))
echo "    result ${H_RES}px, card bottom $CARD_BOTTOM, last control bottom $((LAST_Y + LAST_H)), gap ${GAP}px"
[ "${LAST_H:-0}" -gt 0 ] && [ "$GAP" -ge 8 ] && [ "$GAP" -le 70 ]
check $? "the result content ends at the card's bottom (gap ${GAP}px)"

[ "$H_AGAIN" = "$H_SET" ]
check $? "Export again restores the settings height ($H_AGAIN vs $H_SET)"

summary probe_export_heights
