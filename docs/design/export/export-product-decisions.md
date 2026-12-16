# Export product decisions — after user review

**Date:** 2026-12-16  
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

Current facts: video default is Quality (codec CRF/quality knob; `config.bitrate=0`). Advanced Rate control switches to Target bitrate (`config.bitrate`, hides CRF, enables two-pass where supported). `imageQuality` is a separate 0–100 writer setting for JPEG/WebP stills/sequences, passed to Qt `QImage::save`; it is currently Advanced-only and not used by fit.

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
