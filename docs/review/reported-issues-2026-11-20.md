# Reported issues — status, 2026-11-20

The list in `notes.md` (lines 143-167), worked through in order. Each row says what
was MEASURED on this tree, not what was intended. "Not reproduced" means the
scenario was exercised (or the closest harness does) without the failure; it is
not a claim that the report was wrong on the machine it came from.

| # | Report | Status | Evidence |
|---|--------|--------|----------|
| 1 | Windows no longer center on creation (settings/export dialogs) | **fixed** | `gui::centerOverParent` called from every dialog's `showEvent`; `tests/dialog_placement` (exact center offscreen, clamp over an off-screen parent, parentless center) |
| 2 | AnimeEffects crashes on exit | **fixed** | the exit stack was `ObjectTreeModel::~` emitting `rowsChanged` into the half-destroyed `ObjectTreeWidget` (QWidget deletes children before QObject disconnects); the model now blocks signals while it dies. `probe_quit_clean`: WM close exit 0, X-kill exit 1, **0** new cores (was 139 + one core per run) |
| 3 | Unable to open projects due to refresh mask target | not reproduced | the current mask-target path is gated by `tool_view_model` and `tools_panel`; every probe opened real `.anie` fixtures all day (including the 15 000² `nene`) without it |
| 4 | SRT and most gizmos rubber-band | **fixed** | the drag's own command announcement reached `SRTEditor::updateEvent`, which recreated the mode and dropped the press anchor between samples. `srt::IMode::isEditing` (Move: a press is held; Centroid: `mMoving`) makes the editor ignore its own drag's event. `tests/srt_keys` drives a real MoveMode drag with the editor told after the first sample and asserts the full 40 px displacement, one command, one undo |
| 5 | Graph sometimes does not update | not reproduced; the refresh paths are live | the panel moved its playhead between frames 24 and 48 in a live run (1,152 differing pixels in the plot, the rest identical), and `GraphPanelWidget::refresh` is connected by `TargetWidget` to `onTimeLineModified`, `onProjectAttributeModified`, the current frame and the tree selection. A stale repaint would need the user's exact sequence |
| 6 | Double-clicking a folder should expand, not rename | **fixed** | `TreeRow`: `hasChildren` now expands/collapses; a layer still renames. `tests/object_tree_panel` gates both, plus "one undo restores the name" |
| 7 | GIF palettised once, colours wrong | **fixed** | `media::GifEncoder` builds one median-cut palette from ALL frames; `export_sink` decodes a red-then-blue animation's second frame as blue; local per-frame tables are an option (`gif_quality`) |
| 8 | FFD crashes in ffd_task.cpp | **not reproduced; the live path is now gated** | the next step named here - a live drag under the probe harness - is `scripts/gui/probe_ffd_stroke.sh`: a folder-subtree deform with blur on, ten strokes, undo/redo, and liveness checks after every step. It runs clean (15/15). The defect it DID find is row 9's second half; the reported crash's stack was never captured, so an absence here is not proof it is gone |
| 9 | FFD does not work properly (like SRT) | **fixed (two defects, both gated)** | (a) `ffd::DragMode` writes a command on every sample and its own event recreated the editor; `ffd::IMode::isEditing()` (`State_Drag`) and the `FFDEditor::updateEvent` guard keep the drag alive. (b) THE BRUSH never reported `isEditing()`, and its release cleared the open command while the last move's stamps were still queued, so every live stroke became TWO commands (measured: 48 stamps then 1): one undo reverted only the fragment and left the stroke's keys and a deformed limb in the saved file. The release now drains the remainder before clearing (`ffd::BrushMode::updateCursor`), and the mode reports its draw. Gates: `tests/ffd_selection` now releases BEFORE the frame tick (the live order) and its one-undo check fails against the old order; `probe_ffd_stroke.sh` asserts the saved document is byte-exact after one undo |
| 10 | Weight-painting brush should bake automatically | **fixed, on researched evidence (2026-11-23)** | Five tools' official docs were read: none prompts on the first paint. Blender creates the vertex group on the first painted weight; 3ds Max's Skin paints explicit weights over the envelope; Spine/Maya require one explicit bind (this panel's Bake button) and then paint immediately. The brush is now enabled on an Envelope bone: the first stroke bakes the SCOPED set as its own visible command (state -> Baked, primary action -> Rebake), then paints; undo takes the paint off, then the bake. Gates: `weight_selection::testAutoBakeOnStroke`, `probe_weights_bake_paint` |
| 11 | Default slider values too low | not reproduced | the Bone panel opens Size 50 / Hardness 50 / Flow 100 / Pressure off (`weights/w_00_mode.png`); "too low" needs the specific tool and value |
| 12 | Mask painting does not work | **verified working** | live on `weight_multiselect`: select a layer, Properties > Add mask, activate the Mask tool (Target "Layer mask"), paint a stroke with Value 0. The mask thumbnail goes from neutral to painted, the rubylith overlay appears (it is absent while the mask is neutral), and the tree chip changes (`build/shots/mask_paint_before.png` / `mask_paint_after.png`). `layer_mask_commands` gates the document side |
| 13 | Deleting a mask leaves the tree icon | **verified fixed + gated** | `removeMask` takes the base value and every key in one command and announces a RemoveKey event; `tests/object_tree_panel` now asserts the chip disappears and one undo brings it back |
| 14 | Assets should be beside the view icons, not in Preferences | **fixed (placement)** | the menu restructure put Assets in **Edit** (project commands), not Preferences; the right-corner icons are canvas view state, where a resource dialog would be the odd one out |
| 15 | Assets should use the timeline tree's thumbnail logic | **fixed** | `ResourceTreeWidget` now renders each image resource through `gui::ThumbnailCache` — the same 22px cell, dpr and checker as the timeline tree — and sets a 22px icon slot; folders stay icon-less by design (they have no source pixels). Verified live: Edit > Assets, expand the pagedoll asset, the `Paper` layer carries its thumbnail (`/tmp/diag_assets_leaves.png`); the flat white `weight_multiselect` asset shows its white art |
| 16 | Bone +/- icons are a different colour | not reproducible | the mode strip's `+`/`−` render in the same `theme.text` ink as the arrow/link/envelope glyphs (`build/shots/weights/w_00_mode.png`, close crop) |
| 17 | Exporter should allow advanced format options | **fixed** | Format is selectable for a named destination with a contract warning; `tests/export_form`, `probe_export_advanced`, `probe_dest` |
| 18 | Autosave on open crashes (mask issue) | not reproduced | `persist_state` (the autosave/recovery path) passes; exit teardown is fixed (row 2) |
| 19 | Crash in TimeLineUtil.cpp line 642 | not reproduced | the current file's assertion sites are covered by `srt_keys`, `layer_mask_commands`, `ffd_selection`; without the original stack the line number is ambiguous |
| 20 | Audio player settings should live in the project file | **fixed** | format 0.26 "AUDI" block (`ProjectSaver`/`ProjectLoader`); `tests/audio_project` pins the round trip, the tag, a corrupt count's refusal, and the legacy `.aemus` sidecar migration |
| 21 | Graph staircase on linear easing at close keys | not reproduced yet | `graph_panel_pixels` measures curve anti-aliasing; a repro needs the zoom/key distance from the report |
| 22 | Timeline cannot override easings of differing selected keys | **supported by construction; engine gated** | `TimeLineEditorWidget::openEasingPicker` takes the whole target set: it opens on the FIRST key's curve and its commit writes every selected key/component as one undo (`tests/graph_drag` section 19 drives that write over a mixed selection). The chip accepts a list of values and names the first; a mixed selection is therefore editable, not refused. The live popup was not scripted (the picker is a native popup with its own tiles); the route is explicit in code and gated at the write |
| 23 | Exporter should show estimated file size | **fixed** | bitrate-mode estimate from the real duration; a CRF export deliberately states none (`tests/export_form`, research note) |

## Gates run for this pass

- Full Debug suite: **108 targets, 0 failures** (the two new gates are
  `dialog_placement` and `audio_project`), on the tree that carries the SRT/FFD
  drag guards.
- Full Release suite: **108 targets, 0 failures**. The intermittent
  `weight_selection` segfault seen in two suite runs was NOT a flake: its core
  shows the main thread in `core::Project::~Project` (ObjectTree → FolderNode →
  TimeLine → ChannelTrack) while a `thr` worker was still in
  `core::BoneInfluenceMap::build` — the document was freed before the worker
  finished. The fix: `~Project` calls `Paralleler::stopWorkers()` — joining the
  workers while keeping the queue alive, because the document's maps cancel
  their queued tasks as they destruct and freeing the queue first crashed 30/30
  the other way; `TaskQueue::waitPop` also marks a task RUNNING under the queue
  lock so a pop cannot race the canceller's wait. Stress: **Release
  `weight_selection` 30/30 pass** (previously 30/30 crashed with the queue-first
  attempt, and intermittently with the original order). This is the same class
  of teardown race the reported exit crash wore.
- `object_tree_panel`: folder expand/collapse, layer rename, mask-chip removal
  and undo — all pass.
- `srt_keys`: the drag's own key event does not reset the mode (the rubber-band),
  the 40 px displacement lands, one undo restores.
- `ffd_selection`: its stroke still passes with the FFD drag guard.
- `dialog_placement`, `audio_project`: all checks.
- `probe_quit_clean` on the final RELEASE build: green (WM close exit 0,
  X-kill exit 1, **0** cores) — the Project worker-join fix and the tree-model
  teardown fix together.
- The final Release probe sweep (17 export probes) is green on the same source
  that carries the GIF palette preview, the worker-join teardown and the audio
  block; the Debug and Release suites are both 108/0 on it.
- The exporter's own verification is in
  `docs/design/export/export-ui-audit.md` (second pass): 108/0 Debug and
  Release suites, 17/17 probes in both configurations, on the final source of
  that phase.

The Assets dialog's placement is the **Edit** menu (the menu restructure moved it out
of Preferences before this pass); the thumbnails above are the missing half of that
report.

### The 2026-11-23 pass

- **Both suites: Debug 110/0, Release 110/0** on the final source, after the FFD
  release fix, the new gate ordering, the off-pane accessibility state and the
  first-stroke bake.
- **Probe sweep: 34/34, 0 fail, 0 stale** - including the new `probe_ffd_stroke` and
  the repaired `probe_graph_parity` - on that same build.
- `probe_graph_parity`'s long-standing "flake" was two probe defects, both measured:
  an apostrophe in a comment inside its single-quoted `bash -c` body truncated the
  inner script at the `page_left` helper (`bash -n` cannot see it; the symptom was
  "syntax error: unexpected end of file from `while`", and every later function was
  missing), and the lane's left-edge sample sat one column into the page - the
  scroll thumb itself when its travel starts at the edge. The body is apostrophe
  free, the thumb columns are measured on the full page width, and an edge may
  carry the pill where the pill reaches it (a rail, margin or border still fails).
  The probe is 22/22 on its own.
- The object tree's accessibility: rows vanished after File > New project until the
  row declared `Accessible.role: Cell`; that role then hid the row's own eye/chip
  controls because a factory interface with `childCount == 0` ends the walk. The
  factory now owns the controls (`aeAccessibleEye`/`aeAccessibleChip`) and walks
  the row's nested items; `queryAccessibleInterface` on a bare `QQuickItem` answers
  null, which is why the factory must. Separately, the ListView keeps off-pane
  delegates alive with real rects OUTSIDE the pane, so
  `probe_weights_bake_paint` now requires a row centre inside the dock and scrolls
  until it is (measured: `legs` at y=1072 in a 900px window; the old click missed
  and the rig never expanded). Both weight probes are green under the sweep. The
  factory also reports a row the pane has scrolled away as **invisible** (the row's
  scene rect intersected with the pane's own QQuickWidget window; measured:
  `Hide Layer 26` reads `hidden` below the pane and `showing` after scrolling it
  in), so a screen reader no longer reads scrolled-out layers as present.
  `tests/object_tree_panel` [12] pins it headlessly: in a 31-row document scrolled
  by one row, **16 rows beyond the pane report invisible and 14 inside report
  visible**, geometry and state agreeing row by row.
- `probe_ffd_stroke` is new (21 checks): a folder-subtree deform with blur, one
  stroke/undo/redo, ten strokes, the ERASER (the same BrushMode) changing and
  undoing exactly, liveness after every step, and a saved-document byte
  comparison. It found the brush's split command (row 9b): the release
  cleared the open command while the last move's stamps were still queued, so
  every stroke was two commands and one undo left the keys and a deformed limb in
  the saved file. The release now drains the remainder first, and
  `BrushMode::isEditing()` reports the draw. `tests/ffd_selection` now releases
  BEFORE the frame tick and fails against the old order - the proof the gate tests
  the defect.
- **Painting a live bone bakes it on the first stroke, with no prompt** (row 10).
  The five researched tools all paint without a dialog: Blender creates the vertex
  group on the first painted weight, 3ds Max's Skin paints explicit weights over the
  envelope, and Spine/Maya require one explicit bind (this panel's Bake button) and
  then paint immediately. The brush is now enabled on an Envelope bone; the press
  pushes a visible "Bake bone weights" command for the scoped set (state -> Baked,
  primary action -> Rebake) under the stroke, so undo takes the paint off first and
  the bake second. Gates: `weight_selection::testAutoBakeOnStroke` and the live
  `probe_weights_bake_paint` (right-click selects, the brush is enabled, the press
  bakes, two undos return to Envelope).
- **Teardown log spam is gone.** `Component.onDestruction` handlers in the header
  QML called `headerHost.hideHeaderToolTip()` through a context property that is
  gone by then ("Unable to determine callable overload", empty candidates, in every
  log), and menu/export bindings read models that die first (a TypeError per
  binding on exit). The tooltip is now hidden from the owner's `destroyed` signal
  in C++, and the bindings guard a null lookup. Every fresh probe log of this pass
  carries **zero** TypeErrors.

## The probe harness after this pass

Seven probes were found **stale against the application's own controls**, not against
the feature under test:

- **Header menus.** The File/Edit/Preferences menus are QML `Popup.Window` scenes whose
  rows are not in the accessibility tree (measured 2026-11-18), so
  `ae_press "New project"` can never find its entry. They now walk the menu by keyboard
  through `header_menu_entry` (`_lib.sh`): File > New project is row 1, Edit > Project
  settings row 3, Edit > Undo row 1, Preferences > Settings row 1, Preferences >
  Keybindings row 2. This fixed `probe_keybindings`, `probe_newproject`,
  `probe_graph_anchor`, `probe_graph_parity`, `probe_projectsettings` and
  `probe_settings` navigation; all but the two graph probes below are green.
- **The New-project dialog needs an initial asset.** An empty asset path closes the
  outgoing project and loads nothing (the tree then has no rows), so the graph probes
  loaded `assets/sample.psd` through the dialog's Browse (the typed path route
  `probe_exportbg` already used).
- **`probe_graph_anchor` had the wheel direction inverted** (button 5, wheel-down, was
  asserted to CLIMB the rate; `ctrl::time::Scaler::update` zooms IN on positive deltas),
  and its fixed 20-notch climb overshot the 815px panel on a 600-frame project (the
  start rate is 14.45 px/frame). It calibrates from the measured rate now and is green
  (9 checks).
- **`probe_camera_transform` resized a 1x1 helper window** (`xwininfo | head -1`) and
  measured the pre-layout 568x358 viewport, then read only 3 camera frames because the
  application adopts its own geometry after the project opens and ten instant
  mousemoves compress into one frame. It picks the largest named window, sizes it after
  the settle, paces the pan one sample per frame, and is green (6 consecutive
  `mesh=0` frames, the frame-step control re-skins).
- **`probe_settings`' combo coordinates were widget-local.** Qt exposes two accessible
  nodes per QML combo; the finder returns Qt's own `QAccessibleQuickItem` first, whose
  rect is relative to the dialog content (the marker factory's global rect is second).
  Before the dialog-centring fix the dialog sat at the origin, so the wrong rect was
  accidentally right; centred, the press missed. The probe computes the screen point
  as dialog origin + local rect (measured: dialog [460 272 520 356], combo
  [157 64 260 24] = 617,336) and is green.
- `probe_visual_select.sh` was created without the executable bit, so `run_probes.sh`
  reported "Permission denied". Fixed; it is green on Debug and Release.
- `probe_projectsettings` asked its "after" report for six names but asserted a seventh
  ("Loop animation"), which `ae_report_asked` correctly refuses. Green (35 checks).

**Known red, cause measured, not the pick**:

- `probe_graph_parity` was brought a long way and is **intermittently red on its
  navigation, not on its claims**. Fixed along the way: the page edge accepts a
  splitter run covering 90% of the body rows (lane seams differ by two), the page
  starts after the run's END (an AA fringe in the page failed the trough's edge
  column), and the ruler band is derived from the layer rows rather than the header
  estimate. On the run where navigation landed (gp8), **14 of 15 claims passed**,
  including the pill's fill token, its glyph rows, the shared playhead column and the
  scroll-lane rows on both pages, and the missing pages came from the tree-row
  accessibility dropout below (since fixed for the rows). The surviving failures are
  the **page-tab press**: in gp11 the Graph press left the page unchanged ("0 pixels
  differ" in the shared area) and both tab rects answered `[none]` through three
  retries. It is **not reproducible from the documented sequence**: three focused
  cycles that first create a project through the same menu/browse/typing flow and then
  press Graph, re-reading both tab rects and the selected page tab each time, kept
  `Timeline [8 634 66 25] / Graph [74 634 66 25]` and switched to Graph on every
  press, with the tree rows present (8 cells). The same held after a copy of the
  probe's own ruler seek plus six zoom notches. So the gp11 failure is a transient of
  that run (a modal window or a lost pointer grab around the closed file dialog), not
  a page-switch defect; the probe stays red and its navigation should be re-tried
  rather than trusted as a finding. The parity claim itself is gated by
  `graph_panel_pixels`/`graph_drag`.
  Narrowed: the row's **child controls ARE still exposed** (the "Hide sample" buttons
  and the matte labels) while the row ROOT — the factory's Cell — is not, and the
  factory keeps working for static QML fields (`Position X`, 24 spin buttons), so the
  QML accessibility projection is not dead. A wheel over the list, an expander click,
  and a `QAccessible::ObjectShow` posted on the scene root after the reset (tried, then
  reverted) all fail to restore the rows.
  **FIXED for the tree rows**: `TreeRow.qml` now declares `Accessible.role:
  Accessible.Cell`. The factory alone does not put an item in Qt's accessibility WALK -
  the walk includes an item only when the item itself is accessible - so after the
  delegates were rebuilt the row roots were skipped while their child controls stayed.
  With the role declared, `table cell` nodes survive File > New project (measured:
  0 -> 8 on the same flow) and `tests/object_tree_panel` is green.
  **STILL OPEN for other QML panels**: the dock header's page tabs vanish from the bus
  after a tab press in the same run (`Timeline [none]`, `Graph [none]` right after the
  Graph press that had just measured both). Same class, different items; the
  reproduction is to switch the Animation dock's Timeline/Graph tab and dump.
- `probe_graph_ink` is **green (45 checks)**. Five stale premises were fixed: the
  row-menu popup matcher (a menu near the screen bottom flips ABOVE the click), the
  numerus summary/button regex (`N channels shown` vs literal `channel(s)`), the knob
  names (**`Position key` / `Rotation key`**, not `Move`/`Rotate`), the marker hue
  source (a key dot is the channel hue at FULL strength, a curve is 0.45 over the
  floor - the curve-filtered list could never contain a dot; it scans the plate raw
  hue list), and the tree column/lane top (the old hairline scan measured **13px**, so
  the ruler click went to x=163 inside the tree and every knob key stayed at frame 0 on
  the plot culled left edge). The header's old `Zoom in` button is gone from this
  header, so the last phase turns the shared frame-axis zoom by the wheel over the
  plot (the graph delegates it to the timeline). With the tree width measured from the
  row cells the marker search finds a dot at (454,766) and all hover/zoom claims pass.
- `probe_graph_keys` is **green** (11 checks). Two premises were stale: the row-menu
  popup matcher assumed the menu opens at the click point (near the screen bottom it
  opens ABOVE it, so both layer rows reported "no row menu"), and the panel summary
  regex expected the literal `channel(s) shown` while the panel publishes the Qt
  numerus form `10 channels shown`. The row action itself is also gated by
  `tests/creation_select_keys`.
- `probe_timeline_marquee` **was broken by the apostrophe trap** — "header's" inside
  its single-quoted body ended the body, so nothing after it ran and its geometry file
  was never written; and its fixed 72px tree offset was stale (the row cell measures
  305px). It measures the tree column from the row cells now and is **green** (8
  checks, including a 817px pan).
- `probe_timeline_ink` had the same stale fixed geometry (`+72/+77`); its lanes start
  at the **second** row cell (the first is the document row: 667 vs 689, with the ruler
  band the 22 rows above the lanes, matching the graph panel's [305 667 815 22]). Its
  last two checks compared the selected key's ring against the ACCENT; the ring is the
  key's own channel hue at `kSelectRingAlpha` (217/255) over the lane, measured
  `184 87 103` against hue `251 113 133` on lane `32 30 37`. With the reference
  composited the same way it is **green**.

## Gates run for the visual-selection pass

- Debug suite: **110 targets, 0 failures** (new: `scene_picker`, `camera_pick`; the
  pick blocks in `object_tree_model`; the base-value round trip in `channel_timeline`).
- Release suite: **110 targets, 0 failures**. The Release run caught a real regression
  from the first shape of the serialization fix: `ChannelTrack::isEmpty()` was made
  "base is not the default", but it also drives lanes and `TimeLine::hasChannelKeys`;
  four model tests failed Release-only. The fix keeps `isEmpty()` = "no explicit key"
  and adds `hasAuthoredData()` for the serializer.
- `probe_visual_select`: 8/8 on Debug and (with `AE_APP=…/Release/AnimeEffects`) on
  Release. Pick latency (Debug, `pagedoll.anie`, 1440×900): 90 ms first hit including
  `makeCurrent`, 6–7 ms miss.

## Still to reproduce (next pass)

- **The graph reports (5, 21)**: "sometimes does not update" and the linear
  staircase at close keys. The graph gates pass; a repro needs the concrete zoom
  and key distance, or a scripted edit sequence that shows a stale panel. On 21,
  the value model cannot staircase a Linear segment: its midpoint is exactly the
  average and `buildPolyline` spends the whole budget on the window's visible part
  (`tests/graph_curve` 3 and 7), and the panel's stroke/AA is pixel-gated. The
  honest step shapes in the graph are the channels playback itself step-holds
  (the image offset) and the HSV truncation - a staircase there is the document,
  not a rendering defect. A different shape needs the user's document and zoom.
- **The FFD crash (8)**: no stack survived the report. The live stroke harness is
  now `probe_ffd_stroke.sh` and runs clean; it found and pinned the split-command
  defect (9), not a crash. A crash needs the original stack or its exact sequence.
- **Slider defaults (11)**: the mask Value of 0 (hide) is the one default a
  fresh mask paints with; whether that is "too low" is a product decision about
  painting visibility vs hiding, not a broken control.
- **TimeLineUtil:642 (19) and autosave-on-open (18)**: no stack and no reproduced
  scenario; the exit/teardown crash that could explain them is fixed.
- **Bulk easing of a mixed selection (22)** and the **visual selection** were
  design work, not bug fixes. The easing write is gated (`tests/graph_drag` §19);
  the visual selection is now implemented with the renderer's own geometry —
  `core::ScenePicker` renders each unit alone into a crop (mattes, filters, clip
  groups and mesh/FFD/bone deformation included) and the answer goes through the
  tree's selection. See `docs/design/ui/visual-selection.md`, `tests/scene_picker`,
  `tests/camera_pick`, `tests/object_tree_model` and
  `scripts/gui/probe_visual_select.sh` (live, 8 checks). That fixture also exposed
  a save defect unrelated to the pick: `ChannelTrack::isEmpty()` ignored the base
  value, so an UNKEYED position/scale/opacity was dropped from a saved project
  (fixed; `tests/channel_timeline` [3b]).
