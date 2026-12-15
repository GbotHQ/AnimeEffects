# Outline filter (JFA) — critical technical audit

**Date:** 2026-12-12
**Branch/worktree:** `feat/outline-jfa`
**Scope:** static read of the filter/render pipeline in this worktree. No builds, shader
experiments or pixel measurements were run for this audit; any cost or precision number
below that is not a source citation is explicitly labelled **estimate/inference**.

---

## 0. Verdict and corrections to the brief

The brief's picture of the pipeline is mostly right, but several facts materially change the
design and one of its performance formulas is wrong.

1. **`FilterFrame` slots are RGBA8 only.** `FilterFrame::appendSlot` calls
   `gl::Texture::create(aSize)` with the defaults (`GL_RGBA`, `GL_RGBA8`,
   `GL_UNSIGNED_BYTE`): `src/core/FilterFrame.cpp:279-288`, `src/gl/Texture.h` (defaults in
   `create`). There is no per-slot format selection, no float attachment, and no render-target
   format probe. JFA seed coordinates cannot be stored in an existing slot without losing
   precision; new targets or a format-aware slot mechanism are required.
2. **"`1 + ceil(log2(maxRadius))` passes" is not the pass count of a screen-space JFA.**
   A standard full-screen JFA needs a jump sequence driven by the target extent
   (`N/2, N/4, …, 1`, where `N` is the next power of two above the larger viewport side):
   about 11 jumps + seed + composite at 1080p and 12 + seed + composite at 4K. A
   radius-limited pass sequence only works if it is explicitly built and proved for the
   radius; it is not what the usual JFA does. See §3.5.
3. **"Continuous alpha" arrives at filters as 8-bit premultiplied RGBA.** Layer/folder
   compositing writes into RGBA8 slots; alpha is quantised to 1/255 before any filter sees
   it. An outline that is defined by sub-pixel alpha reconstruction is reconstructing from
   8-bit coverage, not from the source image's original fractional alpha. Widening the
   composite slots to float would change every filter, clip pass and presentation path, not
   just Outline.
4. **The layer/folder matte asymmetry is larger than the brief implies.** A layer's matte is
   multiplied into the layer's own fragment shader *before* the composite filters run
   (`src/core/LayerNode.cpp:986-1025`, `src/core/LayerDrawingFrag.glsl` `LAYER_MASK`); a
   folder's matte is multiplied over the isolated composite *after* the filter loop
   (`src/core/FolderNode.cpp:388-410`). Consequences for Outline:
   - a layer outline is computed from the already-matted source alpha, but the outline's
     newly added pixels are **not** gated by the layer matte (the matte exists only in the
     layer draw), so an outline can appear inside a region the matte hides elsewhere;
   - a folder outline is computed from the pre-matte composite (hidden content can seed the
     silhouette), and the folder matte then multiplies the outline too (so the matte hides
     both source and outline).
   This is a product/consistency decision, not an implementation detail. See §2.4.
5. **Do not copy Blur's width conversion for Outline.** Blur computes its world-space ellipse
   in `core::worldBlurEllipse` and then multiplies by `aInfo.camera.scale()` only
   (`src/core/LayerNode.cpp:648-658` and `src/core/FolderNode.cpp:317-340`); it omits
   `devicePixelRatio`. Wave/mask/content mappings use `waveContentToScreen` with the
   device-sized composite and the camera's logical screen size, which implicitly includes
   DPR (`src/core/WavePass.h:20-37, 96-115`, `src/gui/MainDisplayWidget.cpp:269-270,
   1133-1155`). Outline must state its unit and include DPR/export scale explicitly; see
   §2.5.
6. **Exports do not render directly at the requested output size.** `ExportRenderer`
   renders the document at `d.originSize` (`nativeSize` for a full export, or a reduced
   origin for preview) and then resamples through its FBO chain to `plan.renderSize`
   (`src/ctrl/export/ExportRenderer.cpp:255-275, 299-385`). A width in output/screen pixels
   will therefore disagree between viewport, preview and export; a world/canvas-unit width
   maps consistently through `camera.scale() * DPR` and the final resample. See §2.5.
7. **`TimeLineUtil::removeFilter` removes channel keys but not state keys.**
   `src/ctrl/TimeLineUtil.cpp:1475-1527` only iterates `channelTrack` keys. A Wave's
   `WaveStateKey` keys are left behind today. If Outline stores colour/placement on an
   `OutlineStateKey` track (recommended), `removeFilter` must remove state keys too, or
   removing an Outline will leave orphan state data that is still saved and can reappear
   in `filters()`/property state checks. Also add an `Outline` branch before the `else`
   fallback in `addFilter`, which currently creates a `BlurKey` for any unknown type
   (`src/ctrl/TimeLineUtil.cpp:1436-1440`).
8. **Many dispatch tables must change for a new type.** A `TimeKeyType` addition touches
   `isFilterType` (`src/core/TimeKeyType.h:32-34`), `TimeLine::storageModel`
   (`src/core/TimeLine.h:48-53`), `kTimeKeyNames` and
   `kTimeKeyTypeInOrderOfOperations` (`src/core/TimeLine.cpp:26-58`), the `filters()` and
   `deserialize()` canonical lists (`src/core/TimeLine.cpp:550, 1712`), `KeyEasing`
   (`src/core/KeyEasing.h:34-49`), `ChannelSpec`, `StateKey`, `TimeKeyBlender`,
   `FilterActivity`, graph read/write/curve tables, theme colours, editor lane labels, clipboard
   switches, `FilterStackModel` kind/channel/write switches, `FilterNames`, QML card,
   `ToolWidget` mask fields and the legacy `tool_MaskPanel` lane list. Missing one of these
   is silent (e.g. graph channel reads 0, or the UI treats an Outline as a Blur).
9. **Masks do not automatically cover the outline's added area.** A `FilterMask` lives in
   content space with `contentRect()` equal to the layer's image pixels or the folder canvas
   (`src/ctrl/MaskEditor.cpp:46-66`). An outer outline can extend outside that rectangle.
   The outside-field rule is not uniform across existing filters: HSV/blur/matte treat
   outside as neutral 1 (`LayerDrawingFrag.glsl` `USE_HSV_MASK`, `kMixFrag`), Wave's
   amount/time `maskAt` returns 0 outside (`FilterFrame.cpp:90-180`). Outline needs an
   explicit, tested outside-field rule (recommend neutral 1, and document that the painted
   field cannot reach outside the node's content rect unless the mask rectangle is
   expanded). See §2.3.
10. **The existing filter tests are synthetic pixel/command tests, not golden-image tests.**
    `filter_live_pixels`, `filter_wave_shape_pixels`, `wave_pass_pixels`, `filter_stack_model`,
    `filter_card_geometry`, `wave_deform`, `layer_mask_pixels`, `mask_mapping` exist
    (`tests/CMakeLists.txt:1635-1680, 2290-2510`); the golden harness is the PSD/ORA
    import suite (`tests/golden/README.md`), not a filter golden system. An outline pixel
    gate must be built in the same `tests/support/headless-x.sh` asserted-GPU style as
    `wave_pass_pixels`/`layer_mask_pixels`, with explicit pixel/coverage expectations.

---

## 1. Pipeline facts established from the source

### 1.1 Filter type, stack and storage

- Filter types are `TimeKeyType_HSV`, `_Blur`, `_Wave`; `isFilterType()` is a hard-coded
  three-way test (`src/core/TimeKeyType.h:17-34`). Stack order/enabled flags are
  `FilterEntry` values on `TimeLine::mFilters` (`src/core/TimeKeyType.h:40-49`,
  `src/core/TimeLine.h:146-172`). Values remain in the type's key/property storage; the stack
  is serialized as type-name + enabled bool after the key maps (`src/core/TimeLine.cpp:1468-1477`),
  and legacy files derive a stack from the lanes that exist (`src/core/TimeLine.cpp:1712-1716`).
- HSV, Blur and Wave are channel-track properties: component counts 3, 3 and 5
  (`src/core/TimeLine.h:48-52`, `src/core/ChannelSpec.cpp:10-34`, `src/core/KeyEasing.h:34-49`).
  Their step-held data lives on `PropertyTrack::state()` (`BlurStateKey`, `HSVStateKey`,
  `WaveStateKey`); state sampling is step-held (`src/core/StateTrack.h`, `StateTrack.cpp:75-86`).
- `TimeKeyBlender::updateCurrents` calls `blendHSVKey`, `blendBlurKey`, `blendWaveKey`
  (`src/core/TimeKeyBlender.cpp:280-296`); channel filters sample channel tracks and state
  tracks into `TimeKeyExpans` (`src/core/TimeKeyBlender.cpp:653-860`). A new Outline must add
  its own `blendOutlineKey` and expansion data.
- Liveness is not "does a key exist": the renderer asks `filterValueIsActive(type, expans)`
  on the **blended** value (`src/core/FilterActivity.h:43-52`). Layer isolation has its own
  explicit test (`LayerNode::isCompositeLayer`, `src/core/LayerNode.cpp:478-494`); folders
  loop the stack and ask `filterValueIsActive` (`src/core/FolderNode.cpp:115-143`). The UI's
  `mKeyState` also counts state-track keys (`FilterStackModel.cpp:60-112`).

### 1.2 Isolation, opacity and presentation

- **Layer composite path** (`LayerNode::renderComposite`, `src/core/LayerNode.cpp:500-770`):
  - Early return if `worldOpacity <= 0` (`:516-518`).
  - Acquires a `FilterFrame::ScopedSlot`, clears it, and renders the layer into it via
    `renderLayer(childInfo, … false …)` with `childInfo.opacityScale = 1 / worldOpacity`
    (`:527-540`), so filters see the un-faded shape.
  - Applies the stack in order (`:626-714`), then optional mask preview (`:721-755`), then
    presents with `presentOpacity = worldOpacity * aInfo.opacityScale` and the layer blend
    mode (`:756-769`). Normal present uses `drawBlendPresent(..., aDestTexture=0)`;
    non-Normal captures the destination via `DestinationTexturizer` (`:762-768`).
  - A layer with only plain HSV stays on the direct path and bakes HSV into the layer
    shader (`LayerNode.cpp:278-283, 478-494`); an active HSV amount mask isolates it
    (`:457-466`).
- **Folder composite path** (`FolderNode::renderComposite`, `src/core/FolderNode.cpp:186-462`):
  - `isCompositeFolder` is true for non-Normal blend mode, a painted folder matte, or any
    enabled active filter entry (`:115-143`). Object collection emits a composite folder as
    one render unit (`ObjectNodeUtil.cpp:169-195`).
  - Renders children into a slot with `childInfo.opacityScale = aInfo.opacityScale /
    ownOpacity` (`:198-216`), applies the stack (`:298-386`), then the folder matte
    (`:388-410`), then preview overlays (`:412-444`), then presents with `ownOpacity` and
    `mBlendMode` (`:446-460`).
- **Clipping** is part of the source alpha before filters: a clipped layer's `renderLayer`
  uses the clipping frame/id in `LayerDrawingFrag.glsl` (`IS_CLIPPEE`, `:254-269`), and a
  folder's subtree is rendered as clipped children inside its composite. So a composite
  outline naturally sees clipped alpha; a clipped folder's own clipping is handled by the
  clipper/render-unit machinery around it (`ObjectNodeUtil.cpp:97-145, 169-195`).
  Whether clipping should clip the outline or only the source is a product question; the
  default stack position gives the clipped silhouette, with the outline then presented as
  part of the node.

### 1.3 `FilterFrame` mechanics

- Screen-sized RGBA8 targets, lazily allocated: `kDefaultSlots = 8`, pool grows on demand;
  `acquire()` returns `mAcquired++`, `release()` ignores the slot index and simply decrements
  `mAcquired` (`src/core/FilterFrame.h:250-271`, `.cpp:325-350`). This is safe only for
  strictly nested/LIFO scopes; releasing an older slot while a newer is held and then
  acquiring again can alias a live slot. `resize()` frees all pools/ladders and resets
  `mAcquired = 0` (`FilterFrame.cpp:290-307`); it must only be called idle. `clearAll()`
  clears every allocated RGBA8 slot to transparent before each viewport/export frame
  (`FilterFrame.cpp:309-323`; `MainDisplayWidget.cpp:823-830`; `ExportRenderer.cpp:306-308`).
- Pass shaders are indexed by `Kind` in `mPassShaders[Kind_TERM]` — deliberately sized by
  the enum because a literal count previously overflowed after adding a pass
  (`FilterFrame.h:24-34, 267-271`, comment at `:268-270`). New passes must extend the enum
  and `createShaders()`.
- `drawQuad` (`FilterFrame.cpp:767-1055`) draws a fullscreen quad; non-HSV internal passes
  disable `GL_BLEND` and write premultiplied samples unchanged (`:808-842`); `Kind_HSV`
  (presentation) enables `GL_BLEND` with `GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA` and uses the
  layer fragment shader with `PREMULTIPLIED_INPUT` (`:820-825, 739-765, 767-1055`).
  `drawBlendPresent` is the layer present entry point (`:1057-1063`). `gl::Audit` requires
  every sampled texture to be named before state changes (`:780-803`), and `FilterFrame::bind`
  does not clear; each pass helper clears its target with `glClearColor(0,0,0,0)` first
  (e.g. `:464-473, 482-490, 502-514, 555-562, 596-603`).
- Blur has a shared downsample/upsample ladder (`mTexturesL`/`mTexturesL2`, levels 1..8;
  `blurLadderLevel`, `FilterFrame.cpp:355-442`), and the ladder writes into its input slot;
  masked blur copies the sharp input first (`LayerNode.cpp:678-693`). These ladder textures
  are shared scratch for every blur call; they are not a safe ping-pong bank for another
  filter.
- `MaskInput` carries `texture`, content `rect`, optional `paged` VirtualTexture, and
  `neutral` (`src/core/WavePass.h:11-37`). Filter masks are never paged
  (`WavePass.h:29-31`); node mattes can be paged (`MaskKey::Data::virtualTexture`), with
  explicit demand marking in `LayerNode::markPagedDemand` (`LayerNode.cpp:398-428`) and
  `markFolderMaskDemand` (`FolderNode.cpp:29-68`).

### 1.4 Serialization / format

- `FormatVersion.h` currently has minor version **30** (`AE_PROJECT_FORMAT_MINOR_VERSION`,
  `src/core/FormatVersion.h:131`); the loader refuses files newer than its own minor
  (`src/ctrl/ProjectLoader.cpp:283-301`), so a new authored filter type/state requires a
  minor bump and a bump-history entry. `TimeLine` writes channel-track property blocks
  (`src/core/TimeLine.cpp:1386-1410`) using `getTimeKeyName(type)`; the type-name array is
  fixed by `TimeKeyType_TERM` (`TimeLine.cpp:26-33`). Names are limited to 8 bytes
  (`kMaxLengthOfTimeKeyName = 8`, `TimeLine.cpp:25`); `"Outline"` (7) fits.
- Channel-track `PropertyTrack` serialization includes channel keys and `StateTrack`
  (`TimeLine.cpp:1386-1410`, `PropertyTrack.cpp`, `StateTrack.cpp:107-163`). State key
  factory is a switch in `src/core/StateKey.cpp:13-29`; `TimeKeyBlender` caches key types
  in `TimeKeyExpans` (`src/core/TimeKeyExpans.h:134-135`).

### 1.5 UI and mask surfaces

- `FilterNames.h:22-34` maps a type to one display name in the
  `gui::prop::FilterStackPanel` context. `FilterStackModel::catalog()` lists
  HSV/Blur/Wave/coming-soon Custom GLSL (`FilterStackModel.cpp:583-604`). `FilterRowModel`
  branches on `isHSV()/isBlur()/isWave()` for `kind()`, summary, key writing, channel
  names/values, preview and field writers (`FilterStackModel.cpp:51-570`,
  `FilterStackModel.h:18-300`). `InspectorFilterCard.qml` builds controls with
  `visible: filterRow.kind === "wave"` etc.; the mask row is shown for every non-empty
  kind (`visible: filterRow.kind !== ""`, `:666-698`), while the time-offset row is
  Wave-only (`:702-738`).
- `InspectorViewModel` owns one `FilterStackModel` and mask-paint state
  (`InspectorViewModel.cpp:21, 116, 185-245, 455`); ranges shown by QML are properties
  on `InspectorViewModel.h:94-113, 179-196`.
- Mask tool target list is built in `ToolWidget::refreshMaskTargets`
  (`ToolWidget.cpp:389-473`): it emits an Amount field for every enabled filter whose
  `filterDisplayName()` is non-empty, and a TimeOffset field **only for Wave**
  (`:411-433`); a layer matte is the fourth kind. `ToolViewModel` stores/restores the
  chosen field (`ToolViewModel.cpp:1642-1795`). `MaskEditor::ensureMask` requires
  `hasFilter(lane)` and creates the `FilterMask` over `contentRect()` (`MaskEditor.cpp:46-66,
  116-126`). `tool_MaskPanel.cpp:9` (legacy QWidget panel) hard-codes
  `{HSV, Blur, Wave}` and will need Outline if that panel is still reachable; the QML
  mask chooser derives from ToolWidget's list.
- There is no colour-picker control in the filter card today; the only colour picker in the
  app is the stock `QColorDialog` owned by the shell for the viewport background
  (`ProjectSettingDialog.cpp:12, 158-167`, `ProjectSettingDialog.qml:286-310`). Adding an
  Outline colour field needs either a host colour-pick request (the existing pattern) or a
  new small control; do not assume an existing filter field can edit a colour.

### 1.6 Existing filters and tests

- HSV: per-channel integer channels (`hsvDataIsIdentity`, `FilterActivity.h:14-16`),
  direct-shader bake on layers, composite on folders or when masked; amount mask sampled in
  content space.
- Blur: content-space ellipse via `worldBlurEllipse`, converted to screen radii with
  `camera.scale()` only, optional amount mask via sharpen/blur `mixTexture`, ladder for large
  radii (`WorldBlurMath.h`, `FilterFrame.cpp:355-475`, `LayerNode.cpp:645-699`,
  `FolderNode.cpp:317-371`).
- Wave: content-space UV deformation with explicit `layerToScreen`/`screenToLayer` matrices
  and a content clamp for image layers (`WavePass.h`, `FilterFrame.cpp:90-180`,
  `LayerNode.cpp:557-623`, `FolderNode.cpp:232-279`); five graph channels plus step-held
  shape/state (`WaveKey.h`, `WaveStateKey.h`); two painted mask channels; `wavePassFor`
  zeroes strength when the transform is not invertible (`WavePass.h:178-190`).
- Tests: `filter_stack_model` (command layer); `wave_deform` (headless key/channel/state/
  serialization/mapping/activity contract); `wave_pass_pixels` (real GL pass contract:
  identity, sine, clamp, fields, masks); `filter_live_pixels` and
  `filter_wave_shape_pixels` (real `FilterRowModel` scrub → rendered frame, release,
  one undo, byte-identical restore); `layer_mask_pixels`/`mask_mapping`;
  `filter_card_geometry`; `inspector_live_scrub`; `live_step_cost` (tool for frame cost).
  The fixture is `tests/filter_frame_fixture.h` (a folder with N overlapping solid/striped
  layers and a real `FilterFrame`/`Fbo` target).

---

## 2. (1) Exact integration points for an Outline filter

The concrete recommendation below follows the Wave pattern: **channels for continuous
parameters, a state track for step-held colour/placement, no fake channel for colour.**

### 2.1 Proposed data model (first slice)

- **Channels (2):** `0 = Width`, `1 = Opacity`.
  - Width unit: **project/world pixels** (one project pixel at 100% zoom in an export that
    renders the native canvas 1:1), converted to frame texels as
    `width * camera.scale() * dpr` (see §2.5). Do **not** expose a per-filter unit toggle
    in the first slice unless the product accepts an anisotropic content-space metric later.
  - Opacity: `0..1`, default `1`, multiplying the outline's own coverage in the composite.
  - `easingComponentCount(TimeKeyType_Outline) == 2`; if an edge softness channel is later
    added, it is a real channel only if it is keyable and meaningful; do not add it in the
    first slice.
- **State track (`OutlineStateKey`):** straight **Color RGBA** (or an authored `uint32`
  colour + alpha, stored explicitly; do not store premultiplied colour in document data),
  **Placement** (`Outer` default; `Inside` / `Centered` only if shipped with labels and
  tests), and optionally a fixed quality/fallback mode flag if the UI exposes it. State is
  step-held; a colour/mode edit writes the whole state at the current placement
  (base while no state keys exist, playhead state key once state keys exist — the
  `StatePlacement` rule in `prop_KeyAccessor.cpp:385-405`). This is exactly how Wave's
  shape fields and Blur's directional flag work; colour is **not** a channel and the key
  dot does not pretend to create a colour curve.
- **Default on add:** unlike HSV/Blur identity, an Outline with width 0 would look broken on
  add. Use a visible preset (like Wave's `presetData`, `TimeLineUtil.cpp:1426-1435`):
  e.g. Outer, width 4–8 project px, opacity 1, a visible default colour. The identity for
  `filterValueIsActive` is width <= epsilon (or opacity 0/colour alpha 0 if you want those
  to avoid isolation too; decide and test).
- **`OutlineKey`:** follows `WaveKey`/`BlurKey`: `Data` with the two channel values + two
  easing params + maybe default state values for legacy/clipboard conversion, `serialize`/
  `deserialize`, `createClone`, `type() == TimeKeyType_Outline`. It is the object
  `TimeLine::setBaseValue` converts into channel base values + base state in
  `TimeLine::setBaseValue` (`TimeLine.cpp:678-770`). It does not need a legacy bundle
  layout in the file because this type never shipped before; give it a normal
  `serialize`/`deserialize` for clipboard and to satisfy `deserializeTimeKey` if a legacy
  map is ever constructed.
- **`OutlineStateKey`:** subclass `StateKey`, `type() == TimeKeyType_Outline`, stores colour
  floats/ints and placement enum; `cloneState`, `serialize`, `deserialize` like
  `WaveStateKey.cpp`. Add `case TimeKeyType_Outline` to `createStateKey`
  (`StateKey.cpp:13-29`). State serialization is step-held and versioned by the project
  format; no per-state-key version field exists, so the format minor bump is required.

### 2.2 Complete integration checklist (file-by-file)

**Core type and storage**

- `src/core/TimeKeyType.h:17-34`: add `TimeKeyType_Outline` (before `TimeKeyType_TERM`,
  order-preserving for existing serialized enum values; serialization uses names, but
  graph/timeline order arrays use enum order), add it to `isFilterType`.
- New `src/core/OutlineKey.h/.cpp`, `src/core/OutlineStateKey.h/.cpp`; add to
  `src/core/CMakeLists.txt` (check target list).
- `src/core/TimeLine.h:48-49`: add `TimeKeyType_Outline` to `storageModel`'s
  ChannelTracks list, which automatically creates `PropertyTrack` in `initProperties`
  (`TimeLine.cpp:93-106`), serializes channel/state blocks (`:1336-1410`), and handles
  channel editing (`TimeLine.cpp:220-535`).
- `src/core/TimeLine.cpp:26-33`: add `"Outline"` to `kTimeKeyNames` (array size is
  `TimeKeyType_TERM`, so this fails to compile if missed). `:35-58`: add `Outline` to
  `kTimeKeyTypeInOrderOfOperations` after Wave and before Mask (mask must stay last
  according to its comment). `:550` and `:1712`: add Outline to the canonical legacy
  filter-lane lists. `:2249-2290` `deserializeTimeKey`: add `OutlineKey` construction only
  if legacy bundle keys can exist; `:2351` child-reference short-circuit may also need
  Outline if it ever uses bundle keys (channel-track Outline does not).
- `src/core/ChannelSpec.cpp:10-34`: `propertyChannelCount(Outline)=2`; channel specs:
  Width `[0, maxWidth]` (or lowest..max with clamp at renderer; no free negative), Opacity
  `[0,1]` default 1, both `graphable`, Eased interpolation; decide quantization none (float).
- `src/core/KeyEasing.h:34-49`: `case TimeKeyType_Outline: return 2` (must equal channel
  count; comment lists channel order). `src/core/KeyEasingAccess.h:39-95`: add Outline
  cases in both keyEasingOf switches (if `OutlineKey` stores easings). `src/core/AutoEasing.cpp:59-180`:
  add Outline cases (or verify default path handles channel keys; the switch names
  filter types for auto-easing/writing).
- `src/core/FilterActivity.h:43-52`: add `case TimeKeyType_Outline: return
  aExpans.outline().isActive()` (threshold e.g. width > `kMinActiveOutlineWidth` **and**
  alpha/opacity > epsilon if desired; define exactly one helper so Layer/Folder/UI agree).
- `src/core/TimeKeyExpans.h/.cpp`: store blended outline data (`OutlineKey::Data` or a
  compact struct with width, opacity, colour, placement) and accessor; add
  `blendOutlineKey` in `TimeKeyBlender.h/.cpp`, called from `updateCurrents`
  (`TimeKeyBlender.cpp:280-296`), sampling the two channel tracks and the state track
  exactly like `blendWaveKey` (`:766-860`). Add `setKeyCache(TimeKeyType_Outline, …)`.
- `src/core/StateKey.cpp:13-29`: `createStateKey` case returns `OutlineStateKey`.
- `src/core/FilterActivity.h` / `LayerNode::isCompositeLayer` / `FolderNode::isCompositeFolder`:
  see §2.5/§4.
- `src/ctrl/TimeLineUtil.cpp:1394-1442`: branch `addFilter` for Outline:
  create `OutlineKey` with preset data/easings + `setBaseValue` (and base state via
  `PropertyTrack::state().setBaseState`, since `setBaseValue` for Outline must convert
  data into channel base values and state base, like `WaveStateKey` at
  `TimeLine.cpp:735-760`). `:1475-1527`: make `removeFilter` also remove state-track keys
  and base state (fixes Wave too; test it), or at least handle Outline state so removing
  Outline leaves no orphan colour/mode. Add `Outline` cases to `liveSeedValue`,
  `liveGroupComponents`, `liveEditName` in `prop_KeyAccessor.cpp:130-218`; `pushNewOutlineKey`
  / `assignOutlineKeyData` in `TimeLineUtil.h/.cpp` if using default helpers.
- `src/core/FilterMask` infrastructure needs no new storage: `filterMask` arrays are sized by
  `TimeKeyType_TERM × FilterMaskChannel_TERM` (`TimeLine.h:253`), serialization loops all
  types (`TimeLine.cpp:1477-1502, 1718-1745`) once `isFilterType` accepts Outline.
  `FilterMaskChannel_TimeOffset` remains generic storage; Outline simply never samples it
  and the UI hides it (current card already hides TimeOffset for non-Wave,
  `InspectorFilterCard.qml:702`; `ToolWidget.cpp:425-433` only adds it for Wave). Decide
  whether `removeFilterMask`/UI Clear must clear Outline's masks with the filter; today
  `TimeLineUtil::removeFilter` does not remove filter masks either (check/decide; likely
  add for all filters and test undo).

**Graph / timeline / theme / clipboard**

- `src/ctrl/graph/graph_Channel.cpp:100-260` (`value`/`writeValue` switches),
  `graph_Curve.cpp:61-90` (`baseValueForChannel` switch; `:378-450` maybe edit),
  `GraphEditor.cpp:2478-2550` (seed key switch), `TimeLineEditor.cpp:788-960`
  (clipboard/easing/serialize branches), `TimeLineEditorWidget.cpp:837-1010, 1277-1310`
  (lane/key text and `keyToString`), `time_BodyModel.cpp:174-220, 384-430, 722`
  (generic loops use order array, but label/name/colour come from theme + key name; verify
  no hardcoded filter branch), `ctrl/TimeLineEditor.h` etc. Use the existing Wave cases as
  the template for the two channels and state.
- `src/gui/theme/Colors.h:385-410, 640-658`: add `outlineKey` colour token in both themes
  (and initialize in both `Colors::dark/light`), `keyTypeColor` case; `theme/Graph.cpp:134-143`:
  add `mKeyColors[TimeKeyType_Outline]` (and channel axis mapping if Width/Opacity should
  use axis hues vs type hue; `channelAxis` is at `Colors.h:301`). `Graph.h:122` array is
  `[TimeKeyType_TERM]`, so initialize it.
- Clipboard: channel keys use the generic `Component`/`Value` branch
  (`TimeLineEditor.cpp:785-800`); state keys use the `StateData` branch (`:760-782`) and
  `createStateKey`; add Outline to `TimeLineEditorWidget::keyToString` if used for paste
  labels, and to `TimeLineEditor`'s JSON or any `switch` that names filter types. Check
  `ctrl/proportional`/`TreeActions` for filter-specific channel loops; generic
  `usesChannelTracks` paths cover most.

**UI**

- `src/gui/qml/FilterNames.h:22-34`: `case TimeKeyType_Outline: return tr("Outline")` with
  the same `gui::prop::FilterStackPanel` context (all three surfaces — card, catalog, mask
  chooser — read this one function).
- `src/gui/qml/FilterStackModel.h`: add `isOutline()`, labels/properties for `outlineWidth`,
  `outlineOpacity`, `outlineColor`/`outlineColorHex`, `outlinePlacement` (only if shipped),
  methods `setOutlineWidth`, `setOutlineOpacity`, `setOutlineColor`, `setOutlinePlacement`,
  and include `OutlineStateKey` in refresh equality/comparison. `FilterStackModel.cpp`:
  - `kind()` → `"outline"` (`:51-56`).
  - `refresh()` → read `line->current().outline()` (and state) like Wave/Blur
    (`:115-164`), set summary e.g. `"Width %1 px  Opacity %2%"`, colour swatch info; add
    summary segments; `mHasAmountMask` generic already works; `mHasTimeMask` stays false/
    hidden (the generic query returns false for a lane with no time mask, but ensure no row).
  - `toggleKey()` (`:219-240`) → `knockNewOutline`.
  - `channelName/value` (`:261-324`) → `"Width"`, `"Opacity"` and values from expansion;
    `channelValue` must return current blended values so a channel dot seeds from the
    played value.
  - `previewValue()` (`:369-426`) → handle outline channels via
    `accessor().previewChannelValue(TimeKeyType_Outline, component, value)`; state/colour
    setters use the state write path (one undo, live preview if practical).
  - setters (`setOutlineWidth`, …) and `paintMask`/`clearMask` generic (`:544-560`);
    `catalog()` (`:583-604`) add an available Outline entry with a searchable description;
    no duplicate allowed (`addFilter` guards).
  - `FilterRowModel::name()` uses `filterDisplayName`, so FilterNames is single source.
- `src/gui/qml/InspectorFilterCard.qml`: add `outline` controls in the body
  (Width numeric field from `inspector.outlineWidthMin/Max`, Opacity field, colour
  swatch + Choose… button requesting a host colour pick, optional Placement combo);
  add the same properties/functions to the `emptyRow` stub at the top (`:12-79`) or
  bindings throw TypeErrors during teardown; keep `visible: filterRow.kind === "outline"`.
  Do not show TimeOffset mask row for Outline (`:702` already Wave-only). Width/opacity
  controls should preview while scrubbing (one command per gesture) like Wave/Blur; the
  colour button commits a state edit immediately (like Wave deform/Blur directional, or
  the existing host dialog pattern).
- `InspectorViewModel.h` / `.cpp`: add range constants used by QML (e.g.
  `outlineWidthMin/Max`, maybe `outlineOpacityMax`), and expose the colour-pick request
  through the shell if adding a colour button (follow `ProjectSettingDialog`'s host-owned
  `QColorDialog` pattern); `InspectorViewModel::requestMaskPaint` and
  `setMaskPaintState` are generic over lane/channel (`InspectorViewModel.cpp:229-245,
  455`) and need no new logic once names/ranges exist.
- `ToolWidget.cpp:411-433` derives amount mask targets from `line.filters()` and
  `filterDisplayName`; it will offer `Outline amount` automatically once `FilterNames` is
  populated and `isFilterType` includes Outline. It intentionally does not offer time
  offset for Outline. `MaskEditor` needs no change except checking that its field rect
  semantics are documented for outside-content outlines. `tool_MaskPanel.cpp:9, 58-100`
  is a hardcoded legacy lane list — update or confirm it is not the live panel.
- Card/mask tests: `tests/inspector_view_model.cpp` expects catalog queries and expansion
  state; add Outline to those gates once added so a missed kind/name is caught.

### 2.3 Where the actual outline pass hooks in

- `FilterFrame`: add `outlineTexture(int aTargetSlot, GLuint aSrcTexture, const
  OutlinePassParams&)` (or a `FilterFrame::applyOutline` returning a texture), plus new
  pass kinds/shader programs in the enum and `createShaders()`; see §3 for pass structure,
  formats, state, audit and cleanup. Keep the source slot untouched and write the result
  to a fresh slot; the filter stack's `srcTexture`/`srcSlot` must then point at the output
  slot (same pattern as HSV/Wave at `LayerNode.cpp:629-713` and `FolderNode.cpp:301-385`).
- `LayerNode::isCompositeLayer` (`LayerNode.cpp:478-494`): add
  `mTimeLine.filterEnabled(TimeKeyType_Outline) && filterValueIsActive(TimeKeyType_Outline,
  expans)` to the isolation predicate. Without this, an Outline on a layer is silently
  skipped (the layer takes the direct path, `:442-450`).
- `FolderNode::isCompositeFolder` (`FolderNode.cpp:115-143`) loops stack entries and asks
  `filterValueIsActive`, so adding the `FilterActivity` case covers folder isolation
  automatically. `ObjectNodeUtil::collectRenderUnits` then treats the folder as one
  composite unit (`ObjectNodeUtil.cpp:173-195`), and `renderComposite` applies the stack.
- In both `LayerNode::renderComposite` and `FolderNode::renderComposite`, add the Outline
  branch in the stack loop (or the shared runner proposed in §4):
  - obtain the blended outline parameters (`expans.outline()`), filter mask Amount if
    present (`mTimeLine.filterMask(TimeKeyType_Outline, FilterMaskChannel_Amount)`), content
    mapping (`contentMapping()`), and camera/frame metric;
  - call `frame.outlineTexture(...)`;
  - assign `srcTexture`/`srcSlot` and hold the output `ScopedSlot` in `scratchSlots`.
- Do not add a direct-path Outline shader variant: an outline is a screen-space
  morphological operation on the isolated composite, so the composite path is the only
  correct path. The `FilterActivity` threshold must make width 0 / opacity 0 a no-op
  without isolation, and the transition from direct to composite at tiny positive width
  should be a continuous, tested ramp (same rationale as `kMinActiveBlurRadius` in
  `FilterFrame.h:41-47`).
- Mask preview (`RenderInfo::maskPreview`, `MaskPreviewKey`) is applied after filters
  (`LayerNode.cpp:721-755`, `FolderNode.cpp:412-444`); an Outline's amount mask preview
  therefore remains visible over the composite as today. If Outline uses the node matte
  for silhouette gating, read §2.4 first.

### 2.4 Matte ordering decision (must settle before implementation)

Concrete implications, from the source:

- **Layer path:** `LayerNode::renderLayer` compiles `LAYER_MASK` into the layer shader when
  the matte is valid and painted (`LayerNode.cpp:986-1025`; `LayerDrawingFrag.glsl:168-183,
  240-258`). The isolated composite therefore contains `source * matte`. Filters sample that
  alpha. An outer Outline then composites `outline + source` and the layer matte is never
  applied to the new outline pixels. Result: outline follows the matted silhouette **and
  leaks outside the matte where the matte hides the layer** (e.g. masked-out region next to
  a still-visible region; outline draws into the hidden area because its composite pixels
  were not multiplied by the matte). For a layer whose matte hides everything (`matte=0`),
  the composite source alpha is 0 so no outline seeds inside, but if part of the layer is
  visible near a hidden area the outer stroke extends into that hidden area.
- **Folder path:** children render with no folder matte; the composite is filtered; Outline
  sees hidden children as opaque source and can seed an outline around content the folder
  matte intends to hide; then `maskTexture` multiplies the composite (including the added
  outline) by the folder matte (`FolderNode.cpp:388-410`, `LayerMaskFrag.glsl`). Result:
  outline is clipped by the folder matte, but its shape can be affected by content the
  matte hides (silhouette edges from hidden geometry can appear where the matte reveals
  nearby pixels, or create holes in the outline).
- **Clipping:** a clipped layer's alpha is clipped inside its shader (`LayerDrawingFrag.glsl`
  `IS_CLIPPEE`, `:254-270`) so outline sees the clipped silhouette. A folder's children are
  clipped inside the folder composite; confirm whether a folder can itself be clipped and
  how `renderClippees` interacts with its composite (`FolderNode.cpp:175, 464-485`,
  `ObjectNodeUtil.cpp:97-145`). Treat "clip masks source but not added outline" as the
  intended stack semantic unless the product says otherwise; test both.
- **Options:**
  1. **Uniform post-filter matte semantics (recommended for visual consistency):** define
     the node's matte as a final visibility gate applied to the whole filtered composite
     (source + outline) for both layers and folders. This means adding a post-filter matte
     pass for layers (or applying the matte in Outline's own final composite for either
     node type via a content-space mask lookup) and leaving folder matte where it is. It
     changes existing layer behaviour for blur/wave too if applied globally; apply only
     to Outline first or make it a deliberate pipeline change with tests.
  2. **Move folder matte before the filter stack** so both nodes match layer semantics.
     This changes the documented "folder matte after filters so a blurred folder cannot
     bleed past its own matte" behaviour (`FolderNode.cpp:388-391`) and would need golden/
     pixel regression coverage for Blur/HSV/Wave.
  3. **Do nothing to existing order; define Outline's silhouette as pre-matte for folders
     and post-matte for layers, document the asymmetry.** Cheapest, but visibly wrong for
     an Outline product feature on masked nodes; do not ship without explicit acceptance.
  Whichever is chosen, make both Layer and Folder render the same test fixture with the same
  matte shape and assert identical outline shape/placement. Also remember a paged node matte
  (`MaskKey::Data::virtualTexture`) requires demand marking before any pass that samples it;
  filter masks are never paged and need none (`WavePass.h:29-31`).

### 2.5 Width unit decision, camera, DPR and export

Let `frame.size()` be the FilterFrame target size in **device pixels** for the viewport
(`mFilterFrame->resize(deviceSize())`, `MainDisplayWidget.cpp:719-724, 1131-1155`) and for
export `originSize` (`ExportRenderer.cpp:261-270`). The camera's `viewMatrix()` uses
`mScreenSize` in **logical pixels** and `devicePixelRatio()` separately
(`CameraInfo.h:36-42, 154-172`; `CameraInfo.cpp:150-172`). Consequently:

- viewport mapping world → device pixels has scale proportional to
  `camera.scale() * camera.devicePixelRatio()` (for a 1:1 canvas; `waveContentToScreen`
  with `aCompositeSize = frame.size()` confirms this because `ndcToPixels` uses device size
  while `viewMatrix` orthographic uses logical screen size, `WavePass.h:106-120`);
- export mapping world → origin texels has scale `camera.scale() * 1` because
  `ExportRenderer` calls `camera.reset(originSize, 1.0, nativeSize, ...)` and sets
  `camera.scale(originScale)` for a reduced preview origin (`ExportRenderer.cpp:324-330`);
  the FBO chain then resamples origin → `plan.renderSize` (`:365-383`);
- export preview uses a reduced origin (≤480 px long side) and the same chain, so a
  world-space-width outline shrinks with the origin and grows with the chain, preserving
  its ratio to the artwork; a device/output-pixel-width outline would not.

Therefore:

- **Recommended first-slice width semantics: project/world pixels (call it "Canvas px" in
  the UI).** Radius in frame texels = `width * camera.scale() * dpr`
  (viewport `dpr = camera.devicePixelRatio()`, export `dpr = 1`), and inside JFA distance
  comparisons use that radius in the frame's own texel grid. This is isotropic in the
  rendered screen plane, independent of the node's rotation/non-uniform layer scale
  (because the layer's transform has already rasterised its silhouette), scales with
  camera zoom, and agrees between viewport, reduced preview, native export and resampled
  export.
  - Note: if the node is inside a non-uniformly scaled parent, a world-space isotropic
    stroke stays isotropic on screen, which is likely the desired "document-level stroke"
    look. If the product wants a stroke that warps with the layer (content-pixel stroke),
    standard screen-space JFA with one scalar radius cannot express the ellipse; see §3.6.
- **Do not use Blur's `camera.scale()`-only conversion.** It is missing DPR and is a
  content-space blur (world matrix singular values include layer scale). `WorldBlurMath.h`
  accumulates `SRTExpans` transforms, and `LayerNode.cpp:648-658` multiplies by camera zoom
  only. An outline copying that formula would render at half width on a 2× display relative
  to the artwork, and would inherit content-space anisotropy without the JFA metric support.
- **Camera rotation/flip:** screen-space distance is invariant under rotation/flip when the
  camera scale is uniform; the composite has already been transformed by the camera before
  the filter runs. No extra camera matrix is needed for an isotropic screen-space outline;
  only the scale factor for width and the content-space mapping for masks. Non-uniform
  camera scale does not exist (`CameraInfo` has one `mScale`).
- **Export scaling tests:** compare at equal final output size: (a) viewport-style render at
  dpr=1 and dpr=2 with `camera.scale` adjusted so `scale*dpr` maps world units to the same
  number of device texels, (b) full export at native origin downscaled to output size versus
  viewport zoomed to the same output size, (c) reduced preview origin versus direct render
  at the preview size. Assert outline width in output pixels matches
  `width_world * (output_pixels / world_extent)` within AA tolerance, and assert geometry
  placement matches the silhouette.
- **Opacity:** final layer/folder opacity is already applied after the filter stack
  (`LayerNode.cpp:760-769`, `FolderNode.cpp:448-460`). Animating node opacity (nonzero) does
  not change source alpha in the isolated composite, so outline shape/coverage is invariant
  except the `opacity <= 0` early return (`LayerNode.cpp:251, 516-518`; `FolderNode.cpp:147`
  check). Outline's own Opacity channel multiplies its coverage in the composite; node
  opacity then scales source and outline together at present. Test both.

### 2.6 Premultiplied alpha math for the composite pass

The composite slot is premultiplied RGBA8. Let `S = (Sr, Sg, Sb, Sa)` be the source sample
(straight colour `Cs = Srgb/Sa` only where needed), `C` the straight outline colour, `cov`
the outline coverage (already multiplied by mask and outline opacity), and
`O = (C.rgb * cov, cov)`.

- **Outer outline behind source** (source over outline):
  `out = S + O * (1 - Sa)`, i.e. RGB `= Srgb + C.rgb * cov * (1 - Sa)`,
  alpha `= Sa + cov * (1 - Sa)`. Where `cov=0`, `out == S` exactly (source alpha/colour
  preserved). Where `Sa=1`, outline contributes nothing behind opaque source. At a
  fractional edge both terms are premultiplied, so no dark/light fringe is introduced. Do
  not compute `out.a` from unpremultiplied colour or multiply `S.rgb` by `(1-cov)` again.
- **Inner outline over source (if shipped):** replacing the interior's colour while
  preserving the source's alpha/antialiasing is
  `out.rgb = Srgb * (1 - cov) + C.rgb * Sa * cov`, `out.a = Sa` (premultiplied form of
  `mix(Cs, C, cov)` at source coverage `Sa`). If instead the inner stroke is an opaque
  premultiplied layer over `S`, it would change alpha at fractional edges; decide and pin
  in tests. Do not let an inner stroke raise alpha beyond the source silhouette.
- **Centered** if ever offered: split width into outer/inside radii and combine both; do not
  ship an unlabelled ambiguous mode.
- **Anti-aliasing:** use a 1-frame-texel coverage transition in the final composite
  (`clamp((radius - dist)/aa + 0.5, 0, 1)` or equivalent) rather than a binary comparison;
  width near 0 should fade continuously. At DPR 2 this AA is one device pixel (physical),
  which is the correct rasterization scale; compare logical appearance after scaling in
  tests rather than requiring identical device pixels.
- **Masks:** multiply `cov` by the Amount mask value sampled in content space (neutral 1
  outside the field as recommended in §0 item 9; define and test). Mask alpha is 8-bit and
  may use the existing `FilterMask::texture()` (un-paged, mip chain). If the node matte is
  used for silhouette gating, its reconstruction should match the existing matte's
  `sampleMask` path (`LayerSampling.glsl:366+`, `LayerMaskFrag.glsl`), including paged
  matte handling and demand marking.
- **Stack order/blend:** the outline result is a composite slot at that stack position.
  A later Blur/Wave/HSV sees source+outline as its input; an earlier Blur/Wave changes the
  source alpha the outline seeds from (e.g. Blur before Outline produces a soft silhouette
  and an outline around the blurred shape). HSV after Outline adjusts the outline colour
  (and its unpremultiply of low-alpha pixels can amplify quantization; test). The layer/
  folder blend mode and node opacity are applied once at presentation to the combined
  composite (`drawBlendPresent`), so a non-Normal layer blend mode blends source+outline
  together against the scene — document this rather than applying the layer blend to source
  and outline separately.

---

## 3. (2) JFA design for this renderer

### 3.1 Seed extraction from continuous alpha

Input is RGBA8 premultiplied composite alpha `A ∈ {0/255, …, 255/255}`; source RGB is not
needed for the field. Key facts and choices:

- **8-bit quantisation is a hard ceiling.** `A < 1/255` is zero; soft gradients and
  semi-transparent fills are quantised to 8-bit before the filter. State this in the
  feature spec/tests; do not design a 16-bit-accurate contour and then be surprised by
  8-bit stepping. Low-alpha content `A = 1/255, 8/255, 32/255, 127/255, 128/255, 200/255`
  must be tested.
- **Do not use a binary `A >= 0.5` mask for the output.** That pops when animated/soft
  content crosses threshold and makes uniformly low-alpha content disappear. A workable
  continuous rule:
  1. **Seed boundary extraction:** find the `A = 0.5` iso-contour from bilinear/neighbour
     alpha. Seed boundary texels with a **sub-pixel point** rather than a texel centre:
     e.g. from local gradients/separable linear interpolation along the alpha transition
     (for a ramp `A(x) = 0.5 + g·(x−x0)`, `x0 = x − ((A−0.5)/|g|²) g`; clamp the correction
     to ~1 texel), or emit multiple sub-pixel seeds per boundary cell from marching-squares
     edge intersections. Store the seed's frame-space coordinate (float or fixed-point)
     and mark all other texels invalid. Include both outer and hole boundaries; do not seed
     only one side unless you also store side/validity and prove nearest-distance
     correctness.
  2. **Final signed distance/coverage:** compute distance to the nearest valid seed and
     determine inside/outside sign from continuous alpha/coverage (not only a threshold):
     a pixel with fractional alpha near the boundary can use the reconstructed signed
     distance `d_signed ≈ (A(p) − 0.5)/max(|∇A|, ε)` in the edge band, blended with the
     JFA distance to the sub-pixel seed outside the band. At minimum, use the continuous
     signed distance to the sub-pixel contour for the coverage ramp so animating alpha
     does not pop. Pin exact expected values in pixel tests.
  3. **Low-alpha / no-0.5-contour fallback:** a connected component whose peak alpha is
     below 0.5 has no 0.5 contour. Decide the product rule explicitly. Options: (a) seed
     at the support boundary (`A > 1/255`) and multiply outline coverage by a continuous
     factor such as `min(1, peakAlpha/0.5)` (faint content gets a proportionally faint
     outline, never vanishes discontinuously; requires storing seed/local coverage or an
     extra pass); (b) use a threshold that adapts to local max alpha (extra max pass; risk
     of inconsistency across components); (c) document and accept no outline below 0.5
     (conflicts with the brief's requirement — avoid). Option (a) is concrete and
     testable; it requires an extra channel or coverage sample at the seed.
- **Thin/soft features:** a 1-texel-wide line with alpha 0.5 has boundary cells on both
  sides; ensure seed extraction does not collapse/round both sides to one seed in a way
  that erases the line or makes its outline self-intersect. Test 1-px lines at 45°/axis,
  isolated low-alpha pixels, antialiased circles/rectangles at half-pixel offsets.
- **Frame edge:** do not treat off-screen pixels as transparent when extracting a
  silhouette: a shape touching the viewport border would otherwise get a false stroke
  along the border. Sample off-screen as edge-clamped (or explicitly mark unknown/no-edge)
  while output is clipped to the viewport; test opaque full-frame and shapes crossing the
  border. A full-frame opaque layer should have no visible outline band inside the frame
  for Outer.
- **Holes/concavities/disconnected components:** boundary seeds include internal holes;
  distance-to-nearest-boundary naturally outlines holes (outer stroke fills into the hole
  from the shape edge) and handles concave corners; decide whether "Inside" means near the
  outer contour only or also around holes (standard distance-to-boundary gives both;
  distinguishing hole contours needs topology/winding info — flag as an open semantic).
- **Alpha animation:** if the source alpha changes (paint mask, opacity of content,
  fading layer content), seeding changes accordingly; test a painted/erased mask and a
  layer whose own alpha is animated (distinct from node opacity, which must not change
  shape).

### 3.2 Target formats, precision, ping-pong

- **Do not store JFA coordinates in RGBA8 unorm or RGBA16F directly.**
  - RGBA8 unorm stores 1/255 steps; at 4K a coordinate is 3840 wide → ~16 px steps, useless.
  - RGBA16F has a 10-bit mantissa: at coordinate 2048 the ULP is 2 texels, at 4096 it is
    4 texels; normalised 0..1 coordinates have the same relative precision → several pixels
    at 4K. That turns the nearest-seed field jagged and can pick the wrong seed.
- **Recommended primary target: `GL_RG32F` (two float32 coordinates).**
  - Float32 represents integer coordinates exactly up to 2^24 and sub-pixel offsets far
    below 1/1000 texel at 8K; 8 bytes/texel; two ping-pong targets. At 1920×1080 that is
    ~16.6 MB per target (33 MB pair); at 3840×2160 ~66.4 MB per target (133 MB pair)
    [arithmetic, not measured]. Add a third/fourth channel only if packing validity/side/
    coverage is cheaper than recomputing it; `RGBA32F` is 16 B/texel (66 MB/132 MB per
    target at 1080p/4K).
  - `gl::Global` is `QOpenGLFunctions_4_0_Core` (`src/gl/Global.h:15`); RG32F attachments
    should be checked at runtime, not assumed. This tree already uses `R16F` in a scratch
    FBO (`FilterMask.cpp:345-370`), R32F textures (`MeshTransformer.cpp:552`) and R16UI
    page tables (`VirtualTexture.cpp:1303-1304, 1434`), so float/integer resources are not
    foreign, but `FilterFrame` itself has no capability check.
- **Fallback formats (ranked):**
  1. `RG32F`/`RGBA32F` primary if `glCheckFramebufferStatus` is complete and upload works.
  2. `RG32UI`/`RGBA16UI` integer coordinates (16-bit exact texel indices; 16-bit supports
     targets up to 65535; require `uvec` fragment output, `usampler2D`, integer clear /
     `glClearBufferuiv`, no blending/linear filtering). 4–8 B/texel.
  3. **Packed RGBA8 fallback** using the existing slot format: pack two 16-bit coordinates
     into R/G (x high/low) and B/A (y high/low), exact texel indices up to 65535 in 4 B/
     texel; decode/re-encode in shaders. This preserves the existing pool/format and is a
     strong graceful fallback; sub-pixel seed positions are then reconstructed from alpha
     gradients in the composite pass instead of stored (or use 12.4 fixed point if the
     frame side < 4096, with a documented limit).
  4. If even a packed exact target cannot be allocated/completed, **do not crash or draw
     null**: log once and fall back to passing the source through unchanged (or the
     documented product fallback); never call JFA passes on a texture with id 0.
- **Renderer format hazards:** `Texture::create` verifies level 0 and drops the GL name on
  failure (`gl/Texture.cpp:365-455`), but `FilterFrame::appendSlot` asserts
  `isComplete()` on every slot (`FilterFrame.cpp:279-288`) and `Texture::create` ends with
  `XC_ASSERT(glGetError()==GL_NO_ERROR)` (`Texture.cpp:490-492`). New JFA target creation
  must not assert on an unsupported format; probe/check and return failure. Also
  `Texture::create`'s residency accounting switch only knows external formats
  (`GL_RED`=1 B, `GL_RG`=2 B, `GL_RGBA`=4 B; `Texture.cpp:496-516`), so RG32F/RGBA32F
  bytes are undercounted in `FrameStats`; add cases if stats matter. Integer targets need
  `glClearBufferuiv`/`glClearBufferfv` and no blend; float targets should not use
  `glClearColor` assumptions blindly. `drawQuad` currently always calls
  `glDisable(GL_BLEND)` for non-HSV and sets `uColor` etc.; JFA passes will likely need a
  separate fullscreen helper or explicit uniform/format handling rather than overloading
  the 18-argument `drawQuad` (`FilterFrame.h:206-218`, `.cpp:767-1055`).
- **Ping-pong slots and lifetime:**
  - Keep two coordinate targets (A seed/current, B scratch) inside `FilterFrame`, lazily
    created and freed on `resize()` like the blur ladder (`ensureLadder`/`resize`,
    `FilterFrame.cpp:260-307`), **not** taken from the RGBA8 slot pool. A third target is
    only needed if seed extraction/subpixel reconstruction is split.
  - The RGBA8 source slot is the current composite in the stack. Acquire one output
    `ScopedSlot` for the final composite (do not read and write the same texture); hold it
    and the source slot until the helper returns. Hold all `ScopedSlot`s in a strict
    nested order (remember `release()` is depth-only, `FilterFrame.cpp:346-350`); do not
    release a scratch slot and then acquire another while an outer slot is held.
  - Do not reuse `mTexturesL`/`mTexturesL2` (blur ladder) or the `Kind_LayerMask`/`Kind_Mix`
    scratch slots as JFA targets: a nested/adjacent filter call overwrites them and the
    blur ladder's ownership assumptions are per-call.
  - `clearAll()` (`FilterFrame.cpp:309-323`) only clears RGBA8 pool slots; JFA targets must
    be fully overwritten by the seed pass every time (or explicitly cleared with the right
    clear call). Do not rely on the previous frame's contents; `clearAll` is called at the
    start of every viewport/export frame but not necessarily for every nested call.
  - Each `FilterFrame` owns its targets. Do not share JFA targets/FBOs across the viewport
    `FilterFrame` and the export/preview worker `FilterFrame`s: each export/preview creates
    its own `ExportRenderer` and `FilterFrame` in its own context
    (`ExportRenderer.cpp:261-270`, `src/gui/export/ExportPreview.cpp:243-280`,
    `src/gui/export/ExportQueue.cpp` worker context). GL objects are context-owned; a global
    static scratch would race or bind a foreign id. (The `gl::Audit` per-thread state is
    already designed for two rendering threads, `gl/Audit.cpp:20-30`.)

### 3.3 Pass structure

A concrete minimum pipeline:

1. **Seed pass** (reads `srcTexture` RGBA8, writes JFA target A):
   - Extract boundary seeds from alpha (and optional mask/matte if silhouette gating),
     compute sub-pixel seed coordinates in frame texel space, write seed x/y (or invalid
     sentinel) for every texel. Full-screen overwrite; every pixel written (no reliance on
     clear). If packed fallback, write packed 16-bit coords.
2. **Jump passes** (`k = 0…` with `step = N/2, N/4, …, 1` or the proved radius-limited
   sequence):
   - Read target A (current seed for each texel), inspect the 9 candidate neighbour texels
     at offsets `(±step, 0)`, `(0, ±step)`, `(±step, ±step)` in the same target, compare
     squared distance from the current fragment's centre to each candidate seed vs the
     current best, write the winning seed x/y into target B. Flip A/B each pass.
   - Disable blend; no filtering on integer/coordinate targets (neighbour reads are exact
     `texelFetch`); handle target bounds (outside = invalid) explicitly.
3. **Composite pass** (reads `srcTexture` RGBA8, current seed target, optional mask and
   node matte; writes output RGBA8 slot):
   - Reconstruct distance/subpixel signed distance from nearest seed and source alpha;
     apply metric/radius (in device texels), width coverage, opacity, mask, placement
     (outer/inner/centered) and premultiplied compositing (§2.6).
4. If `OutlineState` colour animation/keys need preview, all params are uniforms; no extra
   passes.

Pass count: for 1080p, target `N=2048` → 11 jump passes + seed + composite = 13 full-screen
passes; 4K `N=4096` → 12 + seed + composite = 14. Run them back to back inside one
`outlineTexture` call; there is no inter-frame persistence.

### 3.4 1+JFA / exactness / holes / edges

- Standard JFA is an approximation of the exact nearest-seed Voronoi field: the 1D/2D jump
  sequence can miss the exact nearest seed in adversarial seed layouts (thin spikes,
  holes, narrow channels, large seeds gaps), and its result depends on pass order and ties.
  Consequences for Outline:
  - **Add a resolve/extra pass or use 1+JFA**: at minimum test whether a final
    step-1 neighbour pass (or an extra pass at each scale, the 1+JFA family) changes the
    outline on thin/hole/concave fixtures; if it does, keep it. Do not claim exact Euclidean
    distance without a proof/fixture.
  - **Deterministic tie-breaking:** when squared distances are equal, prefer a stable
    ordering (e.g. lower seed index = y*width+x, or lexicographic coordinate) rather than
    relying on driver/shader evaluation order; otherwise repeated renders can flicker and
    regression tests become unstable. At medial axes, equal distance seeds can pick
    different sides; make the rule explicit.
  - **Small radii:** for very small widths (e.g. <= 4–8 device px), an exact local
    gather/loop over alpha may be cheaper and exact; consider a direct path as a testable
    alternative/optimization, not a silent mismatch. If the JFA path and direct path both
    exist, they must agree within coverage tolerance.
  - **Holes/thin features:** seed both sides of every boundary; test 1-px holes, 1-px
    bridges, concave L/U shapes, antialiased rings, disconnected components and
    shapes touching the frame edge. A hole's outside outline naturally fills inward from
    its boundary; if "Inside" should exclude hole boundaries, that is a separate product
    requirement (needs topology, not plain distance).
  - **Frame border:** as §3.1, avoid border seeds from off-screen transparent sampling;
    test full-frame opaque, half-frame touching each edge, and content crossing the frame.

### 3.5 Pass count, radius bounds, large-width strategy, performance

- **Radius bound / pass count:** For a full-screen field, jump count is
  `ceil(log2(max(frame.width, frame.height)))` (plus seed/composite): 13 total at 1080p,
  14 at 4K. A radius-limited JFA that starts at `ceil(log2(maxRadius))` and never visits
  seeds farther than the radius is a different algorithm; it must be proven to converge
  for nearest seed within `R` for all directions/concavities (a seed at distance <= R can
  require a jump larger than R only if a smaller sequence cannot reach it; simply stopping
  the standard sequence early is not equivalent to bounded search and can leave holes).
  Either implement standard full-screen jumps (12–14 passes) or a carefully tested
  radius-bounded variant/downsample ladder; do not write the brief's formula into the code
  as an assumption.
- **Large width:** with `W` larger than the frame or hundreds of pixels, full-res JFA is
  still the same pass count (distance is computed up to screen extent), but coverage only
  needs `W`; memory bandwidth and per-pass cost dominate. Options:
  - **Cap and expose** a maximum Width in the UI/renderer (e.g. ladder limit) with visible
    clamp; honest and testable. A filter that silently stops growing is worse than a
    labelled bound.
  - **Downsample ladder** like Blur (`FilterFrame::blurLadderLevel`, `FilterFrame.cpp:355-385`):
    downsample alpha/source to level `L` so radius in level texels is bounded (≤ 16–32 px),
    run JFA at that size, upsample the distance/seed field (float) and composite at full
    resolution. Must preserve thin features (coverage-aware downsample; 1-px line at
    level>0 can vanish) and avoid coarse seed quantisation; add a pixel gate for thin
    features at every ladder level. A simpler reduced-resolution ladder for the *field*
    only (seed target allocated at reduced size) is still a new mechanism, not free reuse
    of the blur ladder; scope it explicitly or defer.
  - **Fallback:** if no format/target can be allocated or the frame is enormous, pass the
    source through and log once rather than crash/draw null. If the product needs a
    visual fallback, a hard cap or a simple CPU/width-limited fallback is a separate
    decision; do not silently substitute a blur (it changes appearance).
- **Performance / live preview (estimates, not measured):**
  - Existing filter isolation costs ~2 ms at 1080p and ~3 ms at 4K for a 3-layer folder
    with blur-ready composite (measured in `FilterStackModel.h:222-240` / `live_step_cost`);
    JFA adds 13–14 full-screen passes. A full-screen RG32F pass at 1080p touches ~8.3 MB
    read + 8.3 MB write (16 B per texel with 3×3 neighbour reads much more — each fragment
    reads 9 seeds = 72 B + writes 8 B, ~80 B/texel ≈ 166 MB per pass × 13 ≈ 2.1 GB traffic
    for 1080p per outline; 4K is 4× ≈ 8.6 GB) [arithmetic/inference; cache reuse will
    reduce actual DRAM traffic]. This is likely tens of milliseconds on the target GPU and
    too slow for a 60 fps live scrub without a reduced-resolution/quality strategy; measure
    with `live_step_cost` on the target device before claiming live preview. A seed-target
    pass with 3×3 reads is bandwidth-bound, not ALU-bound.
  - Live preview contract already exists: `FilterRowModel::previewValue` writes one
    rewriteable command and repaints each drag step; `filter_live_pixels` asserts the frame
    changes before release, release equals last preview, and one undo restores byte-exactly.
    Wire Outline width/opacity through the same path and add those assertions; if the cost
    is too high, use a preview-only reduced-resolution ladder/quality level (a deliberate,
    separately labelled preview mode — not a silent difference between preview and export;
    final export must render full quality and preview/export at equal output size must
    match within tolerance).
  - `FilterFrame::clearAll` is per-frame; JFA targets are not cleared, so no whole-frame
    clear cost beyond seed overwrite. Avoid allocating JFA targets every call (lazy
    creation on resize as the slot pool does).

### 3.6 Content-space width (if the product insists) and its metric problem

An isotropic screen-space JFA radius cannot equal a content-space stroke under
non-uniform scale or rotation: a content-space circle maps to an ellipse in the frame.
The world-space width recommendation in §2.5 avoids this. If content-space width is
required later, concrete options are:

- run the distance field in **content space** for a layer (content-sized target, then map
  to screen), which is a different target size/orientation, breaks the uniform
  screen-space filter stack for folders/mixed sizes and complicates compositing with
  shared folders; large scope.
- keep screen-space JFA but evaluate an anisotropic metric using the node's inverse
  linear transform for distance/coverage; nearest-seed selection under a non-Euclidean
  metric requires care (JFA propagation compares distances; use the metric in the compare
  and cover non-invertible/degenerate transforms like `wavePassFor` does,
  `WavePass.h:178-190`). This is a real algorithm change, not a uniform radius tweak; at
  minimum test a 2:1 scale and 90° rotation with known ellipse axes.
- for Folder composites, there is no single child transform; define content space as the
  folder's local frame/canvas (`maskContentImageOffset(ObjectType_Folder, ...) = 0`,
  `WavePass.h:124-130`), which still leaves per-child nonuniform transforms represented
  in the rasterised silhouette — a folder stroke in its local frame is again an
  anisotropic metric in screen space.
State the choice in the UI label ("Canvas px" vs "Layer px") and do not ship ambiguous
"px" when content vs world semantics differ.

---

## 4. (4) Where LayerNode/FolderNode filter loops could be unified without scope creep

### 4.1 Current duplication and divergence

The two filter loops are near-duplicates (`LayerNode.cpp:626-714`,
`FolderNode.cpp:298-386`):

- Both build `live` (`filterEnabled && filterValueIsActive`), both loop
  `mTimeLine.filters()`, both construct `MaskInput` from
  `filterMask(type, Amount/TimeOffset)`, both use the same HSV/Blur/Wave call sequence and
  `scratchSlots` ownership, and both compute `contentMapping()` with
  `waveContentToScreen(..., maskContentImageOffset(...))` (`LayerNode.cpp:604-625`,
  `FolderNode.cpp:260-279`).
- Differences that are *node lifecycle*, not filter math:
  - Layer: `mCurrentMesh`/`LayerSampleSource` checks, `worldOpacity`/`renderLayer` with
    `opacityScale = 1/worldOpacity`, bone-aware world matrix
    (`expans.bone().outerMatrix()`), image offset + content clamp for Wave, layer matte
    before filters, clippee rendering after `render`, mask preview for both FilterMask and
    node matte, direct-shader HSV path.
  - Folder: child render units/depth sort, `ownOpacity`/`opacityScale = aInfo.opacityScale /
    ownOpacity`, no image/bone/clamp, folder matte after filters and its demand marking,
    non-Normal blend capture/present, `previewTarget` only checks `maskPreview` in
    `render()` (note the `maskPreviewKey` branch inside `renderComposite` depends on the
    folder being composite for another reason, e.g. a painted matte or filter; check whether
    a fresh unpainted folder matte preview should isolate — out of scope unless touching
    preview), clippees rendered before composite.
  - Existing divergence already demonstrated by the matte order (§2.4) and preview
    predicates.

### 4.2 Recommended seam

Extract **pass application and pass inputs**, not node lifecycle:

- New internal helper (e.g. `core::FilterStackRun` in `src/core/FilterStackRun.h/.cpp`, or
  methods on `FilterFrame`) with a context struct containing:
  - `FilterFrame& frame`
  - `const TimeLine& line` (for stack + filter masks) and `const TimeKeyExpans& expans`
  - `ObjectType nodeType`, `const RenderInfo& info`, `const QMatrix4x4& worldMatrix`
    (already chosen bone-aware by the caller), `QVector2D imageOffset`, `QSize contentSize`
    (empty for folder), `bool hasContentClamp` (layer vs folder)
  - optional callbacks for any node-specific predicate; prefer plain data + `nodeType`
    so the helper does not include/expose node internals.
- Helper functions:
  1. `contentToScreen`/`screenToContent` for the frame (calls `waveContentToScreen` with
     `maskContentImageOffset(nodeType, imageOffset)` once, as both loops do).
  2. `waveParamsForContext` (sets clamp only when `contentSize` valid/layer, preserving
     `wavePassFor`'s zero-strength-on-collapse behaviour).
  3. `applyFilterStack(ctx, GLuint& srcTexture, int& srcSlot)` returning the final
     texture/slot and owning its own `scratchSlots` vector. It loops the stack, handles
     `live()`, masks, HSV/Blur/Wave and **Outline** in one place. Callers keep their
     isolation/presenting code unchanged.
  - The helper can take a small `FilterPassInputs` per entry or use public
     `TimeLine`/`TimeKeyExpans` APIs; it should not know about `mCurrentMesh`, child units,
     `ownOpacity`, clipping frames, or preview overlays.
- Keep in nodes: isolation slot setup/clear, renderLayer/children, clippees, matte
  application (pending §2.4 decision), mask preview, blend/present opacity, early exits,
  direct HSV path. Do **not** try to unify the direct HSV bake, clipping, folder child
  collection, paged matte demand, or the preview asymmetry in the same slice; those are
  behaviour changes and scope creep.
- Tests for the seam: existing `filter_live_pixels`, `filter_wave_shape_pixels`,
  `wave_pass_pixels`, layer/folder mask tests; add a headless or GL comparison test that
  renders equivalent layer and folder contents (single layer inside folder, same transform)
  through HSV/Blur/Wave/Outline and compares pixels where semantics are meant to be equal.
  Also ensure the helper's `FilterActivity`/mask lookup is the only copy of that logic so a
  future filter cannot diverge between Layer and Folder again.

---

## 5. (5) Duplicate/parallel pass hazards and tests needed

### 5.1 Hazards to guard against

1. **Divergent duplicated loops:** today's HSV/Blur/Wave branches exist twice
   (`LayerNode.cpp:626-714`, `FolderNode.cpp:298-386`). Adding Outline to only one, or
   updating one ordering (matte/preview/clamp) is a silent bug. Use the §4 helper or at
   minimum add the same Outline branch and a layer-vs-folder pixel fixture.
2. **Divergent type tables:** `isFilterType`, `TimeLine::storageModel`,
   `kTimeKeyNames` / order array, filter-stack canonical lists (`TimeLine.cpp:550, 1712`),
   `FilterActivity`, `ChannelSpec`, `KeyEasing`, `StateKey`, `TimeKeyBlender`,
   `FilterStackModel` switches, `ToolWidget` mask field list, `tool_MaskPanel` hardcoded
   lanes and theme/graph tables. Prefer deriving from a single `isFilterType`/`FilterRowModel`
   predicate where practical; add compile-time/runtime assertions or tests that enumerate
   every filter type.
3. **State-key cleanup:** `TimeLineUtil::removeFilter` currently drops channel keys but
   not state keys (and not filter masks). Outline state (colour/placement) would orphan;
   fix in the same change and extend `filter_stack_model`/`inspector_view_model` undo
   tests to assert state removal/restore, base state restore, and no stale state in saved
   bytes.
4. **Ping-pong / scratch aliasing:** `FilterFrame::acquire/release` is depth-only, not a
   slot-id stack (`FilterFrame.cpp:325-350`). Holding `ScopedSlot`s across JFA passes and
   releasing/acquiring out of order can alias a live slot; keep a single helper with
   strictly nested scopes, hold the source slot untouched, and write the composite into a
   distinct output slot (never sample and render the same texture). Do not use the shared
   blur ladder (`mTexturesL`/`mTexturesL2`) for JFA ping-pong. `resize()` resets
   `mAcquired = 0` and destroys all targets (`FilterFrame.cpp:290-307`); never call it
   during an active render/with live scoped slots.
5. **Target lifetime across frames/contexts:** `clearAll()` clears only RGBA8 slots
   (`FilterFrame.cpp:309-323`); JFA targets must be overwritten every seed pass or cleared,
   and must be freed/recreated on `resize`. Each viewport/export/preview worker owns its
   own `FilterFrame`; do not use static/global GL targets, textures or FBOs across contexts
   (`ExportRenderer.cpp:261-270`, `ExportPreview.cpp:243-280`, `ExportQueue.cpp` worker).
   If a cache is added, key it on source/composite revision and state revision; stale seed
   fields across frames/edits are a visible ghosting bug.
6. **GL state/audit/format hazards:** `drawQuad` mutates viewport, blend, active texture
   units, uniforms and bindings and resets blend at the end
   (`FilterFrame.cpp:808-1055`); JFA passes must restore/leave the same state and clear
   integer/float targets correctly. Every sampled target must pass `gl::audit::texture`
   (`FilterFrame.cpp:780-803`, `gl/Audit.h`); a debug null asserts. `appendSlot` asserts
   completeness and `Texture::create` can abort on GL errors (`FilterFrame.cpp:279-288`,
   `Texture.cpp:490-492`), so format probing/fallback is mandatory before using float/int
   targets. Integer targets need `uvec` outputs and no blending; `drawQuad`'s non-HSV path
   disables blend but its shaders/uniforms are not designed for integer outputs.
7. **Export/preview concurrency:** export/preview workers are separate threads/contexts
   with sharing; the export dialog holds the viewport write lock and
   `ExportJobController::aboutToStart` stops preview before starting a job
   (`AGENTS.md` / export notes; `ExportPreview.cpp` context creation). Keep all Outline
   state per-context/per-instance; do not mutate the document from the renderer; do not
   share `FilterMask::texture()` GL names across contexts without the existing per-context
   ownership (filter masks upload lazily in `FilterMask::texture()` on the current context;
   preview/export have their own context and share resources, check that lazy texture
   creation there is safe as for the existing filters).
8. **Live preview / undo path:** `FilterRowModel::previewValue` must handle Outline's
   channels and state; otherwise the scrub writes nothing or only commits on release
   (fails `filter_live_pixels`). Colour picker/state writes need the one-undo-command
   pattern (`StatePlacement`/`WaveShapeSetCommand` shape) rather than editing state in
   place without a command; keyboard/focus and QML teardown `emptyRow` stub must stay
   complete to avoid TypeErrors.
9. **Performance/geometry hazards:** JFA pass explosion when a large width is scrubbed
   each frame; guarantee `FilterActivity` culls width 0/opacity 0 and consider preview
   throttling/reduced resolution; do not hold the render lock or allocate targets per
   pass; no CPU readbacks.

### 5.2 Tests needed (beyond the existing filter gates)

**Model/serialization/UI (headless, QtTest/Catch2):**

- `OutlineKey`/`OutlineStateKey` data defaults, clamps, preset, channel read/write through
  `ctrl::graph::Channel`, playback easing per channel and step-held colour/placement,
  base-value-only liveness, `filterValueIsActive` threshold behaviour.
- Serialization round trip at the new format minor: filter stack entry, both channel
  tracks with easing/proportional state, `OutlineStateKey` colour/placement (base and
  keyed), painted amount mask, corrupt/invalid payload rejection; old-version reads still
  work; `TimeLineUtil::addFilter` default and undo/redo; `removeFilter` removes channels +
  state + masks with undo restoring all; duplicate add no-op.
- `filter_stack_model`/`inspector_view_model`/`inspector_live_scrub`/`filter_card_geometry`
  extended for Outline: catalog entry/name, add/remove/reorder/enable, summary,
  channel dots/seed, width/opacity scrub live preview + release + one undo, colour state
  change undo, no TimeOffset mask row, mask paint/clear enable and field creation,
  card header geometry with the new rows, QML teardown no TypeErrors.
- Mask tool model: Outline amount field appears, time-offset does not; painting writes
  `TimeLine::filterMask(TimeKeyType_Outline, Amount)` and clearing restores one undo;
  layer/folder content rect; `tool_MaskPanel` lane if still live.

**Pixel gates (GL, display class through `tests/support/headless-x.sh`; use the
`filter_frame_fixture` / `FilterFrame` style and actual pixel/alpha assertions):**

- Silhouette/seed extraction: antialiased circles/rectangles at fractional pixel offsets
  (e.g. 0.25/0.5 px shifts), 1-px lines at axis/45°, corners/concave L/U, holes/rings,
  disconnected components, shapes touching/crossing each frame edge, full-frame opaque;
  expected alpha coverage and outline alpha at named pixels, not only "some pixels differ".
- Fractional alpha: uniform fills alpha 1/255, 8/255, 32/255, 64/255, 127/255, 128/255,
  200/255, soft alpha gradients, semi-transparent PNG-like content; no binary popping when
  animating alpha across 0.5; low-alpha component has defined non-zero or explicitly
  documented/faded result per product rule.
- Premultiplied compositing: exact outer-outline-over/under formula at edge pixels, source
  alpha preserved where cov=0, no dark/light fringe on semi-transparent fill, inner outline
  preserves source alpha (if shipped), mask multiply and neutral outside rule, non-Normal
  layer blend mode, outline colour/opacity changes; preview/release/undo byte-identical
  around live width/opacity/colour changes.
- Geometry/metric: layer rotation 0/33°/90°, non-uniform scale (e.g. 2:1), camera zoom and
  rotation, camera flip; world-space width expected in output pixels; camera scale * DPR
  relation; DPR 1 and 2 renders at equal device output; reduced-preview origin vs direct
  render; export at native vs downscaled output at equal final size; width 0/tiny identity
  vs direct path; max width cap/ladder behavior if present.
- Matte/mask/clipping: layer matte, folder matte, partial/soft matte, painted filter mask
  inside/outside content rect, paged matte (VT on/off control), clipped layer/folder,
  layer-vs-folder same-shape parity; animated layer opacity (0→1) leaves outline coverage
  unchanged and scales composite only; animated content alpha changes shape as specified.
- Stack order: Blur→Outline, Outline→Blur, Wave→Outline, Outline→Wave, HSV→Outline,
  Outline→HSV, Outline inside nested folder with parent/child outlines, outline on masked
  node; assert expected differences and no fringes.
- Robustness/fallback: repeated renders byte-identical (tie-breaking determinism); target
  format fallback path (force packed RGBA8/forced no-float via an env control if added) and
  failure/no-GL-null behavior logs rather than crashes; large width performance/limit test
  as a tool measurement (not a ctest gate) using `live_step_cost`-style fixture; export
  worker path e2e through `ExportQueue` if the outline should render in exported files.

---

## 6. Open product decisions / underspecified brief items (must answer before code)

1. **Stroke placement:** Outer only in first slice, or Inside/Centered with explicit UI
   and separate alpha/compositing semantics? Do not ship ambiguous "Outline" mode.
2. **Width metric:** confirm Canvas/world px (recommended) versus content/layer px
   (requires anisotropic metric). Specify the UI label and max width; document whether
   layer non-uniform scale/rotation changes stroke thickness.
3. **Low-alpha rule:** what exactly should uniformly low-alpha content (peak < 0.5) do?
   "Defined and sensible" is not a pixel contract; choose fade-with-coverage, adaptive
   threshold, or another rule and specify expected pixels.
4. **Matte order:** choose uniform post-filter matte gating for Outline vs reordering
   folder mattes vs documenting asymmetry; define whether a matte also clips added outline
   and whether hidden content may seed a folder outline.
5. **Inside-edge/hole semantics:** does Inside stroke follow hole boundaries and frame
   boundaries? Frame border handling (no artificial border stroke) should be explicit.
6. **Colour/placement keying:** confirm colour is a state (step-held, not a graph channel),
   whether colour/mode can be keyed through state keys in the UI, and whether the card's
   single key dot keys channels only (like Wave's `knockNewWave`) or also creates a state
   key.
7. **Blend-mode semantics:** confirm layer/folder blend applies to source+outline as one
   composite (current pipeline) rather than blending outline separately.
8. **Mask scope:** confirm Amount-only mask, outside-content behavior, and whether the
   mask field should ever expand to cover the outer outline (currently it cannot be painted
   outside the node content rect).
9. **Range/quality bound:** max width in world px, whether large widths use a cap or a
   downsample ladder with documented quality loss, and whether preview may be reduced
   quality while export is full quality. Performance target (live preview ms/1080p/4K)
   should be set from a measured `live_step_cost` run on the reference GPU before claiming
   usability.
10. **Fallback policy:** on unsupported GL formats or allocation failure, should Outline
    pass through unchanged, use the packed RGBA8 fallback, or show a UI warning? Existing
    pipeline has no user-visible filter failure surface (`gl::Audit` logs once / asserts in
    debug), so decide how the product reports it.

---

## Appendix A — Quick file reference map

| Area | Files / lines |
|---|---|
| Filter types, stack entry | `src/core/TimeKeyType.h:17-49` |
| Channel storage / state | `src/core/TimeLine.h:48-53`, `src/core/ChannelSpec.cpp:10-105`, `src/core/KeyEasing.h:34-62`, `src/core/StateKey.cpp:13-29`, `src/core/TimeKeyBlender.cpp:280-296, 653-860` |
| Filter serialization/version | `src/core/TimeLine.cpp:26-58, 537-646, 1336-1525, 1695-1745`, `src/core/FormatVersion.h:131`, `src/ctrl/ProjectLoader.cpp:283-301` |
| Activity/liveness | `src/core/FilterActivity.h:14-52`, `src/core/LayerNode.cpp:457-494`, `src/core/FolderNode.cpp:115-143` |
| Layer filter path | `src/core/LayerNode.cpp:236-770` (isolation/composite), `:944-1025` (content mapping/matte) |
| Folder filter path | `src/core/FolderNode.cpp:115-462` |
| FilterFrame slots/passes | `src/core/FilterFrame.h:24-34, 59-79, 83-218, 250-271`; `src/core/FilterFrame.cpp:245-475, 477-606, 702-1063` |
| Shaders / premultiplied layer | `assets/shaders/LayerDrawingFrag.glsl:164-272`, `LayerSampling.glsl`, `LayerMaskFrag.glsl`, `MaskOverlayFrag.glsl` |
| Wave mapping / content space | `src/core/WavePass.h:11-190`, `src/core/WorldBlurMath.h:20-108` |
| Filter masks | `src/core/FilterMask.h:56-251`, `FilterMask.cpp:350-593`, `src/ctrl/MaskEditor.cpp:46-126, 170-220` |
| UI / card / catalog | `src/gui/qml/FilterNames.h:22-34`, `FilterStackModel.h:18-300`, `FilterStackModel.cpp:51-604`, `InspectorFilterCard.qml:12-79, 336-738`, `InspectorViewModel.h:94-196`, `ToolWidget.cpp:389-473`, `tool_MaskPanel.cpp:9-100` |
| Timeline/graph/theme | `src/ctrl/graph/graph_Channel.cpp`, `graph_Curve.cpp`, `src/ctrl/GraphEditor.cpp:2478-2550`, `src/ctrl/TimeLineEditor.cpp:788-960`, `src/gui/TimeLineEditorWidget.cpp:837-1010, 1277-1310`, `src/gui/theme/Colors.h:301-310, 385-410, 640-658`, `Graph.cpp:134-155` |
| Export / DPR | `src/gui/MainDisplayWidget.cpp:269-270, 710-728, 816-860, 1131-1155`, `src/ctrl/export/ExportRenderer.cpp:255-385`, `src/gui/export/ExportPreview.cpp:243-285` |
| Existing tests | `tests/filter_frame_fixture.h`, `tests/filter_live_pixels.cpp`, `tests/filter_wave_shape_pixels.cpp`, `tests/wave_pass_pixels.cpp`, `tests/wave_deform.cpp`, `tests/filter_stack_model.cpp`, `tests/inspector_view_model.cpp`, `tests/inspector_live_scrub.cpp`, `tests/filter_card_geometry.cpp`, `tests/layer_mask_pixels.cpp`, `tests/mask_mapping.cpp`, `tests/CMakeLists.txt:1635-1680, 2290-2510` |
