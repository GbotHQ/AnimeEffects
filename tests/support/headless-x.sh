#!/usr/bin/env bash
# The display a `display`/`e2e`/`gpu` gate runs on: a private X11 server that has
# the GPU, or a refusal. It replaces the `xvfb-run -a` wrapper that used to supply
# one, and it is called from ae_test_binary() in tests/CMakeLists.txt, so every
# gate that needs a window goes through it.
#
#   headless-x.sh [--size WxH] [--require-gpu 0|1] [--device-probe <path>]
#                 [--rootful] [--display :N] -- <command> [args...]
#
#   --size         the headless output's size (default 1600x1000)
#   --require-gpu  whether the run may render on a software rasteriser (default 1).
#                  0 relaxes all three device checks (DRI3, the probe's renderer and
#                  the test's own device line) and is for a run that is deliberately
#                  measuring the refusal or the software path; the registration never
#                  passes it.
#   --device-probe a GL probe (tests/support/device_probe.cpp) run on this display
#                  before the test, so the gate states the device even when the
#                  test creates no GL of its own
#   --rootful      start Xwayland as a ROOTFUL server of the output's size
#                  (`-geometry WxH`) instead of a `-rootless` one. The default is what
#                  the registered gates use; this one exists for a caller that reads
#                  the X screen itself. MEASURED 2026-12-09: in rootless mode the X
#                  root window has no framebuffer of its own - the compositor owns the
#                  presentation - so `import -window root` fails outright and
#                  `ffmpeg -f x11grab` of the same 1440x900 screen returns a black
#                  frame (mean 0.00006). Rootful draws the screen into Xwayland, so
#                  the same capture returns the application's pixels (mean 0.086) and
#                  keeps DRI3 and the same device (the probe line above). The GUI
#                  probes capture the screen and the X pointer, so they pass this.
#   --display      use an existing X server instead of starting one (a real
#                  session's :0, or an Xvfb someone started to check the refusal)
#
# WHY (TEST-RULES R5, ratified 2026-12-08: a gate renders on the asserted device
# or it does not render at all)
#   `Xvfb` advertises no DRI3, so a hardware device has no surface it is eligible
#   for and every windowed GL/Vulkan client silently selected llvmpipe. MEASURED
#   2026-12-08: 176 ms a frame at 909x692 against 20 ms on the device, and blind
#   to driver regressions besides. sway's headless backend plus Xwayland on it DOES
#   have DRI3; a gate run through this script logs e.g.
#     GL renderer: AMD Radeon R9 380 Series (radeonsi, tonga, ACO, DRM 3.64, ...)
#   Software rendering is REFUSED, not pinned: no Xvfb, no `--require-gpu 0` in the
#   registration, and a run whose renderer is software FAILS (a machine without a
#   render node exits 77 instead, which is visible in ctest as a skip).
#
# WHAT IT REFUSES, in order
#   * no /dev/dri/renderD*        -> 77 (ctest "not run": no GPU to test with)
#   * no sway / Xwayland / xdpyinfo -> 77 (this machine cannot host the wrapper)
#   * the server does not answer  -> 1
#   * no DRI3 on the server       -> 1: a GPU render there would silently become
#                                    llvmpipe, which is the defect this replaces
#   * the device probe prints a software renderer (llvmpipe/softpipe/swrast/
#     SwiftShader)               -> 1, naming the string it saw
#   * the test's own output names a software renderer -> 1, naming that line
# The renderer the run actually got is printed as `headless-x: device ...`, from
# the probe and from the test itself when the test reports one. 20 of the 23 gates
# print their own (gl::Global reports the device once per process when
# AE_GL_DEVICE_LOG is set, which this script exports); the three Canvas Painter
# hosts build their context through Qt's RHI and stand on the probe line.
#
# NOTHING TOUCHES THE DEVELOPER'S SESSION: the compositor is sway's headless
# backend (no output, no input device), Xwayland runs inside it (`-rootless`, or
# rootful for a caller that captures the screen), both logs live in a private
# mktemp directory, and DISPLAY/WAYLAND_DISPLAY are overwritten rather than
# inherited. Two runs at once are safe because the display number comes from
# Xwayland's own `-displayfd` (a :90-:99 scan was measured to hand BOTH of two
# concurrent runs :90).
set -u

size=1600x1000
require_gpu=1
rootful=0
probe=""
x_display=""
while :; do
    case "${1:-}" in
        --size) size=$2; shift 2 ;;
        --require-gpu) require_gpu=$2; shift 2 ;;
        --device-probe) probe=$2; shift 2 ;;
        --rootful) rootful=1; shift ;;
        --display) x_display=$2; shift 2 ;;
        --) shift; break ;;
        *) break ;;
    esac
done
if [ "$#" -lt 1 ]; then
    echo "usage: $0 [--size WxH] [--require-gpu 0|1] [--device-probe <path>]" >&2
    echo "          [--rootful] [--display :N] -- <command> [args...]" >&2
    exit 2
fi
# A mistyped option would otherwise be exec'd as the command and read as a test
# failure that has nothing to do with the gate.
case "$1" in
    -*) echo "headless-x: '$1' is not an option this script knows; put the command after --" >&2
        exit 2 ;;
esac

# Mesa's CPU rasterisers (llvmpipe/softpipe/swrast) and Chromium's SwiftShader.
# One list, used for the probe and for the test's own output: a renderer string is
# a fact, and there is no second rule about which spellings count.
software_re='llvmpipe|softpipe|swrast|swiftshader|software rasteri[sz]er'

if ! compgen -G "/dev/dri/renderD*" > /dev/null; then
    echo "headless-x: skipped: no DRM render node, so no GPU-backed X server is possible" >&2
    exit 77
fi
needed="xdpyinfo"
if [ -z "$x_display" ]; then
    needed="$needed Xwayland sway"
fi
for tool in $needed; do
    command -v "$tool" > /dev/null 2>&1 || {
        echo "headless-x: skipped: $tool is not installed, so this display cannot be provided" >&2
        exit 77
    }
done

work=$(mktemp -d "${TMPDIR:-/tmp}/ae-headless-x.XXXXXX") || exit 1
sway_pid=""
xwayland_pid=""
cleaned=0
cleanup() {
    [ "$cleaned" = 1 ] && return 0
    cleaned=1
    # Reap only the server processes: `wait` with no argument would also wait for
    # the test, which may still be running when ctest times the gate out.
    if [ -n "$xwayland_pid" ]; then
        kill "$xwayland_pid" 2> /dev/null
        wait "$xwayland_pid" 2> /dev/null
    fi
    if [ -n "$sway_pid" ]; then
        kill "$sway_pid" 2> /dev/null
        wait "$sway_pid" 2> /dev/null
    fi
    rm -rf "$work"
}
trap cleanup EXIT
trap 'cleanup; exit 129' HUP
trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM

xwayland_mode="-rootless"
[ "$rootful" = 1 ] && xwayland_mode="rootful"
if [ -z "$x_display" ]; then
    origin="own: sway headless + $xwayland_mode Xwayland"
    mkdir -p "$work/run" && chmod 700 "$work/run" || exit 1
    # Floating: sway tiles a new window to fill the output, and a gate that asks
    # for a 960 px window must get one (measured on the tiled default: 1916 px).
    cat > "$work/sway.conf" << CONF
output HEADLESS-1 resolution $size
for_window [app_id=".*"] floating enable
for_window [title=".*"] floating enable
CONF
    # XDG_RUNTIME_DIR must be private (a second compositor may not reuse the
    # socket); it is passed to sway only, so the test keeps the caller's.
    env XDG_RUNTIME_DIR="$work/run" \
        WLR_BACKENDS=headless \
        WLR_RENDERER=gles2 \
        WLR_LIBINPUT_NO_DEVICES=1 \
        WLR_HEADLESS_OUTPUTS=1 \
        sway -c "$work/sway.conf" > "$work/sway.log" 2>&1 &
    sway_pid=$!
    socket=""
    for _ in $(seq 1 750); do
        socket=$(find "$work/run" -maxdepth 1 -name 'wayland-*' ! -name '*.lock' -print -quit 2> /dev/null)
        [ -n "$socket" ] && break
        kill -0 "$sway_pid" 2> /dev/null || break
        sleep 0.02
    done
    if [ -z "$socket" ]; then
        echo "headless-x: the headless compositor did not come up" >&2
        tail -20 "$work/sway.log" >&2
        exit 1
    fi
    # -displayfd: the server allocates the display, which is what makes two
    # concurrent gates safe. WAYLAND_DISPLAY is an absolute socket path here (legal,
    # and it keeps the test's own WAYLAND_DISPLAY out of this decision).
    if [ "$rootful" = 1 ]; then
        # -geometry, not -screen: Xwayland's rootful X screen IS the window it
        # presents, and this is what makes that window the output's size.
        WAYLAND_DISPLAY="$socket" Xwayland -displayfd 3 -geometry "$size" \
            3> "$work/display" > "$work/xwayland.log" 2>&1 &
    else
        WAYLAND_DISPLAY="$socket" Xwayland -displayfd 3 -rootless \
            3> "$work/display" > "$work/xwayland.log" 2>&1 &
    fi
    xwayland_pid=$!
    num=""
    for _ in $(seq 1 500); do
        if [ -s "$work/display" ]; then
            num=$(head -1 "$work/display" | tr -dc '0-9')
            [ -n "$num" ] && [ -S "/tmp/.X11-unix/X$num" ] && break
        fi
        kill -0 "$xwayland_pid" 2> /dev/null || break
        sleep 0.02
    done
    if [ -z "$num" ]; then
        echo "headless-x: Xwayland did not come up" >&2
        tail -20 "$work/xwayland.log" >&2
        exit 1
    fi
    x_display=":$num"
else
    origin="existing server"
    echo "headless-x: WARNING: using the EXISTING server on $x_display, not a private" >&2
    echo "headless-x: one. The registered gates never do this; the mode is for measuring a" >&2
    echo "headless-x: refusal (a software server) or for a machine that already has one." >&2
fi

export DISPLAY="$x_display"
# The display THIS run was handed, announced for the callers that must refuse to
# drive anything else: scripts/gui/_lib.sh's ae_guard_display checks that the
# DISPLAY it is about to send synthetic input to is this one, because a click or a
# keystroke that escapes to the developer's own session reaches the real desktop.
# The pid is here for the one caller that has to kill the server on purpose
# (scripts/gui/probe_quit_clean.sh's "the X server dies under the application").
export AE_HEADLESS_X_DISPLAY="$x_display"
if [ -n "${xwayland_pid:-}" ]; then
    export AE_HEADLESS_X_PID="$xwayland_pid"
fi
# One xdpyinfo, for both questions: does the server answer at all, and can it
# share a buffer with the GPU (DRI3)? A GPU render on a server without it would
# silently become llvmpipe - which is the defect this wrapper replaces - so that
# is checked BEFORE the test starts, not judged afterwards.
if ! xdpyinfo > "$work/xdpyinfo.txt" 2> /dev/null; then
    echo "headless-x: no X server answers on DISPLAY=$DISPLAY" >&2
    exit 1
fi
if [ "$require_gpu" = "1" ] && ! grep -qw DRI3 "$work/xdpyinfo.txt"; then
    echo "headless-x: DISPLAY=$DISPLAY has no DRI3, so a GPU render there would" >&2
    echo "headless-x: silently fall back to software - refusing to run the test (R5)" >&2
    exit 1
fi
echo "headless-x: DISPLAY=$DISPLAY ($origin, dri3 $([ "$require_gpu" = 1 ] && echo required || echo 'not required'))" >&2

# Forced, not defaulted: the caller's shell may carry `QT_QPA_PLATFORM=wayland;xcb`
# (this machine's does), and Qt would then try Wayland first and abort before it
# reached xcb. AE_GL_DEVICE_LOG is what makes each gate's GL bootstrap print the
# renderer it got, which is the per-test half of the assertion below.
export QT_QPA_PLATFORM=xcb
unset WAYLAND_DISPLAY
export AE_GL_DEVICE_LOG=1

# The first line in a file that names the GL renderer, if there is one.
renderer_line() {
    grep -Ei -m1 '(^|[^a-z])gl[ _]renderer[[:space:]]*[=:]' "$1" 2> /dev/null
}
software_line() {
    grep -Ei -m1 "$software_re" "$1" 2> /dev/null
}

if [ -n "$probe" ]; then
    if [ ! -x "$probe" ]; then
        echo "headless-x: --device-probe $probe is not an executable" >&2
        exit 2
    fi
    probe_log="$work/probe.log"
    "$probe" > "$probe_log" 2>&1
    probe_status=$?
    cat "$probe_log" >&2
    if [ $probe_status -ne 0 ]; then
        echo "headless-x: the device probe could not create a GL context on" >&2
        echo "headless-x: DISPLAY=$DISPLAY (exit $probe_status): refusing to run the test" >&2
        exit 1
    fi
    probe_renderer=$(renderer_line "$probe_log") || {
        echo "headless-x: the device probe printed no GL renderer, so this run cannot" >&2
        echo "headless-x: state which device it used: refusing to run the test" >&2
        exit 1
    }
    if [ "$require_gpu" = "1" ] && soft=$(software_line "$probe_log"); then
        echo "headless-x: FAIL: this display's GL renderer is software, which is not" >&2
        echo "headless-x: used even when pinned (R5). The run said:" >&2
        echo "headless-x:   $soft" >&2
        exit 1
    fi
    echo "headless-x: device (probe): $probe_renderer" >&2
fi

test_log="$work/test.log"
: > "$test_log"
# tee, so ctest still shows the gate's own output and this script can read it: a
# test that reports a software renderer fails even when the display looked healthy.
"$@" 2>&1 | tee "$test_log"
test_status=${PIPESTATUS[0]}

if [ "$require_gpu" = "1" ] && soft=$(software_line "$test_log"); then
    echo "headless-x: FAIL: the test's own output names a software renderer, so this" >&2
    echo "headless-x: gate did NOT run on the device (R5). The line was:" >&2
    echo "headless-x:   $soft" >&2
    exit 1
fi
if report=$(renderer_line "$test_log"); then
    echo "headless-x: device (test): $report" >&2
elif [ -n "$probe" ]; then
    echo "headless-x: device (test): this gate prints no renderer of its own; the" >&2
    echo "headless-x: device (probe) line above is the assertion for it" >&2
fi
exit $test_status
