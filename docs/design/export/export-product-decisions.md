# Export product decisions — after user review

**Date:** 2026-12-16
**Status:** implemented on `feat/export-queue` (see the final implementation record in §7; the shipped catalogue is 44 rows: 38 primary-source-verified platform rows + 6 curated AnimeEffects presets).
**Basis:** user review of the hardening audit, plus `export-product-research.md` (primary sources/current code). This supersedes the "trim the surface" provisional calls in `export-hardening-decision.md`; the correctness/verification/ship-gate direction in that record still stands.

The user's rulings are the product contract:

- Keep high-confidence, low-ambiguity destinations; research existing open-source presets and copy what makes sense (structure/curation/terminology, not their preset files).
- Size limits should match what established editors actually do; any non-standard behaviour must be justified by product, never implementation convenience.
- Do not hide or remove controls blindly. Explain and place quality controls where users expect them (video rate control/CRF/bitrate, image-sequence quality).
- Keep the queue and its useful actions. Do not simplify the queue to fit a window-scoped implementation.
- Keep both APNG and WebP; verify both properly.
- Finish the work; do not call a partial slice done.

## 1. Catalogue and presets

Use a curated product table with tiers rather than 66 equal-looking rows:

- **General/curated presets:** `generic.video`, `generic.animation`, `generic.sequence`, `archive.master` are product presets, not external platform facts. Their source states `AnimeEffects design`, never a fake primary source.
- **Platform presets:** keep rows verified against a primary source whose advertised contract is wired and tested. Re-check the rows currently marked verified but sourced from a design decision, a third-party guide, or missing URL; either find a primary source or demote/remove. Fix prose/cap contradictions (Instagram Reels minimum, Weibo/Pinterest minimum durations, Instagram photo min width/aspect, faststart note/parser mismatch).
- **Unverified rows:** the 22 `verified="false"` rows leave the shipped picker (git history keeps them). They are not presented as supported destinations until re-verified from primary sources. Do not silently enforce guessed caps. This is the "high-confidence, low-ambiguity" rule.
- **Preset model to copy:** named presets with description, max resolution/fps/duration/frames/bytes stated up front, stock/custom distinction, quality-vs-bitrate as an explicit choice, separator of format from preset. Use HandBrake/Kdenlive/Shotcut/OpenShot/Blender as references; do not import GPL preset files or raw device/transcoder matrices.

Every advertised capability must be enforced or clearly marked advisory. No prose-only "required" facts.

## 2. Size caps and fit

Established editors expose quality vs target/average bitrate (often 2-pass), VBV/constrained VBR, estimated size, and named pre-encode ceilings. They do not silently run an iterative post-encode quality→scale→frames search.

Decisions:

1. **Pre-encode caps are visible before exporting.** Destination max resolution/fps/duration/frames appear in the base summary and validation (not only collapsed Advanced details). If a destination lowers fps/trims frames, the base view states the effective output and reason. Do not mutate or persist the user's fps preference when visiting a capped destination.
2. **Hard destination byte caps are real.** `caps.maxBytes` reaches the job when fitting is active; never only a result-page sentence. Fitting is an explicit, visible option: `Fit under <destination/user limit>` on the base view (default on when a destination publishes a hard byte cap), with a warning/blocking message explaining when it cannot fit without changing composition unless the user opts into more levers.
3. **Fit levers are explicit and bounded:**
   - Reduce encoding quality / bitrate: allowed by default for lossy codecs (does not change resolution, fps, frames or duration). For video with rate control, prefer a target bitrate derived from the byte limit and duration (2-pass/VBV where supported), then quality iteration if needed.
   - Reduce resolution/scale: off by default; enabling states the output size (or that exact-size rows render smaller and pad).
   - Drop frames / reduce fps: off by default; enabling states it changes smoothness/timing and the resulting fps/frame count/duration.
   - Lossless/image formats with quality knobs (JPEG/WebP imageQuality): imageQuality participates in the quality lever.
   - For lossless codecs with no quality lever (PNG/APNG/FFV1), require explicit scale/frames consent; otherwise report the over-limit state rather than silently altering composition.
4. **Report the winning attempt.** Result/log/summary state final size, resolution, fps, frame count, duration, quality/bitrate, attempts, and which levers changed. Never only "Fitted in N attempts."
5. Keep the 16-attempt cap, cancellation between frames, and atomic transaction/cleanup. Do not persist a clamped fps into form preferences.

## 3. Rate control, quality, and image sequences

Implemented state: video defaults to Quality (codec CRF/quality knob; `config.bitrate=0`). The base page carries Rate control (Quality / Target bitrate) and the active value: Quality shows the resolved knob/value (`CRF 23`, `WebP quality 68`, `GIF palette 194 colours`), Target bitrate shows the kbps field and estimated size (CRF/quality hidden). `imageQuality` is a 0–100 writer setting for JPEG/WebP stills/sequences, shown on the base page as `JPEG quality` / `WebP quality` (PNG states it is lossless), and it participates as the quality lever in the fit loop (JPEG and WebP, stills and sequences). Advanced keeps Max bitrate/VBV, 2-pass, profile/level, keyframe, colour, audio layout/bitrate, GIF palette/dither/custom palette, sequence numbering, collision policy, format/codec override and details.

Decisions:

- **Promote primary controls to the base settings page** (do not bury them):
  - Video: Rate control (Quality / Target bitrate) and the active value on the base. In Quality mode show the resolved knob and value (e.g. `Quality · CRF 23`, `WebP quality 68`, `GIF palette 194 colours`); in Target bitrate mode show the kbps field and estimated size, hide CRF/quality. Keep Max bitrate/VBV, 2-pass, profile/level, keyframe, colour, encoder-specific tuning in Advanced.
  - Still/sequence: show `JPEG quality` / `WebP quality` (0–100) on the base for formats where it applies; PNG is lossless — state that rather than leaving a silent gap. `imageQuality` must participate in the fit loop for JPEG/WebP.
  - Resolution and frame rate are primary export settings: expose on base (with effective capped values shown) instead of only Advanced. Format/codec override stays available and warns when it breaks a destination contract.
  - No misleading duplicate "Image quality" hidden in Advanced next to video quality.
- Keep Advanced populated with real encoder/audio/sequence/overwrite controls; remove only controls that do nothing or duplicate a primary control.
- GIF palette/dither and WebP/image quality controls must map to real encoder/image writer behaviour and be tested.

## 4. Queue

Pause, retry, reorder/drag, cancel, remove and history are standard and stay. The non-standard part is the modal/window-scoped lifetime with raw `core::Project*` and clearing on close.

End state:

- Application-level queue owned by `MainWindow` (shared by Exports dock/dialog), persisting pending jobs across window close and app restart.
- Each queued job owns an **immutable snapshot** of the document at enqueue time (serialized `.anie` snapshot, plus spec, audio tracks, labels/options). No raw `Project*` in queue items; editing the live project after queueing cannot alter submitted jobs.
- Worker loads the snapshot project in its own GL context and renders it, so jobs can run/edit while the user works; remove the viewport write-lock/modal dependency for queued exports. Fallback path must remain correct (temporary offscreen context on the GUI thread if needed).
- Closing the export window does not cancel/drop pending jobs. Persist pending jobs under `AppDataLocation`; on restart restore them (paused/awaiting Resume, not silently starting file writes), with retry/remove/clear available. Clean up snapshots and partial outputs via the transaction.
- Keep live preview and progress in the queue/page; keep pause semantics (stop starting new, running completes), retry in place, reorder waiting, cancel current, reveal, history.
- Tests: snapshot isolation (edit project after queueing), dialog close/continue, restart persistence/restore, cancel/remove/retry/reorder, worker and fallback paths.

## 5. APNG and WebP

Both stay; do not collapse to one. They serve different destinations.

- Wire `ExportTarget::loop`/request loop semantics for every animated format, not only GIF. APNG muxer `plays` (0 infinite, N plays), WebP muxer `loop` (0 infinite, N iterations), GIF encoder loop count. `loop="required"` forces it; `default-on` offers a visible default-on loop control; `choice` offers a choice; `forbidden` hides it.
- Support loop counts required by platform specs (LINE 1–4 loops, KakaoTalk four loops) as real fields enforced in the plan/muxer options rather than prose.
- Show/enforce loop on base summary read-only when required, editable where allowed.
- Verifier parses and verifies container loop/timing/frame metadata for APNG/WebP/GIF (not just dimensions/frame count). APNG/WebP folded-frame allowance must not waive timing checks.
- Acceptance tests (external decoders + strict chunk parsers) assert APNG `acTL` before IDAT, num_frames/num_plays, fcTL sequence/delay/dispose/blend/offsets; WebP RIFF/VP8X/ANIM loop/background, ANMF durations/reserved bits/blend/disposal, frame alpha on every frame; decode with ffmpeg/ImageMagick (and libwebp tools where available, failure not silent skip). Cover loop forever, fixed counts, per-destination rows and full `ExportJob` capped/alpha paths. Both animated formats included in `media_exporter_e2e`/acceptance lane.

## 6. Acceptance and completion

Do all P3/correctness/cleanup items and the independent black-box acceptance lane from the hardening audit, not a subset. Include external decoder verification (ffprobe/ffmpeg/ImageMagick), filesystem/collision/Unicode/long-path/failure/cancel/queue/dialog coverage. No known failures waived as flakes. Ship gate applies to the final merged tree: full non-display and display suites, acceptance lane, docs match UI.


## 7. Implementation record (2026-12-16)

Final state on `feat/export-queue` (verified by the targeted CPU/headless tests listed below; the full display/Windows suites were not run in this limited session):

- **Catalogue and presets.** `assets/export/ExportTargets.txt` ships **44 rows: 38 `verified="true"` with primary-source `source` + ISO `checked` date and 6 `curated="true"` AnimeEffects presets** (`generic.video`, `generic.animation`, `generic.sequence`, `archive.master`, `obs.overlay`, `safari.transparent`). No unverified row is shipped; platform-only rows are hidden off-platform by the picker and form. `tests/export_form::tableContract` and `tests/media_export_target` lock the counts/provenance/curated labelling and catalogue contract. Named user presets save/apply the deliverable settings (including format override, codec choice, rate control/target bitrate, imageQuality, loop, fit levers, GIF palette/dither, audio layout), with the Modified state computed from the stored JSON and portable JSON import/export; the codec choice round-trips on named destinations too.
- **Size caps and fit.** Destination `caps.maxBytes` is enforced by `ExportJob` by default (`fitUnderLimit`, visible base checkbox `Fit under <limit>`); a user cap uses the stricter of user/destination limits. Pre-encode ceilings and effective fps/frame/size consequences are in the base summary (`limitsText`/`effectiveText`); visiting a capped destination never rewrites the user's fps preference (`mFps` stays requested). Fit levers are explicit: `fitQuality` on by default for lossy codecs (video derives a target bitrate from limit+duration with two-pass/VBV where supported; JPEG/WebP stills/sequences use imageQuality; GIF uses palette), `fitScale` and `fitFrames` off by default with stated consequences, and lossless PNG/APNG/FFV1 require scale/frames consent or fail with a clear refusal naming the missing lever. The winning attempt is reported in result/log (`exportFitReport`, result page `exportFitText` property, `fit winner:`/`result:` log lines): bytes vs limit, resolution, fps, frame count, duration, quality/bitrate, attempts and changed levers. The winning setting is re-encoded as a proof before the file is accepted; if a threaded encoder's proof lands a few percent over the cap the probe met, the loop steps the least-destructive allowed lever down one notch and proves again (up to three proof attempts), reporting the final proof's setting/levers. Fit remains bounded to 16 attempts, cancellable between frames, and transactional (abort removes temps, previous target untouched).
- **Rate control and base controls.** Base view shows Rate control (Quality / Target bitrate), the resolved quality field (`CRF`/quality/`Colours`), Target bitrate kbps field + estimated size (quality line hidden in bitrate mode), JPEG/WebP image quality, PNG lossless statement, width/height, frame rate (with effective capped value note), loop contract, size cap and fit lever rows. Advanced contains format/codec override (warns when it breaks the destination contract and re-derives audio codec for the new container), codec profile/level/keyframe/two-pass/max bitrate/colour, audio layout/bitrate, GIF palette/dither, sequence numbering, collision policy and Details notes. Rate-control mode and target bitrate survive destination/format switches and preferences (with `export_video_bitrate` persisted); switching to a non-rate codec hides them.
- **Queue.** `MainWindow` owns one application-level `gui::ExportQueue` shared by the dialog and Exports dock. Each enqueued job writes an immutable `.anie` snapshot via `ProjectSaver` (no raw `Project*` retained in items) plus its spec/audio tracks/labels. `ExportQueueStore` losslessly serializes the full `ExportSpec` (including target loop bounds, `curated`, size validation bounds and fit options) to `queue.json` under `AppDataLocation`; pending jobs restore paused on restart and corrupted/missing snapshots become removable failed rows. The worker loads the snapshot through `ProjectLoader` in its own independent offscreen GL context (`worker_gl::createIndependent` on the GUI thread, `gl::Global`/`DeviceInfo` thread-local); `AE_EXPORT_THREAD=0` or context failure falls back to the same snapshot job inline with its own context. Closing the dialog leaves queue jobs running from their snapshots; `MainWindow` shuts down/waits/requeues on accepted exit. Preview and export workers are serialized (`ExportPreview` refuses while the queue runs and stops on `currentChanged`; both use the same `worker_gl` bootstrap). Pause, retry in place, drag/button reorder of waiting rows, cancel, remove, reveal, Clear finished and one-result-per-item history are retained; the queue hook is the single history feed.
- **APNG / WebP / GIF loops.** `planExport` resolves the loop contract from `ExportTarget::loop`/`loopMin`/`loopMax` and `ExportRequest::loopCount` for GIF, APNG and WebP: `required` enforces the destination's bounds (LINE apng 1–4 defaulting to 4, editable; KakaoTalk webp fixed 4; WeChat gif forever), `default-on`/`choice` offer the visible loop control, `forbidden` hides it, and a format override follows the overridden target's container rather than the old destination's rule. APNG writes muxer option `plays` and WebP writes `loop` (0 infinite, N plays/iterations, play-once as 1); GIF uses `GifEncoder::Config::loop` (0/N standard, −1 omits NETSCAPE). The form and summary show the resolved loop (read-only status when required, count field where editable), and `ExportVerifier`/`media::probeAnimation` parse and check APNG acTL/fcTL sequence/geometry/delays, WebP RIFF/VP8X/ANIM/ANMF payload/timing/reserved bits, GIF frames/delays/loop, with timing still enforced when identical frames fold. `tests/export_job` exports LINE/KakaoTalk/WeChat destination rows through real sinks and checks their container loop fields; `tests/export_acceptance` covers forever/3/once for all three formats externally plus the destination rows.
- **Acceptance and tests.** `tests/export_acceptance.cpp` (`headless`, registered in CTest) is the independent black-box slice: real `ExportJob` + sinks + tiny synthetic renderer, external `ffprobe`/`ffmpeg`/`magick` (missing tools fail, versions/artifact SHA-256 printed). It covers MP4/H.264+AAC (codec/pix_fmt/audio decoded, tone 440 Hz, frame pixels), alpha WebM/VP9 (alpha decoded with libvpx), GIF (frames/delays/loop/decoded markers), PNG still, numbered PNG sequence (start 9, 3 digits), APNG (frames/alpha/acTL before IDAT), animated WebP (RIFF frames/canvas/alpha flag/alpha preserved on every frame/duration), loop forever/3/once for GIF/APNG/WebP, destination loop rows LINE/KakaoTalk/WeChat, Unicode/space filename with KeepBoth, and cancel-mid-render cleanup. CPU/headless product gates extended: `export_form` (catalogue contract, WebP/JPEG image quality, base controls, loop overrides, rate persistence, presets codec/quality/fit/loop, preferences), `export_job` (destination byte caps default-on/off, lossless refusal and consent, JPEG+WebP imageQuality fit, destination loop rows, APNG/WebP timing rejection, capped stride/audio/duration), `export_cap` (low imageQuality ladder, disabled-lever refusal), `export_output` (still exact size ±1 rejected), `export_queue_store` (full spec round trip incl. loop bounds/curated/size bounds), `export_queue` (snapshot immutability, persistence/restore incl. loop/size/curated fields, history once, pause/retry/reorder/cancel), `form_layout` (real QML base controls visible/geometry, fit consequences, loop row, image quality field, no horizontal overflow). Remaining unverified in this session: full display/GPU and Windows acceptance runs, privileged disk-full/ACL tests, and GUI probes; see `export-acceptance-matrix.md` §8 for the residual list.
