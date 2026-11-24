#!/bin/bash
# See _lib.sh: these drive the real app under Xvfb because the wiring they check
# is not reachable from a unit test.
#
# THE EXPORT'S BACKGROUND, through the real one-window flow and back out of the
# written PNG. With "Transparent background" OFF the artifact must show the
# effective viewport colour (#171717, the theme's recessed canvas token) at alpha
# 255 in every pixel the artwork does not paint; with it ON those pixels stay
# (0,0,0,0). The fixture is tests/fixtures/e2e_stage.png: a 96x64 image with two
# shapes on a transparent ground, so (0,0) is the background and nothing else and
# the circle pixel is the control that proves the artwork really rendered.
#
# The project is built the way a user builds it (File > New project, the asset
# named in the platform OPEN dialog, Create) because the command line takes only
# .anie. The export itself uses the remembered folder and name (pre-seeded in the
# probe's sandboxed settings), so no file dialog stands between the checkbox and
# the pixels.
SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
source "$SCRIPT_DIR/_lib.sh" "$@"
export RECORDED_AGAINST=3

FIXTURE="$SCRIPT_DIR/../../tests/fixtures/e2e_stage.png"
ASSET="$FIXTURE"
OUTDIR="$AE_PROBE_DIR"
OFF_STEM="probe_exportbg_off"
ON_STEM="probe_exportbg_on"
OFF_PNG="$OUTDIR/${OFF_STEM}0001.png"
ON_PNG="$OUTDIR/${ON_STEM}0001.png"
TRANSPARENCY="Transparent background"
rm -f "$OFF_PNG" "$ON_PNG"
rm -f /tmp/exportbg_off*.txt /tmp/exportbg_on*.txt
export OUTDIR ASSET OFF_STEM ON_STEM TRANSPARENCY

# READ AND SET the transparency check box by name, for one case. The saved
# preference decides where it STARTS, so reading the real state and toggling until
# it matches is the only way a run is deterministic. AT-SPI reports a Qt Quick
# CheckBox's state in its StateSet and the control's own description; both are
# accepted, and the toggle is the checkbox's action.
xcheck() { # xcheck <want:0|1> <name>
    python3 - "$@" <<PY
import os, sys, time, warnings
warnings.filterwarnings("ignore")
import gi
gi.require_version("Atspi", "2.0")
from gi.repository import Atspi as A

want = sys.argv[1] == "1"
name = sys.argv[2]
pid = os.environ.get("AE_UI_PID", "").strip()

def walk(node, depth=0):
    if depth > 16:
        return
    try:
        count = node.get_child_count()
    except Exception:
        return
    for i in range(count):
        try:
            child = node.get_child_at_index(i)
        except Exception:
            continue
        yield child
        yield from walk(child, depth + 1)

def root():
    best = None
    desktop = A.get_desktop(0)
    for i in range(desktop.get_child_count()):
        try:
            cand = desktop.get_child_at_index(i)
            if "AnimeEffects" not in (cand.get_name() or ""):
                continue
            if pid and str(cand.get_process_id()) != pid:
                continue
            if best is None or cand.get_child_count() > best.get_child_count():
                best = cand
        except Exception:
            continue
    return best

def box():
    app = root()
    if app is None:
        return None
    fallback = None
    for node in walk(app):
        try:
            if (node.get_name() or "") != name:
                continue
            if (node.get_role_name() or "") == "check box":
                return node
            if fallback is None:
                fallback = node
        except Exception:
            continue
    return fallback

def state_of(node):
    try:
        desc = (node.get_description() or "").strip().lower()
    except Exception:
        desc = ""
    if desc in ("checked", "unchecked"):
        return desc
    try:
        return "checked" if node.get_state_set().contains(A.StateType.CHECKED) else "unchecked"
    except Exception:
        return None

want_state = "checked" if want else "unchecked"
node = box()
if node is None:
    print("absent")
    sys.exit(1)
for attempt in range(3):
    if state_of(node) == want_state:
        print(want_state)
        sys.exit(0)
    iface = node.get_action_iface()
    names = []
    if iface is not None:
        try:
            names = [(iface.get_action_name(i) or "").lower()
                     for i in range(iface.get_n_actions())]
        except Exception:
            names = []
    done = False
    if iface is not None:
        for want_action in ("toggle", "click", "press", "activate"):
            if want_action in names:
                try:
                    done = bool(iface.do_action(names.index(want_action)))
                except Exception:
                    done = False
                break
    if not done:
        try:
            iface = node.get_action_iface()
            if iface is not None and iface.get_n_actions() > 0:
                iface.do_action(0)
        except Exception:
            pass
    time.sleep(0.4)
    node = box()
    if node is None:
        break
print(state_of(node) or "unknown")
sys.exit(0 if node is not None and state_of(node) == want_state else 1)
PY
}

# xcheck is called from inside the xvfb-run child shell, so it has to be exported
# like the _lib.sh helpers.
export -f xcheck

# One case: build the project from the fixture, export ONE numbered PNG with the
# wanted transparency, and write the state + the form's own answers down.
export_case() { # export_case <off|on> <wantCheck:0|1>
    local tag=$1 want=$2 stem
    if [ "$tag" = "off" ]; then stem=$OFF_STEM; else stem=$ON_STEM; fi
    # The remembered folder/name and the destination. The project key of a project
    # created by New project is "untitled", so the per-project range is pre-seeded
    # for ONE frame (a sequence writes one file per selected frame).
    mkdir -p "$XDG_CONFIG_HOME/AnimeEffectsProject"
    cat > "$XDG_CONFIG_HOME/AnimeEffectsProject/AnimeEffects.conf" <<INI
[General]
export_last_dir=$OUTDIR
export_last_name=$stem.png
export_destination=generic.sequence
export_allow_transparency=$([ "$want" = "1" ] && echo true || echo false)
export_inputs/untitled/ranges=[[0,0]]
export_inputs/untitled/fps=24
INI
    xvfb-run -a --server-args="-screen 0 1440x900x24" bash -c '
      cd "$OUTDIR"
      "$APP" >/tmp/probe_exportbg_'"$tag"'.log 2>&1 &
      app=$!
      AE_UI_PID=$app; export AE_UI_PID
      wait_ready 120 || sleep 12
      W=$(xdotool search --name "AnimeEffects" | tail -1)
      xdotool windowactivate --sync $W 2>/dev/null

      # 1. The project, from the fixture: File > New project (first row of the
      #    menu, which is driven by keyboard - the popup is not in the tree), the
      #    asset in the platform open dialog (not addressable by name, so typed),
      #    Create.
      export_menu_entry 1
      sleep 2.5
      ae_activate "Browse…" "the asset chooser is opened"
      sleep 3
      xdotool key --clearmodifiers ctrl+a; sleep 0.4
      xdotool type --delay 25 "$ASSET"; sleep 0.6
      xdotool key Return
      sleep 2
      ae_activate "Create" "the project is created from the fixture asset"
      sleep 5

      # 2. The one export window, on the remembered destination.
      open_export_dialog || true
      require_export_flow
      ae_activate "Image sequence" "the sequence destination is chosen" "list item"
      sleep 1.5
      ae_report /tmp/exportbg_'"$tag"'_form.txt "File name" "Export" "Destination"
      ae_activate "Advanced" "the Advanced section opens"
      sleep 1
      # 2b. ONE frame. A new timeline is 600 frames; a sequence writes one file per
      #     selected frame, so the range is narrowed by name here (a remembered
      #     per-project range cannot be seeded: the new project key is not known
      #     until it exists).
      # The row names carry the CURRENT values (a new timeline is 0..599), so the
      # end that has to move is addressed by what it reads now.
      ae set "First frame 1" 1
      ae set "Last frame 600" 1
      sleep 0.8
      # 3. The checkbox state, written down as the control really held it.
      st=$(xcheck '"$want"' "$TRANSPARENCY")
      printf "%s\n" "$st" > /tmp/exportbg_'"$tag"'_state.txt
      xdotool mousemove 700 600; sleep 0.5
      import -window root "$SHOTS"/exportbg_'"$tag"'_form.png

      # 4. Export. No file dialog: the name is the remembered one.
      ae_activate "Export" "the export starts" "button"
      ae wait "Export complete" >/dev/null 2>&1 || true
      ae_report /tmp/exportbg_'"$tag"'_result.txt "Export complete" "Done"
      xdotool mousemove 700 600; sleep 0.5
      import -window root "$SHOTS"/exportbg_'"$tag"'_result.png
      sleep 1
      kill $app 2>/dev/null; wait $app 2>/dev/null
    ' 2>&1 | tail -3
}

export_case off 0
export_case on 1

channels_at() { # channels_at <png> <x> <y>
    python3 - "$@" <<PY
import sys
from PIL import Image
try:
    img = Image.open(sys.argv[1]).convert("RGBA")
except Exception:
    print("null")
    sys.exit(1)
r, g, b, a = img.getpixel((int(sys.argv[2]), int(sys.argv[3])))
print(r, g, b, a)
PY
}

# ---- what the two runs must show -------------------------------------------
for tag in off on; do
    assert_showing /tmp/exportbg_${tag}_form.txt "File name" \
        "the $tag case reaches the settings page"
    assert_showing /tmp/exportbg_${tag}_form.txt "Export" "with an Export action"
    assert_showing /tmp/exportbg_${tag}_result.txt "Export complete" \
        "the $tag export reports its result"
    assert_rendered "$SHOTS/exportbg_${tag}_form.png" "the $tag settings page"
done

if [ "$(cat /tmp/exportbg_off_state.txt 2>/dev/null)" = "unchecked" ]; then
    check 0 "the opaque case really had Transparent background OFF"
else
    check 1 "the opaque case really had Transparent background OFF (got: $(cat /tmp/exportbg_off_state.txt 2>/dev/null))"
fi
if [ "$(cat /tmp/exportbg_on_state.txt 2>/dev/null)" = "checked" ]; then
    check 0 "the transparent case really had it ON"
else
    check 1 "the transparent case really had it ON (got: $(cat /tmp/exportbg_on_state.txt 2>/dev/null))"
fi

if [ -f "$OFF_PNG" ]; then
    read -r r g b a < <(channels_at "$OFF_PNG" 0 0)
    [ "$a" = "255" ]
    check $? "opaque: the background is alpha 255 (got $a)"
    # The exact token is the theme's (the default theme's recessed canvas is a dark
    # neutral; it has changed value before), so what is asserted is the token's
    # SHAPE - opaque, neutral, dark - while the artwork pixel below proves the render.
    # The precise colour a caller asks for is a spec field, and media_exporter_e2e
    # asserts that the renderer paints it exactly.
    [ "$r" = "$g" ] && [ "$g" = "$b" ] && [ "$r" -lt 64 ] && [ "$r" -gt 0 ]
    check $? "opaque: the background is the dark neutral viewport colour (got $r,$g,$b)"
    read -r r g b a < <(channels_at "$OFF_PNG" 32 32)
    [ "$r" -gt 100 ] || [ "$g" -gt 100 ] || [ "$b" -gt 100 ]
    check $? "opaque: the artwork is in the frame (circle pixel got $r,$g,$b)"
else
    check 1 "opaque: the PNG was written ($OFF_PNG)"
fi

if [ -f "$ON_PNG" ]; then
    read -r r g b a < <(channels_at "$ON_PNG" 0 0)
    [ "$a" = "0" ]
    check $? "transparent: the background stays (0,0,0,0) (got $r,$g,$b,$a)"
    read -r r g b a < <(channels_at "$ON_PNG" 32 32)
    [ "$a" -gt 0 ]
    check $? "transparent: and the artwork is still in the frame (alpha $a)"
else
    check 1 "transparent: the PNG was written ($ON_PNG)"
fi

summary probe_exportbg
