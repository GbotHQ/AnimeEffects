# FFD Edit points — product decision and end state

Status: accepted direction, to implement completely (not a phased prototype).

The audit (`ffd-product-design-audit.md`) established that the direct FFD mode is not a
usable shaping tool: the mesh is hidden, picking is first-index/first-target rather than
nearest, one vertex is the only unit, there is no selection or transform, multi-layer
scope is contradicted by the gesture, key creation is silent, and there is no recovery.
The brush family (Deform brush, Smooth, Erase) is useful and stays.

## End-state shape

FFD has two kinds of operation in one tool, clearly separated in the mode row:

- **Edit points** (default; the old `Type_Drag` slot): direct shaping through a visible
  control cage, a persistent weighted selection and a selection transform frame.
- Brush operations: **Deform brush** (old Deform mesh, `Type_Pencil`), **Smooth
  deformations** (`Type_Smooth`), **Erase deformations** (`Type_Eraser`). Their stamps,
  Shift-smoothing latch, pressure, Size/Hardness/Strength/Blur rows and one-command
  strokes stay as they are. The Alt+right brush dial belongs only to these brush modes
  (already fixed in `7415b91b`).

The persisted enum values do not reorder: `Type_Drag` stays the value for Edit points;
only UI order/default/labels change.

### Visible cage and picking

While FFD is active and at least one selected node has a mesh, FFD owns a cage overlay
for **all** effective target layers (the existing `ffd::targetRoots`/`targetNodes`
scope). It does not depend on the global Show mesh setting and does not use the
single-target `currentTarget()`.

- Thin theme-aware cage edges with a contrast halo, readable on light and dark artwork.
- Point handles when projected spacing is readable; at dense/zoomed-out grids keep
  lines and hide bulk dots, but always draw the hover candidate and selected points.
- Point states: neutral, hover candidate ring, selected, partially-weighted/falloff
  affected, active/grabbed. Selected/active points and the hover candidate remain
  visible at any zoom.
- Picking is nearest vertex in screen space across every target, with a generous hit
  radius (at least ~12 screen px, tuned to spacing). Ties choose the visually frontmost
  layer; within a layer the nearer projected point. Never vertex index or target-list
  order. Hover shows the candidate before pressing.
- Show a world/content-space falloff footprint (ring or lasso boundary) for the current
  selection/gesture, and a compact delta HUD (dx/dy, angle/scale) while transforming.

### Selection: persistent weighted selection across targets

Selection is a persistent per-vertex weight field over all target layers. It is tool
state, not a document edit: no undo entry and no project format change. It survives
frame/key changes and undo/redo while target/topology matches; it clears when the target
set changes, the tree restructures, or mesh topology/count changes.

Conventional selection operations:

- Click a point selects it, replacing the selection unless Shift/Ctrl is held
  (Shift adds, Ctrl toggles/subtracts). Clicking a selected point starts a drag; a click
  without travel only selects.
- Drag on empty canvas with the **Box** selection shape draws a marquee; the **Lasso**
  shape draws a freehand polygon. Shift adds, Ctrl subtracts/toggles; click clears.
  Box/Lasso is a small selector in the Edit points panel (or an equally discoverable
  control); no hidden modifier-only lasso.
- Ctrl+A selects all points; a Deselect/Clear selection action exists.
- A box/lasso/point selection produces weighted vertices, not just a hard bit:
  - **Falloff** (default on): Radius in document/world pixels and Hardness 0–100%.
    A click/drag point selection gets a radial soft selection around the chosen vertex:
    full weight inside the hard core (`hardness * radius`) fading smoothly to 0 at
    `radius`. Box/lasso selections use the same Falloff radius/hardness as the feather
    of the polygon boundary: full weight in the polygon's inner core, smooth feather
    across the boundary, no weight outside the feather. With Falloff off, only the
    explicitly selected vertices have weight 1 (exact point/region editing).
  - Box/lasso selects vertices across all target layers, not just one active layer.
    Overlapping/combined selections use max weight (never double weights).
  - Changing the target set/topology clears selection; changing Falloff after a
    selection is allowed to recompute the current selection weights (keeping the
    geometric selection), or at minimum the panel/overlay must show exactly what will
    move. Do not leave stale weights the user cannot see.
- Falloff radius is in document/world pixels so the footprint on screen scales with
  zoom, not with the view; it matches the visible ring and works across differently
  scaled target layers. It is independent of the Alt+right brush dial (disabled in
  Edit points).

### Move, rotate, scale the selection

- Dragging a selected point/region moves all weights by the pointer delta in world
  space. Each target vertex's world position is mapped through that target's current
  content→world transform back into its content/mesh space, so rotated, scaled,
  flipped, nested and parented layers track the pointer and move coherently. The same
  world delta is applied to every selected target layer's weighted vertices.
- A nonempty selection shows a compact screen-space transform frame around the
  selected vertices (weighted bounds):
  - inside/frame body or selected point drag = move;
  - corner handles = uniform scale, edge handles = axis scale (Shift keeps aspect);
  - rotation knob = rotate, Shift snaps 15°;
  - pivot handle = drag the pivot without deforming; default pivot is the weighted
    selection centroid, reset when the geometric selection changes; pivot is tool
    state (not persisted in the document).
  - World-space transformation: `p' = p + w * (T(p) - p)` for every target vertex,
    where `w` is its selection weight and `T` is the move/rotate/scale about the
    pivot. Selected weight-1 points transform exactly; partial weights blend smoothly
    to identity; falloff never makes selected points under-transform.
- Modifiers while moving: Shift locks the dominant screen axis; Ctrl snaps to whole
  document pixels. Escape during any drag/transform cancels and restores all positions;
  a gesture whose final position equals the press (net zero) creates no command and no
  key, and a press without travel creates nothing.
- One gesture = one undo entry covering every target (one macro, aggregate command and
  one notification event); subsequent samples rewrite the same command. Do not create a
  second undo entry for later samples.
- Key semantics remain whole-deformation FFD keys at the playhead: existing key is
  edited in place; a missing key starts from the blended/displayed shape and is created
  with the edit. The panel states this (`Editing FFD key at frame N` / `Drag creates an
  FFD key at frame N`) and updates on frame/key/undo changes. Selection is not keyed.

### Panel and recovery

Edit points panel, terse (no explanatory paragraphs; short status/empty-state text):

- Target status (`Target: <name>` / `Target: N layers` / explicit skipped count);
  empty states: `Select a layer with artwork to deform.` / `The selected layers have no
  deformable artwork.`
- Key status as above.
- Selection summary (`N points selected` / hint `Click a point to select it. Drag on
  empty canvas to select several.`).
- Selection shape Box/Lasso; Falloff toggle, Radius (px), Hardness (%).
- Reset selected points and Reset deformation actions, disabled/no-op when nothing to
  reset; each is one undoable edit at the playhead (creating a current-frame key if
  needed, consistent with key semantics; undo removes a key it created).
- Optional but useful, and cheap because the mesh-spacing command already exists:
  Spacing (px) for an image grid active layer, read-only `Custom mesh (N points)` for a
  custom mesh; changing spacing clears selection and remaps FFD keys in one undo step.
- Mode labels: **Edit points**, **Deform brush**, **Smooth deformations**, **Erase
  deformations**; FFD opens on Edit points.

### Overlay/input details

- Middle-button/Space pan stays; Alt+right does nothing in Edit points (no dial);
  Escape cancels an in-flight edit before any global command handling.
- Pointer leaving canvas keeps the drag captured; release outside commits, Esc cancels.
- Preserve existing selection/brush-target semantics (folders include descendants,
  skipped non-mesh nodes counted); do not silently edit hidden state.
- All coordinates/weights must be resolution-independent where specified and tested at
  DPR 1 and 2, zoomed in/out, rotated/scaled targets, nested parents, and
  non-uniform/sheared transforms.

## Implementation constraints

- No project format change: FFD keys already store the whole mesh's positions; selection,
  pivot and falloff are editor/tool state. Reuse `ffd::KeyOwner` key creation/pushers,
  `ffd::MoveVertices`/aggregate command patterns, one `ScopedMacro` per gesture, and
  `TimeLineEvent` notifications for all touched targets. Check every coordinate space
  against the existing mesh/SRT transform path before writing positions.
- Preserve the brush family and its tests. Tests must be red-before against old code
  and registered through the repository test rules (Qt Test/Catch2 as appropriate, no
  fixed sleeps, labels/timeouts).
- Existing audit acceptance criteria (picking, selection, panel/status, keying, reset,
  cancel, overlay, edge cases) are the minimum test matrix; add lasso/box feather and
  selection transform tests, including multi-target coherence and undo/redo.
- Update `tests/tool_view_model.cpp`/QML expectations for the renamed/reordered modes
  and new rows; keep `ToolsPanel` rebuild logic free of value-scrub churn.

## Non-goals

- Do not add a separate pin/handle deformation representation (Concept C); selection,
  weighted transform and the cage operate on the existing FFD position field.
- Do not add lasso/box selection as document masks or change FilterMask/Outline work.
- Do not remove the brush modes; they remain the stroke-sculpting path.

## Implementation notes (during delivery)

- Transform frame handles sit just outside the selection bounds (`kFrameHandleGap` 6 px)
  and the rotation knob further above (`kRotationKnobOffset` 22 px), so they never cover
  the vertices being edited. The pivot stays at the weighted centroid. A press on a
  selected point wins over the pivot when the point is at least as near as the pivot;
  clicking the pivot itself moves the pivot. Shift/Ctrl point clicks never start a frame
  transform, while Shift on a handle still constrains rotation/scale.
- Marquee start requires a true empty-canvas point (outside the vertex hit radius and
  outside the selection frame body/handles); dense meshes are selected at a zoom where
  gaps exist or via point clicks/Shift/Ctrl.
- `tests/ffd_edit_points.cpp` covers the complete contract through the real Driver/FFDEditor
  path: scope/target counts (including unrelated vs subtree skipped leaves), nearest
  picking and zoomed picking, frontmost tie-breaks, click/Shift/Ctrl toggles, box/lasso
  with feather/persistence/target+topology clearing, falloff weights/core/feather/radius
  and multi-target mapped deltas, net-zero/Escape/no-op cancel, world/rotation/DPR snaps,
  rotation/Shift-snap/edge+sher+corner scale/pivot drag about moved pivots, whole-FFD keys
  at existing/missing frames, reset-selected/reset-deformation undo, spacing remap,
  overlay rendering, and the tool view model/tools panel tests.
