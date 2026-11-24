# Visual selection — the canvas pick

`notes.md` line 132 says only "visual select". This note records what that means in
this tree and how it is built. **It is implemented**: `core::ScenePicker`, the
viewport gesture, the tree's selection write, a headless render gate and a live
probe (see "Gates").

## The chosen reading

**Click a drawing on the canvas to select its layer in the tree.** This is the
gesture every 2D animation tool has (Aseprite's layer pick, Photoshop's Move tool
with Auto-Select, the "select what you see" of TVPaint), and the one the tree lacked:
selection existed only in the tree. The other reading of "visual select" (a marquee
on the timeline or in the mesh editor) is a different feature with its own notes;
the timeline marquee exists.

## Why a CPU hit test is not the answer

`LayerNode::contentMappingFor` maps screen pixels to a layer's content pixels — but
for the **rest** geometry: its `world` is the SRT/bone outer matrix, not the
per-vertex mesh/FFD deformation. A CPU alpha test against the image buffer would be
exact for an undeformed layer and wrong for every mesh, FFD or skinned one — the
layers this editor exists for. It would also duplicate the alpha chain (image alpha
× matte × clip × filters) that the shaders own, and a second approximation is
exactly what this project rejects.

## What is built

`core::ScenePicker::pick(Project&, const RenderInfo&, const QPoint& deviceClick)`
answers with the `ObjectNode` under the pixel by **rendering**, never by
approximating:

- The click's neighbourhood is a **crop camera**, `CameraInfo::croppedAt`: the same
  scale, rotation and flip as the viewport, centred on the clicked world point. A
  blur kernel or a mesh keeps its pixel scale inside the crop. `tests/camera_pick`
  pins the centre and the neighbourhood offsets (including at dpr 2).
- The crop is a 128×128 device framebuffer cleared to **transparent** (never the
  viewport's opaque floor, or every unit would read as coverage). Units are tried
  **topmost first** — the tree's draw order reversed — and the first whose pixel
  alpha is non-zero wins. The 2×2 texel block whose corner meets the click is read
  (an even crop puts the point between four texel centres); any coverage counts, so
  a one-pixel line is pickable and a layer that merely grazes the point with an
  antialiased edge still owns it.
- Each unit is drawn by its **own renderer** into the crop with crop-sized
  `ClippingFrame`, `FilterFrame` and `DestinationTexturizer`. Its matte, mesh/FFD/
  bone deformation, filter stack, opacity and blend chain are therefore the scene's
  own; nothing about the pick is a second alpha model. The crop is single-sample, so
  an antialiased silhouette's edge alpha is not bit-identical to a multisampled
  viewport's — which is why the decision is "any coverage in the 2×2 block", not an
  exact alpha comparison.
- **The demand pass runs too.** A crop camera has a new demand signature, so the
  paged textures re-mark for the crop at 128×128 (a tiny fraction of the viewport);
  the next frame re-marks at the full camera. The picked pixels are resident from
  the last painted frame in the normal case, so the read is the sharp content.
- The pick's own GL resources live with the viewport's context; the call is the
  viewport's (`MainDisplayWidget::pickNodeAt`), which makes the context current and
  re-binds the default VAO.

### The clip group is resolved PER MEMBER

A clipped group draws as one unit, but its pixels belong to different rows: the
clipper's own artwork, then each clipped layer through the clipper's alpha field.
The pick asks the same questions in the same order:

1. each member **topmost first**, drawn with the clip field the clipper's own
   `Renderer::renderClipper` pass writes (the same pass the scene runs), and only
   then
2. the clipper's own artwork, tested with the clipping frame null so its render
   cannot paint its members.

Rendering the group as a whole would blame every visible pixel on the clipper; the
first member to cover the point is the row the user sees. `tests/scene_picker` [5]
pins the base's pixels to the base, a member's pixels to the member, and the
clipped-away part of a member to nothing.

### A composite folder is ONE unit

A folder with an active composite filter (blur, HSV, wave, a matte, a non-Normal
blend) is rendered by the scene as one composited image, so the pick visits it as
one unit and answers with the folder. Its children are not separate pick targets
there — the visible pixels are the folder's output, and the filter's silhouette is
the renderer's (a blur halo belongs to the folder). A plain folder has no pixels of
its own; its children are ordinary units and are picked individually.

### The gesture

`MainDisplayWidget` records a left press that may become a pick — Cursor tool **or
no tool** (`ToolType_TERM`, the state the toolbox opens in: a navigation-only canvas
has no edit for the click to make), no Alt (the eyedropper claims it), and not while
the Space pan key is held (the temporary hand owns the pointer). The release
within **2 logical px** (the timeline's click-slop rule) is the pick; anything
further is a pan, which the camera has already followed. The result goes through
`MainWindow` to `ObjectTreeModel::pickNode`:

- a plain click selects exactly that node; **Ctrl toggles** it in or out (the rows'
  own multi-selection modifier);
- a node inside a folded folder **expands its ancestors and scrolls its row into
  view** before the selection changes: a selection the user cannot see is a mystery;
- a click on empty canvas clears, with no modifier; a Ctrl click on empty canvas is
  a no-op, because the user is building a selection;
- the pick is a SELECTION, not an edit: no undo entry, like a tree click.

Shift and Alt are not pick modifiers. Shift keeps its tool meaning; Alt is the mask
eyedropper.

## Cost

Measured in Debug on `pagedoll.anie` (the rig project, 1.3 MB) at a 1440×900 window:
the first pick (a hit on `Layer 28`) took **90 ms** including `makeCurrent`, and a
miss at an empty part of the canvas (every unit tried) **6 ms**. The instrument is
`AE_PICK_DEBUG=1`, which prints the node, the device point and the elapsed time of
the whole call; it is the numbers above, not an estimate.

The design rule is "a click, not a frame": a click pays one small render per unit
until the hit, paid once. If a project ever makes that visibly slow, the measured
alternative is an id-colour variation of the material shaders (one scene draw; see
the note's history below) — not a CPU approximation.

## Gates

- `tests/camera_pick` — the crop camera's centre and neighbourhood, under a
  rotated, flipped, dpr-2 camera.
- `tests/scene_picker` — the real renderer, headless GL: topmost wins; a transparent
  hole exposes the lower layer; a hidden layer is invisible; a scaled layer is
  picked at its scaled extent and not in the rest rect; a MESH's own triangle is
  picked where it draws and not in the rest rect it no longer covers; a painted
  matte hides its half; the clip group resolves per member; a blurred composite
  folder is picked in its halo; a rotated camera picks the same world point; empty
  canvas is null. The fixture is also the live probe's oracle
  (`--save-pick-fixture`).
- `tests/object_tree_model` — the tree's write: a folded descendant is revealed and
  selected, Ctrl adds/toggles, an empty click clears only without Ctrl, a foreign
  node is refused without touching the expansion set, and the picked row is scrolled
  fully into view.
- `scripts/gui/probe_visual_select.sh` — the wiring live: a canvas click selects the
  layer under the pixel (`left`), Ctrl+click adds `right`, Ctrl+click toggles it
  off, a drag pans without selecting, an empty click clears, a plain click replaces.
  The click and empty-canvas points are computed from the `Canvas` widget's own
  accessibility rect and the camera fit — never guessed. Green on Debug and Release
  (8 checks). The fixture (`tests/fixtures/visual_select.anie`, a 128×64 canvas with
  two 64×64 layers) is regenerated with
  `build/tests/Debug/scene_picker --save-pick-fixture tests/fixtures/visual_select.anie`;
  that mode also self-checks both halves through the picker before writing.
- Full suites on the final tree: **Debug 110/0, Release 110/0**.

## Rejected alternatives

**B. An id fragment variation.** Add `PICK_ID` to the layer/folder shaders that
outputs the node's id after the same alpha chain, disable blending, draw
back-to-front with an alpha test, read one pixel. One draw and no per-unit overhead,
but it edits every material variation (blend modes, HSV, LAYER_MASK,
VIRTUAL_TEXTURE, clippers) and must keep them agreeing with the real pass forever.
The per-unit isolation above is the renderer's own output by construction. The
measured 90 ms first click is inside "a click, not a frame", so the variation is not
built.

**A CPU alpha test.** Wrong for every deformation, and a second alpha chain; see
above.

## History

This note was first written as a plan with the shape both architectures share. The
copy/pick machinery it described (`SortUnit::node`, `ObjectTree::collectRenderUnits`)
is what the implementation uses; the per-member clip rule and the composite-folder
rule were open questions then and are decisions now (above). The unkeyed-base
serialization defect found while building the live fixture is unrelated to the pick
and is recorded in `AGENTS.md` ("A channel's base value is data").
