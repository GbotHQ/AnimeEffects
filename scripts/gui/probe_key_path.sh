#!/bin/bash
# THE KEY PATH, LIVE (command-core migration, step A2).
#
# A2 moved delivery out of gui::KeyCommandInvoker into commandcore::Dispatcher, with
# MainWindow::keyPressEvent/keyReleaseEvent as the only entry: the repeat policy became
# `CommandSpec::repeats` on three commands, the 125 ms throttle became
# Dispatcher::repeatDelayMs (from the same setting), and the catalogue now subscribes
# the handlers. tests/command_dispatch asks all of that offscreen. What a unit test
# cannot ask is whether the REAL window still gets a key at all - Qt Quick docks, the
# canvas and the panels all sit between the key and that handler.
#
# So this probe drives the shipped application under Xvfb and reads the DISPATCHER'S OWN
# TRACE (`AE_KEY_TRACE=1`, which KeyCommandDelivery wires to qInfo) rather than pixels:
# every resolved chord is one line naming the command it resolved to, why it resolved to
# nothing, and why a repeat was dropped. No accessibility tree is involved, which is why
# this probe needs neither `wait_ready` nor `ae`: readiness is the application's own log
# line, and the keys are synthesized with xdotool.
#
# It proves, in order:
#   a. a BARE PRINTABLE key (2, the SRT tool) still runs its command - the class of key a
#      text field must win, and the class the dispatcher resolves without a modifier;
#   b. a STORED REBINDING is what resolves: the settings file below gives Undo Ctrl+U, so
#      Ctrl+Z is nobody's and Ctrl+U undoes. This is the bridge A2 needs until step A5
#      moves the storage: without it the library would resolve its own shipped defaults
#      and a user's rebind would be dead;
#   c. a HELD key obeys `repeats`: Space (Move canvas) repeats and every repeat is
#      CONSUMED without running; Ctrl+Right (Move one frame) repeats and the 125 ms
#      throttle drops the fast ones;
#   d. a release ends the command its KEY armed: released after Shift+Space, the Space
#      release ends ROTATE canvas, never Move canvas (the chord a bare Space release
#      spells on its own). The FORCED order - Shift up before Space, so the release
#      really is a bare Space - is pinned in tests/command_dispatch, because the order
#      the X server delivers is its own business;
#   e. Ctrl+S (release project, repeats = false) still saves the opened copy - the mtime
#      is the one signal here that is not the trace.
#
# The stored binding is written in the OLD format (group "keybindings", int triples):
# since step A5 that is a live MIGRATION check - the first start imports it into the
# library's store under "commands" and leaves the old group in place for a downgrade,
# so Ctrl+U resolving proves the import reached the resolver, not just the table.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"

WORK="$AE_PROBE_DIR/key_path.anie"
cp "$PROJ" "$WORK"

TRACE=/tmp/key_path_trace.txt
MTIME=/tmp/key_path_mtime.txt
rm -f "$TRACE" "$MTIME"

# The application's settings file, in the sandbox _lib.sh just made. QSettings with
# IniFormat and UserScope resolves to $XDG_CONFIG_HOME/<org>/<app>.ini on Unix (the plain
# QSettings() the rest of the application uses is NativeFormat, which is the .conf beside
# it - straced, not guessed), and the key table lives under the "keybindings" group with
# one "key,modifiers,subkey" triple per row: 85 is Qt::Key_U, 1 is the Ctrl bit, -1 is
# "no second key".
#
# QUOTED, because QSettings writes a string containing commas that way and reads an
# UNQUOTED comma value back as a QStringList, whose toString() is empty - a hand-edited
# entry that forgets the quotes silently falls back to the default.
mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.ini" <<'CONF'
[keybindings]
Undo="85, 1, -1"
CONF

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  set -u
  cd "$AE_PROBE_DIR"
  # X auto-repeat ON: the hold tests need the server to repeat the key, not a loop of
  # separate presses (Qt only marks a press auto-repeat when the SERVER repeats it).
  xset r on
  AE_KEY_TRACE=1 '"$APP"' "'"$WORK"'" > '"$TRACE"' 2>&1 &
  app=$!
  # Readiness WITHOUT the accessibility tree: the application prints "project path" once
  # the document it was given is loaded, which is what Ctrl+S needs. The window is looked
  # up separately because a project can load before the first draw.
  for i in $(seq 1 90); do
    grep -q "project path" '"$TRACE"' 2>/dev/null && break
    sleep 1
  done
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  [ -n "$W" ] || { echo "no application window" >&2; kill $app 2>/dev/null; exit 1; }
  # No window manager here, so focus is set on the X server directly and the pointer is
  # parked over the canvas: a PointerRoot focus then delivers to the application.
  xdotool windowfocus --sync $W 2>/dev/null
  xdotool mousemove --sync 300 300
  sleep 2

  # Nothing below may reach a real desktop: every event is synthesized with xdotool.
  # The same rule as _lib.sh ae_guard_display, written out here because a bash FUNCTION
  # does not survive this xvfb-run: its shebang is /bin/sh, and on a dash system (this
  # one) the shell drops every BASH_FUNC_* variable it hands to a child. Measured
  # 2026-12-06: wait_ready/ae_guard_display arrived as "command not found" for every
  # probe on this machine. The question is the same - is an Xvfb serving this display.
  d=${DISPLAY:-}; n=${d#*:}; n=${n%%.*}
  ok=0
  for pid in $(pgrep -x Xvfb 2>/dev/null); do
    tr "\0" " " < "/proc/$pid/cmdline" 2>/dev/null | grep -qE "(^| ):${n}( |$)" && ok=1
  done
  [ -n "$d" ] && [ "$ok" = 1 ] || {
    echo "xdotool is about to drive DISPLAY=$d, which is not an Xvfb; refusing" >&2
    kill $app 2>/dev/null; exit 97
  }

  # ---- a. a bare printable key ---------------------------------------------
  xdotool key --clearmodifiers 2
  sleep 1

  # ---- b. the stored rebinding ---------------------------------------------
  xdotool key --clearmodifiers ctrl+z
  sleep 0.8
  xdotool key --clearmodifiers ctrl+u
  sleep 0.8

  # ---- c1. a held key with repeats = false ---------------------------------
  xdotool keydown space
  sleep 1.2
  xdotool keyup space
  sleep 0.5

  # ---- c2. a held key that may repeat, under the 125 ms throttle -----------
  xdotool keydown ctrl
  sleep 0.2
  xdotool keydown Right
  sleep 1.2
  xdotool keyup Right
  xdotool keyup ctrl
  sleep 0.5

  # ---- d. Shift up BEFORE Space (the release order that broke a chord-only rule)
  xdotool keydown shift
  sleep 0.2
  xdotool keydown space
  sleep 0.6
  xdotool keyup shift
  sleep 0.2
  xdotool keyup space
  sleep 0.5

  # ---- e. the save ---------------------------------------------------------
  SAVE_BEFORE=$(stat -c %.9Y "'"$WORK"'")
  sleep 1.2
  xdotool key --clearmodifiers ctrl+s
  sleep 3
  SAVE_AFTER=$(stat -c %.9Y "'"$WORK"'")
  printf "SAVE_BEFORE=%s\nSAVE_AFTER=%s\n" "$SAVE_BEFORE" "$SAVE_AFTER" > '"$MTIME"'

  xdotool mousemove --sync 700 400; sleep 0.5
  import -window root "'"$SHOTS"'/key_path_01_window.png"
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -6

# ---------------------------------------------------------------------------
# ONE TRACE COUNT HELPER. Every assertion below reads the dispatcher's own words, so a
# command that fires twice, a repeat that runs when it must not, or a rebound chord that
# still answers its old key is a number, not an impression.
# ---------------------------------------------------------------------------
count() { grep -acF -- "$1" "$TRACE" 2>/dev/null || true; }
show() { echo "      $1: $(count "$1")"; }
# The application's own catalogue report: A1 changed the table to nothing-to-say when the
# defaults and the stored keys are clean, so any line here is a defect this step keeps.
cat_lines=$(count "command catalogue:")
[ "$cat_lines" = "0" ]
check $? "the catalogue reports nothing about the shipped table ($cat_lines lines)"

# ---- a. a bare printable key ---------------------------------------------
n=$(count "chord 2 (press) -> select-srt")
show "chord 2 (press) -> select-srt"
[ "$n" = "1" ]
check $? "the bare key 2 runs select-srt exactly once"

# ---- b. the stored rebinding is what resolves -----------------------------
n=$(count "chord Ctrl+Z (press) -> undo")
[ "$n" = "0" ]
check $? "Ctrl+Z no longer answers undo: the stored rebinding replaced it"
n=$(count "chord Ctrl+Z (press) -> (not a live command)")
show "chord Ctrl+Z (press) -> (not a live command)"
[ "$n" = "1" ]
check $? "Ctrl+Z falls through to the canvas instead"
n=$(count "chord Ctrl+U (press) -> undo")
show "chord Ctrl+U (press) -> undo"
[ "$n" = "1" ]
check $? "Ctrl+U, the user's chord, runs undo"

# ---- c1. Space: consumed on every repeat, run once ------------------------
n=$(count "chord Space (press) -> move-canvas")
show "chord Space (press) -> move-canvas"
[ "$n" = "1" ]
check $? "holding Space runs Move canvas once"
n=$(count "chord Space (repeat press) -> move-canvas (repeat ignored)")
show "chord Space (repeat press) -> move-canvas (repeat ignored)"
[ "$n" -ge 1 ]
check $? "every repeat of Space is consumed and does not run again ($n repeats)"

# ---- c2. Ctrl+Right: repeats, throttled ----------------------------------
n=$(count "chord Ctrl+Right (repeat press) -> move-right (repeat throttled)")
show "chord Ctrl+Right (repeat press) -> move-right (repeat throttled)"
[ "$n" -ge 1 ]
check $? "the 125 ms throttle drops the fast repeats of Ctrl+Right ($n dropped)"
n=$(count "chord Ctrl+Right (press) -> move-right")
[ "$n" = "1" ]
check $? "and the press itself runs Move one frame to the right"

# ---- d. the release belongs to the key -----------------------------------
n=$(count "chord Shift+Space (press) -> rotate-canvas")
show "chord Shift+Space (press) -> rotate-canvas"
[ "$n" = "1" ]
check $? "Shift+Space arms Rotate canvas"
# The LAST Space release is the one that ends the Shift+Space hold; the earlier Space
# hold legitimately released Move canvas, so a whole-file count would read that line.
last_space_release=$(grep -a "^key: chord .*Space (release)" "$TRACE" | tail -1)
echo "      last Space release: $last_space_release"
case "$last_space_release" in
    *"-> rotate-canvas") ok=1 ;;
    *) ok=0 ;;
esac
[ "$ok" = 1 ]
check $? "the Space release ends ROTATE canvas, the command the press armed"

# ---- e. Ctrl+S ------------------------------------------------------------
n=$(count "chord Ctrl+S (press) -> save-project")
show "chord Ctrl+S (press) -> save-project"
[ "$n" = "1" ]
check $? "Ctrl+S runs save-project"
save_before=$(sed -n 's/^SAVE_BEFORE=//p' "$MTIME" 2>/dev/null | tail -1)
save_after=$(sed -n 's/^SAVE_AFTER=//p' "$MTIME" 2>/dev/null | tail -1)
[ -n "${save_before:-}" ] && [ -n "${save_after:-}" ] && \
    awk -v b="$save_before" -v a="$save_after" 'BEGIN { exit (a+0 > b+0) ? 0 : 1 }'
check $? "and the project on disk was written (mtime ${save_before:-none} -> ${save_after:-none})"

assert_rendered "$SHOTS/key_path_01_window.png" "the window after the key sequence"
summary probe_key_path
