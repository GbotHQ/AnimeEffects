#!/bin/bash
# The Advanced codec rows: the rate-control mode, profile, level, keyframe
# interval, colour description and the audio layout, as they sit on the page.
#
# The unit gates prove the values reach the PLAN and the FILE; this probe proves
# the rows exist, are reachable by their names, and that the mode switch changes
# which rows are offered (Quality hides the rate field; Target bitrate hides the
# CRF and asks for a number).
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUTDIR="$AE_PROBE_DIR"
rm -f /tmp/adv_*.txt

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
export_last_dir=$OUTDIR
export_last_name=advanced_probe.mp4
export_overwrite=replace
export_inputs/untitled/ranges=[[0,2]]
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_adv_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.5
  ae_activate "Advanced" "the Advanced section opens"
  sleep 1.0

  # The codec rows are below the base form and the preview; the wheel is how a
  # person reaches them. The report asks by NAME, so a moved row still passes.
  xdotool mousemove 700 500
  xdotool click --repeat 40 --delay 15 5
  sleep 1.2
  ae_report /tmp/adv_rows.txt "Rate control" "Maximum bitrate (kbps)" "Profile" "Level" \
            "Keyframe interval (frames)" "Colour space" "Colour range"
  # The DEFAULT fixture has no audio track, so the audio layout rows are
  # correctly absent; their positive case is in export_form (exportableAudioTracks
  # = 1) and the probe_live_preview project, which has sound.
  ae_report /tmp/adv_audio.txt "Sample rate" "Channels" "Audio bitrate (kbps)"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/adv_01_rows.png

  # Quality mode: the CRF exists, the rate does not.
  ae_report /tmp/adv_quality.txt "CRF" "Bitrate (kbps)" "Maximum bitrate (kbps)"
  xdotool mousemove 700 600; sleep 0.3
  import -window root '"$SHOTS"'/adv_02_quality.png

  # Switch to Target bitrate: the CRF goes, the rate field appears, and Export is
  # refused until the rate is named (an Auto rate would be a quality encode under
  # a bitrate label). The refusal is the footer sentence AND the inline one.
  ae_activate "Rate control" "the Rate control combo opens" "combo box"
  sleep 0.6
  ae_activate "Target bitrate" "Target bitrate is chosen" "list item"
  sleep 1.0
  ae_report /tmp/adv_bitrate.txt "CRF" "Bitrate (kbps)" "Two-pass encode" \
            "Maximum bitrate (kbps)"
  ae text > /tmp/adv_bitrate_text.txt
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/adv_03_bitrate.png

  # A two-pass encode and a profile are reachable from here; the file-level proof
  # is video_encoder_controls / media_exporter_e2e, so the probe only proves the
  # controls answer.
  ae_activate "Profile" "the Profile combo opens" "combo box"
  sleep 0.6
  ae_activate "High" "the High profile is chosen" "list item"
  sleep 0.8
  ae_activate "Colour space" "the Colour space combo opens" "combo box"
  sleep 0.6
  ae_activate "BT.709" "BT.709 is chosen" "list item"
  sleep 0.8
  xdotool mousemove 700 600; sleep 0.3
  import -window root '"$SHOTS"'/adv_04_profile_colour.png

  ae_activate "Cancel" "the window closes" "button" || true
  sleep 0.8
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -8

assert_showing /tmp/adv_rows.txt "Rate control" "the rate-control row is in Advanced"
assert_showing /tmp/adv_rows.txt "Maximum bitrate (kbps)" "the ceiling row"
assert_showing /tmp/adv_rows.txt "Profile" "the profile row"
assert_showing /tmp/adv_rows.txt "Level" "the level row"
assert_showing /tmp/adv_rows.txt "Keyframe interval (frames)" "the keyframe row"
assert_showing /tmp/adv_rows.txt "Colour space" "the colour-space row"
assert_showing /tmp/adv_rows.txt "Colour range" "the colour-range row"
assert_hidden /tmp/adv_audio.txt "Sample rate" \
    "a silent project offers no sample-rate row"
assert_hidden /tmp/adv_audio.txt "Channels" "and no channels row"
assert_hidden /tmp/adv_audio.txt "Audio bitrate (kbps)" "and no audio-bitrate row"
assert_showing /tmp/adv_quality.txt "CRF" "Quality mode offers the CRF"
assert_hidden /tmp/adv_quality.txt "Bitrate (kbps)" "and not the rate"
assert_showing /tmp/adv_quality.txt "Maximum bitrate (kbps)" "and the ceiling"
assert_hidden /tmp/adv_bitrate.txt "CRF" "bitrate mode hides the CRF"
assert_showing /tmp/adv_bitrate.txt "Bitrate (kbps)" "and shows the rate"
assert_showing /tmp/adv_bitrate.txt "Two-pass encode" "with two-pass, once a rate exists"
assert_hidden /tmp/adv_bitrate.txt "Maximum bitrate (kbps)" "and no ceiling beside the rate"
grep -q "Set a target bitrate" /tmp/adv_bitrate_text.txt
check $? "an Auto rate in bitrate mode states what to do"
assert_rendered "$SHOTS/adv_01_rows.png" "the Advanced rows"
assert_rendered "$SHOTS/adv_03_bitrate.png" "the bitrate-mode state"
summary probe_export_advanced
