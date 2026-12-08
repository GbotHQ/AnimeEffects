#!/bin/bash
# Run every GUI probe and report. These are the end-to-end checks that no unit
# test covers: the export dialog's wiring, the quick-export menu, the OS file
# dialog, and whether an export actually lands inside a platform's cap.
#
# They need a display (Xvfb is created per probe), a built Debug binary, and a
# real .anie project. Pass one, or set AE_PROJECT, or let them search - the search
# takes the SMALLEST project it can find, because the cost of opening one is not small
# (see _lib.sh: ~10 GB and ~80 s for the biggest here, against ~0.4 GB and seconds for a
# small one, and this sweep opens it once per probe).
#
#   scripts/gui/run_probes.sh [project.anie]
set -u
DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# The runner does NOT source _lib.sh (each probe does, which is what gives them $PROJ
# and the helpers), so the repository root it needs for the project search below has to
# be derived here too.
ROOT=$(cd "$DIR/../.." && pwd)
PROJ="${1:-${AE_PROJECT:-}}"

pass=0; fail=0; stale=0; failed=""; stalled=""
# Which project the run starts from: an empty default means each probe's own search
# (the smallest .anie), and the probes that name a fixture ignore it anyway.
echo "projects: default=${PROJ:-<search>}"
# Per-probe wall budget. A probe that legitimately exports real ranges takes
# minutes; the raise is PER PROBE so one probe's honest runtime cannot silently eat
# the budget the others live in. The blanket 900 s covers the rest.
# probe_brush_cursor owns its own X server and session bus (it needs an a11y bus for `ae`),
# and a dbus session whose activated portal clients outlive the probe delays the runner's
# exit after the verdict is printed: measured ~60 s of teardown. It is bounded here so a
# slow teardown can never look like a hung probe.
declare -A PROBE_TIMEOUT=( [probe_weights_bake_paint]=1200 [probe_brush_cursor]=300 )
for probe in "$DIR"/probe_*.sh; do
    name=$(basename "$probe")
    budget=${PROBE_TIMEOUT["${name%.sh}"]:-900}
    proj_for="$PROJ"
    # probe_camera_transform does not source _lib.sh and needs an ANIMATED project to
    # step a frame (its own default is ~/Downloads/test.anie). The generic default is
    # the smallest .anie, which can be a one-frame fixture: handing it that makes its
    # "a frame step re-runs the skinning pass" control unable to move at all.
    [ "$name" = "probe_camera_transform.sh" ] && proj_for=""
    out=$(timeout "$budget" "$probe" "$proj_for" 2>&1)
    rc=$?
    # 3 = the probe's navigation no longer matches the application (it exits with
    # its own message). Neither a pass nor a failure of the application: a probe
    # that cannot reach the screen it is meant to assert on tests nothing, and
    # calling that a pass is how ten of these went green after the export form was
    # restructured. Reported as its own state so the debt stays visible.
    if [ $rc -eq 3 ]; then
        stale=$((stale+1)); stalled="$stalled $name"; echo "STALE $name"; continue
    fi
    if [ $rc -eq 0 ]; then
        pass=$((pass+1)); echo "PASS  $name"
    else
        fail=$((fail+1)); failed="$failed $name"
        echo "FAIL  $name"
        echo "$out" | grep -E "^(PASS|FAIL)" | sed 's/^/      /'
        # A probe that speaks its own vocabulary ("probe: ...") or dies on a timeout
        # prints no PASS/FAIL lines, and filtering to those alone once hid a whole
        # failure reason (measured 2026-11-20: probe_camera_transform failed with an
        # empty report). Show its own last words instead of nothing.
        if ! echo "$out" | grep -qE "^(PASS|FAIL)"; then
            echo "$out" | tail -8 | sed 's/^/      /'
        fi
    fi
done
echo "=== probes: pass=$pass fail=$fail stale=$stale${failed:+ failed:$failed}${stalled:+ stale:$stalled} ==="
# STALE IS NOT A PASS. A probe that cannot reach the screen it asserts on tests
# nothing, so a runner that exits 0 while nine of twelve are stale reports a green
# suite that verified nothing - which is exactly what happened while every probe
# carried an always-set stale flag (see _lib.sh). A caller that is deliberately
# mid-re-record sets AE_ALLOW_STALE=1 and gets the old behaviour.
if [ "${AE_ALLOW_STALE:-0}" = "1" ]; then
    exit $((fail > 0 ? 1 : 0))
fi
exit $(((fail > 0 || stale > 0) ? 1 : 0))
