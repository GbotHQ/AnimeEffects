#!/bin/bash
# DRAGGING A WAITING QUEUE ROW.
#
# The up/down buttons are the precise and keyboard path; a drag is the pointer's
# direct one (Media Encoder/Resolve). Two jobs with different names wait behind
# a paused queue; dragging the lower one's grip above the other must swap them,
# and the running row must stay first.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUTDIR="$AE_PROBE_DIR"
rm -f "$OUTDIR"/drag_*.mp4
mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
export_last_dir=$OUTDIR
export_last_name=drag_a.mp4
export_overwrite=replace
export_inputs/untitled/ranges=[[0,2]]
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_queue_drag_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null
  open_export_dialog || true
  require_export_flow
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.2

  ae_activate "Add to queue" "the first job is queued" "button"
  sleep 0.8
  ae_activate "Pause" "the queue is paused" "button"
  sleep 0.5
  ae_activate "Settings" "the form is back" "button"
  sleep 1
  ae set "File name" "drag_b" >/dev/null
  sleep 0.4
  ae_activate "Add to queue" "the second job is queued" "button"
  sleep 0.8
  ae_activate "Settings" "the form is back again" "button"
  sleep 1
  ae set "File name" "drag_c" >/dev/null
  sleep 0.4
  ae_activate "Add to queue" "the third job is queued" "button"
  sleep 1

  ae_report /tmp/drag_rows.txt "drag_b.mp4 (Video)" "drag_c.mp4 (Video)" "Pause"
  read -r XB YB WB HB < <(ae extents "drag_b.mp4 (Video)")
  read -r XC YC WC HC < <(ae extents "drag_c.mp4 (Video)")
  echo "b=$XB,$YB c=$XC,$YC" > /tmp/drag_extents.txt
  # The grip sits at the row left; the label starts after it (26px in), so 12px
  # left of the label is inside the 14px handle.
  ae_drag $((XC - 12)) $((YC + 4)) 0 $((YB - YC)) 10
  sleep 1
  ae_report /tmp/drag_after.txt "drag_b.mp4 (Video)" "drag_c.mp4 (Video)"
  read -r XB2 YB2 WB2 HB2 < <(ae extents "drag_b.mp4 (Video)")
  read -r XC2 YC2 WC2 HC2 < <(ae extents "drag_c.mp4 (Video)")
  echo "b=$YB2 c=$YC2" > /tmp/drag_after_extents.txt
  xdotool mousemove 700 600; sleep 0.4
  import -window root '"$SHOTS"'/queue_06_dragged.png

  # Leave through the close question (the paused jobs are unfinished).
  ae_activate "Close" "the window asks before stopping the queue" "button" || true
  sleep 0.6
  ae_activate "Stop and close" "the queue is stopped and the window closes" "button" || true
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -6

assert_showing /tmp/drag_rows.txt "drag_b.mp4 (Video)" "the second job is in the queue"
assert_showing /tmp/drag_rows.txt "drag_c.mp4 (Video)" "the third job is in the queue"
YB=$(awk "{print \$1}" /tmp/drag_after_extents.txt 2>/dev/null | cut -d= -f2)
YC=$(awk "{print \$2}" /tmp/drag_after_extents.txt 2>/dev/null | cut -d= -f2)
[ -n "$YB" ] && [ -n "$YC" ] && [ "$YC" -lt "$YB" ]
check $? "the dragged row moved above the other ($YC < $YB)"
summary probe_queue_drag
