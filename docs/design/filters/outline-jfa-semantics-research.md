# Outline (JFA) — coordinate-space, fractional-alpha and composite semantics

**Date:** 2026-12-16  
**Worktree:** `/home/gambot/dev/.agent-work/wt/outline-jfa` (`feat/outline-jfa`)  
**Status:** research + normative proposal; no source, tests, notes or builds changed.

This note resolves the product questions left open by `outline-jfa-brief.md` and revises
`outline-jfa-technical-audit.md` / `outline-jfa-product-alpha-audit.md` where those audits
proposed or assumed a rule. The brief's technical reading of the pipeline is otherwise used as
the starting point; code facts below were re-checked in this tree.

External statements are marked **verified** when a cited page or source says it, and **inference**
when they are a conclusion drawn from it. Access date for all web references: **2026-12-16**.

---

## 0. Decisions at a glance

| Question | Decision | Notes |
|---|---|---|
| Placement | **Outer only, v1** | No Position control; name/description say outer. Inner/centre need a separate geometry and compositing contract. |
| Coordinate space — Outline | **Node content/local space** | Layer: image pixels. Folder: folder-local frame. Scales with the node and ancestor transforms; non-uniform scale and shear stretch the outline (content-space circle → screen ellipse). Not view/screen space. |
| Coordinate space — Blur | **Node content/local space, independently recommended** | Same product principle: softness belongs to the artwork's content and scales with its transform. Current Blur is already content-space, but its **DPR omission and affine-only deformation mapping are bugs/limits to fix or document**, not part of the semantics. |
| Are Outline and Blur required to match? | **No — they happen to agree** | Each is decided on product grounds. Both land in content/local space because an animated artwork's line weight and softness should scale with that artwork. A future fixed-canvas "sticker" or lens-space mode is a separate explicit feature. |
| Width label / tooltip | `Width (content px)` | Tooltip defines content px per node type; summary `Outer · 8 content px · 100%`. No ambiguous bare "px" and no unit selector. |
| Matte ordering | **Matte before the filter stack for both layer and folder** | Unified visible-silhouette rule. Folder matte moves before the filter loop; filter outputs (Outline band and Blur bleed) are not re-masked. Mask preview must not suspend the matte in a way that makes Outline jump (see §2). |
| Fractional alpha | **Coverage dilation residual** `D_W[a] - a`, additive premultiplied coverage | Exact morphological dilation of the source alpha field in the content metric; source alpha/RGB untouched; outline colour fills only the **added** coverage. No binary threshold, no knee, no local-alpha multiplication. Full formulas in §3. |
| Compositing | Premultiplied **additive coverage split** | `out = src + C_outline·O·mask·(D_W[a] − a)`. Source-over with a dilated mask double-counts/edge-gaps and tints semi-transparent interiors; see §3.5. |
| Colour / parameters | **Keyable** Width, Opacity, and Colour RGB channels | Five continuous scalar channels: `0 Width, 1 Opacity, 2 R, 3 G, 4 B`; colour picker writes RGB as one undo; per-channel easing. Opacity is the outline's own alpha multiplier, not source opacity. |
| Masks | Amount only; neutral 1 outside field; TimeOffset omitted | Recommend a fixed padded content-space field rect so the outer band can be masked without Width edits wiping the field (see §4). |

---

## 1. Coordinate space: precise definitions and product decision

### 1.1 What the three spaces are in AnimeEffects

Verified in this tree:

1. **World / document space ("canvas px").**
   The project canvas coordinate system (`Project::attribute().imageSize()`, the document's
   native pixel grid at 100 % export). `CameraInfo` maps world → logical viewport pixels with a
   single uniform `mScale`, rotation and optional horizontal flip (`CameraInfo::viewMatrix()`,
   `src/core/CameraInfo.cpp:123-146`); device pixels multiply by `mDevicePixelRatio`
   (`CameraInfo.h:34-38`). Export renders at `originSize`: `nativeSize` for a full export, or a
   reduced `originSize = nativeSize * originScale` for preview, with
   `camera.reset(originSize, 1.0, nativeSize, ...)` and `camera.scale(originScale)`
   (`src/ctrl/export/ExportRenderer.cpp:240-275, 323-340`), then the FBO chain resamples
   `originSize → plan.renderSize` (`ExportRenderer.cpp:360-385`).
   - A node's own SRT and its ancestors' SRT do **not** change a world-space width.
   - Camera zoom scales it on screen; DPR scales it in viewport device texels; export
     `originScale` scales it at the render origin; the final resample keeps its ratio to the
     artwork at the chosen output size.

2. **Node content/local space.**
   - **Layer:** the layer's image/content pixels — the coordinate system of its `ImageKey`
     texcoords before the layer's own world transform and image offset (`WavePass.h:86-120`,
     `LayerNode.cpp:604-625`). The layer's own scale/rotation, every ancestor transform, and
     (when posed) the bone outer matrix are part of the mapping from content to world.
   - **Folder:** the folder's own local frame — the coordinate system its children are placed
     in; it has no image offset (`maskContentImageOffset(ObjectType_Folder, ...) = 0`,
     `WavePass.h:122-129`). Its own SRT and ancestors map it to world; child SRTs are already
     rasterised into the folder's composite.
   - Existing content filters build the mapping with
     `waveContentToScreen(camera, QSizeF(frame.size()), world, imageOffset)` and its inverse
     (`WavePass.h:102-129`, `LayerNode.cpp:615-624`, `FolderNode.cpp:263-279`). The linear
     part of that matrix is `M = L_camera · L_world` and is the exact content→frame map —
     including camera zoom, rotation/flip, DPR (viewport `frame.size() == deviceSize()`,
     logical `camera.mScreenSize`) and export preview `originScale` (export `frame.size() ==
     originSize`, `dpr = 1`).

3. **View / screen space.**
   Logical viewport pixels, device pixels (logical × DPR), or final export output pixels. These
   depend on viewport zoom, display DPR, window size, preview origin cap and export output
   resolution. A width defined here does not keep a constant ratio to the artwork when zooming
   or changing output size.

The existing Blur filter is **content-space**: `WorldBlurEllipse` accumulates the node and
ancestor SRT linear parts and maps a content-space circle to a screen ellipsoid
(`src/core/WorldBlurMath.h:16-108`), then `LayerNode.cpp:657-662` / `FolderNode.cpp:320-325`
convert it with `camera.scale()` only. Two defects are source facts, not semantic choices:
- it omits `camera.devicePixelRatio()`, so at DPR 2 the blur radius in device texels is half
  what content-space requires;
- it ignores bone outer matrices and per-vertex FFD/mesh deformation, so under strong
  deformation the content-space metric is affine-only.

Both filters should use the **full content→frame linear map** (same construction as masks/Wave,
including DPR and export origin scale), and the deformation limit must be documented and gated
(see §1.4).

### 1.2 What established tools do

This table separates **verified documentation/source statements** from **inference**. It is not
an argument by majority; it is the evidence used for the product decision below.

| Tool / family | Verified behaviour | Source (URL, page date / accessed 2026-12-16) |
|---|---|---|
| **Photoshop layer styles** | Stroke/Outer Glow Size is in **document pixels**. Free Transform of a layer does **not** scale layer styles; you must use Layer > Layer Style > Scale Effects. Image Size scales styles only when **Scale Styles** is checked. | Adobe, *Layer opacity and blending* (updated 2023-05-02), https://helpx.adobe.com/photoshop/using/layer-opacity-blending.html ; Julieanne Kost (Adobe), *Working with Layer Effects and Layer Styles in Photoshop* (2020-06-09), https://jkost.com/blog/2020/10/working-with-layer-effects-and-layer-styles-in-photoshop.html ; Adobe, *Stroke a selection or layer with color* (updated 2025-12-02), https://helpx.adobe.com/photoshop/desktop/apply-painting-techniques/fill-objects-selections-layers/stroke-selection-layer-color.html . **Verified.** |
| **Photoshop Fill vs Opacity** | Overall Opacity affects layer styles and blending; Fill opacity affects only pixels/shapes/text, not effects such as drop shadows. *Layer Mask Hides Effects* / *Vector Mask Hides Effects* are optional Advanced Blending checkboxes (default off), so whether a mask also clips effects is a product choice. | Same Adobe *Layer opacity and blending* page. **Verified.** |
| **After Effects** | Shape stroke width is in **pixels**; strokes/fills are independent paint operations with their own blend mode (`Composite`), and shape width scales with the layer's Scale in normal use. Layer styles “follow transformations in the standard render order, whereas effects precede transformations”; each layer style blends directly with underlying layers. The Stroke effect's Width is in pixels (fractional supported), with Hardness and composite modes Above/Below/Transparent/Stencil. | Adobe, *Shape attributes, paint operations, and path operations* (updated 2024-07-03), https://helpx.adobe.com/after-effects/desktop/drawing-painting-and-paths/shapes-and-shape-attributes/shape-attributes-paint-operations-path.html ; Adobe, *Blending modes and layer styles* (updated 2024-12-03), https://helpx.adobe.com/after-effects/desktop/work-with-layers/work-with-layer-blending-modes/blending-modes-layer-styles.html ; Adobe AE Reference PDF, Stroke effect, https://helpx.adobe.com/content/dam/help/en/pdf/after_effects_reference.pdf . **Verified statements;** exact scaling of a layer-style Size under layer Scale is not stated on those pages (do not claim it). AE layer **effects** (including Gaussian Blur) are applied before transformations (layer/content space), per the same *Blending modes and layer styles* statement. |
| **Illustrator** | By default strokes and effects are **not** scaled with objects; Edit/Illustrator > Preferences > General > **Scale Strokes & Effects** opts in globally, and the Transform/Scale dialogs offer it per operation. | Adobe, *Scale, shear, and distort objects* (updated 2023-08-28), https://helpx.adobe.com/illustrator/using/scaling-shearing-distorting-objects.html . **Verified.** |
| **Inkscape / SVG** | SVG strokes are calculated in the element's user coordinate system and transformed with it unless `vector-effect: non-scaling-stroke` is requested; that effect calculates the stroke outline in the host (viewport) space so width is independent of non-uniform scale, shear and zoom. Inkscape exposes “Scale stroke width”; with a preserved transform, a non-uniform stretch can make strokes directionally thicker/thinner (community report). | W3C, *SVG 2* CR 2026-10-06, §8.13 vector-effect and painting model, https://www.w3.org/TR/2026/CR-SVG2-20261006/single-page.html (also editor’s draft 2025-09-14, https://svgwg.org/svg2-draft/single-page.html) — **Verified spec**; Inkscape forum thread “Maintain stroke width when zooming objects → non-proportionally”, 2023-10-26, https://inkscape.org/en-gb/forums/questions/maintain-stroke-width-when-zooming-objects-non-proportionally/ — **user report**. |
| **Krita layer styles** | Krita implements Photoshop-compatible layer styles (ASL import); official docs describe them at a high level and do not document stroke unit scaling. Community notes say the Stroke style follows opaque pixels and “doesn't work very well if you have semi-transparent pixels created with an airbrush brush”. A Krita bug (2021) recorded a transparent gap at antialiased edges of an outside Stroke; the fix describes a knockout shape/opacity merge and flooring/ceiling the projection’s border opacity. | Krita, *Layer Styles* (page dated 2026-12-08), https://docs.krita.org/en/reference_manual/layers_and_masks/layer_styles.html ; Virtual Curiosities, *How to Use Layer Styles in Krita* (2025-06-03), https://www.virtualcuriosities.com/articles/5235 ; KDE bug 431192 (reported 2021-01-05; commit 2599be61, 2021-08-06), https://bugs.kde.org/show_bug.cgi?id=431192 and https://invent.kde.org/graphics/krita/-/commit/2599be61082982a3d07edb588098f671ecce2ac7 . **Verified docs/community/bug report;** stroke unit scaling vs layer transform is **not verified** from official docs. |
| **Clip Studio Paint** | Layer Property “Border effect” has Edge and Watercolor edge; Edge has thickness slider, colour, and an **Edge Anti-aliasing** toggle; Watercolor edge has Area/Opacity/Darkness/Blur width. With a layer mask, Effect range chooses *Image* (effect on all images inside the layer) or *Mask image* (effect after masking). A community tutorial describes border thickness as a percentage slider. Layer transform scaling of thickness is not stated in the official page. | CLIP STUDIO PAINT Instruction Manual, *Layer Property Palette (Default)*, http://www.clip-studio.com/site/gd_en/csp/userguide/csp_userguide/570_layer_property_plt/570_layer_property_plt_function_standard.htm ; Clip Studio Tips, *Let's learn about the border effect* (2025-11-23), https://tips.clip-studio.com/en-us/articles/11463 . **Verified official feature list;** thickness unit/scaling inference not asserted. |
| **Spine / spine-unity** | Official outline shaders (4.2) have `_OutlineWidth` in texture space by default, `_UseScreenSpaceOutlineWidth` (default 0; optional constant screen-space width added in 4.2), reference texture width, threshold/smoothness/opaque-alpha, 4/8-neighbour sampling. The forum’s shader shows outline alpha from an average of neighbouring alpha passed through `saturate((average−thresholdStart)/(ThresholdEnd−thresholdStart))` minus the centre pixel; a 2025 fix added a `Fill` option because subtracting the centre left a semi-transparent gap between sprite and outline. | EsotericSoftware, `Spine-Skeleton.shader` 4.2 (2025-02-19), https://github.com/EsotericSoftware/spine-runtimes/blob/4.2/spine-unity/Assets/Spine/Runtime/spine-unity/Shaders/Spine-Skeleton.shader ; Spine forum *Different outline width* (2024-04-29), https://www.esotericsoftware.com/forum/d/26086-different-outline-width ; *Outlines in Unity are slightly off* (2025-02-18), https://us.esotericsoftware.com/forum/d/28158-outlines-in-unity-are-slightly-off . **Verified source/forum.** Default texture-space outline scales with the skeleton/texture; screen-space constant is explicit opt-in. |
| **Toon Boom Harmony** | Line thickness by default increases as camera moves closer / scales with camera; **Zoom Independent Thickness** keeps pencil line thickness unchanged under camera zoom. Constant/Min/Max values are “in pixels (based on a 720x540 screen resolution)”. Vector line style `HAIR_LINESTYLE` is one-pixel thin independent of zoom; `THICK_LINESTYLE` is thickness dependent on zoom. | Toon Boom, *Animating the Line Thickness on Camera Move* (Harmony 20 Premium, 2023-03-09), https://docs.toonboom.com/help/harmony-20/premium/camera/camera-truck-ins-line-thickness.html ; Toon Boom, `DrawingVectorLineStyle` (Harmony 24 Python), https://docs.toonboom.com/help/harmony-24/scripting/pythonmodule/class_o_m_c_1_1_drawing_vector_line_style.html . **Verified.** |
| **Blender Freestyle** | Line thickness mode: **Absolute** = user-specified pixels; **Relative** = unit line thickness scaled by current vertical image resolution / 480 (480px → 1.0, 720 → 1.5, 960 → 2.0). Freestyle is a render-space line pass, not an object-space stroke. | Blender Manual, *Render Properties — Freestyle*, https://docs.blender.org/manual/en/latest/render/freestyle/render.html . **Verified.** |
| **Godot** | `Line2D` points are in local 2D coordinates; `width` is the polyline width; it is drawn as a 2D mesh, so the `Node2D`/`CanvasItem` transform applies (local/object space). The docs note built-in Line2D antialiasing “will not look correct for translucent lines and may not work on certain platforms”. | Godot, *Line2D* stable, https://docs.godotengine.org/en/stable/classes/class_line2d.html ; Godot Rust `Line2D` API (quotes the antialiasing note), https://godot-rust.github.io/docs/gdnative/master/gdnative/api/struct.Line2D.html . **Verified docs;** transform application is the documented Node2D/mesh behaviour (**inference**). |
| **Unity** | UI `Outline` has `Effect Distance` (horizontal/vertical) and `Use Graphic Alpha` (“Multiplies the color of the graphic onto the color of the effect”); it is a vertex-offset UI effect in the graphic's local rect. TextMeshPro distance-field outline `Thickness` is half inside/half outside the contour, `Softness` applies to both face and outline, and `Gradient Scale` bounds Outline Width — SDF geometry, not raster alpha. | Unity, *Outline* (uGUI 2.0), https://docs.unity3d.com/Packages/com.unity.ugui@2.0/manual/script-Outline.html ; Unity, TextMeshPro documentation (exportdoc, 2025-11-20), https://github.com/unity-technologies/ugui/blob/2f2223531d1e8177bcdf83c81f6c3aba1f9f14ab/com.unity.ugui/Documentation~/TextMeshPro/exportdoc.md . **Verified docs.** |
| **Live2D Cubism** | Cubism Core’s rendering data provides drawable vertices/UVs/opacity, clipping masks (incl. inverted masks), multiply colour and screen colour; **there is no outline/stroke primitive in the Core API reference**. Outlines are implemented by shaders/post-process outside Core; no official width semantic to copy. | Live2D Cubism Core API Reference r16 (updated 2026-07-14), https://cubism.live2d.com/sdk-doc-alpha/reference/NativeCoreAPIReference_en_r16.pdf . **Verified absence in the reference;** inference that outline shaders are app-specific. |
| **Maxon (extra)** | Stroke Style width is “in pixels for all Paths drawn, defined for a Scale of 1.0 in the Layer Transform”; default Scale=2 makes 15 look like 30; `Scale Stroke Width` is enabled by default, unchecking keeps the set visual width. | Maxon, *Stroke Style*, https://help.maxon.net/ag/en-us/Content/html/Stroke_style.html . **Verified.** |

### 1.3 Analysis by transform and output case

Assume the node's content→frame linear map is `M` (2×2). Content-space distance between two
frame points is `d_c(p,q) = ||M^{-1}(p−q)||₂`; the screen image of a content disk of radius W is
the ellipse `{M v : ||v||₂ ≤ W}`.

| Case | Content/local space (proposed for both Filters) | World/document space | View/screen space |
|---|---|---|---|
| Camera zoom 0.5 / 1 / 2 / 4 | Outline/blur width and artwork scale together on screen (ratio constant); screen thickness × zoom. | Same on-screen scaling; node scaling independent. | Constant logical/device px → ratio changes with zoom; rejected. |
| Display DPR 1 → 2, same logical viewport | Device-pixel width doubles with artwork; ratio to art constant. Must use the full content→frame matrix (not `camera.scale()` alone). | Same, using `camera.scale() * dpr`. | Device-px constant: physically constant but ratio to art halves at DPR 2; logical/device ambiguity; rejected. |
| Export native → 2× output, or reduced preview origin | Width in output px scales with output scale; preview at reduced origin (≤480) and full export at equal final output size agree (within resample tolerance). | Same via `originScale` and final FBO resample. | Output-px width would stay constant in the plan’s pixel count and disagree with viewport/other outputs; rejected. |
| Layer/folder **scale animation** (e.g. 100 % → 200 %) | Stroke weight and softness scale with the node; line-art weight and relative softness stay proportionate. | Stroke/blur stays same canvas px; relative to the enlarged character the outline becomes half as heavy / blur relatively weaker. | Same failure as world plus zoom dependence. |
| Non-uniform scale (2, 0.5), shear | Metric `M^{-T}M^{-1}`: a content-space disk maps to an ellipse; outline is thicker along the stretched axis by the singular value (2W vs 0.5W for scale(2,0.5)); Blur is an anisotropic Gaussian ellipse. Matches a vector stroke transformed with the object and a Smart Filter / AE effect scaling with its layer. | Isotropic circle around the transformed silhouette; no thickness change with stretch/shear. | Isotropic but zoom/output dependent; rejected. |
| Rotation / flip | Uniform thickness preserved (metric is rotation/reflection invariant). | Same. | Same plus zoom mismatch. |
| Parent transforms | Accumulate into `M` (world CSRT); child's own behaviour includes all ancestors. | Ignored (world fixed). | Ignored plus view dependence. |
| Folder nesting | Folder outline width uses the folder's local frame and its own+ancestor SRT; child SRTs only change the silhouette inside the folder. Put Outline on the child to scale with that child. | Folder width fixed in canvas px; neither folder nor child scaling changes it. | Rejected. |
| Image resolution swap (2× image at 0.5 scale vs 1× at 1) | Same content-pixel number covers half the world size on the 2× image → visual width changes unless Width is edited; same as Blur/mask content space. | Same visual world width for same world silhouette, independent of texture resolution. | Rejected. |
| FFD/mesh/bone deformation | Silhouette deforms; metric is the node's affine content map (SRT, and bone outer matrix when posed) — **not** per-vertex deformed arc length. Documented approximation; test pins it. | Uniform around deformed silhouette, no deformation approximation. | Rejected. |
| Lively/editable mask space | Filter masks already live in content space (`MaskEditor::contentRect`, `FilterMask`), so the Amount mask sticks to the same cookbook coordinates as Width. | A mask painted in content space would need conversion when Width is world; its field does not follow scale independently. | Rejected. |

### 1.4 Recommendation and rationale (Outline and Blur separately)

**Outline — content/local space.** An outline in a 2D cut-out animation is line-art weight attached
to the layer/folder content. Scaling a character or folder should scale its outline with the
artwork; otherwise the outline silently changes its visual relation to the raster line work
during scale animation. This matches the default behaviour of vector strokes in
Illustrator/Inkscape/SVG (object/user space, with an explicit opt-out/toggle), Spine's default
texture-space outline (screen-space constant is an opt-in), Toon Boom's thick vector line
(camera/zoom-dependent by default, with explicit Zoom Independent Thickness), AE shape strokes,
and Maxon's default Scale Stroke Width. Non-uniform scale and shear then produce an anisotropic
outline, which is the mathematically consistent image of a content-space stroke under the
object's transform and is visually consistent with stretched artwork and with a content-space
Blur ellipse. Photoshop's fixed-document-pixel layer style is a raster-editing convention that
requires an explicit *Scale Effects* step and is not an animation-friendly default.

**Blur — content/local space.** Blur softness is attached to the artwork's own pixels, not to
the lens or output grid. AE applies effects before transformations (layer space), Photoshop
Smart Filters live in the Smart Object's pixel space and scale with it, and a destructive blur
on raster pixels naturally scales when those pixels are transformed. If a layer/folder is
scaled or squashed in animation, its blur should scale and stretch with it; world-space blur
would make a grown character look relatively sharper. Therefore Blur also belongs in
content/local space. It is **not** selected because Outline must match Blur or because the
current code already does it: each filter independently serves an artwork-attached semantic,
and they coincide. If product later wants a fixed-weight sticker border or a lens/comp-space
blur, expose that as a documented separate mode/parameter, never as an implicit coordinate
switch.

**Known limits of content-space (must be explicit, not hidden):**
- Under FFD/mesh/bone skinning, the metric uses the node's affine content→world linear map
  (and `bone.outerMatrix()` when a posed binding applies), so local per-triangle stretch does
  not thicken/thin the stroke or blur. For a strongly bent mesh the outline/blur is therefore
  not arc-length exact in the deformed surface. The alternative world-space isotropic surface
  is a different product mode. Tests must pin the affine contract.
- When a node's transform is degenerate/non-invertible (`det(M) ≈ 0`, e.g. scale 0), the
  content metric is undefined; `wavePassFor` already zeroes Wave strength on collapse
  (`WavePass.h:178-190`). Outline/Blur should behave as inert on such a collapsed dimension
  (and a zero-sized silhouette draws nothing anyway); pin with a test.
- **Blur implementation defect to fix with the semantic:** current Blur multiplies the ellipse
  radii by `camera.scale()` only (`LayerNode.cpp:660-661`, `FolderNode.cpp:323-324`), no DPR;
  on DPR 2 the blur is half as wide relative to the art. Its `WorldBlurEllipse` also does not
  use the bone outer matrix used by Wave/mask content mapping. The shared content→frame
  mapping (`waveContentToScreen` built with `frame.size()` and the same world matrix) fixes
  both; tests must cover DPR 1/2 and posed bones. This is a correctness fix in support of the
  chosen coordinate space, not a reason to choose a different space.

### 1.5 Label and tooltip wording (exact source strings)

Use the app's existing term **content space** and make the unit unambiguous in every surface.
For both filters the displayed unit is **content px**, defined per node type in the tooltip and
accessible description (only strings shown; translations stay in the existing
`gui::prop::FilterStackPanel` context).

**Outline card:**
- Field label: `Width (content px)`; value prefix/suffix optional; summary segment
  `Width` / `8 content px`; card summary `Outer · 8 content px · 100%`.
- Width description/tooltip (layer):
  `Outline width in this layer's image pixels (content space). It scales with the layer and parent transforms, and stretches under non-uniform scale and shear. Camera zoom, zoom level, display DPR and export size do not change its size relative to the artwork.`
  Folder version replaces the first sentence with:
  `Outline width in this folder's local coordinate space (the space its children are placed in). It scales with the folder and parent transforms, and stretches under non-uniform scale and shear. Child transforms change the silhouette, not this width.`
- Opacity tooltip: `Opacity of the outline's added coverage only. The source pixels are not changed; node opacity is applied afterwards.`
- Color tooltip: `Outline colour. RGB is keyable; outline alpha is the separate Opacity channel.`
- Catalogue description: `Outer outline around the layer or folder silhouette, measured in its content space.`

**Blur card (same coordinate-space wording):**
- Keep numeric labels `Blur X`, `Blur Y`, `Angle`, `Amount`; summary values include
  `content px` (`X 8 content px · Y 8 content px`); tooltip/accessible description:
  `Blur radius in this layer's image pixels (content space). It scales with the layer and parent transforms; non-uniform scale and shear stretch the blur into an ellipse. Camera zoom, zoom level, display DPR and export size do not change its softness relative to the artwork.`
  Folder version: `Blur radius in this folder's local coordinate space (the space its children are placed in). ...`
- Catalogue description: `Directional Gaussian blur in the node's content space (layer image pixels or folder local frame).`

No unit toggle in v1. Bare `px` without `content` is avoided on the filter surfaces; existing
unrelated UI strings are out of scope.

---

## 2. Matte before filter (resolved)

### 2.1 Current code facts (verified)

- **Layer matte is pre-stack today.** `LayerNode::renderComposite` draws the layer into the
  isolated slot through `renderLayer(..., useHSV=false)`, which compiles `LAYER_MASK` into the
  layer shader; the shader multiplies `color.a *= visible` **before** the filter loop
  (`assets/shaders/LayerDrawingFrag.glsl:121-125, 240-258`;
  `src/core/LayerNode.cpp:534-540, 1001-1005`). The shader comment says “after every filter”,
  which is false on the composite path and must be corrected.
- **Folder matte is post-stack today.** `FolderNode::renderComposite` renders children into the
  composite, runs the filter loop, then multiplies by the folder matte through
  `FilterFrame::maskTexture` (`src/core/FolderNode.cpp:383-410`;
  `assets/shaders/LayerMaskFrag.glsl:1-43`). Its comment says this stops a blurred folder
  bleeding past its matte.
- **Clipping** is applied inside the layer shader before filters (`IS_CLIPPEE`,
  `LayerDrawingFrag.glsl:257-269`); folder clippees are rendered through the clipper path
  (`FolderNode.cpp:464-485`, `ObjectNodeUtil.cpp:97-145, 169-195`).
- **Mask preview suspends the node matte** for both layer and folder while the Mask tool paints
  it (`LayerNode.cpp:1001-1005`, `FolderNode.cpp:281-290, 389-390`); a filter Amount preview is
  a separate tint pass after the stack (`LayerNode.cpp:721-758`, `FolderNode.cpp:412-441`).

### 2.2 Decision

**Define the node's matte as a pre-filter visibility multiplier for both layer and folder.**

- Folder path becomes: render children (including child opacity/blend/filter/matte) → **multiply
  the folder matte** (world-space field sampled through the content mapping, paged demand
  marked before the pass) → run the filter stack → preview overlays → present with the folder's
  own opacity and blend mode.
- Layer path stays as it is: matte in the layer draw before the composite stack.
- The matte participates in the **silhouette** seen by every filter (Outline, Blur, Wave, HSV
  mask etc.). Its output is **not** re-masked after the stack: the outline band and blur bleed
  extend outside the matte-zero region around visible content, exactly as they extend outside
  the layer's image rectangle. A hole cut by the matte is an outside boundary and gets an
  outline around the visible content.
- A folder/layer **own** opacity remains post-stack (applied at presentation to source+outline
  together). Child opacity inside a folder is baked into the folder composite before the
  folder's matte and filters, so child opacity changes a folder outline's silhouette/alpha;
  that is a source-alpha change, not the host opacity rule.
- Clipping remains pre-stack; the outline belongs to the visible clipped content and may extend
  outside the clip base (pinned by test).
- **Mask preview fix required:** do not suspend the matte while painting it when a filter that
  depends on silhouette is active; keep the matte applied and draw the rubylith overlay on top,
  so painting/releasing a matte does not make Outline jump. (Current preview suppression is a
  visual jump bug under the pre-matte contract; test explicitly.) If product insists on the old
  rubylith semantics, it must be an explicit documented preview-only difference, not a silent
  jump.

### 2.3 Blur bleed impact and test updates

Moving the folder matte before the stack means a **folder Blur can now bleed past its own
matte**, matching the layer path. This is the intended consequence of one matte ordering rule
and must be accepted and documented:
- delete/update the stale comments in `LayerMaskFrag.glsl` (“stops a blurred folder from
  bleeding past its own matte”) and `LayerDrawingFrag.glsl` (“after every filter”);
- add a regression test that a folder with soft matte + Blur produces the same bleed as an
  equivalent layer with the same matte;
- existing `tests/layer_mask_pixels.cpp` tests the folder `maskTexture` pass in isolation; it
  still passes as a primitive, but new full-composite tests must pin the **ordering**;
- assert paged matte (`VirtualTexture`) parity (demand marked once before matte pass; no stale
  pages after resize);
- assert pre-matte folder outline is no longer generated from hidden children: a folder with a
  child hidden by matte produces no outline around the hidden child's silhouette.

---

## 3. Fractional alpha: continuous-coverage outline rule

### 3.1 Pipeline facts and the alpha ambiguity

- The composite stack is **premultiplied RGBA8**. `FilterFrame` slots use default
  `gl::Texture::create(aSize)` (`GL_RGBA8`, `FilterFrame.cpp:279-288`); layer draws use
  premultiplied blending (`LayerNode.cpp:1058-1065`, `LayerDrawingFrag.glsl:206-212`), and
  filters write premultiplied samples with blending disabled (`FilterFrame.cpp:820-836`).
  Alpha is therefore quantised to 1/255 before Outline sees it, and bilinear resampling of the
  premultiplied channels is valid; do not unpremultiply/re-premultiply for outline math.
- `a(p) ∈ [0,1]` in this note is the composite's **premultiplied alpha** at the stack point
  where Outline runs, **after** matte/clipping/earlier filters and **before** the host node's
  own opacity. `src.rgb` is already `C_src · a` premultiplied.
- **Fundamental ambiguity:** alpha is coverage × paint opacity. A pixel with `a = 0.1` can be a
  fully covered 10 % opaque fill or a 10 %-covered opaque edge. No function of the alpha raster
  alone can distinguish them. Any rule must choose a continuous interpretation and state its
  consequences; pretending 0.5 or 1/255 is a geometric truth is what produced the previous
  proposals' pops and halos.
- A hard threshold at 0.5 loses all uniformly low-alpha content, makes soft content pop when
  alpha animates across the threshold, and puts a 1-px hard ring around a 20-px soft edge. A
  threshold at 1/255 treats near-invisible blur tails/dust as full silhouette (speckled halos).
  A smoothstep/knee between two thresholds is still an arbitrary non-established opacity map and
  introduces non-linear amplitude/pop effects.

### 3.2 What external software establishes (and what it does not)

- **Vector / SVG model — shape and opacity are separate.** SVG paints fill and stroke as
  independent operations, each with its own opacity; default order is fill then stroke;
  `fill-opacity` does not change stroke opacity. `opacity` on an element/group is a
  post-processing operation on the rendered RGBA offscreen image (group isolation). This is
  clean because the stroke outline is **geometry**, not recovered from a pixel alpha matte.
  (`SVG 2` CR 2026-10-06, §§3.6–3.7; W3C, *Compositing and Blending Level 1*, 2024-03-20,
  https://www.w3.org/TR/compositing-1/Overview.html, simple source-over/premultiplied formulas.)
  **Verified spec.**
- **SDF text/glyph outlines — distance-profile AA, not alpha matte.** Valve’s distance-field
  paper generates a signed distance from a high-resolution **binary** shape, thresholds at 0.5,
  maps two distance thresholds with `smoothstep()` for antialiasing, and draws outlines/glows by
  changing colour over distance ranges; Unity TextMeshPro exposes outline `Thickness` (half
  inside/half outside), `Softness` applied to both face and outline, and `Dilate` to move the
  contour. This is the right model when a distance field/geometry exists; a raster filter
  without a vector path would have to reconstruct the 0.5 contour and would still discard
  uniformly low-alpha fills. (Valve, *Improved Alpha-Tested Magnification for Vector Textures
  and Special Effects*, SIGGRAPH 2007, DOI 10.1145/1281500.1281665,
  https://dl.acm.org/doi/abs/10.1145/1281500.1281665 ; Unity TMP docs above.) **Verified.**
- **Photoshop / After Effects raster styles.** Layer styles follow layer alpha/mattes and have
  a separate effect opacity; *Fill* vs *Opacity* separates pixel opacity from effect opacity;
  *Layer Mask Hides Effects* is optional. AE’s Stroke effect uses image contours or mask paths
  with pixel width, hardness and Above/Below/Transparent/Stencil modes. These are
  alpha-contour/stylistic tools, not a single continuous-coverage formula; Photoshop’s
  stroke bounds on a soft-edged layer were observed to exceed the nominal 1 px width by a
  variable amount (Adobe Creative Cloud Developer Forums, 2021-10-13,
  https://forums.creativeclouddeveloper.com/t/layer-bounds-is-incorrect-in-some-situation/3737/3),
  and Krita records the AA-edge gap. **Verified docs/reports.**
- **Krita.** Its stroke layer style fix describes a PDF-like knockout model: first blend
  100 %-alpha stroke and layer separately using their respective opacity values, then blend the
  results using the stroke’s **shape** (knockout selection); it floors/ceils the layer
  projection’s border opacity to avoid mixing antialiased colour, which fixed holes but
  acknowledges the AA/opacity boundary is delicate. Its stroke still “doesn't work very well”
  with semi-transparent airbrush pixels. **Verified bug report/commit and community note.**
- **Godot Line2D** explicitly notes built-in outline/line antialiasing is not correct for
  translucent lines. **Verified.**
- **Spine** is the concrete real-time alpha-matte outline shader: 4/8-neighbour alpha average,
  a threshold/smoothness band, subtract the centre alpha (causing a semi-transparent gap,
  later given an optional `Fill`), an opaque-alpha cutoff, and width in texture space by
  default with optional screen-space width. It is a useful baseline but is explicitly
  threshold/knee-based and not a neutral standard for soft alpha. **Verified shader/forum.**
- **Live2D** has no built-in outline primitive; masks/multiply/screen only. **Verified absence.**
- **Conclusion:** established tools agree on the *goals* (preserve AA, avoid halos, keep fill
  opacity separate from outline opacity when geometry is known) but no common continuous
  alpha-matte rule exists. The rule below is a **recommendation**, not a claim that other
  software already implements it.

### 3.3 Critique of the prior audit proposals

1. **Technical audit §3.1 — 0.5 iso-contour/SDF + low-alpha `min(1, peak/0.5)` fallback.**
   - A 0.5 contour is a binary threshold: a 20-px soft edge gets a 1-px AA ring at the half-max
     line, not an equally soft outline; a uniformly 10 % fill has no 0.5 contour and disappears;
     animating fill alpha across 0.5 makes the outline geometry pop.
   - `min(1, peak/0.5)` is a knee/gate; it is not derived from coverage and is discontinuous in
     slope at 0.5.
   - Subpixel contour reconstruction is useful only for vector/opaque AA shapes, not for soft
     alpha gradients or low-alpha fills.
2. **Product audit §2.3 — support mask `S={a>0.5/255}`, `s(p)=max disk a`, and
   `OutsideMask(d_support)*BandAA(d,Width)*s(p)` with source-over.**
   - `s(p)` is (for a flat plateau) proportional to alpha and preserves the source profile; that
     part is directionally right, but multiplying it by `OutsideMask` at the **support**
     threshold creates a step at the outermost 1/255 tail contour (ring around blur tail/dust),
     and `BandAA(d,Width)` imposes a ~1-px hard outer edge instead of inheriting the source’s
     softness (the outer outline edge is hard even for a 20-px soft source edge).
   - **Interior tint / double counting:** treating `o = O·D_W[a]` as a layer “behind” and using
     normal source-over `src + (1−a)·outl` changes a uniformly 10 % fill’s interior (a 10 %
     outline shows through the entire fill: alpha 0.19 and mixed colour) and at an AA edge gives
     `a + (1−a)·1` over opacity/colour wrongly (or, if using `D−a`, a 25 % transparent seam
     with source-over). The outer band is not a full layer behind the fill; it is the **added
     coverage** (complementary in the coverage model), so it must be added in premultiplied
     space, not over-composited under a fractional source.
   - The “gate with a knee” alternative is an arbitrary smoothstep opacity map, not established
     and not continuous in slope; it should be rejected.
3. **Both audits sometimes call `max`/support/proportional rules “established” or “coverage-
   proportional” without separating coverage from opacity.** This note distinguishes verified
   external behaviour from recommendation and makes the choice explicit.

### 3.4 Recommended rule: coverage dilation residual

Work in the host node's **content space** (Outline is content-space, §1). Let:

- `a(u) ∈ [0,1]` be the source premultiplied alpha at content coordinate `u`, reconstructed
  continuously (bilinear sampling of the composite's alpha, matching existing premultiplied
  resampling; 8-bit source ceiling).
- `W ≥ 0` be the Width in content px; `O ∈ [0,1]` the Opacity channel; `mask(u) ∈ [0,1]` the
  Amount filter mask (neutral 1 outside the painted field); `C_o` the straight outline colour.

Define the **continuous morphological dilation** of the alpha field by the content-space disk
of radius W:

```
D_W[a](u) = sup { a(v) : ||v − u||₂ ≤ W }          (disk includes v = u, so D_W[a] ≥ a)
```

For a frame-space formulation with content→frame linear map `M`, the same disk is
`{ v : ||M⁻¹(v − u)||₂ ≤ W }`, i.e. a screen ellipse; the metric is
`d_c(p,q) = ||M⁻¹(p−q)||₂`, with `G = M⁻ᵀ M⁻¹` for comparisons. Bilinear `a` is evaluated at
the frame coordinate corresponding to `v`.

The **added outline coverage** is the excess coverage the dilation creates beyond what the
source already covers:

```
excess_W(u)   = D_W[a](u) − a(u)        (≥ 0, because u is in its own disk)
outlineCov(u) = clamp(O · mask(u), 0, 1) · excess_W(u)
```

Premultiplied output (this is the **entire** composite math; source pixels are untouched):

```
out.a   = a + outlineCov
out.rgb = src.rgb + C_o · outlineCov          // src.rgb = C_src · a, already premultiplied
```

Additivity here is **coverage-split additivity**, not a second over-composite: `excess_W` is
the portion of the dilated coverage not already occupied by the source. It is exact in the
covered-area model and avoids both the interior tint and the AA seam of source-over. If one
insists on source-over equivalent form, its outline coverage would have to be
`outlineCov/(1−a)` (and `0` at `a=1`), which is algebraically the same result but unstable near
`a=1`; do not implement the division.

Properties (all are requirements/test gates):

- **Identity:** `W=0` ⇒ `D_W[a]=a` ⇒ `excess=0` ⇒ `out=src` byte-exact. `O=0` or
  `mask=0` ⇒ identity on the added coverage; source alpha/colour unchanged. A disabled/empty
  filter does not isolate or change the frame.
- **Opaque source preserved:** where `a=1` (interior plateau), `excess=0` ⇒ outline writes
  nothing; an opaque fill is unchanged. Where `a=0` outside the band beyond W, `D_W[a]=0` ⇒
  nothing.
- **Soft edges get equally soft outlines.** For a monotone edge whose alpha is a function
  `a(d)` of signed distance `d` (positive outside), `D_W[a](d) = a(d − W)` (shifted outward by
  W; for a profile capped at plateau A, clamp at the inward side). Thus with
  `O=mask=1`, total alpha `out.a = a + (D−a) = D_W[a]` is the source alpha profile **shifted
  outward by W**: the outer outline edge has the source edge's gradient shape and softness,
  and its 50 %-of-plateau contour sits at `d=W` relative to the source contour. The source
  alpha gradient (low outside, higher inside) is preserved by the shift, never flattened or
  binary-thresholded.
- **No seam / no double alpha.** At a hard AA edge with `a=0.5`, `D_W[a]≈1` for `W≥1px`;
  `outlineCov=0.5`, `out.a=1`, `out.rgb=0.5·C_src+0.5·C_o` — the coverage complement is
  filled by the outline and background does not show through. When `O<1`, `out.a` moves
  smoothly from `a` to `D` without overshoot.
- **Semi-transparent interiors are not tinted.** For a uniform fill `a=A` (constant plateau),
  `D_W[a]=A` inside; `excess=0` in the interior, so `out=src` exactly. Outside, total alpha
  equals the dilation of the **normalised shape coverage × A** (for a constant A this is just
  `D_W[a]`): an A=10 % fill yields a 10 %-opacity outline band, not a hidden opaque band that
  tints its interior. Colour mixing at an AA edge is area-weighted source/outline.
- **Low-alpha fills and dust are bounded, continuous, never thresholded.**
  - Uniform 10 % fill (with AA edge): outline band alpha is 10 % × O, source interior stays
    exactly 10 %; alpha animation 1 → 0.5 → 0.1 → 0.01 → 0 changes the outline linearly with
    the fill coverage, no threshold crossing.
  - Isolated 1/255 dust: `D_W[a]−a ≤ 1/255`; a full-opacity outline can add at most 1/255
    alpha — no visible speckled halo; a field of dust has at most the field's own alpha.
  - Blur tail before Outline (soft alpha connected to opaque core): the dilation shifts the
    whole alpha profile; the faint outer tail never gets more outline than its local profile
    (the plateau amplitude is still bounded by the connected profile), and there is no
    full-strength ring at the tail's support edge.
  - **Open product interpretation stated honestly:** this makes a uniformly low-alpha fill’s
    outline scale with the fill’s alpha (it is the homogeneous dilation of the alpha field).
    That is the only continuous, scale-equivariant rule with no arbitrary threshold/knee. If
    product later wants a full-strength outline around a 10 % fill, that requires explicitly
    separating geometry coverage from opacity (normalization) or a user-visible threshold/knee
    mode; it must be a separate, named rule, not smuggled into the default. Dust would become
    a full ring under naive normalization, so a threshold-based full-strength mode would also
    need a speckle/area policy. Do not claim external software agrees on this point.
- **Holes / concavities / disconnected components:** `D_W` is defined against the whole alpha
  field; it expands into holes and concave pockets where the disk reaches visible material,
  outlines disconnected components independently, and never requires topology or winding. A
  hole is outlined from its visible boundary inward (outer band into the hole), matching outer
  placement.
- **Frame border:** off-frame samples must be treated as **unknown/clamped**, not transparent,
  when extracting gradients/sampling dilation; otherwise a full-frame opaque layer would get a
  false outline along the viewport border. Output is clipped by the frame. A shape leaving the
  frame is outlined only along its in-frame silhouette and clipped at output.
- **Quantisation:** source `a` is 8-bit (1/255), so a 1-LSB step in `a` is the finest soft
  gradient; `D_W` and `D_W−a` must be computed/stored in float and only the final premultiplied
  output quantised to RGBA8. Subtracting 8-bit values in 8-bit would band and can create
  negative/rounding artefacts. Wide slots are not part of this slice; the 8-bit ceiling is a
  documented property.
- **Metric details:** content-space `M` includes node SRT + ancestors (+ bone outer matrix for
  posed layers) + camera rotation/flip/zoom + DPR/originScale. For uniform scale/rotation,
  `D_W` is a circular dilation; for non-uniform/shear it is an elliptical metric with thickness
  varying by singular value. `M` must be invertible; degenerate transforms disable the pass
  (no outline rather than NaN), consistent with `wavePassFor`.

### 3.5 Premultiplied compositing details and stack behaviour

- **Do not route the composite through the existing `Kind_HSV` present path** inside the stack:
  `drawQuad(Kind_HSV)` un-premultiplies with `max(a, 0.001)` and uses fixed-function
  `SRC_ALPHA` blending (`FilterFrame.cpp:739-765, 820-836`). Outline's composite must write
  premultiplied RGBA with blending disabled: `glDisable(GL_BLEND)`, sample `src` and write
  `src + C_o·outlineCov`. The ordinary host `drawBlendPresent` / `drawQuad(Kind_HSV)` still
  presents the final composite with the node's own opacity and blend mode once at the end
  (`LayerNode.cpp:756-769`, `FolderNode.cpp:444-461`).
- **No unpremultiply** in the outline math. `src.rgb` is already `C_src·a`; `C_o·outlineCov`
  is premultiplied by `outlineCov`. Where `outlineCov=0`, copy `src` exactly; test byte
  equality (not just tolerance) for `W=0`, `O=0`, `mask=0`, transparent source, and outside
  the band.
- **Opaque outline colour / opacity:** `O` multiplies only the added outline coverage; it does
  not multiply `src`. Node opacity is applied after the stack and scales `src` and outline
  together; animating node opacity 1→0.5→0 does not change silhouette/outline shape or the
  outline/source ratio (where source alpha is non-zero), only presentation. Child opacity in a
  folder is in `a` before the folder stack, so it changes folder outline continuously.
- **Mask:** multiply `outlineCov` before premultiplying. Amount mask 0 removes all outline
  including under fractional source edges (source remains); neutral 1 outside field restores
  full outline. Mask does not change silhouette/`D_W`.
- **Stack order:**
  - Outline reads the composite at its position in the stack. Earlier HSV/Wave/Blur changes
    `a` and/or colour; later filters consume `out` (source + outline) as their input.
  - `Blur → Outline`: outline is computed from the blurred alpha (a soft halo whose profile is
    the blurred silhouette’s dilation).
  - `Outline → Blur`: outline itself is part of `out` and gets blurred.
  - `HSV → Outline`: HSV recolours the source only; Outline colour is the authored colour.
  - `Outline → HSV`: HSV is applied to the combined composite, recolouring source and outline
    (with its existing unpremultiply caveat at low alpha, gated by pixel tests).
  - `Wave` before/after similarly warps silhouette vs warps the combined result.
  - Host blend mode (Multiply/Screen/etc.) is applied once at presentation to source+outline
    together; there is no per-filter blend mode.
- **Frame edges/canvas:** scene-sized filters naturally clip to the frame; viewport workspace
  may show outline outside the project canvas while export clips to output frame. Test at equal
  output size/document region.

### 3.6 Practical JFA implementation of `D_W[a]`

The semantic rule is exact `D_W[a]`; standard JFA gives nearest-**seed** distance, not a disk
maximum, so the implementation must approximate the dilation while keeping the exact rule as
the test oracle.

**Recommended GPU pipeline (JFA-assisted profile dilation):**

1. **Seed pass (composite RGBA8 → JFA seed target).** Read source alpha; compute frame-space
   gradient `g = ∇a` (central differences; one-sided at frame borders; outside = clamp).
   Seed texels where `|g|` exceeds a small gradient epsilon (`≈0.5/255 per frame texel`) and
   alpha is not flat; store seed coordinate (frame texel space) and the **inward unit normal**
   `n = normalize(g)` pointing toward increasing alpha (toward the material/interior; for a
   hole boundary this points into the material, which is where `D_W` finds the max). Store
   valid/invalid; fully flat alpha (uniform full-frame fill or full transparency) produces no
   seeds and therefore no outline. A faster uniform-fill edge still has an AA/step gradient
   and seeds. (A very slow blur tail whose per-texel gradient is below epsilon has alpha ≤
   ε·distance; its omitted outline is bounded by ε·W·O and must be checked in tests; set ε so
   that bound is ≤~1/255.)
2. **JFA jump passes.** Propagate the nearest valid seed under the content metric
   `G = M⁻ᵀM⁻¹` (compare `(p−seed)ᵀG(p−seed)`); use full-screen jump sequence
   `N/2 … 1` plus a final resolve/1+JFA step, deterministic tie-break by seed index/coordinate.
   Targets need float/integer precision (RG32F/RG32UI/RGBA32F or packed 16-bit fallback per
   the technical audit — **not** RGBA8 or 16F absolute coordinates). Standard JFA is an
   approximation; tests pin corner/concave/thin determinism.
3. **Composite pass (source RGBA8 + seed field → output RGBA8 slot).** For each frame pixel p:
   - reconstruct `a(p)` from source bilinear alpha;
   - obtain nearest seed `c` and its inward normal `n` (if none, `D_est = a(p)`, so outline 0);
   - estimate `D_W[a](p)` as the maximum of `a` sampled along the inward normal ray in content
     space of length W, plus `a(p)`:
     ```
     step_frame = M · (n_content · ds)      // content-space step ds, mapped to frame
     D_est = max( a(p), max_{t ∈ T} a_bilinear(p + M·(t·n_content)) )
     ```
     Choose a small fixed tap set `T` that guarantees: endpoint `t = W` (captures the shifted
     soft profile `a(d−W)` for monotone edges), samples around the nearest-boundary distance
     `d_c` and ±0.5/1 content px (captures thin 1-px lines/dots that are thinner than W and
     can be crossed before the endpoint), and optionally midpoint/quarter points. Keep
     `ds`/taps in content units converted through `M`, so anisotropy is exact in the sample
     positions. Clamp frame sampling at the frame border (do not read transparent off-frame).
     For small W where exact disk taps are cheap, sample a content-space disk instead; for
     large W a max-preserving downsample ladder or additional rays/seeds may be used, with
     thin-feature tests. Exact reference CPU oracle computes the true disk `sup`.
   - `excess = max(0, D_est − a(p))`; `outlineCov = clamp(O·mask(p),0,1) · excess`; write
     `src + C_o·outlineCov` premultiplied (if `outlineCov==0`, copy `src` bytes).
   - `mask(p)` is sampled in content space through the source→content transform; outside the
     mask field treat as neutral 1 (or padded domain, §4).
4. **Do not reuse the blur ladder scratch, `Kind_Mix`/`Kind_LayerMask` slots, or static global
   targets.** Hold all `ScopedSlot`s strictly nested (`FilterFrame.cpp:325-350`); allocate JFA
   targets per `FilterFrame`, freed on `resize`; do not share across viewport/export worker
   contexts; overwrite seed/current targets every call (no stale-frame ghosting); every
   sampled texture passes `gl::audit::texture`; format creation probes completeness and falls
   back without asserting/crashing (see technical audit §3.2/§3.5).

**Approximation failure modes / mitigations (must be tested against the CPU oracle):**
- **Concave pockets / two nearby sources with different alpha:** a single nearest-seed normal
  ray may miss the stronger source on the other side of a pocket or a thinner adjacent arm;
  the disk maximum could be higher off-normal. Mitigate with k-nearest seeds (store 2–3
  distinct normals), multiple rays, or exact disk taps for small W; test U-shape, gap pair,
  concave corners with unequal alpha. Accept a documented tolerance only if tests prove no
  visible seam/spike; otherwise add candidates.
- **Medial axes / tie seams:** nearest-seed switches side; deterministic tie-break and
  symmetric fixtures (equal alpha) must be symmetric within tolerance.
- **Thin features:** ray taps must sample the feature; include samples near nearest seed and
  test 1-px lines at 0°/45°, dots, 1-px gaps. A pure endpoint tap fails and is the red-before
  mutant.
- **Subpixel width / AA:** bilinear source sampling along the ray yields a shifted AA profile
  for hard edges; test fractional offsets and W=0.25/0.5/1 at DPR1/2.
- **Anisotropic metric in JFA:** JFA's nearest-seed propagation with `G` may not be exact for
  extreme/sheared metrics; resolve with 1+JFA/extra pass and test rotated/sheared 2:1; if
  correctness cannot meet tolerance, switch to exact disk/local max for the bounded width or a
  content-space distance pipeline — do not silently use screen-isotropic distance.
- **Large W:** endpoint ray sample only can miss features; max-preserving ladder must not
  average away 1-px lines; cap/ladder policy must be visible and tested. Pass count is
  `~log2(max viewport side)` JFA jumps + seed + composite (13–14 full-screen passes at
  1080p/4K per technical audit, not `1+log2(radius)` as the brief said); measure real cost
  with `live_step_cost` before calling live scrub usable.
- **8-bit alpha:** banding on very slow gradients; acceptance compares 8-bit output to the
  8-bit-input oracle, and documents source quantisation.
- **Degenerate transform:** `M` non-invertible → skip/inert; no NaNs/zeros in JFA compare.

---

## 4. Masks, stacking, layer/folder table

### 4.1 Amount mask

- Semantics: `mask(p)` multiplies `excess` only (`outlineCov = O·mask·excess`); it never
  changes the source silhouette, source alpha, or the outline's geometry/softness except
  reducing coverage. Mask 0 cuts the outline completely (source untouched); neutral 1 restores.
- TimeOffset mask has no meaning for static outline; omit it from card, mask tool chooser and
  legacy lane chooser. `ToolWidget::refreshMaskTargets` already offers only Amount for
  non-Wave filters (`ToolWidget.cpp:409-435`); keep that gate.
- **Mask domain decision:** existing `FilterMask` content rect for a layer is the image
  rectangle and for a folder the canvas (`MaskEditor.cpp:46-65`); `ensureFilterMask` resets
  the field if the requested rect changes (`TimeLine.cpp:586-595`). An outer outline extends
  **outside** that rect, and outside-field is neutral 1. Recommendation: allocate the Outline
  Amount field over a **fixed padded content-space rect** (host content rect expanded by a
  margin equal to a declared constant `kOutlineMaskMargin`, independent of animated Width) so
  the artist can paint the outer band and a Width edit never wipes the mask. The mask texel
  size stays 1/content px; padding increases field memory and must be bounded; document the
  margin. If product rejects the memory, the documented v1 fallback is: field is content-rect
  only, outside is neutral 1, and the card says so; add a pixel test for painting at/outside
  the content rect either way. Do not make the mask rect a function of Width.
- Mask lifecycle in this branch is already fixed (`TimeLineUtil::removeFilter` removes masks and
  state keys; `DuplicateCommand` copies filter state/masks/base values; see
  `tests/filter_copy_lifecycle.cpp`): extend those tests to Outline Amount masks and colour
  channels.
- Preview tint (`tintTexture`) draws over the composite after the stack and must not change
  silhouette/outline geometry; only node matte preview's suppression needs the fix in §2.

### 4.2 Layer vs folder contract

| Input / aspect | Layer | Folder |
|---|---|---|
| Source alpha `a` entering filters | image coverage × layer matte × clipping × filters before Outline | rendered child subtree (each child's alpha/opacity/blend/filter/matte as rendered) × **folder matte before the stack** × folder filters before Outline |
| Host own opacity | excluded from `a`; applied at present after filters | excluded from `a`; applied at present after filters |
| Child layer opacity | n/a | included in folder composite before folder matte/filters (changes folder silhouette/alpha) |
| Width space & mapping | layer image/content px; `M` = layer + ancestors SRT (+ bone outer matrix when posed) × camera × DPR/origin scale | folder local frame px (the frame children are placed in); `M` = folder + ancestors SRT × camera × DPR/origin scale; child SRTs affect silhouette only |
| Silhouette overlaps | image alpha/matte/clip | union of children; overlapping children form one silhouette, no internal seams; holes between children outline |
| Clipping | clipped in layer shader before stack; outline may extend outside clip base | children clipped inside folder composite; folder-as-clippee path verified separately |
| Mask field | content rect (or padded rect) | folder local/canvas rect (or padded rect) |
| Deformation metric | affine content map; FFD/mesh vertices change silhouette, not local arc length | affine folder map; child deformation changes silhouette only |
| Presentation | host blend + opacity once on `src + outline` | host blend + opacity once on `src + outline` |
| One instance per type | yes (`TimeLineUtil::addFilter`) | yes |

---

## 5. Keying, UI and data contract

- **Channels (five, continuous):**
  0. `Width` — content px, `Eased`, graphable; range `[0, max]` (max chosen after performance
     measurement; no silent clamp in renderer — clamp in UI/ChannelSpec); default on add visible
     preset (e.g. 8 content px), identity width 0.
  1. `Opacity` — `[0,1]`, default 1, `Eased`, graphable; identity 0; acts only on added
     outline coverage.
  2. `Red`, 3. `Green`, 4. `Blue` — `[0,1]` (stored as the app's straight sRGB values matching
     existing GL/QColor convention), `Eased`, graphable; colour picker writes R/G/B in one undo.
  Each channel has its own easing param (same `ChannelSpec`/`KeyEasing` contract as HSV/Blur/
  Wave). Colour is keyable through real colour channels, not a fake dummy scalar; opacity stays
  a separate channel so outline alpha is keyable independently of hue. If a colour is edited
  while channels are keyed/auto-key policy applies, follow the existing model-2
  base-vs-playhead rule (`KeyAccessor`).
- **No `OutlineStateKey` needed for v1** because placement is fixed Outer and there are no
  step-held options; colour is continuous channels. If future placement/quality state is added,
  it goes on a step-held state track with the same `StatePlacement` rule, not a hidden channel.
- **Defaults on add:** visible preset (Width nonzero, Opacity 1, visible colour, Outer) so the
  filter shows before editing; `filterValueIsActive` is `enabled && width > kMinActiveWidth &&
  opacity > kMinActiveOpacity` (continuous epsilon, same role as `kMinActiveBlurRadius`), and
  the composite slot allocates only when active.
- **Filter mask:** Amount only; TimeOffset hidden and not sampled; mask write/clear undo; mask
  removal/duplication/serialization as above.
- **Serialization/format:** new filter type name `"Outline"` (≤8 chars), channel tracks/states
  serialize through existing TimeLine property blocks; bump project format minor and gate
  reader; old files load; unknown future names ignored safely. Verify `removeFilter` drops
  channel keys/mask/state in one undo (already implemented; extend tests).
- **UI/card:** `FilterNames.h` single display name `Outline` in
  `gui::prop::FilterStackPanel`; catalog description from §1.5; card controls only
  `Width (content px)`, `Opacity`, `Color` swatch/dialog, Amount mask Paint/Clear; no Position,
  Time mask, Hardness, Threshold, Bevel, Gradient, Offset, unit selector, quality knob. Keep
  `(AeFieldLabel, field)` grammar, 24 px field/list rows, no literal font properties; add
  `emptyRow` stubs for every new property/method to avoid teardown TypeErrors; summary
  `Outer · 8 content px · 100%`; update `inspector_view_model` catalog count and
  `filter_card_geometry` for the new card; translation extraction via existing lupdate flow
  (never hand-edit catalogs).
- **Duplicate/copy semantics:** already fixed in branch; confirm an outlined layer/folder with
  keyed channels, colour, Amount mask and base values round-trips duplicate/undo/redo and does
  not mutate source.

---

## 6. Acceptance test matrix

All pixel gates belong in a new `display`-class binary (suggested `tests/outline_pixels.cpp`,
registered with `ae_test_binary(... display ...)`, run through `tests/support/headless-x.sh`
so the GPU is asserted, one process, no fixed sleeps). Use a CPU reference implementation of
`D_W[a]` over the fixture alpha (disk sampling/bilinear) to build expected premultiplied
frames; compare RGBA values with a stated tolerance (interior/without-outline byte-exact;
edge ±1–2/255 unless geometry precision justifies tighter). Every row lists a **red-before
mutant** that must fail the gate before the implementation passes.

### A. Geometry, thickness, holes, edges

| ID | Fixture / operation | Assertion | Red-before mutant |
|---|---|---|---|
| G1 | `Width=0`, filter disabled, `Opacity=0`, Amount mask 0, transparent source, empty source | Frame byte-identical to no-filter control; `excess=0` source bytes exact; no composite slot/pass when inert | Filter runs and rounds/composites; active threshold >0 pops at first positive width |
| G2 | Opaque square and antialiased circle at fractional offsets (0, .25, .5, .75 px), W = 0.25, 0.5, 1, 3, 8, 32 content px | `out.a = D_W[a]` for O=mask=1; band width measured between 50 % contours = W×mapped scale ± tolerance; outer AA matches shifted source profile; source interior unchanged; no stair-step beyond source AA | Binary 0.5 mask/SDF ring; texel-centre seeding; hard `BandAA` 1-px edge; wrong W scale |
| G3 | 1-px axis/diagonal line, 1-px dot, 4×4 squares with 2-px gap, disconnected components; W=2/8 | Each component outlined; 1-px line/dot get closed bands; gap fills/merges correctly without double-alpha/hole; compare CPU oracle | Support/disk threshold drops 1-px features; endpoint-only ray misses thin feature; max filter double counts |
| G4 | Donut/ring, U-shape, L-shape, concave bay; W=4 | Outline around outer boundary and hole boundary; concave bay fills where within W; no outline inside solid material; no spikes at corners; deterministic repeated frame | Support-only outer shell skips holes; nearest-seed tie spikes; no hole seeds |
| G5 | Shape touching/crossing left/top/right/bottom frame edge; full-frame opaque; full-frame 10 %; transparent frame | No false outline along frame border; output clipped at frame; export crop equals viewport crop at equal scale; full-frame opaque unchanged; full-frame 10 % gets no interior tint | Off-frame treated as transparent seeds border; edge clamp creates border ring; full-frame low-alpha gets outline through interior |
| G6 | Width 64/256 content px (and ladder/cap boundary), thin 1-px line included | Thickness correct at large W; if ladder/cap used, thin line still outlined and UI cap visible/documented; no allocation crash | Downsample averaging erases 1-px line; silent clamp; memory assert |

### B. Fractional alpha, soft edges, low-alpha fills, premultiplied compositing

| ID | Fixture / operation | Assertion | Red-before mutant |
|---|---|---|---|
| A1 | Uniform fills alpha = 1/255, 8/255, 32/255, 64/255, 127/255, 128/255, 200/255, 1, AA/hard edge; O=1 and 0.5 | Interior preserved byte-exact (excess=0); outside band alpha = O·excess; 10 % fill → 10 % outline (defined, visible on neutral checkerboard); animating fill alpha 1→0.5→0.1→0.01→0 has no jump at 0.5; total alpha = D_W[a] for O=1 | 0.5 threshold drops low fill/pops; local proportional `a(p)` gives zero outline outside hard shape; source-over dilated tints interior |
| A2 | Soft gradient disc alpha 0→1 over 20 px; W=2 and 8; also Gaussian-soft edge | CPU oracle match; total alpha profile equals source profile shifted outward W; outline outer edge softness matches source edge (no 1-px hard ring); centroid/coverage continuous; compare at 3 radii | `BandAA` hard outer edge; 0.5 contour hard ring; knee gate flattens gradient |
| A3 | 1/255 isolated dust and dust field; Blur-before-Outline blur tail; low-alpha disconnected component | Dust halo alpha ≤ O/255 + 1/255 quantisation; no components/peaks above bound; blur tail no full-strength halo; outline follows shifted tail profile | Support `a>0.5/255` seeds full opacity annulus; threshold knee amplifies dust; dilation with source-over ring |
| A4 | Semi-transparent coloured source (red/green straight, alpha 0.25/0.5) + outline over transparent, white, black; export transparent PNG | Pixels equal `src_premult + C_o·O·mask·excess`; alpha ≤1; no dark/light fringe; source alpha/colour unchanged where excess=0; no unpremultiply amplification at alpha 1/255–8/255 | Straight-alpha blending; `(1−a)` source-over double count; premultiply-only-alpha scaling; `max(a,0.001)` unpremultiply in pass |
| A5 | Live scrub Width 0→0.25→1→4→0 and Opacity 1→0.5→0; release; undo/redo | Frame changes continuously/expected oracle; release equals last preview; one undo restores exact bytes; redo exact | First positive width pops full ring; `filterValueIsActive` threshold step; release/second command |
| A6 | Host node opacity animated 1→0.5→0 with active Outline; O channel 0.5 | Normalised source/outline ratio and outline geometry identical across opacity; final channels scale with host opacity; opacity 0 draws nothing; O changes only outline coverage, source alpha unchanged | Opacity fed into `a` before dilation changes shape/ratio; host opacity applied twice |
| A7 | Amount mask gradient 0→1 and mask=0/1; mask outside field; Width animation while mask painted | Mask multiplies excess only; source silhouette/alpha unchanged; mask=0 removes outline; painted mask survives Width keyframes (fixed rect); outside-field rule exact | Mask alters silhouette; width-dependent rect resets mask; outside-field zero/neutral discrepancy |

### C. Coordinate space, transforms, DPR, export vs preview

| ID | Fixture / operation | Assertion | Red-before mutant |
|---|---|---|---|
| C1 | Uniform layer scale 0.5, 1, 2, 3; camera zoom 0.5, 1, 2, 4; rotation/flip | On-screen band thickness = W_content × mapped content→frame scale; ratio outline/art constant across zoom; rotation/flip preserve uniform thickness; compare CPU oracle | World-space constant width (does not scale with layer); screen-pixel width changes relative to art with zoom; DPR omitted |
| C2 | Non-uniform scale (2, 0.5), rotation 30°, shear 20°; content-space ellipse reference | Band matches content metric `M`: thickness along stretched axis = singular value × W (2W vs 0.5W for 2:1 scale), ellipse orientation follows M; compare CPU oracle with `G=M⁻ᵀM⁻¹`; no tie spikes | Screen-space isotropic JFA gives circular band; axis-only scaling wrong; uncompensated shear |
| C3 | Nested parent/folder transforms; folder outline vs child outline vs child scaled inside folder | Parent transforms accumulate into M; folder outline scales with folder/ancestors, not child SRT; child outline scales with child; folder silhouette union matches children; compare oracle | Ignoring ancestors; folder outline using child's SRT; width applied to silhouette instead of content map |
| C4 | DPR 1 vs 2, same logical viewport and zoom; export at equal final device size; Blur control | Outline/art ratio equal across DPR; device width doubles with DPR; Blur control also passes (catches `camera.scale()`-only DPR bug) | Copying Blur's missing DPR; pasting logical px into device frame |
| C5 | Viewport at zoom matching output; native export → downscaled; ExportPreview reduced origin (≤480); plan fit stretch; transparent PNG readback; export worker thread vs inline | At equal output size, coverage/colour/edge match within tolerance (interior exact-ish, edge ≤2/255); width relative to art preserved; transparent PNG straight alpha correct; worker path uses its own context/targets and matches inline | Width fixed in output px; preview originScale not applied; per-context target sharing; PNG fringe mismatch |
| C6 | Layer with `Scale=0`/non-invertible; posed bone outer matrix; FFD/mesh deformed layer | No crash/NaN; collapsed transform inert; when bone binding active mapping uses `bone.outerMatrix()` like mask/Wave; FFD/mesh deforms silhouette while width follows documented affine metric (pinned tolerance/test) | Divide by zero/inverse of collapsed matrix; ignoring bone outer matrix; claiming deformed arc-length exactness |
| C7 | Folder with child layer opacity animated 1→0.5→0.1; host folder opacity animated same; source image alpha animation | Child opacity changes folder source alpha and outline continuously per rule; host folder opacity only scales presentation, outline shape/ratio unchanged | Applying folder own opacity pre-filter; treating child opacity as host opacity |

### D. Matte, masks, clipping, preview

| ID | Fixture / operation | Assertion | Red-before mutant |
|---|---|---|---|
| M1 | Same shape/content as layer and as folder (single child), identical soft-gradient matte; masking cut/hole | Layer and folder outline pixels identical; outline traces masked silhouette, including cut edges/holes; soft matte yields smooth outline profile; outline extends into matte-zero area around visible content | Folder matte post-stack clips outline / uses pre-matte hidden children; layer/folder asymmetry |
| M2 | Folder + soft matte + Blur; equivalent layer | Both blur bleed past matte by the same result; ordering comments/docs updated; paged matte vs full parity | Old folder post-matte behaviour; stale shader comments |
| M3 | Paint/clear node matte while Outline active; paint filter Amount mask while Outline active | Node matte preview keeps matte applied (no outline jump); rubylith overlay visible; Amount tint does not alter outline geometry/source; one undo; release frame matches last preview | Existing suspension causes outline jump on release; preview changes silhouette |
| M4 | Outline Amount mask inside/padding/outside content rect; Width animation; remove/re-add; save/reopen; duplicate; undo | Paint in outer band multiplies outline only; mask rect stable; remove drops mask+channels with undo restoring; save/reopen preserves; duplicate copies; outside neutral per spec; TimeOffset absent | Mask reset on Width change; stale mask resurrects; outside full outline unexpectedly; duplicate loses mask |
| M5 | Clipped layer (clipper base + clippee) and folder-as-clippee; outline extends outside clip base | Clipped-away source contributes no outline; outline belongs to visible clipped silhouette and extends outside clip base (chosen rule); folder clippee path pinned | Clipping after outline cuts band; outline seeded from clipped-away content |
| M6 | Paged matte (`AE_VIRTUAL_TEXTURE` on/off) + Outline + mask; soft alpha | Output matches within tolerance; demand marks pages before matte pass; no stale holes | Missing demand marking; stale pages; wrong sampling |

### E. Stack order, layer vs folder, blend

| ID | Fixture / operation | Assertion | Red-before mutant |
|---|---|---|---|
| S1 | Blur→Outline vs Outline→Blur; Blur amount soft edge | Different expected images: after blur, outline wraps blurred alpha with matching softness; before blur, whole combined result blurred; compare oracle | Renderer ignores stack order/reads original alpha; outline always last effectively |
| S2 | Wave→Outline vs Outline→Wave | After wave, outline follows warped silhouette; before wave, wave deforms outline too; compare expected | Reading pre-wave source; treating stack order as fixed |
| S3 | HSV→Outline vs Outline→HSV | Before: HSV recolours source, outline colour unchanged; after: HSV recolours source+outline; no fringes | Outline colour always affected/unaffected independent of order |
| S4 | Folder with overlapping children, gap/hole; folder outline vs child outlines; nested outlined folder | Folder wraps union silhouette only (no seam where children overlap); each child outline draws own bands; hole outlined; parent folder outlines child+child-outline composite; compare pixel counts/positions | Per-child outline inside folder; outlining bounding box before composite; missing nested composite |
| S5 | Layer/folder blend Multiply/Screen/Add + Outline over grey/coloured backgrounds; non-Normal present | Whole composite (`src+outline`) blended once with host blend; compare reference; no outline isolated from blend | Blending source and outline separately; applying outline after blend |
| S6 | Disabled/eye toggle/reorder/remove/undo; multiple nested outlines | Inert byte-identical; reorder changes expected; remove/undo exact; one Outline instance per node enforced | Stale composite cache; accepting duplicate stack entry/loss on remove |

### F. Model, UI, keying, persistence

| ID | Check | Assertion | Red-before mutant |
|---|---|---|---|
| K1 | `TimeLine`/`FilterStackModel`: new type/catalog/add/remove; channel specs Width/Opacity/R/G/B; default preset; activity predicate | Five channels with valid specs/defaults/easing/graph names; add creates visible static preset; `filterValueIsActive` width/opacity epsilon; preview/release one undo; duplicate add refused | Missing `isFilterType`/addFilter fallback creates BlurKey; catalog count stale; fake zero channel; inactive default |
| K2 | Keying: per-channel Add/Remove keys, colour swatch writes R/G/B in one command, auto-key/base-vs-key, graph read/write, remove filter drops all, duplicate preserves | Keys/easings round-trip; colour key interpolation per channel; source unaffected; undo/redo exact; copy lifecycle test extended | Colour not keyable/only static; three separate undos; remove leaves keys/masks; duplicate loses base/keyed values |
| K3 | UI: card fields, labels/tooltips, summary, emptyRow, accessibility, layout, translations | Card shows Width (content px), Opacity, Color, Amount mask Paint/Clear only; exact tooltip strings mention content space per node type; summary `Outer · 8 content px · 100%`; header geometry unchanged; no teardown TypeError; accessible descriptions include unit | Bare px/hardcoded unit; Time mask/Position/Hardness controls visible; summary stale; `emptyRow` missing property |
| K4 | Serialization/version: format round-trip, old file load, corrupt/unknown type; GL failure/determinism; context resize/export worker | New format minor gates; old files load; values/masks/keys survive save/reopen; repeated renders byte-identical; tie-break deterministic; format fallback logs/skips, no null audit; per-context targets freed on resize | No version bump; stale mask/state; nondeterministic ties; static global GL targets; abort on unsupported format |

### Red-before implementation discipline

Before accepting a first green implementation, show these specific mutants fail the
corresponding tests (capture failing assertion): (1) 0.5 alpha threshold/SDF ring (A1, A2, G2);
(2) support `a>0.5/255` seeds / `BandAA` hard edge (A2, A3, G2); (3) local-alpha proportional
outline (G2, A4); (4) source-over with `D_W[a]` (A1, A4); (5) smoothstep knee gate (A1, A2);
(6) texel-centre seeds / no subpixel offset (G2, C4); (7) folder matte post-stack (M1);
(8) copying Blur's `camera.scale()`-only radius at DPR2 (C4); (9) world-space instead of
content-space width under layer scale/nonuniform (C1, C2); (10) single endpoint ray missing
1-px features (G3); (11) missing keying/colour channel or fake channel (K1/K2); (12) duplicate
or filter removal leaving stale data (M4/K2).

---

## 7. Open product/implementation decisions still requiring confirmation

1. **Default Width / max Width / default colour**: visible preset recommended (e.g. 8 content
   px, Opacity 100 %, black/outer); max width and any large-width ladder/cap need a measured
   1080p/4K budget before shipping. No silent clamp.
2. **Amount mask domain**: padded fixed content rect (recommended, memory cost documented) vs
   explicit content-rect-only v1 limitation. Whichever is chosen, test painting outside the
   content rect and mask rect stability under Width animation.
3. **Low-alpha fill expectation**: confirm product accepts the homogeneous dilation semantics
   (10 % fill → 10 % outline, dust ≤1/255), rather than a separate full-opacity outline mode
   requiring normalization/threshold. Do not add a knee silently.
4. **Colour interpolation model**: RGB channels (recommended) vs future HSV/OKLab interpolation;
   v1 uses per-channel RGB easing matching existing filter channel conventions.
5. **Deformed-mesh width contract**: accept affine content metric (recommended, consistent with
   existing content-space filters) vs later world-space/geometry-aware mode; document in
   tooltip/test.
6. **Preview matte behaviour**: confirm keeping the node matte active while painting it
   (recommended no-jump) matches Mask tool expectations; otherwise the preview-only jump must
   be explicit and tested.

---

## 8. Reference list (accessed 2026-12-16)

- Adobe, *Layer opacity and blending* (updated 2023-05-02):
  https://helpx.adobe.com/photoshop/using/layer-opacity-blending.html
- Adobe, *Stroke a selection or layer with color* (updated 2025-12-02):
  https://helpx.adobe.com/photoshop/desktop/apply-painting-techniques/fill-objects-selections-layers/stroke-selection-layer-color.html
- Julieanne Kost, *Working with Layer Effects and Layer Styles in Photoshop* (2020-06-09):
  https://jkost.com/blog/2020/10/working-with-layer-effects-and-layer-styles-in-photoshop.html
- Adobe, *Shape attributes, paint operations, and path operations for shape layers* (updated
  2024-07-03):
  https://helpx.adobe.com/after-effects/desktop/drawing-painting-and-paths/shapes-and-shape-attributes/shape-attributes-paint-operations-path.html
- Adobe, *Blending modes and layer styles* (updated 2024-12-03):
  https://helpx.adobe.com/after-effects/desktop/work-with-layers/work-with-layer-blending-modes/blending-modes-layer-styles.html
- Adobe, *After Effects Reference* PDF (Stroke effect):
  https://helpx.adobe.com/content/dam/help/en/pdf/after_effects_reference.pdf
- Adobe, *Scale, shear, and distort objects* (Illustrator, updated 2023-08-28):
  https://helpx.adobe.com/illustrator/using/scaling-shearing-distorting-objects.html
- W3C, *Scalable Vector Graphics (SVG) 2*, CR 2026-10-06:
  https://www.w3.org/TR/2026/CR-SVG2-20261006/single-page.html ; editor’s draft 2025-09-14:
  https://svgwg.org/svg2-draft/single-page.html
- W3C, *Compositing and Blending Level 1* (2024-03-20):
  https://www.w3.org/TR/compositing-1/Overview.html
- Inkscape forum, *Maintain stroke width when zooming objects → non-proportionally*
  (2023-10-26):
  https://inkscape.org/en-gb/forums/questions/maintain-stroke-width-when-zooming-objects-non-proportionally/
- Krita, *Layer Styles* (2026-12-08):
  https://docs.krita.org/en/reference_manual/layers_and_masks/layer_styles.html
- Virtual Curiosities, *How to Use Layer Styles in Krita* (2025-06-03):
  https://www.virtualcuriosities.com/articles/5235
- KDE Bug 431192 and Krita commit 2599be61 (2021-08-06):
  https://bugs.kde.org/show_bug.cgi?id=431192 ;
  https://invent.kde.org/graphics/krita/-/commit/2599be61082982a3d07edb588098f671ecce2ac7
- CLIP STUDIO PAINT Instruction Manual, *Layer Property Palette (Default)*:
  http://www.clip-studio.com/site/gd_en/csp/userguide/csp_userguide/570_layer_property_plt/570_layer_property_plt_function_standard.htm
- Clip Studio Tips, *Let's learn about the border effect* (2025-11-23):
  https://tips.clip-studio.com/en-us/articles/11463
- EsotericSoftware, `Spine-Skeleton.shader` 4.2 (2025-02-19):
  https://github.com/EsotericSoftware/spine-runtimes/blob/4.2/spine-unity/Assets/Spine/Runtime/spine-unity/Shaders/Spine-Skeleton.shader
- Spine forum, *Different outline width* (2024-04-29):
  https://www.esotericsoftware.com/forum/d/26086-different-outline-width
- Spine forum, *Outlines in Unity are slightly off* (2025-02-18):
  https://us.esotericsoftware.com/forum/d/28158-outlines-in-unity-are-slightly-off
- Toon Boom, *Animating the Line Thickness on Camera Move* (2023-03-09):
  https://docs.toonboom.com/help/harmony-20/premium/camera/camera-truck-ins-line-thickness.html
- Toon Boom, `DrawingVectorLineStyle` (Harmony 24):
  https://docs.toonboom.com/help/harmony-24/scripting/pythonmodule/class_o_m_c_1_1_drawing_vector_line_style.html
- Blender Manual, *Render Properties — Freestyle*:
  https://docs.blender.org/manual/en/latest/render/freestyle/render.html
- Godot, *Line2D*:
  https://docs.godotengine.org/en/stable/classes/class_line2d.html
- Godot Rust API, `Line2D` (quotes antialiasing/translucent note):
  https://godot-rust.github.io/docs/gdnative/master/gdnative/api/struct.Line2D.html
- Unity, *Outline* (uGUI 2.0):
  https://docs.unity3d.com/Packages/com.unity.ugui@2.0/manual/script-Outline.html
- Unity TextMeshPro documentation (exportdoc, 2025-11-20):
  https://github.com/unity-technologies/ugui/blob/2f2223531d1e8177bcdf83c81f6c3aba1f9f14ab/com.unity.ugui/Documentation~/TextMeshPro/exportdoc.md
- Live2D Cubism Core API Reference r16 (2026-07-14):
  https://cubism.live2d.com/sdk-doc-alpha/reference/NativeCoreAPIReference_en_r16.pdf
- Maxon, *Stroke Style*:
  https://help.maxon.net/ag/en-us/Content/html/Stroke_style.html
- Valve, *Improved Alpha-Tested Magnification for Vector Textures and Special Effects*,
  SIGGRAPH 2007: https://dl.acm.org/doi/abs/10.1145/1281500.1281665
- Adobe Creative Cloud Developer Forums, *Layer bounds is incorrect in some situation*
  (2021-10-13):
  https://forums.creativeclouddeveloper.com/t/layer-bounds-is-incorrect-in-some-situation/3737/3
