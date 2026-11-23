#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# THE QUALITY INTENT and the codec's own value: two controls for one decision.
# The intent is the codec's knob seen from further away; the number field under
# Advanced is that same knob named exactly. The shipped rules this probe holds:
#
#   * Advanced starts COLLAPSED, and the codec's own number is inside it: the
#     base view offers the intent, not the encoder's arithmetic.
#   * Naming a number is a fourth answer, not a disabled control: the Quality
#     combo reads "Custom" while the number is in charge (ruled 2026-10-08).
#   * The field's own Reset button hands the decision back to the intent, and the
#     combo reads its bucket again.
#
# The destination is Telegram sticker: VP9, so its knob is CRF and its span is
# the table's 24..52.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

rm -f /tmp/qual_base.txt /tmp/qual_adv.txt /tmp/qual_named.txt /tmp/qual_back.txt \
      /tmp/qual_crf_value.txt

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=telegram.sticker
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_quality_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  ae_activate "Telegram sticker" "the Telegram sticker destination is chosen" "list item"
  sleep 1.5

  # 1. The base view: the intent is offered, the codec number is not.
  ae_report /tmp/qual_base.txt "Quality" "Recommended" "CRF" "Reset to auto"
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/qual_01_base.png

  # 2. Advanced opens the encoder number, on Auto.
  ae_activate "Advanced" "Advanced opens"
  sleep 1
  # The CRF row is below the first screenful (the base rows, the summary and the
  # preview sit above Advanced). Scroll until the field is actually on screen:
  # a clipped QML control reports showing=false, and the reset lives at its edge.
  xdotool mousemove 700 500
  for i in $(seq 1 8); do
    ae_report /tmp/qual_reset_probe.txt "Reset to auto"
    grep -q "showing Reset to auto" /tmp/qual_reset_probe.txt && break
    xdotool click 5; sleep 0.2
  done
  ae_report /tmp/qual_adv.txt "CRF" "Reset to auto"
  ae value "CRF" > /tmp/qual_crf_value.txt
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/qual_02_advanced.png

  # 3. Name the number: the plan carries it and the combo says Custom.
  ae set "CRF" 40
  sleep 1
  ae_report /tmp/qual_named.txt "Custom"
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/qual_03_named.png

  # 4. The field Reset hands the decision back.
  ae_activate "Reset to auto" "the CRF reset is pressed"
  sleep 1
  ae_report /tmp/qual_back.txt "Recommended" "Custom"
  xdotool mousemove 700 600; sleep 0.5
  import -window root "$SHOTS"/qual_04_auto.png
  ae_activate "Cancel" "the window closes on Cancel"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

assert_showing /tmp/qual_base.txt "Quality" "the base view offers the Quality intent"
assert_showing /tmp/qual_base.txt "Recommended" "which opens on the default bucket"
assert_absent /tmp/qual_base.txt "CRF" "the codec's own number is not built until Advanced opens"

assert_showing /tmp/qual_adv.txt "CRF" "opening Advanced offers the codec's own number"
assert_showing /tmp/qual_adv.txt "Reset to auto" "with the field's own Reset"

assert_showing /tmp/qual_named.txt "Custom" "naming the number makes the combo read Custom (established convention)"
assert_showing /tmp/qual_back.txt "Recommended" "and Reset hands the decision back to the intent"
assert_absent /tmp/qual_back.txt "Custom" "so Custom does not outlive the choice that ended it"

assert_rendered "$SHOTS/qual_01_base.png" "the base settings page for a sticker"
assert_rendered "$SHOTS/qual_02_advanced.png" "Advanced with the codec's own number"
assert_rendered "$SHOTS/qual_03_named.png" "the form after the number was named"
assert_rendered "$SHOTS/qual_04_auto.png" "the form once Auto was handed back"
summary probe_quality
