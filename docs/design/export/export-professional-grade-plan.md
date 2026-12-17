# Export — professional-grade closure plan (2026-11-18)

> **Status note (2026-12-16):** Historical implementation plan. Final semantics are in `export-product-decisions.md` §7 (base rate/quality/image-quality/loop/fit controls, destination byte caps enforced with explicit levers, application-level snapshot queue, APNG/WebP/GIF loop contracts, independent acceptance lane). Gate names/results in this plan predate the hardening pass; run the registered CTest lane for current evidence.

The one-window exporter (M1–M5 of `export-refactor-plan.md`) is landed and
green. This note is the second pass: the gaps between "the refactor is correct"
and "this is a tool a professional can rely on", each with the behaviour it must
have, the gate that proves it, and its status.

**Rule for this pass:** no silent behaviour. Every fact the tool knows — a
collision, a fitted size, a dropped capability, a failure — is stated in the
window or in the record, never inferred from a rename or a log nobody opens.

---

## P1 — The export does not freeze the application

**Today.** `ExportQueue::startNext` runs `ExportJob::start()` synchronously on
the main thread and pumps `QCoreApplication::processEvents` every 50 ms from the
progress signal so the page paints and Cancel is delivered. It works, but the
job's stack owns the dialog's state while arbitrary events are dispatched inside
it: a second entry point can re-enter, and every progress repaint adds work to
the render loop.

**Target.** The job runs on a worker thread with its own `QOpenGLContext`
sharing the viewport's, an `QOffscreenSurface`, and a thread-local `gl::Global`.
Progress and result cross back as queued signals; `cancel` is a shared atomic
the job polls between frames. The main thread's event loop is never pumped by
the engine.

**Safety argument.** The window is modal and `MainWindow::openExportDialog`
holds `EventSuspender` (the viewport's rendering write lock) for its lifetime,
so the viewport never paints while the worker renders; the document is not
editable through the dialog. Closing the window with unfinished work asks first;
the confirmed close cancels and waits until the queue has reported, so the
viewport's write lock is not released under a worker still reading the document. A
missing share context (headless tests, a platform without GL) falls back to the
main-thread path, so the queue has no GL requirement of its own.

**Gate.** `tests/export_worker` (real shared context + offscreen surface +
worker render of one frame, plus cancel-before-first-frame) and the existing
real-path `media_exporter_e2e`. A live probe confirms the window stays
responsive (the phase timers run) during a real export.

## P2 — A file name is validated as a file name

**Today.** Only "not empty" and "the folder exists" are checked. `a/b`,
`..`, `CON`, a trailing dot or a name longer than the filesystem allows reach
`QDir::filePath` and fail (or worse) inside the transaction.

**Target.** `output.name` carries an error for: empty, `.`, `..`, any `/` or
`\`, any of Windows' invalid `: * ? " < > |`, NUL/control characters, a trailing
space or dot, a reserved Windows device name, or a UTF-8 length that cannot fit
with the extension. A stem that already ends in another media suffix is a WARNING
naming the resulting double extension, not a silent rewrite. The message names
the rule, not just "invalid".

**Gate.** New cases in `tests/export_form` assert each shape is refused and
that a normal Unicode name is accepted.

**Found while closing this item:** two defects outside the field rules.
1. The validation model's WARNINGS had no view at all — the scene only asked
   `hasError` — so D13's low-bitrate warning was collected and never shown. The
   summary box now lists every `ValidationSeverity::Warning`
   (`validationWarnings`), and the double-extension warning rides the same list.
   A warning nobody can see is the same as no warning.
2. The summary printed **"1 frame(s)"** on this machine: the English numerus
   catalog's forms were empty, and a system language with no catalog (Czech)
   loaded no translator at all. `translation_en.ts` now carries the English
   singular/plural forms, and `LocaleDecider` falls back to `en` for any
   unsupported language. The screenshot gate is `probe_overwrite`'s settings
   page, which now reads "1 frame".

## P3 — Overwriting is a choice, and the choice is stated

**Today.** `mSpec.output.overwrite` is hard-coded to `KeepBoth`; the engine's
`Replace` and `Ask` policies are unreachable. A collision silently becomes
`cat (2).mp4`.

**Target.**
- Advanced row **"If the file exists"**: *Ask* / *Replace* / *Keep both*,
  remembered in preferences (default Ask — overwriting is never silent).
- The settings summary states the consequence as soon as it is knowable:
  "cat.mp4 exists and will be replaced", "will be saved as cat (2).mp4", or
  "will ask before replacing".
- Pressing Export with *Ask* and a live collision opens an inline confirmation
  on the settings page (*Replace* / *Keep both* / *Cancel*) before any engine
  work starts. The chosen policy is then the one the job runs.
- A file that appears between the check and the transaction still fails with
  `OutputExists`; the result page states it and nothing is destroyed.
- Sequence destinations detect a collision in the numbered set, not only on
  frame 1.

**Gate.** `tests/export_form` (policy mapping, collision preview for file and
sequence, preference round-trip) and `tests/export_output` (transaction still
replaces / keeps both / asks).

## P4 — The result states the size against the limit

**Today.** The result page prints the bytes written but never compares them to
the user's cap or the destination's cap.

**Target.** When a cap applies (user size cap, else the destination's byte
limit), the result page adds one line: "4.2 MB — within the 5 MB limit." or
"4.2 MB — over the 5 MB limit." A result over a hard destination cap is a
warning-coloured line, not silence; a fitted export says which cap it met.

**Gate.** `tests/export_form`/`tests/export_history`-adjacent controller test
(`tests/export_form` gets a controller section or a new `export_result` case)
with a fake result: under, over, no cap.

## P5 — Fitting reports its real progress

**Today.** The fit stage has one sentence and an indeterminate bar; the job
emits `attempt` from `mResult.attempts` but always `attempts = 0`, and the
controller never shows either.

**Target.** The progress page says "Fitting under the size limit… attempt 2 of
16" (the loop's real bound) while it works, and the result page's warning says
how many attempts produced the file. The bar stays honestly indeterminate: an
attempt's cost is not constant.

**Gate.** `tests/export_form` (the controller's text for a fitting progress
value) and the existing `export_cap` suite for the count.

## P6 — The Exports panel is keyboard-complete and can open the log

**Today.** The row actions are `opacity: 0` until hover; they are still in the
Tab order, so keyboard focus disappears into invisible buttons. A record carries
`logPath` but the panel never offers it. There is no live row for a running
job, and none can be used while the modal window owns the document.

**Target.** A row reveals its actions on hover **or when one of them has
focus**, so Tab travel is visible. Each record with a log offers "Show log"
(opens the file; falls back to its folder when the log has been removed). The
panel's header states "Exporting…" with the running job's name while a job is
live, which is what the shared queue exists for even though the modal window is
the usual place to watch it.

**Gate.** `tests/export_history` (record/log persistence) and the
`probe_export_surface` scene assertions (the visible-on-focus binding, the log
action, the running header).

## P7 — The catalog is data, not a prototype

**Today.** `ExportTargets.txt` says "DESIGN PROTOTYPE" in its header; there is
no schema/freshness gate. The review carried D14 (target caps that no gate
checks).

**Target.** The header states the file's contract (the columns, the `popular`
attribute, the UNVERIFIED meaning) without calling it a prototype. A parser gate
in `tests/export_form` refuses duplicate ids and a row whose artifact/container
disagrees with its declared extension. The UNVERIFIED rows stay marked until a
real encode is measured; that is a data statement, not a code defect.

**Gate.** `tests/export_form` table invariants.

## P8 — Documentation matches the shipped tool

**Target.** `AGENTS.md`'s Export section, `export-refactor-plan.md` status and
`export-dialog-behavior.md` describe the asynchronous queue, the overwrite
policy, the validation rules and the result cap line. §6.2's "deferred" note is
replaced by the decision this pass takes.

---

## Deliberately not done

- **A multi-job queue that keeps running after the window closes.** The
  renderer reads the live `core::Project`; letting the window close while the
  worker renders would let the user edit what is being exported. A safe version
  needs a document snapshot (serialize/reload or a render-graph clone), which
  is a separate, measured piece of work. The queue stays one job at a time and
  the window stays the owner of the document while it runs; the worker only
  removes the freeze, not the ownership.
- **Per-track audio switches.** They already exist where the track lives: the
  project's audio settings carry `audioConfig::exportEnable`, and
  `MainWindow::toAudioTracks` maps it onto `Track::enabled`. The export window's
  "Include sound" is the master mute; a second per-track list here would be a
  copy of a project setting, not a new capability. The audio codec comes from
  the container; bitrate, sample rate and channels are Advanced overrides, and
  one that contradicts a destination's pinned layout carries the same contract
  warning as the format override.
- **Cancel lands on its own result page, not back on settings.** The old plan's
  §8.3 wanted settings; the result page is the honest state ("nothing was
  written"), and its Export again button goes back to settings in one click. The
  page also proves the temporary output is gone rather than silently returning to
  a form.

## Status (2026-11-18, implemented)

| item | status | gate |
| --- | --- | --- |
| P1 worker | **done** — `gl::Global` is thread-local; `ExportQueue::startWorker` runs a shared offscreen context; queued progress/result; atomic cancel polled inside fit attempts; `AE_EXPORT_THREAD=0` / missing context / failed context fall back inline. Closing with unfinished work asks, cancels and waits; autosave is stopped for the window's lifetime. | `media_exporter_e2e` §14 (real project, `usedWorker()`, 2,962 inked px), `export_job` cross-thread cancel, `export_queue` (inline lifecycle), `probe_export` (worker line in the app log) |
| P2 name validation | **done** — separators, `.`/`..`, control characters, trailing dot/space, Windows devices, UTF-8 length, wrong path kind, sequence digit overflow; each is an inline issue naming the rule. | `export_form` §9 |
| P3 overwrite choice | **done** — Ask/Replace/KeepBoth in Advanced, remembered as `export_overwrite` (default Ask), collision preview for a file and for a numbered SET, in-window confirmation on Ask (with its own question, not the settings page's "you will be asked"), no silent rename. | `export_form` §9, `probe_overwrite` (old file byte-identical, `collide (2).mp4` real MP4), `probe_reexport` (KeepBoth preference) |
| P4 result cap line | **done** — `exportCapText` compares delivered bytes to the user cap or the destination's limit; over-cap is warning-coloured; `resultFitText` states the attempts. A sub-0.1 s clip reads "<0.1 s", not the false "0.0 s". | `export_form` §10 |
| P5 fitting progress | **done** — `CapController::kMaxAttempts` + `(step, attempt, max)` callback; the page shows "Attempt 2 of 16"; the result says "Fitted in N attempts." for a multi-attempt capped export. | `export_form` §10, `export_cap` |
| P6 exports panel | **done** — row actions reveal on hover **or keyboard focus**; "Show export log" with a folder fallback; live "Exporting … %" header from the shared queue; empty state excludes a running job. | `export_history`, `probe_export_surface` (the Advanced policy row), live scene |
| P7 catalog contract | **done** — header states the contract; `export_form` gates unique ids, image-vs-video container kind, source + ISO date on every verified row. | `export_form` |
| P8 docs | **done** — AGENTS export section, this plan, the refactor plan (§6.2 decision and M5), the behavior amendment and the implementation notes. | review |

The deliberate omission above still holds: the queue is one job at a time and the
window owns the document while it runs. The worker removes the freeze, not the
ownership; a queue that survives the window needs a document snapshot.
