# FFD product design audit

Status: audit only. No implementation decision has been made from this document.

Worktree: `~/dev/.agent-work/wt/tools-product-audit`, branch `feat/tools-product-audit`,
commit `1b93dc77`.

Evidence basis: this audit is a read-only inspection of the FFD implementation, its
shaders, the Tools dock, input routing, keying/undo paths, and the existing tests and
probes. No application run, build, or test was performed for this audit (per the brief's
constraints). Claims about behaviour below come from reading the code and existing
recorded tests/probes; latency and exact visual feel need live validation before
implementation choices such as overlay density thresholds are fixed.

## 1. The animator's workflow and the job

### 1.1 What FFD is for in a 2D layered animation

AnimeEffects animates layered illustrations. A layer already has a tessellated area mesh:
an image layer gets a grid (`ImageKey::resetGridMesh`, default cell size 16 px in
`core/ImageKey.h`), or the animator can author a custom mesh with the Mesh editor
(`MeshKey`). An FFD key stores a displaced position for every mesh vertex; the renderer
draws the artwork through those positions, and `TimeKeyBlender::blendFFDKey` interpolates
whole-mesh position fields between keys. FFD edits therefore change the shape of the
artwork itself, inside the layer's existing transform.

Typical animator tasks:

- Make a still drawing breathe, sway, squash, or bend without repainting it (chest,
  sleeve, hair strand, skirt hem, antenna, prop).
- Push a local region into shape for a pose or expression (cheek, mouth corner, eye
  shape, shoulder line, cloth fold).
- Make a precise silhouette correction: pull one corner to a reference, pinch a crease,
  pin an edge that another layer must clear.
- Turn or stretch a region (a row of points, a limb segment, a block of fabric) rather
  than moving dozens of points one at a time.
- Animate those changes over time with keys, and recover from mistakes without breaking
  the animation or neighbouring layers.
- Deform several selected layers as one coherent drawing (a folder containing a body and
  its accessories/clipped layers).

The FFD tool's job is **direct, controlled shaping of the drawing's geometry**. The
animator should be able to look at the picture, grab or select the part that needs to
change, move it with a predictable amount of surrounding influence, see exactly what is
being edited, and undo or reset it cleanly.

### 1.2 What the single-vertex interaction actually enables

The user's concern is that moving one vertex has limited use and no production software
would make that its "move" tool. The concern is mostly supported, but not because single
points are useless.

Real, narrow jobs for one point:

- Pin or pull a sharp corner, crease, or exact silhouette point where a soft region
  deformation would round off the shape.
- Correct one point after a mesh change, or make a very local, exact tweak against a
  reference without disturbing neighbours.
- Give access to the finest control element for users who want deterministic point-level
  editing.

Those are genuine jobs, and removing direct point control would take away precision that
the stroke-based deformation paths cannot promise. But they are **precision special
cases**, not the main shaping task. Most of the work in section 1.1 is regional:

- A soft pull should move a coherent neighbourhood and fade smoothly to zero.
- A bend or squash should move a set of points together.
- A sharp crease needs a controllable falloff, of which "move one point" is the zero-radius
  case.

The current design makes the narrow special case the entire interaction model while
failing even at that case (Section 2). The product problem is not "single vertex exists" —
it is that "move a hidden tessellation vertex" is presented as the direct manipulation
tool, with no way to select, constrain, shape a neighbourhood, or even see the controls.

## 2. Current FFD experience

### 2.1 What the tool contains today

FFD has four modes, exposed in `gui::ToolViewModel::modes()` and mapped through
`kFfdModeOrder`:

| UI order | Label | Internal | Default? | What it does |
|---|---|---|---|---|
| 1 | Move vertex | `FFDParam::Type_Drag`, `ffd::DragMode` | No | Drag one mesh vertex near the pointer |
| 2 | Deform mesh | `FFDParam::Type_Pencil`, `ffd::BrushMode` | **Yes** (`FFDParam` constructor) | Paint cumulative vertex displacement along a stroke |
| 3 | Smooth deformations | `FFDParam::Type_Smooth`, `ffd::BrushMode` | No | Relax the existing displacement field toward neighbours |
| 4 | Erase deformations | `FFDParam::Type_Eraser`, `ffd::BrushMode` | No | Pull deformation back toward the original mesh |

The mode row is a single row of 24×24 icon-only buttons (`ToolModeRow.qml`,
`ToolIconButton.qml`), with the mode name in the button tooltip/accessibility name and
in the panel heading detail (`ToolHeading.qml`). The panel heading is `FFD`.

Targets are derived from the object tree selection
(`ffd::targetRoots` / `ffd::targetNodes`): a selected folder includes all mesh-bearing
descendants, a multi-selection is the union of subtrees, and a node with no mesh is
skipped. This target-set work is real and should be kept (it is gated in
`tests/ffd_selection.cpp` for the brush and smooth paths).

For the three brush-family modes the panel shows shared brush rows: Size, Hardness,
Flow (labelled Strength for Smooth), Pressure toggles; Deform mesh additionally shows
Blur; Opacity is hidden because FFD does not read it
(`ToolViewModel::brushVisible/blurVisible/strengthBrush`, `ToolBrushSection.qml`). For
Move vertex `brushVisible()` is false, `blurVisible()` is false, and no FFD-specific rows
exist at all.

Mesh visibility is not owned by FFD. The viewport draws a wireframe only through the
header's global Show mesh setting, using the layer grid pass (`MainDisplayWidget.cpp`,
`LayerNode.cpp` `aInfo.isGrid`, `GL_LINE` in black). That pass targets
`mDriver->currentTarget()` — not the FFD target set, and `currentTarget()` is not
meaningful for a multi-selection. The QoL setting "Show mesh when selecting FFD"
(`GeneralSettingDialog.qml`, `generalsettings/tools/autoshowmesh`) defaults to false
(`GeneralSettingDialog.cpp`), and only toggles the same global Show mesh setting from
`ToolWidget::onModelToolChanged`.

### 2.2 Move vertex, step by step

1. The animator selects a layer, folder, or several layers in the object tree, then picks
   Free-form deformation in the toolbox. FFD opens on **Deform mesh**, not Move vertex.
2. To reach Move vertex the animator clicks the first 24 px arrow icon (the same
   `navigation-arrow` icon family used for transform gestures). The heading detail reads
   "Move vertex". No parameter rows appear; the panel is effectively heading + icon row.
   There is no target summary, no selection count, no empty-state explanation, and no
   mention of the mesh.
3. On the canvas the pointer is the ordinary crosshair. Unless the user separately turned
   on Show mesh, no deformation control geometry is visible. Hovering near a vertex
   triggers a focus pass over every target (`DragMode::executeFocusTask`, shader
   `FFDFocusVertexVert.glsl`). If a vertex lies within the fixed ~5-screen-pixel focus
   radius (`kFocusRadius = 5.0f`, with a 1-world-px floor; the radius is hard-coded and
   has no UI), a small blue circle with a white 1 px outline is drawn at that vertex.
4. The focus shader gives weights for vertices inside the radius, but `Task::onFinished`
   takes the **first vertex with weight > 0** in index order, not the nearest vertex.
   `executeFocusTask` tries targets in list order and takes the **first target** with any
   candidate, not the nearest point or the frontmost visible layer.
5. Left press on a candidate enters `State_Drag`. Moving adds the cursor's per-sample
   world velocity (`aCursor.worldVel()`) to the vertex, projected through that target's
   local X/Y arrows. Only that one vertex of that one target moves. There is no soft
   falloff, no alternate selection, no multi-point movement, no rotate/scale, no axis
   lock, no snapping, no delta readout, no cursor change, and no pivot.
6. Pressing away from any vertex enters `State_Miss` until the button is released; nothing
   happens, no marquee starts, and no selection is cleared because there is no persistent
   selection in the first place. A click without dragging leaves no selected vertex.
7. On release the circle disappears and the mode clears all state. There is no reset,
   no cancel/Escape handling, and no way to return a moved point to rest except undo.
8. The drag writes `Move FFD key vertex` into the undo stack; subsequent samples rewrite
   the same modifiable command, so one drag is one undo step (the `isEditing()` guard added
   for the reported rubber-band issue). If the current frame has no FFD key,
   `KeyOwner::createKey` makes a temporary key from the current blended shape and the
   first edit pushes a new FFD key at the playhead. This happens regardless of the Auto
   key toggle and is not indicated anywhere in the tool.
9. Multi-selection scope exists in the editor and brush paths, but Move vertex can only
   change one vertex on the first target that happened to have a candidate within the
   radius. The rest of the selected layers are untouched.

### 2.3 What is good and should be acknowledged

- One drag is one undo command; the modifiable-command rewrite and `isEditing()` guard
  address a real stability defect (recorded in `docs/review/reported-issues-2026-11-20.md`).
- Brush, Smooth and Erase are coherent field operations with real tests
  (`tests/ffd_selection.cpp` covers target sets, a multi-target brush stroke and one-undo,
  Smooth's neighbour diffusion and falloff, Shift latching). Their shared one-command
  stroke behaviour is gated.
- The target-set resolver keeps folders and multi-selections coherent instead of narrowing
  FFD to one node. The mesh-spacing change path (`TimeLineUtil::assignImageKeyCellSize`)
  already creates transitions and remaps FFD keys in the same undo step, which is a sound
  foundation for making cage resolution explicit in the tool.
- The focus-circle idea (a ring snapped to the deformation control under the pointer) is a
  useful seed, not a bad instinct. It is simply too little, too late, and too arbitrary.

### 2.4 Product defects, ranked by user impact

**D1. The control surface is invisible and undiscoverable.**
FFD does not draw its own control mesh. Show mesh is a separate global viewport setting
(off by default unless a QoL checkbox is enabled), draws black wireframe lines without
vertex handles, and follows `currentTarget()`, not the multi-target FFD set. The default
mode is the brush, so picking FFD does not teach the cage at all. Move vertex's panel
shows no rows or guidance. A user is expected to know that a hidden grid of vertices
exists beneath the artwork and to guess where one is within 5 px.

**D2. Picking is arbitrary, not nearest or topmost.**
The focus shader returns a weight, and the reader stops at the first index with positive
weight. Across targets, the first target wins. On the default 16 px grid at typical
fit-to-window zoom, projected vertices are close enough that several fall inside a 5 px
radius; the user can click a visible part of a layer and move a different vertex, or a
vertex on a lower/earlier selected layer. There is no visual candidate distinction and no
way to resolve ambiguity. This is wrong even for the narrow single-point job.

**D3. A single point is the only unit, with no selection or precision model.**
No persistent selection, multi-select, marquee, soft falloff, axis constraint, snapping,
numeric/delta readout, or transform (rotate/scale). Moving a row of points or bending a
limb means many separate drags, each creating a local linear tent in the triangulation.
Sharp local fixes and broad soft shaping have no common interaction.

**D4. The panel is not truthful about the tool's state.**
In Move vertex the panel is empty below the mode row: no target status, no selection
status, no focus/hit info, no key status, no reset, no empty-state message. A selection
with no deformable mesh only produces a log line ("FFD Editor : There are no objects with
meshes.") plus a diagonal ban mark; skipped layers inside a valid selection are silent.
Worse, `MainDisplayWidget::brushToolActive()` is true for all FFD modes and
`ViewportInput` routes Alt+right to the brush dial whenever `activeBrush()` exists,
which FFD returns regardless of mode — so Move vertex secretly has a brush-size dial that
edits hidden brush parameters it does not use.

**D5. Multi-layer scope is contradicted by the drag.**
The tool advertises a union of selected subtrees (and the brush honours it across
targets), but one vertex drag edits only the first target with a candidate. On a layered
character, pulling a torso line can leave the clothing/accessory layers behind or move a
different layer than the one under the pointer, with no indication of which layer moved.

**D6. Time and keying are silent side effects.**
Every FFD edit keys the current frame: if there is no key, a new key is created from the
blended shape. There is no visible "key will be created" state, no key indicator in the
panel, and no connection to Auto key. On an interpolated frame the user can think they are
making a static tweak and instead insert animation. Undo does remove the key, but the
consequence is discovered only afterwards.

**D7. Recovery and precision are missing.**
No Esc-to-cancel during drag, no reset of selected points, no reset of the deformation
field, no snapping, no way to re-select the same point after release, and a press on empty
space does nothing until release. The only recovery is undo, which also throws away any
unrelated changes made since if the user did not notice immediately.

**D8. Internal vocabulary and mode defaults leak into the UI.**
"Move vertex" names a tessellation element rather than an animator outcome; the icon is a
generic navigation arrow; FFD opens on a brush mode; and the panel heading "FFD" is less
descriptive than the toolbox's "Free-form deformation". These are smaller than D1–D7 but
contribute to the tool feeling like an implementation feature rather than a shaping tool.

**D9. The complained-about mode has no behavioural gate.**
`tests/ffd_selection.cpp` never sets `FFDParam::Type_Drag` and never drives
`DragMode`. `tests/tool_view_model.cpp` only asserts the mode string order, that Move
vertex hides brush rows, and mode switching. `scripts/gui/probe_ffd_stroke.sh` checks
that the accessible label "Move vertex" exists, then drives Deform mesh, Erase and Smooth.
No test asserts picking, dragging, moving the intended vertex, multi-target behaviour, or
DragMode undo/key creation. This is consistent with the product gap being missed: the
mode is wired and compiles, so it passes.

## 3. Product problem statement

The FFD tool does not yet give animators a usable way to **shape artwork directly**.
Its direct-manipulation mode exposes a hidden triangulation vertex, selected by an
arbitrary first-match rule, as the only handle; it has no persistent selection, no
neighbourhood influence, no constrained or grouped transform, no visible control
geometry of its own, and no feedback about target scope or key creation. As a result it
serves neither the broad shaping tasks that dominate animation (soft pulls, bends, squash,
layered character coherence) nor the narrow precision task it claims to serve (exact
local correction), and it contradicts the tool's own multi-layer scope.

The underlying need is not "move one vertex". It is: **choose a point or region of the
deformation, move or transform it with intentional falloff and precision, see the scope
and result immediately, and manage the change over time and across selected layers.**
The solution should keep exact single-point control as one case of that interaction, not
delete it and not make it the whole product.

## 4. Interaction concepts compared

These concepts are derived from the tasks in Section 1, not from sibling tools in the
application or from the existing implementation categories.

### Concept A — Polished visible-point drag

Keep the current unit (one mesh vertex) but make it trustworthy: draw control points when
FFD is active; pick the nearest point; widen/scale the hit target; show hover/press/
selected states; allow click-drag with Shift axis lock and a delta readout; Esc cancel;
persistent selection of one point; multi-target nearest/topmost resolution; panel shows
target and key status; reset one point; add tests.

- Serves J1/J2 (sharp local fixes) and discoverability of the existing mode reasonably
  well. Low conceptual risk; mostly fixes defects D1–D4 and D6–D7.
- Does not solve the main workflow: bending, stretching, broad soft pulls, and moving a
  region still take many single-point drags and produce angular local kinks. The user's
  "there is only so much use" concern remains. It also leaves multi-layer deformation
  incoherent for point dragging unless the drag is promoted to a world-space field.

### Concept B — Soft-selection control cage (recommended)

Make the deformable mesh a real, visible **control cage** owned by FFD, and make the
direct mode **Edit points**:

- Visible cage/edges and handles for every affected layer, independent of the global
  Show mesh setting; point handles appear when the projected spacing is readable, with
  hover/selected markers always available (so dense grids at fit zoom stay usable without
  drawing thousands of dots).
- Nearest-point picking across all affected targets (tie: visually frontmost layer) with
  a generous hit target; persistent single/multi-selection (click, Shift/Ctrl-click,
  marquee on empty canvas), selection survives frames while topology matches.
- Direct drag moves selected points. **Falloff** (default on, radius + hardness) gives
  the dragged point full influence and blends nearby vertices smoothly; **Falloff off**
  is exact point-only editing — the original single-vertex job, preserved as a case.
- Selection-frame transforms for two or more points: move, rotate, scale around a
  draggable pivot; falloff blends the transform into the neighbourhood.
- The falloff field is evaluated in world/canvas space and applied to **all selected
  target layers**, matching the tool's multi-layer scope; Falloff off moves only the
  active layer's selected points.
- Panel states target scope, active layer, key creation/edit status, selection count and
  falloff controls; reset selected points / reset deformation as undoable actions.
- Keying and one-command-per-gesture semantics remain transparent; Esc cancels.

- Serves J1–J7: sharp point pin (falloff off), soft local fixes, broad pulls, regional
  bends/squash (selection transform), multi-layer coherence, recovery, and key clarity.
- Uses the existing FFD position-field model (`FFDKey` per mesh vertex) and existing mesh
  spacing/remap path; no new deformation data type or format change.
- Main cost: a real selection and overlay model, nearest/weighted multi-target
  computation, and transform math that maps world deltas through each target's SRT/bone/
  wave transform. Dense default grids require LOD and/or a cage-spacing control.
- Main product risk: more controls and visible overlay could feel heavy; solved by
  keeping the point state thin (subtle lines, dots only at readable zoom, falloff ring
  only on hover/drag), and by phasing rotate/scale after the core direct edit if needed.

### Concept C — Resolution-independent pull handles / pins

Let the animator place named handles or pins directly on the artwork (not on the
tessellation), each with position, radius/falloff and strength; dragging a handle deforms
nearby artwork smoothly, and handles can be keyed or baked into the FFD field.

- Very strong on the task language ("pull this cheek", "pin this edge"), hides internal
  mesh resolution, naturally handles soft regional pulls and allows a small authored set
  of controls for animation.
- Requires a new authoring data model or a baked handle-to-field solver, serialization,
  keying semantics, interaction with mesh edits/image replacement and existing FFD keys,
  and clear distinction between a handle edit and FFD key edit. High risk and scope; a
  parallel deformation representation that the existing format does not have.
- Its strongest benefit (soft region pull independent of tiny grid points) is largely
  achievable in Concept B with falloff plus a controllable cage spacing, without a new
  format. Defer unless live user testing shows grid-based control still obstructs the
  workflow after B.

### Concept D — Field-sculpting only (no direct point mode)

Keep only brush-style field operations (sculpt, smooth, erase) and remove direct point
editing. The animator paints deformation where needed; the mesh stays hidden; broad
shapes are natural.

- Simplest surface and good for freeform organic warp/sway, with existing tests.
- Fails J1/J2 (exact corner/pin, sharp crease), J3 (precise rotate/scale of a region),
  and any target where the user knows exactly which control point must move. Erase and
  Smooth are not substitutes for a precise point edit. Also conflicts with the explicit
  product requirement not to remove an underserved tool rather than improve it.
- Rejected as the sole model; the brush family remains valuable alongside B.

### Comparison

| Outcome | A: point drag fixed | B: soft-selection cage | C: pull handles | D: sculpt only |
|---|---|---|---|---|
| Sharp exact point | Strong | Strong (falloff off) | Weak/indirect | None |
| Soft local pull | Weak (many edits) | Strong | Strong | Medium |
| Bend/squash a region | None | Strong (selection transform) | Medium | Medium |
| Multi-layer coherent warp | Weak | Strong (world-space falloff) | Strong | Strong (already) |
| Key/time clarity | Addable | Addable | New semantics needed | Existing (still silent) |
| Data/format risk | Low | Low–medium | High | None |
| Interaction complexity | Low | Medium | Medium–high | Low |

**Recommendation: Concept B**, with Concept A's fixes absorbed as its foundation and
zero-falloff case. Keep the brush family (Deform/Smooth/Erase) as field operations in the
same tool; do not merge them into Edit points. Do not build Concept C in this pass.

## 5. Recommended design: "Edit points" and its place in FFD

### 5.1 Tool structure and names

Toolbox: keep **Free-form deformation** (tooltip/name and `ToolType_FFD` unchanged).
Panel heading: keep the compact **FFD** title (optional later rename to full name is not
worth translation/width churn now).

Mode order and labels:

1. **Edit points** — reworks `FFDParam::Type_Drag` / `ffd::DragMode`. Becomes the default
   `FFDParam` mode so choosing FFD immediately shows a usable cage and direct shaping
   gesture. Tooltip/accessible description:
   > Select and drag deformation points. Falloff shapes the surrounding area; turn
   > falloff off to move only the selected points.
2. **Deform brush** — current `Type_Pencil` mode ("Deform mesh"). Rename so it is clear
   this is the stroke-based sculpt gesture, not mesh authoring. Tooltip: "Push the
   artwork along a drag. Size and hardness control the footprint."
3. **Smooth deformations** — keep; relaxes the displacement field.
4. **Erase deformations** — keep; pulls displacement back toward the rest mesh.

`Type_Drag` stays the persisted enum value (do not reorder the enum); only UI order,
default, and presentation change. The brush rows and their behaviour are unchanged.

### 5.2 The control surface

When FFD is active and at least one target has a mesh:

- **FFD owns its cage overlay.** Draw the affected meshes' current deformed edges and
  point handles over the artwork, independent of the global Show mesh toggle. Show mesh
  remains for general layer inspection.
- All selected target layers are shown: the active layer's cage is normal strength; other
  selected deformable layers are dimmer. A layer with no mesh is not drawn; the panel
  reports the count (Section 5.5).
- **Lines:** thin, theme-aware contrast strokes (not hard-coded black) with a subtle
  contrasting outline/halo so they remain readable over light and dark artwork. Do not
  fill triangles; the artwork stays visible.
- **Points:** draw point handles when the projected spacing is readable (target threshold
  should be decided from a live measurement; use an initial design floor around 8–10
  screen px between neighbouring points). When dense grids are zoomed out, hide the bulk
  dots, keep cage lines, and always draw the nearest hover candidate and selected points.
  This avoids a wall of thousands of dots on a 1024 px layer with default 16 px spacing.
- **States of a point:** neutral small dot (hollow/neutral), hovered candidate (larger
  ring), selected (accent fill with contrast ring), and a point that will be affected by
  falloff but is not selected (slightly emphasized/dim weighting). The grabbed point may
  show a pivot/handle ring.
- **Falloff footprint:** when Falloff is on, show the influence circle around the hovered
  or grabbed selected point at the current Radius, with the hard-core extent indicated
  when Hardness > 0. For multi-point selection, show the ring at the primary grabbed point
  and highlight affected points; do not draw N overlapping filled discs over the art.
- **Delta HUD:** while moving/transforming, show a small readout next to the pointer:
  `Δx 12 px  Δy -4 px` for moves; angle/scale for transforms. It disappears on release
  and updates if Shift locks an axis.
- **Cursor:** crosshair over artwork; a four-way move glyph over a point or selection
  handle; a grab/closed-hand indicator only while actively moving a point (distinct from
  pan's hand cursor); marquee crosshair over empty canvas. Point/handle hit areas take
  precedence over marquee/background.

### 5.3 Point selection and picking rules

- **Hit test is nearest, in screen space, across all selected target layers.** Choose
  the nearest point within a generous hit radius (at least 10–12 screen px; exact value
  tuned against dense grids). If two points are equally near, choose the visually
  frontmost layer; within one layer use the closer projected point. Never choose by
  vertex index or target-list index.
- Hovering shows the candidate ring before pressing, so the user sees which point would
  be selected. If no point is within the hit radius, there is no candidate ring (a
  background press starts a marquee or clears selection).
- A click on an existing selected point keeps the selection and starts a move drag on
  movement. Clicking an unselected point selects it (replacing the selection unless
  Shift/Ctrl is held; Shift adds, Ctrl toggles) and makes its layer the active layer.
  A click without movement simply selects.
- A press on empty canvas starts a marquee; dragging selects the points inside the
  rectangle on the active layer (Shift adds, Ctrl toggles/subtracts). A click with no
  drag clears the selection.
- Selection is owned by the active layer; clicking a point on another selected layer
  makes that layer active and selects that point. This keeps the selected-vertex set
  unambiguous while the **deformation effect** still spans all selected layers through
  falloff (below).
- Selection is not an edit: no undo entry. It persists across frame/key changes and
  undo/redo while the target mesh topology (vertex count/identity) is unchanged; it
  clears when the target changes, the tree changes, or the mesh topology/count changes.
- `Select all points` (menu action, and Ctrl+A while canvas/tool has focus) selects all
  points of the active target.

### 5.4 Dragging, falloff and transforms

#### Move (core, all phases)

- Dragging a selected point moves all selected points by the same pointer delta. With
  Falloff off, **only** those points move: exact point-only editing.
- **Falloff on (default):**
  - Selected points receive 100% of the delta.
  - Every vertex on the active layer within **Radius** receives a weighted share of the
    delta: 100% inside the hard core and smoothly falling to 0 at the radius edge.
    Hardness 100% means the entire radius moves uniformly; Hardness 0% means a smooth
    feather from the selected point to the radius edge. (Use one shared falloff law with
    the rest of the tool; do not invent a second curve for the pass.)
  - The same world-space delta/weight field applies to every other selected target
    layer's vertices within Radius. With Falloff off, other layers are unaffected.
  - With multiple selected points, a vertex's weight is the maximum of the selected
    points' falloff weights (clamped to 1), so overlapping fields never double-move a
    vertex.
  - Radius is in world/canvas pixels (matching the on-canvas ring and existing FFD brush
    units), so the footprint the user sees is the footprint applied. Defaults: on, radius
    roughly 3 cage cells (or ~96 px for custom meshes; minimum 32 px), hardness 50%;
    persist user edits for the session. Tune from live feedback; do not hard-code a
    radius that ignores layer scale.
- The pointer delta is mapped through each target's current transform (layer SRT, bone
  skinning, wave and mesh transformation) using the same local X/Y mapping the current
  dragger uses, so a point under the pointer follows the pointer on a rotated, scaled, or
  skinned layer instead of drifting.
- **Modifiers:**
  - Hold **Shift** while moving: lock to the dominant screen axis (horizontal or
    vertical) from the press point; the HUD marks the locked axis.
  - Hold **Ctrl** while moving: snap the delta to whole content pixels; the HUD shows the
    snapped value.
  - **Escape** during a drag cancels it, restores all positions and (if the drag created
    a new key) removes that key from the in-flight change, and creates no undo entry.
  - Middle-button drag and Space-drag continue to pan; Alt+right brush-size dial is
    disabled in Edit points (it only belongs to modes that show brush rows).
- On release, commit one command per gesture; a drag shorter than a small threshold
  (e.g. 2–3 screen px) is a selection click, not an edit/undo command.

#### Transform selection frame (phase 2, still part of the target design)

When two or more points are selected, show a compact screen-space transform frame around
the active layer's selected points:

- Drag inside the frame or on a selected point: move (same falloff/constraint rules).
- Edge handles: scale along that screen axis; corner handles: scale both axes. Shift
  preserves aspect ratio; Alt/center modifier is optional if not conflicting with other
  tools (do not introduce an Alt conflict with the existing dial).
- Rotation knob: rotate around the pivot; Shift snaps to 15° increments.
- Pivot handle: draggable cross/pin at the selection's centre; moving it changes the
  rotation/scale centre without deforming anything. Reset pivot to selection centre when
  selection changes.
- Falloff applies to rotation/scale as a blended world-space transform: weight 1 inside
  the hard core, easing to identity at the radius; selected points always transform
  fully. Other selected layers receive the same weighted transform field.
- Single-point selection has no transform frame; its direct drag plus falloff covers the
  single-point case without adding extra handles.

### 5.5 Panel, copy and states

The panel below the mode row for Edit points:

| Row / area | Copy | Behaviour |
|---|---|---|
| Target status | `Target: <layer name>` / `Target: 3 layers` / `Deforming 2 of 3 selected layers` | If some selected layers have no deformable art, say so explicitly instead of silently skipping. No target: `Select a layer with artwork to deform.` or `The selected layers have no deformable artwork.` No cage/point interaction until resolved. |
| Key status | `Editing FFD key at frame 12` / `Drag creates an FFD key at frame 12` | Derived from whether the current frame has an FFD key and updated on frame/key changes. Tooltip on the second state: "FFD edits are stored in a whole-deformation key at the playhead. With no key at this frame, the new key starts from the shape shown now." Undo/redo updates it. |
| Falloff | Toggle `Falloff`; slider/field `Radius` (px); slider `Hardness` (%) | Toggle default on. Radius/Hardness visible only when on. Tooltip on toggle: "Shape the surrounding area around moved points. Off moves only the selected points." Radius hidden/disabled when off. |
| Selection hint | `Click a point to select it. Drag on empty canvas to select several.` | Muted hint shown only when target ready and selection is empty; replaced by `1 point selected` / `N points selected` (or selection count + active layer if multi-target) once selected. |
| Mesh / cage (phase 2 or alongside cage work) | `Spacing` (px) for image-grid active layer; `Custom mesh (N points)` read-only for MeshKey | `Spacing` edits the existing ImageKey grid cell-size property (same command path as Properties → Mesh spacing), one undo, remaps FFD keys through the existing transition path; tooltip: "Distance between control points. Smaller spacing gives sharper local control; larger spacing is easier to view and pick." Changing spacing clears selection if topology changes and rebuilds the cage. |
| Reset actions | Overflow menu: `Reset selected points`, `Reset deformation` | Enabled only when applicable. Reset selected resets selected points of the active layer to rest positions; Reset deformation resets all points of all selected layers at the current frame to rest. One undo each; does not delete the FFD key; a no-op creates no command. |

Mode-row tooltips/accessible names are the labels above. No explanatory paragraphs in
the canvas; hover help and the panel's status/hint carry the gesture rules.

#### Interaction state table

| State | Visual | Pointer / input | Panel |
|---|---|---|---|
| No target | No FFD cage; no points to pick | Tool presses do nothing (no ban glyph required) | Empty-target message; edit rows hidden |
| Ready, no selection | Full cage, no frame; hover candidate ring + falloff ring | Hover highlights nearest point; press on point selects/drags; press on empty starts marquee/clears on click | Target + key status, Falloff rows, hint |
| Point selected / multiple | Selected points accent; frame shown for ≥2 selected; falloff ring around primary point | Drag selected moves (with falloff/modifiers); Shift/Ctrl-click add/toggle; drag handles transforms (phase 2) | Selection count, active layer/target, Falloff, reset enabled |
| Dragging | Grabbed point/selection active; live artwork + affected points update; delta HUD with axis/snap state | Move until release; Esc cancels; mouse capture keeps drag if cursor leaves canvas | Reset selected enabled; key status already reflects destination frame |
| Marquee | Empty-canvas marquee rectangle | Drag selects points on active layer; Shift add / Ctrl toggle; click clears | Selection count updates continuously |
| Transform (phase 2) | Frame handles/pivot; angle/scale HUD | Corner/edge/knob/pivot drags; Shift constraints; Esc cancels | Same as selected |
| Cancelled | Returns to prior selected state exactly | No command, no key change | Prior state |

### 5.6 Keying and animation rules

- FFD remains a whole-deformation key at the playhead (the current data model). Do not
  pretend Auto key applies: make the behaviour explicit in the key-status row and tooltip.
- Editing an existing key changes that key in place. Editing at a frame with no key
  creates a new FFD key from the currently blended/displayed shape and moves it in that
  same gesture; one undo removes the key and restores the previous shape.
- Selection is not keyed and survives frame changes while topology matches, so an animator
  can select a point at one frame and adjust it at another.
- Reset actions operate on the current frame's displayed deformation field, creating a
  key from the current shape if none exists at that frame so the result is deterministic;
  undo removes that newly created key and restores the pre-reset shape.
- No implicit key deletion when a reset returns a key to rest; keep the key and its timing
  unless the user deletes it. This avoids changing animation timing as a side effect of
  resetting shape.

### 5.7 Edge cases

- **Dense mesh / zoomed out:** nearest-point pick still selects the nearest candidate and
  hover shows it; bulk point dots are hidden by LOD, lines remain. Zooming in reveals
  points; Spacing can be increased for a coarser cage. Do not fall back to first-index
  selection.
- **No candidate at cursor:** no hover ring; press-drag marquee, click clears selection.
  Unlike current `State_Miss`, do not swallow the whole gesture silently.
- **Overlapping selected layers:** nearest point wins; equal distance picks frontmost
  layer. Falloff moves all selected layers' affected vertices in world space. Panel target
  count makes scope explicit; to edit one layer the user narrows the tree selection.
- **Mixed mesh topologies / layers without mesh:** skip non-mesh layers, show
  `Deforming N of M selected layers`; selection indices are per active layer and cleared
  when active layer/topology changes.
- **Hidden layers under a selected folder:** keep current subtree semantics (they are
  deformable targets regardless of visibility) and count them in the target summary; if
  product later wants "visible only", that must be a deliberate scope change affecting the
  brush family too, not a silent exception in Edit points.
- **Rotated/scaled/flipped layers and bone/wave-transformed layers:** all pick distances
  are screen-space; move/transform deltas map through the target's current transform so
  the grabbed point tracks the pointer. Test this explicitly; a naive local delta fails on
  rotated layers.
- **Mesh topology changes** (Mesh editor edits, image replacement, grid spacing change):
  clear point selection if vertex count/identity changes; rebuild the cage from the new
  mesh; never reuse stale indices.
- **Frame/key/tree events while editing:** preserve selection across frame/key/undo
  events when topology matches; cancel/commit in-flight gesture safely and clear selection
  on target deletion/restructure. Selection state must live above the mode that
  `FFDEditor` recreates on reset events.
- **Reset when nothing to reset / at interpolated frame:** disabled/no-op if no selected
  deformation; at interpolated frame, resetting creates the current-frame key as above
  and says so via the key-status row.
- **Pointer leaves canvas / release outside:** drag stays captured and commits on release
  (or Esc cancels); no stuck `State_Drag`.
- **Any amount of fold-over:** do not block self-intersecting or folded deformation;
  animators may want creases/folds. Offer reset/undo rather than preventing the edit.
- **Brush dial / pan conflicts:** Alt+right dial is not active in Edit points; Space and
  middle-drag pan still work; Shift is the move axis lock, Ctrl the pixel snap/selection
  modifier, with no conflict with existing FFD modes.

## 6. Consequences for implementation (after the design)

These are impact notes, not instructions to build; the design above should be accepted
before code changes.

| Area | Files / APIs | Change implied | Risks / constraints |
|---|---|---|---|
| Mode identity and labels | `src/ctrl/FFDParam.h`, `src/gui/qml/ToolViewModel.cpp` (`kFfdModeOrder`, `modes()`, defaults), `ToolsPanel.qml`, locale catalogs | Keep enum values; make `Type_Drag` the default, rename UI to Edit points; rename Deform mesh to Deform brush if accepted; add falloff params | `tests/tool_view_model.cpp` currently asserts default mode 1 and old mode names; update deliberately. Translation entries need lupdate/lrelease; no hand-edited catalogs. |
| Selection / direct manipulation | `src/ctrl/ffd/ffd_DragMode.*` (rework or replace with EditPointsMode), `ffd_MoveVertices.*`, `FFDEditor.*` | Selection state, nearest hit, hover candidate, drag with modifiers/cancel, falloff application, transform frame (phase 2), reset actions; selection survives frame/key resets in `FFDEditor` | `FFDEditor::updateEvent` currently resets the mode on any non-editing event; selection must be separated from the mode lifetime. `isEditing()` guard and one-command rewrite must be preserved. |
| Picking and deformation math | `src/ctrl/ffd/ffd_Task.*`, `assets/shaders/FFDFocusVertexVert.glsl`, shader/task resources | Focus must return nearest/weight and be evaluated across targets; weighted multi-vertex move and world-space falloff/transform per target; local X/Y mapping for rotated/skinned layers | Current `Task::onFinished` takes first positive weight and `DragMode` picks first target; both must change. Keep `gl::audit` buffer/texture checks; no texture-0 sampling; no new draw path outside audited helpers. Performance of dense grids/multi-target hover is unmeasured. |
| Overlay and cursor | `FFDEditor::renderQt` or new `ffd_*Overlay`, `RenderInfo`, theme tokens; `IEditor::cursorShape/cursor`; `MainDisplayWidget::applyPointerShape` | FFD-owned cage for all targets, point/selection/falloff/frame rendering, theme-aware contrast, delta HUD; cursor states | Current Move vertex draws only a 5 px fixed circle (`DragMode::renderQt`, hard-coded colors). Do not rely on the global Show mesh/grid pass, which only draws `currentTarget()` and is black wireframe. Decide LOD thresholds from live measurement. |
| Panel and status | `src/gui/qml/ToolViewModel.h/.cpp`, `ToolsPanel.qml`, `ToolBrushSection.qml` or new FFD rows; `ToolWidget.cpp` / `MainWindow.cpp` / `Driver` signals | Target/key/selection status, falloff controls, empty messages, reset menu, spacing field; push selection/target info from editor to model; include new visibility flags in `ToolsPanel`'s `panelKey` | Calling `Q_INVOKABLE` lookups does not create QML bindings; statuses need properties or revision read. Keep panel structural rebuilds off value scrubs. Strings use `tr()`/`QStringLiteral` under `QT_NO_CAST_FROM_ASCII`. |
| Input collisions | `src/gui/ViewportInput.cpp`, `MainDisplayWidget.cpp`, `ToolViewModel` active brush selection | Disable Alt+right brush dial in Edit points; route Escape cancel; deliver modifiers from `AbstractCursor::modifiers()` during drag; keep FFD `Sampling::Every` and middle/Space pan | `activeBrush()` currently returns the FFD brush in every FFD mode and `brushToolActive()` is true for all FFD; hide/refuse dial in non-brush mode. Escape is currently consumed for brush dial in `MainWindow::keyPressEvent`; add editor cancel ahead of dispatcher safely. |
| Mesh resolution | Reuse `TimeLineUtil::assignImageKeyCellSize` and `FFDKeyUpdater` transitions; expose active layer spacing in FFD panel if adopted | Surface existing mesh spacing control; custom MeshKey read-only; clear selection on topology change | Changing spacing rebuilds the grid and remaps existing FFD keys in one command; must test deformation preserved and undo exact. Do not duplicate the property or write a second grid path. |
| Tests and probes | `tests/ffd_selection.cpp` or new registered test; `tests/tool_view_model.cpp`; `scripts/gui/probe_ffd_stroke.sh` / new `probe_ffd_points.sh` | Behavioural gates for picking, selection, falloff, transforms, multi-target, keying, reset, cancel, overlay state; update model tests; live probe for the actual window | Follow `/home/gambot/dev/.agent-work/TEST-RULES.md`: Qt Test, registered class, no fixed sleeps, wait on predicates, tests must fail on the old code, one process per binary. No probes via heavygate (its scope filtering drops exported BASH_FUNC helpers). |

## 7. Acceptance criteria

Each gate must be able to fail against the current tree (current Move vertex fails the
nearest-pick, selection, falloff, panel and key-status cases; existing brush tests remain
green).

**A. Scope and empty states**
1. With two selected image layers and FFD active, a cage is drawn for both without
   toggling Show mesh; Show mesh remains independently controlled.
2. With a folder containing three deformable layers and one non-mesh layer, the panel
   reports the effective count (e.g. "3 layers" or explicit skipped count) instead of
   silence. With no deformable selection, the panel shows the empty message and no cage or
   point edits occur.
3. The key-status row switches between existing-key and creates-key copy on frame change,
   on adding/removing the key, and on undo/redo.

**B. Picking and selection**
4. Nearest-point fixture: two vertices within the hit radius at different distances,
   plus a lower-index farther vertex; pressing the nearer one moves the nearer one. Test
   at two zoom levels and on a rotated/scaled target so screen-space nearest is proven.
5. Overlapping selected layers: when both have points within the hit radius, the
   frontmost layer's nearer point is the active point; Shift/Ctrl can select points as
   specified; active layer shown in status.
6. Clicking a point selects it and the highlight persists after release; clicking empty
   clears; Shift adds and Ctrl toggles; marquee selects the points inside its rectangle on
   the active layer; selection creates no undo entry.
7. Selection survives a frame change and undo/redo when topology is unchanged; it clears
   when target selection or vertex count changes, with no stale index access.

**C. Move, falloff and precision**
8. Falloff off: dragging one selected point changes that point's stored FFD position by
   the mapped pointer delta and leaves every other vertex bit-identical; one undo restores
   and redo reapplies.
9. Falloff on: the selected point gets full delta, a vertex inside the hard core follows
   with hardness 100%, a vertex beyond Radius is bit-identical untouched, and hardness
   0% vs 100% produce measurably different neighbour weights. Radius 0 is identical to
   Falloff off. The on-canvas falloff ring reflects Radius/Hardness.
10. Multi-layer falloff: dragging a selected point on layer A moves nearby vertices of
    layer B in the same world-space direction/weights; with Falloff off, layer B is
    untouched. Multi-point selection never moves a vertex more than 100% of the delta.
11. Shift locks movement to the dominant screen axis (the perpendicular delta is zero);
    Ctrl snaps the delta to whole content pixels; the delta HUD matches the actual stored
    delta. Press/move/release shorter than the click threshold produces no command.
12. Escape during a drag restores all moved positions exactly and leaves no new key or
    undo entry; release outside the canvas commits once.

**D. Transform frame (when included)**
13. With two or more points selected, the selection frame appears; rotating/scaling
    around the pivot moves selected points plus falloff-weighted neighbours, with outside
    vertices untouched; dragging the pivot changes the result without moving geometry.
14. Shift snaps rotation to 15° increments and preserves aspect on scaling; a rotated or
    scaled layer transforms without shear or pointer drift; one undo restores exact
    positions.

**E. Time, keys, reset**
15. At a frame without an FFD key, the first edit creates exactly one key at that frame
    whose starting shape matches the previously displayed blended shape; one undo removes
    the key and restores the display. Editing an existing key changes it in place.
16. The key-status copy matches what actually happens on drag, undo, redo and frame
    changes; Auto key has no hidden effect on FFD.
17. Reset selected points changes only the selected points of the active layer; Reset
    deformation resets the current frame across selected target layers; each is one undo,
    leaves keys in place, is disabled/no-op when nothing is deformed, and removes a
    newly created key on undo.

**F. Cage resolution and overlay usability**
18. Changing image mesh spacing through the FFD spacing field rebuilds the cage with the
    new point count, retains the existing deformation through the transition/remap path
    (render remains deformed, not reset), is one undo, and clears selection when the
    topology changes. Custom MeshKey layers show a read-only custom-mesh indication and
    no spacing field.
19. At a low zoom where projected point spacing is dense, bulk point handles are not all
    drawn (LOD) but hover still shows/selects the nearest candidate and selected points
    remain visible; zooming in reveals handles.
20. In Edit points, Alt+right does not open the brush size/hardness dial; in Deform
    brush/Smooth/Erase it remains available.

**G. Live interaction gate**
21. A live probe (registered scripted probe, not a fixed-sleep test) loads a
    multi-layer fixture, checks Free-form deformation opens on Edit points, sees the cage,
    selects and drags a point with falloff on, verifies the canvas changed and the delta
    HUD/selection state, switches Shift axis lock, undoes to a byte-exact saved document,
    changes frame and verifies selection/key-state behaviour, and resets selected points.
    It asserts the target device/display like the existing display probes and contains no
    fixed sleeps; waits are predicate/event based.

**H. Existing contracts**
22. All `tests/ffd_selection.cpp` target-set and brush/Smooth cases remain green
    unchanged in behaviour, including one-undo across two selected layers and Shift
    latching in Deform brush. `tests/tool_view_model.cpp` is updated only for the agreed
    label/default/row changes.

## 8. What not to touch

- **The brush family's field behaviour and contracts.** Deform brush, Smooth and Erase
  are useful operations with tested one-stroke/one-undo semantics and falloff; do not
  merge them into Edit points, re-purpose their brush rows, or regress their existing
  tests while adding point editing.
- **Target resolution (`ffd::targetRoots` / `targetNodes`).** Folder subtrees, union of
  multi-selections, deduplication and skipping non-mesh nodes are sound and already
  gated. Surface the result in the panel; do not route FFD through a single target again.
- **One command per gesture and modifiable-command rewrite.** Keep the `isEditing()`
  guard and one-undo exactness for drags, transforms, resets and existing brush strokes.
- **The existing mesh-spacing remap path.** Use `assignImageKeyCellSize` and
  `FFDKeyUpdater` transitions; do not create a second grid-spacing or weight-remap
  implementation.
- **Global Show mesh.** Keep it as the general viewport mesh-inspection toggle; only stop
  depending on it for FFD's own editing cage.
- **FFD enum ordering / serialized identity.** Keep `Type_Drag` as the value for Edit
  points; append any new params rather than reordering the persisted mode enum.
- **No new pin/handle deformation model in this pass.** Concept C is a new format and
  keying system with high compatibility risk; B addresses its main benefits first.
- **No separate top-level Rotate/Scale modes.** Keep Edit points as one mode; selection
  transforms are handles within it, not more tools in the row.
- **Do not remove Move vertex / direct point control.** It becomes the zero-falloff case
  of Edit points; exact point edits are a real job.

## 9. Open questions and tradeoffs

- **Default mode and falloff defaults need live validation.** This audit recommends
  opening FFD on Edit points with Falloff on (radius about 3 cage cells or ~96 px,
  hardness 50%). Existing users may expect Deform mesh first; the tradeoff is
  discoverability and teaching the cage versus muscle memory. No live session was run
  here; verify with a small usability test before committing defaults.
- **Overlay density thresholds are measurement-dependent.** The exact projected spacing
  for showing bulk points and the hit radius should be chosen after observing dense
  default grids in the real application; no benchmarks or visual runs were allowed in
  this audit. Do not guess thresholds from code alone.
- **Hidden layers inside a selected folder.** Current target resolution includes them.
  Keeping that keeps brush and point editing consistent, but animators may hide an
  accessory they do not want warped. The panel count should include them; changing scope
  to visible-only is a separate product decision affecting all FFD modes.
- **World-space falloff on skinned/warped layer stacks** needs careful mapping through
  each target's transform (SRT, bone, wave) and a test on rotated/scaled layers. If a
  target's deformation is non-linear, a world delta mapped per-vertex through the current
  arrows is the baseline; do not assume one matrix for the whole layer.
- **Transform frame scope.** It is separable from the core fix. If delivery must be
  staged, ship visible cage + nearest pick + persistent selection + soft falloff + key/
  scope/reset first; it already turns Edit points into a coherent tool. Add the
  rotate/scale frame next for bending/squash efficiency.
- **Numeric absolute coordinates and symmetry/mirror tools** are not in the core
  recommendation. They are genuine potential power features, but they add coordinate
  semantics and cross-layer edge cases; revisit after live use of the falloff/selection
  model.
