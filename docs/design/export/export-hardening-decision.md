# Export hardening — decision and execution record

**Date:** 2026-12-12
**Worktree:** `feat/export-hardening` (from `feat/recovered-2026-10-28` at `221db3b7`); subsequently `feat/export-queue`
**Status:** historical decision record. The trim/deletion calls were superseded by the user's product contract in `export-product-decisions.md` (keep the queue, keep APNG+WebP, keep real quality/rate controls, enforce destination caps with explicit fit levers). The confirmed `ExportJob` fit/verifier defect is fixed, the queue is now an application-level snapshot queue with persistence, the catalogue is 44 shipped rows (38 verified + 6 curated), and the independent acceptance lane lives in `tests/export_acceptance.cpp`. See `export-product-decisions.md` §7 for the final implementation record.

## Decision

Do **not** rewrite the exporter wholesale, and do **not** ship the current exporter
unchanged.

Keep the engine and the one-window flow. Freeze new export features. Trim the
speculative product surface to what is verified and understandable, fix correctness
defects, and validate real artifacts independently before treating the exporter as
ready to ship.

The previous plans (`export-refactor-plan.md`, `export-professional-grade-plan.md`)
describe how the current implementation was built. They are implementation history,
not evidence that its product choices are right. Where they conflict with this record,
this record wins.

## Why

The exporter has a substantial, mostly coherent engine:

- `src/ctrl/export/` — `ExportJob`, `OutputTransaction`, `ExportVerifier`,
  `ExportRenderer`, sinks, `AudioTimeline`, `CapController`, `FrameStore`,
  `EncoderOptions`, planner/types.
- A one-window dialog and supporting models (`ExportDialog`, QML pages,
  `ExportFormModel`, `DestinationListModel`, `ExportSummary`, `ExportQueue`, history).
- A large green test set, including full Windows CTest at `c2532e78`.

That is not enough. The tests were largely written alongside the implementation (by an
agent), so they encode its assumptions and miss paths the UI actually exercises. The
exporter's product design is also over-extended for the confidence behind it:

- `assets/export/ExportTargets.txt` has 66 hand-maintained rows, 23 marked
  `verified="false"`; some sources are stale, conflicting or absent.
- The planner enforces hard caps and can silently change duration, frame count, fps,
  crop/pad and size.
- The Advanced surface exposes many low-value/pro controls (rate control, bitrate/CRF,
  two-pass, max bitrate, profile/level, keyframe, colour space/range, GIF palette/dither,
  custom palettes, size-cap fit loop, preset import/export, sequence numbering).
- The queue is modal/window-scoped yet has drag, pause and retry; live preview spawns a
  second GL worker; worker GL setup has shared-context/inline fallback complexity.
- `ExportFormModel.cpp` is about 2.6k lines and `ExportTarget.cpp` about 1.5k; the
  surface is much larger than the independent validation behind it.

### Confirmed defect (must be fixed first)

`ExportJob::run` runs `CapController::run` and records only `mResult.attempts`. It leaves
`plan.size`, `outputFrames`, `outputFps` and `durationSeconds` at the pre-fit values, then
builds `VerifyExpectation` from those stale values. A fit that shrinks or reduces frames
therefore fails verification against the original plan.

Reproduced with a capped still: target `degradeOrder={"scale"}`, `sizeCapBytes=1000`,
64x64 noisy PNG. Fit produced 16x16 at 550 bytes, then verification failed with:

> The image has the wrong size. The file is 16x16; 64x64 was planned.

The same stale expectations affect capped/scaled video and sequence and fps/stride
cases. `VerifyExpectation.container` is also never populated in `ExportJob`, so the
image-container (APNG/WebP/GIF) fallback path sees an empty container.

Existing tests missed this because `media_exporter_e2e` never passes a nonzero
`sizeCapBytes` through `ExportJob` (the helper's parameter is unused), while
`export_cap`/`media_export_target` exercise `CapController`/`exportWithFit` callbacks
rather than the full job. `probe_result_cap` fits on the first attempt without shrinking.

## Scope and product decisions

### Keep

- The engine boundary and one-window flow: plan → transaction → render/capture → encode →
  verify → commit, with typed `ExportError`/`ExportResult`.
- Core output paths that cover real user needs:
  - video (MP4/H.264 as the baseline, with verified alternates only after audit);
  - alpha video (WebM/VP9 or an explicitly verified equivalent);
  - GIF;
  - animated image (APNG or WebP — audit which one is actually verified);
  - still image;
  - image sequence;
  - archive/custom destination only if it remains a thin, tested wrapper.
- Cancellation, atomic output transaction, collision policy, Unicode/odd-length path
  handling, and verification (once the expectation bug is fixed).

### Freeze and trim (subject to the surface audit's exact list)

- **No new codecs, destinations or advanced controls** until the independent acceptance
  lane is green.
- **Catalog:** shrink to a small curated set of verified general destinations. Make
  platform rules advisory presets, not silent hard constraints. Disable/remove rows
  whose verification/source cannot be justified. Do not present an unverified target as
  supported.
- **Hard caps and fit loop:** do not silently drop frames, change fps, or crop/pad to
  meet a byte cap. Either remove the size-cap fit feature from the product surface or
  make it an explicit opt-in whose consequences are stated before encoding. If kept,
  the verifier must describe the winning attempt, and the fit path needs full job-level
  E2E tests.
- **Advanced controls:** keep only controls with a real user story, a verified mapping to
  the encoder, and a test. Hide/remove the rest rather than shipping a pro-shaped panel
  with unverified semantics.
- **Queue:** make its model match its actual lifetime. A window-scoped modal queue should
  not pretend to be a background job manager; remove drag/pause/retry unless the queue is
  deliberately redesigned to outlive the window. Keep cancel/failure history only where
  it is reliable.
- **Preview/worker:** retain worker rendering only with a tested, portable shared-context
  path and a safe inline fallback. Do not let live preview create a second independent
  renderer contract without validation.

### Product calls still needing an explicit decision

Deletion changes what users can do, so confirm these before removing code (the audit
must supply the exact rows and dependencies):

1. Final keep/disable/remove list for `ExportTargets.txt`.
2. Remove the size-cap fit loop, or keep it as explicit opt-in.
3. Which Advanced controls survive the first release.
4. Whether queue pause/retry/drag is removed or backed by a real non-modal queue.
5. Whether APNG or WebP is the single supported animated-image container (or both, if
   independently verified).

## Execution order

1. **Fix the confirmed job/verifier defect first.** Verification expectations must come
   from the artifact the job actually produced (winning fit attempt: size, fps, frame
   count/stride, duration, container, image suffix) — not the pre-fit plan. Add
   red-before regression coverage through the full `ExportJob` with real sinks/images,
   including capped still, capped video/sequence, stride/fps changes and container
   metadata. Never pass verification by relaxing it.
2. **Write the critical surface audit.** Count/verify catalog rows and sources, trace
   planner auto-adjustments, enumerate every UI control and its backing semantics, and
   audit queue/worker lifetime. Produce a concrete keep/trim list with file references.
3. **Write the deletion/trim plan from that audit**, resolve the product calls above,
   then implement the cuts in small slices with UI/tests updated together. Do not leave
   dead controls or hidden alternate paths.
4. **Independent black-box acceptance matrix.** Run on Linux and Windows against real
   outputs, decoded by tools that are not the exporter's own planner/verifier:
   - video/audio presence, stream codecs, dimensions, duration and frame count;
   - alpha preservation and playback where supported;
   - GIF/animated-image loop count, frame count and timing;
   - still and sequence naming, numbering, collisions and overwrite policies;
   - odd dimensions, high-DPI source/scale, Unicode/space paths, long paths;
   - cancellation at multiple stages leaving no partial output;
   - forced encoder failure/fallback, unwritable destination, disk-space failure;
   - capped/scale/stride/explicit-opt-in paths if retained;
   - two-pass and hardware fallback only if those controls survive trimming.
   Keep this lane separate from the exporter's unit-model assertions and record
   platform/version evidence with the artifacts.
5. **Ship gate:** the trimmed surface has no unverified advertised target/control, all
   correctness fixes have red-before tests, the independent matrix passes on both
   platforms, docs match the shipped UI, and no known failure is waived as a "flake".

## Working rules

- This work lives on its own branch/worktree, not the main checkout. Never stage or
  commit the user's `notes.md`.
- Use subagents for independent critical audits and implementation slices; review their
  findings rather than rubber-stamping them.
- Tests follow `/home/gambot/dev/.agent-work/TEST-RULES.md`: no fixed sleeps, tests must
  be able to fail, registered via the normal CMake/CTest machinery, C++ string rule
  (`QStringLiteral`/`QLatin1String`/`tr()`).
- Local builds/tests go through `heavygate --tree <build-dir>`; targeted tests during
  iteration, full suites at integration.
- No pushes.

## Immediate next actions

- Implement and test the `ExportJob` fit/verify fix (subagent slice, reviewed here).
- Complete the critical surface/UI/queue audit and acceptance-gap audit.
- Resolve the product calls above, then begin the trim slices.
- Record independent acceptance evidence before any ship claim.
