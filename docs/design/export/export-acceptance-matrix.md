# Export acceptance matrix and critical coverage audit

> **Status note (2026-12-16):** Sections 1–7 are the historical audit snapshot taken before the
> `export-hardening`/`export-queue` fixes (worktree/paths and counts there are as of 2026-12-12).
> Section 8 records the acceptance lane and product tests that now exist, and the residual
> environment/CI items. For the product contract see `export-product-decisions.md` §7.

Companion to `docs/design/export/export-hardening-decision.md`. This is an audit of what the
existing export tests actually prove, what they only appear to prove, and the independent
black-box acceptance lane required before the exporter can be called ready.

- Worktree: `/home/gambot/dev/.agent-work/wt/export-hardening`
- Scope read: `tests/export_*`, `tests/media_export_target.cpp`, `tests/media_exporter_e2e.cpp`,
  `tests/exports_panel.cpp`, `tests/destination_picker.cpp`, `tests/picker_keyboard.cpp`,
  `tests/form_layout.cpp`, `tests/persist_state.cpp`, `tests/gif_quality.cpp`,
  `tests/video_encoder_controls.cpp`, `tests/media_video_encoder.cpp`,
  `tests/media_audio_mixer.cpp`, `tests/CMakeLists.txt`, `scripts/gui/probe_*.sh`,
  `scripts/gui/_lib.sh`, `scripts/gui/run_probes.sh`, `src/ctrl/export/`,
  `src/ctrl/ExportTarget.*`, `src/media/`, `src/gui/export/`, `src/gui/ExportDialog.cpp`,
  `src/gui/MainWindow.cpp`, `assets/export/ExportTargets.txt`, `/home/gambot/dev/.agent-work/TEST-RULES.md`.
- No code was edited, no build was run, no commits/pushes were made, `notes.md` was not touched.
  Claims below are read from the cited lines unless explicitly labelled measured/inferred.
  **Measured** means a concrete count/parse run during this audit; other statements are
  inference from source.

---

## 1. Verdict

The existing suite is a large **model/unit and helper-coverage** suite, not an acceptance
suite. It is useful for catching model drift and encoder plumbing regressions, but it does not
establish that the shipped export path produces correct, playable artifacts or that the UI
drives that path safely.

Highest-confidence conclusions:

1. **The confirmed `ExportJob` fit/verification defect is invisible to the committed tests.**
   `ExportJob` verifies against the pre-fit `plan.size`, `outputFrames`, `outputFps` and
   `durationSeconds` (`src/ctrl/export/ExportJob.cpp:238-254, 580-613, 664-680, 711-712`), and
   never sets `VerifyExpectation.container` (`ExportJob.cpp:667-679`;
   `ExportVerifier.h:15-28`). No *committed* test passes a nonzero `ExportJob` cap with
   verification on: `media_exporter_e2e`'s `imageSpecFor` has an `aCap` parameter
   (`tests/media_exporter_e2e.cpp:149-164`) but every committed call omits it
   (`:476`, `:509`, `:552`, `:599`, `:1015`); `export_cap` uses a fake byte model and callback
   (`tests/export_cap.cpp:56-67, 128-150`); `media_export_target` calls `exportWithFit`
   (`src/ctrl/export/CapController.cpp:534-...`) directly, not `ExportJob`
   (`tests/media_export_target.cpp:2580-3104`). **During this audit the working tree gained
   uncommitted additions to `tests/export_job.cpp` (and an `assets.qrc` link in
   `tests/CMakeLists.txt`)** adding red-before `ExportJob` cap tests with a `NoiseRenderer` and
   real sinks; they are the right direction but are not committed, were not built/run by this
   audit, and still use the linked `media::probeVideo`/`probeImage`/log text as their oracle
   (see F1/F2).
2. **The verifier is neither independent nor complete.** It is a structural re-open using the
   same linked libav family as the encoder (`src/media/FileVerifier.cpp:24-79`), with a ±1 size
   tolerance for every artifact (`ExportVerifier.cpp:20-24`), and for video/GIF it checks only
   width/height, audio-stream count and an approximate duration
   (`ExportVerifier.cpp:143-236`). It never checks video frame count, frame rate, codec,
   container, alpha plane, pixel content, loop count or GIF timing; `VerifyExpectation::gif`,
   `outputFrames` and `fps` are largely unused for video (`ExportVerifier.h:17-24`;
   `ExportVerifier.cpp:143-236`). The APNG/WebP/GIF image-container fallback is dead because
   `ExportJob` leaves `container` empty (`ExportVerifier.cpp:151-155`;
   `ExportJob.cpp:667-679`).
3. **Several "conformance" checks bypass the export engine or silently omit assertions.**
   `media_export_target` writes still/sequence artifacts with raw `frame.save()` and hardcodes
   `still`/`frame0001` names instead of `StillSink`/`SequenceSink`/`OutputTransaction`
   (`tests/media_export_target.cpp:1781-1840`), and encodes GIF rows with `media::GifEncoder`
   directly rather than `GifSink`/`ExportJob`, asserting only `gn > 0` and dimensions, not
   frame count/loop/delay/alpha pixels (`:1740-1778`). Platform rows are skipped
   (`:479-481`, `:1730-1733`); ImageMagick pixel assertions print `SKIP` and still pass when
   `magick` is absent (`:1954-1990`); missing hardware encoders print "untested"
   (`:3516`); `formatOverride` becomes a no-op if libvpx-vp9 is absent
   (`tests/media_exporter_e2e.cpp:874-906`); exact-size skips with `check(true)` on a square
   project (`media_exporter_e2e.cpp:529-531`).
4. **Key product flows are only exercised by unregistered Linux shell probes, or not at all.**
   No C++ test constructs `ExportDialog` or `ExportJobController`; `persist_state.cpp:13-15`
   claims wiring through the real dialog constructor/close path, but the file only drives the
   models and helpers and never references `ExportDialog`. `export_queue` uses
   `enqueue(nullptr, ...)` so every job fails in the planner before a renderer exists
   (`tests/export_queue.cpp:75-86, 150-163`). Queue worker, close-confirm, pause/retry/drag,
   result-page text, overwrite confirmation and app-level export are covered only by probes
   under `scripts/gui/`, which are not registered with CTest, spawn the app repeatedly, use
   fixed sleeps/xdotool/AT-SPI, depend on Linux tools, and treat stale/absent fixtures as
   skip or `|| true`.
5. **Windows is a configuration branch, not a verified acceptance target.** The CMake helper
   selects the `windows` platform plugin for `display`/`e2e`/`gpu` gates without the Linux
   headless-X device assertion (`tests/CMakeLists.txt:187-205`), while external tools
   (`ffmpeg`, `ffprobe`, `magick`, `python3`+PIL) and all GUI probes are Linux/POSIX-oriented.
   No Windows job covers the shared-context worker, long/Unicode paths, ACL-denied output,
   disk-full behaviour, long path prefix, or the app-level export flow.

---

## 2. Existing coverage inventory (what is really being tested)

| Test / file | Label / harness | What it actually checks | Independent oracle? | Principal gap |
|---|---|---|---|---|
| `tests/export_job.cpp` | `headless`, QtTest, fake renderer/sink + (uncommitted working-tree additions) `NoiseRenderer` + real sinks | Committed cases: success/cancel/write-fail/render-fail/verify-fail/Ask/sequence lifecycle; `verify=false` on success (`:185-307`); verify failure only writes `"fake"` text (`:411-416`). Working-tree additions (`:544-790` in current file): real-job uncapped still/sequence, capped still/sequence/video, animated WebP/APNG/GIF through real sinks | Partly; new cases still use linked `media::probe*`/log regex | Committed base has no real encoder/sink/verification success or fit; uncommitted red-before cases need build/run proof, external decoders (not linked probe/log), capped GIF/audio/exact-size, and must fail on stale-expectation bug before fix |
| `tests/export_cap.cpp` | `headless`, QtTest, `Harness` byte formula | CapController degradation order/exact-size/refusal/cancel; fake `bytesFor` (`:56-67`), fake encode callback (`:128-150`); bitrate ladder model (`:281-349`) | No (model self-consistency) | Never touches `ExportJob`, sinks, real encoder sizes, or verifier; fake model may not match encoder |
| `tests/export_output.cpp` | `headless`, QtTest | OutputTransaction extension/commit/abort/KeepBoth/Ask/sequence set/KeepBoth; corrupt-video + wrong-size still verifier (`:249-282`) | Minimal (QImage/libav) | Verifier accepts almost anything else; no Unicode/long path/permission/disk-full/late commit race; only one existing file |
| `tests/export_sink.cpp` | `headless`, QtTest with real sinks (Qt GUI) | Still fit/write failure; sequence naming/abort; GIF 2-frame palette/all-frame decode; GIF palette 4; video reopen/abort/mismatch/unknown option (`:74-328`) | Partial (QMovie, `probeVideo`) | No `ExportJob`/verification; GIF loop/timing/transparency not asserted; video frame count/fps not asserted; audio mismatch only refusal |
| `tests/export_audio.cpp` | `unit`, Catch2 | `AudioTimeline` mapping, pre-window track, gaps, fps length, bad-track warning, disabled track, on real decoded WAV (`:144-260`) | Yes (WAV + analytic peak) | Tests `AudioTimeline` only, not `ExportJob`/encoder; no left/right channel, sample-rate/channel mismatch, trim/stride/fps through job, codec/container decode |
| `tests/media_audio_mixer.cpp` | `unit`, QtTest | Multi-track analytic mix, resampling, edge cases (`:77-318`) | Yes (analytic) | Not the export audio path; no muxed artifact |
| `tests/media_video_encoder.cpp` | `headless` (see CMake) | Container coverage, odd-size normalisation, VP9 alpha decoded with libvpx, APNG alpha, GIF frames/loop values, determinism, unwritable dir (target is dir) (`:156-915`) | Partial (in-process decoder; loop bytes) | Media layer only; WebP animated decode explicitly not done (`:532-580`); no planner/sink/job/transaction/UI |
| `tests/gif_quality.cpp` | `headless`, QtTest | Gradient error/dither, local/global palette tables, changed rects, still hold delay, table extremes, preview, determinism (`:257-690`) | Partial (QMovie decode + byte structure) | Direct `GifEncoder` only; no `GifSink`/`ExportJob`/loop-through-job; no APNG/WebP |
| `tests/video_encoder_controls.cpp` | `unit`, Catch2 | Profile/level, colour tags + decoded luma, GOP keyframes, two-pass differs, max-bitrate ceiling via ffmpeg/ffprobe (`:208-459`) | Yes (external ffprobe/ffmpeg + decoded Y) | Encoder config direct, not `ExportJob`/form/UI; Linux PATH tools assumed; Windows not gated |
| `tests/media_export_target.cpp` | `headless`, Catch2 | Table parse/validation, size rules, caps, probe sanity, codec ladder, accepted lists, per-row conformance, option typo, audio derivation, artifact list, quality intent, image artifacts, fit-to-cap + GIF fit + fit cost, live encode (`452-3671`) | Mixed: direct libav probes/ImageMagick optional; expectations often from `planExport` | 22/66 rows unverified; platform rows skipped; ImageMagick absence passes; image/GIF paths bypass engine; fit uses `exportWithFit` not `ExportJob`; no verifier; conditional hardware/encoder branches |
| `tests/media_exporter_e2e.cpp` | `e2e;display`, QtTest, real `Project`/GL/`ExportJob`, external ffprobe/ffmpeg | Native/odd/single/alpha-tag/GIF header/PNG sequence/multi-range/exact-pad/background/audio presence+len/audio layout/two-pass log/cancel-during-render/renderer/format override/preview/queue worker (one still) (`:332-1064`) | Partial (ffprobe/ffmpeg, file reads) | No cap; odd accepts any even size; alpha tag only; GIF header/ink only; audio WAV is silent (`:643-675`) and layout reuses prior slot's WAV (`:716`); no frame count/fps/codec/container/duration exactness; only one fixture 96x64 2 frames; many manual specs bypass destination rows; queue tests one success only |
| `tests/export_encoder_fallback.cpp` | `display`, QtTest, real `ExportJob` on `e2e_stage.png` | h264_nvenc forced fail → libx264; software fail no retry; both fail reasons (`:310-390`) | External ffprobe | Manual preset plan bypasses planner (`:193-214`); no cap/audio; Windows display plugin not device-asserted |
| `tests/export_queue.cpp` | `unit`, QtTest GUILESS | Queue row bookkeeping, failure status/planner code, retry/remove/clear/pause/move/drag with `nullptr` project jobs (`:75-390`) | No | Every job fails in planner; no real successful job, cancel, worker, shared context, close/wait, history hook real result |
| `tests/export_history.cpp` | `unit`, Catch2 | Model records, roles, JSON reload, 50 cap, remove/clear (`:48-180`) | No | Model only; no queue/dock integration except `exports_panel` hooks |
| `tests/exports_panel.cpp` | `headless`, QTEST_MAIN QML offscreen | Row hover/actions, reveal hook/fallback, context log menu, status text, header (`:349-600`) | No (mocked hooks) | No real result/history feed; no Windows path; fallback/fake instead of real DBus/file manager |
| `tests/destination_picker.cpp` | `headless`, QtTest | Model grouping/search/selection/artifact detail/error row (`:96-445`) | No | Model only; not dialog real table rendering or actual output |
| `tests/picker_keyboard.cpp` | `headless`, QtTest QML scene | Key routing in real `ExportDestinationPage.qml`, model activation/cancel (`:69-228`) | No | Scene only; does not continue to settings/export or real dialog |
| `tests/export_form.cpp` | `unit`, QtTest QCoreApplication | Table contract, every-row form/plan invariants, destination rules, validation, manual/size/audio/rate controls, preferences, spec agreement, file name/collision, result strings, presets (`:142-1600`) | No (form vs its own plan) | Circular expectations; accepts refused rows; name tests predicate model only, no real FS write; allows 22 unverified rows; no execution/decoder |
| `tests/form_layout.cpp` | `headless`, QML real page + FakePreview/FakeJob | Geometry/fit/scroll/fonts/visibility/queue page heights (`:280-1040`) | No | Fake job/preview; no real dialog/result/export wiring |
| `tests/persist_state.cpp` | `headless`, QtTest | Expansion ids, window size helper, form preference save/load (`:64-187`) | No | Header claims dialog wiring (`:13-15`), but no `ExportDialog` used/linked; Windows QSettings isolation missing (no ini format/path unlike `export_form:1608-1611`) |
| `tests/export_preview_frames.cpp` | `headless`, QtTest GUI? | Pure preview sampling/caption mapping (`:57-185`) | No | No preview worker/GL; no GIF palette preview equality (that is in `gif_quality`) |
| `tests/export_i18n.cpp` | `unit`, Catch2 | English numerus catalog strings (`:42-96`) | No | Only string selection |
| `tests/form_*`, `destination_picker` etc. | as above | UI model/scene layout | No | No file artifact |

**Probes** (`scripts/gui/probe_export*.sh`, `probe_still.sh`, `probe_overwrite.sh`,
`probe_reexport.sh`, `probe_quality.sh`, `probe_dest.sh`, `probe_presets.sh`,
`probe_result_cap.sh`, `probe_export_queue.sh`, `probe_queue_drag.sh`,
`probe_export_heights.sh`, `probe_live_preview.sh`, `probe_export_validation.sh`,
`probe_export_surface.sh`, `probe_export_advanced.sh`, `probe_export_card.sh`,
`probe_exportbg.sh`): not in `tests/CMakeLists.txt`; run via `run_probes.sh`; each launches the
real application under `headless_x` and drives it with xdotool/AT-SPI/ImageMagick/Python PIL;
fixed sleeps are pervasive (e.g. `probe_export.sh:44,47,52,55`;
`probe_export_queue.sh:40-160`; `probe_dest.sh:36-114`); many wait/cleanup commands end in
`|| true` (`probe_export.sh:50`; `probe_reexport.sh:50,61`; `probe_result_cap.sh:46`);
`probe_live_preview.sh:17-21` exits 0 when its hardcoded project is absent;
`probe_export_card.sh` skips the composited half if `picom` is absent; all depend on Linux
X11/Xwayland, xdotool, AT-SPI, `convert`/`compare`, `file`, `/tmp`.

---

## 3. Critical audit findings

### F1 (Critical, confirmed defect): stale expectations and missing container in `ExportJob`

- `ExportJob::run` computes `outputFps`, `outputFrames`, `durationSeconds` before the fit loop
  (`src/ctrl/export/ExportJob.cpp:238-254`).
- `CapController::run` returns a `FitResult` with winning `finalSize`, `bytes`, `attempts`;
  `ExportJob` copies only `mResult.attempts = fit.attempts` and `produced = lastAttemptFiles`,
  never updating `plan.size`, `plan.fps`, `plan.selection`, `outputFrames`, `outputFps` or
  `durationSeconds` (`ExportJob.cpp:580-613`; result duration at `:711-712`).
- The verification block then builds `VerifyExpectation` from those stale values and never sets
  `expectation.container` (`ExportJob.cpp:664-680`). For a capped still/video/sequence this
  fails a genuinely fitted artifact; for a capped GIF/APNG/WebP, the verifier's image-container
  fallback (`ExportVerifier.cpp:143-187`) can never be reached because `container` is empty.
- The committed tests cannot catch it: `export_cap` is fake model/callback
  (`tests/export_cap.cpp:56-67,128-150`); `media_export_target` exercises `exportWithFit`
  directly (`CapController.cpp:534+`, `tests/media_export_target.cpp:2580-3104`);
  `media_exporter_e2e` never passes the cap (`tests/media_exporter_e2e.cpp:149-164` and call
  sites `:476,509,552,599,1015`); `probe_result_cap.sh` fits on attempt 1 without shrinking
  (`scripts/gui/probe_result_cap.sh:25-73`).
- **Working-tree note (concurrent uncommitted change):** `tests/export_job.cpp` currently has
  uncommitted added slots `uncappedStillAndSequenceVerifyWithRealSinks`,
  `cappedStillVerifiesTheFittedSize`, `cappedSequenceVerifiesTheFittedSize`,
  `cappedVideoFitReportsWinningSizeFpsFramesAndDuration`, and
  `animatedImageContainersVerifyWithRealSinks` (current file lines ~544-790), and
  `tests/CMakeLists.txt` adds `assets.qrc` to `export_job`. They add the missing full-job
  red-before shape, but: (a) they must be built/run and shown red against the current
  `ExportJob.cpp` before the fix is trusted (R8); (b) they parse the job's own `final:` log line
  to derive expected size/stride/fps (`:677-705`) and use linked `media::probeVideo` rather than
  an independent decoder, so they still risk repeating engine assumptions; (c) they do not
  verify the decoded video's frame count/rate/duration from the container, nor cover capped GIF,
  capped audio, exact-size caps, container metadata (`VerifyExpectation.container`), or the
  `media_exporter_e2e` cap parameter.
- Secondary stale fields: `mResult.durationSeconds` and `mResult.attempts` are stale after fit;
  plan/result/report can disagree with the committed artifact. `VerifyExpectation.outputFrames`
  and `fps` are not checked for video; `gif` is never read by `ExportVerifier.cpp`.
- Also `ExportJob` for a sequence computes `durationSeconds = plan.frames()/sourceFps`
  (`ExportJob.cpp:250-254`), which is wrong once fit strides frames (and ignores the fit's
  actual count).

**Required regression (red-before):** a real `ExportJob` + real `StillSink`/`VideoSink`/
`GifSink` with `output.verify = true` and a `sizeCapBytes` that forces a shrinking fit, asserting
success and that the file on disk matches the result and decoded facts.

### F2 (Critical): no full-job capped/stride/fps/container path

- The only tests of real job + real encoder (`media_exporter_e2e`, `export_encoder_fallback`)
  never enable `sizeCapBytes`; no test proves `CapController`'s winning attempt becomes the
  verified/committed artifact.
- `media_export_target` fit tests (fit-to-cap `:2580-2805`, GIF fit `:2807-3104`, fit cost
  `:3105-3594`) call `exportWithFit`, which writes directly through sinks to `aRequest.outputPath`
  (`CapController.cpp:534-680`: still `sc.tempPath = aRequest.outputPath`, sequence uses the
  parent directory, no `OutputTransaction`, no `ExportVerifier`, no `ExportJob` result). They
  therefore miss transaction/rollback/verify/commit and collision policy.
- The uncommitted `tests/export_job.cpp` additions (F1 note) do exercise capped still/sequence/
  video with `ExportJob` and `verify=true`, which closes part of this gap, but they still parse
  the engine log for expected winning facts and use `media::probeVideo` instead of an external
  decoder; capped GIF, capped audio, exact-size caps and stale container metadata remain
  uncovered, and the uncommitted tests must be confirmed red before the fix.
- `export_cap`'s byte model (`tests/export_cap.cpp:56-67`) is monotonic by construction and
  never compares to real encoded bytes; it asserts CapController's own logged stride and
  computed fps (`:265-281`), which is a self-consistency test, not an artifact test.
- `media_exporter_e2e::oddSize` accepts any even width/height (`:372-373`), instead of asserting
  322x242 (the relationship tested in `media_video_encoder.cpp:229-231,764-782`).

### F3 (High): verifier is a weak structural re-open and not independent

- `VerifyExpectation` is documented as coming from the plan (`ExportVerifier.h:12-28`), which is
  exactly what the confirmed defect makes wrong; it must come from the produced artifact/winning
  attempt.
- `sizeMatches` allows ±1 for still/sequence too (`ExportVerifier.cpp:20-24`); a 1-pixel wrong
  PNG/sequence is accepted.
- Video/GIF branch (`ExportVerifier.cpp:143-236`):
  - does not check frame count, frame rate, encoder/codec, container, pixel format, pixel
    content, alpha presence/variation, loop count, frame delays or faststart;
  - checks `hasAudio` as stream count only, not codec/rate/channels/duration/content;
  - duration check is skipped when the probe reports `durationSeconds <= 0`
    (`ExportVerifier.cpp:222`) and uses `max(0.25, 1.5/fps)` tolerance, which cannot detect a
    frame-count/stride mismatch at usual rates;
  - sequence branch checks each frame readable/size/format but not numbering contiguity,
    frame count == selected/planned beyond `produced.size()` compared to `outputFrames`, and not
    pixel content.
- `media::probeVideo` uses the linked libavformat (`src/media/FileVerifier.cpp:24-79`), not an
  independent decoder. It reports codec via descriptor but never checks it; alpha is invisible
  to `probeVideo` (the native VP9 decoder discards alpha; see `tests/media_video_encoder.cpp:501-504`).
- The opaque/image-container branches (`ExportVerifier.cpp:110-187`) are only tested with one
  valid PNG and one corrupt MP4 in `tests/export_output.cpp:249-282`; no APNG/WebP/GIF fallback
  test exists because `container` is never set in the job.

### F4 (High): circular / self-fulfilling table and planner checks

- `export_form::tableContract` (`tests/export_form.cpp:142-193`) checks only unique ids,
  container non-empty for video / in an image-suffix list for still/sequence, non-empty source
  string, and parseable date — it does not check URL reachability/freshness, conflict notes, or
  that the limits match external platform docs.
- **Measured parse of `assets/export/ExportTargets.txt`** (Python ElementTree): 66 destination
  rows, 44 `verified="true"`, 22 `verified="false"`, 1 `platform="apple"` row
  (`safari.transparent`), 65 platform `any`. The decision record says 23 `verified="false"`;
  the table now parses as 22/44 — the catalog count itself is unguarded and drifts.
- `export_form::everyDestination` builds a form from each row, then compares the form's text to
  `planExport` of the same row (`tests/export_form.cpp:205-335`); it accepts any row where
  `plan.ok()` is false as a pass provided an issue sentence exists (`:209-215`), and does not
  require all 66 rows to plan or produce. It walks the same planner the app uses, not an
  external oracle.
- `media_export_target::run_size_rules` / `run_caps` assert planner's own notes/values
  (`tests/media_export_target.cpp:586-1105`, e.g. `applyCaps` directly `:886-966`), not
  independent published limits or file facts. `run_load_and_validate` validates codec
  existence in the linked libav build, not that a row's declared container/caps/size produce a
  file acceptable to that platform.
- `media_export_target::run_conformance` derives expected size/alpha/audio/tag from
  `planExport` (`:1854-2046`); a wrong planner constant shared by table and plan is invisible.
- `media_export_target` conformance for image artifacts does not invoke the exporter at all:
  it calls `frame.save()` with hardcoded names `still` / `frame%04d`
  (`:1781-1840`, even references removed `Exporter::decideImagePath` in comment `:1804-1805`),
  ignores `imageStem`/`startNumber`/`digits`, and checks `total <= cap` without performing any
  fit (`:1832-1837`).
- GIF conformance (`:1740-1778`) builds the GIF via `media::GifEncoder` directly, passing only
  `fps`/`transparent`, not `loop`, palette mode/dither from the destination request, and
  asserts `gn > 0` rather than `gn == gplan.frames()`; loop/timing/alpha pixels are untested in
  this row walk.

### F5 (High): skipped, conditional and silently vacuous cases

These are not `QSKIP` (none found in export tests), but they are vacuous passes:

- Platform-specific rows are skipped by `platformMatches` (`tests/media_export_target.cpp:438-448`,
  `:479-481`, `:1730-1733`); currently only `safari.transparent` (`platform="apple"`) is
  affected, and `windows` platform has no row, so Windows-specific behavior is not exercised by
  table conformance.
- Animated WebP pixel content: if `magick` is unavailable, prints `SKIP pixel content` and
  continues in the same passing case (`:1954-1990`). Even when available, only ink percentage
  and frame count are checked, not alpha pixels or timing.
- `alphaObservable()` excludes WebP and HEVC/MP4 variants (`:1712-1717`); alpha assertions do not
  apply to those rows even where required.
- Hardware paths: no usable H.264 hardware encoder prints "(no usable H.264 hardware encoder
  here; the fit's family fallback is untested)" (`:3516` and surrounding); hardware quality
  mapping tests are pure option-map checks (`:2380-2470`); hvc1 gate prints `SKIP` when
  libx265/libx264 absent (`:1682-1706`); optional ProRes/FFV1/Utvideo artifact checks guarded
  by `encoderUsable` (`:2244-2254`).
- `media_exporter_e2e::formatOverride` is wrapped in `if (encoderAvailable("libvpx-vp9"))` with
  no `else` (`:874-906`), so absent VP9 makes the whole slot pass silently.
- `media_exporter_e2e::exactSize` calls `check(true, "skipped ...")` when the project is square
  (`:529-531`); the committed fixture is 96x64 so the default path runs, but any other project
  argument silently disables the padding assertion.
- `export_form` `everyDestination` allows many refusal paths as passes, and `export_form`'s
  preferences/preset tests only require stored strings; no row is failed for being
  unverified (`tests/export_form.cpp:205-335, 310-317`).
- `media_exporter_e2e::audioLayoutOverride` relies on the earlier slot having created
  `ae_e2e_tone.wav` (`:643-675`, `:707-731`): order-dependent across test slots (R9). The
  "tone" is actually all-zero silence (`:675` writes `QByteArray(dataBytes, '\0')`), so
  `audio()` only proves an audio stream exists and its container duration is in a broad
  0.8–1.5x window (`:692-702`), not that sound content or sync survives.

### F6 (High): failure/cancellation/disk/unwritable coverage is shallow

- `export_job` cancels via progress callback (`:343-353`), via shared atomic with a 60 ms sleep
  (`:365-380`), and fails at fake render/write/verify/Ask (`:388-436`). It never cancels during
  the fit loop, two-pass pass boundary, audio mix, `finish`, verification or commit; its fake
  sink writes `"fake"` or 8x8 PNGs and `verify=false` on success (`:185-307`).
- `media_exporter_e2e::cancel` cancels only during rendering at `framesDone >= 1`
  (`tests/media_exporter_e2e.cpp:794-819`); no assertion that temp files/`ae-tmp`/sequence temp
  dirs are cleaned, only final path absent.
- "Unwritable path" tests only a directory where a file is expected
  (`media_exporter_e2e.cpp:424-443`; `media_video_encoder.cpp:851-862`). No permission-denied
  directory, read-only filesystem, ACL deny, locked file (Windows), path-too-long, ENOSPC, quota
  exceeded, rename/commit failure, or crash between commit steps.
- `OutputTransaction::prepare` relies on `QFileInfo::isWritable()` (`OutputTransaction.cpp:93-95,
  174-175`), which is unreliable under root/ACL/overlay filesystems and does not catch ENOSPC or
  a file appearing after prepare. `commit` handles a late file for KeepBoth
  (`OutputTransaction.cpp:251-259, 299-307`), but no test covers that race; no test covers
  `commit` failure leaving temp files or `clearTemporaryOutput` cleanup after failed fit.
- Audio failures are only tested at `AudioTimeline`/`VideoSink::setAudio` mismatch
  (`export_sink.cpp:301-317`) and warning path (`export_audio.cpp:218-240`); no job-level
  encoder audio failure or mid-mux failure.

### F7 (High): queue, history, controller and dialog are under-tested as a system

- `export_queue` jobs all use `enqueue(nullptr, ...)`, so each fails in planning with
  `InvalidSpec` (`tests/export_queue.cpp:75-86,150-163`); queue tests never observe a successful
  file, real cancel/progress, retry producing a second real file, worker vs inline equivalence,
  shared-context failure fallback (`src/gui/export/ExportQueue.cpp:124-232`), or queue close.
- `media_exporter_e2e::exportQueue` (`:999-1064`) covers one still through the worker with a
  shared context; no failure, cancel, second job, pause, close, retry, or inline fallback.
- `ExportQueue::startWorker` has Windows-specific WGL/offscreen ordering comments and fallback
  (`src/gui/export/ExportQueue.cpp:132-152, 215-230`), untested on Windows.
- `ExportDialog::reject/confirmClose/finishConfirmedClose` behavior
  (`src/gui/ExportDialog.cpp:408-467`) is asserted only by the Linux shell probe
  `probe_export_queue.sh`; no C++ test instantiates `ExportDialog`. Same for
  `ExportJobController` result/state lines (`src/gui/export/ExportJobController.cpp:270-372`) and
  `ExportHistoryModel` integration. `exports_panel` tests the scene with recorded hooks, not a
  real result path (`tests/exports_panel.cpp`).
- `persist_state.cpp:13-15` claims real dialog wiring but has no `ExportDialog` reference;
  `tests/CMakeLists.txt:1703-1735` likewise links no `ExportDialog` source, so its claim is
  false. On Windows, `persist_state` sets `XDG_CONFIG_HOME` only (`persist_state.cpp:190-206`)
  without `QSettings::setDefaultFormat/Path` (contrast `export_form.cpp:1608-1611`), risking
  native registry writes / developer-state dependence (R9/R14).

### F8 (High): app-level save/export and UI path gaps

- No registered CTest drives the real window from menu to result to file. The probes
  (`probe_export.sh`, `probe_still.sh`, `probe_overwrite.sh`, `probe_reexport.sh`,
  `probe_export_queue.sh`, etc.) do drive parts of the window, but:
  - they are not registered (`run_probes.sh` is a separate custom runner, R6);
  - they spawn the application once per probe (R4) and use fixed sleeps/`|| true` (R3);
  - they assert accessibility text and screenshot mean brightness (`assert_rendered` is just
    `mean > 0.001`, `scripts/gui/_lib.sh:660-666`), not artifact correctness beyond a few
    `file`/`ffprobe`/PIL checks;
  - they use xdotool for non-window-manager interactions (R15), depend on AT-SPI bus state,
    Linux X11/Xwayland, ImageMagick, Python PIL, `/tmp` fixed filenames (R9);
  - `probe_live_preview.sh:17-21` uses an absolute developer path and exits 0 if missing;
    `probe_export_card.sh` skips composited path if `picom` absent.
- No app-level test saves a project (`.anie`) after edits, reopens it, and exports from the
  reopened document; no check that export preferences written by the real dialog on accept are
  not written on cancel, or survive restart on Windows.
- `form_layout.cpp` uses `FakeJob`/`FakePreview` (`:61-110`) so it does not exercise dialog-to-job
  binding; `persist_state` does not construct dialog; `export_form` is model-only.

### F9 (High): platform coverage (Linux + Windows)

- **Linux**: strong (`headless-x.sh`, `device_probe`, DRI3 hardware assertion) for `display`/
  `e2e` gates (`tests/CMakeLists.txt:218-232, 283-305`); tests use offscreen plugin where
  appropriate. Still relies on external `ffmpeg`/`ffprobe`/`magick` on PATH for several gates
  (`media_exporter_e2e.cpp:60,178,193,203,213,227`; `video_encoder_controls.cpp:40,79`;
  `media_export_target.cpp:272`), with no version pin or manifest recorded in test output.
- **Windows**:
  - `ae_test_binary` selects `_platform windows` for every `display`/`e2e`/`gpu` gate and sets
    DPI env only (`tests/CMakeLists.txt:187-205`); there is no device/GPU assertion equivalent to
    R5's headless-X wrapper, so a software/WARP renderer is not refused or reported. The
    four-gate `_windowsHeadlessGl` list (`:195`) does not include `media_exporter_e2e` or
    `export_encoder_fallback` (they run on `windows` because `_needsDisplay`).
  - All GUI probes are bash/xdotool/AT-SPI/X11/Linux. No Windows UI or app-level export flow.
  - Windows path/name handling is only model validation (`export_form.cpp:1226-1246`); no real
    NTFS write for reserved names, long paths (\\?\ or 260+ chars), Unicode normalization,
    case-insensitive collisions, or ACL-denied folders.
  - `EncoderOptions.cpp` has Windows-specific x265 path escaping (`:240-249`) tested only as a
    string-literal mapping in `video_encoder_controls.cpp:350-358`, not with a real Windows
    drive path.
  - `ExportQueue` WGL/offscreen context path (`src/gui/export/ExportQueue.cpp:132-152`) has no
    Windows worker test; `ExportPreview` also creates a worker context.
  - `media_exporter_e2e`/`video_encoder_controls` shell out to `ffmpeg`/`ffprobe`; Windows CI
    needs those binaries deployed and version-checked, else tests fail or silently degrade
    depending on branch.
  - `persist_state` QSettings isolation issue above; `export_form` handles it.
  - `FileManagerReveal` primary path is compiled out without QtDBus (`AE_HAVE_DBUS=0`), leaving
    only folder fallback; `exports_panel` tests both via hooks but no Windows shell reveal check.

### F10 (Medium): TEST-RULES.md constraints and current violations

Normative constraints for any new acceptance work, with current findings:

- **R1 observable contract:** assert decoded file facts, not model text or self-derived plan
  facts. Current `export_form`/`media_export_target` plan-to-plan assertions and probes'
  brightness checks are weaker than R1; new tests must fail if the artifact is wrong.
- **R2 harness ladder:** unit/headless for model/transaction/decoder-less logic; QTEST_MAIN/QML
  for scenes; spawned app only for shipped-process contract. File headers must state the rung
  and why (many export tests do; keep it). `media_exporter_e2e`/`export_encoder_fallback` are
  `display`/`e2e` because they make real GL/files; justified, but they should not be split into
  per-case processes.
- **R3 no fixed sleeps:** banned in tests. Current C++ mostly avoids; probes violate heavily
  (`probe_export.sh:44...`, `probe_export_queue.sh:40-160`, `probe_export_heights.sh:54-82`,
  `probe_live_preview.sh:48-68`, etc.). `export_job.cpp:365-380` uses a 60 ms thread sleep as a
  delay (wall-clock assumption; cancellation outcome could vary under load — prefer a
  deterministic hook/flag or render count predicate). A timeout is a failure, not a wait.
- **R4 one process spawn per binary:** C++ tests do one process; each probe starts the app, and
  `run_probes.sh` loops over probes. Any UI acceptance must be in-process (`QQuickWidget`/
  `QQuickWindow` + injected events) where possible or one batch worker, not one spawn per case.
- **R5 device assertion:** Linux display/e2e must go through `tests/support/headless-x.sh` and
  assert hardware; no Xvfb. Windows currently lacks an asserted device for `windows` platform
  gates — add one or explicitly classify/limit GPU-dependent assertions. Offscreen is for
  `unit`/`headless` only.
- **R6 registration:** all test binaries via `ae_test_binary` with labels, TIMEOUT, env; no
  custom suite runners/skip tables. Probes are outside CTest (`scripts/gui/run_probes.sh` is a
  custom runner with `STALE`/skip statuses); their product contracts must move into registered
  tests, and the independent acceptance lane must be a documented separate CI gate, not a
  replacement for ctest. No `DISABLED` entries currently found in tests/CMakeLists.txt for export.
- **R7 default suite:** keep bench/soak/golden labelled out. External-tool acceptance runs may
  be labelled `e2e` or a separate acceptance job; do not put long soak/bench in default.
- **R8 able to fail / red-before:** new tests must be shown red on the current defect and
  restored mutants. Current silent skips (`check(true)`, `if (encoderAvailable) {}`, `magick`
  `SKIP`, probes `|| true`) violate this; replace with precondition failure or explicit
  platform/hardware skip visible in ctest (77).
- **R9 deterministic/parallel-safe:** unique temp paths, isolated QSettings, no order
  dependence, `RESOURCE_LOCK ae_display` for display. Current violations: `media_exporter_e2e`
  audio slot order dependency; probes share fixed `/tmp/*.txt` names; `media_export_target`
  writes temp files via `aeTestTempPath` (okay) but assumes `magick`/ffmpeg; `persist_state`
  Windows settings isolation; `export_job` 60 ms timer.
- **R10 frameworks:** Qt Test for Qt, Catch2 for Qt-free; no new hand-rolled assert/main
  harnesses. Existing `check` macros wrap `qVerify`/Catch2; keep new tests in those frameworks.
  C++ string rule: use `QStringLiteral`/`QLatin1String`/`tr()`, never implicit `const char*` to
  `QString` (`QT_NO_CAST_FROM_ASCII`).
- **R11 budgets:** unit ≤2 s, display/headless ≤10 s, e2e/gpu ≤60 s; exceptions declared in
  the test's first 40 lines as `// test-budget: ...` with measurement, what was tried, and
  removal row. Current `export_form` timeout 10 s and `video_encoder_controls` timeout 10 s
  (`tests/CMakeLists.txt:1785` and comment `:1781-1785`) exceed `unit` 2 s but have no in-source
  `test-budget` declaration; `media_export_target` measures ~33-37 s standalone / ~37-50 s in
  suite (`tests/CMakeLists.txt:2682-2693`) against headless 10 s budget with only a CMake
  comment, not the required source-line exception. Any new independent acceptance lane should
  still record per-case times/evidence.
- **R12 delete/do not disable:** no `QSKIP` for "fails now"; if an unverified catalog row or
  control is removed, delete its tests/controls rather than leaving silent skips. Silent
  `SKIP`/conditional branches above must become failures or deletions.
- **R13 no test-only product code paths:** acceptance must drive `ExportJob`/real dialog real
  path; no parallel planner/sink implementation. `exportWithFit` is product code but is a
  separate path from `ExportJob`; tests using it to claim job coverage are the gap.
- **R14 no developer session:** pin QPA platform in registration; CMake does this. Probes
  source `_lib.sh` to isolate display; keep that discipline; Windows tests must not use the
  developer registry/session (fix `persist_state`).
- **R15 in-process input unless WM is subject:** `picker_keyboard`/`exports_panel`/`form_layout`
  use in-process injection correctly. Export probes drive everything with xdotool/AT-SPI
  (`probe_export.sh:39-56`, etc.) without the window system being the subject; migrate those
  contracts to in-process Qt Quick tests, leaving xdotool only for real WM/compositor/popup
  contracts (e.g. `probe_export_card.sh` compositor check).
- **R16 sanitizers:** run export unit/headless fast half under ASan+UBSan per integration; never
  as `--shared` or with `ulimit -v`; use `llvm-symbolizer`; relevant targets: `export_output`,
  `export_sink`, `export_audio`, `export_cap`, `export_job`, `export_queue`, `export_history`,
  `export_preview_frames`, `export_form`, `destination_picker`, `picker_keyboard`, `form_layout`,
  `persist_state`.

---

## 4. Gap register against the decision's required acceptance areas

| Area | Existing evidence (cited) | Missing / weak evidence |
|---|---|---|
| Caps / fit / verification expectations | `export_cap` fake model; `media_export_target` `exportWithFit` fit/GIF fit/cost; `probe_result_cap` one-attempt only; uncommitted `export_job.cpp` working-tree additions for capped still/sequence/video (not built/run here; log/linked-probe oracle) | Full `ExportJob` + real sink + `verify=true` for shrinking still/video/sequence/GIF with independent decode; winning size/fps/stride/duration/container in expectation and result; exact-size cap (no output size change); cap opt-in vs destination automatic caps; impossible-cap cleanup; cap + audio; cap + two-pass (if retained); prove the uncommitted tests red then green |
| Stride / fps / frame selection | `export_audio` mapping; `media_export_target` stride through `exportWithFit` (decodes frame count/rate); `media_exporter_e2e` multiRange (file count only), single frame; `export_preview_frames` pure math | Full-job stride/fps through `ExportJob` with verification on; 24→30 and 30→24 resampling with decoded frame count/duration/audio; gapped selection with actual frame content identity (not just count); stride+audio sync; sequence numbering after trim/stride; declared cap trimming (fps/duration/frames) visible and reversible |
| Audio | `export_audio` timeline with decoded WAV; `media_audio_mixer` analytic mix; `video_encoder_controls`/`media_video_encoder` mux audio; `media_exporter_e2e` silent WAV, duration window, 44.1k mono format | Real tone through `ExportJob`/UI; independent decode of audio content, frequency/amplitude/offsets; stereo/rate conversion; multiple tracks/mute/forbidden/required; trim/gap/stride/fps audio sync; corrupt/missing track warning at job level; audio with cap; container audio codec per row; Windows audio decode |
| Alpha | `media_video_encoder` VP9 alpha decoded via libvpx, APNG alpha; `media_exporter_e2e` VP9 `alpha_mode=1` only, exact-size pad transparency, opaque background; `media_export_target` alpha via probe for observable codecs | Decoded alpha pixels through full job for VP9/WebM, APNG, animated WebP, FFV1/MKV; required/forbidden/choice policy through destination rows; alpha off → no alpha or opaque background; pad/crop margins; GIF transparency; Windows decoders; FFV1 alpha lossless; VP9 alpha with audio (WebM) |
| Containers / codecs | `video_encoder_controls` encoder-level; `media_exporter_e2e` native MP4, WebM override, VP9 alpha tag; `media_export_target` row conformance (with skips) | Independent container/stream verification for every kept destination row and manual format: container name via independent tool, codec/tag/profile/pix_fmt, video/audio stream counts, frame count, dimensions, duration, faststart/moov if claimed; MP4/H264 baseline; MP4/H265 with hvc1; MKV/FFV1; MOV/ProRes only if retained; refuse H264/WebM; extension matches actual container |
| GIF / animated image | `gif_quality` encoder quality/palette/dither/still hold; `media_video_encoder` GIF frames + loop extension bytes + determinism; `export_sink` two-frame GIF/palette; `media_exporter_e2e` GIF header+ink only; `media_export_target` WebP container parser (pixels optional) | Through `ExportJob`/sink: loop=0/-1/N decoded by independent tool; frame count, per-frame delay/timing, total duration, disposal/transparency, local/global palette, palette colours, changed-rect delta correctness, size cap; APNG `acTL` frames/plays/fcTL delays + alpha; WebP `ANIM`/`ANMF`/VP8X alpha + duration/loop + coalesced pixel decode; decide single supported animated-image container (APNG vs WebP) |
| Collisions / naming / paths | `export_output` transaction unit tests; `export_form` name/collision model tests; `probe_overwrite`/`probe_reexport` Linux probes; `export_sink` sequence naming/abort | Full-job real sinks: Ask blocks before encode/file creation; Replace atomic (existing sentinel stays until commit); KeepBoth (2),(3) file and sequence, set-level conflict, stale tail removal, unrelated file preserved; race file appears after prepare; foreign/missing/case extension reconciliation; file-vs-directory mismatch; Unicode + spaces + long names/folders; Windows reserved names/long paths/case-insensitive collisions; result/log names actual committed path |
| Cancellation | `export_job` fake cancel; `export_cap` fake cancel; `media_exporter_e2e` render-stage cancel; `media_export_target` `exportWithFit` cancel | Cancel during fit attempt loop/encode frames, two-pass between passes, audio mix, verification, commit pre/post, queue waiting/running; no partial final/temp/stats files; previous target untouched; status/log/result exact; worker-thread cancel and inline cancel; Windows |
| Encoder failure / fallback | `export_encoder_fallback` three cases through real job; `export_sink` unknown option/open fail; `media_export_target` option typo | Software failure preserves reason/no retry; hardware fallback to same-family software (real file decoded); both fail reasons; mid-stream failure after N frames; audio encoder failure; verifier failure (real corrupt artifact); failed fit cleanup; Windows fallback availability |
| Disk / unwritable | directory-as-file path (`media_exporter_e2e:424-443`, `media_video_encoder:851-862`); `isWritable` precheck | Read-only directory (POSIX mode / Windows ACL deny); missing parent; permission failure at temp write/finish/rename; ENOSPC on temp filesystem / quota; concurrent external file creation; cleanup and old target preservation; error code/sentence; root/Windows ACL behavior |
| Queue / history / worker | `export_queue` bookkeeping with failing jobs; `media_exporter_e2e` one worker still; `export_history` model; `exports_panel` mocked hooks; probes queue | Real successful/failed/canceled jobs in queue; exactly-once result hook/history; retry in place writes new artifact; pause/remove/reorder if retained; close-confirm waits/stops and no file after close; worker vs inline artifact equivalence; shared-context failure fallback; Windows WGL/offscreen path; Exports dock reveal/log with real record |
| App-level save/export | Linux probes (unregistered, fixed-sleep) for export, still, overwrite, reexport, presets, queue, live preview, card; `app_quit_clean` only for quit | Registered ctest app-level flow (or batch worker): open project, export via real dialog to real artifact, result matches disk, export again/quick, cancel/close, save .anie then reopen then export, preferences save on accept/not on cancel, preview strip matches output, Windows equivalent |
| Destination catalog | table parse + IDs/labels + plan encoding for many rows; 44 verified / 22 unverified measured; platform apple row skipped | Resolve product call: keep/disable/remove each row; every kept row has source/date verified or is explicitly non-advertised; independent artifact check per kept row; no skipped platform rows claimed as supported; platform rules advisory where decided; docs match trimmed UI |
| Advanced controls | `export_form` model mapping; `video_encoder_controls` encoder-level; `media_exporter_e2e` two-pass log + format override; probes visibility | Only if retained: through ExportJob/UI with independent ffprobe/decoded checks on Linux and Windows (profile/level/GOP/colour pixels/two-pass/max bitrate); if removed/trimmed: no dead controls, tests/UI/docs updated, no advertised unverified semantics |
| Preview / worker concurrency | `media_exporter_e2e::previewScale`, `exportQueue` worker still; `probe_live_preview` Linux only; `form_layout` fake preview | Preview real frame vs output for still/GIF palette/exact pad; preview stop before job in real dialog; shared-context failure inline fallback; two workers never overlap; Windows shared context/preview worker; worker cancel/error mapping |
| Platform Linux + Windows | Linux headless-x asserted GPU; Windows CMake branch only | Windows device/renderer assertion, external tool manifest, Windows path/ACL/disk/long-path matrix, Windows app-level export and worker/preview tests; Linux privileged disk/ACL variants |

---

## 5. Independent black-box acceptance matrix

### 5.1 Conventions

- **Independent oracle** means a tool/decoder outside the exporter's planner/verifier and,
  where practical, outside the linked libav build: external `ffmpeg`/`ffprobe` binaries
  (record `-version` and SHA-256 in the run manifest), ImageMagick `magick`, `gifsicle`/`gifinfo`,
  `webpmux`/`webpinfo`/`anim_dump`, `pngcheck`/`apngdis`, `djpeg`/`magick`, `sox`/`ffmpeg`
  decoded PCM + FFT, `certutil`/`sha256sum`. Do not use `media::probeVideo`/`probeImage` or
  `ExportVerifier` as the acceptance oracle.
- **Automation levels:**
  - **L0** registered `unit`/`headless` CTest (no display; deterministic; fast).
  - **L1** registered `display`/`e2e` CTest (real GL/encoders; Linux `headless-x.sh`, Windows
    desktop with asserted renderer; one process per binary; no fixed sleeps).
  - **L2** independent acceptance script/CI job (real shipped binary or `ExportJob` harness;
    external decoders; version/artifact manifest; separate from unit tests).
  - **L3** manual/privileged CI check (disk/ACL/desktop session) with recorded evidence.
- **Platform column:** `L` = Linux, `W` = Windows; `L/W` means both required (Windows using
  native equivalents). A case marked L must not be claimed as Windows-covered.
- **Fixtures to add (do not rely on existing tiny fixtures for new checks):**
  - **F-alpha**: RGBA image/project with four known quadrants (fully transparent, 50% alpha,
    opaque red, opaque blue) and a moving marker.
  - **F-long**: 320x180, 24 frames @ 24 fps project (or PNG sequence imported to `.anie`),
    frame-number marker + alpha edge; optionally 30 fps variant for conversion.
  - **F-noise**: 320x240 deterministic high-entropy frames/PNG for cap/stride/fit.
  - **F-odd**: 321x241 (and 333x189) RGBA image for odd-size/pad/scale.
  - **F-tone**: 48 kHz mono 1.0 s 440 Hz PCM WAV; **F-tone2** 48 kHz stereo 2.0 s 440/880 Hz
    segments; **F-44k** 44.1 kHz stereo; **F-corrupt** non-audio bytes.
  - **F-paths**: directories/stems with Unicode (`Ünïcode 名称`), spaces, ~200-byte names,
    Windows long-path prefix case.
  - Existing `tests/fixtures/e2e_stage.png` (96x64 RGBA, 2 frames) remains smoke only.
- Every case records artifact SHA-256, tool versions, platform/commit/build config in output.

### 5.2 Matrix

#### A. Core output artifacts, containers, alpha, audio, timing

| ID | Case | Fixture | Action | Independent decoder / tool / expected result | L/W | Level |
|---|---|---|---|---|---|---|
| A1 | MP4 H.264 baseline | F-long (24 frames, 24 fps, 320x180) | Export `generic.video` (MP4/H264/yuv420p, no audio) through `ExportJob` verify=true | `ffprobe`: container `mp4`, video codec `h264`, 320x180, `pix_fmt=yuv420p`, `nb_frames=24`, `avg_frame_rate=24/1`, duration ≈1.0 s ±1 frame; `ffmpeg -v error -i f -f null -` decodes all frames; frame 0/23 pixel marker matches source orientation/colorspace; no audio stream | L/W | L1/L2 |
| A2 | MP4 with audio (AAC) | F-long + F-tone (offset at frame 0), 48 kHz mono/stereo destination default | Export `generic.video` with audio track enabled | `ffprobe`: 1 video + 1 audio stream, audio codec `aac`, sample_rate 48000, channels expected (2 or override); decode video + audio; audio duration within ≤1 frame of 1.0 s; decode PCM to WAV and FFT/sox shows 440 Hz peak present (amplitude > threshold), not silence; A/V start alignment within 1 frame | L/W | L1/L2 |
| A3 | WebM/VP9 alpha preservation | F-alpha (project with transparent + 50% + opaque regions), 3 frames | Export `obs.overlay` or custom WebM/VP9 with transparency required; destination/cap rules applied | `ffprobe` container `webm`, codec `vp9`, `alpha_mode=1` **and** decode alpha via libvpx decoder (`ffmpeg -c:v libvpx-vp9` alphaextract or `vpxdec --alpha`) or ImageMagick; verify decoded alpha min/max and specific quadrant alpha values (transparent ≈0, 50% ≈128±8, opaque 255), artwork pixels present, 3 frames, duration 3/fps | L/W | L1/L2 |
| A4 | APNG animated alpha | F-alpha 3 frames, exact canvas e.g. 320x320 via `discord.sticker`/custom APNG | Export APNG through job/UI; verify exact size/pad or crop | `pngcheck -v`/`apngdis`/`magick identify`: PNG with `acTL(num_frames=3, num_plays expected)`, matching `fcTL` delays, canvas exact, decoded frame alpha values retain transparency and art; no audio stream | L/W | L1/L2 |
| A5 | Animated WebP (decision item) | F-alpha 3 frames, `generic.animation`/`discord.animation` or custom WebP | Export animated WebP through job; test loop/quality controls if kept | `webpmux -info`/`webpinfo`: RIFF WEBP, VP8X animation+alpha flags, canvas 320x...; `ANIM` loop count expected, `ANMF` count=3, durations match fps; `anim_dump` (libwebp) or ImageMagick coalesce decodes coalesced frames with correct pixels/alpha; if WebP is not the chosen animated format, assert this row/format is disabled/removed | L/W | L1/L2 |
| A6 | GIF loop/frame timing/transparency | F-long 12 frames @ 10 fps or F-alpha 4 frames; `twitch.emote` or custom GIF | Export with loop forever (0), play-once (-1), finite N=3 if loop control retained; transparency on/off | `gifsicle --info`/`gifinfo` + `magick identify`: 12 frames, logical screen exact, per-frame delay centiseconds = `round(100/fps)` ±1, loop count 0/-1/N matches request (no NETSCAPE block for -1), disposal/transparent index and transparent pixels when enabled, frame markers/colors survive palette; `gifsicle --unoptimize` or magick decodes frames; duration = frames*delay | L/W | L1/L2 |
| A7 | MKV/FFV1 lossless/alpha (if archive row kept) | F-alpha 3 frames, `archive.master` Lossless or custom MKV/FFV1 | Export through job with verify=true | `ffprobe` container `matroska`, codec `ffv1`, dimensions, 3 frames, pix_fmt alpha-capable; `ffmpeg` decodes frames; compare RGBA pixels/alpha losslessly (exact or ≤1 LSB for color rounding); 1 video stream | L/W | L1/L2 |
| A8 | Other retained containers/codecs only | Per surviving row in trimmed catalog | Export each retained container/codec row | `ffprobe` container + codec name/tag/profile/pix_fmt, dimensions, frame count/duration, stream count, audio expected; decode every frame (`ffmpeg -xerror`); verify container/codec pairing refusal for impossible pairs (H264/WebM etc.) | L/W | L1/L2 |
| A9 | FPS conversion 24→30 and 30→24 | F-long (24 frames @24 =1.0 s) and 30-frame @30 fixture | Export with requested fps 30 (and source 30 → output 24) through job, audio enabled | `ffprobe`/ffmpeg decode: output frame count = `resampledFrameCount` (30 / 24), avg_frame_rate 30/1 or 24/1, duration 1.0 s ±1 frame; decoded marker frames correspond to expected project time; audio PCM duration matches video and pitch/speed not shifted (440 Hz tone stays 440 Hz, sustain 1.0 s) | L/W | L1/L2 |
| A10 | Multi-range/gapped selection | F-long; ranges [1..3] + [20..22] (or 0-based fixture) | Export video and sequence with audio; verify selected only | `ffprobe` decoded frames count = selected total; pixel markers correspond to selected project frames in order (no gap frames); sequence filenames contiguous from startNumber regardless of source gaps; audio only selected windows (decoded silence/energy at expected output positions) | L/W | L1/L2 |
| A11 | Odd dimensions | F-odd 321x241 (and still/sequence) | Export H264/MP4 321x241; export PNG still/sequence exact 321x241; verify aspect/pad | `ffprobe`: H264 even-rounded dimensions (expected 322x242 for yuv420p, or explicit policy documented) and no crash/garbage; still/sequence decoded dimensions exactly 321x241 if format supports; pad/crop only on declared exact destinations, margins color/alpha as requested; frame content not distorted invisibly | L/W | L1/L2 |
| A12 | Large source / high-DPI scale | 3840x2160 F-long-like project (or 1920x1080) | Export to 1280x720 free/max rule; also preview strip in UI (if UI case) | ffprobe exact output 1280x720, proper aspect/no crop of content (marker at corners survives), decode frames; no OOM/overflow; UI at DPR 2 produces preview matching output aspect/content (UI probe/tool) | L/W | L1/L3 |
| A13 | Still PNG opaque/transparent | F-alpha single frame; `still.pixiv.illustration` | Export PNG still with alpha on and off/background | `pngcheck`/`magick`: PNG exact size, alpha channel present/absent as requested, corner transparent or viewport background color exact, pixel content matches source (hash/crop compare), one file only | L/W | L0/L1 |
| A14 | Still JPEG image quality | F-long frame; `still.instagram.feed` (jpg) | Export JPEG at two quality settings (if retained) | `magick identify`/`djpeg`: JPEG format, dimensions exact, no alpha; lower quality has smaller bytes and measurable pixel error vs source; extension/name matches | L/W | L1 |
| A15 | Sequence naming/numbering | F-long 5 frames; `generic.sequence` PNG | Set stem, startNumber=9, digits=3; export to new directory | Files `stem009.png`..`stem013.png` exactly, no extra frames; each decoded PNG matches source frame order/content; result.files paths/bytes match `dir` listing and sizes; no temp dir left | L/W | L1 |
| A16 | Still/sequence cap + fit | F-noise still (64x64/128x128 noisy PNG) and 12-frame sequence | Set `sizeCapBytes` forcing shrink/stride with `output.verify=true` via `ExportJob` (still, video, sequence) | `ExportJob` status Ok; winning file bytes ≤ cap; decoded size/frame count/fps/duration/format equal result and actually differ from pre-fit plan where fit shrank/strided; log/result states fit outcome; no `VerifyFailed`; result.durationSeconds matches decoded artifact | L/W | L0/L1 |
| A17 | GIF cap/fit | F-noise 12 frames, `wechat.sticker` or custom GIF cap forcing palette/scale/dither/frames | Run capped job with verify=true; assert chosen strategy matches product decision (explicit opt-in only; no silent frame/fps loss if cap disabled) | File ≤ cap; decoded GIF frame count/likely stride/fps still coherent (duration preserved when stride used), palette colours ≤ requested/optimal, dims required-size if exact; if fit feature removed, assert no silent cap change and explicit error for impossible cap | L/W | L1/L2 |
| A18 | Cap opt-in / policy | Destination with published `maxBytes` and no user cap; user sets cap in UI | Export through UI with cap default/Auto and with explicit opt-in if retained | Without opt-in: file is written once with full selected frames/fps/size (or product's explicit documented behavior), summary/result does not claim fitted; with opt-in: consequences stated pre-encode, result names fits and final facts; impossible cap fails with no file | L/W | L1/L2 |

#### B. Audio specifics, cancellation, failures, filesystem, queue

| ID | Case | Fixture | Action | Independent decoder / tool / expected result | L/W | Level |
|---|---|---|---|---|---|---|
| B1 | Audio presence/mute/forbidden/required | F-long + F-tone; destinations allowing/forbidding/requiring audio | Export with track present/unmuted, muted, silent project; forbidden row (e.g. telegram.sticker); required row if kept | `ffprobe` audio stream present iff expected; mute/silent → 0 audio streams and no audio track in result; forbidden → 0 and summary note; required+silent → warning note and no fake audio; decode PCM verifies actual energy only when expected | L/W | L1/L2 |
| B2 | Audio layout overrides | F-long + F-tone; MP4/AAC; WebM/Opus | Request 44100 Hz mono AAC; request unsupported 44100 Opus on WebM | `ffprobe`: AAC sample_rate 44100, channels 1, decode succeeds; WebM/Opus 44100 refused inline before render with error naming rate/encoder and no file/temp output; Auto returns pinned destination values | L/W | L1 |
| B3 | Audio content/sync after trim/fps/stride | F-tone2 with distinct 440 Hz (first half) and 880 Hz (second half) + silence gap; F-long | Export subrange crossing boundary, fps conversion, capped stride (if fit retained) with audio | Decode audio to PCM; FFT/energy shows first-half 440 Hz then 880 Hz at expected output times (within one frame); total audio duration equals video duration ±1 frame; no pitch shift from fps; trim removes before-range content; corrupt/missing track warning still yields audible remaining track; disabled track absent | L/W | L1/L2 |
| B4 | Bad/missing audio track | F-tone + F-corrupt (or missing path) | Export job with both tracks; also all-corrupt | Export succeeds; warning names bad file; decoded audio contains tone (non-silent); all-corrupt → documented behavior (warning/silence or explicit failure) consistent with UI warning; result.warnings/log contain warning | L/W | L1 |
| B5 | Cancel at every stage | F-long/F-noise; real sinks; deterministic hooks/fake factory for stage injection | Cancel during rendering, fit attempt/frame, two-pass between passes, audio mix, verification, commit; queued waiting/running | Status Canceled with code Canceled; no final file at target; no `.ae-tmp-*`, temp sequence dir, `.pass*.stats`, log except expected; old target untouched; process/queue returns idle; cancel is prompt (no full remaining work) | L/W | L0/L1 |
| B6 | Encoder open failure/fallback | `e2e_stage.png`/F-long; forced option failure | Export h264_nvenc with x264-only option → software fallback; libx264 bad option → no retry; both fail | Case 1: Ok, external ffprobe shows h264 file at requested size/count/duration, result log names fallback; case 2: Failed EncoderOpenFailed, no fallback log, no file; case 3: Failed with both reasons, no file; verify no temp leftovers | L/W | L1 |
| B7 | Mid-encode/audio/verification failure | F-long; injected sink failure at write N / finish / audio setAudio / verifier forced fail | Run through ExportJob with real sink or deterministic failure seam; verify failure path | Status Failed with typed code; temp aborted/removed; no final file; existing target untouched; result error message/detail names cause; if error after some frames, no partial committed | L/W | L0/L1 |
| B8 | Unwritable destination / path kind | Existing dir where file expected; file where sequence folder expected; read-only folder; missing parent; Windows ACL deny write | Prepare/run job through UI/job | Fails before/at prepare with InvalidOutput/WriteFailed sentence naming path; no file written; no temp files; permissions restored; Windows ACL-deny works (not only POSIX chmod); `isWritable` false positives caught at write/open with clean failure | L/W | L0/L3 (privilege per OS) |
| B9 | Disk full / quota failure | Small loopback/tmpfs filesystem or Windows VHD/quota with limited space; F-noise cap/video | Write until target fills during temp encode/fit/commit | Export fails cleanly (WriteFailed/EncodeFailed, non-empty sentence); no partial final file; existing target untouched; temp files cleaned where possible; log reports failure; no crash/hang/assert; record exact error/disk setup | L/W | L3 |
| B10 | Collisions file (Ask/Replace/KeepBoth) | Existing sentinel file `out.mp4` with known bytes; F-long | Run with each overwrite policy through real ExportJob/UI; also KeepBoth with `out (2).mp4` present → `(3)` | Ask: status Failed OutputExists before encoding; sentinel bytes identical; no temp. Replace: new valid artifact at `out.mp4`; old replaced only on successful commit. KeepBoth: original(s) byte-identical; new file at next free `(2)`/`(3)`, valid decoded artifact; result/warnings name actual file | L/W | L1 |
| B11 | Collisions sequence set + stale tail | Folder with `seq0001.png` sentinel, `seq0009.png` stale, `unrelated.txt`; export shorter/longer sequence | Run Replace/KeepBoth/Ask through job | Ask sees set conflict before encoding; Replace writes complete new set consecutive from startNumber, removes stale old matching frames, preserves unrelated file, atomic (old set intact if encode fails); KeepBoth moves whole set to new folder `(2)`, old set intact; result paths match disk | L/W | L1 |
| B12 | Unicode, spaces, long names/paths | F-paths: directory `Ünïcode 名称 with spaces/`, stems with Unicode/spaces, ~200-byte name, long path >260 where Windows long-path enabled; F-long | Export still/sequence/video to these paths | Artifact exists at exact Unicode path and decodes with external tool; result/log paths round-trip; form and transaction agree (no replacement/truncation); Windows long path either works with prefix/policy or fails with clear preflight error (no silent truncation); no mojibake | L/W | L1/L2 |
| B13 | Extension reconciliation / kind mismatch | Typed `clip.mov` for MP4, `clip` no extension, `clip.PNG`; dir where file expected / file where sequence dir expected | Export via job/form; inspect final name/notices | Final file extension matches artifact container; foreign correction notice present; matching uppercase preserved; extension-less gets appended; file-vs-dir mismatch refused with inline/typed error before writing; no double extension unless stem really ends in media suffix (warning) | L/W | L0/L1 |
| B14 | Late external race at commit | Prepared temp finished; another file appears at final path before commit (KeepBoth/Replace) | Simulate in integration test (hook/test between verify and commit; production seam/race) | KeepBoth: fails cleanly, nothing overwritten, message names race; Replace: either documented replace or clean failure without losing pre-existing data; temp cleanup; no partial | L/W | L0/L3 |
| B15 | Queue real jobs + history exactly once | F-long/F-noise; two successful jobs plus one injected failure/cancel | Enqueue through `ExportQueue` (inline and worker if available); retry/remove/pause if retained; close with unfinished; use real result hook/history model | Items finish in order, one result per item, real files decoded; failed/canceled status reflected; history receives exactly one record per concluded item with actual path/bytes/log/status; retry writes new real artifact in same row (if retained); close question stops/waits and no file written after window close; `usedWorker` matches path | L/W | L1 |
| B16 | Worker vs inline equivalence/fallback | F-long; viewport GL context; force `AE_EXPORT_THREAD=0` and simulate shared-context creation failure | Export same spec inline and worker (and fallback when context creation fails) | Same result status; decoded artifacts match facts (dims/count/duration/codec/audio; byte-identical not required for encoders but deterministic where claimed); no crash; preview/worker not concurrent; goal is safe fallback, verified file | L/W | L1 |
| B17 | App-level export flow + save/reopen | F-long/F-alpha `.anie` fixture; F-tone; isolated config; app binary | Spawn real app (Linux headless-x; Windows desktop): open project, save `.anie`, reopen, File > Export as, choose destination/settings, set cap/audio/alpha/collision, Export, wait predicate, verify result text and disk file; Export again; cancel/close queue | Exported file independent-decoded with facts above; result page names actual file/size/cap/fit; Export again writes collision-safe file; preferences persist across restart and cancel does not save; save/reopen project preserves document and export output; no fixed sleeps; one app batch process for multiple scenarios (R4) | L/W | L2/L3 (Linux L1 via batch; Windows L3 manual or automation) |
| B18 | Quit/cancel with active export/queue | F-long multi-frame or long export; real dialog | Start export, close window/cancel; kill order/timing; confirm prompt | Close asks; Keep exporting continues; Stop and close waits and leaves no file/temp; normal Done closes; app exit clean; no worker reading destroyed document (ASan run) | L/W | L1/L2 |
| B19 | Catalog rows: retention + independent verification | Trimmed `ExportTargets.txt`; fixtures per row | For every kept advertised destination row, export a real artifact through the product path (job or dialog) and decode independently; for disabled/unverified rows assert UI does not advertise them | Kept rows produce valid artifact matching container/codec/dims/caps/alpha/audio expectations in independent tool; rows whose limits/source unverified are removed/disabled with docs/tests updated; no skipped platform rows counted as covered; measured row count matches docs | L/W | L1/L2 |
| B20 | Codec/format override + advanced controls (only if retained) | F-long; generic.video → webm override; profile/level/GOP/colour/two-pass/max bitrate rows if kept | Drive UI/model and `ExportJob` for each surviving control; compare disabled controls absent | Independent ffprobe shows container/codec/tag/profile/level/color tags, GOP keyframe count, decoded luma range/space, two-pass stats differ from one-pass, bitrate ceiling near cap; if controls removed, verify UI has no row and spec ignores stale values; extension and summary warnings reflect override | L/W | L1/L2 |

---

## 6. First minimal test slices

Order follows the decision record's execution order; each slice has a red-before proof (R8) and
no fixed sleeps.

1. **Slice 1 — defect fix + full-job regression (P0, L0/L1):**
   - Fix `ExportJob` to adopt the winning fit attempt's `finalSize`, `frameCount/stride`,
     `fps`, `durationSeconds`, actual `files` and container/image suffix into result and
     `VerifyExpectation`; set `expectation.container` from the resolved plan/artifact (or
     per-attempt artifact).
   - **Build and run the uncommitted `tests/export_job.cpp` additions first and prove them
     red** against the current `ExportJob.cpp`; then complete them: capped GIF, capped audio,
     exact-size caps, container metadata, and an oracle independent of the engine's own `final:`
     log line and linked `media::probe*`. Capped still (noise 64x64, cap 1000 B forcing scale),
     capped video with stride/fps change, capped PNG sequence (fewer frames/scale), capped GIF,
     `output.verify=true`, real sinks + real `ExportJob` (small fixture): assert `status==Ok`,
     file ≤ cap, decoded dims/frame count/fps/duration equal result and differ from pre-fit plan
     where expected; assert no `VerifyFailed`.
   - Fix `media_exporter_e2e`'s dead cap parameter by using it in at least one slot.
   - Keep within budgets by using tiny fixtures; place e2e slots under existing `e2e` entry or
     a new registered e2e binary with `// test-budget` only if measured over class budget.

2. **Slice 2 — independent artifact helper + core acceptance cases (P0, L1/L2):**
   - Add a test-side independent tool wrapper (external `ffprobe`/`ffmpeg`/`magick`,
     manifest of versions) separate from `media::probe*`/`ExportVerifier`; record SHA-256.
   - Add cases A1/A2/A3/A4/A5/A6/A11 at the smallest sizes using committed fixtures
     (`F-alpha`, `F-long`, `F-tone`, `F-odd`), asserting decoded codec/container/frame count/
     fps/duration/alpha plane/loop/delay/audio energy. Windows CI installs the tools and runs
     the same cases; fail (not skip) if required tooling absent in acceptance lane, or mark
     skip visibly only for genuine platform absence per R12.
   - Fix `media_exporter_e2e` audio slot: create a real tone WAV in its own slot (no reliance
     on prior slot), decode PCM and verify energy/sync; replace `:372` odd assertion with exact
     322x242; strengthen `transparentWebm` with a decoded alpha-plane check using libvpx
     decoder.

3. **Slice 3 — cost caps/stride/fps/audio/exact-size matrix (P0/P1, L1/L2):**
   - Cases A9/A10/A16/A17/A18 and B1/B2/B3/B4 through real `ExportJob` + sinks, including exact
     size cap (dimensions stay required while art shrinks) and impossible cap cleanup.
   - Decide product call (remove cap fit vs explicit opt-in): if kept, assert full-job fit
     with verification and unambiguous result/log; if removed, assert destination caps are
     advisory only/no silent drops and delete fit controls/tests per R12.
   - Convert `media_export_target` image/GIF conformance to use real `ExportJob`/sinks +
     independent decode (or mark it non-acceptance and do not claim it covers those paths);
     make absent `magick` a failure in the acceptance lane, and remove platform row skipping
     from row-conformance claims (only count tested rows in output/report).

4. **Slice 4 — filesystem/collision/path hardening (P1, L0/L1/L2):**
   - Cases B10/B11/B12/B13/B14 and A15: real sinks + transaction + job with Unicode/space/long
     paths, sentinel bytes, KeepBoth `(2)`/`(3)`, stale tail, unrelated file, late race,
     extension reconciliation.
   - Replace `OutputTransaction`'s sole `isWritable` reliance where tests show false
     positives; test permission-denied and missing parent on both platforms (Windows ACL/chmod
     equivalent).
   - Add Windows long-path/Unicode/name-collision acceptance cases on NTFS; fix `persist_state`
     QSettings isolation on Windows (`QSettings::setDefaultFormat/Path`).

5. **Slice 5 — cancel/failure/disk/queue/dialog integration (P1, L0/L1/L3):**
   - Cases B5/B6/B7/B8/B9/B15/B16/B18: inject failures at every stage; add real disk-full /
     read-only test (privileged CI or loopback/VHD); assert no temp/partial/old-file damage.
   - Add C++ tests for `ExportQueue` with real successful/failed/canceled jobs and result hook/
     history exactly once; add worker/inline and shared-context-failure tests on Linux and
     Windows.
   - Add in-process `ExportDialog`/`ExportJobController` tests (offscreen QQuickWidget or QML
     scene with real models and a small job/fake GL seam if needed) for close-confirm waiting,
     preference save on accept only, result text matching actual file/cap/fit; replace
     fixed-sleep xdotool probes for non-WM contracts with these tests (R15). Keep only genuine
     WM/display/compositor probes, registered or explicitly marked manual.
   - Add one spawned-app batch acceptance test (B17) with no fixed sleeps (poll predicates/
     signals/log), Linux headless-x + Windows interactive runner; save/reopen `.anie` then
     export and verify independent artifacts.

6. **Slice 6 — catalog trim and row-level independent conformance (P1, L1/L2):**
   - Resolve keep/disable/remove list for all 66 rows (measured 44 true / 22 false; reconcile
     decision's "23" with table). Remove/disable unverified or unproducible rows; update
     `ExportTargetStrings.h`/i18n and docs; no unverified warning rows presented as supported.
   - Run B19 through real engine + independent decoder for every kept row, including
     platform-specific row on its platform or removal from advertised set; no silent skips.
   - If advanced controls survive, run B20 with ffprobe/decoded pixel evidence; otherwise
     delete controls/tests and assert absence.

7. **Slice 7 — platform, sanitizers, evidence (P2, cross-cutting):**
   - Add Windows device/renderer assertion for display/e2e (or explicitly downgrade labels and
     do not claim GPU coverage); record tool versions (`ffmpeg -version`, `magick -version`,
     gifsicle/webpmux versions, OS build, GPU/renderer) and artifact hashes in acceptance
     evidence.
   - Run R16 sanitizer suite for export headless/unit half (`export_output`, `export_sink`,
     `export_audio`, `export_cap`, `export_job`, `export_queue`, `export_history`,
     `export_preview_frames`, `export_form`, `destination_picker`, `picker_keyboard`,
     `form_layout`, `persist_state`) with ASan+UBSan settings from TEST-RULES.
   - Verify budgets/timings in JUnit; add proper `// test-budget` only where measured and
     justified, otherwise split/re-fixture over-budget tests.

---

## 7. Ship-gate checklist (from this audit)

- [ ] `ExportJob` verification uses the winning artifact facts (size, fps/frame count/stride,
      duration, container, image suffix); red-before regression covers capped still/video/
      sequence/GIF through real sinks.
- [ ] No advertised destination/control lacks an independent-artifact test; unverified rows
      trimmed/disabled and docs/tests agree; measured catalog counts locked by a test.
- [ ] Independent acceptance matrix (A/B cases retained after trimming) passes on Linux and
      Windows with recorded tool versions, artifact hashes and platform evidence.
- [ ] No silent `check(true)`, conditional no-op (`if encoderAvailable {}`), `magick` skip,
      probe `|| true`/STALE, or order-dependent slot remains in a claimed coverage path.
- [ ] Collision/cancel/failure/disk/unwritable/Unicode/odd-size/queue/close/save-reopen have
      real-file assertions and leave no partial/temp artifacts; previous targets byte-identical
      where promised.
- [ ] UI/app flow has registered in-process coverage for non-WM contracts and a minimal
      cross-platform app-level acceptance evidence; probes are not the only proof.
- [ ] TEST-RULES: no fixed sleeps, registered labelled/timeout tests, red-before proof, C++
      string rule, budgets declared where exceeded, sanitizers run, no developer session or
      registry writes.
- [ ] Decision-doc product calls resolved and reflected in this matrix/UI/docs before ship.


---

## 8. Current status of the acceptance lane (2026-12-18)

Implemented in this tree. Qualification on 2026-12-18:

- **Linux Debug, full per-integration suite:** 167/167 CTest entries passed (234 s wall;
  127.9 s display-class + 13.5 s e2e + 106.2 s CPU/headless label-time; `media_export_target`
  runs real encodes and carries a stated 50 s test-budget exception). This includes the new portable
  `export_worker` display gate and `export_acceptance` with external ffprobe/ffmpeg/magick.
- **Linux ASan+UBSan:** the 14 export unit/headless gates passed under sanitizers, plus
  `project_clone` and `export_worker` in an offscreen context. This pass found and fixed a
  real client-buffer over-read in the R16UI virtual-texture page table upload (unpack
  alignment now set/restored around the tightly packed rows).
- **Windows Release (bundled dependencies, MSVC 2022, Qt 6.12.0):** 136/136 non-display
  tests passed (6 GL-context tests re-run in the interactive desktop session after the
  session-0 environment refused OpenGL) and 31/31 display/e2e tests passed in the
  interactive desktop session. `export_worker` ran the real `ExportPreview` + `ExportQueue`
  independent WGL worker path and passed `usedWorker()` plus decoded-PNG/preview checks; it
  is not a skip stub. `media_exporter_e2e` and `export_encoder_fallback` remain the
  documented Unix-only skip stubs on Windows, and `app_quit_clean` is X11-only.
  `export_acceptance` passed on Windows with ImageMagick 7.1.2-37, FFmpeg/FFprobe
  n9.0.2-57-gd838f9f9ae-20261116, CMake 4.4.3 and Ninja 1.13.2. The unsigned package and
  Inno Setup installer built after the suite (installer 122,764,277 bytes).
- **Private virtual-display product audit:** real Export dialog → destination → settings
  preview (artwork rendered in the strip) → still PNG export → result/queue/Exports history
  passed, with no temporary snapshot/partial files left behind; settings/project settings,
  Wave filter sliders, mask tool, FFD zoom, playback, Save As/Open, graph panel, panel
  toggles and clean WindowManager close were exercised. The audit found and fixed an
  export-preview crash on pageable projects caused by process-wide VirtualTexture/PagePool/
  DemandMap state being shared with the independent worker context; those caches and the
  resource registry are now thread-local, with `project_clone`/`export_worker` regression
  coverage. (The real user desktop was not driven again by instruction.)

Details of the lane:

- **Independent black-box lane:** `tests/export_acceptance.cpp` is a registered `headless`
  CTest binary (`export_acceptance`, QtTest, custom synthetic renderer, real `ExportJob` and
  sinks). It requires external `ffprobe`, `ffmpeg` and `magick` (absence fails the gate, not a
  skip), prints their versions and each artifact's SHA-256, and asserts:
  - MP4/H.264 + AAC: container/codec/pix_fmt/dimensions/frames/fps/duration, decoded frame
    quadrants, ffmpeg full decode, audio stream layout, decoded PCM RMS and ~440 Hz tone.
  - Alpha WebM/VP9: container/codec/frames/no audio/alpha_mode, decoded RGBA alpha quadrants
    and moving marker with `ffmpeg -c:v libvpx-vp9`.
  - GIF: ffprobe container/codec/frames/rate, ImageMagick frame count/canvas/delay 10 cs,
    NETSCAPE loop, decoded frame markers and colour quadrants.
  - Still PNG and numbered PNG sequence: exact naming (`shot009.png`–`shot013.png` for start
    9/digits 3), per-frame PNG decode, alpha quadrants and per-frame marker identity.
  - Animated APNG: ffprobe format/codec/frames, acTL num_frames, acTL before IDAT, decoded
    all-frame RGBA with alpha quadrants and per-frame markers.
  - Animated WebP: ImageMagick frame count/canvas, strict RIFF/VP8X/ANIM/ANMF facts, VP8X alpha,
    ANMF duration total, decoded all-frame alpha presence and markers.
  - Loop contracts for GIF, APNG and WebP at forever (0), fixed 3 and play-once (-1), plus the
    shipped destination rows `line.sticker` (APNG 5 frames / plays 2), `kakaotalk.sticker`
    (WebP 2 frames / loop 4) and `wechat.sticker` (GIF 2 frames / loop 0).
  - Filesystem/failure paths: Unicode+space filename with KeepBoth (first artifact byte-identical,
    numbered artifact decodes externally) and cancel mid-render leaving no final or temp file.
  > **Superseded (2026-12-17):** the queue rows below describe the interim
  > `.anie`-snapshot/persisted-queue implementation and its `export_queue_store`
  > gate. The queue now freezes one in-memory `core::Project::clone` on its
  > worker context when rendering starts (see `export-product-decisions.md` §4/§7);
  > snapshot files, `queue.json`, restart restore and `export_queue_store` were
  > removed. `project_clone` and the updated `export_queue` gate now cover the
  > replacement layer.

- **Product gates extended in the same pass:** `export_form` (44-row catalogue contract locking
  38 verified + 6 curated and curated provenance; base quality/rate/imageQuality/loop/fit
  contract; format-override loop contract; rate control/target bitrate persistence incl.
  preferences; presets codec/quality/fit/loop round-trip; winning-attempt report formatting),
  `export_job` (destination byte caps enforced/default-on, fit-off, lossless refusal without
  consent, PNG scale consent, JPEG and WebP imageQuality fit and byte monotonicity, LINE/
  KakaoTalk/WeChat row loop fields through real containers, APNG/WebP damaged-timing
  rejection, capped stride/audio/duration), `export_cap` (chosen low imageQuality ladder and
  disabled-lever error), `export_output` (still/sequence exact-size verification includes
  single-pixel rejection), `export_queue_store` (full spec JSON incl. loop bounds/curated/size
  validation bounds), `export_queue` (snapshot immutability, manifest restore paused with loop
  bounds/curated/size bounds, cancel/retry/reorder/pause/history), and `form_layout` (real QML
  base rows: rate control, quality/bitrate swap, JPEG quality field, PNG lossless/consent
  consequence, LINE loop status/count field, Fit under limit/levers, no horizontal overflow).
- **Correctness/implementation fixes in this pass:** full `ExportQueueStore` field coverage
  (loopMin/loopMax/curated, size minWidth/minAspect/maxAspect), format-override loop contract
  read from the resolved plan target in form and summary, preset codec restoration on named
  destinations, video target bitrate/rate-control persistence across destination/format
  switches and app preferences (`export_video_bitrate`), imageQuality fit ladder monotonicity
  for low chosen values, disabled-lever fit error text, strict exact size verification for
  stills/sequences, and fit summary wording (`Fit under ...` intent rather than past-tense
  before encoding).

Residual items still not executable in this environment (must be run before shipping,
not waived):

- Windows ACL-denied write / long-path / NTFS permission matrix (matrix B8 style), and a
  dedicated Windows GPU-device identity assertion in the Windows display lane (the 31/31
  display/e2e run used the interactive desktop GPU; it does not print a probe device line
  like the Linux `headless-x.sh` wrapper).
- Privileged disk-full/quota and cycle-failure tests (matrix B9/B14/B17–B18 style); the
  acceptance lane covers Unicode+space KeepBoth, destination-is-directory, unwritable path
  and cancel cleanup, but not a tiny quota/volume filled mid-encode.
- Physical platform upload validation of the catalogue rows (independent decode is covered;
  external platform acceptance cannot be automated locally).
- Windows installer signing/SmartScreen: the certificate has been applied for but is not
  issued, so the packaged Release output and Inno installer are unsigned.
