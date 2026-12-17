# Export UI — visual and structural audit (2026-11-18, through 2026-11-20)

> **Status note (2026-12-16):** Historical UI audit. The final UI follows
> `export-product-decisions.md` §7: base page carries Rate control (Quality/Target bitrate),
> resolved quality/CRF/bitrate/estimate, JPEG/WebP image quality (PNG lossless stated), width/
> height/frame rate with effective cap note, loop contract (required read-only or editable
> where allowed), size cap and `Fit under <limit>` with explicit quality/scale/frames levers
> and consequence text; Advanced carries format/codec override, encoder controls, audio
> layout/bitrate, GIF palette/dither/custom palette, sequence numbering, collision policy and
> Details. The queue is application-level (shared with the Exports dock, snapshot-backed,
> persists across dialog close/restart) and the settings preview uses the shared worker GL
> bootstrap serialized against queue work.

This is the design answer, not a feature-list answer. My earlier "it holds up"
was a list of capabilities; this audit measures the surface itself.

## Method and evidence

Screenshots are 1440x900 at 1x device pixel ratio, taken by the real app under
Xvfb by `scripts/gui/probe_*` and written to `build/shots/`. The card is captured
both without a compositor and with picom (`probe_export_card`), because the two
paths choose different window visuals. The code measurements
are from the QML (sizes, heights, layout columns) and from `QmlTheme` (the type
tokens). The visual gate commands are named with each finding. The screenshots
cited are reproducible; `build/` is not committed.

## Criteria and verdicts

| criterion | verdict | evidence |
| --- | --- | --- |
| **Single-surface information architecture** | **strong** | One window with four states (destination → settings → progress → result); no chain of modals. `dst_00_destination`, `ow_01_settings`, `ow_03_result`. |
| **Form grammar** | **fixed** | The base rows were label-above-field while Advanced and Project Settings were label-left grids; the base and Advanced are now one `(AeFieldLabel, field)` grid with the 104px label floor in one column, and the 16px Advanced indent is gone. `surface_03_policy`, `dst_03_settings`. |
| **Type hierarchy and scale** | **fixed** | Was 10/11/12/13/14/15/16px literals and a 12px field beside an 8pt property tree; now one base (the locale font, 8pt Geist) and six roles. `theme.font*`, no QML literals; gate in `form_layout`. |
| **Family and antialiasing** | **fixed** | Same family before (Geist, app-wide) but different size; the export was not given `uiFont`. Now the app font is the locale font, QML reads the same base, and no `renderType` is set anywhere: the property tree's widget text and the export's scene text share the family and size, and Qt's font engine rasterizes both. |
| **Density and alignment** | **fixed** | Fields 28px/12px text → 24px/8pt; destination rows 32 → 28; exports panel rows 58 → 52; choices fill the field column so fields align with the summary box; numbers keep a measured 280px. |
| **Selection, hover, focus, disabled** | **fixed** | The destination's selected row was the 40% `theme.selection` brand fill while the object tree selects with a 6% wash + 2px rail; it now uses the tree's treatment. Hover was a raised-card fill, louder than selection; it is now the tree's 4% text tint. Focus/disabled come from the shared controls. |
| **Error prevention and inline validation** | **strong** | Destination-first; a collision is stated before Export and Ask opens the window's own confirmation; names are validated by rule; the Export button carries the first issue. `ow_01_settings`, `ow_02_confirm`, `probe_export_validation`. |
| **Output preview** | **fixed** | A filmstrip of the plan's first/middle/last output frames, drawn by the export renderer at thumbnail scale, with the sink's fit/pad rule; a still is one tile. The progress page shows the **live frame** the encoder is writing (10 Hz, downscaled from the frame the sink already receives) and falls back to the middle sample until the first one arrives. `surface_01_base`, `progress_01_exporting`, `live_live_a.png`. |
| **Progress composition** | **strong** | The middle preview sample is kept as the job's poster, then destination + file identity, stage, honest indeterminate fitting with attempt count, ETA during rendering, Cancel → Canceling. `progress_01_exporting`. |
| **Result composition** | **strong** | Name, numbers, folder, cap line, fit attempts, warnings, log, reveal/play/repeat/done; the card sizes to its content, and a single-file success states its facts once (`ow_03_result`, `cap_01_result`; gate: `form_layout`'s result shapes). |
| **Destination page composition** | **strong structure** | Search, "MOST USED", "ALL DESTINATIONS", expandable platform groups, a quiet selected row, and each answer now carries its artifact ("MP4", "WEBM", "APNG", "PNG", "MKV") at the trailing edge, so the generic rows can be told apart before choosing. There is no description/detail pane, by evidence (see the 2026-11-19 pass); the long list is search-first. `dst_00_destination`. |
| **Window composition** | **per page** | The preview section fills the lower half the form left empty, and the strip is capped at 150px (180 for a lone still) so the base rows, the summary, the preview and Advanced stay in one view (`ow_01_settings`, `surface_01_base`). The window height now follows the page (progress/result/queue are content-sized; destination/settings keep the user size) — the 2026-11-19 pass below closes the earlier reverted attempt with a deterministic gate. |
| **Advanced options** | **fixed for the format** | A named destination is a preset: the destination's own format is the first answer, and the compatible formats are selectable (video containers for a video, PNG/JPEG for a still/sequence). The override keeps the destination's label/size/caps and adds a visible warning that the destination may reject the file. CRF/bitrate and the estimated size now reach named destinations too. Audio bitrate, sample rate and channels are Advanced overrides; one that contradicts a destination's pinned layout carries the same contract warning as the format override, and an encoder that cannot encode a rate refuses it. See the research note. |
| **Window chrome** | **fixed** | The native frame is gone: one frameless card with an 8px radius (the app's floater grammar), a 1px `floaterEdge` border, a shadow and the main window dimmed to 150/255 black (`card_02_composited`, `ow_01_settings`). The header is the drag handle and carries the close button; eight edge/corner strips restore WM resizing in the 24px shadow margin. Where the platform cannot composite alpha, the window becomes the card's rounded shape with a 1-bit region and a 24-bit visual — the same fallback the app's popups use. |
| **Consistency with the app** | **strong** | Same Ae* vocabulary, theme tokens, icons and dialog shell as Project Settings/New Project; every QML surface reads `theme.font*`, so the property tree and the export fields are the same face at the same size. The card's 8px body matches `PopupWindow` and the overwrite confirmation; the selection and hover grammar are the object tree's. |
| **Punctuation** | **fixed** | Decorative middots and em dashes removed: the summary/result/panel are comma lists, the progress identity is `destination: file`, the cap is "1 KB, within …". No professional exporter documents a middot/em-dash summary; Adobe's is a labeled Summary block, Resolve/HandBrake labeled fields. |
| **Scrollbar and row rhythm** | **fixed** | Every scrolling page (destination, settings, queue, result) declares its bar as a page child and reserves the lane plus an 8px gutter, gated in `form_layout` by mapped coordinates; form-row buttons (Browse, Add range, Choose palette) and range rows are 24px like the fields; checkboxes 24; the footer actions stay 28. |

## The typography change, in numbers

Base 8pt Geist (the property tree's own `uiFont`):

| role | before (export) | after |
| --- | --- | --- |
| field text | 12px (`AeTextField`/`AeComboBox` literal) | `theme.fontBody` 8pt / ~10.7px |
| field label | 11px (`AeFieldLabel` literal) | `theme.fontLabel` 8pt Medium |
| body/sentence | 11–12px | `theme.fontBody` 8pt, line height 1.25 |
| section labels | 10px, letter-spaced | `theme.fontOverline` 7pt DemiBold, 0.8px |
| card/section title | 13–14px bold | `theme.fontSection` 10pt DemiBold |
| page/result title | 15–16px bold | `theme.fontTitle` 12pt DemiBold |
| control height | 28px | 24px (`toolFieldHeight`) |
| list row | 32px | 28px (`listRowHeight`) |

The property tree draws `theme.fontBody`/`fontHeading`; the export's File field
draws `theme.fontBody`; both are 8pt Geist, and Qt's font engine rasterizes both
(the QML side sets no `renderType`, so neither gets a different text renderer). The
gate asserts the field, the summary, a label and a button; the QML tree has no
`font.pixelSize`/`font.family`/`font.pointSize` left.

## The preview, and what it is not

The settings page now shows the artifact, not a thumbnail of the document:

- **Source.** The strip samples the form's own `ctrl::ExportPlan` through
  `ExportRenderer::beginPreview`. It is the renderer the export writes with: the
  same FBO fit/pad rule, the same alpha/background resolution, the same paged
  texture demand. A second "preview renderer" would drift from the file.
- **Samples.** Up to three output frames: first, middle, last. A still is one
  tile; a two-frame artifact is two; the middle index is `n / 2`. The caption is
  the PROJECT frame each output frame shows (a video resampled to another rate
  maps back through the source rate), not an arbitrary output index.
- **The range is stated, and gated.** A strip labelled 0/100/200 in a full-range
  screenshot looked hardcoded. The heading now names the plan's own selected
  frames for a strip ("Frames 50 to 60", "90 frames from 3 ranges"); a single
  sample states its frame in the tile's own caption, because the heading would
  repeat it. The rule lives in `ctrl/export/ExportPreviewFrames.h` with a
  headless gate
  (`tests/export_preview_frames`) that fixes every case: a 50 to 60 export
  samples 50/55/60; 300 to 400 samples 300/350/400; two ranges with a gap sample
  only selected frames (10/100/110); a 60 to 24 fps conversion stays inside and
  in order; a still is the playhead; a sequence maps output N to selected N;
  out-of-range indices clamp. The samples are positions in the OUTPUT, never
  hardcoded project numbers.
- **The final frame, not the render frame.** For an exact-size destination the
  renderer returns the fitted art; the preview applies the sink's own
  `fitImage` rule to `plan.size`, so the tile shows the padding or crop the file
  gets. A transparent artifact pads with alpha; an opaque one with the viewport
  background.
- **Thumbnail scale.** A 15000px document must not allocate a 900MB target to
  draw a 200px tile. `beginPreview` reduces the ORIGIN to at most 480px on its
  long side and scales the target by the same factor, so the camera still maps
  the whole art and the chain still applies the plan's aspect; a full export and
  a preview of the same plan differ only in resolution. `media_exporter_e2e`
  13b pins the cap, the aspect and the mean colour against a downscaled
  full-size render.
- **One GL worker at a time.** The preview renders on its own thread with an
  offscreen context sharing the viewport's, exactly as the export worker does.
  `ExportJobController::aboutToStart` calls `ExportPreview::stopNow` (blocking)
  before the job is enqueued, so the two never touch the same textures at once.
  The newest request wins; an in-flight render is cancelled at a frame boundary.
- **The signature guard.** A plan edit that cannot change a pixel (the file
  name, the folder, the collision policy, a preference) does not restart the
  renderer; the visible fields are the artifact, size, render size, alpha,
  background, fit and selection. Typing a name while a render runs is not a
  render storm.
- **A GIF's strip is palette-mapped.** The samples go through
  `media::GifEncoder::previewFrame` with the plan's table size, dither, scope and
  custom palette, and the strip states that the palette is built from the
  samples. `gif_quality` pins the Global case pixel-for-pixel against the encoded
  frame and the Local bound; the pagedoll at Twitch emote measures 256 colours in
  a tile.
- **The progress picture is live, with the poster as the fallback.** The
  encoder's own frame arrives through `ExportJob::previewFrame`; the middle
  sample remains only until the first one, and for a quick export that never had
  a settings-page preview. The first sample is often an empty setup frame (PBB
  frame 0 is black), which is why the static fallback is the middle, not the
  first.

It is **not** a scrubbing player: the progress page's live frame is the one the
encoder is writing, but the settings strip is still a three-sample still and
there is no playhead, no audio preview and no re-render per playback frame. Those
are real limitations against Media Encoder's monitor and Resolve's viewer, stated
rather than hidden behind "scope". The queue is now a page in this window over the
shared queue; what is still not built is the document snapshot that would let it
outlive the window.

## Pre-refactor reports, checked against this tree

**GIF palettised once, so later colours were wrong.** The refactor's
`media::GifEncoder` builds one palette from ALL frames; it never used only the
first frame. The research (GIMP's explicit "supports 256 colours per frame but
does not export each frame with a different set"; FFmpeg's palettegen default
`stats_mode=full`; Photoshop's image-level table) says a global palette is a
professional choice, and this one is now a **median cut** rather than the 256
most frequent exact colours. The missing half was dithering: the encoder now maps
with None/Diffusion/Ordered, and `tests/gif_quality` measures a gradient's 8x8
block error at 3.05 (none) / 1.87 (diffusion) / 2.48 (ordered). `export_sink`
still decodes a red-then-blue animation's second frame as `r=0 g=0 b=255`. A
local table per frame is offered by Aseprite/ScreenToGif and costs colour
blinking and size; it is now a selectable option too (the file carries real LCTs,
and a two-scene animation's per-frame error falls from 4.35 to 3.10 at 6.7 KB to
26.5 KB), with Global the default.

**Advanced options were ignored for a named destination.** Two real bugs:
`ExportPlanner::applyManualOverrides` required the literal target id `"custom"`,
but the form's custom target carries an EMPTY id, so every manual override the
form produced was silently dropped; and for a fixed destination it returned
before reading the codec's own number at all. Both are fixed: a custom target is
recognised by empty OR `"custom"`, and a fixed destination applies the codec's
CRF/quality knob (or its bitrate where the codec has no CRF). `tests/export_form`
now asserts the CRF reaches `generic.video`'s plan and the bitrate reaches
`discord.sticker`'s. And the **container is now selectable too**: a named
destination is a preset, so its own format is the default and another compatible
format can be chosen, with a visible warning that the destination expects its own
and may reject the file (`ExportPlan::formatOverridden`/`formatExpected`). The
artifact class is preserved: a video stays a video, a still stays one image. That
is the professional model (Format next to Preset), not a hidden lock.

**Estimated file size.** `ExportSummary` already stated an estimate, but only
where the encoder was given a rate; the old duration was rounded to whole seconds
first, so a 0.25 s clip projected `0 KB`. The product now uses the real duration
(the same `tests/export_form` case reads `36 KB estimated` for a 1200 kbps,
0.25 s clip). A CRF export still states no estimate, deliberately: there is no
rate to project from, and a fabricated number is the false precision the panel
exists to remove.

## The shape, named

The window is closest to a **delivery/publish surface** (choose a target, decide
the deliverable, see progress, hand off the result), not to a single encoder
settings modal. Its form grammar is the desktop settings model — one label
column, one field column, a disclosure for the advanced rows — not a web form.
That distinction is the structural comparison; the feature count is not.

## Verification used for this audit

- `tests/form_layout`: the page loads at the minimum window, the three sample
  tiles have an image and a caption each, the rows do not overlap, the content
  does not overflow, and the File field, summary, a label and a button resolve to
  `theme.fontBody`/`fontLabel` against a known base font. The same gate maps the
  right edge of every scrolling page's list/scroller and its bar into page
  coordinates and fails under the 8px gutter (destination, settings, queue,
  result), asserts a single sampled frame does not repeat its caption in the
  heading, and reads the result page in all its shapes: a single-file success
  (no repeated summary, the folder stated), a sequence (the counting sentence),
  a failure (the encoder's sentence), a cancellation (the state word and
  "nothing was written") and a fileless ok result (its sentence survives).
- `tests/media_exporter_e2e` 13b: `beginPreview` caps the target at 48px in the
  gate, keeps the plan's aspect, and its frame's mean colour is within 16/255 of
  the full-size render scaled down (measured 0.33 on `e2e_stage`).
- `tests/destination_picker`: every destination states a non-empty artifact
  detail (0 of 66 without one) and the custom-format row states none.
- `tests/gif_quality`: a gradient through the real encoder; 8x8 block error
  3.05 (none) vs 1.87 (diffusion) vs 2.48 (ordered), byte-identical repeats.
- `tests/export_job`: the live frame's cadence, device-pixel box and aspect.
- `tests/export_form`: the hidden format override (WEBM, warning, clearing it)
  and the PNG-to-JPEG still override; the fixed-destination CRF/bitrate. §6d:
  the audio sample-rate/channel override, its destination-contract warnings and
  the unsupported-rate refusal. §6e: rate control, profile/level/keyframe,
  two-pass, colour space/range and the maximum-bitrate ceiling reaching the plan;
  the bitrate-mode refusal; the stale-value notes; the destination note moving to
  the base view (and an UNVERIFIED note still warning).
- `tests/media_exporter_e2e` 13a: a named `generic.video` export with a WebM
  override writes a real WebM (`format_name=matroska,webm`).
- `scripts/gui/probe_live_preview.sh`: live frame area **7,911** differing
  pixels between screenshots 1.5 s apart; the `AE_EXPORT_LIVE_PREVIEW=0` control
  **0**; same 9-11 s export duration within run-to-run spread. The control reads
  0 because the progress page is still (fixed transient block, fixed height).
- `tests/video_encoder_controls`: the encoder controls against the FILE —
  profile High / level 41 in the bitstream, a 25-frame GOP with 2 keyframes, full
  white 255 vs limited 235, BT.709 red 63 vs BT.601 81, two-pass statistics for
  x264/x265/vpx, and a 300 kbps ceiling at 373 vs 1,979 kbps uncapped.
- `tests/export_queue`: queue rows, statuses, action sets, in-place retry,
  pause/resume (nothing starts while paused), reordering and the run order,
  clearPending, clearFinished, the result hook and the model's move/pause roles.
- `scripts/gui/probe_export_advanced.sh`: the rate-control switch, the maximum
  bitrate only in Quality mode, profile/level/keyframe/colour rows, the audio
  rows hidden on a silent project, and the inline "Set a target bitrate" refusal.
- `scripts/gui/probe_export_heights.sh`: the window's height per page (settings
  768 vs result 346), the last control 34 px above the card bottom, and Export
  again restoring 768.
- `scripts/gui/probe_export_queue.sh`: two real queued exports, pause/resume, a
  retry writing a third file, the actual written names, Show output, remove, and
  the close question: two jobs staged under a pause raise the plural question,
  "Keep exporting" keeps both the window and the staged rows, and "Stop and
  close" closes and writes no file.
- The whole Debug suite on the final tree: **106 targets, 0 failures**.
- `scripts/gui/probe_export_card`: both window paths in one gate. Without a
  compositor the card is a 24-bit window whose centre is the dark list in the
  ROOT capture (not merely "a window exists" - the broken version was viewable
  and accessible while invisible in the capture); with picom and
  `AE_EXPORT_CARD_ALPHA=1` the card is a 32-bit window and is composited. Both
  screenshots are asserted, and Close closes both.
- `scripts/gui/probe_dest`, `probe_export_surface`, `probe_overwrite`,
  `probe_export_validation`, `probe_result_cap`: the real app, screenshots in
  `build/shots/`; every probe asserts what it opened and that the result is not a
  black frame.
- A grep of `src/gui/qml/` for `font.pixelSize`, `font.family` and
  `font.pointSize`: zero. A grep for `renderType`: zero.
- The screenshots cited: `build/shots/dst_00_destination.png`,
  `surface_01_base.png`, `surface_03_policy.png`, `ow_01_settings.png`,
  `ow_02_confirm.png`, `ow_03_result.png`, `cap_01_result.png`,
  `progress_01_exporting.png`, `card_01_fallback.png`,
  `card_02_composited.png`, `adv_01_rows.png`, `adv_03_bitrate.png`,
  `queue_01_one.png`, `queue_03_done.png`, `queue_06_close_question.png`,
  `heights_03_result.png`,
  `exportbg_on_form.png` (the three-tile preview from a real 600-frame project:
  frames 1/301/600 with the "Frames 1 to 600" range heading);
  `probe_dest` also captures the long-list state after scrolling
  (`dst_01_destination.png`) and the destination note open on the base view
  (`dst_03b_note.png`).

## Comparison to professional software, on craft rather than features

The comparison is against what these tools actually document, not a generic
"professional". Each is judged on its merits:

**Adobe Media Encoder** — its Export Settings dialog puts a **video preview**
on the left with Source / Output / Compare tabs and a timeline (playhead, In/Out)
and the settings on the right; the top of the settings is format, preset,
output name, and a **Summary** (resolution, frame rate, codec, estimated file
size). Encoding is a **Queue** panel with per-job progress bars; presets are a
browser; watch folders automate it. *Merits:* preview, queue, presets, progress,
a summary that answers "what will this be". *Demerits:* a dense settings wall, a
separate application, native rectangular chrome, no delivery-first language.
Sources:
https://helpx.adobe.com/media-encoder/desktop/encoding-and-exporting/export-settings-reference.html
and https://helpx.adobe.com/media-encoder/desktop/encoding-and-exporting/encode-export-video-audio.html

**DaVinci Resolve (Deliver page)** — a dedicated page whose **Viewer shows
exactly how the output will look** with the current settings, a Render Settings
panel with a scrollable **preset** row, a Deliver-page timeline for In/Out, and a
**Render Queue** where every job carries its own range and settings, with job
details, Start/Stop and progress. *Merits:* the strongest output preview, queue,
per-job settings. *Demerits:* a whole workspace rather than a focused export
step; heavy. Source:
https://ltbits.github.io/davinci-resolve-manuals/DR18/DR18-RM14-Deliver.pdf

**HandBrake** — a separate **Preview** window with Position/Duration controls
and a live preview encode with playback, plus a **Queue** window with jobs and
Start/Stop. *Merits:* the preview is an explicit, focused test of the settings
before the full encode; queue; presets. *Demerits:* utilitarian UI, no delivery
language. Sources:
https://handbrake.fr/docs/en/latest/workflow/preview-settings.html and
https://handbrake.fr/docs/en/latest/advanced/queue.html

**What that means for this window**

- **Preview is not an optional nicety.** All three document it. This window now
  has a filmstrip drawn by the export renderer itself, plus a poster on the
  progress page, so the settings page answers "what will this file contain"
  before the settings are committed. It is a sample, not a playback monitor:
  Media Encoder's and Resolve's viewers scrub; ours does not.
- **A queue is a different surface, not a button.** These tools put it in a
  panel/page. This window now has a **Queue page** over the shared
  `ExportQueue`: per-row state and Cancel/Remove/Retry, pause/resume, reorder
  and Show output, with "Add to queue" on the settings page. Its boundary is
  stated and consented to: a queued job cannot outlive the window (that needs a
  document snapshot), so closing with unfinished work ASKS first and the
  confirmed answer stops the jobs, waits for the worker's report and closes.
- **None of them uses a decorative middot/em-dash summary.** Adobe uses a labeled
  Summary block; Resolve and HandBrake use labeled fields. This window's
  decorative separators are removed; the remaining comma list is a sentence, and
  a labeled facts block is the next step toward Adobe's Summary.
- **Their chrome is native/rectangular** (Media Encoder, HandBrake) or a page
  (Resolve); none is a modal over a canvas. This window is a modal over a canvas,
  so it needs more de-emphasis than a page: the main window dims to 150/255, and
  the window is a frameless 8px card with a shadow and its own close/drag/resize
  affordances. The choice is deliberately the *floating* grammar (the app's
  popups and confirmation cards), not an imitation of the native frame.
- **What this window does better than all three:** it asks for the destination
  first and states the deliverable in plain language; validation is inline and
  field-addressed; the result is a verified handoff with the limit and the log.
  Those are the parts to keep while taking their preview and queue.

## Verdict

The export window holds up on the craft criteria that can be judged from the
surface **and** on the three work items the earlier verdict named. The evidence
is the screenshots and the gates that can see the difference between a control
that exists and a control a person can use.

The matrix, with the unmatched column stated rather than excused:

| area | this window | the researched tools | unmatched |
|---|---|---|---|
| Delivery-first base view | destination card, plain-language summary, inline validation | Media Encoder's Summary, HandBrake's presets, Resolve's format rows | — (the plain-language sentence is this window's own) |
| Preview | filmstrip from the export renderer + a 10 Hz live still on the progress page | scrubable viewers (Media Encoder, Resolve), a preview encode with playback (HandBrake) | no scrubbing, no audio audition |
| Queue | a page in this window over the shared one-at-a-time queue: state, Cancel/Remove/Retry, pause/resume, reorder (buttons AND a drag handle), Show output | Media Encoder Queue, Resolve Render Queue, HandBrake Queue | cannot outlive the window (needs a document snapshot) |
| Presets | the destination catalogue (seeded container/codec/size/caps/notes), remembered per-project prefs, and USER presets: the deliverable's settings saved under a name for the destination, applied from the base view, with a "(Modified)" state, deletion, and portable JSON files (the .epr/exported-JSON analogue; the envelope names format, version and destination) | user presets/browsers (Media Encoder, HandBrake), render presets (Resolve) | a preset is scoped to one destination and deliberately does not carry the file name, folder, range or overwrite policy |
| Advanced options | format override, audio bitrate/rate/channels, quality/bitrate rate control, profile/level, keyframe interval, two-pass, colour space/range, max bitrate, size cap | the same families, with per-codec spellings | hardware-encoder profile/level/colour spellings, HDR |
| Size estimate | only when the encoder's rate is known (bitrate mode) | Media Encoder estimates only from a constant bitrate; HandBrake removed target size; Resolve shows volume use after render | no estimate for CRF, by the same evidence they rely on |
| Preset description | the chosen destination's note as an "About X" disclosure on the base view, and in the row's accessible name | Adobe's Comments live in the preset's settings; HandBrake/Resolve use names only | none of the three has a browser description pane; neither does this window |
| Result | verified handoff: written file, size, duration, folder, cap/fit, warnings, log, Show/Play/Again | per-tool result panes/queue rows | — |
| Window composition | a frameless 8px card with a shadow over the dimmed canvas; the close question is a modal card over it | native rectangular chrome or a full workspace page | — (a deliberate grammar, documented) |

Still not matched, and named as such: a queue that outlives the window, HDR,
scrubbing/audio in the preview, and profile/level/colour only for the software
H.264/H.265 wrappers whose option spellings are verified.

The preview is a **filmstrip sample** plus a 10 Hz live still, not a playback
monitor: no scrubbing, no audio. That is the honest state of the "best of all
worlds" the comparison asks for, and it is the one capability none of the three
exactly matches either (theirs scrub; ours samples the frames the encoder
already has).

## The 2026-11-19 pass: what closed, and the evidence

This pass closed the verdict's work items and the pre-refactor reports:

- **Queue page** in the window over the shared one-at-a-time queue, with per-row
  state, Cancel/Remove/Retry, in-place retry, pause/resume, reorder for waiting
  rows, the actual written name and a Show-output action. `probe_export_queue` runs two
  real exports from the list (two H.264 files), retries one (a third file), and
  removes a row.
- **Per-page heights** with the deterministic gates named above, removing the
  airy result page.
- **Destination descriptions** decided by evidence, not by taste: the chosen
  row's note is shown where Adobe shows its Comments — on the settings page, on
  the BASE view as an "About X" disclosure (technical notes stay under
  Advanced → Details) — not in the browser. The audit's earlier claim that Adobe's and Resolve's browsers state a
  preset's terms before selection was not supported and is corrected here.
- **GIF quality**: median-cut palette, dithering and real per-frame local colour
  tables as an option; an opaque Local export writes each frame's changed
  rectangle with a trimmed table (Aseprite/ScreenToGif's shape), measured at the
  file level: a moving sprite is 4,074 bytes against 35,680 for full frames
  (`tests/gif_quality`).
- **Advanced options**: format override for named destinations, audio
  rate/channels/bitrate overrides with the destination-contract warning, rate
  control (quality/bitrate), profile/level, keyframe interval, two-pass, colour
  space/range and a maximum-bitrate ceiling — each verified against the encoded
  FILE, not the option dictionary.
- **User presets**: the deliverable's rows saved under a name for the
  destination (QSettings, per destination), applied from a Preset row on the
  base view, with "(Modified)" in the combo's own value when a row no longer
  matches, an in-window save question with inline validation, deletion, and
  portable JSON import/export (the envelope names its format, version and
  destination; a foreign or malformed file is refused), in-place update when the
  save question keeps the selected name, a delete question (the safe answer
  carries the accent), and a keyboard-operable overflow menu (focus on open,
  arrows, Return/Escape). The file name, folder, frame range and
  overwrite policy are deliberately not part of a preset.
  Gates: `export_form` (save/apply/modified/duplicate/delete, persistence across
  models, and the file round-trip/refusals), `form_layout` (the row and its
  state, and the menu's open/focus/Down/Return path), and `probe_presets` (the
  real window: save, edit, apply, delete with its question, the file menu).
- **No size estimate for CRF**, because Adobe's own reference says its estimate
  is "a constant bit rate video" and it "does not work particularly well with
  variable bit rates", HandBrake removed target size as inaccurate, and Resolve
  shows only a volume-space projection.

### The visual pass after the feature pass

The screenshots the feature pass left behind still showed four craft defects
that "it works" does not excuse:

- **The scroll bar sat on the content edge.** The bar's lane began exactly where
  the form/list content ended, so every field's right edge touched the pill and
  the destination rows' artifact labels ("WEBM", "MKV") ran into it — the
  reported "scrollbar shows up over the fields". All four scrolling pages
  (destination, settings, queue, result) now keep the bar as a PAGE child and
  reserve the same 8px gutter beyond the lane.
  This is gated geometrically, not by eye: `form_layout` maps the list/scroller
  right edge and the bar's left edge into page coordinates on every page and
  fails under the 8px gutter. The destination page is loaded with the real
  `DestinationListModel`.
- **The result page said everything twice.** "Exported probe_export.mp4 (1 KB)",
  then the name, then "1 KB, <0.1 s". A single-file success now states the name,
  the numbers and the FOLDER (the fact "Show in folder" would reveal anyway); the
  sentence remains for failures, cancellations and sequences, where the title
  alone cannot say it.
- **Closing the window silently stopped the queue.** The old `reject()` cancelled
  the running job and dropped the waiting ones the moment Close was pressed, with
  no question — one click could destroy a staged queue. It now raises a modal
  question ("Stop exporting?" / "Keep exporting" / "Stop and close") whose safe
  answer keeps both the window and the job. `probe_export_queue` stages a job
  under a pause, closes, keeps it, closes again, stops it, and asserts the job
  wrote no file behind the editor's back. The queue still cannot outlive the
  window (that needs a document snapshot); the difference is now stated and
  consented to, not silent.
- The composition of the base view's preview: a single sampled frame no longer
  repeats its own caption in the heading ("Frame 0" appeared twice); the range
  phrase is reserved for strips where it adds the sampled RANGE.

## The seven requirements, in one table

Each row is the requirement, what was built, where it fails if the behaviour
regresses, and the measured evidence.

| # | requirement | built | gate | evidence |
|---|---|---|---|---|
| 1 | GIF per-frame local colour tables, Aseprite/ScreenToGif-class | `media::GifEncoder` median-cut palette, dithering None/Diffusion/Ordered, `PaletteMode::Global/Local`; Local writes each frame's CHANGED RECTANGLE with a trimmed table (own GIF muxer + LZW); Advanced's "Colours" names the table size (2–256, Auto), the Photoshop Colors / ScreenToGif Max colors control | `gif_quality` (image descriptors, rectangles, tables), `export_sink` (plan palette=4 → ≤4 decoded colours), `export_form` §GIF, `form_layout`'s GIF rows | moving sprite 35,680 → 4,074 B (error 3.22); two-scene error 4.35 → 3.10, 0 vs 11 LCTs, 6,668 → 21,057 B; gradient 8x8 block error 3.05/1.87/2.48; still hold 1 descriptor; 2-colour exact; 256-colour noise 10.38; byte-identical repeats |
| 2 | CRF/VBR size-estimate evidence | an estimate only when the encoder's rate is known (bitrate mode) | `export_form` (36 KB for 1200 kbps, 0.25 s); the research note's source table | Adobe's estimate is a CBR model and "does not work particularly well" with VBR; HandBrake removed target size; Resolve shows volume use only |
| 3 | audio sample-rate/channel overrides with the contract warning | `ExportRequest` overrides; planner precedence; Advanced rows; the format's warning model | `export_form` §6d, `media_exporter_e2e` §11b (ffprobe `44100 Hz, 1 ch`), `probe_export_advanced` | an unsupported rate is refused; a pinned destination's contradiction warns |
| 4 | codec profile/level, keyframe, two-pass, colour | `EncoderOptions`; rate control Quality/Bitrate; profile/level; keyframe; two-pass; colour space/range; max bitrate | `video_encoder_controls` (37 checks against the FILE), `export_form` §6e, `media_exporter_e2e` §11c, `export_cap`, `probe_export_advanced` | profile High/level 41; 25-frame GOP → 2 keyframes; white 255 vs 235; 709 red 63 vs 601 81; 373 vs 1,979 kbps capped |
| 5 | a queue page in the window over the shared queue | `ExportQueueModel` + `ExportQueuePage` over `ExportQueue`; state, Cancel/Remove/Retry, pause/resume, reorder by buttons AND drag, Show output; the close question | `export_queue` (order + `moveTo` refusals), `probe_export_queue`, `probe_queue_drag` | two real exports + a retry file; staged jobs kept then stopped with no file written; a dragged waiting row swaps and stays swapped |
| 6 | per-page card heights, no airy result | `requestPageBodyHeight`, per-page `naturalHeight`, fixed progress block, result scrolling | `probe_export_heights`, `form_layout`'s per-page heights | settings 768 vs result 346, last control 34 px above the card bottom; progress 420, compact result 177, warning 247, queue 200/478 |
| 7 | destination row descriptions by evidence | the chosen destination's note as an "About X" disclosure on the base view, exposed to assistive technology; no browser pane | `export_form` (note, no duplication, UNVERIFIED warning survives), `probe_dest` (the note painted: 23,827 pixel-equivalents) | the research found no description pane in any of the three browsers |

## The 2026-11-20 pass: GIF rectangles, presets, queue drag

- **GIF Local mode writes changed rectangles with trimmed tables.** The shared
  gif muxer cannot express either a per-frame rectangle or a table under 256
  entries, so this path is a small muxer of our own around the palette mapping:
  header, offset descriptor, GIF LZW, trimmed tables. Measured by
  `gif_quality`: a moving sprite is 4,074 bytes against 35,680 for full-frame
  tables (8.8x), a two-scene worst case is 21,057 against the global table's
  6,668 at 3.10 vs 4.35 error, five identical frames write ONE descriptor with
  the held delay, two colours survive exactly, 256-colour noise (which resets
  the LZW dictionary) decodes at 10.38. A live 51-frame export through the
  window with Palette=Local wrote 51 images / 50 LCTs / rectangles, 115,853
  bytes, byte-identical to the headless encode (MD5
  3e9d6b897ce4ca64df17fb3c5bf651e7). Transparent exports and user palettes keep
  the full-frame path (a GIF cannot erase a pixel by drawing transparency).
- **User presets**, with a JSON file form: the base view saves the deliverable's
  settings under a name for the destination, applies them back, says
  "(Modified)" in the combo's own value when a row drifted, deletes behind a
  question, and exports/imports an envelope that names its format, version and
  destination (a foreign/malformed/newer file is refused; a duplicate name is
  numbered). The menu is keyboard-operable. Gates: `export_form`,
  `form_layout`, `probe_presets`.
- **A queue row reorders by drag as well as buttons** (`ExportQueue::moveTo`,
  refused across the running/finished rows). Gate: `probe_queue_drag`
  (accessible extents before and after the drag) and `export_queue`'s order
  plus refusal checks.
- **The running-close path was measured manually** on a 51-frame project with a
  fit loop in progress: Close asks, "Stop and close" closes, and no output file
  is left. The waiting-job path is the committed `probe_export_queue` gate; a
  committed running-job gate would need a multi-frame fixture.

## The 2026-11-20 second pass: the palette number, the fit seed, the page layout

This pass re-opened the professional comparison on the GIF and rate-control
controls, and fixed a layout defect the probe sweep could not see because it read
the form through the accessibility tree rather than geometry.

- **A GIF names its palette size.** Advanced's "Colours" (2-256, Auto) is the
  control Photoshop calls Colors and ScreenToGif calls Max colors (evidence in
  `pro-export-research.md`). It writes the same `palette` encoder option the fit
  loop uses. The form now stores the encoder KEY with the label (`crf`,
  `quality`, `palette`) instead of guessing it from the label, and a knob change
  clears the number so a GIF's 64 cannot become a video's CRF 64.
  `export_form` pins the fixed and custom destinations, the range, Auto, and the
  knob-change clear; `export_sink` proves the plan's number reaches the encoder
  (twelve stripes through a 4-colour table decode to at most four colours, where
  the default would keep twelve); `gif_quality` already measured the encoder
  knob itself.
- **A named number cannot outlive the choice that ends it.** Picking a quality
  bucket reset the member but left `spec.manualEncOptions`, so the plan kept
  applying the number the combo no longer showed; the bucket selection clears
  the spec now. `export_form` pins both the bucket clear and the knob clear.
- **The fit loop starts at the user's setting.** It seeded every capped export
  at the quality table's best: a named 64-colour palette was raised to 256
  whenever the larger file fit, and a named CRF 30 became 19. The seed is now
  `plan.config.encOptions[knob]`, clamped to the table range, and the ladder runs
  from there to the floor; a cap degrades a setting, never improves it.
  `export_cap` pins a named CRF 30 that fits: exactly one attempt, at 30.
- **Intra-only codecs offer no bitrate.** APNG/ProRes/FFV1 ignore a rate; the
  form wrote one into the plan and the summary projected a size from it (the CRF
  export estimate the panel deliberately never states). The rate row, the plan's
  `bitrateMode` and `applyManualOverrides` now share
  `encoderHasRateControl`/`plan.bitrateMode`; the summary's estimate requires
  bitrate mode. `export_form` pins an H.264 rate export (with the estimate) and
  an APNG video (no row, no rate, no estimate).
- **Advanced is built lazily, and the form has no horizontal range.** The
  section was a ColumnLayout child that was INVISIBLE when the page was built;
  Qt Quick Layouts does not reposition such a child when it becomes visible, so
  it stayed at y=0 with its content width and overlapped the base rows (measured:
  the section at y=0, width 337, and the content height unchanged 583 -> 583).
  The body is now a Component instantiated by a Loader in an overlay positioned
  from the disclosure's own geometry, and the Flickable's content height includes
  it (measured: 583 -> 915). `contentWidth` is the viewport - no horizontal
  scrollbar over the fields - and `form_layout` now scans every visible leaf
  control's right edge instead of comparing a content width that could not
  report the defect.
- **The right-edge scan found three real overflows**, all fixed: the checkbox
  label's delegate width plus the control's own x put "Transparent background"
  12px past the page (`AeCheckBox` now anchors the label's right and elides);
  the preview strip's three rounded 174.7px tiles became 175+175+175 + 16 = 541
  in a 540px row (the tile width is floored per tile now); and the File row's
  400px implicit text field set the whole grid's preferred width above the
  viewport (a preferred width of 200 with `minimumWidth: 0` lets it fill the row
  and shrink under a long path). `form_layout`'s two geometric checks are the
  gate.
- **The base form's label column was shifted, and the screenshots prove it.** The
  preset-error row paired an always-visible EMPTY label with a Text that is
  hidden almost always; a GridLayout gives a hidden item no cell, so the row kept
  one item and every following pair moved over: the File/Size/Quality labels sat
  in the FIELD column at the right of their controls (visible in the pre-fix
  `qual_01_base.png` and `dst_04_advanced.png`). Removing the placeholder and
  spanning the error Text across the row restores label-left (measured: File
  label right 104, field left 116). `form_layout` gates that relation for the
  File row; a future row with a half-hidden pair fails it.
- **A GIF's settings strip is the palette-mapped sample.** `ExportPreview` runs
  the samples through `media::GifEncoder::previewFrame` with the plan's table
  size, dither, Global/Local scope and custom palette, and the strip states the
  palette is built from those samples (Local and custom palettes have their own
  sentences). The palette settings joined the preview's render signature. Gate:
  `gif_quality` proves the Global preview and the encoded frame differ by
  **0 pixels**; a Local preview stays inside its table (48 of 64 colours). Live:
  the pagedoll at Twitch emote shows three quantised samples and a tile of
  exactly 256 colours (`build/shots/gif_preview_palette.png`).
- The window still opens Advanced through the disclosure and the keyboard path;
  `probe_export_advanced` reads the rows through AT-SPI after the change.

## Final verification (2026-11-20, the first closing pass)

Everything below was run on the FINAL source of this pass, after the last QML,
C++, translation and test edits:

- **Full Debug suite: 106 targets, 0 failures** (`scripts/run_suites.sh Debug`,
  exit 0).
- **All 17 export GUI probes**: `probe_export_advanced`, `probe_live_preview`,
  `probe_export_heights`, `probe_export_queue`, `probe_export`,
  `probe_export_surface`, `probe_export_validation`, `probe_export_card`,
  `probe_exportbg`, `probe_dest`, `probe_overwrite`, `probe_quality`,
  `probe_reexport`, `probe_result_cap`, `probe_still`, `probe_presets`,
  `probe_queue_drag` — the sweep is what this doc reports when it is green.
- **The same 17 probes also pass against the RELEASE build** (the whole tree
  built at `-O2`, `AE_APP=build/src/gui/Release/AnimeEffects`), and the three
  focused gates run as Release binaries too (`form_layout` 89 checks,
  `export_form`, `export_queue`: 0 failures). The window is not a Debug-only
  artifact; the live preview measured 7,910 differing pixels there against the
  same 0-pixel control.
- **The full Release suite also passes: 106 targets, 0 failures**, so both
  configurations are green on the same source.
- `form_layout`: 106 checks, 0 failures, including the four 8px scroll gutters
  (destination, settings, queue, result), the result shapes (single-file,
  sequence, failure, cancellation, fileless-ok), the single-tile preview heading,
  and the typography tokens against a known base.
- `export_form`: 0 failures, including the punctuation rule (the summary carries
  no decorative middot or em dash), the audio layout overrides' contract
  warnings, the encoder controls, and the GIF dither/palette wiring.
- i18n: `check_tr_contexts.py` and `gen_export_targets_i18n.py --check` pass; the
  six new strings (plus "Stopping the export…") are translated in es/ja/ko/ru/zh
  and lreleased.
- The final screenshots were regenerated by that probe run: `presets_00_dialog`,
  `presets_02_modified`, `queue_06_dragged`, `dst_00_destination`
  (the artifact labels clear of the scroll bar), `qual_02_advanced` (the 8px form
  gutter), `exp_01_result` (name as the page's subject, one statement of its
  facts, the folder), `queue_06_close_question` (the plural close question),
  `exportbg_on_form` (the three-frame preview from a 600-frame project).

**Final self-audit (second pass).** Re-reading the surface against the three
researched tools found four more implementable gaps (the GIF palette number, the
bucket's stale manual option, the fit loop's seed, and the Advanced layout), all
closed above with a gate. What remains is named rather than hidden: a queue
cannot outlive the window without a document snapshot; HDR is outside the 8-bit
SDR pipeline; the preview is a 10 Hz still with no scrubbing or audio (the goal
keeps it so); profile/level/colour are claimed only for the software H.264/H.265
wrappers whose option spellings this machine verifies; and a GIF offers Global
and Local tables but not GIMP's/Aseprite's interlace or an explicit finite repeat
count. Interlaced GIF is a modem-era progressive-render flag with no size or
quality win (Aseprite's own community answer calls it obsolete), and a finite
repeat is a rare delivery choice whose absence is stated, not disguised: the
Loop row is the Aseprite/GIMP "animation loop" answer (loop forever or play
once), while GIMP's numeric repeat field and ScreenToGif's repeat count are the
more granular form a future pass can add without changing the file model.

## Verification of the second pass (2026-11-20, final exporter source)

- **Full Debug suite: 108 targets, 0 failures** (`scripts/run_suites.sh Debug`,
  exit 0).
- **All 17 Debug export probes green** (the same list as the first pass), on the
  build that carries the lazy Advanced section, the GIF Colours field, the fit
  loop's named seed, the base form's corrected label column and the checkbox/
  preview/File-row width fixes.
- **Full Release suite: 108 targets, 0 failures** (`scripts/run_suites.sh
  Release`), and **all 17 export probes green against the Release binary**
  (`AE_APP=build/src/gui/Release/AnimeEffects`).
- `form_layout`: **114 checks, 0 failures**, including the two new right-edge
  scans, the GIF row heights (the palette-size field and its neighbours are all
  24px) and the File label's left-of-field relation.
- `export_form`: 0 failures (the GIF palette number, the bucket clear, the knob
  clear, the rate-mode summary); `export_cap`: all checks (the named CRF seed);
  `export_sink`: all checks (the plan's palette=4 reaches the encoder);
  `gif_quality`, `persist_state`, `media_export_target`: 0 failures / all pass.
- `object_tree_panel`: the folder double-click expands/collapses and a layer's
  double-click renames (the reported folder issue's gate), all checks.
- The final screenshots were regenerated by that probe run: the settings form
  now shows its labels in the left column (`dst_03_settings`, `qual_01_base`),
  the Advanced section's rows, the three-frame preview, the presets row and the
  queue drag.
