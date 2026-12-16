# Inspector multi-edit: decision and design contract

Status: accepted design contract for implementation. No source changes are made by this
commit. Written against `feat/inspector-multi-edit` at `2cbe1f68` (which includes the
completed local-affine / exact group-transform work).

This is the implementation contract for standard multi-selection editing in the
Properties dock. It is deliberately not "make Position work on two layers first". The
current inspector is a single-target façade over a 3160-line single-target writer; a
multi-target slice bolted onto that shape would create a second set of keying, undo and
notification rules that would immediately drift from the single-target one. The design
below extracts one shared edit engine, makes both single- and multi-target edits go
through it, and covers every property the Properties dock actually exposes.

---

## 0. Decision summary

1. **Every Inspector property gets multi-edit, not a subset.** The covered set is every
   editable control the Properties dock exposes today: blend mode, clipped, Move
   position X/Y, centroid X/Y, path smooth, Rotate, Scale X/Y, Shear, Depth, Opacity,
   Image asset/center X/Y/mesh spacing, Pose/FFD key dots, the filter stack
   (HSV/Blur/Wave add/remove/reorder/enable/params/state keys/masks) and the layer
   matte card (present/paint/key/invert/remove). Visibility, lock, rename, camera,
   audio, bone/pose values and mesh vertices are **not** Inspector rows today and are
   not added here; the engine is structured so adding one is a descriptor/handler, not
   a new multi-edit mechanism.
2. **Selection is every selected node in document order**, not SRT's outermost-root
   dedupe. Inspector edits are node-local authored values (local position, own
   opacity, own filters), so selecting a folder and its child edits both nodes' own
   properties. Hidden/collapsed selected nodes are included; `selectionNodes()` is the
   authority. `representNode()` is never used as the multi-selection target.
3. **Mixed values are explicit.** Every control has a real mixed state: numeric fields
   use the existing `NumberFieldCore::mixed` blank/dash (`—`) with an accessible
   "mixed" description, bools are tri-state (`Qt::PartiallyChecked`), enums and the
   asset field show a muted "Mixed" value, filter summaries name the mixed fields, and
   the key dot gains a fourth **mixed** state. No field shows one target's value as if
   it were the selection's value.
4. **Field edits are absolute and per-component.** A numeric edit sets the edited
   component on every supporting target while preserving each target's own untouched
   siblings (Y when editing X; other Wave channels; other Blur channels). There are no
   relative property operations in the Inspector; relative transforms remain the
   Transform tool's gestures. In a mixed numeric field the scrub anchor is the
   property's canonical default (not another target's value); the first moved sample
   makes the selection uniform.
5. **One gesture = one macro, one aggregate command, one aggregate notification.** The
   edit plan is built for all targets before anything is pushed. Key/state-key
   creations and the value command live inside one `ScopedMacro`; the aggregate value
   command is pushed **last** so `Stack::isModifiable` names it. One aggregate
   `TimeLineEvent` carries every changed node, channel/state target and base target
   (component-aware). No nested macro, no per-target `Notifier`, no per-target undo
   entry.
6. **Per-target model-2 keying is preserved and unified.** Each target independently
   picks base value, existing key at the playhead, or a newly created key, using its
   own timeline's animated state and the shared auto-key flag. Existing keys are edited
   in place with identity/easing/linked/proportional state preserved; missing sibling
   keys are created only under the property's group/link rule, seeded from **that
   target's** played value. Centroid keys are never created by a position edit.
   Proportional followers are reflowed through `ctrl::proportional::ValueReflow`.
7. **State fields have one placement rule across all properties.** Move smooth, HSV
   absolute, Blur directional and Wave shape use per-target `StatePlacement`: write the
   state key at the playhead when the state track already carries keys, otherwise the
   base state. This fixes the existing shadowing bug where Move smooth and HSV absolute
   always wrote the base state.
8. **Multi-edit is a shared engine, not a second code path.** New widget-free
   `ctrl::prop` edit planner/command/session handles all writes; `InspectorRowModel`,
   `FilterStackModel` and the legacy `KeyAccessor` become adapters over it.
   `KeyAccessor` keeps its single-target API as a compatibility wrapper so existing
   callers/tests keep one implementation, not a parallel semantics.
9. **Honest scope and ignored targets.** A row is shown if at least one selected node
   supports it (`supported > 0`) and disabled during playback. Nodes lacking a
   property (a folder for Image, a tokenless Pose, a meshless FFD, a node with no image
   payload) are ignored for that row and counted in a visible/accessible
   `scopeNote` ("Applies to 2 of 3 selected layers"). An edit never partially fails:
   plans validate before pushing, and if nothing changes no command/event is emitted.
10. **Live preview is cancellable and pinned.** A field gesture pins the target set,
    the project frame, the auto-key flag and per-target key destinations at its first
    step. Later steps only rewrite values on that same command. Selection change,
    frame change, playback or tree restructure closes the session and rejects stale
    QML events by epoch; undo/redo aborts it. Escape restores the press snapshot and
    removes the preview command from the stack (typed edits already cancel before any
    write; scrub cancel uses a small `Stack` discard API).
11. **Filters are union/scope, not representative-copy.** The stack shows the union of
    filter types; parameter edits apply only to targets that already have that filter,
    "Add filter" adds it to every selected target missing it, "Remove filter" removes
    it wherever present, and reordering is enabled only when every selected target has
    the identical filter-type sequence (otherwise the union is shown in canonical
    `Blur, HSV, Wave` order and drag/reorder is disabled). Painting a layer or filter
    mask is disabled whenever more than one node is selected, because the Mask tool
    itself is single-target today.
12. **Batch attribute notifications for blend/clipped.** Renderer attributes currently
    notify one node at a time (`onNodeAttributeModified(ObjectNode&, bool)`). A new
    batched attribute signal lets one multi-edit produce one notification and one
    visual refresh, not N.
13. **No property clipboard.** Inspector has no copy/paste of property values today;
    timeline key clipboard is separate and unchanged. Not adding a half-specified
    property clipboard to this slice.
14. **Every row class has a registered headless gate, plus a panel QML gate.** New Qt
    Test binaries in the `headless` class, no fixed sleeps, red-before, with explicit
    assertions for mixed display, target scope, key state, one-event/one-undo counts,
    cancel/preview, undo/redo and single-target regression. The old "Multiple layers
    selected" neutral notice is removed and its test expectations replaced.

---

## 1. What the tree actually does today (verified)

### 1.1 The inspector is single-target by construction

- `ObjectTreeModel::selectionNodes()` returns the whole selection in document order,
  including nodes inside collapsed folders (`src/gui/qml/ObjectTreeModel.cpp:859-880`);
  `representNode()` returns non-null only for exactly one selected row **on screen**
  (`ObjectTreeModel.cpp:882-888`), so it is null for a multi-selection and for a
  single selection hidden in a collapsed folder.
- `MainWindow` gives the tree's representative to `PropertyWidget`
  (`MainWindow.cpp:564`) and separately passes only
  `selectionNodes().size() > 1` to `setMultipleSelection`
  (`MainWindow.cpp:565-567`, also in `onRowsUpdated` at `551-559`).
  `PropertyWidget::onSelectionChanged` calls `mModel->setTarget(aRepresentNode)`
  (`PropertyWidget.cpp:158`); that representative is null on every multi-selection.
- `InspectorViewModel` holds one `core::ObjectNode* mTarget`, one
  `gui::prop::KeyAccessor` and one `FilterStackModel`; `setTarget` forwards to both
  (`src/gui/qml/InspectorViewModel.cpp:203-212`). `setMultipleSelection` only sets a
  flag and emits `changed()` (`InspectorViewModel.cpp:214-219`); `PropertiesPanel.qml`
  hides the whole content when it is set and shows "Multiple layers selected"
  (`src/gui/qml/PropertiesPanel.qml:33-39,59`).
- `InspectorViewModel` mask actions, blend/clipped, asset browse and mesh preview all
  read/write `mTarget` directly (`InspectorViewModel.cpp:236-371,483-526`).
  `FilterStackModel` stores a single `mTarget` and rebuilds rows from that one
  timeline (`src/gui/qml/FilterStackModel.cpp:391-412,573-686`).

### 1.2 The single-target writer is not uniform

`gui::prop::KeyAccessor` (`src/gui/prop/prop_KeyAccessor.cpp`, 3160 lines) is a
per-property collection of hand-written branches, not a generic property engine:

- Storage is more uniform than the code suggests. `TimeLine::storageModel` makes
  Move, Rotate, Scale, Shear, Depth, Opacity, HSV, Blur and Wave `ChannelTracks`
  unconditionally (`src/core/TimeLine.h:45-56`), and all loaded legacy maps are
  migrated to tracks (`TimeLine::migrateLegacyKeyMapsToTracks`). Image has a
  `PropertyTrack` with two Step offset channels plus a `StateTrack` payload although
  `usesChannelTracks(Image)` is false (`TimeLine.cpp:98-108,196-204`, `ChannelSpec.cpp`
  Image branch). Only Pose/FFD/Mask remain structural key maps in the Inspector.
  Therefore the legacy bundle branches in `KeyAccessor` for Move/Rotate/Scale/Depth/
  Opacity/HSV/Blur/Wave are unreachable after load; they must not be copied into the
  multi-target path.
- Writers duplicate the same shape per property: static branch, keyed branch, channel
  group/link decision, `ensureChannelKey`, a `ScopedMacro`, a `Notifier`, and one or
  more `cmnd::Assign`s (`KeyAccessor.cpp:996-2125,2487-3049`). Every setter starts its
  own macro and emits its own event. Some helpers (`assignBlend`/`setClipped` in
  `InspectorViewModel.cpp:494-524`, `TimeLineUtil::addMask/removeMask/invertMask/
  toggleMaskKey/addFilter/removeFilter/moveFilter/setFilterEnabled/clearFilterMask` in
  `src/ctrl/TimeLineUtil.cpp:1287-1579`) also own a macro and notifier.
- **`cmnd::ScopedMacro` cannot nest**: `Stack::beginMacro` asserts `!mMacro`
  (`src/cmnd/Stack.cpp:23-26`). Wrapping N calls to an existing setter in an outer
  `ScopedMacro` aborts in Debug. This alone rules out "extend the model with a target
  list and loop over `KeyAccessor` setters".
- The live-preview path is single-property single-target: `RewriteAnnounce` holds one
  command pointer and one event (`src/ctrl/TimeLineUtil.h:202-289`);
  `KeyAccessor` holds one `mLiveType`/`mLiveChannels`/`mLiveLast`
  (`prop_KeyAccessor.h:190-210`), and `setTarget` calls `endLivePreview()`
  (`prop_KeyAccessor.cpp:576-579`). `previewChannelValues` freezes the destination
  (base/key/create) for one timeline (`prop_KeyAccessor.cpp:738-879`).
- `ensureChannelKey` creates a missing key and seeds from that one timeline's played
  value (`prop_KeyAccessor.cpp:92-119`); `createChannelPusher` overwrites an occupied
  frame (`TimeLine.cpp:1220-1241`), so callers must never call it when a key exists.
  `removeKey` removes every existing channel key of the type at the frame
  (`prop_KeyAccessor.cpp:2127-2180`). `knockNewMove` creates all four Move channels and
  refuses if any of the four exists (`prop_KeyAccessor.cpp:2236-2289`); `knockNewHSV`,
  `knockNewBlur`, `knockNewWave` probe channel 0 only. Property dot key state in
  `InspectorRowModel::refresh` probes channel 0 only and ignores state keys
  (`InspectorRowModel.cpp:216-235`), while `FilterRowModel` probes all channels plus
  the state track (`FilterStackModel.cpp:68-100`). Those inconsistencies must be
  unified, not replicated.
- State writes are inconsistent: Blur directional and Wave shape use `StatePlacement`
  (`prop_KeyAccessor.cpp:370-460,652-737,2725-2783`), while Move smooth
  (`assignMoveSpline`, `prop_KeyAccessor.cpp:1136-1186`) and HSV absolute
  (`assignHSV("abs")`, `prop_KeyAccessor.cpp:1885-1925`) always write the base state.
  A migrated document with a state key at the playhead shadows that base write: the
  field moves in the panel and the document/sample does not change. The new engine
  applies `StatePlacement` to all four state families.
- **Proportional keys are not reflowed on channel edits.** `KeyAccessor`'s channel key
  writes use plain `cmnd::Assign<float>(&key->valueRef(), ...)` (e.g.
  `assignMovePosition`, `prop_KeyAccessor.cpp:1285-1390`), whereas proportional reflow
  exists and is used by `GraphEditor` and by legacy bundle writes in
  `TimeLineUtil::ReflowValuesCommand` (`TimeLineUtil.cpp:81-100,654,727`). Editing a
  boundary channel key from the inspector therefore leaves proportional followers on
  their old values. The batch command must capture/apply/restore
  `ctrl::proportional::ValueReflow` per (timeline, property) alongside the value edits.
- The image offset is a two-store field (channel tracks plus base/animation Image state
  payload mirror) with `previewImageOffset` and `assignImageKeyOffset`; mesh spacing
  rebuilds the grid mesh and is intentionally not live-previewed
  (`prop_KeyAccessor.h:120-140,167-169`; `PropertiesPanel.qml` mesh field comment).
  Image resource/cell-size edits push `ImageKeyUpdater`/`FFDKeyUpdater` commands
  (`TimeLineUtil.cpp:867-1009`), each with its own `ResourceUpdatingWorkspace` (whose
  `exec()` resets its own copy; a per-target workspace is required).

### 1.3 Command, event and listener facts

- `TimeLineEvent` has one event `Type` plus `targets()` and `baseValueTargets()`
  (`src/core/TimeLineEvent.h:43-59`). `TimeKeyBlender::clearCaches` walks both lists
  (`TimeKeyBlender.cpp:325-352`); `ObjectTreeModel` rebuilds its rows once on
  `Type_PushKey`/`Type_RemoveKey` and invalidates matte on Mask change
  (`ObjectTreeModel.cpp:161-176`); `PropertyWidget::onKeyUpdated` refreshes the model
  on every event and special-cases Mask (`PropertyWidget.cpp:167-181`).
- `Stack::mModifiable` names the last command pushed (`Stack.cpp:50-56,163-167`);
  `RewriteAnnounce` relies on this. A macro is one undo step and one stack slot;
  `Stack` has limit 64 top-level entries, not per subcommand.
- `RewriteAnnounce::appendUniqueTarget` deduplicates by node/type/frame and ignores
  `component` (`TimeLineUtil.h:266-274`). For multi-component properties this drops
  component targets from the event; timeline/graph listeners read
  `target.pos.component()` (e.g. `TimeLineEditor.cpp:1220-1228`,
  `TimeLineEditorWidget.cpp:1587,1765`). The aggregate announcer must dedupe by
  `(node, type, frame, component)` for keyed targets and `(node, type)` for base
  targets.
- `ObjectNodeAttrNotifier` (`InspectorViewModel.cpp:36-50`) uses
  `onNodeAttributeModified(ObjectNode&, bool)`, which has no multi-node form. Its only
  listeners are `ObjectTreeModel::refreshRowOf` (`ObjectTreeModel.cpp:142-144`) and
  `PropertyWidget::onAttributeUpdated` (`PropertyWidget.cpp:162-165`); a multi edit
  would otherwise refresh every row and request N visual updates.
- `PropertyWidget` connects its project slots (`PropertyWidget.cpp:136-144`) and listens
  to `onTreeRestructured -> updateAllProperties -> refresh()` without clearing target
  pointers first. Object node pointers are life-linked (`ObjectNode.h:47-49` exposes
  `pointee()`).
- The synchronous reentrancy hazard already fixed in SRT/FFD applies to Inspector: a
  `Type_PushKey` from the first auto-keyed preview step rebuilds `ObjectTreeModel`
  rows (`ObjectTreeModel.cpp:161-168`), which emits `rowsUpdated`; MainWindow
  re-announces the selection (`MainWindow.cpp:551-559`), and
  `PropertyWidget::onSelectionChanged -> setTarget` would call `endLivePreview()` and
  destroy the in-flight gesture. The SRT/FFD guards are
  `SRTEditor::setSelection` (`SRTEditor.cpp:318-325`) and
  `FFDEditor::setSelection`/`updateEvent` (`FFDEditor.cpp:181-215,250-275`, same
  selection no-op, `EventType_Tree` drops raw roots before dereferencing). Inspector
  needs the same no-op guard, using resolved target pointers, plus life-linked target
  storage for tree restructures.

### 1.4 Reusable multi-target precedents

- **SRT group affine** (`src/ctrl/srt/srt_GroupTransformGesture.*`,
  `srt_AffineGesture.*`, `srt_ValueCommands.h`, `srt_GroupTransformMode.cpp`) is the
  reference for the transaction shape: pinned frame at press, per-target press
  snapshot/slots frozen, key creation only for missing keys with link policy,
  singular/unsupported targets skipped with one warning, one `ScopedMacro`, one
  aggregate `AffineChannelsCommand` pushed last, `modifyValues` rewritten per sample,
  one `TimeLineEvent` per sample carrying every target, abort when
  `!stack.isModifiable(mCommand)`. The affine solver itself is *not* needed: Inspector
  fields edit local authored values, not world-space group transforms.
- **FFD** (`FFDEditor::setSelection`, `ffd::targetRoots`, `ffd_DragMode.cpp`) is the
  reference for selection-root resolution, no-op same-selection guard, and tree-event
  safety. FFD's subtree semantics are wrong for Inspector (do not copy
  `ffd::targetNodes` or ancestor dedupe).
- **Pose `SkeletonPoseCommand`** (`pose_SkeletonCommand.h:21-154`) is the reference for
  an edit record that captures `hadKey`/previous value/easing/base/key-creation and
  removes only keys it created on undo. The batch command below is the channel/state
  analogue plus `ValueReflow`.

### 1.5 QML and test state

- `InspectorNumberField` wraps `Anie.UI.NumberField`; the kit core already supports
  `mixed`, `displayText/valueText = "—"`, `textForEditing = ""` and exposes
  `mixed`/`editStarted`/`editFinished` (`~/dev/anie-ui/src/numberfieldcore.cpp:217-230,
  348-363`; `NumberField.qml` properties), but `InspectorNumberField.qml` does not
  expose `mixed` or edit-session signals today.
- `Anie.CheckBox` is `T.CheckBox` and supports `tristate`/`Qt.PartiallyChecked`
  (`~/dev/anie-ui/qml/Anie/UI/Controls/CheckBox.qml`), but the Inspector binds only
  `checked`. `AeComboBox.qml` has no mixed state (an out-of-range `index` renders
  empty, but no accessible mixed label). `InspectorAssetField.qml` has no mixed state.
  `InspectorKeyDot.qml` paints only `static`, `animated`, `keyed`.
- Existing tests are single-target sequential scenes: `tests/inspector_view_model.cpp`
  (includes assertions at `180-197` that multi-selection is hidden/stale-free),
  `tests/inspector_live_scrub.cpp` (13 single-target preview cases),
  `tests/key_accessor_model2.cpp`, `tests/filter_stack_model.cpp`,
  `tests/filter_card_geometry.cpp`, `tests/inspector_scrub_preview.cpp`,
  `tests/inspector_mask_card.cpp`, `tests/transform_affine.cpp` (shear inspector).
  `tests/CMakeLists.txt` compiles `InspectorViewModel.cpp`, `InspectorRowModel.cpp`,
  `FilterStackModel.cpp` into several test targets explicitly (e.g. lines 1650-1655,
  2011-2013, 2135-2137, 2160-2162, 2524-2527, 2551-2554, 2579-2582); new engine
  sources must be added to those lists or factored into a shared test object target.

---

## 2. Scope and target selection

### 2.1 Property coverage (the honest "all properties")

Every row/control currently in `PropertiesPanel.qml` is in scope:

| Inspector control | Storage (verified) | Supporting targets | Multi-edit contract |
|---|---|---|---|
| Blend mode | `Renderer::blendMode/setBlendMode` (`Renderer.h`, `FolderNode.h:35-37`, `LayerNode.h:60-63`) | nodes with `renderer() && renderer()->hasBlendMode()` | union options same; mixed shows "Mixed"; set applies to all supporting nodes; batch attribute signal |
| Clipped | `Renderer::isClipped/setClipped` | nodes with `renderer()` | tri-state mixed; set applies all supporting; batch attribute signal |
| Move Position X/Y | `Move` channels 0/1 (ChannelTracks) | all timeline nodes | mixed per component; set only edited component per target, preserving each target's other component |
| Move Centroid X/Y | `Move` channels 2/3 | all timeline nodes | same; independent from position (centroid edit never writes position and vice versa) |
| Path smooth | `PropertyTrack(Move).state` `MoveStateKey` | all timeline nodes | tri-state; unified state placement (base or playhead key per target) |
| Rotate | `Rotate` channel 0 (radians stored, degrees displayed) | all timeline nodes | mixed; canonical radians; set all supporting |
| Scale X/Y | `Scale` channels 0/1 | all timeline nodes | mixed per component; preserves other axis per target |
| Shear | `Shear` channel 0 | all timeline nodes | mixed; set all supporting |
| Depth | `Depth` channel 0 | all timeline nodes | mixed; set all supporting |
| Opacity | `Opacity` channel 0 | all timeline nodes | mixed; clamp 0..1; set all supporting |
| Image asset | `ImageKey` / Image state payload (`TimeLine.cpp:98-108`, `ImageKeyUpdater`) | nodes with image payload (see §2.3); folders ignored | mixed asset name shows "Mixed"; one chooser then per-target resource updater in one macro |
| Image center X/Y | `Image` channels 0/1 Step offset + Image payload mirror | same image-payload targets | mixed per component; per target offset preserved; updates channels and payload mirror per target |
| Mesh spacing | Image state payload `gridMesh().cellSize()` via `ImageKeyUpdater::createGridMeshUpdater` | same image-payload targets | mixed; absolute clamp; commit-on-release only (no live preview, existing cost doc); per-target grid/weights remap in one macro |
| Pose key dot | `Pose` structural key (`knockNewPose` needs current bone area key) | nodes whose `current().bone().areaKey()` exists or that have a Pose key at frame | aggregate keyed/mixed state; add only where parent bone key exists; scope note for ignored |
| FFD key dot | `FFD` structural key | nodes with `hasAnyMesh()` or FFD key at frame | aggregate keyed/mixed; add/remove across capable targets |
| Filters stack (HSV/Blur/Wave) | `PropertyTrack` channels + `StateTrack` (HSV abs, Blur directional, Wave shape) + `TimeLine::mFilters` order/enabled + `FilterMask` fields | all timeline nodes | union rows, per-filter supporting scope; details §3.6 |
| Layer mask card | `MaskKey` base/key data (`TimeLineUtil` add/remove/invert/toggle; `FilterMask` is separate) | all timeline nodes; add requires non-empty content rect | mixed presence/key state; add skips empty rect targets; paint disabled multi; details §3.7 |

Explicitly **out of scope because they are not Inspector rows in this tree**: layer
visibility (tree eye), layer lock/rename (tree), camera, audio tracks, bone rest
transform/skeleton/IK/presets, pose values, FFD/mesh vertex coordinates, timeline
key clipboard/selection operations, export settings. This is still "all properties":
a coverage guard test enumerates `InspectorRowModel::Kind` plus every filter type and
asserts each is routed through a multi-target handler and a scope/reader; adding a new
Inspector row without a handler fails the guard.

### 2.2 Target selection semantics

```
resolveInspectorTargets(represent, selection):
  pool = selection.isEmpty() ? ({represent} if represent else {}) : selection
  out  = unique nodes in input order where node && node->timeLine()
  // selectionNodes() already returns document order (ObjectTreeModel.cpp:859-880)
  // no ancestor/descendant dedupe: folder and selected child are distinct owners
```

- **No ancestor dedupe** deliberately differs from `srt::targetRoots`
  (`src/ctrl/srt/srt_TargetRoots.cpp`). SRT edits world/hierarchy transforms where
  transforming an ancestor and descendant twice would double-apply. Inspector edits
  node-local authored values; if a folder and its child are both selected, setting
  opacity to 50% on both is what "multi-edit opacity" means; setting local X on both
  sets each node's local X (the child's world position is the folder's composition of
  both local values). Document this in UI copy/tests so it is not mistaken for the
  Transform tool's group semantics.
- **Collapsed/hidden selections are included.** `selectionNodes()` includes selected
  nodes inside collapsed folders; therefore a single selected node in a collapsed
  folder keeps its Inspector fields (the current representative path loses it) and a
  multi-selection spanning expanded/collapsed rows is the same target set.
- **Hidden layers** are included for property editing (visibility is not an Inspector
  row); painting actions are separately disabled by multi-selection/tool capability.
- **Top/document node** if present in `selectionNodes()` is treated like any node with
  a timeline (same eligibility as the current `hasTarget` rule); rows that do not
  support it (Image, Pose, FFD) exclude it via `supports()`.
- **Empty selection** clears targets and shows the normal empty state; it is not an
  error. Zero supporting targets for a row hides that row (a disabled dead control is
  not useful); a row with some ignored targets stays enabled for supporting targets
  and carries `scopeNote`.
- **`representNode()` is never the multi target.** MainWindow routes the whole
  selection to `PropertyWidget::setSelection(represent, selectionNodes())` on both
  `selectionChanged` and `rowsUpdated`; `setTarget/node` remains a compatibility
  wrapper for single-target tests/callers.
- **Same-selection no-op guard.** `setSelection` compares the resolved live node
  pointer vector with the current one. If unchanged it returns without ending an
  active preview or rebuilding rows. This is what lets a `Type_PushKey` tree rebuild
  re-announce the same multi-selection without destroying the in-flight gesture
  (SRT/FFD precedent, §1.3).
- **Safe lifetimes.** Each target is stored through `util::LinkPointer<core::ObjectNode>`
  (or `LifeLink::Pointee`) so a deleted node resolves null; tree restructure also
  explicitly invalidates the session/target set before reading rows, and MainWindow's
  post-tree re-announcement rebuilds it from surviving nodes.

### 2.3 Capability, ignored targets and disabled rows

Each property handler exposes `supports(node)` and reads/writes only supporting
targets:

- Transform/Move/Rotate/Scale/Shear/Depth/Opacity: every node with `timeLine()`.
- Blend: renderer with `hasBlendMode()`; Clipped: any renderer (folder/layer).
- Image: row is visible for targets with `hasAnyImage()` or an image key at the frame
  (matching the current single rule), but **edit support** is `baseValue(Image) ||
  timeKey(Image, frame)` because `assignKeyBy` requires the payload key
  (`TimeLineUtil.cpp:713-723`) and `LayerNode::hasAnyImage()` is unconditionally true
  even on a bare layer (`LayerNode.h:47-48`). A bare layer with no base ImageKey is
  ignored for Image edits with a scope note rather than asserting/crashing. Tests pin
  this.
- Pose: `line->current().bone().areaKey() != nullptr || hasTimeKey(Pose, frame)`; add
  key additionally requires the parent bone key (`knockNewPose` asserts it currently,
  `prop_KeyAccessor.cpp:3126-3140`).
- FFD: `target->hasAnyMesh() || hasTimeKey(FFD, frame)`.
- Filters: all timeline nodes; per-filter support is `line->hasFilter(type)` for
  parameter/enable/remove/key actions; Add filter supports every timeline node.
- Mask: all timeline nodes; Add additionally requires a non-empty content rect
  (`maskContentRect`, `TimeLineUtil.cpp:1187-1197`).

Row state contract:

- `visible = supportedCount > 0`.
- `enabled = visible && !playbackActive` (playback disables all editing as today).
- `scopeNote`: non-empty when `supportedCount < targetCount` or an action skipped some
  targets, e.g. "Applies to 2 of 3 selected layers" / "1 of 3 layers has this filter".
  It is rendered visibly in the row's label area (small muted count/text), exposed as
  the accessible description, and tested. It is not hover-only honesty.
- An edit plan is built and validated for all targets **before** pushing anything. A
  target that cannot supply a track/key/payload is excluded at build time; if the
  final plan has zero edits, no macro, no command and no event are emitted. There is
  no partial execution after a command has been pushed.
- Values that already equal the canonical target value are skipped in the command
  (they are not divergence: every supporting target ends at the requested value).
  Mixed remains only if the user has not edited that field.

---

## 3. UX semantics

### 3.1 Mixed display and equality

- Mixed is computed over the supporting targets only, comparing canonical stored
  values (after property clamp/quantize/integral rounding, radians for rotation,
  exact float/field equality for state and data). It is not an epsilon over displayed
  decimals: two values that display the same but differ in storage are mixed.
- **Numeric:** `InspectorNumberField` exposes `mixed` to `Anie.NumberField`; the kit
  displays `—` and editing starts blank. The field's accessible `description` appends
  "Multiple values (mixed)" and the screen reader value is `—` (kit behaviour). The
  row's `value` for a mixed field is its canonical default anchor (Move/centroid/
  rotate/shear/depth/image center = 0, scale = 1, opacity = 1, cell size = default)
  solely so a scrub has a deterministic anchor; the display never shows that anchor
  while `mixed` is true.
- **Bool:** tri-state `Anie.CheckBox` with `tristate: true` and
  `checkState: mixed ? Qt.PartiallyChecked : (checked ? Qt.Checked : Qt.Unchecked)`.
  Clicking a mixed box sets it checked (`true`) on all supporting targets; clicking a
  uniform box toggles it. State-track bools use the same control. Mixed is drawn as
  partially checked (the kit's accessibility marker reports `checkStateMixed`).
- **Enum (blend mode):** `AeComboBox` gains `mixed`; `index = -1`, text/accessible
  value is "Mixed" (muted) instead of an arbitrary mode. Choosing a row applies that
  mode to all supporting targets.
- **Asset/text:** `InspectorAssetField` gains `mixed`; empty/mixed displays "Mixed"
  (not "None"); opening the chooser applies the chosen resource to all supporting
  targets. No free-form string editorial fields exist in Inspector today.
- **Vector values:** every vector in Inspector is split into scalar component fields
  (Position X/Y, Centroid X/Y, Scale X/Y, Image center X/Y, filter channel fields);
  mixed is per component and setting one component preserves each target's other
  component. There is no combined vector text control.
- **Color values:** none exist in the Inspector today (HSV is three integral scalar
  channels, not a colour picker). If a colour field is added later its descriptor
  provides canonical RGBA equality and the same mixed placeholder contract.
- **Filter summary/card:** the header summary is aggregated per field and prints
  "Mixed" for any differing segment; every numeric/checkbox field inside the card
  carries its own mixed flag. A filter present on only some targets lists the
  supporting count in its scope note.
- **Key dot:** per-target key state is computed with one unified rule (see §3.3).
  Aggregating across supporting targets yields `static`, `animated`, `keyed`, or a
  new fourth **`mixed`** state. `InspectorKeyDot` draws mixed as a distinct glyph
  (ring with a smaller centred dot; visually distinguishable from hollow, half-filled
  and filled), with accessible description naming the counts (e.g. "Mixed key state:
  2 keyed, 1 animated, 1 static"). The row exposes `keyStateCounts` for the tooltip
  and tests.
- **Scope note:** visible/accessible as §2.3; rows with hidden capability remain
  hidden if `supportedCount == 0`.

### 3.2 Edit semantics: absolute, per-component, canonical

- Inspector fields are **absolute assignments**. Typing `10` in Position X sets every
  supporting target's local Position X to canonical `10` while preserving each
  target's own Y. Scale X preserves each Y; Image center X preserves each Y; Blur X
  preserves each target's Y/angle; Wave channel preserves the other four channels;
  HSV component preserves the other components; editing a state field updates only
  that field of each target's state (never overwrites another target's timeOffset or
  other shape fields with a copied aggregate struct).
- Composite fields keep their documented composite meaning: Blur Amount sets
  `X = Y = amount, angle = 0` on every supporting target (`assignBlur` contract);
  Wave shape writes only the edited shape field per target (ripple sets deform;
  speed sets speed; etc.).
- **No relative property operation.** Relative transforms (group move/rotate/scale,
  Alt pivot) remain the Transform tool's job. The Inspector does not compute world
  deltas or deltas per target. This is a deliberate scope boundary.
- **Mixed numeric scrub:** because the field's value binding is the canonical default
  anchor while mixed, scrubbing starts from that anchor (the kit's normal scrub law)
  and the first moved sample writes that absolute value to all supporting targets
  (becoming uniform). Uniform fields scrub from their displayed value as today. This
  avoids silently anchoring to the first selected target while keeping the existing
  kit's scrub math untouched. (If a future product decision wants mixed scrub to be
  relative per target, it is a separate gesture design requiring per-target deltas in
  the command; not part of this contract.)
- **Canonicalization:** every value passes through the property's canonicalizer before
  comparison/push: per-channel `track->clamp(track->quantize(value))` matching existing
  writers; opacity clamped 0..1; rotation degrees→radians; HSV integral rounding;
  image cell size `Constant::imageCellSizeMin/Max` clamp; Wave/Blur key clamps via
  setters/track; asset/resource handles validated; NaN/Inf rejected (no write).
  Identical canonical input produces no command and no event (mixed field commit that
  already equals uniform is a no-op).

### 3.3 Keyframes, key creation and key ownership

**Per-target model 2 (unchanged semantics, applied per target):**

For a value-channel edit of property P at pinned project frame F on one target T:

1. Determine `animated(T)` for the property's group according to existing probes
   (Move position group channels 0/1, centroid group 2/3; Scale 0/1; HSV 0..2; Blur
   0..2; Wave 0..4; single-channel properties channel 0; Image state keys or offset
   channel keys + `autoKey` for the offset, matching existing code).
2. If `!animated(T) && !autoKey`: write T's base value(s) (for the edited
   component(s); preserve unrelated channels).
3. Else: target is keyed. At frame F:
   - If a key exists for each written channel: edit its value in place; preserve key
     object/id, easing, linked bit, proportional state, frame.
   - If the frame is linked per `TimeLine::frameEditIsLinked(P, F)` (or the property
     has no split frames yet), materialize missing channels of the property's
     **creation group** at F with that target's own played value at F and
     `linked=true`/default easing; edit the written channels. Creation groups match
     current `liveGroupComponents` (`prop_KeyAccessor.cpp:182-205`): Move {0,1} or
     {2,3} separately, Scale {0,1}, HSV/Blur {0,1,2}, Wave {0..4}, single channel
     otherwise. Position never creates centroid keys; centroid never creates position
     keys.
   - If the frame is split/unlinked: only the written channel's key is created/edited;
     siblings are untouched.
   - A channel not written by the edit is never overwritten; an existing key is never
     replaced by `createChannelPusher` (the planner only creates when `keyAt(F)` is
     null; the batch command's creation commands use `GrabNewObject` + pusher inside
     the one macro).
4. Seed values for newly created channel keys come from that target's own played value
   (`line.current()` at F, or channel base when the property is static) — never from
   the row's cached value or another target.
5. Capture `ValueReflow` for each (timeline, property) before the first write when any
   existing or newly-bound channel key is edited; apply on exec/redo/modify and
   restore on undo so proportional followers reflow exactly. (Fixes the current
   channel-key gap for single-target too.)

**Edits that mix static, animated, existing-key and auto-key targets** are one plan:
target A writes base, target B edits its key at F, target C creates a key at F; one
macro, one aggregate command, one event (Type_PushKey if any key/state key was
created, else Type_ChangeKeyValue; event contains all keyed targets with components
and all base targets). Undo removes only keys created, restores edited key values and
base values, restores reflowed followers and easing/linked state; redo reapplies all.

**State fields** (Move smooth, HSV absolute, Blur directional, Wave speed/crest/dual
angle/dual scale/ripple; Blur/HSV/Wave also have state keys):

- Per target, placement is: if `prop->state().keyCount() > 0` -> a state key at F
  (update existing state key in place preserving its id, or create one at F seeded
  from that target's sampled state at F), else -> base state (replace with new state
  preserving untouched fields). Undo removes created state keys / restores previous
  state; redo reapplies.
- A state field edit changes only that field of each target's state; other fields are
  read from that target's state at its placement.
- State keys are not proportional and have no easing.

**Key indicators and dots (all property types):**

- Define per-target key state from the property's **value** keys and state keys:
  `hasAnyKeys` = any channel key in the property's channels or any state key;
  `hasKeyAtF` = any channel key at F or state key at F. Per target: `static` if
  `!hasAnyKeys`, `keyed` if `hasKeyAtF`, else `animated`. Aggregate across supporting
  targets: all equal -> that state; otherwise `mixed`. For Image the structural Image
  state key is the row dot's key (offset channel keys are per-field channel keys, as
  today, and are included in field key state); Pose/FFD/Mask use their structural map
  keys. This replaces the current channel-0-only probe and makes a centroid-only or
  channel-1-only key visible.
- **Property dot toggle:** compute `valueKeyedAtF` per supporting target (any value
  channel key at F; for Image/Pose/FFD/Mask the structural key at F). If every
  supporting target is `valueKeyedAtF`, remove the value/structural keys at F on all
  supporting targets (state keys are not removed by the dot, matching the existing
  FilterRow contract). Otherwise **add**, materializing missing value keys at F for
  every target that lacks them (seeded from each target's own played value, honoring
  each target's linked/split frame rule; for property dots of Move/Scale/HSV/Blur/Wave
  the whole value-channel group is materialized for a target that is not already
  keyed as a property key, and for a partially keyed target only missing channels are
  added — existing keys are never overwritten). For Pose/FFD/Image/Mask this uses the
  structural key add command, only for capable targets. One undo macro/event.
- **Per-channel field menu** (Move/Scale/Shear/Rotate/Depth/Opacity/Image offset:
  Add/Remove `<Channel> Key`): `channelKeyExists` per target. Action text is "Remove"
  only when all supporting targets have the channel key at F; otherwise "Add" (fills
  missing targets, preserving existing keys). Toggle removes keys from targets that
  have them or adds to those lacking under the same per-target link rule. Menu action
  is disabled/hidden if no supporting target has the channel track.
- **Mixed key click behavior** is the above: clicking a mixed dot adds to targets not
  keyed, leaving already-keyed ones untouched; the resulting aggregate becomes
  keyed (uniform) if all now have a key, otherwise remains mixed/animated as
  appropriate.

**Different timelines/owners:** every target has its own `TimeLine` (folder/layer).
All edits pin the single project playhead F; there is no per-target frame. Owner
timelines' different animation states are handled per target by the probes above.
Bone-rig skeleton channels are not Inspector rows; no cross-rig keying is invented.

### 3.4 Preview, commit, cancel, session lifecycle

Each field edit has one explicit session (`ctrl::prop::PropertyLiveSession`):

- **Begin** (on first scrub movement or typed commit): pin project frame, target
  pointer list, auto-key flag, property descriptor, edited component/field, and build
  the per-target plan (destination base/existing-key/new-key, creation group, seed
  values, previous values/easing/link, state placement, reflow captures). Typed edits
  with no prior preview build and commit in one step with no empty command if
  unchanged.
- **Preview** (scrub pointer steps): mutate the same aggregate command's next values
  (re-clamped/quantized per target), reapply reflow, send exactly one
  `Project::onTimeLineModified` event per changed sample; no-op sample emits nothing.
  First push opens one macro + one notifier; later steps call
  `RewriteAnnounce`-equivalent (or `RewriteAnnounce` fixed to be component-aware) so
  the same command is rewritten and `Stack::isModifiable` remains true. No second undo
  entry is created.
- **Commit** (release/Enter/valid blur): reapply final value through the same command;
  if the gesture never changed anything no command exists; close session; one final
  model refresh. Typed Escape cancels before any write (kit behaviour).
- **Cancel** (Escape during scrub or explicit reject): restore the press snapshot
  (values, created keys removed, state restored, reflow restored) and remove the
  preview command/macro from the undo stack so cancel leaves no history entry. This
  needs a small `cmnd::Stack::discardLastEdit(const Base* aModifiable)` API (verify
  top is the macro containing that modifiable command, undo it, remove/delete it,
  restore `mEditingOrigin`/edit status, clear `mModifiable`), plus one undo-style
  notification so UI/canvas repaint the restored state. Tested at the stack level and
  through the inspector. (Typed Escape already cancels without a write.)
- **Selection change:** commit/close the active session (its command stays one undo
  entry with its last preview value), increment an edit epoch; any later preview or
  commit from the still-held QML field with the stale epoch is rejected until a new
  field gesture begins. The new selection is displayed fresh, never written by the old
  drag.
- **Frame change / playback start / project switch / tree restructure:** close session
  (frame change commits last preview at the pinned frame; playback/project/tree
  restructure cancel/close via discard where safe; stale epochs rejected). The frame
  never moves mid-gesture, and a preview never writes at a different frame.
- **Undo/redo during preview:** if `!stack.isModifiable(command)` the session aborts
  and discards stale field events until the next fresh gesture (do not reopen a fresh
  command invisibly during the same drag). The document is whatever the undo/redo
  produced; the inspector refreshes on the undo event.
- **QML protocol:** `InspectorNumberField` forwards the kit's `editStarted`,
  `editFinished`, `edited` into row `beginFieldEdit(channel)`,
  `previewValue(channel,value)` and `commitFieldEdit(channel,value)`, and a cancel
  path to `cancelFieldEdit(channel)`; a row/column gesture token (epoch + field id)
  rejects stale callbacks. Non-QML one-shot setters (`row->setX`, etc.) remain
  available and internally wrap begin+commit; existing tests continue to call them.
- **Canonicalization/no-op:** applied before every compare/write; no command, macro,
  undo entry or event for unchanged value; mixed field commit that matches all
  supporting values emits nothing.

### 3.5 Undo/redo and notifications

- Every user edit (one-shot field, full scrub gesture, toggle, add/remove filter,
  mask action, asset replacement, cell-size change) is **one top-level undo entry**
  (one `ScopedMacro`) no matter how many targets/channels/keys it touches. The
  aggregate value command is last inside the macro; structural key/image/mask/filter
  commands may precede it inside the same macro (no nested macros). `GrabNewObject` +
  pusher ownership preserves created key objects across undo/redo exactly as existing
  code does.
- **Time-line events:** exactly one `TimeLineEvent` per committed edit and per changed
  preview step. It carries every changed keyed target `(node, type, frame, component)`
  (including each created/edited channel, state targets with
  `TimeKeyPos::kStateComponent`, structural Image/Pose/FFD/Mask targets) and every
  base-value target `(node, type)`. Event type is `Type_PushKey` when any key/state key
  was created by the edit, `Type_RemoveKey` for removals, else
  `Type_ChangeKeyValue`; `Type_FilterStack` for stack-only actions (and existing
  filter-mask clear semantics). Undo and redo replay the same aggregate event once
  through the macro's one `Notifier`; no per-target notifier.
- **Attributes (blend/clipped):** one aggregate command stores `(Renderer*, prev,
  next)` per changed target and one batch attribute notifier emits the new
  `Project::onNodeAttributesModified(QVector<ObjectNode*>, bool)` (old single-node
  signal remains for existing `ObjectNodeUtil::AttributeNotifier` callers).
  `ObjectTreeModel` refreshes all named rows (one model change notification per
  affected row group; no N visual updates), `PropertyWidget` refreshes attributes and
  requests one visual update. Undo/redo emit the same batch once.
- **Own-event suppression:** while a live preview session is active, its own events
  do not cause the full inspector model to re-aggregate all untargeted rows on every
  sample. The session updates its edited row's value/mixed cache directly; the first
  `Type_PushKey` refresh updates key states/rows once; commit/cancel/undo/redo/other
  events do a full refresh. `PropertyWidget::onKeyUpdated` keeps the Mask special-case
  and refreshes once per event.
- **Tree rebuilds:** `Type_PushKey` rebuilds ObjectTreeModel rows once; the resulting
  `rowsUpdated` re-announcement hits `PropertyWidget::setSelection` same-selection
  no-op and does not end the active preview. Only actual selection change invalidates
  the session.

### 3.6 Filter stack multi-edit semantics

- **Rows = union.** A card exists for every filter type present on at least one
  supporting target (`line->hasFilter(type)`); each row carries its `supporting`
  target set and `scopeNote` count ("2 of 3 layers have this filter"). Parameter
  fields read/write only those targets; absent targets are not implicitly given the
  filter.
- **Order.** If every selected target's `line->filters()` type sequence is identical,
  display that order and allow drag/reorder; otherwise display the union in the
  canonical `Blur, HSV, Wave` order (the existing canonical tail order,
  `TimeLine.cpp:555`) and disable drag/reorder with a scope explanation
  (`reorderable=false`). Reorder when enabled applies the same move to every target
  in one macro/event (`Type_FilterStack`).
- **Add filter** (catalog): adds the type to every selected target that lacks it
  (existing entries untouched), one macro, one `Type_FilterStack` event, and opens the
  card. Base defaults follow existing `TimeLineUtil::addFilter` semantics (history
  structural: the stack entries are undoable while base defaults are structural; the
  test pins the exact existing behavior for both single and multi, one undo removes
  all added stack entries). A catalog entry is "already added" only if all supporting
  targets have it; picking it when only some have it adds to the missing ones (not a
  no-op).
- **Remove filter:** removes the filter and its explicit lane keys from every
  selected target where present, one macro/event (`Type_RemoveKey` if keys removed else
  `Type_FilterStack`), preserving other cards. Undo restores entries and keys on all
  targets.
- **Enable eye:** tri-state mixed; toggling applies to every target where the filter
  exists (never auto-adds); one macro/event.
- **Parameters:** each field mixed across supporting targets; edits apply to
  supporting targets only; state fields (HSV abs, Blur directional, Wave shape)
  follow per-target state placement and field-only updates. Key dot/mixed/per-channel
  menu follow §3.3 (FilterRow key dot ink includes state keys; value-key add/remove
  semantics unchanged except multi aggregation and no-clobber fill).
- **Filter masks:** `hasAmountMask`/`hasTimeMask` aggregated with mixed state; Clear
  applies to every supporting target with a non-empty mask in one macro (`Type_
  FilterStack`); Paint is disabled whenever more than one node is selected (the Mask
  tool is single-target and `Driver` routes `ToolType_Mask` through a representative;
  a multi-selection cannot arm it), with an explanatory tooltip and accessible state.
  Existing per-node paint-active indication remains for single selection.
- **Expansion** remains UI state keyed by filter type (existing `mExpanded`), not per
  target; a card opens if it is open in the panel state.

### 3.7 Layer mask card multi-edit semantics

- **Presence:** mixed when some selected targets have a matte and some do not.
  Card is shown when any target supports masking; absent-all shows "Add mask". With
  mixed presence, show the state rows with a mixed-state label/count and offer Add
  (for those lacking) where applicable.
- **Thumbnail:** only when target count == 1; multi-selection shows no single target's
  matte as a stand-in (neutral placeholder/icon with accessible "Multiple masks" or
  hidden thumbnail). The provider returns a transparent 1×1 for no thumbnail; the card
  must not present it as a matte.
- **Actions:**
  - `addMask`: adds to every target lacking a mask that has a valid non-empty
    `maskContentRect`; skips empty-rect targets with scope note; existing masks
    untouched; one macro/event (`Type_PushKey` with Mask base/actual target entries as
    existing add does); if none addable no-op/disabled.
  - `removeMask`: removes from every target that has a mask (all keys + base), one
    macro/event (`Type_RemoveKey`), scope note if some had none.
  - `invertMask`: applies to every target with a present mask where
    `maskKeyForEdit(line, F)` yields valid data (key at F or base; between-key masks
    without base are skipped with scope note); one macro/event (`Type_ChangeKeyValue`),
    each target's own field inverted.
  - `toggleMaskKey`: supporting set = targets that have a mask; aggregate dot state
    (per-target keyed at F or static/animated/mixed); if all supporting have a key at
    F remove from all; otherwise add missing keys at F seeded from each target's own
    current field/base (between-key target with no editable field skipped and noted).
    State/presence mixed dot uses the mixed glyph.
  - `Paint`: disabled when target count > 1 (or when the single target is between
    keys/playback as today), tooltip explains selecting one layer; `maskPaintActive`
    is false for multi. `requestLayerMaskPaint`/filter Paint actions are not
    broadcast to a single tool target.
- **Notifications:** existing Mask special-case in `PropertyWidget::onKeyUpdated`
  refreshes the card once per aggregate event containing Mask targets; matte revision
  bumps once; `onMaskTargetsChanged` fires once.

### 3.8 Image, asset and mesh spacing

- Asset browse: one resource chooser (`requireOneResource`), then a per-target
  `ImageKeyUpdater::createResourceUpdater` (and `FFDKeyUpdater` transition updater
  when that target has FFD keys) inside the same one macro/notifier, using a fresh
  `ResourceUpdatingWorkspace` per target (because each updater resets its own
  workspace copy in `exec()`; sharing one instance across commands is not safe),
  followed by offset/weight remaps already handled inside those commands. Undo/redo
  is value-replayable per target; one event lists all changed targets.
- Image center: per-component edit preserves each target's other component; static
  base writes both the channel base and the Image payload mirror; animated writes key
  at F per channel and payload mirror when a structural Image key exists at F
  (preserving existing `assignImageKeyOffset` dual-store rules, `TimeLineUtil.cpp:
  891-985`), live-previewable per existing cost measurement; preview command batches
  all targets and updates every mirror in undo/redo.
- Mesh spacing: absolute clamp; writes each target's Image state key/base grid via
  `createGridMeshUpdater` + optional FFD updater, one macro/notifier; NOT live-previewed
  (existing 150-670 ms cost measurement), so commit only; mixed display works; mesh
  overlay preview only when a single target is selected.
- Image key dot (`addImageKey`): one resource chooser; creates an Image structural key
  (plus offset channel keys, existing `pushNewImageKey` shape) at F on every supporting
  target with an image payload; mixed key state and undo/redo aggregate; skipping empty
  layers as capability. (If an image key already exists at F on some target, leave it
  untouched; add only missing.)

### 3.9 Blend/clipped and attributes

Covered in §3.5: mixed display, tri-state clipped, absolute set on all supporting
renderers, one undo, one batch attribute notification and one visual refresh. Rows are
hidden if no target has a renderer supporting the attribute; scope note if some
selected nodes are ignored (e.g. a node without renderer).

### 3.10 Not included

No property clipboard, no copy/paste of values, no cross-selection relative offsets,
no new Inspector properties (visibility/camera/audio/bone values), no multi-target
paint tool. These are explicit boundaries, not silent omissions.

---

## 4. Architecture

### 4.1 Options considered

**A. Loop the existing single-target writers over a target list.** Rejected:
`ScopedMacro` cannot nest (`Stack.cpp:23-26`), so N setters create N undo entries
unless every setter is rewritten; each setter emits its own notifier/event; row-held
sibling values come from one target and would overwrite other targets' Y/other
channels; `RewriteAnnounce` supports one command/target set; filter/mask/image helpers
own macros too. Making this work requires rewriting all writers anyway and leaves two
keying/undo paths to drift.

**B. Full declarative property-system rewrite** (one generic descriptor table driving
Inspector, Timeline, Graph, Blender, serialization). Rejected for this slice: the
property metadata is real but rewriting evaluators/serialization/graph/easing/lanes
is a separate multi-week risk unrelated to multi-edit; it would delay the feature and
touch every data path. The key insight from B is adopted partially: one descriptor/
handler per property family feeding a shared transaction engine.

**C (recommended). Shared property edit engine + multi-target adapters.**
Extract the document half of `KeyAccessor` into widget-free `src/ctrl/prop/`
handlers built around a batch command/session; make `InspectorRowModel`,
`FilterStackModel` and `KeyAccessor` thin adapters over it. Single-target becomes a
one-target batch. This is a substantial refactor of the property writer, but it is
bounded to the Inspector's document path, gives one set of keying/undo/event rules,
and is testable headlessly.

### 4.2 Concrete components and data flow

#### 4.2.1 Selection routing

- `gui::PropertyWidget` gains an atomic
  `setSelection(core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection)`
  slot; `onSelectionChanged` remains as a single-target wrapper. MainWindow connects
  both `onSelectionChanged` and `onRowsUpdated` to a lambda calling `setSelection`
  with `objTree.selectionNodes()` (and `findSelectingRepresentNode()`), replacing the
  separate `setMultipleSelection` calls (`MainWindow.cpp:551-567`).
- `InspectorViewModel::setSelection(represent, selection)` resolves targets with
  `resolveInspectorTargets` (§2.2), stores `QVector<TargetRef>` where
  `TargetRef { util::LinkPointer<core::ObjectNode> node; }`, compares resolved live
  pointers for the same-selection no-op guard (before ending a live session), and
  exposes `targetCount`, `selectionSummary`, `multipleSelection` (derived,
  compatibility only), `targets()` for tests. `setTarget` forwards to a one-element
  list. `setMultipleSelection` is removed/deprecated and no longer gates the scene.
- `PropertyWidget::onTreeRestructured` calls `mModel->onTreeRestructured()` (invalidates
  session/target links without dereferencing dead nodes) before refresh; the tree's
  subsequent rowsUpdated re-announcement installs the surviving selection. Link
  pointers make either signal order safe.
- `setMeshPreviewActive`/`setMaskPaintState`/filter paint state handle multi: mesh
  preview only when `targetCount == 1`; paint-active false/disabled when
  `targetCount > 1`; single-target behaviour unchanged.

#### 4.2.2 `ctrl::prop` edit engine (new directory, widget-free)

Proposed files (implementation may split further, names are the contract):

- `PropertyTypes.h`: `PropertyId` (Move, Rotate, Scale, Shear, Depth, Opacity,
  ImageOffset, ImagePayload, Hsv, Blur, Wave, Pose, FFD, Mask, FilterStack, Blend,
  Clipped), `ComponentId`, `StateFieldId` (`MoveSmooth`, `HsvAbsolute`,
  `BlurDirectional`, `WaveSpeed/Crest/DualAngle/DualScale/Ripple/TimeOffset`),
  `PropertyTarget { ObjectNode* node; TimeLine* line; }`,
  `PropertyScope` (supported/ignored counts/scopeNote/metrics), `KeyState`
  (`Static/Animated/Keyed/Mixed` + counts), `CanonicalValue` helpers.
- `PropertyDefinition.h/.cpp`: metadata shared by read and write so they cannot drift:
  - `channels(type)`, `channelSpec`, `creationGroup(type, component)` (the current
    `liveGroupComponents` rule), `animatedProbe(type)` (which channels count as
    "animated" for base-vs-key decision), `canonicalize(type, comp, value)`,
    `display conversion` (rotation degrees↔radians), composite fields (Blur amount).
  - `stateFields(property)` with get/set per state key type (so writing one field
    preserves others and existing state key id), placement rule.
  - capability predicates for Image/Pose/FFD/Mask/renderer.
- `PropertyRead.h/.cpp`: per-target reads matching existing row logic (using
  `TimeLine::current()` for animated values, base otherwise, exact channel key at F
  first), aggregate across targets: `uniform`, `mixed`, canonical anchor default,
  key state counts, per-filter presence/order, mask presence/key state. Row models
  consume these aggregates; they do not each reimplement target loops.
- `PropertyBatch.h/.cpp`:
  - `struct ChannelEdit { ChannelTrack* track; ChannelKey* key; bool keyCreated;
    float previous; float next; bool base; }`
  - `struct StateEdit { PropertyTrack* prop; StatePlacement place; StateKey* key;
    bool keyCreated; StateField values prev/next; ... }`
  - `struct BaseEdit`, `struct PayloadEdit` (Image mirror), optional renderer attr
    edits in separate `AttributeBatchCommand` because different notification signal.
  - `PropertyBatchCommand : cmnd::Stable`: owns all edits; `modifyValues(...)`
    rewrites live-preview values; `exec/redo/undo` write/restore base values, existing
    and created key values (created keys inserted/removed by pushed pusher commands
    ordered before the command, or direct ownership—chosen implementation must
    preserve `GrabNewObject`/`createChannelPusher` lifetime semantics), state fields,
    payload mirrors, and `ValueReflow` apply/restore per (timeline, property).
  - `PropertyBatchBuilder`: pure plan builder over `(Project&, targets, pinnedFrame,
    autoKey, field values)`; creates the plan + event template + per-target
    scope/ignored result + command description; validates all edits before push;
    builds `KeyState` and destination choices from each target's own timeline.
  - `PropertyLiveSession`: owns pinned frame/targets/epoch/active plan/command and
    `begin/preview/commit/cancel`; uses one `ScopedMacro` + one `Notifier` on first
    change; later steps rewrite the command (through
    `RewriteAnnounce`-equivalent with component-aware dedupe) and emit one event;
    `cancel()` uses `Stack::discardLastEdit`.
  - `buildEvent(...)`: pushes every distinct keyed `(node,type,frame,component)` and
    every distinct base `(node,type)`, sets `Type_PushKey` if any created.
  - `StructuralKeyBatch`: Pose/FFD/Image/Pose key add/remove and key dot toggles
    using extracted `TimeLineUtil` command builders (no internal macros) inside the
    shared macro/notifier; Mask uses extracted mask builders; Image asset/cell uses
    extracted updater builders with per-target workspaces; all caps/scope rules from
    `PropertyDefinition`.
  - `FilterBatch` / `MaskBatch`: command builders for add/remove/move/enable/clear
    filter and mask add/remove/invert/toggle over multiple targets; one macro/event;
    reuses existing value-replayable commands (`ModifiableAssign<QVector<FilterEntry>>`,
    `AssignBaseValueMask`, `AssignMaskField`, `createRemover`, etc.) once their macro/
    notifier ownership is lifted to the caller.
- `src/ctrl/prop/` depends on `core` and `ctrl/proportional` (`ValueReflow`), no QML or
  widgets; all gates can run `QTEST_GUILESS_MAIN`.
- `gui::prop::KeyAccessor` shrinks to a facade over the batch engine: it keeps
  `setProject`, `setTarget`, `setAutoKey`, all public `assign*/knockNew*/removeKey/
  preview*/endLivePreview` methods (one-target plan, existing defaults like Blur
  amount/HSV strings preserved) so `key_accessor_model2` and other callers keep
  working, and delegates to `PropertyBatchBuilder`/`PropertyLiveSession`. The
  unreachable legacy bundle branches for track-backed types are removed (Image/Pose/
  FFD/Mask structural paths stay).

#### 4.2.3 GUI model adapters

- `InspectorRowModel`: holds target set via owner; exposes aggregated properties
  (`x`, `y`, …, `mixedFields` map or individual `*Mixed` flags, `scopeNote`,
  `keyState` incl. `"mixed"`, `keyStateCounts`, `keyEnabled`, `visible`, `enabled`).
  Setters call the batch engine for the edited component/field, not
  `KeyAccessor::assignMovePosition(QVector2D(...))` with a row-cached sibling.
  Preview protocol (`beginFieldEdit/commitFieldEdit/cancelFieldEdit/previewValue`)
  wraps the session token. `toggleKey`/`toggleChannelKey` use the multi rules §3.3.
  `channelKeyAction` reflects all/mixed; `knock()` for Pose/FFD/Image uses structural
  batch. `setSmooth`/image/state setters field-level. Mask/blend actions remain in
  InspectorViewModel but batch through engine.
- `FilterStackModel`/`FilterRowModel`: target set and per-row supporting subset; union
  rows; canonical order/reorderable; mixed per field + summary; per-filter key state
  incl. mixed and state keys; add/remove/move/enable batch actions; mask clear batch;
  paint disabled multi; expansion UI state type-keyed. `FilterRowModel::emptyRow`
  stub in QML updated for new properties/methods so teardown stays silent.
- `InspectorViewModel`: owns target set, attributes aggregation (`blendMixed`,
  `blendIndex = -1` when mixed, `clippedMixed`, `clipped`, counts), mask aggregation
  (present/mixed/keyed/key-at-frame counts/thumbnail single-only), session
  coordination (selection/frame/tree/project/playback/undo invalidation), refresh
  ordering. `refreshKeys/refreshFrame/refresh` aggregate once and emit one `changed`
  per affected area; own-event suppression as §3.5. New batch attribute signal
  connected in PropertyWidget for one refresh per batch.

#### 4.2.4 QML controls

- `InspectorNumberField.qml`: expose `mixed`, forward gather `field.mixed`; wire
  `editStarted`/`editFinished` to row begin/commit; add Escape/scrub-cancel hook to
  row cancel; accessible description appends mixed text; value binding uses row's
  canonical anchor while mixed (display `—`). Keep quantize/kit behavior.
- `AeComboBox.qml`: `mixed` property, "Mixed" muted display when mixed, accessible
  value/description, `index=-1`; activated still commits as today.
- `InspectorAssetField.qml`: `mixed` display "Mixed" instead of "None"; accessible.
- `InspectorRow.qml`/`InspectorKeyDot.qml`: scope note visible + accessible; mixed key
  glyph/accessible counts; fixed row geometry preserved (no layout shift on mixed).
- `InspectorFilterCard.qml`/`InspectorFilterStack.qml`: bind mixed flags, show "Mixed"
  segments, tri-state enable, disable reorder when `!reorderable`, catalog
  added state semantics, disabled paint multi, scope notes; `PropertiesPanel.qml`
  removes the hiding notice, shows multi selection summary + content for
  `targetCount > 0`, hides/neutralizes mesh preview multi.
- `InspectorMaskCard.qml`: mixed presence/key state, single-only thumbnail/paint,
  add/remove/invert/toggle batch actions and scope notes.

### 4.3 Data flow sketch (field edit)

```
QML field commit/preview
  -> InspectorRowModel/FilterRowModel (current target set + epoch)
  -> ctrl::prop::PropertyBatchBuilder:
        for each supporting target:
           read canonical old value + sibling values (target's own timeline)
           choose destination (base / existing key / create missing group)
           capture previous value, easing, linked, key pointer, state placement,
           ValueReflow capture for (line,type)
        validate all; if zero edits -> return no-op
        build aggregate TimeLineEvent (components + base targets)
  -> PropertyLiveSession:
        first change: ScopedMacro + one Notifier(event) + key-create commands +
                      aggregate PropertyBatchCommand LAST
        later steps:  modifyValues + reflow.apply + one Project::onTimeLineModified
        commit:       final modify + end + model refresh
        cancel:       Stack::discardLastEdit + restore notification
  -> one event -> Driver updateKey marks dirty; TimeKeyBlender clears all targets;
                  ObjectTreeModel rebuild once on PushKey (selection re-announce is a
                  no-op); PropertyWidget refreshes once; inspector rows refresh once.
```

### 4.4 Reuse from existing multi-target work

Reused shapes (not code blindly): SRT `GroupTransformGesture`/`AffineChannelGesture`
(per-target pinned snapshot, missing-key-only creation, one macro/one aggregate
command last/one event per sample, `isModifiable` abort, skipped-target warning/
scope), `srt_ValueCommands.h` (`AssignChannelCommand` undo/redo value replay), FFD
`setSelection` no-op guard and tree-event safety, Pose `SkeletonPoseCommand` key
creation flags and undo ownership. Reused document APIs: `ChannelTrack`,
`StateTrack`, `PropertyTrack`, `TimeLine::createChannelPusher/Remover`,
`createStatePusher/Remover`, `createPusher/Remover`, `RewriteAnnounce` (fix dedupe),
`TimeLineUtil` command builders once split, `ImageKeyUpdater`, `FFDKeyUpdater`,
`proportional::ValueReflow`. Not reused: `ffd::targetRoots` ancestor dedupe (wrong
semantics for node-local Inspector), SRT affine math (Inspector is local absolute
fields), SRT world warning logger for ordinary capability skips (UI scope note instead;
only internal unexpected failure logs).

### 4.5 Performance and batching limits

- Per edit/preview step: one command/macro, one event; the event is O(edits) and
  deduplicated by `(node,type,frame,component)` / `(node,type)`. N targets never
  produce N `ScopedMacro`s, N `Notifier`s, N undo steps or N `onNodeAttributeModified`
  callbacks.
- `ObjectTreeModel` handles `Type_PushKey` once per aggregate event; no row rebuild
  for value-only `Type_ChangeKeyValue` edits. Its `selectionNodes` re-announcement is
  a no-op while targets are unchanged, preserving an active scrub.
- Live preview does not run full row/filter aggregation per pointer sample: the
  session updates the edited row's value/uniform state; first key creation refreshes
  key-state rows once; unrelated rows are untouched. One `InspectorViewModel::changed`
  per affected model per sample/frame at most (Qt coalesces repaints anyway).
- No hard cap on selected targets in the model; plans are linear. A 64-target
  headless test pins one-undo/one-event counts and completes within the headless
  budget. Large mask invert/remove copies per-target mask data (unavoidable, no
  preview); no per-sample cost.
- `PropertyWidget::onKeyUpdated` keeps O(1) Mask check and refreshes once per event;
  `onAttributeUpdated` batch once per command.

### 4.6 Hidden couplings and pre-existing gaps (must address in implementation)

1. No nested `ScopedMacro` (`Stack.cpp:23-26`) → all batch commands take a caller-owned
   macro; split every `TimeLineUtil`/inspector writer that currently owns macro+notifier.
2. `RewriteAnnounce` target dedupe ignores component (`TimeLineUtil.h:266-274`) →
   fix to include `pos.component()`, and use it (or an equivalent) for batches.
3. `KeyAccessor::setTarget` ends live preview (`prop_KeyAccessor.cpp:576-579`) called
   synchronously from tree rowsUpdated → same-selection no-op guard before any reset.
4. Tree restructure raw pointers → LinkPointer targets + explicit invalidation; do not
   dereference deleted nodes during refresh.
5. MainWindow passes representative only and hides content on multi
   (`MainWindow.cpp:551-567`, `PropertiesPanel.qml:33-59`) → route selectionNodes and
   make multipleSelection derived, never a hide gate.
6. Single-target assumptions in filter/mask/mesh-preview/paint-state paths (§1.2)
   → listed in §4.2.
7. State placement inconsistency (Move smooth/HSV absolute shadowed) and Wave full-
   Data overwrite hazard across targets → unified field-level `StatePlacement`.
8. Key writer defects: `createChannelPusher` overwrites if misused; `knockNewMove`
   refuses partial/creates centroid; channel-0-only key probes; `removeKey` removes all
   existing; no proportional reflow on channel keys → batch builder/command rules in
   §3.3.
9. `ImageKeyUpdater`/`FFDKeyUpdater` workspace per target, structural key helper
   macros (`pushNewKey`, `TimeLineUtil` add/remove mask/filter functions) → extract
   macro-free command builders.
10. Blend/clipped single-node attribute signal → new batched attribute signal and
    listeners (§3.5). Existing single-node producers unchanged.
11. QML controls lack mixed/scope and `PropertiesPanel`/`InspectorFilterCard` stub
    expectations (`emptyRow`) must be updated together; existing tests assert old
    "Multiple layers selected" hiding and will be updated to multi-edit contract.
12. Empty-list / zero-edit edits must push no macro (an empty macro still fires its
    notifier; `Macro::tryExec` calls listeners even when no commands, `Stack.cpp:
    229-247`) → check plan/edit count before creating the macro/notifier.
13. `TimeLine::Event` `Type_PushKey` rebuilds rows even on undo (`ObjectTreeModel.cpp:
    161-168`) and `PropertyWidget::onKeyUpdated` special-cases only `targets()` for
    Mask → aggregate events must include every target shape the existing listeners
    read; tests assert both targets and baseValueTargets.

---

## 5. Acceptance and test matrix

All new gates are registered with `ae_test_binary(headless <name> FRAMEWORK QtTest <sources...>)`
in `tests/CMakeLists.txt` (default headless TIMEOUT 20 s; budget <=10 s), use
`QTEST_GUILESS_MAIN` unless a QML scene needs `QTEST_MAIN`/offscreen, no fixed sleeps
(use signals/QTRY predicates), and are written and observed red before implementation
(stub/new API → failing assertions, then implementation). Add new engine sources to
every existing target that compiles InspectorViewModel/FilterStackModel (or factor a
shared helper target). No skipped tests, no custom runners, no skip tables.

### 5.1 `tests/inspector_multi_edit_values.cpp` (headless, QtTest)

- **Selection/target resolution:** two folders/layers in document order; mixed
  Folder+Layer; collapsed/representative-null selection; duplicate nodes; empty
  selection; selection change while idle; same-selection re-announcement preserves
  rows/preview; scenario tree restructure (add/remove node via existing tree commands
  or model) and no dangling refresh.
- **Every transform/value row:** for Move X/Y, Move centroid X/Y, path smooth, Rotate,
  Scale X/Y, Shear, Depth, Opacity: mixed display flag and canonical anchor; setter
  makes edited component uniform while preserving each target's siblings; static base
  edit; animated-between-keys edit at playhead; keyed edit in place; auto-key creates
  missing keys from each target's own value; one undo restores all and one redo
  reapplies; one command/one event per edit; canonical clamp/quantize/degrees; no-op
  value creates no command/event; playback disables.
- **State fields:** Move smooth, HSV absolute, Blur directional, Wave speed/crest/
  dual angle/dual scale/ripple: base-only vs state-key track per target (migrated
  shape), only edited field changes, other fields/timeOffset preserved, mixed,
  one undo/redo/event.
- **Key ownership/no-clobber:** targets with static, linked keyed, split X-only,
  centroid-only, scaled/split key frames; property dot state includes all channels and
  state keys and reports `mixed`; dot toggle mixed adds only missing channels, leaves
  existing id/easing/linked/proportional state; remove removes value keys not state
  keys; centroid edit never writes position and vice versa; per-channel menu Add/Remove
  aggregated; property dot partial key fill; created key defaults/easing match existing
  contract; proportional follower reflow on edited bound (single and multi) with
  undo/redo.
- **Blend/clipped:** mixed/tri-state/uniform, renderer capability scope, batch
  attribute notification count == 1, undo/redo one, visual/model refresh count.
- **Image:** layer+layer+folder+bare layer scope, asset mixed/browse fake resource,
  center X/Y mixed preserve sibling, dual-store base/key mirror, mesh spacing clamp
  commit-only, image key add multi, one undo/redo/event; capability guards no assert.

### 5.2 `tests/inspector_multi_edit_filters.cpp` (headless, QtTest)

- Filter stack: union rows, supporting counts/scopeNote, canonical order when stacks
  differ + `reorderable=false`, reorder when identical applies all in one undo/event,
  add filter fills only missing targets and opens card, duplicate add no-op, remove
  removes present targets + keys (undo restores), enable tri-state mixed, env/catalog
  `hasFilter` semantics per §3.6.
- Filter params: HSV/Blur/Wave channel and state fields mixed per field; editing
  applies only to supporting targets; composite Blur Amount; Wave shape field-only
  preservation of other target fields; canonicalization.
- Filter keys: value/state key indicator/mixed; property dot add-fill/remove; per-
  channel menu; one undo/redo/event; linked/split policies per target.
- Filter masks: hasAmountMask/hasTimeMask mixed, clear batch, paint disabled multi,
  single target unchanged.
- Layer mask card: mixed presence, thumbnail single-only, add skips empty rect,
  remove/invert/toggle key mixed, paint disabled multi, one undo/redo/event, mask
  refresh once.

### 5.3 `tests/inspector_multi_edit_preview.cpp` (headless, QtTest)

- Scrub preview across mixed static/key/auto-key targets: live document writes per
  step, one event per changed step, no event on no-op step, release commit same command
  (one undo total), redo one, no extra created keys; each property preview path
  (Move, Rotate degrees/radians, Scale, Shear, Depth, Opacity, Image offset dual-store,
  HSV, Blur amount/channel, Wave channel/shape state); state-key track preview;
  proportional reflow preview.
- Cancel: Escape/typed cancel no write; scrub cancel restores press values, removes
  created keys/state keys, restores easing/linked, leaves no undo entry (stack undo
  count unchanged), emits restore notification. Stack-level `discardLastEdit` unit
  case.
- Lifecycle: selection change commits then rejects stale token/value callbacks; frame
  change commits at pinned frame and rejects stale; playback start/stop; undo/redo
  mid-scrub aborts and rejects until new gesture; tree restructure clears safely;
  project switch.
- Notification/model refresh counts: own live steps do not full-refresh unrelated
  rows; final commit does; 64-target edit emits one event and one undo entry.

### 5.4 `tests/inspector_multi_edit_panel.cpp` (headless QML, QApplication offscreen)

- Load real `PropertiesPanel.qml` via the existing QML test pattern (as
  `filter_card_geometry`/`inspector_scrub_preview`): two-node mixed state shows `—` in
  number fields (`mixed` true, accessible description mentions mixed), partially
  checked bool, "Mixed" combo/asset, mixed key dot glyph/accessible counts, visible
  scope note; content is **not** hidden by multi-selection; selection summary.
- Filter cards mixed fields/summary, reorder disabled when stacks differ, catalog/
  add semantics; mask card multi controls and disabled Paint; mesh preview request
  only single target; no TypeErrors in QML log (existing test pattern catches).
- Single-target regression: all existing `inspector_view_model`,
  `inspector_live_scrub`, `key_accessor_model2`, `filter_stack_model`,
  `filter_card_geometry`, `inspector_scrub_preview`, `inspector_mask_card`,
  `transform_affine` tests updated only where the old multi-selection notice was
  asserted; they stay green and one-target behavior unchanged (except documented
  state-placement/proportional/key-probe fixes pinned explicitly by new cases).

### 5.5 Coverage guard and red-before

- Add a table-driven case in `inspector_multi_edit_values` that enumerates every
  `InspectorRowModel::Kind` and filter type and asserts a registered multi-target
  handler/reader exists and a two-target edit reaches both targets (or proves the
  documented capability skip). A new row without a handler fails.
- Red-before procedure: add the new tests/API stubs first, build the targeted test
  binary, record the failing assertions (mixed/scope/undo/notification/cancel),
  then implement until green. No test claims coverage it cannot fail on.

---

## 6. File-by-file implementation plan

Phase 0 (this commit): design document only.

Phase 1 — foundations:
1. `src/cmnd/Stack.{h,cpp}`: add `discardLastEdit(const Base* aModifiable)` (or
   similarly named) with correct top-macro removal, undo, editing-status restore;
   unit test in `tests/cmnd_gesture.cpp` or new `tests/cmnd_discard.cpp`; document
   listener/notification responsibility.
2. `src/core/Project.{h,cpp}`: add batched node-attribute signal
   (`onNodeAttributesModified(QVector<ObjectNode*>, bool)`) and a batch notifier
   helper (or inspector-local); keep existing single signal.
3. `src/gui/qml/ObjectTreeModel.cpp`, `src/gui/PropertyWidget.cpp`: connect batch
   attribute signal (refresh rows/attributes once); update tree restore/target
   invalidation hooks; no behavior change for single events.
4. `src/ctrl/TimeLineUtil.{h,cpp}`: split macro/notifier-free command builders from
   `addMask/removeMask/invertMask/toggleMaskKey/addFilter/removeFilter/moveFilter/
   setFilterEnabled/clearFilterMask/pushNewKey` (single public functions become thin
   wrappers preserving behavior/tests); fix `RewriteAnnounce` target dedupe to include
   component (new test); add component-aware aggregate event builder if needed.
5. New `src/ctrl/prop/` (add to `src/CMakeLists.txt`/gui test source lists):
   `PropertyTypes.h`, `PropertyDefinition.{h,cpp}`, `PropertyRead.{h,cpp}`,
   `PropertyBatch.{h,cpp}`, `StructuralActions.{h,cpp}` (Pose/FFD/Image/Mask/Filter/
   Attribute builders), `PropertyLiveSession.{h,cpp}`; implement per-target keying,
   state placement, canonicalization, `ValueReflow`, aggregate command/event,
   cancel/preview. No QML/widget dependency.

Phase 2 — adapters and routing:
6. `src/gui/prop/prop_KeyAccessor.{h,cpp}`: replace duplicated writers with facade
   methods delegating to one-target `PropertyBatch`/`PropertyLiveSession`; preserve
   public API/defaults; remove unreachable legacy branches for track-backed types.
7. `src/gui/qml/InspectorViewModel.{h,cpp}`: target set + LinkPointer, `setSelection`/
   same-selection guard, multi attributes/mask aggregation, session lifecycle, refresh
   and own-event suppression, mesh/paint-state single-only rules; remove hiding
   multipleSelection semantics (keep derived property if needed).
8. `src/gui/qml/InspectorRowModel.{h,cpp}`: aggregated reads/mixed/scope/key-state
   counts; component/field setters via engine; preview/cancel protocol; multi dot/
   channel key rules; structural dot batches.
9. `src/gui/qml/FilterStackModel.{h,cpp}`: target-set union rows, supporting sets,
   canonical order/reorderable, mixed values/summary/key state, batch stack/param/mask
   actions.
10. `src/gui/PropertyWidget.{h,cpp}`: `setSelection` slot, batch attribute refresh,
    tree restructure invalidation, no-op selection guard, mask refresh once.
11. `src/gui/MainWindow.cpp`: route `selectionNodes()` to property on selection and
    rowsUpdated; remove separate setMultipleSelection hiding wiring; preserve project
    reset ordering and mask paint state.

Phase 3 — QML:
12. `src/gui/qml/InspectorNumberField.qml` (mixed, edit session, cancel/accessibility),
    `AeComboBox.qml` (mixed), `InspectorAssetField.qml` (mixed),
    `InspectorRow.qml`/`InspectorKeyDot.qml` (scope note, mixed dot),
    `InspectorFilterCard.qml`/`InspectorFilterStack.qml` (mixed, reorderability,
    catalog/add, paint multi), `InspectorMaskCard.qml` (multi presence/actions),
    `PropertiesPanel.qml` (remove hide, selection summary, multi rules).
    Reconfigure CMake to copy QML into build tree before running QML gates.

Phase 4 — tests/docs/translations:
13. Add new tests and update existing tests/CMakeLists source lists + expectations;
    add live/display probe only if a non-unit MainWindow routing assertion is needed
    (prefer deterministic panel test; no fixed sleeps).
14. Run `heavygate --tree <worktree-build> -- ctest` targeted per test rules; prove
    red-before; run targeted display gates only where GL pixels/canvas affected
    (none expected except existing filters if pixels change; inspector model/panel
    headless enough; keep GPU runs minimal per AGENTS).
15. Update `AGENTS.md`/design docs if implementation changes documented rules; new
    UI strings through `tr()`/numerus and translation catalogs via lupdate/lrelease
    (lupdate renumbers locations; do not hand-edit `.ts`). Do not commit notes.md;
    stage only named files.

---

## 7. Risks and open questions

- **Done vs open product choices:** (a) mixed scrub anchor/absolute-only is chosen;
  if users expect relative per-target scrub, that is a follow-up gesture with a
  different command payload. (b) Filter param edits do not auto-create missing filters
  (explicit Add filter does); this is chosen to avoid silent stack changes and is
  reflected in scope notes. (c) Painting masks is disabled multi; enabling paint on
  multiple layers would require extending MaskEditor/Driver selection first.
- **Big-refactor risk:** replacing `KeyAccessor` writers can regress single-target
  subtle defaults (Blur amount angle reset, Wave shape deletion, Image dual store,
  filter add base-default undo semantics). Mitigate with existing tests kept green
  and explicit new single regression cases; do not delete old behavior tests.
- **`Stack::discardLastEdit` semantics:** editing status/`mModifiable`/listener
  notification is delicate; if direct removal proves unsafe, fallback is a
  preview-command design that does not enter the stack until commit (mutating the
  document directly during preview with an owned restore record), but whichever is
  chosen must be covered by stack-level and inspector-level cancel tests. Do not ship
  Escape-during-scrub without cancellation tests.
- **State key in-place editing:** preserving existing state key identity across undo
  requires per-type state field accessors rather than clone-and-replace; tests pin key
  id preservation and untouched other fields.
- **Proportional reflow:** capture/apply per target over multiple timelines must not
  duplicate captures; use one `ValueReflow` per (timeline, property) and test drift
  on repeated preview steps/undo/redo. This also changes single-target channel key
  edits (fixes a latent bug); mark in commit message and pin.
- **Event flood/tree rebuild:** first key creation emits `Type_PushKey`, rebuilding
  ObjectTreeModel rows; the same-selection no-op guard must survive MainWindow's
  re-announcement, and active-session refresh suppression must not hide key-state
  changes from the model. Add model test around tree rebuild during preview.
- **Shared `ImageKeyUpdater` workspace:** each updater resets its own workspace copy;
  use a fresh workspace per target and push its Image/FFD updater pair per target
  inside one macro; verify undo/redo with FFD transitions in a multi-target test.
- **QML mixed controls/accessibility:** NumberField's mixed is built-in; ComboBox,
  asset and key dot need new QML states and accessibility strings; avoid `TypeError`s
  (existing panel tests check logs) and keep row geometry stable (fixed 27 px row).
- **Translations:** new user-visible strings (Mixed, selection summary/scope notes,
  accessible descriptions) need `tr()`/numerus and catalog update; do not introduce
  literal `(s)`.
- **Hidden layers/locked nodes:** included for property editing; if product later
  wants hidden layers excluded from Inspector edits, that is a capability rule change
  tested in one place (`PropertyDefinition::supports`), not a row patch.
