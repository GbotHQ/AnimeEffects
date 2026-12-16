# What professional exporters actually do: GIF colour and advanced options

> **Status note (2026-12-16):** Historical research note; the implemented product contract and final UI/test state are recorded in `export-product-decisions.md` §7.

This note exists because two claims were made on evidence that did not support them.
It records what the documentation actually says, judges each tool on that behaviour,
and names the decisions this project takes from it. "Professional" is not the
argument; the documented behaviour and its measured trade-offs are.

## GIF colour: what the format allows, what the tools do

GIF supports a **global colour table** for the animation and an optional **local
colour table per frame**. Both are legal. Tools differ, and the difference has a
quality cost either way:

- A **global palette** keeps colours stable across frames and compresses better
  (one table, repeating colours). It loses colours that are rare over the whole
  animation.
- A **per-frame palette** follows each frame's colours more closely, at a larger
  file size and with visible colour blinking when the table changes. Aseprite
  users report exactly that flicker.

### GIMP

GIMP's own manual states the limit and its choice plainly:

> "For animated gif, this is 256 colors per frame; however, GIMP does not support
> exporting each frame with a different set of 256 colors."

That is a professional tool choosing a **global palette** for animation and
documenting it. GIMP's GIF export dialog (3.2) exposes interlace, comment, loop
count, per-frame delay and **frame disposal** (replace/combine), not a palette
mode. The palette comes from the image's indexed mode; its manual documents
Floyd-Steinberg and "positioned colour dithering", noting the latter "is well
adapted to animations".
Sources: https://docs.gimp.org/en_GB/gimp-stuck-export-gif-colors-changed.html,
https://docs.gimp.org/3.2/en/file-gif-export.html,
https://docs.gimp.org/en_GB/gimp-image-convert-indexed.html

### Adobe Photoshop

Photoshop's GIF options are the most explicit about the two axes:

- **Colour reduction:** Perceptual, Selective (default), Adaptive, Restrictive
  (Web), Custom. The scripted `GIFSaveOptions` palette enum names
  `LOCALPERCEPTUAL`, `LOCALSELECTIVE`, `LOCALADAPTIVE`, and the Master variants.
  A local palette is built from the image, a master palette from all open
  documents.
- **Dithering:** None, Diffusion (error diffusion), Pattern, Noise, with an
  amount from 1 to 100. Adobe's own docs say continuous-tone gradients "may
  require dithering to prevent colour banding".
- Transparency and matte are separate choices.

The palette is a **single table for the image** (the Local/Master distinction is
per document, not per animation frame). Photoshop does not document per-frame
tables for an animated GIF.
Sources:
https://helpx.adobe.com/photoshop/desktop/adjust-color/color-modes/conversion-options-for-indexed-color-images.html,
https://documentation.help/Photoshop-CS5/pc_GIFSaveOptions.html

### Aseprite

Aseprite's own GIF encoder comment is the clearest description of the per-frame
route:

> "For RGB sprites the palette is created on each frame depending on the updated
> rectangle between frames, i.e. each to new frame incorporates a minimal
> rectangular region with changes from the previous frame, we can calculate the
> palette required for this rectangle and use it as a local colormap for the
> frame..."

So Aseprite uses **local colour tables per changed rectangle** for RGB sprites,
and a global table for indexed sprites (or an opt-in preserve-palette-order path).
Its GIF export dialog itself offers only interlace, loop and "preserve palette
order". Dithering is not a GIF-export option; it is a step in converting the
sprite to indexed mode (ordered/Bayer or Floyd-Steinberg). Users are told to
convert through Indexed mode with dithering first.
Sources: https://aseprite.org/docs/exporting/,
https://github.com/aseprite/aseprite/blob/main/src/app/file/gif_format.cpp,
https://aseprite.org/docs/cli/

### ScreenToGif

ScreenToGif exposes both choices and documents the cost of the old default:

- The embedded encoder has a `UseGlobalColorTable` setting. Its author, in a
  colour-reduction issue, confirms the old global table was built from **only the
  first frame**: "If a new color appears on any other frame, the color will look
  off-tone/strange." That is the failure mode the "palettised once" report
  describes.
- Its FFmpeg preset default is
  `-lavfi palettegen=stats_mode=diff[pal],[0:v][pal]paletteuse=new=1:dither=sierra2_4a:diff_mode=rectangle`,
  i.e. **per-frame palettes on changed rectangles**, with error-diffusion
  dithering.
- Its KGySoft encoder offers Octree, Median Cut, Wu and neural quantizers and
  Floyd-Steinberg/Atkinson/Bayer dithering, plus delta-frame and transparent-region
  optimisation.

Source: https://github.com/NickeManarin/ScreenToGif/wiki/Help-%E2%96%AA-Editor-%E2%9C%8F%EF%B8%8F-%E2%96%AA-Exporting-your-project-%F0%9F%92%BE-%E2%96%AA-Gif
and https://github.com/NickeManarin/ScreenToGif/issues/689

### FFmpeg (the reference implementation behind many tools)

`palettegen` is documented in its source as "Generate one palette for a whole
video stream". Its `stats_mode` is `full` by default (every pixel of every frame),
`diff` for the changed part, and `single` for a new histogram per frame. Per-frame
palettes are the `single` + `paletteuse=new=1` pair. `paletteuse`'s default dither
is **sierra2_4a**; it also offers Floyd-Steinberg, Burkes, Atkinson, Bayer and
`none`. `diff_mode=rectangle` limits processing (and error diffusion) to the
changed rectangle, which the docs say gives "less moving noise and better GIF
compression".
Sources: https://ffmpeg.org/ffmpeg-filters.html,
https://github.com/FFmpeg/FFmpeg/blob/master/libavfilter/vf_palettegen.c,
https://ayosec.github.io/ffmpeg-filters-docs/8.1/Filters/Video/paletteuse.html

### Judgement

Neither palette choice is "the professional one"; the professional tools disagree
for documented reasons:

| tool | palette | dithering | frame optimisation |
| --- | --- | --- | --- |
| GIMP | global (explicitly) | via Indexed mode, positioned/Floyd-Steinberg | disposal choice |
| Photoshop | local table for the image, master across documents | none/diffusion/pattern/noise | GIF animation path |
| Aseprite | local per changed rectangle (RGB); global (indexed) | via Indexed conversion | changed rectangle, disposal |
| ScreenToGif | both; old global from first frame was a known bug | opt-in (FFmpeg default sierra2_4a) | delta frames, clipping |
| FFmpeg | global by default; per-frame on request | sierra2_4a default | diff_mode=rectangle |

The failure the report describes is real and specific: a palette built from the
**first frame only**, as ScreenToGif's author describes. This project's encoder
already builds a palette from **all frames** (a global adaptive palette), which
is the GIMP/FFmpeg-default choice and the palettegen shape, not the first-frame
bug. What it does **not** do, and what the professional tools do, is:

1. **dither**. Its mapping is nearest-colour LUT, which bands gradients. This is
   the real professional gap. FFmpeg defaults to sierra2_4a; Photoshop offers
   Diffusion; GIMP documents Floyd-Steinberg.
2. **quantise well**. Its palette keeps the 256 most frequent exact colours. For
   continuous-tone art that spends the whole palette on near-duplicates. Photoshop
   uses Perceptual/Selective/Adaptive; Aseprite and ScreenToGif use Octree/Median
   Cut; FFmpeg uses an adaptive range-box (median-cut-like) histogram.
3. **name the table size**. Photoshop's Save for Web has a **Colors** field
   (2-256); ScreenToGif's embedded encoder has **MaximumNumberColor**
   (`Max colors`, default 256) and its KGySoft presets expose `PaletteSize`;
   GIMP's indexed conversion names the **maximum number of colours**. A five-step
   quality intent is a policy, not a substitute for the number a professional
   picks deliberately - especially for a size-capped sticker, where the palette
   is the quality lever.

A per-frame/local palette is a legitimate option (Aseprite, ScreenToGif), but it
is not the only professional answer and it costs size and stability. The decision
here is a global palette with a real quantiser and dithering, plus an Advanced
dither choice and a named palette size; the local table per frame is offered too,
with its cost measured (see "What this evidence changed").

## Advanced export options: the documented model

The claim that this dialog "matches the researched exporters" was not supported.
All three of the tools below let the user choose the **format** independently of a
preset, and all three expose audio settings:

### Adobe Media Encoder

The Export Settings dialog's top section is **Format** (the file type and codec),
**Preset** (a predefined group of settings for a platform), Output Name, video/
audio/captions toggles, and a **Summary** that includes resolution, frame rate,
codec and **estimated file size**. The Video tab has bitrate encoding (CBR/VBR,
1/2 pass), target/max bitrate, and "Match Source"; the Audio tab has codec, sample
rate, channels, sample size and bitrate. "Maximum File Size" adapts the bitrate to
a size limit. Encoding runs from a **Queue** panel.
Source: https://helpx.adobe.com/media-encoder/desktop/encoding-and-exporting/export-settings-reference.html

Key point: a **Preset** is a group of settings, not a lock on the format. The
Format pop-up remains available; choosing a different format changes which
settings the Video/Audio tabs offer.

### DaVinci Resolve Deliver

Format, Codec and Type are top-level Render Settings. Presets (Easy Setups) set a
group of values and "lock you out of settings that are not necessary for rendering
that type of media"; Custom unlocks "all conventional media rendering options".
The Video panel exposes resolution, frame rate, quality, maximum bit rate, profile,
keyframes, multi-pass, hardware encoding, HDR metadata; Advanced exposes pixel
aspect, data levels, colour-space and gamma tags. Rendering is a **Render Queue**.
Source: https://docs.imaster.org/davinci-resolve-21-manual/part-14-deliver/ch.-187-rendering-media

### HandBrake

A Preset is "a group of settings specifically tailored for the software or device";
the container (MP4/MKV/WebM) is a separate top-level choice and presets may enforce
compatibility. Video encoder/quality, audio tracks (codec, mixdown, bitrate),
filters, subtitles and chapters are all exposed. The documentation explicitly
describes presets as defaults that can be explored and changed.
Sources: https://handbrake.fr/docs/en/latest/technical/official-presets.html,
https://handbrake.fr/docs/en/latest/technical/containers.html

### What this means for this exporter

- **Format must be selectable for a named destination.** The destination row is a
  preset: it seeds the container, codec, size rule, caps and notes. Advanced may
  override the format; the page must say that the destination's contract no
  longer holds and may reject the file. Hiding the row was not parity; it was a
  design choice presented as parity.
- **Audio settings are part of the professional model.** This exporter derives the
  audio codec from the container, and Advanced exposes bitrate, sample rate and
  channel overrides; an override that contradicts a destination's pinned layout
  carries the same contract warning as the format override (`ExportPlanner`).
- **Estimated size is standard** (Media Encoder's Summary; HandBrake's presets;
  Resolve's quality controls). This exporter now states it when a bitrate is known.
- **Presets/queue**: Media Encoder and Resolve run a queue, not a single modal job.
  This project's queue is now a PAGE in the window over the shared queue (the
  Exports dock remains the record); the modal still owns the document while any
  job runs, which is the remaining structural difference, documented below. User
  presets now exist too: the deliverable's settings saved under a name for the
  destination, with a "(Modified)" state; they are per destination and do not
  carry the file name, folder or range, which is the delivery-first reading of
  the same idea.
- **Match Source**: Media Encoder has an explicit Match Source mode. This exporter's
  "Project size" size option and native fps are the equivalent; the naming differs.

The changes this evidence requires are recorded below: the format override, the
per-frame GIF palette and dither, the audio layout overrides, and the encoder
controls (profile, level, keyframe interval, two-pass, colour space/range, maximum
bitrate). The remaining differences are named rather than hidden: profile/level/
colour are claimed only for the software H.264/H.265 wrappers whose option
spellings are verified, a queue cannot outlive the window (it would need a document
snapshot), and there are no user-defined presets. See
`export-ui-audit.md`'s matched/unmatched summary.

## Estimated size at constant quality: what the three tools state

The exporter shows a size estimate only when the encoder was handed a **rate it
must honour** (a target bitrate); for a CRF export it states no number. That was
a decision, so it needs evidence. The question asked of the three tools is
narrow: *does the tool predict a file size when the user chose a constant-quality
(or otherwise rate-less) encode?*

### Adobe Media Encoder

Media Encoder does show an estimate — in the Export Settings **Summary**
("resolution, frame rate, codec, and estimated file size"). Its own reference
defines what that number is:

> "Estimated File Size is a rough estimate based on a constant bit rate video
> without audio or metadata."

and adds:

> "Neither the Estimated File Size nor the Maximum File Size values work
> particularly well with very small target file sizes, variable bit rates, or
> audio-only media."
>
> "Depending on formats, real sizes may vary significantly."
>
> "Including metadata may increase the file size beyond the Estimated File Size
> shown."

Media Encoder's H.264/HEVC rate control is **bitrate-based** (CBR or VBR 1/2
pass with a target bitrate); it has no CRF mode. So the estimate exists precisely
because there is a target rate to multiply by the duration — and for VBR it is
still computed as if the rate were constant. Jarle Leirpoll (Frame.io Insider,
"Video Bitrates and Export Myths", 2024-02-26) states the same from use:

> "Premiere Pro and Adobe Media Encoder calculate the exact size for CBR and
> estimate this as the size for VBR. You won't know until you've exported the
> file if this was a good guess or not."

Sources: https://helpx.adobe.com/media-encoder/desktop/encoding-and-exporting/export-settings-reference.html,
https://blog.frame.io/2024/02/26/video-bitrates-and-export-myths/

### HandBrake

HandBrake is the tool that made constant quality (x264 CRF, "Quality" slider) the
default choice, and it shows **no pre-encode estimate at all**. Its own guide
says why:

> "Because it takes a different bitrate to reach a given quality level for any
> given part of any movie, the output size is unpredictable and varies from
> source to source."

The maintainer's answer to the feature request for size targeting (issue #4640)
is explicit, and records that the feature was removed rather than never built:

> "You can't reliablally project file size without encoding first. Even with a
> bitrate the error margin can be high enough to make the feature useless.
> Target File size was removed from HandBrake many years ago as there are just
> too many situations where it isn't accurate enough and there were never ending
> complaints about it."

Sources: https://handbrake.fr/docs/en/latest/technical/video-cq-vs-abr.html,
https://github.com/HandBrake/HandBrake/issues/4640

### DaVinci Resolve Deliver

Resolve's H.264/HEVC options are **Quality** (automatic, quality-targeted) plus
an optional "Restrict to X Kb/s" ceiling; it has no CRF field and does not print
an expected file size. The Deliver page shows two volume figures and nothing
else:

> "Disk space currently used: Shows the amount of disk space available on the
> target volume."
>
> "Disk space used after render: Shows the new disk usage based on the specified
> range of the current session that you're rendering."

That is a disk-space projection, not a file-size estimate, and it is not
codec-sensitive: the manual documents no size figure under the Video panel.
Users on Blackmagic's forum report the figure being wrong often enough to ignore
("I don't bother with that as it never seems to give an accurate reading").
Source: https://docs.imaster.org/davinci-resolve-21-manual/part-14-deliver/ch.-187-rendering-media,
https://forum.blackmagicdesign.com/viewtopic.php?f=21&t=148560

### Judgement

| tool | rate control | pre-encode size for a rate-less encode |
| --- | --- | --- |
| Adobe Media Encoder | CBR / VBR target bitrate (no CRF) | no such mode; its estimate is explicitly a CBR model and is "rough" for VBR |
| HandBrake | CRF/QP (default), ABR, 2-pass | **none**; the tool removed target size because projection was useless |
| DaVinci Resolve | Quality (automatic) + bitrate ceiling | **none**; only a volume-space projection, not codec-sensitive |

**Decision: no estimate for a CRF export.** This is not a missing feature; it is
the behaviour all three tools exhibit, and the one tool whose estimate exists
(Adobe) documents that it is a constant-bitrate model. A number invented from a
CRF value would be false precision — the exact failure the missing-first-frame
GIF palette and "0 KB for 0.25 s" were. The estimate is shown where a rate is
known (a target bitrate), the same condition Adobe states; the destination's byte
cap is still stated as a limit, not as a prediction.

What this project does **better** than the three here, without guessing: during
a video export the sink's own byte count is a fact, so the progress page can
state bytes written so far (see "What this evidence changed" below). That is a
measured fact, not an estimate.

## How the three present a preset: name, comments, or a description pane?

The question was whether a destination row should carry a "full description".
The evidence says none of the three puts prose in the BROWSER; each carries the
preset's meaning somewhere else:

- **Adobe Media Encoder** — the Preset Browser is a **folder tree of names**, with
  search across "all columns" and a set of operations (create, alias, delete,
  import/export). Its legend has no description panel. A preset may carry a
  **Comments** field, authored in the Preset Settings dialog ("Give the preset a
  name that makes sense to you; describe it in the Comments field"), and the
  export reference describes Comments as "an optional field to add notes or
  descriptions for the export preset or file". So the description is a property
  of the preset, shown where the preset's settings are, not in the list.
- **HandBrake** — the preset list is a tree of **self-describing names**: "Very
  Fast 2160p60 4K HEVC", "Social 25 MB 2 Minutes 540p60", "Production Proxy
  1080p". The official documentation carries a table per preset and says "Select
  a Preset and explore which settings have changed" — the way to understand a
  preset is to inspect its settings, not to read a pane in the picker.
- **DaVinci Resolve** — Render Settings presets are **names** ("H.264 Master",
  "YouTube 1080p", ...); the manual explains what each one locks in prose and has
  no per-preset comment or description field in the Deliver page.

### Judgement

| tool | browser shows | where the explanation lives |
| --- | --- | --- |
| Media Encoder | name, folder tree, search | the preset's Comments, edited in Preset Settings |
| HandBrake | self-describing name | the docs, and the settings you can inspect |
| Resolve | name | the manual |

**Decision: no description pane in the destination browser.** A row states the
platform, the artifact it writes (`MP4`, `WEBM`, ...) and its own short
explanation is available to assistive technology. The **chosen** destination's
note (the catalog's `<note>`) is shown on the BASE settings view as an
"About <destination>" disclosure — Adobe's preset Comments, placed where the
preset's settings are — and the rest of the plan's technical notes stay under
Advanced → Details; the note is not repeated in both. `probe_dest` opens the
disclosure and measures the paint (23,827 pixel-equivalents changed between the
closed and open summary), because a QML Text inside a collapsed box stays in the
accessibility tree and a name lookup cannot prove it is on screen. A paragraph per row would
be the one thing none of the researched tools does, and it would push the rows
apart in a picker whose job is to be scanned.

This is also why the custom row's name is "Custom format": a preset must say
what it is in its name, as all three do.

## What this evidence changed in the tree (2026-11-19)

### GIF: one palette for the animation, a real quantiser, and dithering

The research above says a **global** palette is the GIMP/FFmpeg-default choice and
is what this encoder already did (it never used only the first frame). What it
lacked was the other half of professional GIF rendering:

- **Median-cut palette.** `buildPalette` now paints a 32x32x32 histogram over every
  frame and splits the occupied colour volume until each box is one entry. The old
  "256 most frequent exact colours" spent near-duplicates on loud regions and left
  the rest of the gradient empty. Bins are sorted by colour, split ties go to the
  lower colour, and the final palette is sorted, so the bytes are reproducible (the
  fit loop's verification depends on that).
- **Dithering.** `Config::DitherMode` is None, Diffusion (Floyd-Steinberg) or
  Ordered (8x8 Bayer). Diffusion is the default, matching FFmpeg's paletteuse
  default family and Photoshop's Diffusion; Ordered is there because GIMP documents
  positioned dithering as well suited to animation (a stable pattern does not
  shimmer between frames). `tests/gif_quality` measures a smooth gradient against
  the source:
  - per-pixel mean error: none 6.75, diffusion 8.03 (dithering trades per-pixel
    noise for a closer local average);
  - **8x8 block mean error: none 3.05, diffusion 1.87, ordered 2.48.** The low
    frequency is what the eye integrates; this is the banding the report saw.
  - two runs produce identical bytes (4229 bytes).
- **The UI exposes it**: a "Dithering" row under Advanced for a GIF, with
  None/Diffusion/Ordered, carried on `ExportRequest::gifDither` to `GifSink`.
- **Local per-frame tables are now an option** (Palette: Global/Local), and for
  an opaque animation they are written the way Aseprite and ScreenToGif write
  them: only the frame's CHANGED RECTANGLE carries pixels and a table, with the
  table trimmed to the smallest power of two the rectangle needs. The shared gif
  muxer cannot express either (libavcodec's encoder always writes a 256-entry
  table and a full descriptor), so this path is a small GIF muxer of our own:
  header, Netscape loop, GCE, offset descriptor, GIF LZW; palette mapping and the
  median cut remain the same code. A transparent animation, or a user-supplied
  palette, keeps the full-frame path, because a GIF cannot erase a pixel by
  drawing transparency over it.
  Measured by `tests/gif_quality` on the files themselves: a moving sprite on a
  still background (12 frames, 128x96) is **4,074 bytes against 35,680** for the
  full-frame table (8.8x smaller) at a mean error of 3.22/255; a two-scene
  animation whose every pixel changes is **21,057 bytes against the global
  table's 6,668** (11 local tables, frame 0 uses the global one) and its
  per-frame error is **3.10 against 4.35**; five identical frames write ONE image
  descriptor with the held 50 cs delay; a two-colour animation survives exactly;
  a 256-colour noise animation (which forces LZW dictionary resets) decodes at
  10.38/255. The output is byte-deterministic. Global remains the default
  (smaller, stable); Local is the Aseprite/ScreenToGif trade, offered rather than
  hidden.
- **The Local path costs CPU, measured.** Building a median cut and a
  nearest-colour map per frame is the price of per-frame tables: on a 60-frame
  512x512 animation (Debug build) Local takes about 12 s against Global's 1.5 s.
  The nearest-colour map is cached by palette, which is the common case (a still
  background: the live 51-frame check rebuilt the 32-colour map once). A k-d tree
  was built to make every distinct palette O(log n) and reverted: it hung one
  live export in a way the headless encoder never reproduced, and correctness
  comes before that speed. GIF is a small-format target; the cost is not hidden,
  and the fit loop is the operation that multiplies it.
- **The live path was verified end to end.** A 51-frame 112x112 project
  (animated pagedoll) through the real window with Palette=Local produced 51
  image descriptors, 50 Local Colour Tables, rectangle descriptors and a
  115,853-byte file, byte-identical to the headless encode of the same frames
  (MD5 3e9d6b897ce4ca64df17fb3c5bf651e7). The Global control for the same range
  is 2,253 bytes: this art has very few global colours, which is the trade the
  option exists for, not a defect.

### GIF: a named palette size, and a fit loop that starts where the user set it

The research above names the missing HALF of the palette controls: a professional
GIF encoder lets the author choose the table size. Photoshop's Colors field,
ScreenToGif's `Max colors` (`MaximumNumberColor`) and GIMP's maximum number of
colours are the evidence; the shipped quality buckets (256 at Best down to 8)
remain the intent, and the number is the deliberate override beside them:

- **Advanced's "Colours" (2-256, Auto).** It writes the same `palette` encoder
  option the fit loop reads, so the two cannot disagree. The form stores the
  option KEY with the label (`crf`, `quality`, `palette`): the old writer chose
  the key by comparing the display label, which would have written `quality` into
  a plan whose encoder reads `palette`.
- **Picking a quality bucket clears the named number.** Resetting the member but
  leaving `spec.manualEncOptions` in place kept applying a number the combo no
  longer showed; the clear is now part of the bucket selection, and a knob change
  (GIF to video, one codec family to another) drops it too. `export_form` pins
  both directions.
- **The fit loop starts at the plan's own number.** It used to seed every capped
  export at the quality table's best, so a named 64-colour palette was silently
  RAISED to 256 whenever the larger file fit, and a named CRF 30 became 19. It now
  seeds `best` from `plan.config.encOptions[knob]` and degrades from there; a cap
  may lower a setting, never improve it past the user's instruction. `export_cap`
  pins a named CRF 30 that fits: one attempt, at 30.
- **Intra-only codecs no longer offer a bitrate.** APNG/ProRes/FFV1 ignore a rate;
  the row wrote one into the config and the summary then projected a size from it
  (a CRF-export estimate, the number the panel deliberately does not state). The
  row and the plan's rate both follow `encoderHasRateControl`/`plan.bitrateMode`.
  Animated WebP keeps its quality knob and loses the meaningless mode toggle.

### The GIF preview is the palette-mapped sample

The settings strip used to show the RENDER's full colour for a GIF too, which
implies colours the file cannot carry. `media::GifEncoder::previewFrame` maps a
sample through the same palette build and the same dither the file will use;
`ExportPreview` applies it when the plan is a GIF and puts the palette size,
dither, scope and custom-palette path in the render signature (a loop count does
not belong there). The strip says what it shows: "Colours are quantised to a GIF
palette built from these frames."

- `tests/gif_quality` pins the strong form: with a Global palette from the SAME
  frame list, the preview image equals the encoded GIF's decoded frame
  **pixel-for-pixel (0 differing)**; a Local preview stays inside its own table
  (48 colours at a 64-entry cap for the two-scene fixture).
- The honest limit: a Global palette in the file comes from EVERY frame, while
  the strip can only build it from the samples (first, middle, last). The note
  says "built from these frames", so the strip is a palette-accurate sample, not
  a byte oracle for a long animation; Local is per-frame by construction.
- Live: the pagedoll at Twitch emote (112x112) shows three quantised samples
  (`build/shots/gif_preview_palette.png`); a tile measures exactly 256 colours
  against a full-colour render's thousands.

### A named destination is a preset, not a lock

The professional tools keep the format selectable next to the preset. This tree
now does the same, inside the artifact class:

- `ExportFormModel::formatOptions` puts the destination's own format first (the
  no-override answer) and the build's compatible formats after it. A video
  destination offers video containers; a still/sequence offers PNG/JPEG and keeps
  its artifact class.
- `ExportPlanner::applyFormatOverride` builds a hybrid target: the destination's
  label, size rule, caps and capability classes stay; the container and codec
  list become the chosen format's.
- `ExportPlan::formatOverridden`/`formatExpected` drive a visible summary warning:
  "This export writes WEBM, but Video expects MP4. The destination may reject it."
- `tests/export_form` pins the form (WebM override, warning, clearing it, and a
  PNG-to-JPEG still override). `tests/media_exporter_e2e` 13a runs the real job
  with `generic.video` + a WebM override and `ffprobe` reports
  `format_name=matroska,webm`.
- **Also fixed on the way**: `applyManualOverrides` required the literal target
  id `"custom"`, while the form's custom target carries an EMPTY id, and it
  returned before reading any named destination's codec knob. The Advanced CRF and
  bitrate now reach the plan for custom and named targets; `export_form` asserts
  it. The estimated size now uses the real duration (a 0.25 s clip said `0 KB`).

### User presets, and their file form

The three tools all treat a preset as a named group of settings, not a lock on
the format (Media Encoder's Preset browser, HandBrake's preset list, Resolve's
Easy Setups that lock only the settings a given type needs). This tree now has
the same shape, scoped by the delivery-first model: a preset is the deliverable's
settings for ONE destination (quality, size, rate, sound, palette, format and
codec answers), saved under a name from the base view. It deliberately does not
carry the file name, folder, frame range or overwrite policy, which belong to
this export or this project rather than to the destination. A row that no longer
matches says "(Modified)" in the selection itself. The portable form is a JSON
envelope (`animeeffects-export-preset`, version 1, destination, name, settings):
a foreign destination, a newer version, a malformed file or a file with no
settings is refused with a sentence, and an import whose name exists is numbered
instead of overwriting. That is the .epr/exported-JSON analogue, with the
destination check that a shared preset needs to be safe.

### Live preview: the frame the encoder already has

The job already receives a `QImage` per output frame for the sink. The live
preview is a downscale of that same image, not a second render or readback:

- `ExportJob::setPreviewSize` (device-pixel box) and `previewFrame(QImage)`, emitted
  at most every 100 ms; the image is fitted to `plan.size` with the same
  pad/crop rule as the file.
- `ExportQueue` forwards it queued with the item index; `ExportJobController`
  stores it in an `ExportPreviewImageProvider` (`image://exportlive/<revision>`),
  which the dialog registers on the scene's engine. The progress page switches
  from the static poster to the live frame when the first one arrives.
- The box is the UI scale's (360 logical px, capped at 512 device px; on this 1x
  probe it was 360, and a 511x780 frame produced 235x360).
- `scripts/gui/probe_live_preview.sh` is the gate, with the static poster as the
  control: **live 7,911 differing pixels between two screenshots 1.5 s apart;
  static 0.** The control is identical, so the difference is the feature, not the
  page. Durations in the same probe: 9.4 s with the live frame and 10.6 s
  without, within the run-to-run spread on this machine; the cost is one smooth
  scale per 100 ms and a queued implicitly shared image, not a frame of encode
  time. `AE_EXPORT_LIVE_PREVIEW=0` is the measurement control. The control was
  5,538 pixels until the progress page stopped moving (a fixed transient block);
  the crop now contains only the poster, so a moving page cannot pass as a live
  frame.
- `tests/export_job` also asserts the signal's cadence, box and aspect with a fake
  renderer.

### The audio layout is an override with a contract warning

The destination's pinned sample rate and channel count are a contract like its
format, so the same model applies:

- **Sample rate** (Auto / 32 / 44.1 / 48 / 96 kHz) and **Channels** (Auto / Mono
  / Stereo) are Advanced rows whenever a video with sound is exported. Auto names
  the resolved value ("Auto (48 kHz)", "Auto (Stereo)"), so it is never opaque.
- The sample-rate list is **intersected with the resolved audio encoder's own
  declared rates**: libopus accepts 48/24/16/12/8 kHz and REFUSES 44.1 at
  `avcodec_open2`, so a WebM export never offers it. A remembered rate the new
  codec cannot open is kept as the selected row and REFUSED by the planner with a
  sentence naming the value and the encoder, beside the field.
- An override that contradicts a value the destination pins sets
  `ExportPlan::audioSampleRateOverridden` and the summary says: "This export
  writes 44100 Hz audio, but Video expects 48000 Hz. The destination may reject
  it." Channels get the same sentence.
- `tests/export_form` §6d pins the form, the plan and the warnings;
  `tests/media_exporter_e2e` §11b proves the FILE: a 44100 Hz mono request
  produces a stream ffprobe reports as `44100 Hz, 1 ch`.

### Rate control, profile, level, keyframes, two-pass and colour

The professional tools let a user choose between a quality target and a target
bitrate (Adobe's Bitrate Encoding, HandBrake's Quality/Average Bitrate), and the
bitrate mode is the only one where two-pass means anything. This tree now does
the same, and every control is verified against the encoded file:

- **Rate control** (Advanced, a codec with a quality knob): Quality (the intent
  / CRF) or Target bitrate. A codec with no knob has only a bitrate. In bitrate
  mode the CRF is NOT written beside the rate (libx264 prefers CRF when both are
  set), and the fit loop turns the BITRATE over a geometric ladder instead of a
  knob the file is not using. A target rate is REQUIRED in bitrate mode: an Auto
  rate is the encoder's default CRF under a bitrate label, and the form refuses
  Export with "Set a target bitrate, or switch Rate control back to Quality."
  The mode is remembered only when the USER chose it; a no-knob codec forcing
  bitrate internally does not persist that as a preference.
- **Profile / Level** for the software H.264 and H.265 encoders (the rows hide
  for wrappers whose option names differ and cannot be verified here). The
  mapping lives in `ctrl/export/EncoderOptions.h`: x264's `profile`/`level`
  strings and x265's `profile` + `x265-params=level-idc=...` are DIFFERENT
  spellings of the same facts, and x264's level is the idc ("41"), not "4.1".
- **Maximum bitrate** is a CEILING for a quality encode (VBV:
  `AVCodecContext::rc_max_rate` with a one-second buffer), the control Adobe calls
  "Maximum Bitrate" and Resolve "Restrict to". It is shown in Quality mode only —
  a target-bitrate mode already names its rate — and only for the software
  H.264/H.265 encoders whose mapping is verified. `video_encoder_controls`
  measures it on high-entropy frames: a 300 kbps ceiling averages **373 kbps**
  (VBV tolerance) against **1,979 kbps** without it, and the file decodes.
- **Keyframe interval** (frames, Auto = libav's 12) is a generic field for
  codecs with inter-frame prediction. It is hidden for the intra-only codecs
  (APNG, animated WebP, FFV1, Ut Video, Huffyuv, ProRes), where every frame is a
  keyframe; `encoderIsIntraOnly` is the one predicate for the row, the planner
  and the fit loop's rate knob.
- **Two-pass** is real: the job captures the frames once and runs the encoder
  twice, the statistics file is per attempt and deleted, and the progress page
  names the pass. Supported for libx264, libx265 and libvpx — the three whose
  statistics plumbing is verified.
- **Colour space** (Auto / BT.709 / BT.601) and **Colour range** (Auto / Limited
  / Full) set the RGB->YUV CONVERSION and the stream tag together, so a file
  cannot say BT.709 while its pixels were converted with 601 — the classic
  washed-out/oversaturated export. Auto keeps today's untagged limited output.
- Gates: `tests/video_encoder_controls` (33 checks, ffprobe + the decoded Y
  plane): profile High / level 41 in the bitstream, a 25-frame GOP producing 2
  keyframes, full-range white at Y=255 and limited white at 235, BT.709 red at
  Y=63 against BT.601 at 81, and two-pass statistics for x264/x265/vpx whose
  output differs from the one-pass control. `tests/export_form` §6e pins the
  form, the planner's option spelling and the stale-value notes;
  `tests/media_exporter_e2e` §11c runs a real two-pass job and finds no
  statistics file left behind. `tests/export_cap` pins the fit loop turning the
  bitrate (518 → 270 kbps) and never writing a CRF.
- **Still not exposed**: profile/level for hardware wrappers; colour metadata for
  VP9/AV1 (libvpx maps only the matrix, and an unverified tag is worse than no
  control); HDR metadata (this exporter is 8-bit SDR).

### The queue is a page in the window

The shared `ExportQueue` already ran one job at a time for the whole application.
The window now shows it:

- **Add to queue** on the settings page enqueues the current spec and opens the
  **Queue** page, where every job has a row: file name and destination, state
  (Waiting / Exporting / Done / Canceled / Failed), size, and its own actions
  (Cancel, Remove, Retry, and — once it has written a file — Show output, which
  opens the file's folder). A finished row states the file it ACTUALLY wrote:
  a KeepBoth second "cat.mp4" reads "cat (2).mp4", not the name that was asked
  for. The rows are a model over the SHARED queue, so the Exports dock and this
  page cannot disagree.
- **Retry re-runs the same row in place.** Appending a duplicate (the old
  `retryAt`) left the failed row beside its retry, so the same file appeared
  twice and the failure could never be cleared.
- **The queue can be paused and its waiting jobs reordered.** Pause keeps the
  running job running and starts nothing new (per-row Cancel is the stop); Resume
  continues. A waiting row's up/down moves it among the waiting rows; the running
  one is a fixed point. The summary says "paused".
- **Closing the window with unfinished queue work asks, then stops it.** A close
  with a running or waiting item raises the in-window question ("Stop
  exporting?"); the safe answer keeps the window and the queue. The confirmed
  answer cancels the running item, drops the waiting ones and waits for the
  queue's report before closing (the window holds the viewport's write lock
  until then). A pending item holds the live document, which becomes editable
  the moment the modal closes, so nothing unfinished may outlive it. Finished
  rows are dropped too (on close and on the next open): the record is the
  Exports dock's history, and a finished item's project pointer must not outlive
  the document.
- **Every finished item reaches the Exports dock's history.** The queue's result
  hook reports each conclusion with the item's spec and destination label, so a
  job added straight to the queue is recorded like the dialog's own export
  (before this only the controller's current item was). The dialog's own write
  was removed to avoid double-recording.
- Gates: `tests/export_queue` (rows, statuses, action sets, in-place retry,
  clearPending, clearFinished, the result hook with the destination label and
  the real status) and `scripts/gui/probe_export_queue.sh`: two queued exports
  both write real H.264 files, retry writes a third, remove leaves one row, and
  the queue page closes the window.

### The card's height follows the page

The result page used to sit inside the 520px settings card with three lines
floating in an empty body. Now:

- The **pages that are a statement** (progress, result, queue) report their
  content height and the window sizes to it; the **pages the user works in**
  (destination, settings) keep the height the user chose, restored on return.
- The progress page's height is FIXED (420) AND its three transient lines
  (frames/ETA/fit) share a fixed 74px block: they appear and disappear during
  the job, and either a measured height or an auto-sized block made the centred
  column grow, which moved the poster by ~28px. `probe_live_preview`'s static
  control caught both (its two stills 1.5 s apart differed because the page had
  moved); it now measures **0** differing pixels with the control and 7,911 with
  the live frame.
- The result page SCROLLS if its content cannot fit the window (a long warning
  list, a short screen); the Flickable's content is the same column the height is
  measured from, so a fitted window is unchanged (the gate's 34px bottom gap is
  the same before and after).
- The queue page grows with its rows up to six, then scrolls.
- Gate: `scripts/gui/probe_export_heights.sh` measures the WINDOW with xdotool
  and the last control with its accessible rectangle: settings 768, progress
  under it, result smaller still, the last control 34px above the card's bottom,
  and "Export again" restores 768. A page that only resized the scene, or a
  stale window size, fails it.

### What is still not matched, stated as such

- **Audio codec** is derived from the container and not user-selectable, because
  a mismatched one cannot be muxed (AAC into WebM fails at write_header). The
  rate, channels and bitrate are user-controlled.
- **Profile/level, colour metadata and the maximum-bitrate ceiling** exist only
  for the software H.264/H.265 encoders; the hardware wrappers spell them
  differently and cannot be verified on a machine without the hardware.
- **HDR** is not offered: the exporter is 8-bit SDR, and a BT.2020/PQ tag on SDR
  pixels would be a lie.
- The live preview is a 10 Hz still, not a player: no scrubbing, no audio (as
  agreed for this pass).
- A queued job still cannot outlive the window. That needs a document snapshot; it
  is the same documented boundary as before, now visible in the window's queue.
- **User-defined presets are not offered.** The destination catalogue IS the preset
  model here (plus remembered preferences), and it is curated with sources and
  dates; Adobe's and HandBrake's Save-As-Preset flows target transcoding where the
  preset is the primary object, while this tool's primary object is the animation
  and its delivery. If a named custom preset is added later, it belongs beside the
  destination list, not as a second settings model.
- **The queue reorders with buttons, not drag-and-drop.** Up/down on a waiting
  row is the same order change as Media Encoder's drag; a drag would put the
  pointer in conflict with the row's action buttons, and the buttons are
  keyboard-reachable.
