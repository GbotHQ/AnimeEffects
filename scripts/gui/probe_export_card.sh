#!/bin/bash
# The export window is a floating card, not an OS-framed dialog: rounded, with a
# shadow, over a dimmed main window. That needs a compositor for its alpha
# margin. This probe gates BOTH platform paths, because the fallback is the one
# that breaks silently - a depth-32 window with no compositor is viewable to X,
# and to AT-SPI, while `import -window root` (and the user) sees nothing at all.
# MEASURED 2026-11-18: that is exactly what an unconditional translucent card did
# under Xvfb; the fix chooses a 24-bit visual and a 1-bit rounded region when no
# compositor owns _NET_WM_CM_S<n>, and picom must be forced through the alpha
# path because it redirects the screen without taking that selection.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

rm -f /tmp/card_*.txt /tmp/card_*.png

# Mean brightness of a square crop at the window's centre. The destination page
# is a dark list there; the main window behind the card is the project's white
# canvas, so an invisible card is bright and a visible one is dark.
card_mean() { # card_mean <screenshot> <x> <y> <w> <h>
    local shot=$1 x=$2 y=$3 w=$4 h=$5
    local cx=$((x + w / 2 - 100)) cy=$((y + h / 2 - 100))
    convert "$shot" -crop "200x200+${cx}+${cy}" +repage -colorspace gray \
        -format "%[fx:mean]" info: 2>/dev/null
}

# ---- 1. no compositor: the rounded-region / 24-bit fallback -----------------
xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_card_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowfocus --sync $W 2>/dev/null
  open_export_dialog || true
  require_export_flow
  E=$(xdotool search --onlyvisible --name "^Export$" | tail -1)
  xwininfo -id $E 2>/dev/null | grep -q "Depth: 24"
  echo $? > /tmp/card_depth_fallback.txt
  xdotool getwindowgeometry --shell $E > /tmp/card_geom.txt 2>/dev/null
  ae_report /tmp/card_page.txt "Search destinations" "Most used" "Close"
  import -window root '"$SHOTS"'/card_01_fallback.png
  ae_activate "Close" "the header close button closes the fallback card"
  sleep 1
  xdotool search --onlyvisible --name "^Export$" >/dev/null 2>&1
  echo $? > /tmp/card_closed.txt
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

# shellcheck disable=SC1090
. /tmp/card_geom.txt 2>/dev/null
if [ -n "${WIDTH:-}" ] && [ -n "${HEIGHT:-}" ]; then
    mean=$(card_mean "$SHOTS/card_01_fallback.png" "$X" "$Y" "$WIDTH" "$HEIGHT")
    awk -v m="${mean:-9}" 'BEGIN { exit !(m < 0.12) }'
    check $? "the fallback card is what the root capture shows (centre mean ${mean:-?}, a dark list rather than the white canvas)"
else
    check 1 "the fallback card has a geometry"
fi
[ "$(cat /tmp/card_depth_fallback.txt 2>/dev/null)" = "0" ]
check $? "without a compositor the card uses a 24-bit visual (so the X server can draw it)"
assert_showing /tmp/card_page.txt "Search destinations" "the destination page is up"
assert_showing /tmp/card_page.txt "Close" "with the header's own close button"
[ "$(cat /tmp/card_closed.txt 2>/dev/null)" != "0" ]
check $? "and Close actually closes the window"

# ---- 2. a compositor: the alpha card and its shadow ------------------------
if ! command -v picom >/dev/null 2>&1; then
    echo "SKIP  the composited card (picom is not installed)"
else
    xvfb-run -a --server-args="-screen 0 1440x900x24 +extension Composite" bash -c '
      picom --config /dev/null --backend xrender >/tmp/probe_card_picom.log 2>&1 &
      comp=$!
      sleep 1.5
      AE_EXPORT_CARD_ALPHA=1 QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_card_alpha_app.log 2>&1 &
      app=$!
      AE_UI_PID=$app; export AE_UI_PID
      wait_ready 120 || sleep 12
      W=$(xdotool search --name "AnimeEffects" | tail -1)
      xdotool windowfocus --sync $W 2>/dev/null
      open_export_dialog || true
      require_export_flow
      E=$(xdotool search --onlyvisible --name "^Export$" | tail -1)
      xwininfo -id $E 2>/dev/null | grep -q "Depth: 32"
      echo $? > /tmp/card_depth_alpha.txt
      xdotool getwindowgeometry --shell $E > /tmp/card_geom_alpha.txt 2>/dev/null
      ae_report /tmp/card_page_alpha.txt "Search destinations" "Close"
      import -window root '"$SHOTS"'/card_02_composited.png
      ae_activate "Close" "the composited card closes"
      sleep 1
      kill $app 2>/dev/null; wait $app 2>/dev/null
      kill $comp 2>/dev/null
    ' 2>&1 | tail -4

    . /tmp/card_geom_alpha.txt 2>/dev/null
    if [ -n "${WIDTH:-}" ] && [ -n "${HEIGHT:-}" ]; then
        mean=$(card_mean "$SHOTS/card_02_composited.png" "$X" "$Y" "$WIDTH" "$HEIGHT")
        awk -v m="${mean:-9}" 'BEGIN { exit !(m < 0.12) }'
        check $? "the composited card is in the root capture (centre mean ${mean:-?})"
    else
        check 1 "the composited card has a geometry"
    fi
    [ "$(cat /tmp/card_depth_alpha.txt 2>/dev/null)" = "0" ]
    check $? "a compositor gets the alpha card (32-bit visual)"
    assert_showing /tmp/card_page_alpha.txt "Search destinations" "its destination page is up"
    assert_rendered "$SHOTS/card_02_composited.png" "the composited card renders"
fi

[ -f "$SHOTS/card_01_fallback.png" ] && assert_rendered "$SHOTS/card_01_fallback.png" "the fallback card renders"
summary probe_export_card
