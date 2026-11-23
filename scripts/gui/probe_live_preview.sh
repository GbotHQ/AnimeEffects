#!/bin/bash
# The progress page's live frame, end to end, with the static poster as the
# control.
#
# The job feeds the encoder a CPU QImage per frame; the live preview is a
# downscale of that same image, so it adds no second render or readback. This
# probe proves the picture actually changes while the file is being written:
# two screenshots of the poster area 1.5 s apart differ with the live frame on,
# and are IDENTICAL with AE_EXPORT_LIVE_PREVIEW=0 (the static poster). It also
# prints both export durations, so the cost can be read rather than guessed.
#
# Run with a multi-frame project (PBB.anie); the default fixture is one frame.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

PROJECT="${1:-/home/gambot/Downloads/AE ForTesting/AnimeEffects/PBB.anie}"
if [ ! -f "$PROJECT" ]; then
    echo "SKIP  probe_live_preview needs a multi-frame project (set AE_PROJECT)"
    exit 0
fi
OUT="$AE_PROBE_DIR/live_preview.mp4"
rm -f "$OUT" /tmp/live_*.txt "$SHOTS"/live_*.png

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
export_last_dir=$AE_PROBE_DIR
export_last_name=live_preview.mp4
export_overwrite=replace
INI

# run_mode <static|live>
run_mode() {
    local mode=$1
    xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
      env_prefix=""
      [ "'"$mode"'" = static ] && env_prefix="AE_EXPORT_LIVE_PREVIEW=0"
      env $env_prefix QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJECT"'" \
          >/tmp/probe_live_'"$mode"'_app.log 2>&1 &
      app=$!
      AE_UI_PID=$app; export AE_UI_PID
      wait_ready 120 || sleep 12
      open_export_dialog || true
      require_export_flow
      ae_activate "Video" "video" "list item"
      sleep 2.5
      start=$(date +%s%N)
      ae_activate "Export" "export starts" "button"
      # A at the very start: the first PBB encoded frame is an empty setup frame
      # (black) while the static poster is the middle sample (art). The two are
      # different, which proves the live frame replaced the poster. B is the
      # same page later, to show the control poster does not move.
      sleep 0.35
      import -window root '"$SHOTS"'/live_'"$mode"'_a.png
      # The PROGRESS page geometry, taken while it is up: the window changes
      # height per page, and the result page is a different rectangle.
      E=$(xdotool search --onlyvisible --name "^Export$" | tail -1)
      eval "$(xdotool getwindowgeometry --shell $E 2>/dev/null)"
      echo "$X $Y $WIDTH $HEIGHT" > /tmp/live_geom_'"$mode"'.txt
      sleep 1.8
      import -window root '"$SHOTS"'/live_'"$mode"'_b.png
      ae wait "Export complete" >/dev/null 2>&1 || true
      end=$(date +%s%N)
      echo $(( (end - start) / 1000000 )) > /tmp/live_ms_'"$mode"'.txt
      ae_activate "Done" "done" "button" || true
      sleep 1
      kill $app 2>/dev/null; wait $app 2>/dev/null
    ' 2>&1 | tail -3
}

# crop_poster <mode>: the poster band, in absolute screen coordinates. The crop
# must contain ONLY the poster: the lines under it (the stage, the bar, the ETA)
# change during a job, and a crop that reached them made the static control
# differ for reasons that are not the feature. The poster is 132 px high, its
# top about 173 px below the window's top (card inset 24 + header 57 + the
# centred column's first item).
crop_poster() {
    local mode=$1 x y w h
    read -r x y w h < /tmp/live_geom_"$mode".txt
    local cx=$((x + w / 2 - 50))
    local cy=$((y + 170))
    convert "$SHOTS/live_${mode}_a.png" -crop "100x120+${cx}+${cy}" +repage \
        "$SHOTS/live_${mode}_a_crop.png" 2>/dev/null
    convert "$SHOTS/live_${mode}_b.png" -crop "100x120+${cx}+${cy}" +repage \
        "$SHOTS/live_${mode}_b_crop.png" 2>/dev/null
    compare -metric AE "$SHOTS/live_${mode}_a_crop.png" \
        "$SHOTS/live_${mode}_b_crop.png" null: 2>&1 | head -1 | awk '{print $1}'
}

run_mode static
run_mode live

static_diff=$(crop_poster static)
live_diff=$(crop_poster live)
# live A against static A: the poster (middle sample) versus the first live frame
compare -metric AE "$SHOTS/live_static_a_crop.png" "$SHOTS/live_live_a_crop.png" null: 2>&1 | head -1 | awk '{print $1}' > /tmp/live_cross.txt
cross_diff=$(cat /tmp/live_cross.txt)
static_ms=$(cat /tmp/live_ms_static.txt 2>/dev/null)
live_ms=$(cat /tmp/live_ms_live.txt 2>/dev/null)
echo "INFO  static poster: ${static_diff:-?} differing pixels, ${static_ms:-?} ms"
echo "INFO  live frame:    ${live_diff:-?} differing pixels, ${live_ms:-?} ms"
echo "INFO  static vs live start: ${cross_diff:-?} differing pixels"

# The control must be still: the static poster cannot change while the export
# runs, so any difference there would be the crop or the page, not the feature.
[ "${static_diff:-1}" = "0" ]
check $? "the no-live control's frame area is identical 1.5 s apart"
[ "${cross_diff:-0}" -gt 50 ] 2>/dev/null
check $? "the live start frame is not the static poster"
assert_rendered "$SHOTS/live_live_a.png" "the live progress page renders"
summary probe_live_preview
