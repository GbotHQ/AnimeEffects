# Working notes for coding agents

The conventions, traps and verified commands that cost real time on this repository. **Git history
holds what changed and why**; this file holds only what you need to work without rediscovering it.
Every line was measured by running it, unless it says otherwise.

## Building

Same gate and cache as every other project here — see `/home/gambot/AGENTS.md` ("Build gate",
"Compiler cache"). The tree is **Ninja Multi-Config** and needs **Qt 6.12** (Canvas Painter is a hard
requirement). Configure once; ccache is switched on inside `CMakeLists.txt`, so nothing about the
cache belongs on the command line:

```bash
cmake -S . -B build -G "Ninja Multi-Config" \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.0/gcc_64" -DAE_ALLOW_FREE_CODECS_ONLY=ON \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
heavygate --tree build --build -- cmake --build build --config Debug
```

- **`-DAE_ALLOW_FREE_CODECS_ONLY=ON` is what this machine configures with** (Ubuntu 26.04, Qt from
  `~/Qt`): the GPL path older copies of this file recommended (`/usr/lib64/ffmpeg/libavcodec.so.62`, a
  Fedora path) does not exist and is silently ignored, so configure would fall back to pkg-config's
  lib while printing a GPL banner. The option only states which path to take — **the linked lib is
  not actually free-codec-only any more**: MEASURED 2026-12-07 on the tree this line documents,
  `ldd build/tests/Debug/media_link_probe` resolves `/usr/lib/x86_64-linux-gnu/libavcodec.so.62`,
  `nm -D` on it finds `x264_encoder_open`, `media_link_probe` prints `libx264: present` / `libx265:
  present`, and `video_encoder_controls` **passes**. Treat a red `video_encoder_controls` as a real
  regression, not as the pre-existing failure this bullet used to excuse (that was measured against
  an older libavcodec; re-measure before blaming the codecs).
- **The application targets precompile one prelude each** (`src/AePch.h` + the per-library list in
  `ae_app_pch()`, top-level `CMakeLists.txt`; `-DAE_PCH=ON` by default, and the same switch covers the
  tests' prelude). MEASURED 2026-12-08, Debug, ccache disabled, one TU at a time — no prelude / warm
  prelude: `MainWindow.cpp` 29.0 -> 9.5 s, the gui moc TU 34.1 -> 16.6 s, `core/TimeLine.cpp` 23.1 ->
  5.0 s, `ctrl/Driver.cpp` 22.3 -> 3.5 s, `gl/Texture.cpp` 16.9 -> 1.2 s, `img/PsdImport.cpp` 8.4 ->
  1.9 s. A prelude is built once per target (gl 18.1 s, img 11.5 s, core 22.8, ctrl 23.0, gui 22.8;
  98 s of CPU for the five, ~25 s of wall at `-j8`), which is what "cold" costs on top of the warm
  column.
- **Touching a prelude header costs more edges and less time.** MEASURED on `touch src/XC.h`, ccache
  disabled, both configurations: **981 s / 518 edges** with `-DAE_PCH=OFF` against **360 s / 1133
  edges** with it on (389 vs 962 C++ compiles), because every TU that loads a prelude depends on
  everything the prelude includes — a prelude header change rebuilds the whole target, and it still
  wins by 2.7x. On disk the five preludes are 366 MB while the objects lose the prelude headers'
  debug info: `du -sb build` went 4,711,105,754 -> 4,879,264,010 B (+168 MB, +160 MiB).
- **`-DAE_PCH=OFF` must build, and it is also the warning check.** A prelude that covers for a missing
  include makes the build faster and the code worse; and CMake writes `#pragma clang system_header`
  into the prelude it generates, so a header listed there is not re-diagnosed in every TU. Both
  directions are gated: the OFF build compiles this tree clean (MEASURED 2026-12-08, 154 s with a
  warm ccache) and a warning sweep of `src/` runs with it off. A header belongs in a prelude only if
  it is hot AND quiet; `src/AePch.h` carries the rule and the table.
- **Never `rm -rf build`** to "start clean": it drops the CMake cache, the ninja log and every object,
  which is a 1305-edge recompile (MEASURED 2026-12-06: 3616 s, 60 min) and it holds the build slot that every
  capture and display test in the session is queued behind. ccache makes the next one cheaper, but it
  still spends minutes of exclusive-lane time.
- **Build ONE configuration at a time.** Ninja Multi-Config writes one `.ninja_log`/`.ninja_deps` per
  tree; two concurrent `cmake --build` runs (Release and Debug) corrupt the autogen and produce, among
  other things, `qtopenglwidgetsexports.h: source file is not valid UTF-8` on a fine Qt header — with
  the target silently keeping its old binary.
- **A single-config build FAILS at the link**: the binary would land at `src/gui/AnimeEffects`, which
  is the QML module's output directory (`.../AnimeEffects/Dialogs/...qmltypes`).
- Reaching another configuration: `cmake --build build --config Release`, or
  `ninja -C build -f build-Release.ninja all`. `ninja -C build all:Release` does not exist.
- **A missing `.ninja_deps` is what dirties every C++ edge; the wipe is the damage, not the repair.**
  `rm -f build/.ninja_deps build/.ninja_log` after a compiler assertion (`stl_vector.h: operator[]:
  Assertion '__n < this->size()'`) throws away the record that says which headers each object
  consumed, so ninja restarts at `[1/1305]` (MEASURED 2026-12-06). Repair in place first:
  `ninja -C build -t recompact` (rewrites a damaged log), `ninja -C build -t restat` (fixes mtimes).
  Rerunning the failed edge is usually enough. When you do wipe, expect one full recompile and say so
  in your report. After any build whose effect you cannot see, check the binary's mtime or
  `strings <bin> | grep <new string>` **before** instrumenting anything.
- **`cp -a` / `rsync -a` INTO a tree that has a build dir keeps the sources' OLD mtimes, and ninja
  trusts mtime**: a header change that arrives older than the objects is never compiled, and the
  resulting binary mixes two layouts of the same struct. Measured: `MainDisplayWidget::requestFrame`
  segfaulted in `QTimer::isActive` after four strokes because one object still had the pre-smoothing
  `ViewportInput`; a clean rebuild of the same sources survived 12 rounds. `touch` the copied files
  or build `--clean-first`.
- **A `-W` warning is only absent from the run that COMPILED that TU.** An incremental build can miss
  warnings in files it did not rebuild; `touch` the files and rebuild to ask.

## QML edits and the build directory

A QML file edited in `src/gui/qml/` does **not** reach a run by rebuilding alone:
`qt_add_qml_module` copies the QML into the build tree at **configure** time, and
the application loads it from there (`build/src/gui/AnimeEffects/Dialogs/qml/…`).
MEASURED 2026-12-07: a `DockTab.qml` edit followed by `cmake --build` printed
"ninja: no work to do" and the test ran the previous file; the same run against a
stale build copy passes a gate that should fail. So the loop for a QML change is:

```
cmake -S . -B build                      # re-copies the QML into the build tree
cmake --build build --config Debug -j8    # only if C++ changed too
```

To prove a QML gate is sensitive, edit the copy under `build/` directly (that is
what the run loads), watch the gate go red, then restore it by reconfiguring - and
say in the commit which of the two you changed, because "no rebuild needed" and
"no effect" look identical otherwise.

## Verifying

- **Per-case reporting is opt-in per binary.** `ae_test_binary(... FRAMEWORK Catch2|QtTest ...)`
  appends the framework's console + JUnit reporters: every case in the one ctest entry gets its
  own `<testcase>` and time under `build/test-results/<name>.xml`, while the binary keeps one
  process. `tests/README.md` is the conversion recipe; the first eight gates are converted.
- **The suite IS ctest.** `heavygate --tree build -- ctest --test-dir build -C Debug -j4
  --output-on-failure`. 23 of the 137 entries are `display`/`e2e`: they need a window system and draw,
  so the suite belongs on the exclusive lane. They run on **the GPU**, not on a CPU rasteriser:
  `tests/support/headless-x.sh` gives each one a private Xwayland over sway's headless backend (DRI3
  present), asserts the device, and FAILS a run whose renderer is software (R5). They also share the
  `ae_display` RESOURCE_LOCK (one GPU-backed display at a time), so their serial total is the run's
  floor; the parallel bullet below has the measurement. `scripts/run_suites.sh [Debug]` is a one-line
  wrapper for exactly that command and holds no list of tests, no label and no skip table.
- **Declaring a test registers it.** Every binary in `tests/CMakeLists.txt` is declared with
  `ae_test_binary(<class> <name> <sources...> [ARGS <test args>...])` instead of `add_executable`, and the
  class is its ctest contract - LABELS, TIMEOUT, platform, working directory:

  | class | what it needs | ctest entry |
  |---|---|---|
  | `unit` (28) | no QPA platform plugin (no application object, or a QCoreApplication only): no window, no GL | `QT_QPA_PLATFORM=offscreen`, TIMEOUT 4 s |
  | `headless` (84) | a QApplication/QGuiApplication, runs on the offscreen plugin (incl. GL paths that build their own context) | offscreen, TIMEOUT 20 s |
  | `display` (22) | a DISPLAY SERVER: a QOpenGLWidget/QRhiWidget has no context on the offscreen plugin | `tests/support/headless-x.sh` (GPU, asserted) + `QT_QPA_PLATFORM=xcb` + `RESOURCE_LOCK ae_display`, TIMEOUT 20 s |
  | `e2e` (1) | display, plus the whole pipeline (encoder, files, codecs) | as display, TIMEOUT 120 s |
  | `gpu` (0) | display, and the contract needs the DEVICE for its numbers or its features | as e2e |
  | `tool` (8) | a harness, not a gate: needs an argument or writes artefacts | **built, never registered** |

  `QT_QPA_PLATFORMTHEME` is unset for every entry and the working directory is the source tree (where
  the tests' relative fixture paths are written). A plain `add_executable()` in that directory fails
  the CONFIGURE, so a new binary cannot quietly stay unregistered; `ctest -N` is the inventory, `ctest
  -L unit`, `-L display`, `-R <name>` select, and a registered target that was not built comes back
  NOT_RUN, which is a failure.
- The 8 `tool` binaries are `roundtrip`, `easing_picker_shot`, `picker_pos_probe`, `media_link_probe`,
  `mip_compare`, `render_probe`, `pose_pull_crash`, `device_probe`. Each one's reason is the comment
  above its declaration: they exit 2 on usage, write artefacts instead of asserting, report a machine
  fact, or (picker_pos_probe) always return 0; `device_probe` is the GL probe
  `tests/support/headless-x.sh` runs on each display before its gate (it prints `GL renderer: ...` and
  asserts nothing itself - the wrapper owns the rule about which renderers count). `psd_parity` is NOT
  one of them - it is a real gate (`--check`, 19 goldens, `display` class, 5-7 s, TIMEOUT 20 s).
- **A display gate renders on the ASSERTED device or not at all (R5).** `tests/support/headless-x.sh`
  is the display: sway's headless backend plus `Xwayland -rootless` on it, started through
  `-displayfd` so two concurrent gates get different servers, with the developer's
  `DISPLAY`/`WAYLAND_DISPLAY` never used (the wrapper overwrites both). What Xvfb could not do: it
  advertises no DRI3, so a hardware device has no surface it is eligible for and EVERY windowed gate
  silently selected llvmpipe - MEASURED 176 ms a frame at 909x692 against 20 ms on the device, and
  blind to driver regressions besides. The wrapper refuses instead of falling back:
  * no `/dev/dri/renderD*`, or no sway/Xwayland/xdpyinfo -> **77** (a visible ctest skip);
  * a server that does not answer, or has no DRI3 -> **1** ("refusing to run the test");
  * `tests/support/device_probe` (a `tool`, run before the gate) reports llvmpipe/softpipe/swrast/
    SwiftShader -> **1**, naming the string. `LIBGL_ALWAYS_SOFTWARE` and friends are NOT unset: a
    pinned software renderer is refused, not silently obeyed;
  * the gate's OWN output names one of those renderers -> **1**, naming the line.
  Every run prints `headless-x: device (probe): GL renderer: ...` and, when the gate reports one
  itself, `headless-x: device (test): ...`. That per-test line is `gl::Global::setFunctions` - the one
  seam every GL bootstrap goes through - printing the device once per process when
  `AE_GL_DEVICE_LOG=1`, which the wrapper exports. 20 of the 23 report it; the three Canvas Painter
  hosts (`graph_panel_pixels`, `frame_ruler_canvas`, `time_body_canvas`) make their context through
  Qt's RHI and stand on the probe line. `--require-gpu 0` relaxes all three checks in one place and
  exists only to measure the refusal; the registration never passes it. The live
  `scripts/gui/probe_*.sh` are NOT migrated - they still start their own Xvfb (their GPU path is
  `scripts/gui/gpu_headless.sh`).
- **Measured 2026-12-07** (Debug, this tree): `-j4`, the documented run, 131/131 green in three
  consecutive runs (the parallel bullet below has the times and the label split); `-j1` 131/131 at
  155.8 s (the three-run series before this pass measured 156.1 / 155.4 / 157.9 s). The same suite
  measured 247.5 s when the budget pass started (the
  figures this file carried from the ctest-registration slice were 250.9 / 255.4 / 259.2 s), and the
  pass changed what the expensive gates ENCODE and in what quantity, not what they assert:
  `media_export_target` runs its fit loops on rows whose plan size follows the fixture (`free` size
  rules) with caps derived from a measurement in the same run, and encodes two frames per catalogue
  row (128 s -> 36.8 s); `readimage_line_length` declares 1 MB rather than 16 MB for its damaged line,
  which was 4.4 s of building a 67 MB string (4.6 s -> 0.4 s). Per label (the 80.0 s run):
  unit 13.3 s (30 entries: 28 binaries and the 2 i18n checks), headless 99.0 s (79), display 80.0 s
  (22, the e2e one included), e2e 4.3 s. Three entries are over their class budget, each with its
  measurement in the comment above it: `media_export_target` 50.1 s at `-j4` (36.8 s alone; 66 rows,
  each encoded with its OWN declared codec - alpha, audio and the codec tag are the row's facts, so
  the codec is not substitutable - plus ten fit-loop cases whose contract is an attempt count),
  `verify_mipmap` 39.7 s at `-j4` (30.9 s alone; 18 suites of real GL work under llvmpipe) and
  `psd_parity` 14.0 s (19 imports, 0.4-0.8 s each and 2.2 s for the 4 MB sample; nothing is decoded
  twice) - both changed on 2026-12-08, see the bullet below. Everything else is under 5.3 s. TIMEOUT
  is 2x the R11 class budget with **four documented exceptions** (`export_form` 10 s,
  `video_encoder_controls` 10 s, `verify_mipmap` 90 s, `media_export_target` 80 s), whose measurement
  is the comment above each exception; `psd_parity`'s 40 s one is gone with its cost.
  `bone_polygon_index`'s 10 s exception is gone with its fixture: 2.7 s -> 0.12 s (it rebuilt the
  index for every point; see the comment above its declaration).
- **Measured 2026-12-08** (Debug, this tree, 137 entries, `-j4`): **137/137 green in 66.2 s**
  (`--output-junit`: display 63.0 s of proc time over 23 entries, headless 79.2 s/84, unit 8.3 s/30,
  e2e 4.8 s/1). The two gates that were over their class budget:
  - `psd_parity` **14.2 s -> 6.56 s**, inside the 10 s budget, so it carries the class TIMEOUT again
    and no exception. It was not decoding twice: it built a fresh `core::Project` per corpus file,
    and a project owns the `ShaderHolder`, whose first imported image compiles the three
    mesh-transform programs - MEASURED 464 ms of a 465 ms import of a 64x64 three-layer fixture (the
    second and third layer of the same file: 1.8 and 1.9 ms), i.e. 8.5 s of the gate's 11.6 s of
    import time. It now imports every file into ONE project and resets the document between files
    (object tree, then the resource trees the way `gui/res/res_ResourceUpdater`'s TreeDeleter takes
    one out), asserting both are empty before the next import and "exactly one image tree" after it.
    The goldens did not change: 19 checked / 0 failed.
  - `verify_mipmap` **26.9 s**, still over the 10 s budget, and it now SAYS SO where the checker reads
    it: `# test-budget: 40 s ...` in the first lines of `tests/verify_mipmap.cpp` (whose source moved
    out of `tools/verify_mipmap/mip_probe.cpp`, because `tools/test-rules-check.py` only reads
    `tests/<ctest name>.cpp`; the README moved beside it as `tests/verify_mipmap/`, the same shape as
    `tests/psd_parity/`). Stated, not fixed, and the reason is in the file plus the per-suite profile
    above its declaration: 18 suites, each a distinct pixel contract, 402 assertions, one process, no
    fixed sleep (suite times 0.02-5.29 s; V1 5.29, MX1 3.68, DF1 2.79, M18 2.67 s), so a 3x cut is
    deleting contracts. `tools/test-rules-check.py --timings` credits the exception; R11's remaining
    findings are pre-existing (`media_export_target` 39.1 s, `export_form` 2.1 s,
    `video_encoder_controls` 2.0 s at `-j4`). The move costs one R10 (its hand-rolled `main()` is now
    inside the scanned tree: R10 134 -> 135, the same code).
- **Measured 2026-12-08, the display platform** (Debug, this tree, `-j4`, 137 entries): **137/137 green
  in 70.99 s** with every display gate on the asserted device - display 70.95 s of proc time over 23
  entries, headless 88.42 s/84, unit 10.19 s/30. The same tree on the previous day's `xvfb-run` path:
  137/137 in 71.95 s (display 71.91 s, llvmpipe). At `-j1` the display lane is 63.13 s before and
  68.24 s after: the wrapper costs ~0.5 s a gate (a compositor + Xwayland + a 0.12 s GL probe, where
  Xvfb was ~0.17 s) and WINS it back on the pixel gates - `verify_mipmap` 30.5 s -> 22.4 s alone,
  30.95 -> 22.4 at `-j1`. Nothing else moved: no TIMEOUT, no label, no entry count. The gates'
  renderer, from each entry's own log: `AMD Radeon R9 380 Series (radeonsi, tonga, ACO, DRM 3.64,
  7.0.0-44-generic)`.
- **Parallel runs are safe, and the documented run is `-j4`** (the invocation above). MEASURED
  2026-12-07 on this tree: 131/131 in 80.0 / 78.2 / 80.0 s, three consecutive
  `ctest -j4 -LE "bench|soak|golden"` runs. The reason this file used to give for `-j1` - 18 fixed
  absolute paths (R9) - is gone: `tools/test-rules-check.py` reports R9 0 (see the debt bullet). `-j8`
  is green too (84.9 s) but is not faster, and cannot be while the display entries are serialised:
  their total is 84.9 s of an 84.9 s run, while the other 109 entries are 165.5 s of CPU that fits
  beside it (the first `-j4` run: 80.0 s of display, 116.7 s of the rest). More jobs only add starvation -
  at `-j8` `media_export_target` measures 54.1 s against 50.1 s at `-j4`, `verify_mipmap` 43.8 against
  39.7, and `export_form` 6.9 against 3.4. At `-j20` (every core busy with the suite itself) 129/131:
  `export_form` and `video_encoder_controls` reach their 10 s exceptions at 10.73 s, and NOT one
  `display` entry moves - `object_tree_panel` is 1.39 s there against 1.44 s at `-j4`, and
  `bone_polygon_index` 0.91 s. So the floor to attack next is the display total itself
  (`verify_mipmap` 39.2-39.7 s and `psd_parity` 14.0 s are 67% of it), or letting two display entries
  draw at once: `tests/support/headless-x.sh` gives every run its own display number, but the DEVICE
  is one, so `ae_display` stays a lock (AGENTS.md, "GPU runs"). `-j1`
  still passes (155.8 s) and is the slow-path check, not the recommended run. Nothing carries
  `bench`/`soak`/`golden` labels today; the documented per-integration filter
  `ctest -LE "bench|soak|golden"` keeps such work out when it lands. An encode count is a gate and not
  a bench (`media_export_target`'s fit sections assert how many ENCODES a cap costs), so no entry has
  moved behind a label: the fat was fixtures, not coverage.
- **Debt this slice did not touch** (measured by `tools/test-rules-check.py`, scheduled separately):
  133 hand-rolled `main()`s (R10, the Catch2 conversion), 14 fixed waits (R3, listed with file:line by
  the checker), 1 two-spawn test (R4: `video_encoder_controls`, and its
  two spawns are `ffprobe` calls, not app starts, so the checker's R4 count is a heuristic hit on
  `QProcess`), and R5 is **0**: the checker's one finding was the `xvfb-run -a` in
  `tests/CMakeLists.txt`, and the display classes now go through `tests/support/headless-x.sh`, which
  asserts the device (the bullet above) - so "no gate asserts the device it got" is gone, and the
  `gpu` label now means a contract that needs hardware rather than an aspiration. R6 is satisfied by construction here: registration is the
  declaration, and the configure fails on a target that bypasses it. R9 is **0**: the 18 fixed paths
  were all DATA - a label, a history-record row, a request field - and none was ever opened, so the
  ones that describe user-facing strings stay literals and say so in an `R9-ok:` comment in the block
  above the literal (the checker's docstring documents the marker; it counted 4 and they are the
  reason R9 is not "fixed" by sweeping them into a temp dir). The rest now use the test's own
  `QTemporaryDir` or `temp_util.h` path, and `export_history` creates one of its records' files so its
  `ExistsRole` is asserted in both directions. One real fixed WRITE path was not in the 18:
  `density_meter` wrote its `AE_FRAME_STATS` file to `QDir::temp()/ae_density_meter_gate.txt`, which
  two concurrent runs would share; it uses `aeTestTempPath` now. The checker skips hidden directories
  (a `.venv` under `tools/` was being counted as a hand-rolled main), which is why R10 reads 133 here
  and on the main checkout; Sunder and Mica do not move (R9 7 and 2, R3 5 and 2, R10 2 and 1).
- **While iterating, run the gate for the unit you touched**, not the suite; the suite is for the end
  of a coherent change. Focused gates are named after their source in `tests/`.
- GL/Canvas gates need a display: `tests/support/headless-x.sh -- ./build/tests/Debug/<target>`
  (that is what the `display` ctest entries run, and it prints the device it asserted). **Xvfb there
  would be llvmpipe, and it was until 2026-12-08**: Xvfb advertises no DRI3, so its GLX can only be
  software - every gate's own log said `INFO GL renderer=llvmpipe (LLVM 22.1.2, 256 bits)` on
  2026-12-07, and the 2026-11-03 note that Xvfb's client GL was radeonsi no longer held. The wrapper's
  header has the measurement and the refusal; a green `display` entry now means the pixels under a
  hardware driver, and `AE_GL_DEVICE_LOG=1` (which the wrapper exports) is what makes the gate say so.
  For a *live* session's geometry (`scripts/gui/`), `scripts/gui/gpu_headless.sh` (cage + wlroots
  headless) is still the default, and the probes still start their own Xvfb.
- `AE_FRAMEBUFFER_DUMP=<prefix>` makes the viewport write its own **scene FBO** to `<prefix>-N.png`
while that FBO is bound and just rendered — the reliable way to see what the application drew on a
session this harness cannot screenshot. A timer cannot do it (no current context → black) and
`grabFramebuffer()` comes back sheared on a fractional DPR.

`scripts/gui/run_probes.sh` runs every `scripts/gui/probe_*.sh` (globbed — no registration). Run a
  single probe directly while iterating.

## Seeing what the application prints

Qt does **not** send `qDebug`/`qInfo`/`qWarning` or QML `console.*` to stderr when stderr is a file or
a pipe — its default handler writes to the **systemd journal**:

```bash
QT_FORCE_STDERR_LOGGING=1 ./build/src/gui/Debug/AnimeEffects project.anie > /tmp/app.log 2>&1
QT_FORCE_STDERR_LOGGING=1 QT_LOGGING_RULES="qml.debug=true" ./...   # console.log is `qml`/debug
journalctl --user --since "5 min ago" | grep -i <what you are looking for>
```

Measured, same program: no env → 0 lines; with `QT_FORCE_STDERR_LOGGING=1` → 1 (the `console.info`);
with it plus `qml.debug=true` → `console.log` too. Do not set `*.debug=true` routinely: Qt's
font-database and pointer chatter buries your output.

`AE_GL_DEVICE_LOG=1` makes the GL bootstrap state its device once per process —
`GL renderer: <renderer> (vendor: ..., version: ...)`, printed from `gl::Global::setFunctions`, which is
where every GL path installs its function table. The `display` gates are wrapped with it set
(`tests/support/headless-x.sh`), which is how each one reports the device it got and how the wrapper
refuses a software one (R5); it is off by default, so the application's own startup stays quiet.

## Driving the GUI headlessly

**Default: `scripts/gui/gpu_headless.sh -- <command>`** (cage + wlroots headless) — an Xwayland
whose GL is the real GPU, and the choice for anything long or interactive. **Xvfb is the last resort
for pixels or timing**: its GLX measured `llvmpipe` on 2026-12-07 (it advertises no DRI3, so a GPU
device is ineligible for its surfaces - the 2026-11-03 note that it was radeonsi here no longer
held), and the gates themselves no longer use it at all (`tests/support/headless-x.sh`). Use Xvfb
ONLY when the answer cannot depend on filtering, pixels or timing, and never assume the renderer:
assert it with
`render_probe --require-gpu` in any scripted comparison. Cage is a **kiosk**: the command must BE the
presented client, there is no WM, and no keyboard focus. `grim` captures it.

For Xvfb, the app needs xcb and Wayland must be off:

```bash
unset WAYLAND_DISPLAY
export QT_QPA_PLATFORM=xcb QT_QPA_PLATFORMTHEME=generic
```

Both lines matter. Declaring `DISPLAY=:77` alone does **not** help: Qt prefers Wayland whenever
`WAYLAND_DISPLAY` is set, so the app quietly opens on the real desktop. And the platform theme must be
pinned: a session that sets `cosmic` makes a file dialog open through `xdg-desktop-portal` **on the
live session** while the probe waits inside Xvfb for a dialog that is not there. Only a theme with no
portal strings works (`generic`). Neither `QT_NO_XDG_DESKTOP_PORTAL=1` nor unsetting the theme helps.

### Parallel runs stall the desktop

A 12-way parallel pool of `render_probe` jobs hung the desktop: each allocates 16x-supersampled
internal buffers, so twelve at once saturate the driver and the compositor. Cap the pool at 2-4,
`nice` it, and prefer `gpu_headless` for anything long.

**`scripts/gui/_lib.sh`** provides the sandbox: `wait_ready`, `ae_guard_display` (exits 97 unless an
Xvfb serves the current display), `ae_memory_cap`, `ae_size_window`, `ae_press`, `ae_activate`,
`ae_report`, `assert_showing`/`assert_hidden`, the settings sandbox, and it **unsets `DISPLAY` and
`WAYLAND_DISPLAY` in the OUTER shell** so a leaked command cannot reach the desktop. `AE_APP` points
a probe at another build's binary (a regression A/B); the default is this tree's Debug app. `scripts/gui/`
also holds `ae_ui.py` (the AT-SPI client: `click`, `set`, `value`, `text`, `report`, `wait`,
`extents`, `focus`, `dump`, `AE_UI_ANY=1` to include items reported hidden) and `ae_pix.py` (colour
scans: `line`, `moved`, `inkcols`, `rowruns`).

Traps that have each cost a run:

- **Keyboard input needs a window manager.** Without one the window never activates and every key is
  dropped; run `openbox` inside the display and target the window with `xdotool getactivewindow`.
  Coordinate clicks and AT-SPI actions work with no WM.
- **Never guess coordinates.** Use the widget's own geometry (`xdotool getwindowgeometry --shell`); a
  click outside the window takes focus away and looks exactly like "keys do not work".
- **An AT-SPI rect for a ListView row outside the pane is a real point OUTSIDE the window.** The
  object tree's ListView keeps neighbours instantiated (`cacheBuffer`), and the row interface answers
  with its content position: measured 2026-11-23, the `legs` row sat at **y=1072 in a 900px
  window**, so `Hide legs` resolved, the computed click landed on nothing, `Right` never expanded the
  row, and the probe then hunted a child that could not exist. A probe that scrolls to a row must
  require the row centre to lie inside the dock that owns the list (measured band from
  `ae extents "Animation"`), and scroll until that holds — not for a counted number of notches, since
  row heights follow the model's lane count. `probe_weights_bake_paint.sh` implements
  `tree_band`/`row_y` this way.
- **A fixed `sleep` is not readiness.** The app is ready in ~4 s idle, >25 s under load, and a probe
  that slept started driving a 200x71 splash. `wait_ready` polls; and note that `wait_ready` does not
  mean *your* project has loaded — the GUI opens `assets/sample.psd` first.
- **`xvfb-run` DROPS every exported helper function on a dash system, so EVERY probe fails at its
  first `wait_ready`/`ae_guard_display`/`ae`** ("command not found", then "no File menu: this is not
  the application window" and a screen of FAILs). `_lib.sh` exports its helpers with `export -f`,
  which reaches a child only as `BASH_FUNC_*` environment variables; `/usr/bin/xvfb-run` has a
  `#!/bin/sh` shebang and `/bin/sh` is **dash** here, which silently discards variables whose names
  are not shell identifiers before exec-ing the probe body. MEASURED 2026-12-06. Workaround without
  touching the repo: `mkdir -p /tmp/gatebin && sed '1s|^#!/bin/sh$|#!/bin/bash|' /usr/bin/xvfb-run >
  /tmp/gatebin/xvfb-run && chmod +x /tmp/gatebin/xvfb-run && PATH=/tmp/gatebin:$PATH
  scripts/gui/probe_X.sh`. A probe that needs NO helper inside its body works either way
  (`scripts/gui/probe_key_path.sh` inlines its display guard for exactly this reason).
- **heavygate cannot run a probe at all** (same root cause, one layer up): its exclusive lane execs
  `systemd-run --user --scope`, and systemd filters `BASH_FUNC_*` out of the environment. Run probes
  directly (one at a time — they are exclusive-lane jobs) and keep heavygate for builds and the suite.
- **The session's AT-SPI bus can be missing while the daemon still runs.** MEASURED 2026-12-06:
  `/run/user/1000/at-spi/bus_0` did not exist (the directory was empty), so every Qt app logged
  `Couldn't connect to accessibility bus` and `ae`/`ae_ui.py` answered nothing — i.e. every AT-SPI
  probe fails before its first assertion. Check `ls /run/user/1000/at-spi/` before blaming the probe;
  a probe that reads the application's own log/trace (or `dbus-run-session` around the whole run)
  does not need the tree.
- **One instance at a time, with a memory ceiling.** A 15000x15000 project (~112 image layers, not
  checked in) reaches ~10 GB resident in ~80 s and stays there. `wait_ready` starts
  `ae_memory_cap` (12 GB; `AE_MAX_RSS_KB` to raise). `_lib.sh` defaults to the **smallest** `.anie` it
  can find; `AE_PROJECT` / argv choose another. Never run a suite and a probe at the same time.
- **Nothing sizes the window under Xvfb** (no WM, fresh `XDG_CONFIG_HOME`): it maps at ~795x337.
  `ae_size_window` (called by `wait_ready`; `AE_WINDOW_SIZE`/`AE_NO_RESIZE`) fixes it by geometry from
  `xwininfo -root -tree` — `xdotool search --name AnimeEffects` returns the selection owner.
- **A project opened at startup is fitted BEFORE the window geometry exists.** A `.anie` from the
  command line or a file association is loaded before the event loop delivers the maximized size, so
  `resetCamera()` saw a pre-layout widget (measured: 72x148, then 12x34) and the artwork landed tiny in
  a corner. `MainDisplayWidget::mCameraAutoFit` re-fits on every `resizeGL` until a camera gesture
  clears it; `AE_CAMERA_DEBUG=1` prints `camera fit: widget ... image ... scale ...`. **A canvas-crop
  comparison must assert the crop contains ink**: with the old fit the bake/paint probe compared a
  uniform background and its "diff > 100" check silently measured nothing. Measured after the fix:
  884x574 / 1200x1500 at scale 0.38267, the crop 14.7% ink, and the stroke test 1252 real pixels.
- **On a scaled session every AT-SPI-driven click misses**: accessible rects are **logical** pixels,
  `xdotool` moves **device** pixels. Multiply by the scale factor.
- **A dialog that opens mid-session** is "the window that was not there before":
  diff `xdotool search --onlyvisible --name .` before/after.
- **A killed app leaves a recovery copy**, and the next launch opens a modal "Recover unsaved
  project?" that swallows every click. Give probes a fresh `XDG_CACHE_HOME`.
- **A project that moved on disk makes the app start empty, silently** — assert the project is open.
- A Wayland-native window is invisible to X11 capture; a black frame means the wrong compositor.
- `pkill -f "<pattern>"` matches the shell running it: kill by PID (`pkill -a Xvfb`, `kill <pid>`).
- `import -window root` never contains the pointer; `ffmpeg -f x11grab -draw_mouse 1` does. To time
  something, record and compare frames, not one snapshot.

## Authoring probes

- **An apostrophe in a comment inside a `bash -c '...'` body ends the body there.** Everything after
  runs in the *outer* shell (with the developer's real `DISPLAY`); `bash -n` does **not** catch it.
  Grep the body for `'` after editing. When such a probe dies silently, read the app log for
  `The X11 connection broke` and then **count the argv words** (`tr '\0' '\n' < /proc/<pid>/cmdline`).
- **`ae set` writes through the AT-SPI Value interface**, which a `QLineEdit` does not have; it is
  refused and the probe carries on. Prefer a `QML` field's own marker, or a control that really is a
  value.
- **A panel readback is not the document.** A model can keep its own cached value and report the new
  number while the document kept the old one. Discriminators: an undo, or save + reopen.
- **Two runs of the SAME mode agreeing proves nothing.** The control must differ in exactly the thing
  under test.
- **A stale binary** (see Building) is the most common "it does not work".
- **`run_probes.sh` needs `PROBE_TIMEOUT` overrides** for a probe that legitimately takes longer.

## Where things live

| path | what |
|---|---|
| `src/core/` | document: `Project`, `ObjectTree`/`LayerNode`/`FolderNode`, `TimeLine`, `TimeKey*`, `CameraInfo`, `AbstractCursor`, formats |
| `src/cmnd/` | the undo stack; `cmnd::Gesture` is "one open edit"; every command is value-replayable |
| `src/ctrl/` | editors and tools: `Driver`, `TimeLineEditor`, `GraphEditor`, `ffd/`, `srt/`, brushes, `MaskEditor`, `FilterFrame` passes |
| `src/ctrl/export/` | the export engine (namespace `ctrl::exporting`): `ExportJob`, planner, renderer, sinks, output transaction + verifier, audio timeline, frame store, cap controller |
| `src/gui/` | widgets, hosts, docks; `qml/` holds the Qt Quick scenes and their view-models; `theme/` the tokens |
| `src/gl/`, `src/img/`, `src/util/` | GL wrappers, image I/O, helpers. PSD import is psd-core through `img::readPsd` (`src/img/PsdImport.h`); the hand-written reader is gone, `PSDWriter` is still this tree's export path |
| `tests/` | one gate per file, each declared and registered with ctest in `tests/CMakeLists.txt` (see "Verifying") |
| `scripts/gui/` | `_lib.sh`, `ae_ui.py`, `ae_pix.py`, `run_probes.sh`, `probe_*.sh`, `gpu_headless.sh` |
| `tools/render_probe/` | headless deterministic renderer: `render_probe --project x.anie --out dir --size WxH --frames a..b [--zoom s] [--offset px] [--metrics] [--require-gpu]`. Drives `ctrl::Driver::renderGL`, the viewport's own path, with no window and no event loop. The document instruments are `--dump-influence` (built cache hashes), `--bench-influence`, `--bone-stats` and `--dump-weights` (every authored skin record and an entry hash). **Default for any rendering, pixel or timing question: `scripts/gui/gpu_headless.sh -- <cmd>`**; `QT_QPA_PLATFORM=offscreen` is acceptable for pure logic/CLI runs but keep concurrent instances bounded. MEASURED 2026-11-03: offscreen, Xvfb and `gpu_headless` all report the same radeonsi renderer here, so the display does not decide the renderer. It prints `GL renderer: <renderer> (vendor, version)` and `--require-gpu` exits 4 on any software renderer (llvmpipe/softpipe/swrast/software): use it in every scripted comparison, never assume the renderer. MEASURED: for a uniformly scaled layer, GPU and software are PIXEL-IDENTICAL (same frame, same size, `cmp` clean); prefer `gpu_headless` for anisotropic footprints or timing. Use it instead of live playback whenever a rendering question needs frames: a software-GL run drops animation frames, so the motion disappears |
| `tools/mip_compare/` | the mip-chain study harness: builds every level five ways and measures each against the exact premultiplied area average |
| `src/gui/CommandCatalogue.*`, `src/gui/KeyRow.h` | the command catalogue `command-core` reads, its kebab ids, the id-rename table, the binding editor's accept (`applyEditedBindings`); the reader for the old `[keybindings]` group. See "Commands and shortcuts" below |
| `src/gui/qml/KeyBindingEditorModel.*` | the key-bindings form: `commandcore::BindingEditorModel` plus the category tabs, the Shift fold and the stored two-key entries |

## Commands and shortcuts (command-core)

The shared command/shortcut library (`~/dev/command-core`, installed under `~/.local`,
BSD-2) is being adopted in the steps of `docs/design/command-core-migration.md`. **Read
that note before touching keys, menus or the binding dialog.** State today (step A4):

- `find_package(command-core 0.1 CONFIG REQUIRED)` with `COMMAND_CORE_PREFIX` mirrors
  the psd-core block. **Never ask for `COMPONENTS QML`**: that component pulls
  Qml/Quick/QuickControls2 through the library. The app links `command-core::command-core`
  (static, so `ldd` shows nothing and `libcommand-core-qml.so` must never appear).
- `gui::KeyCommandMap` is still the TABLE (chords, auto-repeat, the listener lists) and
  still owns `QSettings` group `keybindings`
  (int triples, overrides only). It is no longer the dispatcher: delivery goes
  `MainWindow::keyPressEvent`/`keyReleaseEvent` -> `gui::KeyCommandDelivery` ->
  `commandcore::Dispatcher::dispatch(chord, KeyPhase)`, with `Install::Manual` and **no
  event filter on the widgets window** (Qt's focus walk already gives a text field its
  keys first; that is why the typing guard needs no heuristic here). `KeyCommandInvoker`
  is deleted.
- `gui::CommandCatalogue` is the library's view of that table AND the resolver: registry
  + dispatcher, one `CommandSpec` per key, id = kebab (`save-project`), category = the
  map's group token, default chord = the shipped `KeyBinding`, plus the `IdMigration`
  list and `LegacyBindings` (the old INI translated entry by entry). `attach(map)`
  subscribes one handler per command (the map's listener lists, read at dispatch time)
  and publishes the bindings IN FORCE as registry overrides. Since A4 the binding editor
  writes the REGISTRY, so a rebind is live on the next key by itself;
  `MainMenuBar`'s post-dialog `syncBindings()` is only the belt, and it MERGES - the
  table is the authority for the commands it declares, so a key set on a menu-only
  command (a command with no key-table row) survives it. A5 replaces that bridge with the
  store.
- The repeat policy is DATA: `move-canvas`, `rotate-canvas`, `save-project` declare
  `repeats = false` (the old `disallowedRepeats` list in `MainWindow` is gone), and the
  125 ms throttle is `Dispatcher::repeatDelayMs` from the same
  `generalsettings/keybindings/keyDelay` setting (re-read on
  `onGeneralSettingsApplied`).
- A release ends the command the pressed KEY armed, not the chord it spells now
  (`Shift+Space` released after Shift is a bare `Space` release). A two-key binding has
  no chord form (the library models one combination): it is published as explicitly
  unbound and `KeyCommandDelivery` completes the sequence app-side.

- **THE BINDING EDITOR IS `commandcore::BindingEditorModel` SINCE A4** (it derives from
  it, `gui/qml/KeyBindingEditorModel.*`): rows, categories, the filter, the conflict
  sentence and EVERY capture rule are the library's. Do not add a second rule beside it.
  What the app adds is only what the library cannot know: the category tabs (a filtered
  list has no group list), the Shift-symbol fold a Qt key event needs before it is a
  chord, the key vocabulary (`ctrl::KeyBinding::isValidBinding()` - the library's
  `Chord::isValid()` is "key != 0", so a bare modifier would otherwise be captured as a
  binding that can never fire), and the stored TWO-KEY entry, which has no chord: the row
  prints the app's own `KeyBinding::text()` ("Ctrl + Q, P") and reports `sequence`, not
  "Not set". Capturing a chord replaces it, Delete clears it; the form cannot CREATE a
  sequence any more (one combination per binding). Editing the table directly no longer
  changes what a key does - only the registry does.
- **The dialog is a transaction**: it snapshots `registry->overrides()` on open, mirrors
  the CHANGED commands into `KeyCommandMap` (`CommandCatalogue::applyEditedBindings`) and
  persists `[keybindings]` on accept, and puts the snapshot back on reject (`done()` is
  the one exit). The unchanged test is the OVERRIDE MAP, because an absent entry (shipped
  chord) and an engaged empty one (explicitly unbound, which is how a two-key entry is
  published) are different statements with the same value - a chord comparison erases
  two-key entries. A menu-only command's key is registry-only until A5's store persists
  it; a test asserting it survives `syncBindings` is what guards that seam.
- `AE_KEY_TRACE=1` turns on the dispatcher trace (`key: chord Ctrl+Z (press) -> undo`),
  which is the instrument when a key "does nothing"; no accessibility tree is needed.
- **ONE id space since A3.** The header menu's rows name CATALOGUE ids: `src/gui/qml/HeaderBar.qml`
  says `commandId: "new-project"`, the same string a key resolves to and the settings file stores.
  `gui/MenuCommandTable.h` declares every menu command (id, title, category, checkable) that the
  key table does not, and `gui::MenuCommand` is a thin adapter over a catalogue id: `text` is the
  spec's title, `enabled`/`checked` are the registry's `CommandState` (`MainWindow` pushes the
  truth), `shortcutText` is `Dispatcher::chordTexts(id)` (the EFFECTIVE binding, so a rebind shows
  at once), `trigger()` is `Registry::execute(id)`. A shared command (undo/redo/save-project) gets
  NO menu body: its key listeners are the body, so one activation runs one verb. `HeaderMenuItem`
  draws the chord column from `shortcutText` (text, never a QML `Shortcut` - the header takes no
  focus). `registry->execute()` flips a checkable command's `checked` before the body runs; the
  window's read-back (`updateLayoutButtons`) is the correction the scene sees. The id table's third
  column is now only the record of which rows were joined; `tests/command_menu_ids` cross-checks it
  against the menu table. Titles/categories for the shared three: `Undo`/`Redo` in `edit`,
  `Save project` in `file`; the key table reads them from the menu table (and `Hide/Show docks`
  moved to `view`, so there is no catch-all `general` group).
- The key table's settings file is `QSettings(IniFormat, ...)` = `<org>/<app>.ini`;
  everything else uses plain `QSettings()` = `<org>/<app>.conf`. Two files. And
  QSettings QUOTES a comma string (`Undo="85, 1, -1"`); an unquoted value reads back as
  a QStringList whose `toString()` is empty (silently the shipped default).
- Gates: `tests/command_catalogue` (A1: both-way table identity, every default chord
  parsed by `Chord::fromString`, a synthetic old INI through `LegacyImport`, the
  `IdMigration` path, save/reload), `tests/command_dispatch` (A2: every shipped key runs
  its own command once, the three hold commands, the throttle, the Shift fold, a text
  field and a dialog keeping their keys, a stored rebinding and the two-key form, a
  release ending its key's command), `tests/command_menu_ids` (A3: every QML `commandId`
  literal is a catalogue id, every row's shortcut text is the dispatcher's effective
  chord - a two-key binding prints in the key table and has no chord, so a column fed
  from the table fails - each row's category is its menu's, one spec per id, and a row
  runs its command once), `tests/binding_editor` (A4: every catalogue command has a row,
  the library's capture rules, a captured chord firing on the next dispatch - with a
  table-only edit as the CONTROL, since that is the pre-A4 shape that did not resolve - a
  captured `Shift+]` folding onto `]`, the accept mirroring only changed rows and
  round-tripping the ini, a two-key entry shown and preserved, a menu command's key
  surviving the resync, and the real scene switching rows and writing them from a key in
  its field) and `scripts/gui/probe_key_path.sh` (the live path, read from the trace; it
  needs no AT-SPI).

## Document and edit model

Every state the document holds must be reproducible by replaying the undo stack:

- `Base::undo/redo` rebuilds from the values the command carries — never from the editor that made it.
- An iterative solver that must not mutate the document works on scratch and commits one command
  (`ctrl::pose::BoneDynamics` is the reference).
- **One gesture = one command**, rewritten in place while `Stack::isModifiable` holds. `cmnd::Gesture`
  is that shape; `tests/cmnd_gesture.cpp` pins it.
- One undo step **per gesture**, not per sample: a drag rewrites its command.
- Format versions gate structures: never patch a header to claim a newer version on an older file —
  other structures are version-gated too (`tests/roundtrip_main.cpp` writes fixtures).
- **A render unit names its node.** `core::Renderer::SortUnit` carries
  `ObjectNode* node`; `ObjectNodeUtil::collectRenderUnits` fills it at every push
  (clippees included). The visual-selection pick uses it to select the row it
  hit; `tests/object_tree_model` gates that the node is the unit's
  renderer/timeline owner.

- **A channel's base value is DATA, and the serializer asks a different question from the
  UI.** `ChannelTrack::hasAuthoredData()` is "a key, or a base that is not the channel
  spec's default"; `TimeLine::serialize`/`serializeTypeCount` use it, because a key-only
  test silently dropped every UNKEYED edit from a save (a layer moved without a key
  reloaded at the origin, an unkeyed 50% opacity at 100%; found by the visual-selection
  fixture, whose right half rendered blank without the fix). `isEmpty()` keeps meaning
  "no explicit keys" and drives lanes, property dots and `TimeLine::hasChannelKeys` -
  overloading it made a base-valued channel read as keyed and broke four Release model
  tests. A default base still writes nothing, so a fresh layer grows no tracks:
  `tests/channel_timeline` [3b] pins the values surviving, the keyless `isEmpty` staying
  true, and an empty vs default-valued timeline producing identical bytes.

- **The wave's SHAPE is state, not channels.** Speed, crest, the dual wave's angle and
  scale and ripple-vs-sway live on the property's `StateTrack` (`core::WaveStateKey`) -
  the object `TimeKeyBlender::blendWaveKey` samples and the wave pass receives - while the
  five graph channels are separate value tracks beside it - so `assignWave()` keeps
  writing CHANNELS only and `KeyAccessor::assignWaveShape()` writes the WHOLE state in
  one undo step (the shape `assignBlurDirectional` gives a `BlurStateKey`); the four
  scrubbed rows preview live through the same command (`previewWaveShape`).
  MEASURED 2026-12-09 before the fix: `setWaveSpeed(3.0)` left
  `current().wave().speed()` at its preset 0.4 - the field moved and the render did not.
  The write lands on the BASE state, or on a state KEY at the playhead when the track
  carries state keys: a project migrated from the legacy bundle keys (pre-0.23) has one
  per old wave frame, and `sampleState` takes that key over the base, so a base write
  there is shadowed and moves nothing. Gates: `filter_wave_shape_pixels` (one pixel case
  per field: a preview step moves pixels, the release renders exactly like the last
  preview, one undo restores the frame byte-for-byte) and `inspector_live_scrub`
  [12]/[13] (the base-state and the migrated-key destinations, one undo each). The
  shared fixture draws STRIPES for this file: a UV displacement of uniform white is
  white, and on the solid fill a crest step measured 0 pixels.

- **The worker pool's WORKERS die before the document; its QUEUE outlives it.**
  `Project` declares `mParalleler` before `mObjectTree`, so reverse-order
  destruction freed the tree first, and a running `BoneInfluenceMap::build`/FFD
  task read freed nodes (MEASURED: a Release `weight_selection` segfault in the
  build thread during `TimeLine::~TimeLine`, with cores). `~Project` calls
  `Paralleler::stopWorkers()`: the worker threads join while the document is
  alive, but the `TaskQueue` stays, because the document's `BoneInfluenceMap`s
  cancel their queued tasks (`Paralleler::cancel` -> `TaskQueue::removeAll`)
  while they destruct. Freeing the queue first crashed 30/30 the other way.
  `TaskQueue::waitPop` marks the popped task RUNNING under the queue lock, so a
  pop cannot slip between `removeAll` and the task's destructor (lock order
  queue -> task in both places). Stress: Release `weight_selection` 30/30.

- **Audio tracks are format 0.26 and live in the project.** `Project::pConf`
  (the playback dock's `std::vector<audioConfig>`) is written as an "AUDI"
  block after the global block: a QDataStream payload (pinned `Qt_6_0`,
  little-endian) with a count and each track's name, file, playback/export
  switches, volume and frame span. A <= 0.25 project has no block and still
  reads its optional `.aemus` sidecar (the pre-0.26 storage) in the Project
  constructor; a 0.26 save therefore MIGRATES a sidecar's tracks into the file.
  `tests/audio_project` pins the round trip, the tag, the sidecar path and a
  corrupt count's refusal. The old sidecar Save/Load buttons remain an explicit
  export/import, not the project's storage.

- **Derived state never gates loading.** Format 0.21 stopped persisting the bone influence cache:
  `ProjectLoader` rebuilds every `BoneKey`'s maps after the ID solver (every loader path, not just
  the GUI), and the reader discards a <= 0.20 section with `Deserializer::skipBytes`. A persisted
  derived block must carry a tag and a byte length so an unknown version is skipped and recomputed,
  never failed. See `docs/design/skeletal/influence-cache-plan.md`.
- **Authored skin weights are format 0.22 and per bone, not per vertex.** `core::SkinWeights` lives on
  the BoneKey owner node and holds a `NodeWeights` record per influenced node; a `BakedBone` record's
  **presence** is the Baked state (an empty entry list is baked-to-zero, not Envelope). Entries are
  sorted/sparse; the build walks them as a cursor. `Bone2::boneId()` is the stable identity (process
  counter + `reserveBoneId`, preserved by copies/shadows; the influence map's uint8 index stays tree
  order). `SkinWgt_` is a length-checked block inside every `ObjNode_` block; descendant node refs go
  through `orderIDData`; a save keeps the bake-time mesh signature (refreshing it would hide the mesh
  change the warning exists to report) and drops only null-node records. `tests/bone_ids`,
  `skin_weights`, `weight_bake`, `weight_roundtrip`.
- **A bake must be bit-identical to the envelope at the bake frame.** `SkinWeights::bakeBone` transforms
  the mesh's 2D position (z = 0) with the same matrix `BoneKey::updateCaches` builds and evaluates
  `BoneShape::influence`; the build's baked branch pushes the same floats in the same bone order. The
  baked field is snapshotted before the worker task starts (the document can change mid-build), and a
  record with no baked bones takes the old path with no copy. `ctrl::bone::BakeWeightsCommand` is a
  value replay with one-step undo; a bake merges ONE bone into the node's record and never drops the
  node's other baked bones; `bakeBoneFields` refuses when every BoneKey of the owner lacks the same-id
  bone or has different authored geometry, naming the frame. `weight_bake` pins all of it.
- **One authored field serves every frame of the owner.** `Project::onSkinWeightsModified` →
  `BoneKeyUpdater::onSkinWeightsModified` resets **all** BoneKeys of that owner; a pose/move event
  rebuilds only one key and would leave other frames showing the old paint. `DriverHolder` also
  connects it to `Driver::updateSkinWeights`, which marks ONE re-blend for the next paint (and repaints)
  without calling the editor's updateEvent: a key event there would recreate the mode and end the
  stroke that asked for it.
- **The mesh signature is TOPOLOGICAL (vertex count + index buffer), not positions/uvs.** The storage
  key is the vertex array POSITION, so moving a vertex or editing a uv keeps the mapping and must not
  warn; only a reorder/insert/remove does. A structural edit is remapped in the same undo step by
  `ctrl::bone::createMeshWeightsRemap`: survivors keep their value at their new index, a removed
  vertex's entries are dropped, and a split centre interpolates from the two vertices of the old edge
  (the old edge set is captured before the geometry runs; the signature is hashed from the faces'
  current indices because `mesh_Notifier` rebuilds the GL index array after the macro). The mesh modes
  push it after the geometry command; `weight_paint_commands` pins the shift and the 0.2/0.8 -> 0.5
  split. A save still keeps the bake-time signature. **A grid regeneration is remapped too**
  (`core::GridWeightsRemap`, called from `ImageKeyUpdater`'s own command): a cell-size edit, an image
  replacement and an external reload all rebuild the ImageKey's grid, so each new vertex is placed in
  the old triangle containing it and takes the old field's barycentric interpolation, with a neighbour
  fill for vertices outside the old coverage. It only touches a record whose signature is the OLD
  grid's and whose owner reads this ImageKey at a bone frame (a MeshKey, or another image key with the
  same topology, is not identity). The new count/signature lands in the same undo step.
- **The rest rig is `core::Skeleton`, not a key (format 0.27, display 0.28, IK weight 0.29).** One per owner, outside the TimeKey
  maps: a `Bone2` rest tree, the owner's `SkinWeights`, and per-bone `ChannelTrack`s addressed by
  `boneId` plus a runtime slot (`TimeKeyType_Skeleton` is the timeline key type of those channels, not
  a `TimeMap_`). `TimeLine` writes a `Skel____` block (EIGHT-byte signature) and skips the legacy Bone/
  Pose maps; `Skeleton::samplePose` writes the sampled values into the existing `PoseKey::Data`
  snapshot, so the palette/renderer boundary is unchanged. `Bone2` gained `mTranslate`, `mScale`
  (x along the bone, y across), a 2x2 `mWorldLinear` and root rotation; its
  `aAnimationVersion` gates the new serialized fields (skeleton block version 3
  added translation/scale, 4 IK, 5 names, 6 limits, 7 copy rotation, 8 presets,
  9 named rest variants and their switch, 10 stable variant ids, 11 IK poles,
  12 stable-id bone visibility/lock, 13 per-effector IK/FK weight),
  so legacy BoneKey/PoseKey blocks and every in-tree skeleton layout keep their
  own payload. **A per-bone scale vector cannot compose through a rotated parent**: `updateWorldTransform`
  composes the full linear part (`L = L_parent * R(localAngle+rotate) * S(scale)`) and uses the
  legacy expression unchanged while no scale is authored, which is why existing renders stay
  bit-identical. A dual quaternion is rigid, so `PosePalette::hasScale()` makes `MeshTransformer`
  take the MATRIX (LBS) variation: the same `BonePalette` block carries one `mat4` per bone
  (256*64 = 16384 B, the guaranteed block size). **The matrix upload must be packed to 16 floats per
  bone**: `sizeof(QMatrix4x4)` is 68 in Qt 6 (16 floats + a flags member), so uploading a
  `std::vector<QMatrix4x4>` raw shears every bone after the first - `PosePalette::packedMatrices()`
  is the upload form, and `tests/mesh_palette_block` compiles the matrix block and skins bone 200.
  The pose tool's `PoseEditMode_Scale` (`ScaleBoneMode`) drags in the pressed bone's frame - along
  stretches Scale X, across squashes Scale Y, with the rest length and envelope radius frozen at
  the press - and writes both channels as ONE command; a legacy PoseKey rig refuses the mode.
  `PoseEditMode_Translate` (`TranslateBoneMode`) is the per-bone position gesture a control bone
  needs (a parentless bone's tail does not move when it rotates): the world drag maps back through
  the bone's linear part and writes Position X/Y as ONE command. **IK is rest data and evaluation,
  never a channel**: `Bone2::mIkTargetBoneId`/`mIkChainLength` (skeleton block version 4) name a
  target bone and a chain; `Skeleton::solveIk` runs FABRIK on the sampled pose (a parentless root is
  the fixed BASE, not a segment, so chain 1 is the aim case) and turns each segment toward its
  joint. Turning the constraint off restores the FK pose exactly. `ikTargetIsValid` is the one
  rule the solver and the authoring mode share (not self, not a chain member, not a descendant).
  **An optional IK pole chooses the bend branch**: after FABRIK, intermediate joints on the
  wrong side of the base-target line are reflected through it (segment lengths and reach stay
  exact); a straight chain is seeded toward the pole before solving. The pole cannot be the
  target, a chain member or an effector descendant (`ikPoleTargetIsValid`).
  The Bone tool's `BoneEditMode_Ik` (`bone_IkMode.cpp`) assigns by clicking the effector then the
  target (chain from `BoneParam::ikChainLength`, `ToolViewModel::boneIkChain`), and a right click
  clears; the panel's precise Target chooser calls the same `SetIkConstraint` command, and
  the Chain row updates an existing assignment immediately.
  `ikTargetIsValid(effector, target, prospectiveChain)` validates the chain being assigned,
  not the old constraint (a fresh effector has no old chain), so future ancestors are refused.
  `SetIkConstraint` is one undo step. FK rotation gestures REFUSE a bone whose active
  effector weight is above zero - the sampled rotation already comes from the solve - and
  `TransBoneMode` logs why; the pull/erase brushes skip those bones. **The round trip between two falls under one guard**: a drag's own
  timeline event reaches `Driver::updateKey` (the GUI's `DriverHolder` forwards it) and calls
  `PoseEditor::updateEvent` - `Driver::updateCursor`'s `mOnUpdating` scope keeps the common path
  out, and `pose::IMode::isEditing()` covers an announcement from outside it. Gates:
  `tests/pose_driver_drag` (press + two moves through the real Driver, one command, one undo),
  `tests/bone_ik_mode` (the real editor), `bone_scale_render` (an IK constraint changes the
  rendered frame and clearing it restores it byte-for-byte), and the IK/translate sections of
  `skeleton_animation`/`pose_skeleton_editor`.
  **IK/FK weight is an animatable effector channel (block v13 / format 0.29).**
  `Channel_IkWeight` defaults to 1; zero skips IK and leaves FK bit-exact, one keeps the
  historical vector-delta solve unchanged, and an intermediate value blends each segment's
  WORLD angle from FK to FABRIK before deriving its local rotation under the blended parent.
  `Skeleton::ikWeight`, `isIkDriven(id,time)` and `ikEffectorFor(id,time)` are the time-aware
  queries; Pose modes use them, so zero weight releases FK gestures and handle dragging.
  `Bone2::ikWeightRuntime` is projected (not serialized) for overlay/outliner reads. The Pose
  panel's IK Weight field writes the semantic channel through the ordinary auto-key policy;
  presets store the weight under the v13 gate. Gates: `skeleton_animation` (0/0.5/1,
  interpolation, round-trip/preset), `pose_keying`, `pose_skeleton_editor`, `tool_view_model`,
  `tools_panel`, `bone_overlay_visual` and the pixel-exact 0/partial/1 cases in `bone_scale_render`.
  **A per-bone rotation limit is rest data and a hard clamp** (`Bone2::setRotateLimit`, block
  version 6): the sampled FK rotation is clamped before the world update and the solved
  rotation is clamped again after IK (`Skeleton::applyRotateLimits`), so an over-bent chain
  misses its target honestly. The panel authors degrees; `SetRotateLimit` is rewritten while
  the stack calls it modifiable, so a slider drag is one undo. **Copy rotation follows a
  WORLD angle** (`Bone2::setCopyRotation`, block version 7): the solve runs after IK and
  before the limits, blends from the bone's own FK value by weight (not from the previous
  pass: 0.5 must mean 0.5), and three passes settle a follow chain. `copyRotationTargetIsValid`
  (no self, no descendant, no cycle) is shared by the solver and the editor; the Follow row
  is a None + bone-name chooser plus Weight/Offset. **Reparenting is world-preserving**
  (`bone::ReparentBone`): the command detaches the rest bone (from a parent's children or the
  skeleton's top list), re-attaches it, and re-derives the local geometry from the captured
  world rest transform; undo restores the old parent and the captured local fields through
  `Bone2::setLocalGeometry` (authoring goes through `setWorldPos`, which re-derives). The
  editor wraps it in the bone Notifier so the envelope and the influence caches rebuild; a
  new parent may be none or a bone outside the moved bone's subtree. The Parent chooser
  shares the rig's bone list with Follow. The rig outliner
  (`BoneEditor::boneRows`/`selectBone`, `ToolBoneListModel`) is the selection surface;
  `Bone2::mName` + `Skeleton::boneLabel` name a bone, and `RenameBone` is one undo step.
  **Rest bones have precise numeric transforms.** `BoneEditor::selectedRestTransform`
  publishes world Position X/Y and local Rotation; world edits derive polar locals once
  and `bone::SetRestTransform` replays those exact locals (root position preserves angle).
  Each field scrub rewrites one command, refuses non-finite values, and uses the bone
  Notifier to rebuild envelopes/influence without creating animation keys.
  **Envelope radii are numeric too.** `selectedBoneEnvelope`/`setBoneEnvelope` edit both
  `Bone2::range` ends and components through `bone::SetBoneEnvelope`; fresh child bones
  can gain an envelope, negative sizes clamp to zero, and parentless controls refuse.
  **The Pose tool has the same outliner, read-only.** `bone::RigBoneRow` is the shared row
  shape; `PoseEditor::boneRows` walks the sampled scratch pose (so it follows the playhead
  variant), `selectBone` mirrors into `pose::IMode::focuser()`, and the selection survives a
  mode rebuild while that bone exists. `Driver::poseEditor()` exposes it; `ToolWidget`
  fills the same `ToolBoneListModel` and hides rest-name/constraint/socket controls in Pose.
  Gates: `pose_skeleton_editor`, `pose_driver_drag`, `tool_view_model`, `tools_panel`.
  **Bone visibility/lock is stable-id rig data (format 0.28, block v12).**
  `Skeleton::mBoneDisplay` stores `{hidden,locked}` by `boneId`, shared by every rest
  variant and copied/serialized with the rig; old blocks default visible/unlocked.
  `projectBoneDisplayState` projects effective hidden state (parent inherited) and lock
  onto runtime `Bone2` flags on the authoring rest tree and every sampled pose. Those
  flags are NOT Bone2-authored fields and are not serialized there. `bone::Renderer`
  and `Focuser` skip hidden bones; the renderer also drops their constraint links and
  influence wash, while Focuser skips locked bones. `SetBoneDisplay` is one undo step;
  both BoneEditor and PoseEditor expose it, and Driver/ToolViewModel/ToolWidget route
  the shared outliner eye/lock buttons. A locked/hidden bone refuses precise rest/Pose
  writes; Pose Rotate/Move/Scale/Pull/Erase and whole-pose writes skip it. Legacy PoseKey
  rows expose `displayEditable=false`. `tests/bone_display` pins round-trip/copy/variant
  sharing, inherited visibility, undo/protection, hit/render behavior and Driver routing;
  `tool_view_model`/`tools_panel` pin roles, disabled fields and the accessible buttons.
  The outliner header's Show all / Unlock all / Hide unselected actions are ONE macro each,
  routed through both editors and the Driver; `bone_display` pins whole-set undo/redo and
  Pose multi-selection preservation. Editor-refresh
  listeners hold a `LifeLink::Node`, so undo/redo after the tool editor is destroyed still
  replays the document command without calling a dead editor. `tools_panel` also has
  offscreen review captures: `AE_TOOLS_PANEL_SHOT=<file> AE_TOOLS_PANEL_SHOT_MODE=pose|bones`.
  **Pose multi-selection is ordered and persistent.** Plain canvas press replaces,
  Ctrl-click toggles, Shift-click selects an inclusive outliner range (Ctrl+Shift unions),
  and the last clicked bone is primary for the precise fields. The outliner is Tab-focusable
  with arrows/Home/End and Enter/Space; its rows expose an accessibility press action.
  `Focuser` keeps selection links in click order; `PoseEditor` mirrors that order into
  `mSelectedBoneIds` and restores it on mode rebuilds. Rotate applies one frozen angular
  delta to the selected FK set; Move solves each selected origin's local translate
  parent-first through its OWN inverse `worldLinear`, giving a selected parent and child
  the same world displacement; Scale uses the pressed frame with each bone's own rest
  length/thickness. Every gesture is one `SkeletonPoseCommand` (legacy rotation uses
  `RotateBoneSet`). IK members are skipped by Rotate/Scale; Move resolves effectors to
  their target and deduplicates. The panel publishes the count/rule and names the primary.
  **Pose onion skin samples the real evaluator.** `PoseParam::onionSkin` plus before/after
  counts (0..5) make `PoseEditor::renderOnionSkin` sample neighboring `TimeInfo`s through
  `Skeleton::samplePose`, draw them with `Renderer::setShadow`/distance opacity, then
  re-sample the current frame so neither the scratch nor `runtimeVariant` stays on a ghost.
  Ghost poses are cached by rig revision/frame/range/counts; a revision rebuilds them and a
  repeated paint is byte-identical. Ghosts author no keys; `tests/pose_onion_skin` pins
  visible geometry, no key changes, zero-count identity, cross-variant restoration and
  cache reuse/invalidation.
  **Pose copy/paste is selection-aware.** `PoseEditor` keeps a target-local
  `QMap<boneId, Skeleton::PoseValue>`; no selection copies the whole evaluated pose, while
  a selection copies only editable FK bones. Paste intersects that buffer with the current
  editable selection and writes the copied transform values (plus IK weight for an
  FK-released effector) through ONE `SkeletonPoseCommand`.
  IK-driven bones and legacy PoseKeys refuse; changing target clears the buffer so local
  bone ids never cross rigs. `tests/pose_skeleton_editor` pins five-value paste, one undo,
  whole-pose-to-selection scope, mismatch refusal and legacy refusal.
  **The selected pose bone has precise channel fields.** `PoseEditor::selectedPoseChannels`
  reads the sampled scratch; `setSelectedPoseChannel` writes an absolute
  `SkeletonPoseCommand` (rotation is radians in the document, degrees in the panel) and
  reuses that command while the stack calls it modifiable, so a scrub is one undo. New keys
  and their values land together. IK-driven bones are read-only with the target/control
  explanation; legacy PoseKeys refuse rather than dropping transform channels.
  `SkeletonChannel.h` holds the semantic ids so `ToolViewModel` stays widget-free and does
  not include the document-heavy `Skeleton.h`.
  **Skeletal value edits obey global auto-key.** Rotation is one property; Position X/Y
  and Scale X/Y are grouped properties. Off + never keyed edits the base; on creates the
  playhead key and value together; any existing key in the property always keys with auto-key
  off. Canvas Rotate/Move/Scale, Pull, Erase and precise fields share the rule through
  `keying::createsKeyOnEdit(Skeleton...)`; one mixed multi-bone gesture can write bases and
  keys in ONE `SkeletonPoseCommand`. Its edits carry `writesKey`/`hadTrack`, and undo removes
  a newly authored default-only base track through `Skeleton::removeTrack`. Explicit pose
  commands (preset/key/reset/paste) still force keys; legacy PoseKeys have no per-bone base
  channels and keep whole-pose keys. `ToolWidget` injects `ViaPoint::autoKey()` into
  `PoseParam`, and changing it rebuilds the editor. `tests/pose_keying` pins static base
  edits, auto-key, already-animated properties, X/Y grouping, mixed selections, canvas
  modes, undo/redo and per-channel rest fallback. Sampling reads each channel's own track
  before its rest fallback, so authoring Position cannot reset an unauthored rest rotation.
  **The rig overlay uses the live theme.** `bone::Renderer` draws a translucent hierarchy
  fill with a contrasting under-stroke, separate selected/focus rings, a diamond for
  parentless control bones, a bone-hue influence wash and a theme-aware brush ring. The
  old hardcoded lavender/pink is gone. `tests/bone_overlay_visual` samples both themes and
  writes review captures. **Constraint links share that overlay**: `renderBones(QList)`
  resolves the whole rig by `boneId` and draws IK target lines/rings, pole guides,
  weighted follow curves and rotation-limit arcs beneath the bones. An unreachable IK
  target uses warning ink. `Bone2::ikTargetReachable` is the shared reach rule (a
  parentless root is the fixed base); Bone and Pose outliners use it for an `IK!` chip,
  including a missing target. `BoneParam`/`PoseParam::showConstraints` are independent,
  exposed by the Tools panel's Show constraints row and applied by every bone/pose mode.
  `setConstraintsVisible(false)` is the exact renderer control; the visual gate checks
  each guide, the warning state, both themes and the off/on diff.
  **An IK-driven bone is a HANDLE**: the pose tool's Move gesture pressed on it translates
  the constraint's TARGET (`Skeleton::ikEffectorFor` finds the effector whose chain owns the
  pressed bone) and re-samples the scratch, so the hand follows the cursor; the Rotate
  gesture still refuses the same bone. **The object tree draws the rig badge**: the model's
  `HasRigRole` (a non-empty Skeleton or a legacy BoneKey) feeds `TreeRow.hasRig`, a bone disc
  in the icon slot; `tests/object_tree_model` gates the role. **Pose presets are data on the
  Skeleton (block version 8)**: `capturePosePreset` samples the evaluated pose (constraints
  included), `AddPosePreset`/`RemovePosePreset` are library commands, and Apply writes one key
  per channel through `SkeletonPoseCommand` with the values COPIED into its edits (deleting
  the preset afterwards does not break the undo). The Pose panel's section is a chooser +
  Apply/Delete + a name field + Save; the model's `posePresetNames` is a list of
  `{label}` maps because `AeComboBox` reads `label` (a bare string is an undefined label -
  the same rule for the Follow/Parent choosers' options). **Key whole pose** materialises
  every AUTHORED channel's sampled value at the playhead through one `SkeletonPoseCommand`
  (it keys the animation streams, never every possible channel); its inverse, Reset pose,
  writes every authored channel's REST value (rotation = the rest bone's own rotate,
  position 0, scale 1) in the same shape. **Update from current pose** re-captures into the
  selected preset's VALUES (`Skeleton::replacePosePreset`, the name is kept and another
  preset's name is refused) through `ReplacePosePreset`, one undo; the pose panel puts it and
  Delete in the "More pose actions" overflow behind Apply. **A SOCKET is a binding whose node
  is OUTSIDE the rig's subtree** (`BoneEditor::socketSelectionToBone`, block layout unchanged):
  `TimeKeyBlender::getRelativeMatrix` now answers `ownerWorld^-1 * nodeWorld` when the parent
  is not an ancestor (the ancestor walk is kept bit-identical), and `Skeleton::updateCaches`
  rebuilds the binding caches even when the influence target list is empty - a rig with only
  sockets has no influence target. The socket action refuses the owner and its ancestors and
  binds the object tree's selection as one undo step; `tests/bone_socket` pins the matrix and
  the unbind path. **Duplicate bone** (`bone::DuplicateBone`) clones the rest SUBTREE with
  fresh `boneId`s, keeps no channels and no node bindings, and remaps an internal IK/copy/pole
  target to the copy; like a duplicated node, the command owns the copy only while detached.
  The copy is read AFTER the wrapping macro closes (a push inside a macro executes at
  `endMacro`), which is why the editor selects it after the scope.
  **Named rest variants are full alternate `Bone2` trees on the same Skeleton (block
  version 11)**: `std::vector<RigVariant>` owns each tree exclusively (Qt `QVector` cannot
  hold a move-only owner), base is permanent at index zero, and one step-held integer
  `ChannelTrack` at timeline slot zero selects the runtime variant by STABLE VARIANT ID,
  never list position. Inserting/removing a middle row cannot retarget animation. Bone
  channels remain keyed by `boneId` and are shared across variants; a bone absent from one
  variant simply has no consumer there. `Skeleton::samplePose` pairs the sampled channels with the
  selected rest tree and runs that tree's IK/limits/follow links; `Driver::updateFrame`
  rebuilds influence/binding caches before blending whenever the runtime variant changes.
  Pose-shadow reuse compares the shadow's `Bone2::origin()` as well as topology/ids:
  variants intentionally share ids, and reusing a base-origin shadow with another
  variant's bind geometry deletes the artwork.
  The Pose tool follows the playhead's variant and keys the switch through
  `SkeletonVariantCommand`; the Bone tool can open any variant, duplicate/rename/remove
  it, and edit its rest geometry. Library commands carry detached `BoneKey::Data` values,
  so undo never borrows a live tree. Node duplication copies every variant and remaps
  bindings in all of them. `tests/skeleton_animation` §16 pins the model/serialization,
  `bone_ik_mode` the Bone editor commands, `pose_skeleton_editor` the switch key, and
  `tool_view_model`/`tools_panel` the shared chooser.
  **Legacy multi-`BoneKey` timelines stay legacy.** Their PoseKeys belong to individual
  BoneKeys and can carry independent streams for the same `boneId`; variants share one
  stream, so merging would blend variants or require baking. The Bone panel shows a
  legacy warning card and hides rest-only tools (rename, variants, constraints, socket,
  duplicate) instead of offering a lossy conversion. A future explicit migration must
  bake with consent or add per-variant channel overrides.
  **Rig health is read-only.** `Skeleton::validationIssues()` reports invalid/duplicate
  ids, duplicate names, non-finite transforms/channels, broken IK/pole/follow links,
  cycles/weights, bad limits, short chains, over-cap variants, missing variant selectors,
  orphan channels and stale presets. `BoneEditor` forwards it; `ToolWidget` maps severity
  and bone id into `ToolViewModel`; the Tools scene shows a compact status/list and an
  issue's accessible press selects its bone. It never repairs data. Gates:
  `skeleton_animation` §17, `bone_ik_mode`, `tool_view_model`, `tools_panel`.
  A single legacy `BoneKey` + PoseKeys converts **after `IDSolver::solve()`** in
  `ProjectLoader`, never inside `TimeLine::deserialize` (the solver still holds child-attachment
  lambdas; deleting then crashes). The migrated render is byte-identical on pagedoll/dinner frames 0-4.
  `Skeleton::bindFrame` is the mesh frame the influence field is built against, not the playhead;
  `copyContents`/`copyKeys` copies the rig and its channels for a duplicate. The timeline draws ONE
  summary `Skeleton` lane (a union of the per-bone keys); the graph lists the per-bone channels.
  `bone::rigOwnerOf`/`commonRigOwner` treat a non-empty skeleton as a rig owner, and
  `paintTargetSet`/`computeWeightState` have skeleton overloads using
  `Skeleton::collectInfluenceTargets` (not the legacy walk); `bone::KeyOwner.skeleton` keeps the
  bake/paint on the rig's bind frame. `tests/skeleton_animation` gates channels, legacy conversion,
  the pose command (including the scratch lifetime), copy, graph channel read/write, nested
  ownership and timeline slots; `tests/pose_skeleton_editor` drives the real PoseEditor's
  Focuser/TransBoneMode through a press/drag on a rest rig and undoes after the editor (and its
  scratch PoseKey) is gone. `roundtrip` and the render A/B gate the save path.
  `docs/design/skeletal/skeleton-animation.md` is the design.
- **Duplicating a node copies authored weights, with the node pointers remapped.** `DuplicateCommand`
  records source->copy while it builds the subtree: an internal rig owner's records are re-pointed at
  the copy's descendants (a record for a node outside the copied subtree is not copied), and every
  ancestor owner ABOVE the subtree gets a record for the copied target, restored/removed on redo/undo.
  The copy is owned by the command ONLY while it is detached: `mDetached` releases on insert and
  reclaims on undo. A plain `unique_ptr` double-deleted the copy when the project closed with the
  duplicate still attached (and deleting the command on stack-limit eviction would have deleted an
  attached node).
- **PaintWeights is the authored-field brush.** `BoneEditMode_PaintWeights` + `ctrl::bone::PaintWeightsMode`:
  right-click selects a bone, left paints the baked field; a LIVE bone is baked by the FIRST STROKE
  (no prompt: Blender creates the vertex group on the first painted weight and 3ds Max's Skin paints
  explicit weights over the envelope; Spine/Maya's one explicit bind is this panel's Bake button).
  `prepareTargets` calls `bakeWeights` on the scoped set, so the bake is a visible command ("Bake bone
  weights", state -> Baked, primary action -> Rebake) under the stroke; undo takes the paint off first
  and the bake second. The stamp is a WORLD-space circle (the
  target matrix times the influence map matrix maps each vertex), accelerated by a per-stroke coarse
  cell grid; Add/Subtract/Replace live in `BoneParam::weightMode` (not the shared `brush.erase`). One
  stroke is one `AssignSkinWeightsCommand`, rewritten while `Stack::isModifiable` holds; stamps are
  queued and drained by `flushPendingWork`, so the owner rebuild is once per painted FRAME. Bake writes
  only live nodes (an already-baked layer keeps its paint); Rebake replaces the selected bone and
  refreshes count/signature; Revert removes the records; Clear empties but keeps Baked. The panel's
  state is `WeightState` (Envelope/Baked/Mixed + counts + mismatch) shown as the dock's stat row:
  the "Weights" label and the state word, with the authored count in the state's TOOLTIP
  (a count is a diagnostic, not a state: "Baked · 622" made the number the state and left its
  unit to guess); the actions are one primary button (`Bake`/`Rebake`) and an
  overflow menu (`Rebake All`, `Revert to Envelope`, `Clear Weights`, `Remove Unused Weights`), never
  a row of bare text verbs. `Remove Unused Weights` is OWNER-WIDE, not selection-scoped: it drops
  baked bones no BoneKey of the owner contains, records for nodes no key influences (a layer moved
  out of the rig, a deleted mesh), and entries beyond a record's own vertex count, all in one undo
  step. A mismatched mesh signature is NOT dormant data: it is kept with its warning. The brush rows
  are ENABLED on a live bone (the first stroke bakes) and the explanations are tooltips, not visible
  paragraphs. `weight_selection::testAutoBakeOnStroke` and the live probe pin it. The
  canvas draws only the skeleton and the heatmap: no envelope fills, no floating
  state label, no joint dot (a UI-review removal; the bone visual itself is still undecided). `tests/weight_paint_commands` and the live
  `scripts/gui/probe_weights_bake_paint.sh` (bake crop pixel-identical, a stroke changes the
  canvas wash while undo/redo restore it pixel-exactly, revert/rebake/clear, save/reopen) are the gates.
  `render_probe --dump-weights` is the saved-document oracle (each record's node, vertex count,
  signature, bone id, entry count and an entry hash). The live multi-selection probe is
  `scripts/gui/probe_weight_multiselect.sh` on `tests/fixtures/weight_multiselect.anie`, generated
  by `weight_selection --save-fixture` (one folder rig, two visible LayerNode children, frame 0 only):
  Ctrl+click both rows, Bake, one stroke, and the SAVED hashes on both layers change; one undo
  restores both baked hashes and redo restores both painted hashes. The fixture's canvas did NOT
  show the PaintWeights skeleton/heatmap overlay in the live run (the layer-owned pagedoll rig does);
  the saved document is the oracle, and the overlay is still the pagedoll probe's subject. Whether
  that is a folder-owned-rig limitation is not diagnosed. The fixture uses LayerNodes, not folders: a folder's
  ImageKey is an area mesh the influence build sees but the renderer does not draw. The fixture
  target links `assets.qrc` because a LayerNode compiles `:/shaders/MeshTransformVert.glsl` in its
  constructor.
- **Weight actions are SCOPED by the object tree's selection.** `ctrl::bone::PaintTargetSet` is the
  one selection-derived set: no selection or the owner alone means every node the key skins; selected
  descendants (or folders) narrow it to their subtrees; a selected descendant narrows even when the
  owner is selected too; out-of-rig nodes are counted, not edited, and an out-of-rig-only selection
  is `WeightState::Kind_OutsideSelection` ("Not in this rig") rather than "no mesh". The state, Bake,
  Rebake, Revert, Clear, the brush and the heatmap all read this one set, and the state's tooltip says
  it describes the selected layers. `Driver::setSelection(representative, selection)` is the tree
  feed: the Bone tool resolves the selected node's nearest ancestor with an area BoneKey
  (`ctrl::bone::rigOwnerOf`, shared with the editor so they cannot disagree), keeps the
  rig while a selected node is the owner or one of ITS OWN layers (a layer under a nested
  BoneKey switches to the nested rig), needs one common owner for a multi-selection
  without an in-rig layer (otherwise it logs a refusal), and restores the tree's primary
  node when another tool takes over. The editor clears its cached
  selection before a tree event resets the mode; `rowsChanged` re-announces it. Gate:
  `tests/weight_selection` (headless state/actions + the real mode's stroke + Driver resolution,
  run under Xvfb for the ImageKey grid buffers). `scripts/gui/probe_weights_bake_paint.sh` is GREEN
  again (27 checks); the earlier red run was the startup camera fit and the menu bar's
  unaddressable Undo/Redo items, both repaired (see "Driving the GUI headlessly"). The probe's crops
  now assert they contain artwork ink, so a black crop cannot make the pixel tests pass.
- **FFD deforms the selection's subtrees, and a collapse is not a deselect.** `ffd::targetRoots`
  dedupes the tree selection to its outermost nodes and `ffd::targetNodes` walks each root's
  subtree for a node whose current frame has an FFD area mesh; one selected folder keeps the old
  whole-subtree behaviour, a multi-selection is the union, and a meshless selected layer is
  skipped. `FFDEditor::setSelection`/`targetNodes()` is the editor face, `Driver` routes
  `ToolType_FFD` through `setSelection` (not through a representative, which is null for a
  multi-selection), and the editor drops its raw roots on a tree event before walking them -
  MainWindow's `rowsUpdated` re-announces the surviving selection. An UNCHANGED selection said
  again is a no-op (`setSelection` compares the resolved roots), because a key push rebuilds the
  tree's rows and re-announces the same selection; a restructure has already cleared the current
  target, so its re-announce still re-walks. `ObjectTreeModel::selectionNodes()`
  is the whole selection in DOCUMENT order, including nodes a collapsed folder hides, and is what
  the Driver is fed; `selectedNodes()` stays the visible-row list the destructive actions use.
  Gate: `tests/ffd_selection` (target rules + one real two-frame stroke across two layers as ONE
  undo), plus `object_tree_model`'s collapse checks.
- **A brush stroke ends when its QUEUE is empty, not when the button is released.** Stamps are
  drained once per painted frame, so the release can arrive with the last move's stamps still
  queued; `ffd::BrushMode` cleared the open command first, those stamps found no command, and the
  next frame opened a SECOND macro. A live stroke was two commands (measured 2026-11-23: 48 stamps
  then 1), one undo reverted only the fragment, and the saved document after undo still held the
  stroke's keys and a deformed limb. The release now drains the remainder before clearing, and
  `BrushMode::isEditing()` reports the draw (it did not; `DragMode` did) so the command's own key
  event cannot reset the editor inside that handler. Gate: `ffd_selection` presses, moves without a
  frame, releases and THEN ticks - the tick is the live paint order, and the one-undo check fails if
  the release cleared early. Live gate: `scripts/gui/probe_ffd_stroke.sh` (21 checks: one stroke
  deforms, one undo restores the canvas AND the saved document byte-exactly, redo the same, ten
  strokes and ten undos, blur on, and the ERASER - the same BrushMode - changes the canvas and
  undoes exactly).
- **The influence build's cost is its polygon containment, not its bone sweep.** `core::BonePolygonIndex`
  is an exact y-bucketed copy of Qt's odd-even scan (`tests/bone_polygon_index` pins it against
  `QPolygonF::containsPoint`), and the weight loop must keep bone order. A uniform bone grid and
  per-map task chunking were both built and measured and both lost; see the plan's D4 before rebuilding
  either. `render_probe --dump-influence` (SHA-256 of every cache's arrays) and `--bench-influence`
  (schedule/join split) are the oracle and the cost instrument.
- **Proportional keys** store their weights (never re-derive them after each edit: frame quantisation
  drifts). A key on a *flat* value segment inherits the time fraction — otherwise the value axis is
  inert forever. Format 0.16 carries ids and bounds.
- Value edits go through `ctrl::proportional::ValueReflow` (capture before, apply/modify after,
  restore on undo), so a proportional companion follows a value change in the same undo step.
- Keys carry **one easing param per graphable component** (`src/core/KeyEasing.h`); a channel reads its
  own. Structural keys (pose/FFD) keep one shared easing.

## Viewport pointer input

`gui::ViewportInput` owns every pointer decision; the three mouse handlers build a `PointerSample` and
hand it over. Its one question is `Sampling`:

| gesture | sampling | consequence |
|---|---|---|
| move/rotate/scale, canvas pan, brush size/hardness dial | `Latest` | the sample is **held** and fed once per painted frame; the release lands the final position first |
| mask brush, bone/pose influence, FFD/mesh brush, **any pen** | `Every` | applied on arrival; a pen is always `Every` and is never held |

- **Qt COMBINES MOUSE MOTION BY DEFAULT and that is documented, not a bug**: on X11 and Wayland
  `Qt::AA_CompressHighFrequencyEvents` defaults to **true**, and `QEvent::MouseMove` is "combined
  whenever they occur more frequently than the application handles them". **Set the attribute to
  `false` AFTER `QApplication` is constructed** — the platform plugin sets it during construction, so a
  value set before is silently overwritten (`testAttribute` reads 1). Measured on one 40-position drag:
  **6 samples** with the default, **41** with it off. `Main.cpp` sets it and warns if it did not take.
- **A frame is the unit of expensive work.** The frame's duties, in order: feed a held sample
  (`ViewportInput::frameTick`), drain the editor's queued brush work (`Driver::frameTick` →
  `IEditor::flushPendingWork`, inside `mOnUpdating` so a key event the drain pushes cannot reset the
  editor that is draining it), announce the mask stroke's damage, then blend once
  (`Driver::flushPendingBlend`). Input handlers never blend, render or force a paint.
- **A drag's own key announcement must not reset the mode holding it.** Every sample's
  command announces a TimeKey change; the driver forwards it to the editor's
  `updateEvent`. SRT's `MoveMode`/`CentroidMode` and FFD's `DragMode` declare
  `IMode::isEditing()` while a press is held, and `SRTEditor`/`FFDEditor` skip the
  reset for it. Without it the target is recreated between samples, the press
  anchor is lost and the gizmo snaps back (the reported SRT/FFD "rubber-band");
  `tests/srt_keys` drives a real drag with the editor told after the first sample.
- **Auto-key is one global, persisted editing mode.** The timeline header's record
  toggle writes `ViaPoint::autoKey()` (`timeline/autokey`); SRT and the inspector's
  channel-backed value edits read that same preference. An already-animated channel
  range keys the playhead with the toggle off; a static range edits its base. With
  the toggle on, the edited range creates a key AND writes the new value in one
  undo step. Structural/resource/mode edits do not auto-key. SRT's three "Always
  key ..." rows remain per-gesture overrides. `core/KeyingPolicy.h` is the shared
  channel-range rule; `tests/srt_keys` and `key_accessor_model2` pin the destinations,
  values and undo shape.
- **The SRT gizmo is a true content-bounds transform.** `srt::contentBoundsForNode`
  (`src/ctrl/srt/srt_ContentBounds.*`) owns the answer: the blended image texture
  rect plus image offset, a MeshKey's vertex bounds, or the union of visible folder
  descendants mapped through their world matrices and back into the folder's
  content space. File that utility's accumulators with min/max, never
  `QRectF::isValid()` on point-sized rects: that predicate is false for a zero-size
  QRectF, so the old folder union was discarded and the old mesh union kept only
  the last vertex. `tests/srt_content_bounds` pins nested/rotated folder unions,
  hidden children and the fallback.
  `Symbol::build` maps the content rect through the preview's real CSRT matrix and
  snaps the frame vertices to device-pixel centres (half a device pixel in logical
  coordinates), so a 1px frame is one consistent row rather than an antialiased
  two-row smear. Paint follows the painting-tool convention: a 1px accent bounds
  frame with a contrast keyline, solid 6.5px corner/edge handles and no axis labels.
  The frame's resize band is 7px on BOTH sides of every edge, so the visible line is
  not the hit target; corner cursors follow the screen diagonal (top-left and
  bottom-right are `SizeFDiag`, the other two `SizeBdiag`) and rotated edge handles
  choose horizontal/vertical from their screen normal. The top rotation knob is
  anchored to the content's OWN top edge, not the screen-topmost edge, so it turns
  with the layer and denotes orientation; a 1px hairline connects it to the edge.
  Only that knob rotates, and the curved-arrow pointer is the rotation cursor.
  Hover adds the affected edge and handle in accent without dimming the rest.
  There is ONE pivot gesture, not an interaction-mode prototype: Alt-drag the
  authored origin, with Keep-artwork-still compensation and one undo. The pivot
  math uses `KeyOwner::localSRMatrix()` built from the LIVE rotate/scale fields,
  never the expansion's cached `locSRMtx`: after a rotation that cache can still
  hold the pre-rotation matrix, which made the centroid compensation land in the
  wrong space and moved the artwork. Transform and Move Centroid remain peer modes;
  the panel names the Alt gesture. `tests/srt_symbol`
  pins the knob anchor, hairline, hit band, edge focus, device-pixel ink and theme;
  `tests/srt_keys` pins the Alt pivot, existing/auto-key writes, corner cursors and
  forced-key policy. `tool_view_model`/`tools_panel` pin the panel hint and the
  absence of a mode selector.

- **The editor's own damage must not end its own stroke**: `MaskEditor::announcePendingPaint` sets
  `mAnnouncing`, and `updateEvent` ignores what the editor raised itself. The FFD stroke's own
  `PushKey` arrives through the normal timeline event during `flushPendingWork`; the `mOnUpdating`
  scope in `Driver::frameTick` is its guard. `tests/ffd_selection` fails without it (the press frame
  keys the meshes and the drag stamps are lost) and its one-undo check catches a split command.
- A move with **no** gesture still feeds the tool (the brush ring follows the pointer).
- **`AbstractCursor` carries keyboard modifiers from mouse and tablet events.** `ViewportInput`
  still forwards them to the host, but a mode can now read `cursor.modifiers()` directly; the
  Pose tools use Ctrl for additive bone selection. `tests/viewport_input` pins the cursor copy.
- The drag's buttons come from the **cursor**, not from the event's `buttons()`.
- Gate: `tests/viewport_input.cpp` (fake host + a real `AbstractCursor`).
- **The canvas pick is a RENDER, not a hit test** (`core::ScenePicker`,
  `docs/design/ui/visual-selection.md`). Each candidate unit is drawn alone into a
  128×128 crop framebuffer cleared to transparent, under `CameraInfo::croppedAt`
  (the click's world point at the crop centre, same scale/rotation/flip), and the
  2×2 texel block at the click decides by alpha. Units are tried topmost first, so
  the answer is the top layer the user sees; a hidden layer is not collected; a
  composite folder is ONE unit (its filter silhouette included, a blur halo belongs
  to it) and a plain folder is picked through its children. A clip group resolves
  PER MEMBER: each clipped layer is tested against the field the clipper's own
  `Renderer::renderClipper` pass writes, topmost first, and the clipper's own
  artwork is tested last (trying the base first blamed every overlap on it). The
  pick runs on a left click with the Cursor tool **or no tool** (`ToolType_TERM`,
  the toolbox's opening state), with no Alt and not while the Space pan key is held;
  the release must stay within **2 logical px** (a drag is a pan). The result goes through the TREE:
  `ObjectTreeModel::pickNode` expands a folded ancestor, scrolls the row into view,
  selects (Ctrl toggles, the rows' own modifier) and treats empty canvas as a clear
  unless Ctrl is held. It is a selection, not an edit: no undo step. Gates: `tests/camera_pick`,
  `tests/scene_picker` (real renderer, headless GL: overlap, hole, hidden, scaled,
  matte, clip per member, blur halo, rotated camera, empty), `tests/object_tree_model`
  (reveal/toggle/clear), and `scripts/gui/probe_visual_select.sh` (live wiring, click
  points computed from the `Canvas` widget's accessibility rect and the camera fit).
  Latency instrument: `AE_PICK_DEBUG=1` prints the node, point and milliseconds;
  measured Debug on `pagedoll.anie`: 90 ms first hit (including `makeCurrent`), 6 ms
  miss. `MainWindow` names the viewport `Canvas` for the probe and for screen
  readers.
- **The size/hardness dial is BRUSH-CORE'S now, and its centre is the press point** (`ctrl::BrushDrag`,
  `src/ctrl/Brush.h`, is an ADAPTER over `brush::Dial` in `~/dev/brush-core/include/brush/dial.h`).
  The law was copied into Mica, Sunder and this application and drifted twice, so it lives in the
  library - rules, numbers, the per-movement axis and the reference they were reversed from
  (craft-libs `crates/ui-canvas/src/canvas_controls/brush/resize.rs`, photocraft
  `crates/ui-egui/src/tools/brush_resize.rs`) - and `brush-core`'s own `tests/tst_dial.cpp` pins
  every case. **Do not restate the law here or in `Brush.h`**: a case that stops passing is a
  library bug, and a rate that looks wrong is the library's to change. What this tree owns is the
  MAPPING, and it is the only thing the adapter's tests assert:
  * **The unit.** AE stores the RADIUS in content (world) pixels, so the dial is opened with
    `Units::document(zoom)` and its DIAMETER is `2 * radius` (`DialValues{2 * startRadius, hardness}`
    in, `diameterPixels / 2` out). A radius is a length, so the screen travel is divided by the
    zoom; a hardness is not and never sees it. `Units::screen()` here is the bug the unit argument
    exists to prevent - MEASURED: the same 100 px drag at zoom 2 gives radius 150 with `document`
    and 200 with `screen`.
  * **The range.** `ctrl/BrushLimits.h`'s radius bounds are handed over as the dial's DIAMETER
    limits (`2 * kBrushRadiusMin .. 2 * kBrushRadiusMax`), so travel past the field's end is
    discarded where it is applied. Passing the radius numbers as diameters halves the reachable
    radius (1250, not 2500).
  * **The centre.** The preview disc AND the tool's hard-core ring stay on `origin()` - a resize
    grows in place - while `cursor()` only places the numeric readout beside the hand. All three
    trees pin it (Sunder `CanvasWindow::updateBrushResize`, "Mica parity: the preview stays centred
    on the point where the gesture started for the whole gesture"); it is the one rule they share,
    because Mica's and Sunder's numbers are not photocraft's (MEASURED in the local checkouts:
    deadzone 6, 1.5 diameter px and 0.6 percentage points per logical px, no axis dead band) - do
    not "restore" their constants here.
  * **Escape restores the press's pair** (`MainWindow::keyPressEvent` checks it BEFORE the
    dispatcher; `startRadius()`/`startHardness()` are re-emitted and the gesture ends, so the
    release commits nothing) and the release commits the value the drag reached.
  Two details the adapter inherits from the dial and the old copy did not have: a movement whose
  travel the clamp discarded reports that it changed NOTHING (`axis()` is `None`, `move()` false),
  and a non-finite press value becomes the range floor instead of a NaN radius. Nothing else moved:
  the old copy's accumulator was ALREADY the dial's additive `step_by_axis` model (its comment said
  "measured from the press", which is the other model - that sentence is why the brief for this
  refactor expected a behaviour change), MEASURED: the old struct and the adapter over 75 paths /
  146 samples (straight legs at two zooms, 32 dead-band wiggles, both clamps, a mid-gesture turn)
  give identical radius and hardness, `max |dr| = max |dh| = 0`; the two clamp-overshoot samples are
  the only difference (`move()`/`axis()`).
  The dial is a `Sampling::Latest` gesture: the router holds the newest position and feeds it once
  per painted frame, so the dead band judges the movement since the last PAINT and the deltas
  telescope into the full displacement; a dial sample reaches `stepBrushDial` and never the tool
  (`tests/viewport_input.cpp` [8]). The press paints the dial's own frame and the release paints it
  away (`beginBrushDial`/`endBrushDial` request one; MEASURED before: 0 px differed at the press).
  Gates: `tests/brush_stroke.cpp` [5] (the unit at zoom 2, hand-computed, and the radius range as
  the dial's diameter limits) and live `scripts/gui/probe_brush_dial.sh` (MEASURED: 90 -> 40 from a
  200 px upward drag at the reference's rate, size untouched, the disc's centroid 1.0 px from the
  press point with the pointer 200 px away, Escape 90 -> 65 -> 90, 35130 px drawn on the press
  frame). **That probe is 20/21, not green: its last check ("the numeric readout is drawn at the
  POINTER") fails, and NOT because of the dial's law** - MEASURED 2026-12-09: the frame captured
  after the drag is byte-identical to the press frame (the readout still reads "Hardness 90" at the
  press point), with this tree's binary AND with the mainline binary built before the brush-core
  refactor, pixel for pixel (centroid 180.4,160.1; 0 px near the pointer). So the canvas paints the
  press frame, does not paint again while the dial HELD the pointer, and paints again on the
  release (MEASURED: disc and readout gone in the released frame, 37,696 px differ) - a repaint /
  frame-flow defect in the held-sample path, not a mapping one. The probe's
  sheet is `docs/review/shots/brush-dial-direction.png` (pressed: hardness 90 / pointer 200 px up:
  hardness 40, the disc at the same place in both cells).
- **The [ ] notches are the KEYBOARD's law and stay so**: one size step is x1.1 (clamped to the
  field's 1..2500) and one hardness step is 5 points (`ToolBrushModel::adjustSize`/`adjustHardness`,
  `tests/tool_view_model.cpp` pins both). The Alt drag does not come through them - its value comes
  from the dial's travel since the press, not a chain of notches - and neither the removed
  sqrt-per-step law nor the removed `nudge` came back.

- **The brush path is SMOOTHED by arc length, in screen pixels** (`gui::PointerSmoothing`, the SMA
  measured in `~/dev/input-smoothing-lab`): the mean of the last **D = 12 px** of the pointer's
  path, which cancels a 4-px staircase outright (12 px is three periods). `AE_POINTER_SMOOTH=<px>`
  sets the window, `0` disables it. It trails by **D/2 = 6 px of path** - ~60 ms at 100 px/s, ~300 ms
  at 20 px/s: the latency of a distance parameterisation is the speed's, not a constant. Rules, each
  measured: the window is in SCREEN px (a sample-count window changes strength with the event rate,
  a document-px one with the zoom); only a DRAWING PATH is smoothed (a pan's end state is not a
  path, and a hover feeds the ring unsmoothed); a PEN is never smoothed; and the RAW release sample
  lands after the last smoothed one, because the mean ends 6 px short of the nib and a stroke must
  end under it. `tests/viewport_input.cpp` pins the trail, the start anchor, the release and the
  hover.
- **There is no scissored "band" repaint.** One was built and deleted: with it engaged (5 scissored
  frames) a 40-position drag still delivered 6 samples of stroke, so it never addressed delivery, and
  its only effect was a mode that could leave parts of the surface unpainted.

## Rendering and hosts

- **The viewport is a NATIVE window (`WA_NativeWindow`), and a "the canvas does not repaint" report
  is about presentation, not about the frame request.** MEASURED 2026-12-09 while the brush-dial
  gate was failing on its readout check: with Alt+RIGHT held, `AE_DIAL_TRACE`-style instrumentation
  showed `paintEvent` running on every held sample with the live cursor and values, and the repaint
  manager logging a full-window flush per frame, while the X server's picture of the window stayed
  on the press frame - byte-identical captures, agreed by `import -window root`,
  `import -window <id>` and `xwd -id`. A frame whose SCENE changed (a pan, a wheel zoom) did
  present, so ordinary drawing looked right; a frame whose only change was overlay ink (the dial's
  disc and readout, a brush ring) did not. As a texture child of a window that composes the
  viewport's FBO through the RHI flush, that content never reached the screen; as a native window
  it does, and `probe_brush_dial.sh` went 20/21 -> 21/21 with no change to the paint request.
  `setUpdateBehavior(PartialUpdate)`, `WA_AlwaysStackOnTop` and a `glFinish()` at the end of the
  frame were each tried and none of them presents. The cost is that a raster sibling cannot paint
  over the viewport: MainWindow's export scrim stops at the canvas, so the artwork behind the
  export card keeps full brightness. Do not "fix" a frozen canvas by adding `requestFrame()` calls
  to the gesture that looks frozen - check whether it paints (`AE_DIAL_TRACE`, `AE_FRAME_STATS`)
  and whether the server ever saw the frame (`xwd -id <window>`).

- **A DRAW NEVER SAMPLES TEXTURE 0, and `gl/Audit.h` is what enforces it.** MEASURED 2026-12-07:
  `ffd_selection` took the amdgpu driver down - `VM fault (0x02, vmid 5) at page 1049096, read from
  'TC6'`, then `ring comp_1.2.1 timeout` and `flip_done timed out` - on a fault address near zero,
  with no compute shader of ours in the stream: a sampler bound to a texture object that does not
  exist, reached by Mesa's own blit/upload meta code. Four answers, and `tests/gl_sampler_audit`
  (headless, it makes its own offscreen context) is the gate for each:
  - `gl::Texture::create` VERIFIES level 0 with `glGetTexLevelParameteriv` and keeps NO name when
    the upload was refused (`glGenTextures` answering 0, `GL_OUT_OF_MEMORY`, a size past
    `GL_MAX_TEXTURE_SIZE`): `id()` then answers 0, which every caller already reads as "no
    texture", and the parameter setters are no-ops - binding 0 in a core profile makes
    glTexParameteri a GL_INVALID_OPERATION, not a no-op, so a failed upload used to become an
    error storm as well as an incomplete sampler.
  - `core::layerSampleSource` is the ONE decision `LayerNode::renderLayer`/`renderClipper` make
    about unit 0: a chain with no GL name, or a page stack whose coarse chain or page table is
    gone, SKIPS the draw and logs once ("layer X is not drawn: ..."). No image key at all stays
    silent - that is a normal state, not a fault.
  - `VirtualTexture::bindTextures`/`bindMaskTextures` return `isBindable()` and bind
    `gl::nullTextureId()` (a per-context 1x1, never destroyed) on every unit they cannot fill, so
    even a caller that ignores the answer cannot hand the driver an incomplete sampler.
  - `gl::audit::texture`/`audit::buffer` report a null ONCE per (owner, binding), naming the
    resource, and assert in a debug build. Every draw that samples names its set there:
    `FilterFrame::drawQuad` (0..3 plus the wave/mix/tint masks - it also SKIPS the pass when a
    source is 0), `LayerNode`, `ClippingFrame`, `DestinationTexturizer`, `EasyTextureDrawer`,
    `MeshTransformer` (the palette UBO and the three transform-feedback outputs) and `ffd::Task`
    (its outputs and the blur's 1D texture). A new `glBindTexture(..., something.id())` on a draw
    path adds the call, or the next null reaches the driver instead of the log.

- **Bone influence attributes are stored per map, at the slot count that map uses**: one
  slot is **1 B/vertex** (one `uint8` index; every weight is exactly 1 and is not
  stored), 2-7 slots are one `uint8` index + one `float32` weight per slot/vertex
  (**5 B/slot**), and only the eight-slot cap keeps the dense two-set form
  (**40 B/vertex**) because 17 scalar attributes would exceed the guaranteed 16. The
  shader has an `INFLUENCE_SLOTS` variation (1-7 sparse scalar attributes, 8 dense
  `ivec4`/`vec4`), built lazily by `core::MeshTransformerResource`; missing slots were
  exactly-zero weights, so omitting them is exact, not a tolerance. Measured: resident
  arrays **10,486,600 -> 2,277,514 B on 2.anie (4.60x)**, 3.29x on `tart`, 5.73x on
  `dinner lab`, with the logical eight-slot SHA-256 hashes identical on all 160 maps
  and 10 frames bit-identical. `tests/bone_influence_storage` drives the real writer at
  slots 1-8 (including the dense group layout). A unorm16 weight variant (24 B/vertex)
  was built and rejected: it exceeded the 1-LSB pixel gate on 2.anie (max 12 on 61
  pixels of one frame). Re-measure before re-packing; see
  `docs/design/skeletal/influence-cache-plan.md` (D3, D7).
- **The skeleton bone cap is 256, the uint8 index ceiling, and the palette is a uniform
  block**: `core::PosePalette::kMaxCount` sizes the pose/binding palette and the influence
  build (`BoneKey::Cache`), and `MeshTransformerResource` sets the shader's `MAX_BONES` from
  it. `MeshTransformVert.glsl` declares `layout(std140) uniform BonePalette { vec4
  uBoneDualQuat[MAX_BONES * 2]; }` (8192 B at 256 bones, inside the guaranteed 16384-byte
  block size); a default-block uniform array could not hold 128 bones without spending the
  whole guaranteed 1024-component vertex-uniform budget. The same block carries the matrix
  form (`mat4 uBoneMatrix[MAX_BONES]`, 16384 B) for a scaled pose, and BOTH variations bind
  the block at link time. **A QMatrix4x4 is 68 bytes in Qt 6**, so its vector cannot be the
  upload; use `PosePalette::packedMatrices()` (16 floats per bone). The CPU arrays are sized
  to the built skeleton (`usedCount()`), and a palette with no pose at a frame is
  identity-padded to `BoneInfluenceMap::boneCount()` - `2.anie` has seven such layers, which
  the old fixed array's identity tail hid; `TimeKeyBlender::setBindingMatrices` takes the
  same fallback.
  Measured: the block path is bit-identical to the old uniform array on 10 frames each of
  `2.anie` and `skel_practice_12`, at the same frame time (53.8 vs 54.0 ms on `2.anie`, 12.2
  both on `skel`); the census's largest rig is 33 bones. `tests/bone_cap` pins 33/65/257/32
  on the CPU and `tests/mesh_palette_block` (GL, `display` class) skins a vertex on bone **200** of a
  201-bone block through the real shader - the range a default-block array could not hold;
  `render_probe --bone-stats` is the rig-size instrument, and a project above 256 gets a
  load warning through `ProjectLoader::warnings()`. See D8 in the influence plan. (A pixel
  gate under `AE_FRAME_STATS` must not compare frame 0: the density meter leaves it blank
  for some projects.)
- **The influence heatmap is a VIEW of the built map, not a second cache.** The Bone
  editor's paint/erase modes draw the selected bone's normalised weight over every layer
  the key skins, at the map's own vertex positions (the cache's `innerMatrix` translated
  by `getOriginOffset`, then the owner's target matrix and the camera - the exact product
  `BoneKey::updateCaches` used). `BoneInfluenceMap::Accessor::weight(bone, vertex)` reads
  both storage forms (the one-slot implicit 1 included); `BoneKey::Data::boneIndex` is the
  same pre-order index `makeBoneList` pushes, and `nearestBone` picks the target when a
  stroke starts on the mesh. **The brush is bone-scoped**: right-click a joint/connector
  to select it (left is always the stroke); with no selection the nearest envelope is
  chosen at the press. The envelope arithmetic, brush and one-command undo are unchanged;
  only the population changed from every envelope under the stroke to the chosen bone.
  The heatmap itself is a **GPU surface now**: one indexed triangle draw per skinned mesh
  through `GLCorePaintEngine::drawWeightField`, one weight per vertex, the GPU interpolating
  the selected bone's weight across every triangle and the fragment shader evaluating the
  ramp (`kWeightFieldMinWeight = 0.002` discards the field's outside; alpha 120/255). There
  is no viewport-sized image, no CPU rasterisation and no image upload; the field is drawn
  at the framebuffer's own resolution (multisampled when the widget is) and the wash keeps
  the destination opaque. The model-view is the same product the map was built with
  (`getInfluenceMapMatrix` then the target matrix then the camera). `tests/overlay_engine_primitives`
  pins the whole quad (3600 px), the below-threshold discard (0 px), the ramp's left-to-right
  orientation and the destination alpha, from three read-back pixels. The overlay's
  image/pixmap textures are still flipped **vertically only** (the horizontal flip mirrored
  every image), but the weight field is not an image any more. The old point-cloud path and
  the CPU surface image are gone. The engine's batched `GL_POINTS` primitive remains and
  `tests/overlay_engine_primitives` pins a 10px point at 100 pixels and a 9000-point batch
  at 14,400; `tests/bone_cap`/`bone_influence_storage` pin the lookup and selection.
  See `docs/design/skeletal/influence-display.md`. The mode's convenience is not the authored
  weight feature: format 0.22, the bake, and the PaintWeights mode/panel/brush are landed in
  `docs/design/skeletal/influence-painting-plan.md` (Phases 1-2, with the mesh remap and the
  duplication copy from Phase 5). The panel is a conventional stat row (the label and the state
  word; the authored count lives in the tooltip) plus one primary action button and an overflow menu
  (`qml/ToolMenu.qml`) - not a row of bare text verbs. The bone mode strip is **one row of seven**
  (the four rig modes, then Adjust envelope, ONE Envelope brush, and the plain brush for Paint
  weights); the old 4x2 grid existed only for the eighth paint/erase mode and is gone with that pair.
  The UI says ENVELOPE for the procedural `BoneShape`: weights are influence too,
  so the old "influence" labels named only one of the two fields. The envelope brush is the qualified
  variant; the plain brush is the canonical per-vertex weight paint; never the opacity droplet. The
  old paint/erase modes and the +/- direction are gone: Size/Hardness are only the footprint, Flow is
  the rate, and **Value** is the envelope range the brush paints toward (below it shrinks, above it
  grows). The icon is a rotated envelope band (capsule plus its axis line) with a paintbrush badge,
  not a brush with a badge; Adjust envelope uses the same band without the badge. This is a
  scalar range brush over the procedural band, not a per-vertex value; Size decides only WHERE it acts.
- **The layer sampler is explained, with its figure and its numbers, in
  `docs/design/renderer/layer-sampling.md`**: the two-tap, one-level reconstruction (the level from the
  footprint's minor axis, both taps splitting its major axis, eight fetches, no level blend) against the
  hardware's trilinear read, what each does, the measured cost, and why neither is anisotropic (the mip
  chain is isotropic by construction and the read uses `textureLod`, which bypasses the sampler's
  anisotropy). The footprint is the draw's own Jacobian from screen derivatives, so it follows a
  mesh/FFD/bone deformation the transform cannot see.

- **The texture-residency plan lives in `docs/design/renderer/texture-residency.md`** - measured
  numbers, the density metric and its anisotropy gap, the pyramid-as-authoring-data decision, the
  page-pool design, the staged path, moving FFD into the pass, and what the clipping pass can do
  with the same GPU-side measurements. Read it before touching textures, mips or residency. **Stage 3
  (paged layer textures) is built** (`gl::PagePool`, `core::VirtualTexture`, `core::ImagePyramid`,
  the `VIRTUAL_TEXTURE` shader variation): `AE_VIRTUAL_TEXTURE=0` is the full-resolution control,
  `AE_VT_STATS=1` prints the pool each frame, and the V1/P1/P2 suites in `verify_mipmap` are the
  gates. Clipper layers and **masks are paged too** (Stage 4): a mask has its own R8
  coarse chain, table and atlases (units 10..15), its own demand (a QUAD over the target - a matte's
  uv is the screen->content affine at every fragment, so it has one Jacobian and one level, and the
  per-triangle walk `markMaskDemand` was deleted 2026-11-07), and its own `MASK_VIRTUAL_TEXTURE`
  shader variation, only
  ever set with `VIRTUAL_TEXTURE`. A pageable mask's levels live in `core::MaskPyramid` (captured
  once from the GPU chain, then patched by a stroke's box); `MaskKey::Data::virtualTexture()` is
  the pool resource, and the rubylith overlay pages with it (`MaskOverlayFrag.glsl`). The pyramid
  stores only levels 1 and deeper; level 0 IS the field (MX4). **A folder's matte is the same
  quad**: its pass is fullscreen, so it uses the same entry point
  (`VirtualTexture::markScreenMaskDemand`), and it runs in the exporter's demand-only pass as
  well. Filter-lane masks (`core::FilterMask`) are the known residual. All of these share the
  sampler in `assets/shaders/LayerSampling.glsl` (`#include`d by the layer, clipper, overlay and
  folder-matte shaders; `gl::ExtendShader` expands includes before the variation pass);
  CL1/MA1/MX3/FM1/DR1 in `verify_mipmap` are the clipper, mask and demand-replay gates. See the
  doc's open list.
  **A repeated demand signature replays instead of drawing**: `markDemand` (the image walk - the
  matte quads carry NO mesh revision, so a deformation-only change replays them) takes a
  `DemandSignature` whose `positions` field is `LayerNode::mMeshRevision` - the skinning
  pass's own stamp, because the position buffer's id is stable while its values change. A still
  view's repaint (a pointer move, a matte stroke, a panel redraw) therefore walks no triangles and
  re-stamps the pages it last marked, which is what keeps them inside `kKeepFrames`. **A camera
  move still marks**: the page RECTS do not move with a translation, but the fragment's LEVEL comes
  from the hardware's derivatives of the same screen positions and its rounding follows the camera,
  so a mark from another camera does not predict what the fragment samples - measured: a pan
  replay left 263 pixels of nene differing from the control (max 211), and at a bigger pan was
  sharper than a fresh mark by luck (max 1 against the control where the fresh mark measured
  max 223). The signature
  compares the whole matrix; only an exact repeat (same frame, same camera) replays. `AE_VT_STATS`
  prints `marks=`/`replays=`, and `AE_VT_DEMAND=nodraw` measures the pass's setup against its
  geometry (measured: the geometry). `AE_FRAME_STATS`'s line carries `vt_frame_ms`, the LANDING cost
  (`VirtualTexture::beginFrame`: demand parse + page fills + uploads + table publishes).
  `AE_VT_LANDING_SPLIT=1` divides it (`VTLANDING frame= pages= staged= pool= read= parse= clear=
  acquire= fill= upload= table= other= total=`), which is how a landing change is measured against
  the parts it is not. Measured in Release on ballerina at a 640x640 zoom-1 view, 31 LEVEL-0 pages
  a landing frame at the default 8 MB cap: **fill 2.8-3.2 ms, upload 0.10-0.15 ms, everything else
  < 0.7 ms, vt_frame_ms 4.2-13.3** (Debug landing 21.9-28.4 before the stage), against 13.0-25.9
  before 2026-11-08. Both CPU terms are gone and both have a shape worth keeping:
  - the FILL is one conversion, `img/premultiply.h` (SSE2; the scalar form is the fallback AND the
    reference), at **0.087 ms a page median against 0.239**. The branchful loop it replaced was NOT
    slower in situ - the vector width was the whole win. Gate `P0` in `verify_mipmap`: every
    (channel, alpha) pair and six whole pages against an independent reference, with a canary on
    the destination buffer (an outside page found `fillPage` writing outside its buffer).
  - the UPLOAD goes through the pool's **staging ring** (`PagePool::beginStaging`/`endStaging`):
    the fill writes into a MAPPED buffer and the GPU copies it to the atlas, which is one CPU copy
    fewer than `glTexSubImage2D` from client memory. That copy WAS the whole upload cost - measured
    on the pool's own atlas shape: 31 direct calls 2.8 ms CPU (4.0 with the finish), 31 calls from
    a buffer object **0.00 ms CPU** (1.1 with the finish); filling into the map is as cheap as into
    cached memory (0.88 against 0.91 ms for 8.4 MB). Batching a row of 15 slots into one call only
    reached 0.059 ms a page, and sampling the atlas before the uploads changed nothing (2.84 against
    2.81), so neither batching nor an atlas ping-pong is worth building. `AE_VT_STAGE=0` is the
    direct-upload control; `staged=` in `VTLANDING` shows how many pages took the stage (fewer than
    `pages=` means it was skipped or full). Gate `P4` (both formats, the full-stage refusal, the
    counters); a 16-byte shift of every copy fails it and the pixel gates.
  **`read=` in that line is NOT addable**: it is the demand map's fence interaction (the PBO map is
  0.02 ms and the parse 0.02-0.05), where this driver surfaces the previous frame's command buffer -
  removing the sync entirely leaves the frame's `ms` unchanged (measured, four alternating runs), so
  a one-frame demand lag buys nothing. `AE_VT_UPLOAD_MB=0` is NOT "no uploads": `PagePool`'s
  `envInt` maps a non-positive value to the default 8.
  `render_probe --repeat <n> --pan <px>` is the still-view and
  camera-navigation instrument (each repaint's PNG is written as `frame-<f>-r<i>.png`), and it is
  how the **timing-sensitive wrong read** at a panned camera was found - see the doc's first open
  item, and note what that item now measures: the defect is a **composite** one, not a page one.
  **THE DEMAND PASS'S GEOMETRY IS GONE: the affine fast path.** A layer with no deformation has one
  Jacobian over its whole surface, so its uv is an affine function of the screen and the pages it
  can sample are the QUAD's page extent - the same union a mesh walk computes, at four vertices.
  `AE_VT_DEMAND_SPLIT=1` measured it on nene at frame 6: all 107 paged layers qualify and they own
  all 1,746,491 triangles the pass walked. A playback frame went from 99.5-114.7 ms to
  90.3-97.5 ms, and at `--zoom 2` the walk's over-demand (5,834 pages wanted, 217 ever resident)
  was making most of the view fall back to the coarse chain - 92,701 samples from the control -
  while the quad demands 18, all resident, and matches within 1. The predicate is conservative
  (mesh key, FFD KEY - not `ffd()`, which is the position storage the blender always fills - a bone
  binding OR a bone-influence target, non-identity wave) and a degenerate screen->content mapping
  falls back to the walk;
  `AE_VT_AFFINE_DEMAND=0` is the control. DR1 now pins the level, residency and the oracle's set
  equality rather than the whole-grid count the walk used to produce, and V1 has a 2.0 case.
  **THE FFD TEST WAS DEAD, SO EVERY FFD-WARPED LAYER TOOK THE QUAD (fixed 2026-11-07).** It asked
  the type of the key `ffdMeshParent()` returns, which is the ImageKey/MeshKey the FFD keys
  displace - never an FFD key - so it was false by construction; the predicate now asks whether the
  timeline holds an FFD key. A quad cannot see a warp: a fragment's uv is the warped mesh's while
  `screenToContent` maps the REST grid. `DF1` is the fixture (2048^2 layer, zoom 4, an FFD
  translation of three level-0 pages): with the quad **max 138 / mean 28.4** against the
  full-resolution control, with the walk **max 0**, 4 wanted pages of the 64-page level-0 grid.
  **AND THE WALK DEMANDED THE WHOLE LAYER**, so the demand geometry shader now CULLS a triangle
  whose screen bbox misses the target (`AE_VT_DEMAND_NOCULL=1` is the control): ballerina at a
  640x640 zoom-1 view, frames 8-13, wants **482 pages without the cull against 250 with it**, the
  frames **bit-identical** - pure off-screen over-demand. The walk's cost is still per triangle
  (the cull bounds the page set, not the geometry); `DF1` is in `verify_mipmap`.
  **THE BONE TEST WAS ON THE WRONG POPULATION TOO** (same session, reasoned + counted, no pixel
  gate yet). `isAffectedByBinding()` names the RIGIDLY BOUND layers, whose draw is one matrix
  (`callGL` takes the outer matrix, inner identity) so their quad would be exact; the layers that
  are SKINNED per vertex are the INFLUENCE TARGETS - every descendant of an active `BoneKey`, where
  `bone().targetMesh()` is its own mesh and `callGL` takes the `useInfluence` path. `AE_VT_DEMAND_SPLIT`
  gained `infl=` to print them; `dinner lab` frame 0 has nine, seven on the quad. The predicate now
  excludes `bone().targetMesh() != nullptr` (conservative: only ever adds walking). It needs a bone
  fixture to become a measured gate (a `BoneKey` computes its maps from a `Project`).
  **THE PAN-CAMERA DEFECT WAS THE MIP TAIL'S READ-WHILE-WRITE, AND IS FIXED.**
  `buildMipTailOnGpu` rendered each level of a chain into that chain while fetching a level of the
  same texture. Legal per IMAGE by the spec, but this driver resolves a whole-texture
  write-while-sample by renaming, so the content depends on what else is in the stream - and the
  paged path's pyramid capture reads every level back right after the build, which is what exposed
  it: with VT on, 240 of 241 chains hash identically across two runs and `384x1715` differs at ALL
  ten levels; with `AE_VIRTUAL_TEXTURE=0` the same two runs hash identically at every level; with
  the tail off (`AE_NO_MIP_TAIL=1`) two paged runs are bit-identical but 20,036 samples from the
  control. A `glTextureBarrier` and a `glFinish` were tried and did not help. The fix renders each
  tail level into a SCRATCH texture and blits it into the chain; two runs at
  `--offset 280 --repeat 8` went from max 223 in an 18x69 strip and 109 samples apart to
  bit-identical runs at max 1 from the control with an empty strip. `AE_MIP_TAIL_OLD_PATH=1`
  reproduces the defect on demand. Before the fix, the page table, the entries against the pool,
  the slot contents, the layout, the tier (`AE_VT_DEMAND=0`, `AE_VT_COARSE=64`), the layer
  (`Layer 19 Copy`, named with `AE_VT_TAG_LAYER=1`, its uv and level bit-identical between paths,
  its coarse chain byte-exact at 9 of 9 levels), the destination texture and the mask tier were
  each ruled out by measurement. Read the doc's Measured section before re-opening any of them.
  The instruments are still the way to ask: `AE_VT_VERIFY_PAGES=end` runs the slot check once after
  the last frame (the in-frame `=1` re-times the frame and can hide the answer), `AE_VT_DUMP_PAGES`
  prints the layout, `AE_VT_MISS_MAGENTA` (a RUNTIME uniform, so it does not perturb the program)
  paints a miss magenta, `AE_VT_ATLAS_SENTINEL` fills a fresh atlas magenta, `AE_VT_HASH=all` +
  `AE_VT_HASH_COARSE` compare a coarse chain with its source level by level, `AE_TRACE_GEO` hashes
  the drawn positions/uvs, and `AE_VT_TAG_LAYER`/`AE_VT_DEBUG_LEVEL`/`AE_VT_DEBUG_UV` put a
  layer's identity, level and uv into the frame.
  Two sampling rules, each found as a whole-frame residual first: **the always-resident coarse tier
  takes the same two-tap reconstruction as the full path** (one bilinear tap there cost 816 px over
  8/255 on nene), and **the `lod <= 0` branch reads `textureLod(..., 0)` on BOTH paths, never
  `texture()`** - the branch is entered on the biased level, the unbiased footprint can still be
  minifying, and the hardware's own LOD would then blend mips (and filter anisotropically) that a
  page stack cannot reproduce (measured on test.anie as 6873 px, mean 0.076, max 43, until both
  paths read level 0 explicitly).

- **The first page-pool atlas is a FIXED 4096^2 (60.8 MB) - examined, measured and kept
  (2026-11-08).** A demand-sized first atlas (2048/3072/4096 by the first landing's wanted pages,
  with a purge-and-re-land when a bigger demand outgrew it) was built, gated (`P5`/`P6`) and
  reverted by decision. It saved exactly the atlas-size difference (50.3 MB) on projects whose
  full chains are ~10-70 MB (`test.anie` 22.0 MB of textures against 72.3 MB; `dinner lab` 307.6
  chains / 88.9 paged; `ballerina` 401.3 / 83.8) and nothing where the chains dwarf the atlas. It
  did not make paging a win for the smallest project: `test.anie`'s whole chain is 9.6 MB, less
  than even the 15.2 MB smallest atlas; the right fix there is a policy that does not page such a
  project at all (the doc's open item 7, not implemented). The 61 MB floor is not a VRAM problem
  (~6 % of a 1 GB card, nothing on an iGPU), so the simpler fixed geometry stays.
- The timeline surface, the ruler and the graph page are **Canvas Painter** hosts (`QCanvasPainterWidget`
  through `PanelHostBase`); Qt ≥ 6.12 is required. The scene models live in `ctrl/` (they read
  `ctrl::TimeLineRow`), the ink decisions in `gui/`.
- **One ImGui context, one backend, one atlas.** Two hosts would need VAOs per context:
  `GraphPanelFrame` records the owning context and rebuilds its objects on a different one.
- `gui::Ink` is the drawing vocabulary (`InkImGui`, `InkQPainter`, `InkCanvas`); `composePanelFrame`
  builds a frame with no rasteriser in it, so two hosts cannot disagree about content.
- The ruler's band height, number rows, tick length and pill metrics are `static_assert`ed against the
  timeline's constants: change one, change both.
- **ImGui text**: `PixelSnapH` on every atlas source (a fractional advance blurs every glyph after the
  first). Text runs are placed by the engine's own top baseline, not a hand-derived ink offset.
- The timeline's **lanes never draw curves** (user ruling). Timeline key/lane/chip hues come from
  `theme::channelColor(type, component)` — one table shared by the timeline and the panel.
- 1px chrome (playhead, ticks, zero rule) is deliberately **not** anti-aliased and sits on integer
  columns; the coverage pass is for curves, handles, the marquee and the guides.
- The viewport overlay engine (`ctrl::GLCorePaintEngine`) has **no `drawPath`, no `setClipRect`**, and
  drops text unless a brush is set. Draw with points/lines/polylines/rects/ellipses/polygons/text.

## Export engine

The engine is `src/ctrl/export/` — namespace **`ctrl::exporting`**, because `export` is a
C++ keyword and `ctrl::export::…` cannot be spelled. A caller constructs an `ExportSpec`
and runs `ExportJob` (or hands it a plan it already resolved with `setPresetPlan`). The
legacy `ctrl::Exporter` facade and `ExportParams.h` are **deleted**; do not reintroduce
either. `MainWindow` has no export logic beyond opening the window.

- **The surface is one window** (`gui::ExportDialog` + `qml/ExportDialog.qml`), with four
  pages: destination → settings → progress → result. The C++ shell owns the window, the
  QQuickWidget and the platform file/palette choosers; every DECISION is in widget-free
  models in `src/gui/export/`:
  - `ExportFormModel` — the spec, the plan, the plain-language summary (`ExportSummary`),
    the base/Advanced rows and the inline validation (`ValidationIssueModel`).
  - `DestinationListModel` — the destination page: the table's `popular` rows as "Most
    used", the platform sections, fuzzy search, the artifact column (`container`), and an
    explicit Custom-format row.
  - `ExportJobController` — start/cancel/progress/result for the dialog.
  - `ExportQueue` + `ExportHistoryModel` — one export at a time, and the persisted record
    (JSON under AppDataLocation, 50 entries, files never deleted) shown by the Exports
    dock. `qml/ExportsPanel.qml` is hosted by `gui/ExportsWidget`.
  The base view never names a codec, container, CRF or bitrate; those are Advanced's rows.
  A correctable field error is a sentence under the field and beside Export — never a modal.
  The window is a FLOATING CARD, not a native-framed dialog: `Qt::FramelessWindowHint`,
  `WA_TranslucentBackground`, an 8px QML card over a `MultiEffect` shadow, and a
  `ModalScrim` child of the main window at 150/255 black. The header is the drag handle and
  carries the close button; edge/corner strips in the 24px shadow margin call
  `startSystemResize`. **The alpha margin needs a compositor**: X11 alpha is composited only
  while a compositor owns `_NET_WM_CM_S<n>`, and MEASURED 2026-11-18, an alpha window on a
  non-compositing X server is viewable and accessible while `import -window root` (and the
  user) sees nothing. So `ExportDialog` checks the selection, and without it uses a 24-bit
  visual plus a 1-bit rounded window region (`applyCardMask`, the same fallback the popups
  use). `AE_EXPORT_CARD_ALPHA=1/0` forces either path; picom v13 redirects the screen but
  leaves the selection unowned, which is why the forcing exists. `scripts/gui/probe_export_card`
  gates BOTH paths (24-bit + visible in the root capture / 32-bit + composited).
  **The card's height follows the page.** Progress/result/queue are statements and ask the
  window for their CONTENT height (`naturalHeight` -> `pageBodyHeightRequested` ->
  `ExportDialog::requestPageBodyHeight`); destination/settings keep the size the user chose,
  restored by `workingHeightRequested` -> `restoreWorkingHeight` (a programmatic resize sets
  `mAutoResizing` so it never overwrites `mWorkingSize`). The request is everything below the
  header hairline (page + 36 body margins + the footer's 60 only on pages that show one);
  `kMinimumHeight` is 280 so the window can actually shrink. Gates:
  `scripts/gui/probe_export_heights.sh` (settings 768, result 362, the last control 34 px
  above the card bottom, Export again restores 768 — measured with xdotool + the control's
  accessible rect) and `tests/form_layout` (progress 420, compact result 192, a warning 262,
  empty queue 200, a long queue capped at 478). The PROGRESS page's height is FIXED: its
  frame/ETA/fit lines come and go during a job, and a measured height made the window
  resize mid-export (caught by `probe_live_preview`'s static control, whose two stills then
  differed because the whole page moved). The RESULT page's column sits in a Flickable
  (contentHeight = the measured column + 32), so a screen too short for a long warning list
  scrolls instead of clipping; a fitted window is geometrically unchanged (the gate's 34px
  gap). The earlier reverted attempt failed because
  its per-page request raced the page change; this one re-asks on `naturalHeightChanged`
  with `Qt.callLater` and the host's request is idempotent.
  **The preview is real output, not a document thumbnail.** `gui::ExportPreview` samples the
  form's `ExportPlan` (first/middle/last output frames) through
  `ExportRenderer::beginPreview`, on a worker with an offscreen context sharing the
  viewport's. `beginPreview` caps the ORIGIN at 480px on its long side and scales the target
  by the same factor, so a 15000px document does not allocate a 900MB target and the chain
  still applies the plan's aspect; the preview then applies the sink's `fitImage` rule to
  `plan.size` so an exact-size destination shows its margins. A visual signature (artifact,
  sizes, alpha, background, fit, selection) stops a name/collision edit from re-rendering;
  the newest request wins. **The two GL workers must never overlap**:
  `ExportJobController::aboutToStart` calls `ExportPreview::stopNow` (blocking) before the
  job is enqueued. The progress page's MIDDLE sample is the fallback poster until the
  live frame arrives (frame 0 is often an empty setup frame). **The samples follow the plan's selection, and the page says so**:
  `ctrl/export/ExportPreviewFrames.h` is the one rule (first/middle/last of the OUTPUT; a
  still is the playhead; a sequence maps output N to selected N; a video resamples), and
  `tests/export_preview_frames` pins a subrange (50..60 -> 50/55/60), a shifted range
  (300..400), two ranges with a gap (10/100/110), a 60->24 fps conversion, a still and a
  sequence. The preview heading states the plan's selected frames (`previewRangeText`:
  "Frames 50 to 60", "Frame 42", "90 frames from 3 ranges"), so 0/100/200 cannot be read as
  hardcoded. **Advanced options are not decoration**: `ExportPlanner::applyManualOverrides`
  recognises the form's custom target by an EMPTY or "custom" id, and a named destination
  applies its codec's CRF/quality knob (or its bitrate where the codec has no CRF).
  **A destination is a PRESET and the format is selectable**: the research
  (`docs/design/export/pro-export-research.md`, Adobe/Resolve/HandBrake sources) shows all
  three keep Format next to Preset. `ExportFormModel::formatOptions` puts the destination's
  own format first and the compatible formats after it; `ExportPlanner::applyFormatOverride`
  keeps the destination's label/size/caps/capabilities and replaces the container;
  `ExportPlan::formatOverridden`/`formatExpected` produce a VISIBLE summary warning ("writes
  WEBM, but Video expects MP4"). A video destination only offers video containers; a
  still/sequence keeps its class and offers PNG/JPEG. `export_form` pins the form;
  `media_exporter_e2e` 13a writes a real WebM and ffprobes it.
  The estimated size is stated when the encoder has a rate (real duration, not whole
  seconds); a CRF export states none.
  **GIF colour is a median-cut palette plus dithering**: one palette over ALL frames (GIMP /
  FFmpeg-palettegen shape; never first-frame-only), mapped with None/Diffusion (Floyd-
  Steinberg, default)/Ordered (8x8 Bayer, stable for animation). `tests/gif_quality`
  measures a gradient: 8x8 block error 3.05 (none) vs 1.87 (diffusion) vs 2.48 (ordered),
  byte-identical repeats; `export_sink` decodes a red-then-blue animation's second frame as
  blue. The UI's Dithering row writes `ExportRequest::gifDither`; the fit loop can drop to
  ordered/none before the other floors (`FitAttempt::dither`).
  **GIF local colour tables are a real option** (Palette: Global/Local). libavcodec writes
  an LCT when the pal8 frame's palette changes (MEASURED; the `palettegen=stats_mode=single`
  + `paletteuse=new=1` reference has `LCT=True` descriptors), so `GifEncoder` builds a
  median-cut palette per frame in Local mode and sets `frame->data[1]`. `tests/gif_quality`
  proves the file-level tables (global 0 LCTs, local 10) and the pixels: a two-scene
  animation's per-frame error 4.35 -> 3.10, file 6,668 -> 26,546 bytes. Global is the
  default; a custom user palette is one table and hides the scope row.
  **The progress page has a LIVE frame**: `ExportJob` emits the frame the sink already
  receives, downscaled to a device-pixel box (360 logical, capped 512) and throttled to
  100 ms; `ExportQueue` forwards it; the controller stores it in
  `ExportPreviewImageProvider` (`image://exportlive/<revision>`); the page switches from the
  poster to it. No second render/readback. `AE_EXPORT_LIVE_PREVIEW=0` is the control;
  `scripts/gui/probe_live_preview.sh` measured 7,911 differing pixels in the live frame area
  between screenshots 1.5 s apart and 0 with the control, at the same 9-11 s export
  duration (run-to-run spread). The settings scrollbar lane is reserved
  (`anchors.rightMargin: settingsBar.width`), so the bar never sits over a field's edge;
  form-row buttons and range rows are 24px like the fields. Decorative middots/em dashes are
  not used in the export UI: commas, colons and labeled facts.
  **The audio LAYOUT is an override with the format's contract model**: Advanced's Sample
  rate (Auto/32/44.1/48/96 kHz) and Channels (Auto/Mono/Stereo); Auto names the resolved
  value. The rate list is intersected with the codec's own declared rates
  (`media::ffmpeg::audioEncoderSampleRates`; libopus refuses 44.1, so WebM never offers it),
  and the planner refuses an unsupported pair with a sentence naming the value and the
  encoder (`ExportPlan::errorField` = `advanced.audioRate`). A value that contradicts the
  destination's pinned spec sets `audioSampleRateOverridden`/`audioChannelsOverridden` and
  the summary says what will be written and expected. Gates: `export_form` §6d,
  `media_exporter_e2e` §11b (ffprobe: 44100 Hz, 1 ch).
  **Rate control, profile, level, keyframes, two-pass and colour are real encoder options**,
  mapped in `src/ctrl/export/EncoderOptions.h` (NOT one libav field each: x264 uses
  `profile`/`level` strings with the level as the idc "41"; x265 uses `profile` +
  `x265-params=level-idc=4.1`; two-pass stats are `passlogfile` / `x265-stats` / libvpx's
  `stats_in`/`stats_out`). Rate control is Quality (the CRF intent) or Target bitrate, and
  the two are exclusive: the form clears its CRF in bitrate mode and
  `applyManualOverrides` skips the knob, or libx264 would prefer the CRF. In bitrate mode the
  fit loop turns the BITRATE (geometric ladder; a cap with Auto derives the start from
  cap×8/duration×0.9), never a CRF the file is not using. Two-pass forces frame capture and
  runs the encoder twice over the same frames; the statistics file is per attempt and deleted.
  A Maximum bitrate is a VBV CEILING for a quality encode (`rc_max_rate` +
  `rc_buffer_size`), shown in Quality mode only and only for libx264/libx265
  (`encoderSupportsMaxBitrate`); the summary says "max N kbps".
  Colour space/range set the RGB->YUV CONVERSION and the stream tag together.
  `encoderHasRateControl` is false for lossless/intra codecs (FFV1/Ut/Huffyuv/APNG/ProRes):
  a synthetic rate there made the fit loop probe identical files. Gates:
  `tests/video_encoder_controls` (ffprobe + decoded Y plane: profile High/level 41, GOP 25 ->
  2 keyframes, full white 255 vs limited 235, 709 red 63 vs 601 81, two-pass stats for
  x264/x265/vpx, a 300 kbps ceiling at 373 vs 1,979 kbps uncapped), `export_form` §6e, `media_exporter_e2e` §11c, `export_cap` (bitrate 518 ->
  270 kbps, no crf in the log), and `scripts/gui/probe_export_advanced.sh` (the rows as
  laid out: the rate-control switch, the profile/level/colour rows, and the audio rows
  hidden on a silent project). A target rate is REQUIRED in bitrate mode (Auto would be the
  encoder's default CRF under a bitrate label); the mode persists only when the user chose
  it. The keyframe row is hidden for intra-only codecs (`encoderIsIntraOnly`: APNG/WebP/
  FFV1/Ut/Huffyuv/ProRes) and the planner zeroes gopSize for them. `probe_export_advanced`
  shows the rows and the mode switch live.
  **The queue is a PAGE in the window**: `gui::ExportQueueModel` is a list model over the
  SHARED `ExportQueue` (rows: label with destination, Waiting/Exporting/Done/Canceled/Failed,
  size, Cancel/Remove/Retry), `ExportQueuePage.qml` shows it, and "Add to queue" enqueues
  without leaving the window. A finished row states the file it ACTUALLY wrote (KeepBoth's
  "cat (2).mp4", not the requested name) and offers Show output (opens its folder). `retryAt` re-runs the SAME row in place (one row per job); the queue PAUSES
  (`setPaused`: the running job continues, nothing new starts) and a waiting row moves with
  `moveUp`/`moveDown` (buttons, not drag). The queue's RESULT HOOK feeds the Exports
  history for every concluded item (the dialog's own export no longer writes history
  itself, or it would double-record); `clearPending` on close drops waiting jobs because
  they hold the live document; a NEW window also drops the FINISHED rows (`clearFinished`
  — the record is in the Exports dock's history, and a finished item's project pointer must
  not outlive the document) and starts unpaused. Gates: `tests/export_queue` (model
  rows/status/actions, in-place retry, pause/resume with no start while paused, reorder and
  the run order it produces, clearPending, clearFinished, the result hook) and
  `scripts/gui/probe_export_queue.sh` (two queued real exports + a retry writes three
  files, pause/resume, remove leaves one row).
  **Destination rows carry name + artifact only, deliberately**: the research
  (`pro-export-research.md`, "How the three present a preset") found none of Adobe
  (Preset Browser), HandBrake (preset list) or Resolve (Render Settings) prints a description
  pane; Adobe's preset **Comments** appear where the preset's settings are, HandBrake's names
  carry the facts. The chosen row's catalogue `<note>` is therefore shown on the BASE settings view
  as an "About <destination>" disclosure (Adobe's Comments equivalent; `ExportFormModel::
  destinationNote`), with the plan's other notes under Advanced → Details, and the browser
  exposes the note as its accessible description (`DestinationListModel::NoteRole`). The
  note is NOT copied into `summaryNotes` any more (two statements of the same thing); an
  UNVERIFIED note still adds its warning. `probe_dest` opens it and measures the paint
  (23,827 pixel-equivalents), since a collapsed QML Text remains in the accessibility tree.
- **One path for video, GIF, still and sequence.** Artifact routing comes from
  `plan.artifact` / `plan.gifPath`; there is no `exportType` branch in the engine. A
  sequence destination therefore cannot write an MP4 into a `.png` (D1).
- **Every output is a transaction**: `OutputTransaction` writes to a temporary file or
  directory *in the destination directory*, `ExportVerifier` reopens it
  (`media::probeVideo`/`probeImage`), then `commit` renames/merges. `abort` deletes it and
  leaves the previous file untouched; cancel is `abort`, not a finished partial (D2–D4).
  The artifact owns the extension: `reconcileExtension` replaces a typed foreign one and
  records a notice (D10). Sequence commits replace the SET and remove the stale tail
  (D9); `KeepBoth` moves the whole set into a new directory.
- **The sink writes only the temporary path.** `VideoSink` / `GifSink` / `StillSink` /
  `SequenceSink`; a failed image `save()` is a `WriteFailed`, not "the directory
  exists". `VideoSink::setAudio` checks the rate/channels and refuses a mismatch (D11).
- **The fit loop is `CapController`.** It asks a caller to encode one `FitAttempt`
  (count + frame provider, no materialised list), so a disk-backed `FrameStore` really
  stays on disk. `planExport` applies the quality intent to GIF's palette knob (D8). A
  capped export cannot stream: the job captures frames (`CapturePolicy::Memory`/`Disk`)
  and the fit loop re-encodes from the store.
- **Audio is one mapping, `AudioTimeline`.** Output frames are the packed selection;
  audio windows are placed in project time, so a track that begins before the range is
  clipped into it rather than dropped (D5). `media::AudioMixer::Config::firstFrame` /
  `sourceFps` are that seam. The buffer length is the video's, derived from
  `resampledFrameCount(selection, sourceFps, outputFps)` — the same function the renderer
  uses (D6). `mute` is the only user restriction; sound is included by default when the
  project has tracks and the destination permits it (D7).
- **Frames leave the renderer at `plan.renderSize`.** `ExportRenderer` is the extracted
  GL path (FBO scaling chain, clipping/filter/destination frames, demand pass, owned VAO)
  and restores the previous VAO binding. The sinks reconcile with `plan.size`.
  `media::fitImage` returns the image **unchanged** for `FitMode::None` (the encoder's own
  scaler stretches it), so the image writers use `sinkFit()`, which stretches for None.
- **The queue runs the job on a worker thread** (`ExportQueue::startWorker`): a
  `QOpenGLContext` created ON the worker, sharing the viewport's, over an
  `QOffscreenSurface`, with `gl::Global` **thread-local** (the main thread's viewport
  registration is untouched). Progress and the result cross back as queued signals — the
  engine never pumps the GUI event loop — and Cancel is a
  `shared_ptr<atomic<bool>>` the job polls between frames (inside a fit attempt too).
  The export window is modal and `MainWindow::openExportDialog` holds the viewport's
  rendering **write lock** for its lifetime, so the worker reads a document nobody is
  editing and the viewport never paints a texture the worker is using; autosave is
  stopped for the same reason. Closing the window with unfinished queue work asks
  first, then cancels and waits for the queue's report.
  `AE_EXPORT_THREAD=0`, or a missing share context (headless), runs the same job inline.
  `queue.usedWorker()` is the instrument the e2e asserts; the app logs which path ran.
  A multi-job queue that outlives the window is NOT built: it would need a document
  snapshot, because the renderer reads the live `core::Project`.
- **The collision policy is a user choice, not a rename.** `ExportFormModel::overwriteMode`
  maps to the engine's `Ask`/`Replace`/`KeepBoth` (Advanced row "If the file exists",
  remembered as `export_overwrite`, default **Ask**). The summary states the consequence
  ("collides.mp4 already exists; the export will be saved as …"), a sequence checks the
  SET's frame pattern rather than frame 1, and Ask + a collision opens the window's
  own confirmation (Replace / Keep both / Cancel) before any engine work. A file that
  appears after the check still fails with `OutputExists`; nothing is destroyed.
- **The name is validated as a file name.** Path separators, Windows' invalid
  `: * ? " < > |`, control characters, `.`/`..`, a trailing dot/space, Windows device
  names, an over-long UTF-8 stem, a folder where a file is needed (and the reverse), and
  a sequence numbering that would outgrow its digits are inline `output.name` /
  `advanced.sequence` errors. A stem that already ends in another media suffix
  ("cat.mov") is a WARNING naming the final double extension ("cat.mov.mp4"), not a
  silent rewrite.
- **The result states the size against the limit** (`exportCapText`): the user's cap if
  one was set, otherwise the destination's byte limit, with "within" or a
  warning-coloured "over". `exportFitText` reports "Fitted in N attempts." only for a
  capped export that needed more than one; the progress page shows the fit loop's real
  attempt count (`CapController::kMaxAttempts`) because an attempt has no honest time.
- **The Exports dock is the dock's verb plus three row actions.** The header is
  `Export project as` (the File menu's own command, disabled without a project -
  `MainWindow::resetProjectRefs` pushes `ExportsWidget::hasProject`) and `Clear`
  behind `ToolMenu`; the record count is gone, because a count is not an action.
  The row's actions reveal on hover **or keyboard focus** (opacity must not hide a
  tab stop) and the ROW owns its hover: a `HoverHandler` on the delegate, never a
  MouseArea under the buttons - a MouseArea's `containsMouse` goes false as soon as
  the pointer enters a button, which faded the actions out from under the pointer.
  "Open destination folder" reveals the FILE via `gui::FileManagerReveal`
  (org.freedesktop.FileManager1 `ShowItems(as,s)` on service/path/interface
  `org.freedesktop.FileManager1`, empty startup id, 2 s blocking timeout); the parent
  FOLDER through `QDesktopServices` is only the fallback (no QtDBus - `AE_HAVE_DBUS=0`
  on Windows - no session bus, no owner, an error reply, or a file that is gone).
  `Qt.openUrlExternally("file://<file>")` is NOT the primary path: it opens the
  folder and selects nothing, which is the defect this replaced. "Show export log"
  (`ExportHistoryModel::openLogAt`, falls back to the log's folder) is a diagnostic,
  so it is the row's CONTEXT MENU (a right `TapHandler` on the row, so it works over
  the buttons too; `Popup.Window` with a SQUARE background like `DockTab`'s menu,
  because a dock popup is clipped in-scene and has no platform shaping). A
  successful row says NOTHING - only `Canceled`/`Failed` are ink (muted/danger;
  the accent is a selection, never a status). Gate: `tests/exports_panel`
  (`QTEST_MAIN` offscreen; the bus and the launcher are recorded through
  `FileManagerReveal`'s two hooks and `QDesktopServices::setUrlHandler`, so it needs
  no file manager and launches nothing; `AE_EXPORTS_PANEL_SHOT=<png>` is its review
  capture). A synthesized hover/click must carry the GLOBAL point
  (`pos + window->position()`), or the delivery agent maps it off a popup window.
- A local `tr()` helper inside a `QObject` subclass is dead code: inherited `QObject::tr`
  wins in unqualified calls. `ExportJob` uses `tr()` deliberately (its context is
  `ExportJob`); do not add a free helper and wonder about `-Wunused-function`.

- **A queue row reorders by BUTTONS or by dragging its handle.** The handle is a
  pointer affordance for the same action the buttons expose (so it is
  `Accessible.ignored`); it calls `ExportQueue::moveTo(from, to)` once, which
  refuses a span that crosses the running row or a finished one (the buttons
  never cross them either) and keeps `mRunningIndex` correct across the
  remove/insert. `probe_queue_drag` drags one waiting row above another and
  reads the accessible extents back; `export_queue` pins the order and the
  refusals.
- **The export window's scroll bars are PAGE children with a trailing gutter.** A bar
  attached inside the Flickable/ListView sits on the content edge: every field touched
  the pill and the destination rows' artifact labels ran into it. Every scrolling page
  reserves the lane plus 8px and the bar is declared out of the view (`ScrollBar.vertical: <bar>`
  where `<bar>` is the page's child). `form_layout` maps each page's right edge and the
  bar's left edge into page coordinates and fails under the gutter — it loads the real
  destination page with `DestinationListModel` to cover the list too.
- **Closing with unfinished queue work ASKS** (`ExportDialog::reject` → the
  `closeConfirmVisible` Q_PROPERTY, bound by the QML scrim through the context property
  `exportDialog`). The confirmed answer stops the running item, drops the waiting ones
  and WAITS for the queue's report before closing (`closeStopping`): the window holds
  the viewport's write lock, and releasing it while the worker still reads the document
  is the race the wait prevents. A queued job holds a raw pointer to the live document,
  which becomes editable as the window closes. A close with only finished rows is
  silent. Do not "fix" this into a
  silent cancel; `probe_export_queue` stages two paused jobs, keeps them through
  "Keep exporting", then stops them and asserts no file was written (and the
  question's plural count).

- **Presets are the deliverable's rows, keyed by destination.** `ExportFormModel`
  is the store (QSettings `export_presets/<destinationId>`, one JSON object per
  name); `applyPreset` runs the ordinary setters under `mApplyingPreset`, so the
  plan/summary/validation refresh exactly as they do for a user edit. The
  selected preset's modified state is compared as a JSON subset (extra keys in a
  newer preset do not read as modified; saving under the SELECTED name updates
  that preset, any other duplicate is refused). The marker is `(Modified)` inside the
  combo's own label: a separate Text child in the row did not lay out when it
  appeared (measured live). A preset also has a portable JSON form
  (`exportPresetToPath`/`importPresetFromPath`): the envelope names its format,
  version and destination, a foreign/malformed/newer file is refused inline, and
  an import whose name exists is numbered. Deleting asks first, and the overflow
  menu is keyboard-operable (focus on open, arrows, Return/Escape; a disabled
  row is skipped). `probe_presets` saves, edits, applies, deletes (with its
  question) and opens the file menu through the window; `export_form` pins the
  model, persistence and the file round-trip; `form_layout` pins the menu's
  keyboard path.

- **A GIF's settings preview is palette-mapped, not the render.** The strip calls
  `media::GifEncoder::previewFrame` with the plan's table size/dither/scope (and
  custom palette), and `ExportPreview`'s signature carries those values. Global's
  table comes from the SAMPLES (first/middle/last), so the UI says "built from
  these frames"; Local builds per frame. `tests/gif_quality` proves the Global
  preview equals the encoded file's decoded frame pixel-for-pixel.

- **A named quality number belongs to the encoder's own KEY.** `ExportFormModel`
  stores `mQualityOverrideOption` (`crf`, `quality`, or a GIF's `palette`) with the
  label and writes `manualEncOptions` with that key; guessing the key from the
  display label would write `quality` for a GIF's "Colours". Choosing a quality
  bucket MUST clear `spec.manualEncOptions` too: resetting only the member left
  the plan applying a number the combo no longer showed. A knob change or a
  destination/format switch clears it as well. A GIF's palette size is an
  Advanced "Colours" field (2–256, Auto), the Photoshop Colors / ScreenToGif Max
  colors control. `tests/export_form` pins all of it.
- **The fit loop starts at the plan's own quality number, never at the table's
  best.** `CapController` reads `plan.config.encOptions[knob]` (clamped to the
  table's range) as the ladder's start; seeding from `best` silently RAISED a
  named setting whenever the larger file fit (64 colours -> 256, CRF 30 -> 19).
  A cap may degrade, never improve. `tests/export_cap` pins the named seed.
- **Rate control is offered only where `encoderHasRateControl(codec)`.** An
  intra-only codec (APNG, ProRes, FFV1, WebP, GIF) ignores a rate; the form's
  bitrate row, `ExportPlan::bitrateMode`, `applyManualOverrides` and the
  summary's estimate must agree on that one answer, or the panel projects a size
  for a file the encoder made from a different setting.
- **The settings page's Advanced section is a Loader in an OVERLAY, and the page
  has NO horizontal range.** A layout child that is invisible when the page is
  built is not repositioned when it becomes visible (Qt Quick Layouts re-runs for
  a visible child's height change, not its visibility): the direct ColumnLayout
  stayed at y=0, width 337, and the content height did not move (583 -> 583).
  The body is a Component instantiated by a Loader placed from the disclosure's
  geometry, and the Flickable's `contentHeight` is
  `max(pageColumn.implicitHeight, advancedOverlay.y + advancedOverlay.height)`.
  `contentWidth` is the viewport. The gate is a RIGHT-EDGE scan of every visible
  leaf control (`form_layout::checkControlsFit`), not a contentWidth comparison;
  it caught the checkbox label delegate, the preview tiles' integer rounding and
  the File field's implicit width. Do not reintroduce a horizontal scroll range
  to "fix" a row: make the row shrink/elide.

Gates: `export_output`, `export_sink`, `export_job` (including cancel from another
thread through the queue's shared flag), `export_audio`, `export_cap`, `export_history`,
`export_form` (every destination, the name rules, the collision policies and the catalog
contract), `destination_picker`, `picker_keyboard` (the real destination page),
`form_layout` (the settings page, the queue/result/destination scroll gutters),
`persist_state`, plus the real-path
`media_exporter_e2e` and `export_encoder_fallback` under Xvfb. The e2e's last section
runs an export through `ExportQueue` and asserts `usedWorker()` — the worker path
(shared context, thread-local `gl::Global`, queued result) is gated on a real project.
GUI probes: `probe_dest`, `probe_export`, `probe_export_surface`,
`probe_export_validation`, `probe_overwrite` (Ask → confirmation → Keep both leaves the
old file byte-identical and writes a numbered MP4), `probe_quality`, `probe_reexport`
(seeds `export_overwrite=keepBoth` for its repeat), `probe_exportbg`, `probe_still`,
`probe_export_advanced` (rate control, profile/level/keyframe/colour, audio rows),
`probe_export_heights` (per-page window heights), `probe_export_queue` (the queue page
and the close question), `probe_export_card` (both card-visual paths), `probe_live_preview`
(the 10 Hz still vs its control), `probe_presets` (save/apply/modified/delete in the
window), `probe_queue_drag` (a waiting row moves by drag) and `probe_result_cap`.
**The header menu popups are not in the accessibility tree** (measured 2026-11-18);
probes drive the menu with `export_menu_entry` from `scripts/gui/_lib.sh` (File → Down →
Return), and every one asserts its destination page opened. The popup IS a separate X
window named "File": the helper waits for it, focuses it, presses **Home** to clear the
current row, and then walks. The first Down after that clear is consumed by the scene
(Home + 6 Downs reaches "Export project as"; 6 without Home landed on "Save project as"
and the dialog never opened). `xdotool windowfocus` sets the X focus without a WM;
`windowactivate` is an EWMH request only a window manager honours.

## Masks and filters

- `core::FilterMask` / `core::MaskKey` are one 8-bit field in the node's content space at the
  **content's own resolution** - one texel per content pixel, a quarter of the layer's RGBA image.
  The 1024-texel cap they used to carry was an unforced optimisation (a 15000 px canvas became a
  15 px grid); no release shipped masks, so nothing is kept compatible, and `kMaxStoredTexels`
  (32768) is only a sanity bound against a corrupt file. The neutral value is **per channel**
  (amount starts white, time offset starts black) and a neutral mask must cost **nothing**
  (`isPainted`, `filterValueIsActive`).
- **A mask is NOT "low frequency"**: hard edges and painted texture are legitimate, so a mask needs
  the same sampling treatment as an image (mips) and its pyramid must be updated INCREMENTALLY from
  the stroke's dirty box, level by level, not regenerated whole. Any note that called masks soft
  was wrong. The sampled read is now the same two-tap reconstruction as the layer
  (`sampleMask`): the old `texture()` was the hardware's implicit LOD on BOTH paths, and a page
  stack cannot reproduce it - so the full path changed too, by design.
- **A mask's chain is `CLAMP_TO_EDGE`, not border colour**: `MaskMipChain::create` sets it, and a
  paged mask must mirror it exactly - `MaskPyramid::fillPage` repeats the level's edge texel in
  the gutter and `sampleMask` clamps each tap's texel position. A zero gutter would darken the
  field's outermost texels against the full chain's clamp. The mask copies its field's *content*
  pixels, so its levels and the layer image's are separate pyramids (`MaskPyramid`, span-1 CPU
  boxes) even when their sizes match. The pyramid does not copy level 0 - that is the field the
  mask's Data owns, and the page fill reads it in place (a 4096² mask's levels are 5.33 MiB, the
  full copy it used to keep was 21.33).
- **An ANIMATED mask is a paged VIEW, not a field per frame.** `TimeKeyBlender::blendMaskKey`
  installs `MaskPyramid::setBlend` over the two keys' own pyramids: level 0 is the same integer lerp
  a materialized field would hold, levels above are the lerp of the two chains, and the expansion
  keeps ONE pool resource across frames, refreshing its coarse chain and resident pages only when
  the weight, either field's stamp, or the key pair changed (`VirtualTexture::refreshMaskView`).
  **The blended expansion must report `isPainted`** (set from the keys): while it did not, an
  animated matte was not drawn AT ALL - no `.anie` in the dataset has a mask key, so `AM1` is the
  only coverage. Measured (Release, 900x700 / 2048² / 4096² medians, frames 1-24): view
  **2.76 / 4.38 / 6.56 ms** against materialized (the `AE_VIRTUAL_TEXTURE=0` control)
  **2.39 / 7.60 / 31.33**; the first frame of the interval pays both keys' pyramid builds and is
  coarse for one frame. `AE_AM1_FIELD=<n>` sizes the gate's fixture. The refresh's page uploads are
  still direct client uploads: the landing's staging ring is two phases per frame and a third would
  reuse a slot a frame sooner than its fence assumes.
- A layer mask's overlay is a flat rubylith **over** the composite (`Kind_MaskOverlay`), not a tint; the
  thumbnail and tree chip show the matte itself in grayscale.
- The brush is one model (`ctrl/Brush.h`): `BrushStroke` walks spacing between samples and carries the
  remainder; `brushFalloff` is flat core + smoothstep, and its GLSL copy is injected into the shaders.
- `FilterActivity.h` answers "does this filter do anything" from the **blended value**, not from the
  presence of keys.

## Theme, fonts, text

- Colours come from `theme::Colors`; QSS substitutes tokens **by name** (`%1`-style placeholders collide
  with literal percentages).
- A rule drawn **on a floater** uses `floaterEdge`, not `hairline`: in the dark palette `hairline` equals
  the floater body (1.00:1). `hairline` is correct on `base` (dock sashes, tree guides, lane seams).
- **Typography is a design system** (`docs/design/ui/typography.md`). `Main.cpp` sets
  `QApplication::setFont(qmlUiFont(locale))`, so the application font, `Qt.application.font`,
  the dock's `uiFont` and `theme.fontBody` are ONE font (Geist 8pt by default). QML reads the
  roles from `QmlTheme` — `fontCaption` (0.875x), `fontBody` (1.0x), `fontLabel` (1.0x Medium),
  `fontHeading` (1.0x DemiBold), `fontSection` (1.25x), `fontTitle` (1.5x), `fontOverline`
  (0.875x DemiBold, letter-spaced) — with `lineHeight` 1.25 for wrapped text. There is NO
  `font.pixelSize`/`font.family`/`font.pointSize` left in `src/gui/qml/`; use a role, not a
  literal. Shared controls default to `theme.fontBody`/`fontLabel`; `theme.toolFieldHeight` is
  24 for every field, `theme.listRowHeight` 28 for a list row. Do not set `renderType`; the
  property tree and the export dialog are both Qt Quick text, so the same base family/size is
  the same antialiasing. `tests/form_layout` sets a known base and gates the field/label/button/
  summary fonts.
- **Never assign `font:` and a `font.*` subproperty on the same Text**: QML refuses it
  ("Property has already been assigned a value") and the scene does not load. A role that
  needs a weight/letter spacing carries it in the token (`fontHeading`, `fontOverline`).
- **One form grammar**: every row is an `(AeFieldLabel, field)` pair in one GridLayout, label
  column 104px (the label component owns the floor), fields in the second column. A group
  heading is `fontHeading`, not a field label; choices fill the field column, numbers keep a
  measured maximum. A selected list row is a 6% accent wash + 2px accent rail (`TreeRow`'s
  treatment), never the 40% `theme.selection` fill.
- Counts use Qt numerus (`%n key(s)` → "1 key", "2 keys"); the source string never prints `(s)`.
- A disabled/degenerate control must be asserted in **both** directions, and a binding that throws
  writes no value — keep the stderr check that catches `TypeError`.

## Translations (`assets/locale/*.ts`)

```bash
ninja -C build 'src/gui/update_translations:Debug'   # the :Debug / :Release suffix is REQUIRED
$HOME/Qt/6.12.0/gcc_64/bin/lrelease assets/locale/translation_es.ts   # not on PATH
```

- lupdate renumbers every `<location>`: never hand-edit a catalog.
- `translation_en.ts` holds the source language's `numerus="yes"` messages — and their English
  plural forms are FILLED, not a stub: `%n frame` / `%n frames`. `LocaleDecider` falls back to `en`
  when the system language has no catalog (e.g. Czech), precisely so `tr("%n frame(s)")` never
  reaches the user as "1 frame(s)". Keep those forms translated; an empty form is the shorthand the
  user sees.
- lupdate sees only files in `AE_I18N_SOURCES`; a `tr()` elsewhere is invisible **with no error**.
- A lookup in the wrong **context** returns the English source without error. The panel's context is
  frozen at `gui::ImGuiOverlay` although that class is gone: the context is a catalog key.
- ctest gates the catalogs' two source checks as `i18n_tr_contexts` and `i18n_export_targets`
  (`scripts/i18n/*.py`); `scripts/run_suites.sh` used to run them before the binaries. Nothing gates
  "no unfinished entries", and the five translated catalogs carry **703 unfinished entries each**
  (measured 2026-12-06) - that is a translation backlog, not a suite failure.

## Qt Quick scenes

- **A factory-provided accessible interface does not put an item in the accessibility WALK.**
  An item is walked only when it declares its own accessibility (`Accessible.role`); the
  factory is then asked for the interface and wins over Qt's default. Without the role the
  item is skipped but its children are still listed, so the projection looks half-alive:
  measured 2026-11-23, the object tree rows were drawn and their "Hide <row>" buttons were
  on the bus while the rows themselves vanished after File > New project (0 `table cell`
  nodes). `TreeRow.qml` declares `Accessible.role: Accessible.Cell`; the factory still
  supplies the name, states, screen rect and Press action. `tests/object_tree_panel` and
  `probe_visual_select` gate it.
- **A factory interface with `childCount() == 0` ENDS the walk, and
  `queryAccessibleInterface` on a bare `QQuickItem` answers null.** So the row's own controls
  (`Hide <row>` eye, matte chip) must be handed out BY the row's interface: they are nested
  Items, not direct children, and Qt Quick has no queryable object for either. They carry
  factory markers (`aeAccessibleEye`/`aeAccessibleChip`) read by
  `QmlFormAccessibility.cpp`, which recurses the item subtree for those markers; the
  factory supplies role, name, rect, state and Press. A control declared only with
  `Accessible.*` is invisible to the row's walk (measured 2026-11-23: adding the row's Cell
  role made both weight probes fail at the first `Hide <row>` lookup until the factory owned
  the controls). `parent()` walks up to the nearest interface because a control's direct
  QQuickItem parent is decorative. **A row kept beyond a scroll pane is INVISIBLE**, not just
  off-coordinate: the factory intersects the row's scene rect with the pane's own QQuickWidget
  window, so a delegate the ListView keeps alive (`cacheBuffer`) no longer tells a screen
  reader that a scrolled-out layer is on screen (measured 2026-11-23: `Hide Layer 26` read
  `hidden` below the pane and `showing` after scrolling it in; every panel is its own
  QQuickWidget, so its window is the clip). Gates: `probe_weight_multiselect`,
  `probe_weights_bake_paint`, `probe_visual_select`, `tests/object_tree_panel`.
- A `Repeater`'s delegates are not in the root's QObject tree — walk `childItems()` too.
  The same is true of a `ListView`'s: the `DelegateModel` owns each delegate's QObject,
  so `findChild`/`findChildren` on the scene finds NONE of the rows (measured: a 3-row
  list, 34 items in the QObject tree, zero rows). `object_tree_panel` reads its rows
  through accessibility for this reason; `exports_panel` walks `childItems()`.
- **A Slider whose range excludes its initial 0 writes `from` back as a user edit.** `ToolSliderRow`'s
  gauge starts `syncing: true` and only lets writes through after `Component.onCompleted`, so the
  construction clamp is not mistaken for a user edit. Measured: the brush **Size** row showed "1" for a
  default radius of 50 (and the rejected field tool's 1..2000 radius row showed the same at a larger
  scale). Any row with `from > 0` relies on this; a probe that sets such a field should assert the
  model's default first.
- **A centred column with a conditional line moves every child above it.** The progress
  page's frame/ETA/fit lines appear during a job; with an auto-sized column the poster
  jumped ~28px and the live-preview control's two stills no longer matched. Reserve a fixed
  block for the transient lines (`Layout.preferredHeight`) and keep the PAGE's own height
  constant; `probe_live_preview` is the pixel gate (control 0, live 7,911).
- **A `Column`/`Flow` does NOT re-run its layout when a child that was invisible at build time becomes
  visible**: the child keeps the y it had (0) and its own nested Column can keep `implicitHeight` 0.
  A panel whose row set changes must be built lazily (the Tools dock's active panel is a `Loader`,
  rebuilt from a structural `panelKey`) or use explicit heights; adding a sub-pixel width nudge does
  NOT fix the inner Column. Measured while migrating the mask target chooser.
- **Tooltips: one token.** `QmlTheme::kToolTipDelayMs` / `kToolTipTimeoutMs` feed `AeToolTip` and are
  mirrored into `QStyleHints`; stock `QtQuick.Controls.ToolTip` uses the Basic palette and is
  unstyled, so no QML call site uses it.
- **Hide the header tooltip from C++, not `Component.onDestruction`.** A destruction handler that
  calls back through a context property (`headerHost.hideHeaderToolTip()`) cannot resolve the call
  while the scene is torn down: every probe log carried "Unable to determine callable overload" with
  an empty candidate list (measured 2026-11-23, HeaderSlotButton/HeaderMenuItem/ToolIconButton).
  `HeaderBar::showHeaderToolTip` connects the owner's `destroyed` to `hideHeaderToolTip` with
  `Qt::UniqueConnection`, so the platform tooltip dies with the control that showed it. The same
  class of bug makes bindings read a context property after the model behind it is gone (menu
  titles, the exports dock's history/queue): guard the lookup (`typeof x !== "undefined" && x !== null`)
  — a null model is an empty, disabled row, not a TypeError per binding on every exit.
- **A child of a Layout is sized by `Layout.preferredHeight`, not `height`**: the mask Target
  `AeComboBox` carried `height: 23` inside `ToolRow`'s `RowLayout`, the layout ignored it, and the
  combo kept its 28px dialog implicit height while every numeric field was 23. The Tools dock has one
  `theme.toolFieldHeight` (24) and 28px rows now; use the Layout property for any control inside
  `ToolRow`.
- **A numeric field's wheel belongs to the field only while its text editor has focus**
  (`ScrubSpinBox`'s `WheelHandler` gates on `editInput.activeFocus`); outside edit the wheel must
  reach the enclosing `ScrollView`, or a long form cannot be scrolled from over its fields.
- **`parentItem` is a C++ getter**: in QML it is `undefined`; walk the item tree with `.parent`.
- **QML bindings cannot track `mapToItem`**; and there is no `mapToScene` — use `mapToItem(null, ...)`.
- **A called `Q_INVOKABLE` registers no binding dependency** (use the property form). The
  same holds for a **QML function** that reads a CONSTANT model object and then calls C++
  lookups on it: `visible: page.issueText(field)` never re-evaluated when an issue was
  raised after the page was built (the bitrate-mode requirement was only in the footer,
  whose `firstIssueText` is a NOTIFY property). `ExportFormModel::issuesRevision` is the
  dependency the function reads; any "derived text" helper over an invariant model needs
  its own revision, not a `Connections` list of every write path.
- **A zero-height item still paints its children** — use `visible: false` to remove it from the paint.
- **`Timer { interval: 0; repeat: true }` was measured NEVER to fire in a scene**, while
  `interval: 1` fires on the next turn. A retry loop written with a 0 ms timer simply never
  runs (found while re-focusing a row after a model reset; the timer reported
  `running: true` and `onTriggered` never came).
- **A property BOUND to a child item is initialized before that child exists**, so
  `readonly property Item field: someChild` stays null forever. Assign it in
  `Component.onCompleted`. (An id is not a property change, so a binding never re-evaluates
  it. This is how a delegate hands its field to the scene without a `findChild`.)
- **A model reset destroys a view's delegates.** `commandcore::BindingEditorModel::rebuild`
  runs on every `bindingsChanged` and resets, so the item that had focus is gone after an
  edit; the scene re-focuses the edited row from the model's `lastCapturedId`.
- **A delegate's `required property int index`** is shadowed by a same-named component property.
- **`QQuickWidget::keyPressEvent` never calls the base** unless you do; with no active focus item it
  ends the key walk and kills every rebindable command.
- **A child drag inside a `ScrollView` loses the grab** — set `preventStealing: true`.
- **A scroll bar's thickness comes from the bar's `padding`**, not `contentItem.implicitWidth`.
- **A `modal: true` popup swallows the press on its own field.** `modal: false`.
- **`AeButton` has a 72px implicit-width floor**; three in a row overflow a 220px dock.
- **A tab-scoped header control must keep its box** (`retainSizeWhenHidden`), or the dock and then the
  window change size when tabs switch.
- **`onClosed`-time measurements**: a binding over `mapToItem`/`Window.height` evaluates once — measure
  in the open handler into plain properties.
- A locale/format default that hides a row must be asserted in both modes; a `TypeError` in a binding is
  silent.

## Object tree and lanes

- The tree's first `table cell` row is the top node; child layers appear only when the folder is
  expanded, and only a CHILD row gives the Properties board a target.
- The expander is the branch indicator at `(rowX - 12, rowY + rowH/2)` from the row's own rect; it
  toggles on ONE click. A double click on a **folder** row expands/collapses it; on a **layer** row
  it opens the rename editor (`TreeRow`'s `hasChildren` is the folder test). The row used to
  rename for both, which is the reported "double-clicking a folder renames it". Expansion
  REBUILDS the rows, so a delegate kept across it is stale - re-address it before a second
  gesture; `tests/object_tree_panel` gates the folder expand/collapse and the layer's editor.
- **An unkeyed channel is stored as a BASE VALUE, not a "default key"**: the API is
  `TimeLine::baseValue()` / `setBaseValue()` / `kBaseValueIndex`, and `TimeKey::isBaseValue()`.
  The tree action **Add keys at playhead** materializes the current value as an explicit key at the
  animator's current frame (channels already keyed there are skipped); frame 0 is not special.
- A collapsed folder with keyed descendants gets a **summary lane**: its own ink, one rounded triangle
  per frame, fill-only, `TimeLineRow::summaryRect()`; the tree's row height follows the same rule.
- Row seams are **solid** (`trackEdgeColor` 70 %); key-type separators inside a row are **dashed
  4-on/4-off** (`trackSeperatorColor` 40 %). Do not make them look alike.
- A key is drawn at `kKeyDotRadius` but picked at `kKeyHitRadius`; a proportional key is a **ring**.

## Known-good conventions worth copying

- **`slots` is a Qt macro** (like `signals` and `emit`): a local `std::vector<...> slots;` expands to
  nothing, and the compiler says "declaration does not declare anything" and then "expected
  expression" at the first use. Pick another name.

- A dropped gesture is not an undo: keep the pushed command, drop only the transient state.
- Clearing state and repainting are two duties; a transient view that a drag repaints must ask for the
  repaint when it clears.
- A gate that excuses a region must still assert the region is **occupied on both sides**, or the excuse
  becomes the hole.
- **`util::LinkPointer` has an explicit copy assignment** because value containers (`QVector<
  SkinWeights::NodeWeights>`) relocate it and the implicit one is deprecated against its user-provided
  copy constructor. The assignment relinks the copy to the same `LifeLink`; do not delete it to "simplify"
  the class or the next `QVector` of a record type warns and, worse, could move a stale link.
- **A derived chooser must not rewrite a tool parameter silently.** The Mask tool's target list is
  derived from the current node/frame, but the brush's target is a PARAM the host pushes to the
  driver on `changed` alone: a re-aim that emits only `maskChanged` leaves the panel showing one
  field and the editor writing another, so every stroke silently no-ops (the project-load report).
  `ToolViewModel::writeMaskTarget` is the one write; a list that offers nothing is
  `MaskParam::clearTarget`, never a stale lane, and the last effective target is the preference a
  later list restores.
- **Detach driver consumers before `DriverHolder::create`/`destroy`.** `create` deletes the outgoing
  driver immediately, and the tree publishes its selection while `setProject` runs, so a widget still
  holding the pointer reads freed memory and the old project. `MainWindow::resetProjectRefs` sets
  `ViaPoint` first, detaches the viewport/tool/target, rebuilds the driver, sets every project-scoped
  view (the tree LAST, because it publishes the selection), then attaches the new driver.
- Measured claims name their number; a claim you did not measure is marked as inference.
