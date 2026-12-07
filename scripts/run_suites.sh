#!/bin/bash
# The suite IS ctest. This file is only the shorthand for the documented
# invocation; it holds no list of tests, no label and no skip table.
#
# tests/CMakeLists.txt declares every gate with ae_test_binary(<class> <name> ...),
# which is also its registration: the class becomes the entry's LABELS, its
# TIMEOUT, the platform it runs on and (for a display gate) the Xvfb RESOURCE_LOCK
# that keeps two of them off one X server. `ctest -N` is the inventory, `ctest -R`
# and `-L` select, `-j` parallelises, the timeouts are per test and a test that is
# registered but not built comes back NOT_RUN (a failure), so a stale or missing
# binary cannot report green.
#
# Usage:
#   scripts/run_suites.sh [Debug|Release|RelWithDebInfo] [extra ctest arguments]
#
# The per-integration set is everything but bench/soak/golden (TEST-RULES R7);
# nothing carries those labels today, so the filter is the statement of intent.
# -j1 is deliberate: 18 fixed absolute paths (R9 debt, listed in AGENTS.md), so
# parallel runs are not safe yet.
set -u
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)" || exit 1
CFG=${1:-Debug}
[ $# -gt 0 ] && shift
# --output-junit is resolved against --test-dir, so an absolute path is the only
# way to say "next to the build directory" (a relative one lands in build/build/).
exec ctest --test-dir build -C "$CFG" -j1 --output-on-failure \
           --output-junit "$PWD/build/ctest-$CFG.xml" -LE "bench|soak|golden" "$@"
