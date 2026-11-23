# Export review — 2026-11-17

**Verdict: the destination-first idea is right; the thing built around it is still a prototype.**
The exporter has one genuinely strong and unusual idea — the destination table and the plan it
derives (`ExportTargets.txt`, `planExport()`, the fit-to-cap loop) — and everything around that idea
is unfinished: the surface is a chain of three modal windows, the engine is a single-shot function
with boolean mode flags, and several failure paths report success or leave files behind.

If you read only one paragraph: **keep the destination table and `planExport()`; collapse the three
modals into one export window; rebuild the one-shot exporter as a job that writes to a temporary
file, verifies it and reports a result; move every codec/container/CRF control into Advanced; and
fix audio, which is currently the weakest subsystem.**

This document has four jobs: describe what exists, list the defects with evidence, compare the shape
with what professional exporters do, and propose the shape that fits this application's audience.

The audience matters to the conclusion. **Professional quality is not professional complexity.**
The reliability of professional exporters comes from job lifecycle, real error handling, atomic
output and verified results. Their complexity is something our users must be shielded from, not
something to imitate.

**Headline findings.**

1. **The destination model is the right idea and should stay.** It is the part closest to how
   professional tools structure delivery, and the one the redesign must not throw away.
2. **The surface still leaks the encoder.** Manual mode puts Format and Codec on the base view;
   destination mode states “H.264 · MP4” in the base facts; Quality is shown where it cannot act.
3. **The engine has no failure story.** A write error is indistinguishable from the end of the
   frame list, image-save failures are ignored, cancellation leaves a file, and a sequence is
   “successful” if its directory exists.
4. **Audio is the weakest subsystem.** It is off by default, quick export is always silent, a range
   that does not start at 0 loses tracks that begin earlier, and audio length is wrong whenever the
   export frame rate differs from the project's.
5. **The flow is three modals and ends in a status bar.** A serious exporter has one surface, a
   result the user can open or replay, and a record of what was written.

Method: source reading, the project's own gates, and the real GUI driven under Xvfb. Every claim is
marked:

- **[read]** — established by reading the cited code path;
- **[driven]** — observed in the running application, a test, or a probe;
- **[inference]** — a conclusion from the two, not directly measured.

This is a **shape review, not a rewrite of the 46-item interaction contract** in
`docs/export-dialog-behavior.md`. That contract remains the authority for focus, keys, scrolling,
tooltips and the controls it covers. Where this document disagrees with it on information
architecture — manual mode's placement, the base/advanced split, the hole where a result should be
— it says so and treats that as a proposed amendment.

**Execution plan:** `docs/design/export/export-refactor-plan.md`. The decision is a full refactor,
not a bug-fix pass; the defects below are therefore the refactor's **acceptance criteria**, not a
separate patch queue. The plan names the component, milestone and gate for each one.

---

## 1. What exists today

### 1.1 The flow

```
File > Export project as…          File > Quickly export as…
        │                                  │
        ▼                                  ▼
  DestinationPicker (modal)          DestinationPicker (modal)
        │                                  │
        ▼                                  ├── folder chooser
  ExportDialog (QML, modal)                ▼
        │                             exportProject()
        ├── OS save dialog
        ▼
  exportProject()
        │
        ├── ctrl::planExport()               destination → plan
        ├── ctrl::exportWithFit()            only when a user byte cap is set
        └── ctrl::Exporter                   renders + encodes + writes
```

Three modal surfaces before a file exists in the normal path: the destination picker, the parameter
form, and the platform save dialog. The quick path skips the form but not the picker or the folder
chooser. A repeat export still crosses the picker and a file chooser because neither is part of the
form.

The GUI surface is split across two windows:

| File | Role |
| --- | --- |
| `src/gui/qml/DestinationPicker.qml` + `DestinationPickerModel` | the searchable destination list |
| `src/gui/qml/ExportDialog.qml` (892 lines) | the parameter form |
| `src/gui/qml/ExportViewModel.cpp` (1492 lines) | every rule the form obeys |
| `src/gui/ExportFacts.cpp` | the label/value facts shown at the top of the form |
| `src/gui/MainWindow.cpp` `exportProject()` (~400 lines) | plan, branch, fit, encode, success test |
| `src/ctrl/ExportTarget.cpp` (2176 lines) | data parsing, planning, quality, fit-to-cap |
| `src/ctrl/Exporter.cpp` (877 lines) | render, encode, mux, image write, paths, overwrite |
| `src/ctrl/ExportParams.h` (341 lines) | legacy parameter structs + QWidget validation |

### 1.2 The data table

`assets/export/ExportTargets.txt` is an 81 KB hand-maintained XML table of **66 destinations**. Each
row declares its group (platform), family, artifact (`video` / `still` / `sequence`), class
(`fixed` / `reencode` / `direct` / `archive`), accepted codecs, default codec, container, encoder
pin, pixel format, size rule, byte/duration/frame caps, alpha/audio/loop capability, encoder and
muxer options, codec tag, audio spec, quality controls, degradation order and provenance. The file
calls itself **“DESIGN PROTOTYPE”** at the top; so does `ExportTarget.h`.

This is the most valuable part of the exporter. It encodes the one question a user can actually
answer — *where is this going?* — and derives the technical answers from it. It is also the reason
the base view can avoid codec choices at all.

The cost is maintenance: 66 rows of platform facts that move, with a hand-written parser and no
schema validation beyond the loader's own errors. That is a catalog policy question, not a UI
question, and it is addressed in §4.6.

### 1.3 The artifact forms

The plan produces one of four artifact kinds:

- **Video** — `media::VideoEncoder` (libav) with a destination-resolved container/codec/options.
- **GIF** — `media::GifEncoder`, which builds an adaptive palette from all frames.
- **Still** — one `QImage::save()` file at the name the user typed.
- **Sequence** — numbered `QImage::save()` files in a directory.

`ctrl::Exporter` carries all four in one class, selected by two booleans (`mVideoExporting`,
`mCollectFrames`), and dispatched by three `execute()` overloads.

### 1.4 The engine's shape

`ctrl::Exporter` is a good renderer and a weak job runner. It owns:

- the GL render pass, FBO scaling chain, clipping/filter/texturizer frames;
- the encoder lifecycle;
- the GIF frame accumulation;
- the image file naming and writing;
- audio mixing and muxing;
- overwrite prompting;
- progress reporting;
- partial cancellation.

Those are eight different responsibilities. The class has no notion of a *job*, an *output
transaction*, a *result artifact*, or a *cleanup path*. It is a function that returns a `Result`
whose only fields are a `ResultCode` and a message, and whose success is often inferred by the
caller from `QFileInfo::exists()`.

---

## 2. Defects

Severity is about what the user loses, not how hard the fix is. These are **acceptance criteria for
the refactor**, not a list to patch in the old path: the old engine is being replaced, so a fix
written against it would be deleted with it. The traceability table in
`docs/design/export/export-refactor-plan.md` §7 assigns each defect to the component that will own it.

| # | Severity | Defect | Evidence |
| --- | --- | --- | --- |
| D1 | **Critical** | **A quick export of an image-sequence destination writes an MP4 into a `.png` file.** The quick path sets `exportType = video` unconditionally, so `exportProject()` never takes the image-sequence branch; the plan’s config for a sequence has an empty container, the video branch defaults it to MP4, and the encoder writes to `<name>.png`. | **[driven]** reproduced with `post.pixiv.ugoira`: `/tmp/qseq/weight_multiselect.png` was reported by `file` as `ISO Media, MP4 Base Media`. Code: `MainWindow.cpp:2355`, `:1884`, `:2100-2120`; `ExportTarget.cpp:1250-1264` returns before `makeConfig()`. |
| D2 | **Critical** | **A mid-export encoder write failure is reported as success.** `update()` returns `false` both for “no more frames” and for an encode error; the loop breaks and calls `finish()`, which returns `Success` unless `close()` also fails. The real error stays in `mLog`, which MainWindow only shows when `res` is false. | **[read]** `Exporter.cpp:383-414`, `:653-668`, `:676-775`. |
| D3 | **Critical** | **Image writes ignore failure.** `outImage.save()`’s return value is discarded; the sequence success test is `QFileInfo::exists(cparam.path)` — true because the directory exists even when zero frames were written. A disk-full or permission failure in a sequence reports “exported”. | **[read]** `Exporter.cpp:670`; `MainWindow.cpp:2060-2064`. The upfront directory-writability check catches the obvious read-only case, not a mid-export failure or a full disk. |
| D4 | **High** | **Cancelling an export leaves a file, and the file is not the cancellation’s file.** The cancel path calls `finish()`, which closes the encoder (writing a playable trailer), and mixes the **full** selection’s audio — not the frames that were rendered. A cancelled video can therefore be a short video with full-length sound. | **[read]** `Exporter.cpp:398-403`, `:676-775`. A killed run left a 48-byte header-only `.mp4` during this review; the playable-partial case is the code path above. |
| D5 | **High** | **Audio tracks that start before the exported range are silenced entirely.** `finish()` shifts every track by `-range.first`; a track starting at project frame 0 exported with range 100-200 becomes `startFrame = -100`, and the mixer skips any negative offset. Exporting any range that does not start at 0 loses tracks that began earlier. Multi-range exports lose the music for every range after the first. | **[read]** `Exporter.cpp:735-742`; `AudioMixer.cpp:49-51`; `tests/media_audio_mixer.cpp:216-217` codifies the skip. |
| D6 | **High** | **Audio duration is wrong whenever export fps differs from project fps.** The mixer is given the **export** fps but a frame count in **project** frames (`range.count()`), so audio lasts `projectFrames / exportFps` instead of `projectFrames / projectFps`. A 60→30 fps drop doubles the audio length; 24→60 halves it. | **[read]** `Exporter.cpp:721`, `:733`; `AudioMixer.cpp:36`. The video path’s own duration is correct, so the streams disagree. |
| D7 | **High** | **Audio is off by default, and quick export is always silent.** `GeneralParams::exportWithAudio` defaults to false; the form restores `export_allow_audio` with a false default; the quick path never sets it. A first export of a project that has music therefore loses the music unless the user opens Advanced and finds “Export with audio”. The plan can do the right thing — it derives `audioEnabled` from the project's tracks and the destination — but the caller has already turned the sound off. | **[read]** `ExportParams.h:96`; `MainWindow.cpp:1693`, `:2486`; quick path `:2345-2356` never sets it; derivation `ExportTarget.cpp:1379-1382`. |
| D8 | **High** | **The Quality selector is inert for GIF.** The GIF branch returns from `planExport()` before `applyQualityIntent()`; `Exporter::GifParam` has no quality field and `finish()` builds `GifEncoder::Config` with its default 256 colours. Smaller/Best produce identical files unless a byte cap sends the export through the fit loop. | **[read]** `ExportTarget.cpp:1250-1264` vs `:1360`; `Exporter.h:128-137`; `Exporter.cpp:695-701`. |
| D9 | **High** | **Overwriting a sequence asks once and then overwrites everything.** `checkOverwriting()` sets `mOverwriteConfirmation = true` after the first accepted prompt, so accepting frame 0001 silently overwrites frames 0002…N. Stale files from a previous, longer export are never removed: a 10-frame export leaves the old 100-frame tail in place for an uploader to find. | **[read]** `Exporter.cpp:744-872`; no cleanup in `finish()` or `decideImagePath()`. |
| D10 | **Medium** | **The file extension is not reconciled with the artifact.** The save dialog only appends the artifact suffix when the typed name has none; typing `foo.mov` for an MP4 destination writes MP4 bytes into `foo.mov`. | **[read]** `MainWindow.cpp:2625-2628`; `Exporter.cpp:200-230` uses the container name for the muxer but the typed path for the file. |
| D11 | **Medium** | **`setAudio()`’s return value is ignored.** If the mixer’s rate/channels do not match the configured stream, the audio is silently dropped and the export reports success. | **[read]** `Exporter.cpp:757-760`; `VideoEncoder.cpp:557-568`. |
| D12 | **Medium** | **The ignore-warnings preference is keyed inconsistently.** General Settings saves `export_ignore_warnings`; the validator reads `export_ignore_warning`. The preference has no effect. | **[read]** `GeneralSettingDialog.cpp:167`, `:392`; `ExportParams.h:286`. |
| D13 | **Medium** | **The bitrate warning is inverted.** A bitrate above 5000 kbps is warned as “Target bitrate is low” and “will generate a low quality export”. | **[read]** `ExportParams.h:213-219`. |
| D14 | **Medium** | **Quality is shown where it cannot act.** `qualityVisible = !imageQualityVisible`, so APNG, GIF and a manually chosen ProRes all show the Quality combo; APNG and ProRes have no entry in the quality table and GIF returns before the intent is applied. APNG also gets a disabled Bitrate row (`knob.isEmpty()`). | **[read]** `ExportViewModel.h:421`; `ExportViewModel.cpp:624-641`; `ExportTarget.cpp:323-351`, `:1250-1264`. |
| D15 | **Medium** | **Manual mode exposes Format and Codec on the base surface.** Reached by a query that matches nothing plus Continue, the form is titled “Manual” and shows Format, Codec and Quality above Advanced. This is the exact leak the audience constraint forbids. | **[driven]** screenshot of the running form; `ExportDialog.qml:457-491`; `ExportViewModel.h:334`, `:349`. |
| D16 | **Low** | **The facts repeat themselves and leak the codec.** “Output: W × H, N fps” and “Frame rate: N fps”, and “Format: H.264 · MP4” on the base view. The facts panel is meant to state the destination’s consequences, not the encoder’s name. | **[driven]**; `ExportFacts.cpp:118-160`. |
| D17 | **Low** | **Counts are not numerus.** “1 frames (timing is set on the upload page)” and “1 numbered PNG files” are produced by plain `.arg()`, violating the project’s own `%n key(s)` rule. | **[driven]** screenshot; **[read]** `ExportFacts.cpp:120-124`, `:151-154`. |
| D18 | **Low** | **Validation is a modal wall of developer text.** The read-only-directory case produces “Critical errors: 1 · Warnings: 0”, “You cannot proceed…”, a Details button, and advice to “launch AnimeEffects as admin”. It names no field and does not close the form to let the user fix it. | **[driven]** screenshot; `ExportParams.h:284-335`. |
| D19 | **Low** | **The base view uses a raw numeric quality for sequences.** “Image quality: Auto” is a 0–100 writer number; for PNG it does nothing at all (Qt ignores `quality` for PNG). | **[read]** `ExportDialog.qml:536-557`; `ExportViewModel.cpp:620-621`; `ImageParam::quality` passed to `QImage::save`. |
| D20 | **Shape** | **`ExportParams.h` lives in `ctrl/` but includes `QtWidgets`, `QSettings` and builds `QMessageBox`es.** It is the only place in `ctrl/` that owns a dialog, and it is the oldest layer of the feature. | **[read]** `ExportParams.h:4-40`, `:171-336`. |

**Status (2026-11-18, after the full refactor):** D1–D20 are fixed. D1–D11 are fixed in the engine
and their gates are green (`export_output`, `export_sink`, `export_job`, `export_audio`,
`export_cap`, `media_audio_mixer`, `media_exporter_e2e`, `export_encoder_fallback`). D12–D19 are
fixed in the one-window form and its models: the ignore-warnings preference is gone rather than
re-keyed (D12), the bitrate warning is about a LOW rate (D13), Quality is visible only where the
intent acts (D14), Format/Codec are Advanced-only (D15), the summary names the deliverable and
states each fact once (D16), counts use numerus (D17), validation is inline and named by field
(D18), and a PNG offers no image-quality control (D19). `export_form` (215 checks: every
destination, the name rules, the collision policies, the result lines and the catalog
contract) and the GUI probes hold them; `media_exporter_e2e` is now 46 checks, including a
real export through the worker queue. D20 is fixed by deletion: `ExportParams.h`, the legacy form, the
view model, the picker modal and the `ctrl::Exporter` facade are gone; `ctrl/export/` contains no
widget, dialog or settings include.

**Second pass (2026-11-18, professional-grade closure).** The one deferred item, W10's
background rendering, is now **built**: `gl::Global` is thread-local, `ExportQueue` runs the
job on a worker with a context sharing the viewport's, and progress/result cross back as
queued signals (no `processEvents` pump). The tool gaps the first pass left are closed:
an overwrite choice with an in-window Ask confirmation (never a silent rename), real file-name
validation, the delivered size stated against the limit, the fit loop's attempt count, and
keyboard-visible/log-accessing rows in the Exports panel. Each has a gate; the plan is
`docs/design/export/export-professional-grade-plan.md`, and the refactor plan's §6.2 records
the worker design. Three defects found while verifying those: field-level warnings had no
view at all (the summary box now lists them), the English numerus table was empty and
unsupported system locales loaded no translator (a one-frame clip read "1 frame(s)"; the
en forms are filled and `LocaleDecider` falls back to en), and a custom format printed the
destination table's UNVERIFIED warning over its own synthetic row (it no longer does). The queue still owns the document while it runs: a multi-job queue that
outlives the window would need a document snapshot and is deliberately not built.

### 2.1 What is *not* broken (so a rewrite does not throw it away)

- The destination table and `planExport()` are sound and unusually thorough: size rules, caps,
  alpha/audio/loop capabilities, codec acceptance lists, `hvc1` gating, encoder fallback, quality
  intent and the fit loop all work and are gated (`media_export_target`, `media_exporter_e2e`,
  `export_encoder_fallback`).
- The GL render path is complete: FBO scaling chain, alpha background, exact-size pad/crop, paged
  texture demand pass, VAO ownership.
- The destination-first information architecture is the right one for this audience. The problem is
  how it is delivered, not that it exists.
- The extra care in `Exporter` — owning the VAO, stopping before an exact-size dest is stretched,
  forcing the background opaque, separating alpha from the codec — is professional-grade detail.

---

## 3. What professional exporters do

The following is based on the vendors' current documentation and the products' described workflows.
The point is not to copy the pro UI; it is to identify the *mechanisms* that make their exports
predictable.

### 3.1 A comparison

| Product | Primary surface | How simple vs technical is split | Queue / background | Output handling |
| --- | --- | --- | --- | --- |
| **After Effects** | Render Queue + output modules | Render Settings and Output Module are templates (“Best Settings”, “Lossless”); the template name is the visible value, the settings are behind it. Multiple output modules per render. | Render Queue, background via Adobe Media Encoder | Log, output path, “Skip Existing Files”, multiple versions from one render |
| **Adobe Media Encoder** | Queue + Preset Browser + Encoding panel | Presets first; custom settings behind format/preset; the Encoding panel shows progress and estimated completion time | Background, watch folders, parallel encoding | Preset reuse, output naming, queue history |
| **Premiere Pro** | Export mode / Quick Export | Preset manager; destination presets in one place; Quick Export is one click | Background via AME | Publish to YouTube/Vimeo/etc.; multiple sequential exports |
| **DaVinci Resolve** | Deliver page + Quick Export | Presets at the top; choosing a preset **locks out settings not necessary for that type**; Custom exposes everything | Render Queue, remote rendering, re-render | Job list with details (dimensions, fps, codec), re-render a finished job |
| **Blender** | Output Properties + Encoding | Container and codec are explicitly separate; presets live in the Encoding panel header; still exposes bitrate, CRF, keyframe interval, etc. | Foreground, console; no built-in queue | Warns that rendering to video directly is fragile; recommends an image sequence first so a failed render can resume |
| **Toon Boom Harmony** | Export Movie / Export Images | Format list is user-facing (“H.264/MPEG-4”, “QuickTime”); H.264 has *no* encoding options; resolution presets (same as scene, 3/4, 1/2, custom); range All/Frames | Progress bar | Preview option for image sequences; watch the file after |
| **Adobe Animate** | Export Video / PNG Sequence / Animated GIF | The Export Video dialog asks only size, alpha, path and stop condition; formats are delegated to AME | Via AME | Notifies when AME finishes |
| **FlipaClip** | “Make Movie” | Output **size presets for TikTok/YouTube/Instagram/Vimeo + custom**; Format (MP4/GIF/PNG sequence); transparent background; the copy says the defaults are good to use; shows fps, duration and frame count | N/A | Saved to the app’s Movies library; share sheet |
| **Pivot Animator** | Export Animation > Video | Height + “HD” button; format list with prose descriptions of each format; transparency called out per format; compression only for the “Windows AVI” branch | Progress bar | Open in a player to test |
| **Carbon (design system)** | Export modal | Default name prefilled; 2–5 formats as radio buttons; focus goes to Export when a sensible default exists | N/A | Passive success modal; errors inside the modal |

### 3.2 The patterns worth adopting

1. **Presets are the primary interface; codecs are a custom/advanced path.** Resolve locks
   irrelevant settings behind a preset; Premiere and AME put presets first; FlipaClip offers output
   sizes by destination. Every serious consumer-facing exporter lets a user finish without ever
   seeing a codec name.
2. **The settings that describe the *result* belong on the main surface.** Size, quality intent,
   sound, transparency, frame range and the output path are about the deliverable. Codec, container,
   CRF, bitrate, pixel format and keyframes are about the encoder. The split is not “simple vs
   hard”; it is *what the user is buying vs how it is made*.
3. **A job has a lifecycle, not a modal.** Professional exporters show the job, its stage, its
   progress and its fate after the window closes. The Export Queue / Exports list is the durable
   record. A modal progress dialog is the one thing that disappears exactly when the user needs to
   know what happened.
4. **The output path and name are part of the export surface.** They are not a final OS dialog
   after the settings. The user should see the file name, folder and format together and be able to
   change any of them before starting.
5. **A completed export is a handoff, not a status message.** Show the file, its size and duration,
   and offer open/reveal/play/export-again. FlipaClip saves to a Movies library; Resolve keeps the
   job in the queue; AME keeps the output row.
6. **Write atomically and verify before claiming success.** A professional exporter does not report
   success from “the file exists”. It writes to a temporary name, checks the result is readable, and
   renames; a failure or cancel leaves the previous file untouched and removes the partial.
7. **Defaults do the work for non-technical users.** “Default settings should be good to use” is
   FlipaClip's copy, and it is the correct posture. Include sound when there is sound; use the
   project size; use a recommended quality; use an MP4 that plays everywhere; do not ask a novice to
   choose H.264 or CRF.
8. **Warn in the user's terms, at the moment of the decision.** Blender warns that direct-to-video
   is fragile and recommends an image sequence; Resolve warns that existing clips will be
   overwritten; FlipaClip says GIF has no sound and PNG sequence is how to keep transparency. The
   warning is adjacent to the choice, in the user's vocabulary, and actionable.

### 3.3 How the professional engines are shaped

The UI patterns above have engine counterparts, and these are the parts most worth copying even
though our audience will never see them.

- **Render and encode are separate stages.** After Effects has Render Settings and Output Module
  Settings as two stages; Resolve distinguishes render settings from the encode; Blender has an
  Output panel and an Encoding panel and recommends rendering an image sequence before encoding.
  The separation is what makes “render once, produce several outputs” and “re-encode without
  re-rendering” possible. Our `Exporter` already has a frame sink for the fit loop; the job model
  should make that split the normal path, not a special case.
- **Work is queued, not modal.** AME, After Effects and Resolve all let a job outlive the dialog that
  started it. A queue is also what makes multiple output modules, re-renders and background work
  possible. Our progress dialog is destroyed when the export ends, so the only record is a status
  bar sentence that expires.
- **Long jobs are resumable or restartable cheaply.** After Effects' “Skip Existing Files”,
  Blender's image-sequence-first advice and Harmony's Write node all exist because a render that
  fails at frame 900 must not mean starting at frame 0. We render and encode in one pass; a failure
  loses the render. A “render frames first” mode (Advanced) would be the cheap version.
- **Output naming is a policy, not a concatenation.** After Effects has output-name templates;
  Harmony exposes a prefix, a start number and leading zeros. Ours hardcodes four digits and an
  output-order index. That is fine as a default; it is not fine as the only option.
- **The job reports, it does not assert.** Professional exporters keep a log and a final status per
  job. They do not infer success from the existence of a path. (The atomic-write-plus-verify
  discipline is standard engineering practice rather than something these vendors document; marked
  as **[inference]** where the source is our own defect list.)
- **Encoding settings that cannot act are hidden.** Resolve's presets lock irrelevant fields;
  Blender disables codec-specific options for incompatible containers (a 2026 fix in its own
  tracker). Our APNG/ProRes Quality row and disabled APNG Bitrate row are the opposite.
- **Colour management is a first-class export setting in the pro tools** (After Effects, Resolve,
  Harmony). We have none. That is a real professional gap, but it belongs under Advanced and is not
  the first thing this audience needs; it is noted here so “professional” does not silently mean
  only “pretty”. The immediate work is correctness and lifecycle first.

### 3.4 What not to copy

- **The container/codec pair as the first question** (Blender, Harmony, older Premiere). Our
  audience cannot answer it, and our destination table already answers it better.
- **A render queue as the default UI** (After Effects, Resolve). A queue is the right *engine* and
  the right *history*; it is the wrong first screen for someone making a 3-second sticker.
- **A wall of output facts.** Professional tools have the same facts, but they are behind
  disclosure. Our base facts panel already repeats the section below it; more facts is not more
  professional.
- **Encoding telemetry in the progress dialog.** Frame counts and ETA are useful; muxer rate,
  keyframe positions and pixel formats are not, at least not by default.

---

## 4. Is our shape right?

**The concept is right. The surface and the engine are not.**

### 4.1 Keep: the destination model

The destination table is the application's strongest export asset. It matches the industry move
toward delivery presets (Resolve, Premiere, AME, FlipaClip) and it solves the audience problem in a
way generic format lists cannot: a person knows they are making a Telegram sticker; they do not know
that Telegram wants WebM/VP9 with alpha and no audio.

Keep:

- **destination → plan** as the primary path;
- **quality intent** as the user-facing quality control;
- **fit-to-cap** (with its explicit opt-in and visible refusal) as the “will it upload?” safety net;
- **the facts** as the explanation of a destination's consequences — after the base/advanced split
  is finished, not as a second copy of the form.

### 4.2 Change: the surface

The current surface makes the user cross three windows to make one file, exposes manual mode's codec
controls in the base view, and ends with a status-bar sentence instead of a result.

The target surface is **one export window** with a destination page and a settings page, and a
result state that stays open:

```
EXPORT
┌──────────────────────────────────────────────────────────────┐
│  Where is this going?                                        │
│  ┌──────────────┐  ┌──────────────┐  ┌──────────────┐        │
│  │ Video        │  │ Telegram     │  │ Custom       │        │
│  │ MP4 · sound  │  │ sticker      │  │ format…      │        │
│  └──────────────┘  └──────────────┘  └──────────────┘        │
│  [search: telegram, sticker, reels, illustration…]           │
│                                                              │
│  ── most used ───────────────────────────────────────────    │
│  [Discord sticker] [Twitch emote] [YouTube] [Instagram] …    │
│  ── all destinations ────────────────────────────────────    │
│  … the grouped list …                                        │
│                                                              │
│                                      [Cancel]  [Continue]    │
└──────────────────────────────────────────────────────────────┘
```

```
EXPORT — Telegram sticker                          Change
┌──────────────────────────────────────────────────────────────┐
│  File       my_sticker.webm                      [Browse…]   │
│  Size       Project size (2160 × 3840)          ▾            │
│  Quality    Recommended                         ▾            │
│  Background  [x] Transparent                                 │
│  Sound       [x] Include sound                               │
│                                                              │
│  3.0 s · 72 frames · WebM video · 182 KB estimated           │
│  Fits Telegram's 256 KB limit.                               │
│                                                              │
│  ▸ Advanced                                                  │
│                                                              │
│                                      [Cancel]  [Export]      │
└──────────────────────────────────────────────────────────────┘
```

The division, row by row:

| Row | Base view | Advanced |
| --- | --- | --- |
| Destination | logo + name + Change | — |
| File | name + folder + Browse | naming pattern, start number, digits (sequence) |
| Size | preset (“Project size”, “1080p”, “Square”) with the resulting pixels in the summary | exact width × height, aspect lock, the destination's size rule |
| Timing | “Full animation (12.3 s)” or “Selected range (2.0 s)” | exact fps, exact frame ranges, duration/cap detail |
| Quality | “Recommended / Smaller file / Best quality” | codec, CRF/quality/bitrate, lossless, GIF palette size |
| Background | transparent toggle, only where alpha is possible | background colour and matte |
| Sound | “Include sound” toggle, default on | audio codec/bitrate, per-track export switches |
| Format | plain-language summary (“MP4 video”) | container, codec, codec tag, muxer options |
| Destination facts | limits that matter at a glance (“fits 256 KB”) | provenance, verified date, notes |
| Action | Export | — |

Advanced, collapsed, holds the things the base view must never show:

- **Format / container** (MP4, WebM, GIF, PNG sequence, …) and **codec** (H.264, H.265, AV1, VP9,
  ProRes, FFV1, …), with a one-line plain-language description of each.
- **Encoder quality** (CRF / quality / bitrate), and the palette/colour count for GIF.
- **Exact frame rate**, **exact width × height**, aspect lock, and the destination’s size rule.
- **Exact frame ranges**, start number and digits for sequences, loop count.
- **Audio codec/bitrate** and per-track export switches.
- **Colour space**, muxer options and any other implementation-level setting.

Manual mode is not a hidden fallback reached by a query that matches nothing. It is an explicit
**Custom format** row at the bottom of the destination list (or under More), and when it opens, its
Format and Codec controls are in Advanced — because the whole mode is advanced.

The base view also stops stating the codec. “Format: H.264 · MP4” becomes “MP4 video” in the summary,
with the codec name only in Advanced. “1 frames” becomes “1 frame”. “Output: 2160 × 3840, 24 fps”
plus a separate “Frame rate: 24 fps” becomes one sentence.

### 4.3 Change: the engine

The exporter is a good renderer wrapped in a weak job runner. The target is a **job** with stages,
an output transaction and a result.

```
ExportJob
  ├─ ExportPlan              (destination + request + quality -> what to write)
  ├─ FrameSource             (the render pass; can be driven headless)
  ├─ EncoderSink             (video / GIF / still / sequence; open, write, close, abort)
  ├─ OutputTransaction       (temp path -> verify -> atomic rename; abort deletes)
  └─ Progress                (stage, frames done/total, ETA, cancellation flag)
```

`ctrl::Exporter` can remain as a thin facade over `ExportJob` for the existing tests, or be replaced
under the same name with a smaller API. The important part is that the **job**, not the GUI, owns:

- the temp file/dir and its cleanup;
- the stage machine (`Preparing` → `Rendering` → `Encoding` → `Finalizing` → `Done` / `Canceled` /
  `Failed`);
- the difference between “no more frames” and “the encoder refused this frame”;
- the verify step that decides whether the file is a result or a partial.

Suggested `ctrl` surface:

```cpp
struct ExportResult {
    enum Status { Ok, Canceled, Failed } status;
    QString outputPath;      // the committed file or directory
    qint64 bytes = 0;
    double durationSeconds = 0;
    int frames = 0;
    QStringList warnings;    // “2 audio tracks were skipped”, “fitted to 182 KB”
    QString error;           // user-facing reason when Failed
};

class ExportJob {
public:
    virtual void start() = 0;    // async once a worker exists; synchronous today
    virtual void cancel() = 0;
    signals: stageChanged(...), progress(...), finished(ExportResult);
};
```

### 4.4 Change: output policy

A serious exporter agrees with the filesystem before it agrees with the user.

- **Write to a temporary file in the destination directory**, then verify and rename. On cancel or
  failure, delete it. This alone removes D2/D3/D4's “a failure left a file that looks real”.
- **Verify the artifact** before reporting success: reopen it with libav, check the expected stream
  count, dimensions, frame count and duration; for a sequence, check the expected files exist and
  are images. A blank render is a separate content question, but a structurally broken file must
  not be called done.
- **Overwrite policy** as an explicit choice, defaulting to a safe one for non-technical users:
  `Ask` / `Replace` / `Keep both`. `Keep both` appends ` (2)`; `Replace` is the current behaviour
  but stated up front. For a sequence, the policy applies to the **set**, and stale files from a
  previous longer export are removed or the export is refused with a message naming them.
- **Extension is owned by the artifact**, not the typed name: typing `foo.mov` for an MP4
  destination either warns and changes it to `foo.mp4` or writes `foo.mp4` beside it. Never write
  MP4 bytes into a `.mov`.
- **Frame numbering** default remains 0001; Advanced can set the start number and digit count.
  Source-frame numbering is an option, not the default.
- **Audio** is included when the project has enabled tracks and the destination permits it. The
  control is a “Mute”/“Include sound” toggle, not a default-off opt-in. The mixer is given one
  source→output time mapping and uses it for both video and audio; a track that starts before the
  range is clipped into the range, not dropped.

### 4.5 Change: progress and failure

- Show the **stage** and the **frame count**: “Rendering 72 of 150”, “Encoding”, “Finalizing”.
- Show an **ETA** computed from measured elapsed time. If no estimate is possible, say “estimating”,
  not a fake percentage.
- Distinguish **cancel** from **failure**, and show each as a state in the result. A cancel is not
  an error and must not leave a file; a failure names the file that was not written and keeps the
  old one.
- Keep a **log** for the technical details. The dialog shows a plain sentence plus “Show details”;
  the details can be copied. `Exporter::log()` already exists; it needs a destination and a
  structured form.

### 4.6 Change: the catalog

Keep the data; change the presentation.

- Do not put 66 rows in the first view. Show a **Popular** group (the four general rows plus the
  handful of destinations this application's users actually use), then **All destinations** with
  the existing groups and search.
- Add **recent** and, later, **user presets** (“Save this as a preset”). The data table is the
  built-in set; user presets are the long tail.
- Move provenance (“verified 2026-09-11”, “UNVERIFIED”) into Advanced/Details, not the base facts.
- Add a schema check and a data-freshness report to the build. A table this large is a product
  asset only if it can be trusted.

---

## 5. From review to refactor

The earlier version of this section proposed a “fix the bugs first, redesign later” order. That is
withdrawn: the fixes would be written into the engine and UI that the refactor deletes, and the
project would pay for them twice. **The refactor is the work; the defect list is its acceptance
criteria.**

The execution plan is `docs/design/export/export-refactor-plan.md`. In summary:

- **M1 — Foundations.** New components beside the old ones: renderer, encoder sinks, output
  transaction, job/result/progress. Old app unchanged.
- **M2 — Engine cutover.** The existing UI is routed through the new job. The engine-level defects
  (D1–D6, D8–D11) and D7's include-sound default are fixed once, in the new engine; users get the
  correctness fixes before the new surface exists.
- **M3 — UI cutover.** One window, base/Advanced split, Custom format, inline validation, no codec
  in the base view. D12–D19 land here, in the new form model.
- **M4 — Result and history.** Non-modal progress, result page, Exports panel, sequential queue.
- **M5 — Background and cleanup.** A GL-thread spike decides whether true background rendering is
  feasible; regardless, the legacy files are deleted and the docs are updated.

This is a strangler sequence: the application is usable at every milestone, no fix is written
against a doomed component, and every defect has a named owner and gate (§7 of the plan). The
review's findings, research and proposed shape stay as they are; only the order of execution
changes.

The sequence is a delivery mechanism, not a design influence. The plan's §2.1 freezes the target
independently of the order and adds the anti-drift rules that keep the end state from becoming “the
old shape plus a job object”: the temporary adapter is disposable and may not define core types, the
new UI is written from §4.2 rather than ported from the old view model, the target wins if the old
surface would force a compromise, and M5 deletes the old files with a grep gate. A clean-room
rewrite would not produce a different end state; it would only remove the temporary adapter that M2
uses to ship the correctness fixes early.

---

## 6. Design points and the plan's defaults

These are the reversible choices. The execution plan takes the default below; none is a blocker for
M1. They are listed so a disagreement can be raised once, not rediscovered during implementation.

1. **Custom format** is a first-class row under “More”, labelled “Custom format (advanced)”. The
   empty-search route is undiscoverable and is removed as the only way in.
2. **A cancelled export deletes the partial file.** “Keep partial” is not a base option; if it is
   ever wanted, it belongs in Advanced.
3. **A repeat export remembers the folder and name.** On a collision the default is **Keep both**;
   the confirmation offers Replace/Cancel.
4. **The catalog keeps all 66 rows**, but the picker shows a curated “Most used” group first. The
   full list remains searchable. Cutting rows is a separate product decision.
5. **Background execution is a decision gate, not a promise.** The job model, non-modal progress and
   the sequential queue land regardless. A GL-thread spike decides whether true background
   rendering is feasible; if not, the queue runs one job at a time on the main thread and the
   limitation is recorded.

---

## 7. Sources consulted

- Adobe, *Basics of rendering and exporting in After Effects* — Render Queue, render settings and
  output module templates, multiple output modules:
  <https://helpx.adobe.com/after-effects/desktop/render-and-export/basics-of-rendering-and-exporting/basics-rendering-exporting.html>
- Adobe, *Export settings reference for Adobe Media Encoder* — format, preset, output name,
  summary: <https://helpx.adobe.com/uk/media-encoder/using/export-settings-reference.html>
- Adobe, *Overview of Adobe Media Encoder* — queue, preset browser, encoding panel, completion time:
  <https://helpx.adobe.com/uk/media-encoder/using/overview-media-encoder-user-interface.html>
- Blackmagic Design, *Using the Deliver Page* — presets lock settings, Custom exposes all, Render
  Queue, Quick Export: <https://docs.imaster.org/davinci-resolve-21-manual/part-14-deliver/ch.-186-using-the-deliver-page>
- Blender, *Output* and *Encoding* — container/codec, presets in the Encoding header, technical
  warnings, the image-sequence recommendation:
  <https://docs.blender.org/manual/en/latest/render/output/properties/output.html>
- Blender Artists, *UI proposal: Improving Blender's Video Output Workflow* — the container/codec
  confusion and the preset-first counter-proposal:
  <https://blenderartists.org/t/ui-proposal-improving-blenders-video-output-workflow/619664>
- Toon Boom, *Exporting a Movie File* and *Exporting Image Sequences* — format descriptions,
  resolution presets, no codec options for H.264, progress:
  <https://docs.toonboom.com/help/harmony-25/premium/export/export-movie.html>,
  <https://docs.toonboom.com/help/harmony-25/advanced/export/export-image-sequence.html>
- Adobe, *Export graphics and videos with Animate* — minimal Export Video dialog, AME handoff:
  <https://helpx.adobe.com/animate/desktop/exporting-and-publishing/exporting.html>
- FlipaClip, *Saving Animations as a Movie* — output-size presets, MP4/GIF/PNG sequence,
  transparent background, “default settings should be good to use”, fps/duration/frame count:
  <https://support.flipaclip.com/article/62-saving-animations-as-a-movie>
- Pivot Animator, *Video* — height + HD, format descriptions, transparency:
  <https://pivotanimator.net/help5-1/video.htm>
- Carbon Design System, *Export pattern* — default name, format choices, success/error states:
  <https://v10.carbondesignsystem.com/community/patterns/export-pattern/>
- Microsoft, *Windows UX Guidelines — Common Dialogs* — defaults, persistence, subsequent defaults:
  <https://learn.microsoft.com/en-us/windows/win32/uxguide/win-common-dlg>
- Clipchamp case study — resolutions illustrated by destination and size, compression chosen
  automatically for non-technical users: <https://jellypepper.com/work/clipchamp>

---

## Appendix — when reading the code

The most useful entry points for the work above:

| Concern | File | Function / line |
| --- | --- | --- |
| Plan | `src/ctrl/ExportTarget.cpp` | `planExport()` ~1030 |
| Fit-to-cap | `src/ctrl/ExportTarget.cpp` | `exportWithFit()` ~1680 |
| Quality intent | `src/ctrl/ExportTarget.cpp` | `applyQualityIntent()` ~323 |
| Render/encode loop | `src/ctrl/Exporter.cpp` | `execute()` ~369, `update()` ~500, `finish()` ~676 |
| Artifact routing | `src/gui/MainWindow.cpp` | `exportProject()` ~1743 |
| Quick export | `src/gui/MainWindow.cpp` | `onQuickExportDestinationTriggered()` ~2300 |
| Form rules | `src/gui/qml/ExportViewModel.cpp` | `applyArtifactConstraints()` ~565 |
| Facts | `src/gui/ExportFacts.cpp` | `exportFacts()` ~82 |
| Legacy validation | `src/ctrl/ExportParams.h` | `isExportParamValid()` ~171 |
| Audio | `src/media/AudioMixer.cpp` | `mix()` ~33 |
| GIF | `src/media/GifEncoder.cpp` | `encode()` ~170 |
