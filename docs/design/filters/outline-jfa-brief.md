# Outline filter (JFA) — workstream brief

**Date:** 2026-12-12  
**Branch/worktree:** `feat/outline-jfa` (from `feat/recovered-2026-10-28` at `221db3b7`)  
**Status:** design / critical audit; no implementation yet.

## Goal

Add an Outline filter to the existing layer/folder filter stack, using a GPU
Jump Flooding Algorithm (JFA) distance field. Treat this as a product feature, not
just a shader exercise: its silhouette, width, colour, alpha and compositing rules
need to be deliberate before optimizing passes.

## What the filter pipeline already does (verify during audit)

- Filters are `FilterEntry` stack items on a node's `TimeLine`; only HSV, Blur and
  Wave are filter types today (`src/core/TimeKeyType.h`, `TimeLine::filters()`).
- A live filter puts a layer/folder on the isolated **composite** path, represented
  in premultiplied RGBA in screen-sized `FilterFrame` slots. Layer and folder
  filter loops are currently separate implementations (`LayerNode.cpp`,
  `FolderNode.cpp`); feature work should avoid making them diverge further.
- Filter animation uses channel tracks (`TimeKeyType_*`) with per-component easing;
  Wave has additional step-held shape data (`WaveStateKey`). Painted filter masks
  (`FilterMask`) are content-space grayscale fields (Amount / TimeOffset).
- Filter inputs are generally in content space:
  - Wave maps through `layerToScreen`/`screenToLayer` and clamps content samples.
  - Blur converts content-space radii through the node's world transform/camera
    (`WorldBlurMath.h`), using a world-space ellipse in screen texels.
  - HSV's painted amount mask is sampled in content space.
- Layer mattes are applied inside the layer shader before composite filters; folder
  mattes are applied **after** the filter loop. Check what that implies for an
  outline's silhouette and consider whether the ordering is intentional for this
  feature.
- Final layer/folder opacity is applied at the presentation/blend step, after the
  filter loop (`presentOpacity`). Confirm this stays true for outline.
- The UI is `FilterStackModel` / `InspectorFilterCard.qml` / `FilterNames.h`, with
  catalog, reorder, per-property key dots, summaries, and optional mask paint
  controls. Do not add a control just because the backend has a parameter.

## Product decisions to settle first

1. **Stroke placement:** outer outline is the default product need. Decide whether
   inside/centred outlines are in scope now or later; don't ship an unlabelled
   ambiguous mode.
2. **Shape definition:** outline follows the node's visible silhouette (source
   alpha incl. antialiasing, layer/folder mask, folder children, clipping). Holes
   and concavities must behave predictably. Decide how folder matte order interacts
   with this.
3. **Width semantics:** what does "Width" mean in the UI?
   - content pixels (scales with layer and is anisotropic under non-uniform scale),
   - world units (isotropic, scales with camera/export but not layer scale), or
   - screen pixels (preview/export mismatch risk)?
   The answer must make preview, zoom, rotation, non-uniform scale and export
   resolution agree. A JFA isotropic screen-space distance is not automatically the
   same thing as a content-space stroke; solve the metric explicitly.
4. **Appearance:** colour, opacity, hard-vs-soft edge, width range, minimum
   sub-pixel width ramp. Keep the first version small and honest: no threshold,
   bevel, gradient or offset knobs without a clear product story and tests.
5. **Keying/animation:** width/opacity should follow the existing filter key/channel
   contract; decide colour keying/state separately. Do not add a fake channel just
   to make a colour picker keyable.
6. **Masks:** an Amount mask may make sense (paint where the outline applies); a
   TimeOffset mask has no obvious meaning for a static outline. Hide/omit controls
   that don't apply rather than showing inert rows.
7. **Compositing:** outer outline sits behind the source; inside outline sits over
   it; define blend/opacity with premultiplied alpha. Preserve source antialiasing
   and do not introduce dark/light fringes. Check stack order with Blur/Wave/HSV
   and clipping/blend modes.
8. **Scope/performance:** JFA costs `1 + ceil(log2(maxRadius))` passes plus seed and
   composite passes. Establish live-preview cost on 1080p/4K and an honest radius
   bound/ladder or fallback before claiming it is usable.

## Fractional alpha — explicit requirements

The pipeline is premultiplied RGBA. Sources can have fractional alpha from
antialiasing, soft painting, semi-transparent PNG content, layer/folder masks and
composited children. Requirements and open questions:

- **No binary shape popping.** Do not define the silhouette with a hard binary
  threshold that makes soft/antialiased/animating content jump. Decide the
  continuous-coverage rule (e.g. the 0.5-coverage iso-contour plus subpixel edge
  reconstruction) and test it. Uniformly low-alpha content must have a defined,
  sensible result rather than silently disappearing.
- **Subpixel edge quality.** JFA seeds at texel centres quantize curved/rotated
  edges to the pixel grid. Either reconstruct subpixel distance/coverage from alpha
  (gradient/coverage interpolation along the nearest-seed vector) or prove the
  chosen antialiasing/filtering is clean at 1x and 2x DPR and in exports.
- **Layer/folder opacity is separate.** Global opacity is applied after filters;
  animating layer opacity must not change the outline's computed shape or its own
  opacity. Source alpha/masks changing is a different case and must be specified.
- **Premultiplied compositing.** Combine `src_premult` and outline premultiplied
  colour using coverage so partially transparent source pixels and outline edge
  pixels blend without fringes; do not unpremultiply/unpremultiply-nearly-zero RGB
  naively. Source alpha must be preserved where no outline is drawn.
- **Thin/soft features.** Very thin shapes, isolated low-alpha pixels, and
  antialiased corners must not produce speckles, halos or missing outlines. Test
  holes, concave corners, disconnected components, shapes touching the frame edge.
- **Tests:** pixel tests/goldens for antialiased circles/rectangles at fractional
  offsets, semi-transparent fills, soft alpha gradients, masked layers/folders,
  animated opacity, rotated/non-uniformly scaled nodes, DPR 1/2 and export vs
  preview at equal output size. Assert actual pixel values/coverage, not just that
  the pass runs.

## JFA technical audit items

- Seed definition and boundary extraction from continuous alpha; foreground vs
  background distance; outer/inside/both.
- Nearest-seed representation and render-target format/precision (coordinates vs
  distance; RGBA16F/RG32UI; driver support); ping-pong slots and lifetime inside
  `FilterFrame`.
- Exactness/robustness: standard JFA vs 1+JFA/extra pass; holes, thin features,
  tie-breaking, connectivity; anisotropic width metric if width is content-space.
- Pass count/radius bound, large-width strategy (downsample ladder? smaller of
  width/radius; quality at edges), live preview performance and memory.
- Integration points: filter type/name/catalog/key channels/state, serialization
  and format version, duplicated Layer/Folder loops, mask lanes, FilterFrame slot
  count/stack nesting, GL error/fallback policy.

## First slice

Do a critical read of the existing filter pass/model architecture and return a
concrete design + open product decisions with file references before writing
shader code. Then prototype the smallest end-to-end vertical slice (layer and
folder, single outer outline, one colour, width/opacity, fractional-alpha-safe
seeding) with pixel tests that can fail.
