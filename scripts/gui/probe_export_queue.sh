#!/bin/bash
# THE QUEUE INSIDE THE EXPORT WINDOW.
#
# Two exports are added to the queue (the second under the KeepBoth policy, so
# both can write without a question), the window's own Queue page shows them,
# they run ONE AT A TIME through the shared ExportQueue, and the per-row
# actions work: Retry re-runs a finished row in place, Remove forgets it.
#
# The settings are seeded like probe_export's: the destination and the output
# name are preferences, not part of the flow this probe checks.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

OUTDIR="$AE_PROBE_DIR"
rm -f "$OUTDIR"/queue_probe*.mp4
rm -f /tmp/q_settings.txt /tmp/q_queue.txt /tmp/q_queue2.txt /tmp/q_final.txt

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_last_dir=$OUTDIR
export_last_name=queue_probe.mp4
export_destination=generic.video
export_overwrite=keepBoth
export_inputs/untitled/ranges=[[0,2]]
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_queue_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.5
  ae_activate "Add to queue" "Add to queue queues the first export" "button"
  sleep 1
  ae_report /tmp/q_queue.txt "Queue" "queue_probe.mp4 (Video)" "Settings" "Pause"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/queue_01_one.png

  # Pause holds the queue; Resume lets it go again. The rows move on their own,
  # so the state is asserted on the button word, which is the queue state.
  ae_activate "Pause" "the queue is paused" "button"
  sleep 0.4
  ae_report /tmp/q_paused.txt "Resume" "Pause"
  ae_activate "Resume" "the queue resumes" "button"
  sleep 0.4
  ae_report /tmp/q_resumed.txt "Pause"

  # Back to the settings page for a second job; KeepBoth means the same name is
  # legal and the second file lands as "queue_probe (2).mp4".
  ae_activate "Settings" "Settings returns to the form" "button"
  sleep 1
  ae_activate "Add to queue" "a second export is queued" "button"
  sleep 1
  ae_report /tmp/q_queue2.txt "Queue" "queue_probe.mp4 (Video)" "Add to queue"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/queue_02_two.png

  # Both jobs finish; the summary is the state line. The first export takes a
  # few seconds, so wait on the text rather than a fixed sleep.
  for i in $(seq 1 60); do
    ae text > /tmp/q_final.txt
    grep -q "2 finished" /tmp/q_final.txt && break
    sleep 1
  done
  ae_report /tmp/q_final_report.txt "Queue" "Done" "Retry job 1: queue_probe.mp4 (Video)" \
            "Show the output of job 1: queue_probe.mp4 (Video)"
  ls '"$OUTDIR"'/queue_probe*.mp4 2>/dev/null | wc -l > /tmp/q_count_two.txt
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/queue_03_done.png

  # Retry the first finished row: it becomes pending and runs again.
  ae_activate "Retry job 1: queue_probe.mp4 (Video)" "Retry re-runs the first job" "button"
  sleep 1
  ae text > /tmp/q_retry.txt
  for i in $(seq 1 60); do
    ae text > /tmp/q_retry.txt
    grep -q "2 finished" /tmp/q_retry.txt && break
    sleep 1
  done
  grep -q "2 finished" /tmp/q_retry.txt
  check $? "the retried row finishes again (no duplicate row)"
  ls '"$OUTDIR"'/queue_probe*.mp4 2>/dev/null | wc -l > /tmp/q_count_retry.txt
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/queue_04_retry.png

  # Remove the first finished row; one row remains.
  ae_activate "Remove job 1 from the queue: queue_probe.mp4 (Video)" \
              "Remove forgets the finished row" "button"
  sleep 1
  ae text > /tmp/q_remove.txt
  grep -q "1 finished" /tmp/q_remove.txt
  check $? "removing a row leaves the other one"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/queue_05_remove.png

  # A finished queue can still be PAUSED: the pause holds the next job added
  # from the settings page, which is how a person stages work.
  ae_activate "Pause" "the idle queue is paused" "button"
  sleep 0.4
  ae_report /tmp/q_idle_paused.txt "Resume" "Pause"

  # CLOSING WITH UNFINISHED WORK ASKS. The staged job waits under the pause, so
  # the question is deterministic: no race against a one-frame encode.
  ae_activate "Settings" "Settings returns to the form once more" "button"
  sleep 1.2
  ae_activate "Add to queue" "a fourth export joins the queue" "button"
  sleep 0.6
  # A second staged job exercises the PLURAL question (the count comes from the
  # rows, not a hardcoded one).
  ae_activate "Settings" "the form is back for another staged job" "button"
  sleep 1.0
  ae_activate "Add to queue" "a fifth export joins the queue" "button"
  sleep 0.6
  ae text > /tmp/q_waiting.txt
  grep -q "waiting" /tmp/q_waiting.txt
  echo $? > /tmp/q_queued_while_paused.txt
  ls '"$OUTDIR"'/queue_probe*.mp4 2>/dev/null | wc -l > /tmp/q_before_close.txt

  # The first close raises the question; nothing is cancelled and nothing
  # closes until it is answered.
  ae_activate "Close" "the close asks before stopping the queue" "button" || true
  sleep 0.6
  ae_report /tmp/q_close_asked.txt "Stop exporting?" \
            "2 exports have not finished. Closing this window stops them." \
            "Keep exporting" "Stop and close"
  xdotool mousemove 700 600; sleep 0.4
  import -window root '"$SHOTS"'/queue_06_close_question.png
  if xdotool search --onlyvisible --name "^Export$" >/dev/null 2>&1; then
    echo 0 > /tmp/q_kept_open.txt
  else
    echo 1 > /tmp/q_kept_open.txt
  fi

  # Keep exporting keeps the window AND the queued row.
  ae_activate "Keep exporting" "the safe answer keeps the window and the queue" "button"
  sleep 0.4
  ae text > /tmp/q_kept.txt
  grep -q "waiting" /tmp/q_kept.txt
  echo $? > /tmp/q_kept_queue.txt

  # A second close, answered with Stop and close, closes - and the unfinished
  # job goes with the window instead of writing after it is gone.
  ae_activate "Close" "the close asks again" "button" || true
  sleep 0.4
  ae_activate "Stop and close" "the confirmed close stops the queue" "button" || true
  sleep 1
  if xdotool search --onlyvisible --name "^Export$" >/dev/null 2>&1; then
    echo 1 > /tmp/q_window_closed.txt
  else
    echo 0 > /tmp/q_window_closed.txt
  fi
  sleep 3
  ls '"$OUTDIR"'/queue_probe*.mp4 2>/dev/null | wc -l > /tmp/q_count_closed.txt
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -20

assert_showing /tmp/q_queue.txt "Queue" "the queue page opens in the window"
assert_showing /tmp/q_queue.txt "Pause" "with a Pause control"
assert_showing /tmp/q_paused.txt "Resume" "pausing turns it into Resume"
assert_showing /tmp/q_resumed.txt "Pause" "and resuming turns it back"
assert_showing /tmp/q_queue.txt "queue_probe.mp4 (Video)" "and names the queued job and its destination"
assert_showing /tmp/q_queue2.txt "queue_probe.mp4 (Video)" "a second job joins the same list"
assert_showing /tmp/q_final_report.txt "Done" "both jobs report Done"
assert_showing /tmp/q_final_report.txt "Retry job 1: queue_probe.mp4 (Video)" \
    "a finished row offers Retry"
assert_showing /tmp/q_final_report.txt "Show the output of job 1: queue_probe.mp4 (Video)" \
    "and a way to open the file it wrote"
assert_rendered "$SHOTS/queue_02_two.png" "the two-row queue page"
assert_rendered "$SHOTS/queue_06_close_question.png" "the close question"

# An idle-but-finished queue can be paused, and the pause HOLDS the next job:
# the staged row said "waiting" while the window was still open.
assert_showing /tmp/q_idle_paused.txt "Resume" "a finished queue can be paused"
QUEUED_PAUSED=$(cat /tmp/q_queued_while_paused.txt 2>/dev/null || echo 1)
check $([ "$QUEUED_PAUSED" = 0 ] && echo 0 || echo 1) \
    "the job added under the pause waits instead of starting"

# The close question is a question: the first close neither closed nor
# cancelled, and the safe answer kept the window and the staged row.
assert_showing /tmp/q_close_asked.txt "Stop exporting?" \
    "closing with unfinished work asks first"
assert_showing /tmp/q_close_asked.txt "2 exports have not finished. Closing this window stops them." \
    "and the question counts the unfinished jobs it would stop"
assert_showing /tmp/q_close_asked.txt "Keep exporting" "and offers the safe answer"
assert_showing /tmp/q_close_asked.txt "Stop and close" "and the deliberate one"
KEPT_OPEN=$(cat /tmp/q_kept_open.txt 2>/dev/null || echo 1)
check $([ "$KEPT_OPEN" = 0 ] && echo 0 || echo 1) \
    "the unanswered close leaves the window open"
KEPT_QUEUE=$(cat /tmp/q_kept_queue.txt 2>/dev/null || echo 1)
check $([ "$KEPT_QUEUE" = 0 ] && echo 0 || echo 1) \
    "Keep exporting keeps the staged job waiting"

# The confirmed close closes, and the unfinished job goes with it: no file is
# written behind the editor's back after the window is gone.
BEFORE_CLOSE=$(cat /tmp/q_before_close.txt 2>/dev/null || echo 0)
WINDOW_CLOSED=$(cat /tmp/q_window_closed.txt 2>/dev/null || echo 1)
check $([ "$WINDOW_CLOSED" = 0 ] && echo 0 || echo 1) \
    "Stop and close closes the window"
COUNT_CLOSED=$(cat /tmp/q_count_closed.txt 2>/dev/null || echo 0)
check $([ "$COUNT_CLOSED" -eq "$BEFORE_CLOSE" ] && echo 0 || echo 1) \
    "and the stopped job writes nothing ($COUNT_CLOSED files, $BEFORE_CLOSE before)"

# The two files the two queued jobs wrote, and a third from the retry: a retry
# is a real second export, not a re-label of the first file.
COUNT_TWO=$(cat /tmp/q_count_two.txt 2>/dev/null || echo 0)
check $([ "$COUNT_TWO" -eq 2 ] && echo 0 || echo 1) \
    "the two queued jobs wrote two files ($COUNT_TWO found)"
COUNT_RETRY=$(cat /tmp/q_count_retry.txt 2>/dev/null || echo 0)
check $([ "$COUNT_RETRY" -eq 3 ] && echo 0 || echo 1) \
    "the retry wrote another file ($COUNT_RETRY found)"
for f in "$OUTDIR"/queue_probe*.mp4; do
    [ -f "$f" ] || continue
    ffprobe -v error -select_streams v -show_entries stream=codec_name -of csv=p=0 "$f" 2>/dev/null | grep -q h264
    check $? "$(basename "$f") is a real H.264 file"
done
summary probe_export_queue
