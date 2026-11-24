#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# THE ONE EXPORT WINDOW'S FIRST PAGE, and the split it leads to. Export asks WHERE
# first - the destination page is a search field over the table's own rows, with a
# "Most used" block and an explicit Custom format row - and the settings page that
# follows describes the DELIVERABLE: File, Size, Quality, transparency, sound and
# one plain-language summary. No Format or Codec control is on it (review D15);
# they are Advanced's rows.
#
# The BODY navigates and leaves evidence; the assertions run out here, where the
# helpers and the failure count live.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

rm -f /tmp/dst_page.txt /tmp/dst_search.txt /tmp/dst_settings.txt /tmp/dst_adv.txt /tmp/dst_text.txt

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  # 1. Export asks WHERE. The menu popups are not in the accessibility tree
  #    (see export_menu_entry in _lib.sh), so the entry is reached by keyboard.
  open_export_dialog || true
  require_export_flow
  ae_report /tmp/dst_page.txt "Search destinations" "Continue" "Most used"
  # The page as it opens: the "Most used" block and the first platform groups are
  # the composition a person actually lands on; the screenshot after the scroll
  # below is the long-list state, not this one.
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/dst_00_destination.png
  # The Custom format row is the LAST row of a 66-row list, so the ListView has not
  # instantiated it yet. Scroll until it exists (the wheel is what a user has), then
  # ask the accessibility tree whether it is showing.
  xdotool mousemove 700 500
  # 60 notches covers the 77-row list with room to spare; the wheel is delivered to
  # the ListView under the pointer (the search field keeps the keyboard).
  xdotool click --repeat 60 --delay 15 5
  sleep 1.2
  ae_report /tmp/dst_custom.txt "Custom format (advanced)"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/dst_01_destination.png

  # 2. Typing narrows the list, and the match is a row, not a platform.
  ae set "Search destinations" "insta" >/dev/null
  sleep 1.2
  ae_report /tmp/dst_search.txt "Instagram (photo)" "Discord (video)"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/dst_02_search.png

  # 3. Choosing a destination opens the settings page for it. The general "Video"
  #    row is one click away after clearing the query.
  ae set "Search destinations" "" >/dev/null
  sleep 1.0
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.5
  ae_report /tmp/dst_settings.txt "File name" "Size" "Quality" "Export" "About Video"
  # The destination explanation is one disclosure from the BASE view (not
  # behind Advanced): the preset Comments, where the preset is chosen.
  xdotool mousemove 700 600; sleep 0.3
  import -window root '"$SHOTS"'/dst_03a_note_closed.png
  ae_activate "About Video" "the destination explanation opens"
  sleep 0.6
  # The disclosure reports its own state (the note Text visible-binds to it);
  # the pictures prove the sentence is actually PAINTED (a QML Text inside a
  # collapsed box stays in the accessibility tree, so a name lookup cannot).
  ae_report /tmp/dst_note.txt "Expanded"
  xdotool mousemove 700 600; sleep 0.3
  import -window root '"$SHOTS"'/dst_03b_note.png
  ae_report /tmp/dst_adv.txt "File name" "Format" "Codec" "Frame rate"
  ae text > /tmp/dst_text.txt
  # The base view names the deliverable, not the encoder. The text dump includes
  # HIDDEN widgets (the Advanced codec row, the collapsed destination note), so the
  # codec question is asked of visibility, not of the dump.
  ae_report /tmp/dst_codec_visible.txt "H.264" "H.265" "AV1" "VP9"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/dst_03_settings.png

  # 4. Advanced is a disclosure: the format/codec rows appear when it is opened.
  ae_activate "Advanced" "the Advanced section opens"
  sleep 1.0
  # The base view gained a Preset row above File, so the first Advanced rows
  # now begin below the fold; scroll until Format is actually on screen before
  # asking the accessibility tree (a clipped row reports hidden).
  xdotool mousemove 700 500
  # The note above can push the disclosure and its rows well below the fold;
  # the accessibility tree reports a layout position, not the Flickable
  # clipping, so scroll a known distance and read the picture too.
  xdotool click --repeat 26 --delay 20 5
  sleep 1
  ae_report /tmp/dst_format.txt "Format" "Frame rate" "Width"
  # The selected H.264 value is the proof: the base view has no H.264 anywhere,
  # and the Advanced combo names its selected codec (the duplicate
  # accessibility node of the label makes a "Codec" name lookup ambiguous).
  ae_report /tmp/dst_adv_codec.txt "H.264"
  ae_report /tmp/dst_adv_open.txt "Format" "Frame rate" "Width"
  xdotool mousemove 700 600; sleep 0.5
  import -window root '"$SHOTS"'/dst_04_advanced.png
  # The preview occupies the space above the form, so the Frames group is below
  # the first screenful of Advanced. The form scrolls; the probe must too (the
  # old form had no preview and Frames fitted).
  xdotool mousemove 700 500
  xdotool click --repeat 32 --delay 20 5
  sleep 1
  ae_report /tmp/dst_adv_frames.txt "Frames"
  import -window root '"$SHOTS"'/dst_05_frames.png
  ae_activate "Cancel" "the window closes on Cancel"
  sleep 1
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -4

assert_showing /tmp/dst_page.txt "Search destinations" "Export asks where first, in a searchable list"
assert_showing /tmp/dst_page.txt "Continue" "and the list can be answered"
assert_showing /tmp/dst_page.txt "Most used" "the short block is drawn first"
assert_showing /tmp/dst_custom.txt "Custom format (advanced)" "the custom format is an explicit row"
assert_rendered "$SHOTS/dst_01_destination.png" "the destination page"

assert_showing /tmp/dst_search.txt "Instagram (photo)" "typing narrows the list to the match"
assert_hidden /tmp/dst_search.txt "Discord (video)" "and hides what does not match"
assert_rendered "$SHOTS/dst_02_search.png" "the destination page after typing insta"

assert_showing /tmp/dst_settings.txt "File name" "the settings page carries the File row"
assert_showing /tmp/dst_settings.txt "About Video" "with the destination's own explanation a click away"
assert_showing /tmp/dst_note.txt "Expanded" "and the disclosure opens"
NOTE_DIFF=$(convert "$SHOTS/dst_03a_note_closed.png" "$SHOTS/dst_03b_note.png" \
    -compose difference -composite -colorspace gray -format "%[fx:mean*w*h]" info: 2>/dev/null)
awk -v d="${NOTE_DIFF:-0}" 'BEGIN { exit !(d > 2000) }'
check $? "and the note is painted on the base view (${NOTE_DIFF:-0} pixels changed)"
assert_showing /tmp/dst_settings.txt "Size" "and the Size row"
assert_showing /tmp/dst_settings.txt "Quality" "and the Quality row"
assert_showing /tmp/dst_settings.txt "Export" "and the Export action"

# D15: the base view has no Format and no Codec. They are Advanced's rows.
# The Advanced body is built when it opens: on the base view these rows are
# absent from the tree, not merely hidden. The report after the disclosure
# proves they appear.
assert_absent /tmp/dst_adv.txt "Format" "D15: the base view offers no Format control"
assert_absent /tmp/dst_adv.txt "Codec" "D15: and no Codec control"
assert_showing /tmp/dst_adv.txt "File name" "the base settings page is the one on screen"

# The base summary names the deliverable, not the encoder (D16).
if grep -q "MP4 video" /tmp/dst_text.txt; then
    check 0 "D16: the summary names the deliverable (MP4 video)"
else
    check 1 "D16: the summary names the deliverable (got: $(tr '\n' ' ' < /tmp/dst_text.txt | head -c 200))"
fi
# The Advanced body is not built on the base view, so the codec is absent, not
# a hidden widget (the report after the disclosure proves it appears).
assert_absent /tmp/dst_codec_visible.txt "H.264" "D16: the base view shows no codec (H.264)"
assert_absent /tmp/dst_codec_visible.txt "AV1" "and no other codec is offered by name (AV1)"

assert_showing /tmp/dst_adv_open.txt "Format" "Advanced offers the destination's format (and alternatives)"
assert_showing /tmp/dst_adv_codec.txt "H.264" "Advanced holds the codec (H.264)"
assert_showing /tmp/dst_adv_open.txt "Frame rate" "and the exact frame rate"
assert_showing /tmp/dst_adv_open.txt "Width" "and the exact size"
assert_showing /tmp/dst_adv_frames.txt "Frames" "and the frame ranges (after scrolling the form)"
assert_rendered "$SHOTS/dst_03_settings.png" "the settings page"
assert_rendered "$SHOTS/dst_04_advanced.png" "the settings page with Advanced open"
assert_rendered "$SHOTS/dst_05_frames.png" "the Frames group below the first screenful"
summary probe_dest
