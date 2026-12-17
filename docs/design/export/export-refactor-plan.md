# Export refactor plan — 2026-11-17

> **Status note (2026-12-16):** Historical refactor plan. The legacy `Exporter`/`ExportParams` surface remains deleted; the export engine is `src/ctrl/export/` under `ctrl::exporting`. For queue lifetime/worker bootstrap and product-control details see `export-product-decisions.md` §4/§7 (queue jobs and the preview render frozen in-memory clones in independent worker contexts; no snapshot files).

**Status:** execution plan for the full refactor. This supersedes the incremental "fix first, redesign
later" order in `docs/export-review-2026-11-17.md` §5. The review's findings, research and proposed
shape are unchanged; this document is the *how*.

**Implementation status (2026-11-18, second pass):** **the refactor and the
professional-grade closure are implemented; M1-M5 are done, including W10.** The
engine (W1-W7), the one-window UI (W8), the result page, the Exports panel and the
history/queue (W9) are in the tree; the legacy form, `ExportParams.h`,
`ExportViewModel`, `ExportFacts`, `DestinationPicker` and the `ctrl::Exporter`
facade are deleted. The worker thread is **built** (§6.2): `gl::Global` is
thread-local, `ExportQueue` runs each job on a worker with a context sharing the
viewport's, and progress/result cross back as queued signals. The remaining
professional-grade gaps (overwrite choice, name validation, result-vs-cap line,
fit-attempt progress, keyboard/log access in the Exports panel, the catalog
contract) are recorded and closed in
`docs/design/export/export-professional-grade-plan.md`.

Verification on the day: a clean Debug build, `scripts/run_suites.sh Debug` →
**101 targets, 0 failures**, and the export gates green: `export_output`,
`export_sink`, `export_job`, `export_audio`, `export_cap`, `export_history`,
`media_exporter_e2e` (38 checks, real GL render), `export_encoder_fallback`,
`export_form` (161 checks, every destination), `destination_picker`,
`picker_keyboard`, `form_layout`, `persist_state`, `tooltip_contract`. The GUI
probes `probe_dest`, `probe_export`, `probe_export_surface`,
`probe_export_validation`, `probe_quality`, `probe_reexport`, `probe_exportbg`,
`probe_still` are green; the probes bound to the deleted form (axes, dialog,
format, fuzzy, inputs, menu, noproject, scroll, scrub, capped) are deleted with
their coverage moved to the unit gates named above. The cancel page's GUI race is
not a probe: the engine gate `export_job` holds "cancel → no file". New source
strings are in the catalogs via the normal lupdate step.

**Deviations from the sketches below (recorded, not absorbed):**

- The namespace is `ctrl::exporting` (`export` is a C++ keyword), as M1 noted.
- The QML pages live in `src/gui/qml/` (the module's one directory, where every
  dialog scene already is); the widget-free models live in `src/gui/export/`.
  The plan's `src/gui/export/*.qml` layout would have needed a second QML import.
- `ExportRangeModel` is `ExportRangeListModel` here: the legacy view model owned a
  class of that name until it was deleted.
- `ExportPreferences.{h,cpp}` holds the window-size persistence so it can be
  tested without constructing a dialog.
- The plan's `ExportQueue` is a main-thread sequential queue; it pumps the event
  loop between frames (50 ms) so the progress page paints and Cancel lands. The
  pump is a test seam (`setPumpEvents(false)` in headless tests).
- `probe_export_cancel` is not in the tree: AT-SPI cannot reliably catch a
  progress page that can finish in under a second on tiny fixtures, and the
  contract it would assert (cancel deletes the temporary output) is gated by
  `export_job`. A deterministic GUI cancel needs a test-only slow renderer.

**Decision taken:** do the full refactor, not a patch phase. No defect is fixed in the old path if
the fix would be discarded by the replacement. The defects become acceptance criteria and are fixed
inside the components that will own them.

**Related documents:**

- `docs/export-review-2026-11-17.md` — evidence, research, proposed base/advanced shape, defect list
  (D1–D20).
- `docs/export-dialog-behavior.md` — the existing 46-item interaction contract. Still the authority
  for focus, keys, scrolling and tooltips; this plan changes the information architecture around
  those controls and says so where it does.
- `docs/export-dialog-implementation-notes.md` — the Qt/QML findings that remain useful (tooltip
  wording, focus routing, scroll behavior, the QML traps).

---

## 1. Why this order

The review's defects are not independent bugs sitting on a stable foundation. They are consequences
of the current shape:

- `MainWindow::exportProject()` chooses the artifact branch, fits, encodes and then infers success;
- `ctrl::Exporter` owns rendering, encoding, image writing, audio, naming and cancellation;
- `ExportParams.h` owns validation, `QMessageBox`es and settings;
- the QML view model owns 1492 lines of rules that duplicate and re-interpret the plan.

Fixing those in place means writing code that the refactor deletes. So the plan uses a **strangler
sequence** instead:

1. build the new engine next to the old one;
2. route the **existing** UI through the new engine, so users get the correctness fixes early;
3. replace the UI with the one-window surface;
4. delete the old engine and UI;
5. add the result/history/queue layer.

At no point is the application left without a working export path, and no correctness fix is written
twice.

**What "all planned out" means here:** every defect has a named component, milestone and gate
(§7), every new interface is described before implementation (§4), and every old file has a deletion
point (§10). Remaining product defaults are listed in §12; they are reversible design details, not
architecture.

---

## 2. Principles

1. **One planner, one job, one result.** `planExport()` remains the only place a destination becomes
   technical settings. `ExportJob` is the only place a plan becomes files. The UI reads a plan; it
   never reconstructs one.
2. **The engine knows nothing about dialogs.** No `QMessageBox`, no `QSettings`, no theme, no
   `QWidget` in `ctrl/` or `media/`. Errors are values; the UI renders them.
3. **A file is a result only after verification.** Write to a temporary path, verify it, commit it
   atomically, then report success.
4. **Cancel is a state, not an error.** Cancel deletes the temporary output and leaves the previous
   file untouched.
5. **The base surface describes the deliverable; Advanced describes the encoder.** Codec, container,
   CRF, bitrate, pixel format and muxer options never appear in the base view.
6. **Defaults are the product.** A non-technical user must be able to press Export and get a file
   that plays, has sound, has the right size and fits the destination.
7. **The destination table is data.** The UI does not grow a switch per platform.
8. **One concern per commit.** The milestones below are commit-sized slices; each lands with its
   gate.

### 2.1 End-state guarantees and anti-drift rules

The sequence is a delivery mechanism, not a design influence. The end state is defined by §3, §8,
§9 and §14 *independently of the order*. A strangler refactor produces that end state only if the
old UI stays a disposable boundary. The failure mode is not the sequence; it is adapter creep —
letting `exportParam`, the old view model, or the old modal shape define the new core because that
is the path of least resistance while both exist.

These rules are part of the plan:

**The adapter is a boundary, not a foundation.**

- C8's adapter is one translation unit from the old GUI state to `ExportSpec`. It does not define
  core types, and it is deleted with the old UI.
- No header or source in `ctrl/export/` may include or mention `exportParam`, `GeneralParams`,
  `VideoParam`, `GifParam`, `ImageParam`, `exportType` or `ExportParams.h`.
- The old QML/view model may call the adapter; the adapter may not call back into old UI concepts.
- `ExportSpec`/`OutputSpec` are written from the target design in §4, not generated from the old
  structs.

**The new UI is written to the target spec, not ported.**

- `ExportFormModel` is built from the review's base/Advanced table. It does not copy
  `ExportViewModel`'s rules.
- At C10 there is a review checkpoint: if a rule is being copied from the old view model, decide
  whether it belongs to the **plan** (a fact) or the **UI** (presentation). Do not port the
  1492-line model; extract the rules that survive into the plan and write the presentation fresh.
- The destination picker becomes a page in the new window; the old modal is deleted, not wrapped.
- The base view is tested for the *absence* of codec/format/CRF, not for the presence of every old
  control.

**The old concepts die with the old files.**

- M5's deletion gate includes a grep for `exportParam`, `ExportParams`, `exportType`, `VideoParam`,
  `GifParam`, `ImageParam`, `DestinationPicker` and `ExportViewModel` in `src/` (historical docs may
  mention them). A hit is a failure.
- `ctrl::Exporter` is deleted after `media_exporter_e2e` migrates to `ExportJob`. No permanent
  "compatibility facade".
- No temporary env switch remains in shipped code.

**Milestones are not declared done by feature parity.**

- M2's acceptance is the engine contracts plus D1–D11, not "the old dialog still works".
- M3's acceptance is the base/Advanced contract plus D12–D19, not "every old control is present".
- M5 ends with a final review against §3 and §14, not only a green suite.

**If the target is wrong, change the plan.**

- Finding a flaw in the target is expected. Silently letting the old shape fill the gap is the
  failure. Any change to the target interfaces, the base/Advanced split or the milestone order is
  recorded in this plan and in the review, not absorbed implicitly.

**The target wins over the old surface.** The old UI is a test harness during M2, not a design
input. If keeping it alive would force a compromise in the target engine or the target UI — an
extra core type, a branch in the job, a control kept in the base view — the old UI is cut over
earlier or deleted; the target requirement is not weakened to accommodate it.

**What is intentionally different from a clean-room rewrite:** the temporary adapter in M2 and the
background-rendering decision gate. Everything else — interfaces, UI, output policy, result/history,
deletion of the old engine — is the same end state a rewrite would produce.

---

## 3. Target architecture

```
┌─────────────────────────────────────────────────────────────────────┐
│ gui::ExportDialog (one window, QML pages)                           │
│  DestinationPage → SettingsPage → ResultPage                        │
│  ExportFormModel        (spec + plan summary, base/advanced)        │
│  ExportJobController    (start/cancel/progress/result)              │
│  ExportHistoryModel     (the Exports panel)                         │
└───────────────────────────────┬─────────────────────────────────────┘
                                │ ExportSpec + OutputSpec
                                ▼
┌─────────────────────────────────────────────────────────────────────┐
│ ctrl::export::ExportJob                                             │
│  ├─ ExportPlanner        (planExport + manual-as-custom target)     │
│  ├─ ExportRenderer       (GL frames; owns its context/VAO)          │
│  ├─ AudioTimeline        (source frame ↔ output frame ↔ samples)    │
│  ├─ IEncoderSink         (Video / Gif / Still / Sequence)           │
│  ├─ FrameStore           (stream / memory / disk; for caps)         │
│  ├─ CapController        (quality → scale → frames, re-encode)      │
│  ├─ OutputTransaction    (temp → verify → commit; abort)            │
│  └─ Progress + Result    (stage, frames, ETA, warnings, log)        │
└───────────────────────────────┬─────────────────────────────────────┘
                                │
                                ▼
┌─────────────────────────────────────────────────────────────────────┐
│ media::VideoEncoder / media::GifEncoder / QImage writers            │
│ media::FileVerifier (new: opens the temp file and checks it)        │
└─────────────────────────────────────────────────────────────────────┘
```

### 3.1 Kept as-is

- `assets/export/ExportTargets.txt` and `ctrl::ExportTargets` loading.
- `ctrl::planExport()` and its size/cap/codec/alpha/audio rules; extended, not replaced.
- The render details inside the current `Exporter`: FBO scaling chain, `ClippingFrame`,
  `FilterFrame`, `DestinationTexturizer`, the paged-texture demand pass, VAO ownership, background
  clear.
- `media::VideoEncoder`, `media::GifEncoder`, `media::AudioMixer` as low-level libraries; the job
  wraps them, it does not reimplement them.
- The QML design language (`Ae*` controls, theme tokens, tooltip rules).

### 3.2 Replaced

| Old | New | Deletion point |
| --- | --- | --- |
| `ctrl::Exporter` (render + encode + write + prompt + progress) | `ctrl::export::ExportJob` + `ExportRenderer` + sinks + transaction | end of M3; a thin `Exporter` facade may remain until M5 for tests |
| `MainWindow::exportProject()` (~400 lines) | `ExportJobController` + `ExportFormModel` | M3 |
| `src/ctrl/ExportParams.h` | `ctrl::export::ExportSpec`, `OutputSpec`, `ValidationIssue` | M3 |
| `src/gui/qml/DestinationPicker.qml` + `DestinationPicker` QDialog | destination page inside the new dialog; `DestinationListModel` reused | M3 |
| `src/gui/qml/ExportViewModel.cpp` (1492 lines) | `ExportFormModel` (spec + plan-driven state) | M3 |
| `src/gui/qml/ExportDialog.qml` (892 lines) | new pages + form model | M3 |
| `src/gui/ExportFacts.cpp` | `ExportSummary` (plain-language rows) | M3 |

### 3.3 New files (proposed)

```
src/ctrl/export/
  ExportSpec.h              spec, output policy, overwrite policy
  ExportResult.h            status, files, bytes, duration, warnings, log
  ExportError.h             typed error + user message + detail
  ExportProgress.h          stage, frames, ETA
  ExportJob.h/.cpp          lifecycle and orchestration
  ExportRenderer.h/.cpp     renders frames; extracted from Exporter
  AudioTimeline.h/.cpp      source ↔ output ↔ sample mapping
  OutputTransaction.h/.cpp  temp path/dir, commit, abort, collision policy
  EncoderSink.h             interface
  VideoSink.h/.cpp
  GifSink.h/.cpp
  StillSink.h/.cpp
  SequenceSink.h/.cpp
  FrameStore.h/.cpp         stream/memory/disk
  CapController.h/.cpp      fit-to-cap, reusing the existing policy
  ExportVerifier.h/.cpp     structural verification of the temp artifact
src/media/
  FileVerifier.h/.cpp       libav/image-file inspection (no Qt widgets)
src/gui/export/
  ExportDialog.qml          shell with pages
  DestinationPage.qml
  SettingsPage.qml
  ResultPage.qml
  ExportFormModel.h/.cpp
  ExportJobController.h/.cpp
  ExportHistoryModel.h/.cpp
  DestinationListModel.h/.cpp
```

Names may change during implementation; the boundaries should not.

---

## 4. Contracts

The following are the interfaces the milestones are built against. They are sketches, not final
signatures; the important part is what each component owns.

### 4.1 Specs

```cpp
enum class OverwritePolicy { Ask, Replace, KeepBoth };
enum class CapturePolicy { Stream, Memory, Disk };
enum class ArtifactKind { Video, Still, Sequence }; // already exists in ctrl

struct OutputSpec {
    QString path;              // file for video/still, directory for sequence
    QString imageStem;         // sequence prefix, defaults to the project name
    OverwritePolicy overwrite = OverwritePolicy::KeepBoth;
    bool verify = true;
    int startNumber = 1;
    int digits = 4;
    CapturePolicy capture = CapturePolicy::Stream;
};

// A destination mode and a manual mode both end here.
struct ExportSpec {
    // Destination mode:
    ctrl::ExportTarget target;   // empty id = manual
    // Manual mode (only read when target.id is empty):
    QString manualContainer;
    QString manualCodec;
    // Both:
    ctrl::ExportRequest request;
    QualityBucket quality = QualityBucket::Balanced;
    OutputSpec output;
    bool mute = false;           // false = include sound when present and permitted
};
```

Manual mode is unified by constructing a synthetic `ExportTarget` ("custom") from the manual
container/codec and the request's capabilities. `planExport()` then handles both modes; the job has
one path. If a manual combination cannot be planned, the planner returns a normal error.

`ExportRequest::outputPath` and `imageStem` move out of `ExportRequest` into `OutputSpec`; the
planner no longer writes output paths into the plan's config. This removes the current duplicate
representation (a request field and a sink field that can disagree) and lets the transaction own
naming.

### 4.2 Result and progress

```cpp
enum class ExportStatus { Ok, Canceled, Failed };

struct ExportFile {
    QString path;
    qint64 bytes = 0;
    int frames = 0;
};

struct ExportResult {
    ExportStatus status = ExportStatus::Failed;
    QList<ExportFile> files;      // one for video/still, one per sequence frame (or one directory)
    double durationSeconds = 0;
    QStringList warnings;
    ExportError error;            // empty when Ok/Canceled
    int attempts = 0;             // fit re-encodes
    QString logPath;              // where the technical log lives
};

enum class ValidationSeverity { Info, Warning, Error };

struct ValidationIssue {
    QString fieldId;              // “output.path”, “size.width”, “audio” — the control to mark
    QString message;              // one sentence, user-facing
    QString detail;               // optional: what to do, or the technical reason
    ValidationSeverity severity = ValidationSeverity::Error;
};

enum class ExportStage { Preparing, Rendering, Encoding, Fitting, Finalizing, Done, Canceled, Failed };

struct ExportProgress {
    ExportStage stage = ExportStage::Preparing;
    int framesDone = 0;
    int framesTotal = 0;
    int attempt = 0;
    int attempts = 0;
    qint64 elapsedMs = 0;
    qint64 etaMs = -1;            // -1 = unknown
};
```

### 4.3 Renderer

```cpp
class IExportRenderer {
public:
    virtual ~IExportRenderer() = default;
    virtual bool begin(const ctrl::ExportPlan&, core::Project&, ExportError*) = 0;
    // Render output frame `aOutputFrame` (0-based, after the selection flattening)
    // at the plan's renderSize, with the plan's background.
    virtual bool render(int aOutputFrame, QImage* aImage, ExportError*) = 0;
    virtual int frameCount() const = 0;
    virtual void end() = 0;
};
```

`ExportRenderer` is the extraction of `Exporter::start/update/updateTime/exportImage` minus the
encoder. It owns the GL resources and restores the previous VAO binding. It can be driven headless
(the existing `media_exporter_e2e` harness already shows how).

### 4.4 Sinks

```cpp
struct SinkConfig {
    ctrl::ExportPlan plan;
    OutputSpec output;
    QString tempPath;             // from OutputTransaction
};

class IEncoderSink {
public:
    virtual ~IEncoderSink() = default;
    virtual bool open(const SinkConfig&, ExportError*) = 0;
    virtual bool write(const QImage&, ExportError*) = 0;
    // Video only: the mixed audio arrives after the frames, not at open(), so a
    // cancelled job never holds a full soundtrack. Default: no audio.
    virtual bool setAudio(const QVector<float>&, int channels, int sampleRate,
                          ExportError*) { return true; }
    virtual bool finish(ExportResult&, ExportError*) = 0;
    virtual void abort() = 0;
};
```

- `VideoSink`: wraps `media::VideoEncoder`, sets audio **only after** rendering (or before close),
  checks `setAudio()`'s result, closes and reports a real error.
- `GifSink`: accumulates frames and encodes with `maxColours` and `loop` from the plan/request; the
  memory bound is checked before accumulation.
- `StillSink`: one `QImage::save()`; checks the return value.
- `SequenceSink`: writes numbered images into the transaction's temp directory; checks every
  `save()`; counts; exposes the naming policy.
- No sink prompts for overwrite; the transaction and the UI have already resolved the policy.

### 4.5 Output transaction

```cpp
class OutputTransaction {
public:
    explicit OutputTransaction(const OutputSpec& final);
    QString tempPath() const;              // file, or temp directory for a sequence
    bool commit(const QVector<QString>& produced, QString* error); // rename/merge
    void abort();                          // delete temp, leave final untouched
};
```

Rules:

- The temp path/directory is **in the destination directory** (atomic rename on the same
  filesystem).
- `commit` verifies before rename (`ExportVerifier`).
- `abort` runs on cancel and on every failure.
- For a sequence, the temp directory is committed by moving the new files into the final directory
  under the resolved collision policy; stale files from a previous export are removed or the commit
  is refused with a message naming them.
- The final path's extension is the artifact's; a typed extension is reconciled before the
  transaction is created.

### 4.6 Audio timeline

```cpp
class AudioTimeline {
public:
    // The selection's ranges, project fps, output fps and output frame count.
    int sourceFrameAt(int aOutputFrame) const;
    int outputFrameCount() const;
    // One interleaved float buffer for the whole export, at the target rate/channels.
    bool mix(const QVector<media::AudioMixer::Track>&, int sampleRate, int channels,
             QVector<float>* out, ExportError*) const;
};
```

- The mapping is piecewise over the selection: output frames are the selected frames packed
  back-to-back; a gapped selection has no holding frames.
- A track is placed in **project time** and clipped into the output window; a track that starts
  before the window is mixed from the window's start, not dropped.
- Audio duration is derived from the same output frame count as the video, so fps conversion cannot
  desynchronise them.
- Mixing happens once per export, not once per range. The current per-range concatenation is
  replaced by the mapping.

### 4.7 Job

```cpp
class ExportJob : public QObject {
    Q_OBJECT
public:
    ExportJob(core::Project&, ExportSpec, QObject* parent = nullptr);
    const ctrl::ExportPlan& plan() const;
    void start();         // synchronous in M2; queued/worker later
    void cancel();
    ExportResult result() const;
signals:
    void progressChanged(const ExportProgress&);
    void finished(const ExportResult&);
};
```

The job's loop:

```
plan → choose sink → transaction
  → begin renderer
  → for each output frame:
       render
       if capture: store
       else: sink.write
       progress + cancel check
  → if cap: CapController re-encodes from the store
  → audio mix (if enabled) → sink.finish
  → verifier → transaction.commit
  → result
```

Any failure or cancel calls `sink.abort()` and `transaction.abort()`, then reports.

### 4.8 Cap controller

`CapController` is the extraction of `exportWithFit()` into a reusable stage:

- input: plan, frame store, a sink factory, the cap, cancellation. A cap forces the job to use a
  captured store (`Memory`, or `Disk` above a threshold); the streaming path has nothing to
  re-encode from;
- degradation order from the destination data (quality → scale → frames);
- each attempt uses the same sink and transaction (new temp file per attempt, old attempt removed);
- emits `ExportProgress` with the attempt count;
- returns the accepted attempt's result; a refusal says which cap could not be met.

The existing `exportWithFit()` tests become `CapController` tests; the old function is deleted with
the old engine.

---

## 5. Workstreams

Each workstream is a set of commits. Dependencies are stated; a workstream does not start before its
dependencies are merged.

### W1 — Renderer extraction

- Extract `Exporter`'s GL render path into `ExportRenderer` with the same output.
- Keep `Exporter::execute` working; it may delegate to the renderer internally.
- Own the VAO and restore the binding exactly as the current code does.
- Do not touch encoders, audio or file naming.

**Gate:** `media_exporter_e2e` renders the same frames through the extracted renderer (pixel-identical
to the old path for the same project), and `render_probe` still works.

### W2 — Sinks

- Move the four artifact writers into `VideoSink`, `GifSink`, `StillSink`, `SequenceSink`.
- `write` returns a status; a write error is not end-of-stream.
- `StillSink`/`SequenceSink` check `QImage::save`.
- `GifSink` takes `maxColours` and `loop`.
- `VideoSink` checks `setAudio`.
- No sink writes to the final path; it writes to the transaction's temp path.

**Gate:** a new `export_sink` test drives each sink with a fake file, including a failing save and a
failing write; `media_video_encoder` and `media_exporter_e2e` still pass.

### W3 — Output transaction and naming

- `OutputTransaction` with temp path/dir, commit, abort, verification hook, collision policy.
- Extension reconciliation.
- Sequence set policy: stale files, `KeepBoth`, `Replace`.
- `ExportVerifier` + `media::FileVerifier`.

**Gate:** `export_output` test covers: commit/abort, extension mismatch, `KeepBoth` naming, sequence
stale tail, verification failure; a killed job leaves only the temp (or nothing) and never the final
name.

### W4 — Job, progress, result

- `ExportJob` with stages, frame loop, cancel, result.
- `FrameStore` (stream/memory initially; disk added for caps).
- Connect the sink + renderer + transaction.
- No UI; the old `Exporter` remains as a facade for the existing app/tests until W7.

**Gate:** `export_job` unit test with a fake renderer and sink: success, cancel, write failure, verify
failure, result fields; `media_exporter_e2e` can switch to the job behind a compile-time/test flag.

### W5 — Audio timeline

- `AudioTimeline` mapping, one mix per export, range clipping, fps consistency.
- `VideoSink` accepts the mixed audio and surfaces `setAudio` failure.
- Decode failures become result warnings, not silent drops.

**Gate:** `export_audio` test: track starting before range; range 100–200; multi-range; 24→30 and
30→24 fps; corrupt track; disabled track; duration equal to video within a sample.

### W6 — Cap controller

- Extract `exportWithFit` into `CapController`; keep the degradation policy and data.
- Use `FrameStore`; memory/disk policy.
- Remove the old fit path when the job owns it.

**Gate:** the existing fit tests (`media_export_target`, `media_exporter_e2e` capped scenarios) run
through `CapController`; a new test covers a refusal at the limit and a cancelled fit.

### W7 — Engine cutover (old UI → new job)

- `MainWindow::exportProject` becomes an adapter: build `ExportSpec` from the current form values,
  start an `ExportJob`, report the result. No artifact branching in MainWindow.
- Artifact routing uses `plan.artifact`, not `exportType`.
- The old dialog still works; users get the engine fixes immediately.
- Fix the engine-level defects here, in the new components, not in the old path: D1–D6, D8–D11.
  D7's default/UI half lands with W5 (default) and W8 (base control); the spec-side default is W5's.
- Keep the old `Exporter` only if a test still needs it; otherwise delete after the suite is
  migrated.

**Gate:** the whole existing suite plus `media_exporter_e2e`; `probe_still`, `probe_capped`,
`probe_export` updated only where their expected behavior changes (sequence quick export now
numbered PNGs; audio included when present; cancel leaves no file).

### W8 — One-window UI

- New `ExportDialog` shell + pages; `DestinationListModel` extracted from the picker; `ExportFormModel`
  replaces `ExportViewModel`.
- Base/advanced split per the review §4.2; no codec/format/CRF in the base view.
- `Custom format` row; manual technical controls under Advanced.
- Inline validation with field ids; no modal error wall.
- Facts become a plain-language summary; numerus counts.
- Name/location/Browse on the page; no final OS save dialog.
- `ExportJobController` starts/cancels; result page.

**Gate:** new GUI probes:
`probe_export_surface` (base has no Codec/Format/CRF; Advanced has them; Custom row exists),
`probe_export_flow` (destination → settings → export → result), `probe_export_result`
(show in folder / export again), plus `form_layout` and `picker_keyboard` migrated to the new scene.
`export_form` and `destination_picker` are rewritten or deleted with the old model.

### W9 — Result, history, progress surface

- Non-modal progress (job row or panel) with stage/frame/ETA; cancel.
- Result page/card: file, size, duration, destination compatibility, Show in folder, Play, Export
  again, Done.
- `ExportHistoryModel` persisted (JSON under `QStandardPaths::AppDataLocation`, capped at 50
  entries; records the path, size, duration, destination, status and time; the model never deletes
  the files), an **Exports** panel/dock.
- Sequential `ExportQueue` on the main thread; running one job at a time, list/add/remove/retry.
- Technical log per job under the same app-data directory, referenced by the result’s “Show
  details”.

**Gate:** `export_history` unit; a GUI probe that cancels mid-render and asserts no file, completes
and asserts the result row, and re-runs from history.

### W10 — Background/queue spike (decision gate)

- Spike: can `ExportRenderer` run on a worker with an offscreen `QOpenGLContext` and a per-context
  `gl::Global`? This is the genuine risk. Do it before promising background execution.
- If yes: `ExportJob` runs on the worker; progress via queued signals.
- If no: keep the sequential queue on the main thread; the job model still provides non-modal
  progress and history. Record the measurement and the decision.

**Gate:** a measurement note (context creation, texture/FBO behavior, one full export, UI
responsiveness); either a working background job or a recorded "deferred" decision.

### W11 — Legacy removal and docs

- Delete `ExportParams.h`, `exportProject`, the old `DestinationPicker`/`ExportDialog`/
  `ExportViewModel`, dead facts/helpers.
- Migrate `media_exporter_e2e` and the remaining `Exporter` tests to `ExportJob`; then delete the
  `Exporter` facade.
- Update `CMakeLists.txt` source lists and `tests/CMakeLists.txt` probes (the suite is ctest).
- Update `AGENTS.md` (export section), `docs/export-dialog-behavior.md` (information architecture),
  and the review's status.
- Remove temporary compatibility shims.

**Gate:** a clean build; the full suite; no references to deleted symbols; i18n gates green.

---

## 6. Milestones

| Milestone | Workstreams | Exit criterion | Status |
| --- | --- | --- | --- |
| **M1 — Foundations** | W1, W2, W3, W4 | The new components compile and pass their unit tests; the old app is unchanged. | **done** (`export_output`, `export_sink`, `export_job`; `media_exporter_e2e` byte-identical through the renderer) |
| **M2 — Engine cutover** | W5, W6, W7 | The old UI runs through `ExportJob`; D1–D11 are fixed in the new engine; the suite is green. | **done** (`export_audio`, `export_cap`; `MainWindow::exportProject` is an adapter; D1–D11 green) |
| **M3 — UI cutover** | W8 | The app opens the one-window exporter; D12–D19 are fixed; old UI files are unreferenced. | **done** (destination page, base/Advanced settings, inline validation, result page) |
| **M4 — Result and history** | W9 | Progress page, result page, Exports panel, persisted history, sequential queue. | **done** (progress is a page of the window, not a modal; `export_history` green) |
| **M5 — Background and cleanup** | W10, W11 | Background decision recorded (built or deferred); old code deleted; docs updated. | **done**: W10 **built** (§6.2); legacy deleted; docs updated |

M1 and M2 can be developed in parallel only where the interfaces are frozen; W1/W2/W3 are
independent of W4's orchestration. W8 starts only after W7, because it must run the same job model
the old UI already uses. W9 starts after W8's result stub exists.

### 6.1 Commit-sized slices

The first sequence, in order; each slice lands with its gate and leaves the tree working.

| # | Slice | Depends on | Gate | Status |
| --- | --- | --- | --- | --- |
| C1 | `ExportSpec`/`ExportResult`/`ExportError`/`ExportProgress` headers + `ExportPlanner` wrapper (no behavior change) | — | compiles; plan equality test | done (`ctrl::exporting`, `src/ctrl/export/ExportTypes.h`) |
| C2 | `OutputTransaction` + `media::FileVerifier` | C1 | `export_output` | done |
| C3 | `ExportRenderer` extraction from `Exporter`, old path delegates | C1 | `media_exporter_e2e` pixel-identical | done |
| C4 | `VideoSink`/`GifSink`/`StillSink`/`SequenceSink` | C1, C2 | `export_sink` | done |
| C5 | `ExportJob` skeleton (synchronous) + `FrameStore` stream/memory | C2–C4 | `export_job` | done |
| C6 | `AudioTimeline` + `VideoSink::setAudio` | C4, C5 | `export_audio` | done |
| C7 | `CapController` + disk `FrameStore` | C5 | `export_cap`, e2e capped | done (`media_export_target`'s fit suite runs through the sinks) |
| C8 | `MainWindow` adapter → `ExportJob`; D1–D11 fixed | C5–C7 | M2 acceptance | done |
| C9 | `DestinationListModel` + destination page in isolation | C8 | picker tests migrated | done (`destination_picker`, `picker_keyboard`) |
| C10 | `ExportFormModel` + settings page base/Advanced; Custom format | C9 | `probe_export_surface` | done (`export_form`, `form_layout`) |
| C11 | Inline validation; delete modal validation | C10 | `probe_export_validation` | done |
| C12 | Result page + `ExportJobController`; old dialog deleted | C10, C11 | `probe_export` (result page) | done |
| C13 | History model + Exports panel + sequential queue | C12 | `export_history`, probes | done |
| C14 | GL-thread spike; background decision | C13 | measurement note | done (§6.2: feasible, deferred) |
| C15 | Delete legacy; update docs/tests/probes | C12–C14 | full suite, i18n | done |

The C-sequence is the plan of record; a slice may be split if its gate needs it, but slices are not
reordered without updating the defect traceability table.

### 6.2 W10 measurement — worker-thread rendering (2026-11-18)

Spike (throwaway, not committed): a main thread with the viewport's
`QOpenGLWidget` context, and a `std::thread` that creates its own
`QOpenGLContext` with `setShareContext(viewport)` **on the worker** (Qt aborts
"Cannot make QOpenGLContext current in a different thread" for a context created
elsewhere), an `QOffscreenSurface` on the worker, and `ExportRenderer` rendering
one 96x64 frame of `tests/fixtures/e2e_stage.png`.

Measured on this machine (Xvfb, radeonsi):

- shared context created on the worker, `shareContext() == viewport`: yes;
- `makeCurrent` on the worker: yes;
- the project's resources were visible through the share (no re-upload);
- `ExportRenderer::begin` + one frame: **true, 2,962 inked pixels, 109 ms**;
- **the blocker is `gl::Global`**: `setContext` asserts a single process-wide
  registration, so the worker's `setContext` aborts unless the GUI has called
  `clearContext()/clearFunctions()` first (the spike did, and then rendered).
  Restoring the GUI registration after the worker would be required, and
  `gl::Global` would have to become `thread_local` so the viewport's paint and the
  worker's render cannot see each other's pointers.

**Decision: BUILT (2026-11-18, second pass).** The blockers the spike named were
closed rather than deferred:

- `gl::Global`'s registration is `thread_local` (`src/gl/Global.cpp`). The
  viewport's pointer and the worker's cannot meet.
- `ExportQueue::startWorker` creates the context **on the worker**, sharing the
  viewport's, and an `QOffscreenSurface`; the context and the `gl::Global`
  registration are destroyed with the thread. `AE_EXPORT_THREAD=0`, or a missing
  share context, runs the same job inline (the blocking path, for headless and as
  an escape hatch); a worker whose context fails also falls back to it.
- The document-access audit is the window's safety argument, not an assumption:
  the export window is modal, `MainWindow::openExportDialog` holds the viewport's
  rendering write lock for its whole lifetime, and autosave is stopped for the
  same duration. The user cannot edit the document and the viewport cannot paint.
- Cancel is a `shared_ptr<atomic<bool>>` written by the GUI and polled by the job
  between frames (and inside a fit attempt's encode loop); closing the window
  cancels and waits, and the queue's destructor waits for the thread.
- Progress and the result are **queued signals**; the old 50 ms
  `processEvents` pump and its `setPumpEvents` seam are gone.

Gate: `media_exporter_e2e` §14 runs a real project export through `ExportQueue`,
asserts `usedWorker()`, the result's arrival on the GUI thread, the file's size
and 2,962 inked pixels; `export_job` cancels through the shared flag from another
thread. `probe_export` and `probe_overwrite` drive the live window.

---

## 7. Defect traceability

Every finding from `docs/export-review-2026-11-17.md` §2 has a home. "Gate" is the test that proves
the fix and prevents regression.

| Defect | Owner | Milestone | Gate | Status |
| --- | --- | --- | --- | --- |
| D1 quick export writes MP4 into `.png` | W7 artifact routing | M2 | `probe_export_sequence`: quick ugoira export yields `stem0001.png…` and `file` says PNG. | **fixed structurally** (no artifact branch; `MainWindow` routes on `plan.artifact`). The named GUI probe is part of M3. |
| D2 write failure reported as success | W2 + W4 result | M2 | `export_job` fake sink: write fails → `Failed`, temp removed. | **fixed**, green in `export_job` |
| D3 image save ignored / sequence success by directory | W2 + W3 verify + W7 success test | M2 | `export_sink` failing save; `export_output` verifies file count; e2e read-only dir. | **fixed**, green in `export_sink` and `export_output` |
| D4 cancel leaves a file / full audio | W3 abort + W4 cancel + W5 audio | M2 | `export_job` cancel deletes temp; `media_exporter_e2e` cancel scenario; no final file. | **fixed**, green in `export_job` (cancel → no final file, sink aborted) |
| D5 track starting before the range is dropped | W5 AudioTimeline | M2 | `export_audio` range 100–200 with a track at 0: audible at 100. | **fixed**, green in `export_audio` and `media_audio_mixer` |
| D6 audio duration wrong on fps change | W5 AudioTimeline | M2 | `export_audio` 24→30 / 30→24: audio and video duration equal. | **fixed**, green in `export_audio`; `applyCaps` uses `sourceFps` too |
| D7 audio off by default / quick silent | W5 default + W8 UI | M2/M3 | `export_audio` spec default includes sound; `probe_export` quick path has audio. | **engine default fixed** (`ExportSpec::mute=false`; `GeneralParams` and the form's default now ON). The one-window UI control lands with M3. |
| D8 GIF quality inert | W2 GifSink + W6 quality | M2 | `export_gif` Smaller vs Best differ; fit keeps palette axis. | **fixed in the plan and the sink** (`planExport` applies the intent to the `palette` knob; `GifSink` reads it). The dedicated `export_gif` target was folded into `export_sink`/`export_cap`; the palette axis is still covered by `media_export_target`'s capped-GIF cases. |
| D9 sequence overwrite once / stale tail | W3 Sequence transaction | M2 | `export_output` sequence set policy; stale files handled. | **fixed**, green in `export_output` (Replace removes the tail, KeepBoth moves the set) |
| D10 extension mismatch | W3 transaction | M2 | `export_output` `foo.mov` for MP4 → `foo.mp4` (or refusal). | **fixed**, green in `export_output` |
| D11 `setAudio` ignored | W2 VideoSink | M2 | `export_sink` rate mismatch → `Failed`/warning, not silent. | **fixed**, green in `export_sink` |
| D12 ignore-warnings key mismatch | W8 validation | M3 | `export_form`/`validation` test: preference affects warnings or preference removed. |
| D13 inverted bitrate warning | W8 validation | M3 | `export_form` warning text for a high bitrate. |
| D14 Quality shown where inert | W8 form model | M3 | `export_form`: APNG/ProRes hide Quality; GIF shows it only where it acts. |
| D15 manual codec on base | W8 base/advanced | M3 | `probe_export_surface`: base has no Format/Codec; Custom puts them in Advanced. |
| D16 facts repeat/leak codec | W8 summary | M3 | `probe_export_surface`/`export_form`: base summary says “MP4 video”, no “H.264”, no duplicate fps. |
| D17 counts not numerus | W8 summary | M3 | `export_form` “1 frame”, “1 file”; i18n gate. |
| D18 validation modal | W8 inline validation | M3 | `probe_export_validation`: error appears inline with the field; no modal for a correctable field. |
| D19 raw numeric quality for PNG | W8 form model | M3 | `export_form`: PNG sequence has no meaningless quality field; JPEG does. |
| D20 `ExportParams.h` UI in `ctrl` | W11 deletion | M5 | grep/build: no `QWidget`/`QMessageBox`/`QSettings` in `ctrl/export`; file gone. |

Two defects are intentionally **not** fixed in M2 because their code is deleted in M3: D12/D13 live
in `ExportParams.h`, D14–D19 in the old QML view model. They are fixed in the new components, once.

---

## 8. UI specification summary

The full rationale is in the review §4.2; this is the contract the implementation is built to.

### 8.1 Base view

| Row | Control | Notes |
| --- | --- | --- |
| Destination | logo + name + Change | opens the destination page; “Custom format” is a row there |
| File | name + folder + Browse | default: project name + artifact extension; remembered folder |
| Size | preset dropdown + resulting pixels | presets: Project size, 1080p, 720p, Square; exact destinations state their size instead |
| Quality | Recommended / Smaller file / Best quality | Lossless only where the codec/row supports it or under Advanced |
| Background | transparent toggle | only where alpha is possible; label “Transparent background” |
| Sound | “Include sound” | default on when the project has exportable tracks and the destination permits; hidden otherwise |
| Summary | “3.0 s · 72 frames · WebM video · 182 KB estimated” | no codec, no duplicate fps; count uses numerus |
| Action | Export | Cancel beside it |

### 8.2 Advanced

- Format/container; codec; codec tag; muxer options.
- CRF/quality/bitrate; GIF palette size; lossless.
- Exact fps; exact width × height; aspect lock; the destination's size rule.
- Exact frame ranges; sequence start number and digits; loop.
- Audio codec/bitrate; per-track export switches.
- Colour space (placeholder until a colour pipeline exists).
- “Show details” for the plan notes/provenance, not a second copy of the controls.

### 8.3 States

```
Destination page ──Continue──▶ Settings page ──Export──▶ Progress ──▶ Result
       ▲                            │                                    │
       └──────── Change ────────────┘                                    │
                                                                         ▼
                                              Show in folder / Play / Export again / Done
```

- The settings page validates on edit and on Export; issues are inline and named.
- `Export` is disabled only when the spec is invalid, with the first issue beside the button.
- Cancel during export deletes the temp and returns to the settings page with the spec intact.
- Failure returns to the settings page with the error and a “Show details” log; no file is claimed.
- The result page stays until Done; the Exports panel retains the record.
- **Quick export** is the same `ExportJob` with the remembered `ExportSpec`: it skips the settings
  page and opens the progress/result directly. It never has a second artifact branch, which is what
  made a sequence destination write an MP4 into a `.png` (D1).

### 8.4 Destination page

- Search field first; typing filters.
- “Most used” group from `popular` data (a new attribute or a small data block), then all groups.
- “Custom format (advanced)” as the last row, always visible without a query.
- Keyboard behavior from `docs/export-dialog-behavior.md` B/C is preserved; the page reuses the
  existing `DestinationPicker` model logic and its tests.
- No row displays a codec name in the list; the facts panel on the settings page states the
  destination's limits in plain language.

---

## 9. Output policy

This is the contract W2/W3/W5 implement.

### 9.1 Naming and extension

- The artifact owns the extension. The name field shows it and validates it.
- A typed foreign extension is either corrected (with a one-line notice) or refused; it is never
  silently written as another format.
- Defaults: video/still = project base name; sequence = project base name + `/` + project base name +
  `0001.ext` in the chosen directory.
- Advanced: sequence start number and digit count; source-frame numbering opt-in.

### 9.2 Collision

- `Ask` is resolved by the UI before start: it checks the final path(s) and offers Replace / Keep
  both / Cancel.
- `KeepBoth` appends ` (2)`, ` (3)`…; for a sequence, the whole set gets one suffix.
- `Replace` writes the temp file/dir and replaces only after verification; the old file remains
  until commit.
- Stale sequence files: the commit removes files matching the new stem that are not part of the new
  set, or refuses with a list. The default is remove, stated in the result.

### 9.3 Atomicity and verification

- Temp in the destination directory; `commit` is a rename/merge; `abort` deletes.
- Verify:
  - video: libav can open it; expected stream types/count; dimensions; duration within one frame;
    audio present iff the plan says so; alpha side data iff the plan says so (where measurable);
  - still: the image loads at the expected size and format;
  - sequence: every expected file exists, loads, and has the same size/format; count equals output
    frames.
- A verify failure is a `Failed` result with the reason; the temp is deleted.
- On cancel or failure, the previous final file is untouched.

### 9.4 Audio

- Default: include sound when the project has exportable tracks and the destination permits.
- `mute` is the only user restriction; there is no separate "exportWithAudio" default that can
  contradict the plan.
- The mixer is given the output frame count and the mapping; one mix per export.
- A decode failure is a warning naming the track; the export continues (unless every track fails,
  in which case it is a warning too, with "no audible track").
- A rate/channel mismatch is a failure, not a silent drop.

### 9.5 Progress

- Stages: Preparing (plan/GL), Rendering (n/N), Encoding, Fitting (attempt a/b), Finalizing
  (verify/commit), Done.
- ETA from elapsed time × remaining work; unknown while Preparing/Fitting; never a fabricated
  percentage.
- Cancel is checked between frames and between fit attempts; not inside a codec call.

---

## 10. Migration and cleanup

### 10.1 Compatibility during the refactor

- The new engine lives beside the old one. `ctrl::Exporter` may stay as a facade until the old tests
  and the old UI are migrated.
- W7 routes the old UI through the job. No user-visible feature is removed before the new UI
  replaces it.
- No long-lived feature flag in shipped code. If an A/B switch is needed during development, it is
  an env var (`AE_EXPORT_ENGINE=old|new`) removed in M5.
- The old QML can stay until M3; the new QML pages are built and tested in isolation before the
  dialog is switched.

### 10.2 Deletion order

1. W7: delete `MainWindow::exportProject`'s branch logic; keep the function as a thin adapter until
   M3.
2. W8: delete the old `ExportDialog`/`DestinationPicker` QML, `ExportViewModel`, `ExportFacts`; move
   still-useful tests to the new scene.
3. W11: delete `ExportParams.h`, the `Exporter` facade (if no test needs it), dead helpers and old
   probes; update CMake/tests/scripts.

### 10.3 Documentation

- Update `AGENTS.md`'s export section (the current notes describe the old shape).
- Update `docs/export-dialog-behavior.md` for the information architecture: the destination page,
  base/advanced, Custom format, result page. Keep the interaction lines that still apply.
- Update `docs/export-review-2026-11-17.md` status: each D# marked fixed with its gate, or a note
  explaining a change.
- Keep this plan's milestone table current as work lands.

---

## 11. Testing and gates

### 11.1 Unit / headless

| Target | Covers | Status |
| --- | --- | --- |
| `export_job` | success, cancel, write failure, verify failure, result fields, progress/ETA | **landed** |
| `export_sink` | each sink, failing save, failing encoder write, `setAudio` mismatch | **landed** (the GIF's palette axis is covered here and in `media_export_target`; a dedicated `export_gif` target was folded in) |
| `export_output` | transaction commit/abort, extension, KeepBoth, sequence stale, verification | **landed** |
| `export_audio` | mapping, range clipping, multi-range, fps change, corrupt track, mute | **landed** (mute is the job's `spec.mute`; the mix side is covered) |
| `export_gif` | palette/quality, loop | folded into `export_sink`/`export_cap`/`media_export_target` |
| `export_cap` | quality→scale→frames, refusal, cancel | **landed** |
| `export_history` | records, persistence, cap, transcript | **landed** |
| `media_export_target` | existing plan contract (kept, extended) | **green**, now runs through `CapController` + the sinks |
| `media_exporter_e2e` | real project, GL render, video/GIF/sequence/still, alpha, audio, cancel, caps | **green** (38 checks; the caps own gate is `export_cap` + `media_export_target`) |
| `export_encoder_fallback` | hardware→software fallback (kept) | **green** |

### 11.2 GUI probes

| Probe | Asserts |
| --- | --- |
| `probe_export_surface` | base has no Format/Codec/CRF; Advanced has them; Custom row |
| `probe_export_flow` | destination → settings → export → result, all in one window |
| `probe_export_result` | file name/size/duration, Show in folder, Export again |
| `probe_export_cancel` | cancel mid-render leaves no final file; settings intact |
| `probe_export_sequence` | quick pixiv ugoira yields numbered PNGs, no MP4-in-.png |
| `probe_export_audio` | project with a track: default export has sound; range 100–200 keeps it |
| `probe_export_validation` | a correctable field error is inline, not a modal wall |

These are the **M3/M4** gates. `probe_dest`, `probe_export` (which covers the
result page), `probe_export_surface`, `probe_export_validation`, `probe_quality`,
`probe_reexport`, `probe_exportbg`, `probe_still` are in the tree and green.
`probe_export_sequence` is covered by `probe_exportbg` (a numbered PNG set) and
`probe_export_cancel` is deliberately absent: AT-SPI cannot reliably catch a
progress page that can finish in under a second on tiny fixtures, and the
contract it would assert is gated by `export_job` (cancel → no file). The
engine-level behaviour the plan's probe list names is covered by the unit gates
above. The probes bound to the deleted form (axes, dialog, format, fuzzy, inputs,
menu, noproject, scroll, scrub, capped) are deleted with it; their coverage moved
to `export_form`, `form_layout`, `scrub_escape`, `tooltip_contract`,
`export_cap`/`media_export_target`.

A probe-specific trap found while re-recording: **the header menu popups are
`Popup.Window` scenes and are not in the accessibility tree** (measured
2026-11-18; `AE_UI_ANY=1` does not show them either). `scripts/gui/_lib.sh`'s
`export_menu_entry` drives them with the keyboard (File → Down… → Return) and
every probe asserts its destination page opened afterwards.

Existing probes are migrated or deleted with the old UI. `run_probes.sh` globs, so adding a probe is
enough; a C++ gate is registered by declaring it with `ae_test_binary(<class> ...)` in
`tests/CMakeLists.txt`, which is what ctest runs.

### 11.3 i18n

- All new strings go through `tr()`/`qsTr()` in a translatable context.
- `ninja -C build 'src/gui/update_translations:Debug'`, then `lrelease`.
- The `unfinished=0`, `check_tr_contexts.py` and `gen_export_targets_i18n.py --check` gates must
  stay green; new source strings are expected debt until translated, as with any feature.

### 11.4 Acceptance per milestone

| Milestone | Acceptance |
| --- | --- |
| M1 | New tests green; old suites unchanged |
| M2 | D1–D11 green; old UI probes still pass with updated expectations; `media_exporter_e2e` green |
| M3 | D12–D19 green; new surface probes; old UI files unreferenced |
| M4 | result/history/cancel probes; sequential queue test |
| M5 | background decision recorded; legacy deleted; full suite green |

---

## 12. Defaults and assumptions

These are the decisions I will take unless the user objects; they are design details, not
architecture.

1. **Keep the destination table** and `planExport()`. Add a `popular` data attribute for the
   “Most used” group; do not remove rows.
2. **Custom format is a first-class row** at the end of the destination page, not a hidden
   empty-search fallback. Its technical controls are in Advanced.
3. **Cancel deletes the partial output.** No “keep partial” option in the base; if requested later,
   it goes in Advanced.
4. **`KeepBoth` is the default collision policy** for a non-technical audience; `Replace` is
   available in Advanced/the confirmation.
5. **Audio is on by default** when the project has exportable tracks and the destination permits it;
   the base control is “Include sound”.
6. **Sequence numbering defaults to 0001, four digits**, at the typed stem; start/digits are
   Advanced.
7. **The destination page shows “Most used” first**, then all groups; the full list stays
   searchable.
8. **Background execution is a decision gate, not a promise.** The job model and non-modal progress
   land regardless; true worker rendering depends on the GL spike.
9. **No colour management in this refactor** unless the spike shows it is cheap; the Advanced
   section reserves the row.
10. **The existing interaction contract survives** where it describes keys, focus, scrolling,
    tooltips and the picker; only the information architecture changes.

---

## 13. Risks

| Risk | Impact | Mitigation |
| --- | --- | --- |
| GL rendering on a worker thread | Background export may be impossible without a context/global refactor | W10 spike before promising it; keep the synchronous job as the fallback |
| Long refactor leaves the tree unshippable | No working export while the new one is built | Strangler: old UI runs on the new job in M2; the app is usable at every milestone |
| Old tests/probes assert the old UI | Refactor stalls on test churn | Migrate tests with each UI step; delete old targets only when the new one covers the behavior |
| Sequence commit across filesystems | Rename fails | Temp in the destination directory; commit is same-filesystem |
| Verification false negatives | A valid file rejected | Verify structural facts the container can answer; treat frame-count verification as best-effort where the muxer does not report it; log the check |
| Captured frames for caps are large | Memory/disk pressure | `FrameStore` disk-backed for large captures; explicit budget and refusal, as today |
| i18n debt | New strings untranslated | Same rule as the rest of the app; gates stay green |
| Data table maintenance | Stale platform facts | Schema test + freshness report; provenance moved to Details |
| Two planners (old UI vs job) drift | Inconsistent facts vs file | W7 makes the job's plan authoritative; the UI reads the plan, never reconstructs it |

---

## 14. Definition of done

The refactor is done when all of the following hold:

1. One export window: destination page → settings page (base + Advanced) → progress → result.
2. The base view contains no codec, container, CRF, bitrate or pixel-format control or fact.
3. `Custom format` is reachable as a row; its technical controls are in Advanced.
4. One engine path for video, GIF, still and sequence; artifact routing comes from `plan.artifact`.
5. Every output is written through a transaction: temp → verify → commit; cancel/failure leaves no
   final file and the previous file intact.
6. Audio defaults on when present, survives a non-zero range start and an fps change, and cannot be
   silently dropped by a rate/channel mismatch.
7. GIF quality and loop reach the encoder; inert controls are hidden.
8. Sequence overwrite/stale-file policy is explicit and tested.
9. A result page and an Exports history exist; a completed export can be opened, replayed and found
   again.
10. D1–D20 are either fixed with the named gate or explicitly re-scoped with a recorded reason.
11. The old files (`ExportParams.h`, `exportProject`, old `ExportDialog`/`DestinationPicker`/
    `ExportViewModel`) are gone; CMake, tests, probes, `AGENTS.md` and the export docs are updated.
12. The full suite, the new tests and the new probes pass; i18n gates pass.
