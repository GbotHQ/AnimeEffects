#!/bin/bash
# PRESETS IN THE WINDOW.
#
# The deliverable's settings save under a name for the destination, apply back
# with one choice, and read as "Modified" when a row no longer matches the saved
# values. The store is the form model's (QSettings, keyed by destination); this
# probe drives the rows and the in-window save question, then deletes the preset
# so a rerun starts clean.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_destination=generic.video
INI

xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
  QT_FORCE_STDERR_LOGGING=1 '"$APP"' "'"$PROJ"'" >/tmp/probe_presets_app.log 2>&1 &
  app=$!
  AE_UI_PID=$app; export AE_UI_PID
  wait_ready 120 || sleep 12
  W=$(xdotool search --name "AnimeEffects" | tail -1)
  xdotool windowactivate --sync $W 2>/dev/null

  open_export_dialog || true
  require_export_flow
  ae_activate "Video" "the Video destination is chosen" "list item"
  sleep 1.2

  # The row exists on the base view, above File.
  ae_report /tmp/presets_base.txt "Preset" "Save the current settings as a preset"
  assert_showing /tmp/presets_base.txt "Save the current settings as a preset" \
      "the base view offers Save preset"

  # A non-default quality is the value the preset must carry.
  ae_activate "Quality" "the Quality combo opens" "combo box"
  sleep 0.4
  ae_activate "Best quality" "Best quality is chosen" "list item"
  sleep 0.8

  # Save it under a unique name through the in-window question.
  ae_activate "Save the current settings as a preset" "the save question opens" "button"
  sleep 0.6
  ae_report /tmp/presets_dialog.txt "Save preset" "Preset name" "Save"
  xdotool mousemove 700 600; sleep 0.3
  import -window root '"$SHOTS"'/presets_00_dialog.png
  ae set "Preset name" "Probe quality" >/dev/null
  sleep 0.3
  ae_activate "Save" "the preset is saved" "button"
  sleep 0.8
  ae_report /tmp/presets_saved.txt "Probe quality" "Delete the preset Probe quality" \
            "Modified"
  xdotool mousemove 700 600; sleep 0.4
  import -window root '"$SHOTS"'/presets_01_saved.png

  # Any row edit must say the selection no longer matches.
  ae_activate "Quality" "the Quality combo opens again" "combo box"
  sleep 0.4
  ae_activate "Smaller file" "a different quality is chosen" "list item"
  sleep 0.8
  ae_report /tmp/presets_modified.txt "Probe quality (Modified)" "Probe quality" "Smaller file"
  xdotool mousemove 700 600; sleep 0.4
  import -window root '"$SHOTS"'/presets_02_modified.png

  # The portable half: the menu exposes file import/export (the model file form
  # and its validation are covered by export_form; opening the platform dialog
  # in a probe without a WM leaves a modal window that xdotool cannot reliably
  # close, so this gate stops at the menu).
  ae_activate "More preset actions" "the preset menu opens" "button"
  sleep 0.5
  ae_report /tmp/presets_menu.txt "Import preset…" "Export preset…"

  # The save dialog pre-fills the selected name; Save updates that preset in
  # place instead of refusing its own name.
  ae_activate "Save the current settings as a preset" "the save question opens prefilled" "button"
  sleep 0.6
  ae_activate "Save" "the tuned preset updates in place" "button"
  sleep 0.8
  ae_report /tmp/presets_updated.txt "Probe quality (Modified)" "Probe quality"
  xdotool mousemove 700 600; sleep 0.4
  import -window root '"$SHOTS"'/presets_03_updated.png

  # A later edit applies back to the UPDATED value (Smaller file).
  ae_activate "Quality" "the Quality combo opens for the round trip" "combo box"
  sleep 0.4
  ae_activate "Best quality" "a different quality is chosen again" "list item"
  sleep 0.8
  ae_report /tmp/presets_modified2.txt "Probe quality (Modified)"
  ae_activate "Preset" "the Preset combo opens" "combo box"
  sleep 0.4
  ae_activate "Probe quality (Modified)" "the modified preset is chosen" "list item"
  sleep 1
  ae_report /tmp/presets_applied.txt "Smaller file" "Probe quality" "Probe quality (Modified)"
  xdotool mousemove 700 600; sleep 0.4
  import -window root '"$SHOTS"'/presets_04_applied.png

  # Delete it; the deletion asks first.
  ae_activate "Delete the preset Probe quality" "the delete question opens" "button"
  sleep 0.6
  ae_report /tmp/presets_delete_asked.txt "Delete preset?" "Delete" "Cancel"
  ae_activate "Delete" "the preset is deleted" "button"
  sleep 0.8
  ae_report /tmp/presets_deleted.txt "Probe quality" "Delete the preset Probe quality" \
            "Destination default"
  xdotool mousemove 700 600; sleep 0.4
  import -window root '"$SHOTS"'/presets_05_deleted.png

  ae_activate "Cancel" "the window closes" "button" || true
  sleep 0.6
  kill $app 2>/dev/null; wait $app 2>/dev/null
' 2>&1 | tail -8

assert_showing /tmp/presets_base.txt "Save the current settings as a preset" \
    "the base view offers Save preset"
assert_showing /tmp/presets_dialog.txt "Save preset" "the save question opens"
assert_showing /tmp/presets_saved.txt "Probe quality" "the saved preset is the selection"
assert_showing /tmp/presets_saved.txt "Delete the preset Probe quality" \
    "and the row offers its deletion"
assert_absent /tmp/presets_saved.txt "Modified" "a fresh save is not modified"
assert_showing /tmp/presets_modified.txt "Smaller file" "the row change landed"
assert_showing /tmp/presets_modified.txt "Probe quality (Modified)" \
    "a changed row marks the selection modified"
assert_showing /tmp/presets_menu.txt "Import preset…" "the menu offers Import"
assert_showing /tmp/presets_menu.txt "Export preset…" "and Export"
assert_showing /tmp/presets_updated.txt "Probe quality" "saving under the selected name updates it"
assert_absent /tmp/presets_updated.txt "Probe quality (Modified)" "and clears the marker"
assert_showing /tmp/presets_modified2.txt "Probe quality (Modified)" "a later edit marks it again"
assert_showing /tmp/presets_applied.txt "Smaller file" "applying restores the UPDATED value"
assert_absent /tmp/presets_applied.txt "Probe quality (Modified)" \
    "and clears the modified marker"
assert_showing /tmp/presets_delete_asked.txt "Delete preset?" "the deletion asks first"
assert_showing /tmp/presets_deleted.txt "Destination default" "deleting resets the row"
assert_absent /tmp/presets_deleted.txt "Probe quality" "and the preset is gone"
summary probe_presets
