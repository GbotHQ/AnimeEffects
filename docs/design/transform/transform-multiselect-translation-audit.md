# Transform multiselection, translation-first slice: critical audit

Status: audit and design proposal. No source changes, builds or tests were run for this
document; every claim below is from reading the tree at `feat/transform-affine` (base
`221db3b7` plus `212d143b`) unless explicitly marked otherwise.

This audits the translation-first slice against the accepted sequence in
`transform-affine-decision.md`. The direction is sound: world translation is already exact
through the parent's full affine matrix, so it is the right first proof of target-set,
keying, undo, notification and drag-lifecycle plumbing. The existing single-target SRT code
cannot be copied as "N of the same thing", however. Several current paths are actively
hostile to multiselection and to mixed key states, and one of them would break a drag in
the live application as soon as the first key is created.

## 0. Verdict and concrete recommendations

**Proceed with the translation-first slice, but make the following non-negotiable parts of
the first implementation rather than follow-ups:**

1. **Route the whole selection to SRT.** `Driver::setSelection` has no SRT branch
   (`Driver.cpp:52-126`) and `Driver::setTool` sends only `mSelectionPrimary`
   (`Driver.cpp:188`). Add an SRT branch that passes the full `selectionNodes()` vector in
   document order, and route tool switches through `setSelection` too. Resolve roots with a
   dedicated SRT helper (dedupe selected ancestors, keep document order, fall back to the
   representative only when the set is empty). Do not reuse `ffd::targetNodes`: FFD walks
   subtrees, while SRT edits each selected node's own transform, and a selected folder is
   one SRT owner, not its descendants.
2. **Add the same-selection no-op guard and tree safety before any drag work.**
   `SRTEditor::setTarget` unconditionally calls `finalize()` and rebuilds
   (`SRTEditor.cpp:191-209`). A `Type_PushKey` announcement synchronously rebuilds
   `ObjectTreeModel` rows (`ObjectTreeModel.cpp:161-168`) which emits `rowsChanged`
   (`ObjectTreeModel.cpp:473`), which MainWindow re-announces to the driver
   (`MainWindow.cpp:551-555`), which reaches `SRTEditor::setSelection/setTarget` again.
   This is not suppressed by `Driver::mOnUpdating`: the re-announcement calls
   `Driver::setSelection` directly. On the first auto-keyed drag sample the mode is
   destroyed mid-gesture, losing the press anchor. `FFDEditor::setSelection` already has
   the guard (`FFDEditor.cpp:181-202`); SRT needs the equivalent, plus `EventType_Tree`
   dropping raw pointers before any dereference (`SRTEditor::updateEvent` currently ignores
   the event type, `SRTEditor.cpp:243-251`).
3. **Do not reuse the current Move key writer for group gestures.** `initializeKey` treats
   a Move frame as existing only if **all four** Move channel keys exist
   (`SRTEditor.cpp:46-63`), while the authored linked/split rule considers the two graphable
   position channels (`ChannelSpec.cpp`, `TimeLine::isFrameLinked`,
   `channel-tracks.md`). `pushOwningMoveKey` then pushes all four channels through
   `createChannelPusher`, whose insert path removes an existing key at that frame
   (`TimeLine.cpp:1215-1236`). Consequences: a valid linked X/Y keyframe created by the
   inspector (no centroid keys) is replaced, losing key identity/easing/proportional/linked
   bits; a partial or split keyframe is overwritten; and creating a position key also
   creates centroid keys, which can change a centroid animation curve even though a pure
   translation does not change the centroid. The group path must use a channel-aware writer
   that edits existing keys in place, creates only missing channels it is entitled to
   create, preserves identity/easing/linked/proportional state, and leaves centroid tracks
   alone.
4. **Make the group gesture translation-only in the product, not just internally.** Do not
   draw or hit-test rotation/scale/pivot handles for a multi-root target; use a group
   symbol with only a move affordance, keep the legacy `Symbol` unchanged for a single
   root, refuse the Move Centroid mode for a group, suppress/disable the
   "Always key Rotation"/"Always key Scale" checkboxes while a group is active, and give
   the Tools panel explicit "move only for multiple layers" copy. A silently ignored
   handle or enabled checkbox that creates unused keys is a UX lie.
5. **One gesture = one macro, one aggregate command, one announcement per sample.** Push
   any key-creation commands first and the aggregate value command **last** so
   `Stack::isModifiable` (which names only the last pushed command) still refers to the
   aggregate; use one `TimeLineUtil::Notifier` on the first commit and one
   `TimeLineEvent` carrying all affected nodes/components on later samples. Never emit a
   notifier per target.
6. **Keep the single-target mode semantics and gizmo unchanged, but share the corrected
   translation writer and target-set scaffolding once the owner accepts the two known
   single-target corruption fixes above.** Rotation, scale, Alt pivot and Centroid mode
   stay on their current code path in this slice; translation (single and multi) should go
   through the new non-clobbering key logic so there is not a second set of key rules to
   drift. If strict bit-identical single-target behaviour is required, keep the legacy
   writer for one root only as a temporary bridge and record the divergence as a blocker
   for the affine slice; do not leave it permanently.

Recommended product policies (detailed in §5 and §9): include hidden selected roots;
skip bound and singular/out-of-range roots with one warning and gray/dashed outline,
refusing the gesture only when no valid writable root remains; use the world-space AABB
center as the group frame/pivot with a world-aligned box; Alt does nothing in group mode
and never rewrites centroids; no command/key is created for a press/release or zero-change
drag.

---

## 1. What the current tree actually does (and where it breaks)

### 1.1 Selection routing

- `ObjectTreeModel::selectionNodes()` returns the whole selection in document order,
  including nodes hidden inside collapsed folders (`ObjectTreeModel.cpp:859-880`).
- `representNode()` returns non-null only when exactly one selected row is **on screen**
  (`ObjectTreeModel.cpp:882-888`): null for a multi-selection and null for a single
  selection inside a collapsed folder.
- `MainWindow` publishes the representative on `selectionChanged` but reads
  `selectionNodes()` beside it (`MainWindow.cpp:544-545`), and re-announces on
  `rowsUpdated` (`MainWindow.cpp:551-555`).
- `Driver::setSelection` special-cases Bone, Pose and FFD; SRT falls through to
  `setTarget(aRepresent)` (`Driver.cpp:52-126`). `Driver::setTool` special-cases Bone and
  FFD; SRT uses `setTarget(mSelectionPrimary)` (`Driver.cpp:180-189`). Therefore:
  - multi-selection clears the SRT target;
  - a single selection inside a collapsed folder clears it;
  - switching to SRT with an existing multi-selection loses the selection;
  - a tool switch back from Bone/Pose to SRT uses the primary node, which is the correct
    node for a single selection but null for multi.

`FFDEditor::setSelection` is the precedent for target resolution and tree safety
(`FFDEditor.cpp:181-202, 250-263`): resolve roots, compare with the current roots before
finalizing, and on `EventType_Tree` drop the target set without dereferencing roots so the
tree's re-announcement rebuilds from surviving nodes. Its `targetRoots` helper removes any
selected node that has a selected ancestor (`ffd_Target.cpp:12-42`), which is also exactly
the dedupe SRT needs. Do not reuse `targetNodes`, which walks descendants for deforming.

### 1.2 Reentrancy during a drag

The synchronous path on the first key creation is:

1. `ViewportInput::frameTick` feeds a held `Sampling::Latest` sample through
   `Driver::updateCursor` inside `MainDisplayWidget::paintEvent`; `Driver::updateCursor`
   increments `mOnUpdating`.
2. `SRTEditor::updateCursor` → mode's drag handler → `stack.push` inside a `ScopedMacro`
   closes the macro at scope exit; `Macro::tryExec` executes commands and then calls the
   notifier listener (`Stack.cpp` `Macro::tryExec`).
3. `TimeLineUtil::Notifier::onExecuted` calls `Project::onTimeLineModified`.
4. `ObjectTreeModel::onTimeLineEvent` handles `Type_PushKey` by calling `rebuild()`
   (`ObjectTreeModel.cpp:161-168`), which emits `rowsChanged`.
5. `ObjectTreeWidget` turns `rowsChanged` into `onRowsUpdated` (`ObjectTreeWidget.cpp:150`).
6. MainWindow's `rowsUpdated` hook calls `driver.onSelectionChanged(...)` →
   `Driver::setSelection` → `SRTEditor::setTarget`/future `setSelection`.
7. `SRTEditor::setTarget` finalizes the mode that is currently inside its own drag handler.

`Driver::updateKey`'s `mOnUpdating` guard only suppresses `mEditor->updateEvent` in
`Driver::updateKey` (`Driver.cpp:260-282`); it does not suppress step 6. The existing
`srt_keys` test `dragTranslationWithOwnEvent` only calls `editor->updateEvent(TimeKey)` and
therefore misses the tree-rebuild/re-announcement half of the live path. The same hazard
also exists for a selection signal emitted by any other synchronous listener during a
drag. The fix is the FFD-style no-op guard in `SRTEditor::setSelection` (same resolved
roots, current target/mode alive → return without rebuilding). A changed selection while
a drag is active should still finalize the gesture deterministically (see §6).

### 1.3 Key writer defects relevant to the slice

- `SRTEditor::initializeKey` Move section (`SRTEditor.cpp:46-86`): `atFrame` requires
  `keys[0] && keys[1] && keys[2] && keys[3]`. `keying::createsKeyOnEdit` and
  `hasKeysInChannels` are passed `(Move, 0, 4)` (all four channels), although only channels
  0/1 are graphable. If a frame has keys for X/Y but not centroid, or is split/partial,
  `atFrame` is false.
- `KeyOwner::pushOwningMoveKey` (`srt_KeyOwner.cpp:30-62`) constructs a new `ChannelKey`
  for every missing component and pushes `GrabNewObject` + `createChannelPusher`. For an
  existing channel at that frame, `createChannelPusher` removes and deletes the old key
  before inserting the new one (`TimeLine.cpp:1226-1234`). This destroys stable id, easing,
  linked bit and proportional state of any overwritten key. New keys default `linked=true`
  regardless of whether the frame was split.
- `initializeKey` reads centroid from keys only when all four exist, otherwise from base
  or blended `current()`. `pushOwningMoveKey` then writes centroid keys with that sampled
  value, so a pure position drag can insert centroid keys at the playhead and alter the
  centroid curve. `AssignMoveTrackCommand` also writes all four channels
  (`srt_ValueCommands.h:120-200`), including base centroid values when no keys exist.
- `MoveMode::assignMove` re-reads `mProject.animator().currentFrame()` on every sample
  (`srt_MoveMode.cpp:311-312`) and keys are not pinned at the press; `initializeKey` and
  `updatePosture` also read `timeLine->current()` expansions. If the frame or blend moves
  during a drag, writes land at another frame or with another parent matrix. The live app
  stops playback on press and `updateEvent` ignores events while `isEditing()`, but frame
  pinning must still be explicit in the new target snapshot.
- `SRTEditor::resetCurrentTarget` (`SRTEditor.cpp:253-260`) ignores the `bool` returned by
  `initializeKey`: if a parent becomes singular while a target stays selected, the mode is
  rebuilt around a stale `KeyOwner` rather than dropping the target. The new reset path
  must clear state on failure.
- `SRTEditor::updateEvent` ignores the reason for the event and `EventType_Tree`; if the
  tree restructure deleted the target, `resetCurrentTarget` dereferences a dangling raw
  pointer.

### 1.4 Translation math in the current code

The current single-target translation formula is already the correct full-affine one:

```
world_i = P_i * T(pos_i) * R_i * S_i * T(centroid_i)      (local CSRT)
P_i = parent world CSRT matrix (includes ancestors' centroids/affine)
desired: world_i' = T(D_world) * world_i
=> pos_i' = pos_i + P_i_linear^-1 * D_world
   centroid_i' = centroid_i
```

`srt_KeyOwner.cpp:96-107` stores `parentMtx` and its full inverse; `invParentSRMtx` zeros
column 3 and `srt_MoveMode.cpp:143-155` maps `worldDelta` through that linear inverse.
That is exact under rotation, non-uniform scale, inherited shear and centroid offsets as
long as `P_i_linear` is invertible. The new group path should compute the 2x2 linear
inverse explicitly (see §4) rather than relying on the full 4x4 `inverted()` plus column
zeroing: it makes the singularity test, numerical guard and tests direct.

Group translation with independent roots is simpler than group rotation: every valid root
gets the **same world displacement** `D_world = cursorWorld - pressWorld`, with a different
local delta when parents differ. Because selected roots are deduped to outermost nodes, no
selected root is an ancestor of another, so one root's movement cannot change another
root's `P_i` during the gesture. That invariant is why root dedupe is not only about
"moving twice": without it, descendant parent matrices captured at press go stale, and
descendant targets would receive a double or wrong delta.

---

## 2. Selection routing and root resolution (design)

### 2.1 API and routing

Add to `SRTEditor`:

```cpp
bool setSelection(core::ObjectNode* aRepresent,
                  const QVector<core::ObjectNode*>& aSelection);
QVector<core::ObjectNode*> targetNodes() const; // read-only gate surface, like FFDEditor
```

`setTarget(aTarget)` forwards to `setSelection(aTarget, {})` for compatibility with direct
callers/tests. Resolution helper `srt::targetRoots(aRepresent, aSelection)`:

1. pool = `aSelection` if non-empty, otherwise `{aRepresent}` if non-null;
2. discard null pointers and nodes with null `timeLine()` (these are not editable SRT
   owners; count them for the warning decision if the user selected them);
3. remove any node whose ancestor is also in the pool (same rule as
   `ffd::targetRoots`, walking `node->parent()`); preserve input order (the tree already
   gave document order through `selectionNodes()`);
4. dedupe duplicates.

Return the *selection* roots separately from the *effective writable* targets
(§5.4), because the UI mode (single-target legacy vs group translation-only) is decided by
the resolved selection root count, while a skipped bound/singular root still belongs to the
selection's visual context and warning count. If dedupe leaves one root (for example folder
+ its child), the effective root count is one: use the existing single-target mode for that
root. Rotating/scaling the folder moves its selected child as part of the hierarchy, so
single-target semantics are exact for that selection. State this explicitly in copy/tests,
and key the Tools-panel "multiple layers" status on the resolved selection root count, not
the raw tree selection count (otherwise folder+child would show group copy while the tool
shows single-target handles).

`Driver::setSelection` SRT branch:

```cpp
if (mToolType == ToolType_SRT && mEditor) {
    mCurrentNode = aRepresent;
    mRejectedTarget = !static_cast<SRTEditor*>(mEditor.data())
                           ->setSelection(aRepresent, aSelection);
    return;
}
```

Use the same call in `Driver::setTool` when the new tool is SRT instead of the current
`setTarget(mSelectionPrimary)`. Keep `mCurrentNode = aRepresent` (null for multi) so grid
overlay/tool consumers do not accidentally treat the first selected node as the only
target. `mSelectionPrimary` and `mSelection` are stored before the branch, so a tool switch
to SRT later sees the retained selection.

Return-value semantics: an empty selection (no roots) is a normal "no target", not an
error: clear the mode and return `true` (or have Driver not set `mRejectedTarget` for an
empty selection) so clearing selection does not paint the ban mark (`Driver.cpp:836-837`).
A non-empty selection where every node is invalid/skipped is a refusal: log one warning
and set rejected/empty mode. Define this once and test it.

### 2.2 Selection semantics to pin

| Case | SRT target set | Notes |
|---|---|---|
| One visible node | same node | existing single-target path, bit-preserved |
| Multi visible nodes | all roots in document order, ancestors deduped | group mode if >=2 roots |
| Folder + selected descendant | folder only | descendant moves with folder; no second local edit; descendant's keys untouched |
| Folder alone | folder only (one SRT owner) | children inherit; unlike FFD, do not walk children |
| Selected node inside collapsed folder | the node | `selectionNodes()` includes it; `representNode()` is null and must not be used as the only source |
| Hidden selected node | included (recommended) | single-target currently allows hidden; tree selection is explicit; hidden children of a selected folder move via parent transform |
| Empty selection / document row only | no target, no warning | clear mode; no stale target |
| Tool switch with retained selection | same resolved roots as when last selected | `setTool` must call `setSelection` |
| Selection changed mid-drag to different roots | finalize gesture, drop mode, rebuild on new roots | do not mix two selections in one undo step |
| Same roots re-announced mid-drag (tree rebuild) | no-op, keep mode and press state | required guard (§6.3) |

Hidden policy is an open product call; my recommendation is include selected hidden roots
because tree selection is explicit and hiding is a view/render property, not a delete,
and because FFD/Bone do not filter hidden nodes. A selected folder's hidden descendants
still move implicitly through the folder's transform; only direct selection of a hidden
node concerns this row. If product chooses to skip hidden roots instead, it must be
implemented as an explicit skip with gray outline/warning, not silently dropped.

---

## 3. Group frame, bounds, pivot and gizmo

### 3.1 Bounds truth and limitations

`contentBoundsForNode` (`srt_ContentBounds.cpp:53-147`) returns a content-space rect and
the current world matrix from `timeLine->current().srt().worldCSRTMatrix()`. It uses:

- the area image's texture size plus image offset, or
- the mesh key's raw vertex positions plus origin offset, else
- for folders, the union of visible children mapped into the folder's content space
  (recursively, skipping `!child->isVisible()`), else
- `initialRect()`.

It does **not** include FFD deformation, bone/skinning deformation, mesh deformation from
effects, or clipping/mask shape; a folder's local union is a conservative AABB after
rotated/scaled children. The group frame must document/repeat these limits rather than
claim pixel-tight bounds. In particular, "world AABB union" is conservative under rotation
and non-uniform scale/shear (the AABB of a sheared/rotated box is larger than the art).

Group frame computation:

1. For each effective root with `ContentBounds.valid`, map the four corners of
   `bounds.rect` by `bounds.world` (its current world CSRT matrix) to world space; union
   their min/max into a world-aligned AABB.
2. For a root with no valid content bounds, use the same per-node fallback as
   single-target `MoveMode::contentBounds()` (project image size centered at content
   origin if valid, else 200x200) or, preferably, contribute the root's world origin point
   to keep one empty folder from inflating the box by a whole canvas. Whichever is chosen,
   have a deterministic fallback and a test; do not let a zero-size AABB break
   `QRectF::isValid()`/`Symbol::build` (the repo has already been bitten by
   `QRectF::isValid()` being false for zero-size rects).
3. If the union has zero width or height (e.g., all roots have no content and same
   origin), expand it for gizmo rendering only (never for transforms) or use a fixed
   minimum screen-space box; tests should pin hit-testing on a degenerate group.
4. Compute bounds from the document at draw/hover time (so the box follows the dragged
   artwork after `flushPendingBlend`); snapshot bounds at press only if a command needs
   them (translation math does not). Content bounds depend on `timeLine->current()`; make
   sure blend happened at the pinned frame before snapshot/rendering (Driver's frame flow
   does `flushPendingBlend` before paint; unit tests must call the equivalent).

Group frame orientation: **world-aligned AABB** for this slice. An oriented box based on
one root's axes would be arbitrary for multiple roots and is not needed for translation.
Document that future group rotation/scale will need an explicit group frame convention
(oriented vs world-aligned) and pivot semantics.

### 3.2 Group pivot

Use the **center of the union AABB** as the displayed group pivot/frame center. It is
deterministic, visible and independent of per-node authored centroids. It is not written
to any node. Per-node `centroid` remains authored data on each node and is never modified
by group translation (and, per recommendation, not created by pure translation keying
either).

Alt-drag in group mode: **do nothing** (no pivot hit region, no centroid writes, no
"adjust centroid" path). Do not invent a group pivot write without an authored storage
model. If the tool wants to preview a future group pivot without storing it, that belongs
to the affine/group-rotation design, not this slice. Test that Alt+press on the group
center still starts nothing (or starts nothing different; do not let it silently translate
and rewrite centroids).

### 3.3 Gizmo / handles

Single root continues to use `srt::Symbol` unchanged: all existing geometry/cursor/tests
in `srt_symbol` stay valid. For a multi-root group, introduce either a `GroupSymbol` or an
options/bitmask on `Symbol` whose default preserves current behavior. Group mode supports
only `FocusType_Trans` and `FocusType_TERM`:

- draw the union frame (accent outline + contrast keyline) and a clear move affordance
  (e.g. center cross/arrow or a small move handle consistent with single-target language);
- optionally draw each root's own frame in a thinner/muted ink so it is clear which layers
  move; skipped roots (bound/singular) get a gray/dashed outline;
- **draw no rotation knob, no corner/edge scale handles, no pivot control**, and
  `findFocus` must never return Rotate/Scale/Pivot in group mode; interior / move handle →
  `FocusType_Trans`, outside → `FocusType_TERM`;
- cursor over group is `SizeAllCursor` (move) only, arrow elsewhere; no resize/rotation
  cursors;
- clicking anywhere inside the union frame can start translation (consistent with
  single-target interior drag), but clicking outside does not; decide whether clicks on a
  skipped-only region start a gesture (recommend: if there is at least one writable root,
  inside the union moves writable roots; if none, no gesture and warning on press or on
  selection).

Honesty UX in the Tools panel:

- When group mode is active (resolved roots >= 2), disable/hide the "Move Centroid" mode
  row (with tooltip "Available for a single layer" or translated copy) and force/refuse
  mode 1; if `SRTParam.mode == 1` while selecting multi, `SRTEditor` must not create
  CentroidMode for a group — either keep translation-only if mode 0 or refuse with one
  message; recommend the panel updates the mode to Transform when group becomes active if
  that does not violate persisted preference rules, or simply disables mode 1 while
  group and makes editor group path only for mode 0.
- Disable/hide "Always key Rotation" and "Always key Scale" while group is active, with
  explanatory tooltip; a group translation must not create unused Rotate/Scale keys even
  if the checkboxes were left checked before selecting a second layer. "Always key Move"
  remains meaningful for group translation (forces Move keys for all writable roots).
- Add a compact status/copy line in the Transform panel when group mode is active:
  "Multiple layers: move only" or similar, translated through `tool_SRTPanel` context.
  The panel is a QML `ToolViewModel` (`ToolsPanel.qml`); ToolViewModel currently has no
  selection/group state. Add an explicit property (e.g. `srtGroupMode`/effective target
  count) fed by `ToolWidget` from the tree selection/driver, and update it on both
  selection changes and tool changes; do not infer it from `mSRT.mode`. Tests for the
  model/panel should cover single vs group row enabled/visible state.
- Inspector: `PropertyWidget` already passes `representNode()` (null for multi) to
  `InspectorViewModel::setTarget`, which clears fields; verify no stale values remain and
  add a neutral "Multiple layers selected" message if the panel looks broken when blank.
  Do not implement multi-edit inspector fields in this slice. Note the existing gap that a
  single selected node inside a collapsed folder also has `representNode()==nullptr` and
  currently blanks the inspector; that is a separate UX decision.

Skipped-root display/warnings: one warning per target-set change or gesture (not per
sample). Example messages should name the count/reason (bound vs singular); keep them
through `UILogger` in `UILog` context for i18n (check `AE_I18N_SOURCES`/i18n tests if new
tr strings are added).

---

## 4. Exact translation formula and guards

### 4.1 Per-target formula

For root `i` at the pinned press frame:

- `P_i` = parent world CSRT matrix (`timeLine->current().srt().parentMatrix()`, which
  includes all ancestors' pos/rotate/scale/centroid);
- `basePos_i` = position value that the gesture writes from (existing key value if keyed
  at frame; played value sampled at pinned frame if creating a key; base value if editing
  static base — see §5);
- `L_i = P_i_linear` = upper-left 2x2 of `P_i` (columns 0/1 rows 0/1).

For world pointer displacement `D = cursor.worldPos() - pressWorldPos`:

```
det = L00*L11 - L01*L10
if (!finite(det) || abs(det) <= kSingularDetEps) -> singular root, policy §5.4
inv = (1/det) * [ L11  -L01 ; -L10  L00 ]
localDelta_i = inv * D
nextPos_i = basePos_i + localDelta_i
centroid_i unchanged; rotate/scale unchanged
```

Equivalently `(P_i^-1 * T(D) * P_i * L_i)` for the affine translation component. Prove
with a test under a parent that has rotation + non-uniform scale + a rotated grandparent
(so the child's world matrix actually contains inherited shear) and a non-zero centroid;
assert the rendered/expanded world origin (and a content point, e.g. box corner) moves by
exactly `D` within tight epsilon, local `pos` delta equals `inv * D`, and centroid bytes
are identical. Also assert a second root under a different parent moves by the same `D`
with a different local delta.

Notes:

- Do **not** use the node's `localSRMatrix`/`localSRTMatrix` in translation. Only the
  parent's linear inverse maps a world displacement; the node's own rotation/scale/centroid
  are downstream of `T(pos)` and commute correctly.
- Use double for determinant/inverse/accumulation if practical, then store floats; the
  existing `QMatrix4x4` float path is the reference. Keep results deterministic for tests.
- The node's own scale may be zero or singular; translating its `pos` is still exact
  because `P_i` does not contain the node's own scale. Do not reject a root merely because
  its own scale is zero. Do reject if its parent linear part is singular (zero-scale
  parent, singular affine/sheared matrix), because `P_i^-1` does not exist.
- `basePos_i` is from the press snapshot, and `nextPos_i` is computed fresh from
  `basePos_i + inv * D` on every sample. Never accumulate a per-sample delta and never
  re-read the document's current position/keys/parent matrix during the drag. A 1-sample
  drag and a 30-sample drag must end at the exactly same quantized values.
- Channel limits: `ChannelTrack::clamp` clamps position to `Constant::transMin/Max`
  (±1e7) and quantization is identity for Move. If `nextPos_i` is non-finite or outside the
  channel range, writing the clamped value would silently make the world movement smaller
  than `D`. Treat that root as invalid/out-of-range for the gesture (skip + warn, or refuse
  if all invalid) rather than silently approximating; at minimum detect clamp and warn.
  Test a tiny-scale parent that would require an out-of-range local delta.
- `QMatrix4x4` precision: if `det` is near zero (e.g. scale 1e-8), inverse values are huge
  and will either trip the range check or lose precision; choose and document a threshold
  in terms of the project's channel range/precision (e.g. `abs(det) <= 1e-12` or a
  relative condition), and pin zero-scale and near-zero tests. Do not claim exactness for
  values the float matrix cannot represent; skip/refuse honestly.

### 4.2 Drag lifecycle and frame pinning

- Capture `pressWorldPos`, `pinnedFrame = project.animator().currentFrame().get()`, and
  per-target snapshots at the press **before** any write. Every sample uses the same
  `pinnedFrame`, same parent matrices, same base values and same key targets; the pointer
  displacement is absolute from `pressWorldPos`.
- `SRTEditor::updateEvent(EventType_Frame)` must not reset a drag in progress; the mode
  ignores frame changes while `isEditing()`. Because the mode's writes and notifications
  use `pinnedFrame` rather than `animator().currentFrame()` on every sample, a frame change
  during the drag cannot move the edit to another frame. After the gesture ends, the next
  frame event/selection update reinitializes preview state from the document.
- `Sampling::Latest` delivers the release's final position before release
  (`ViewportInput.cpp`), so the release handler should only clear state; it must not apply
  a sample, and it must not clear state before the last held sample is applied. Do not
  introduce a second sampling path for group mode.
- No-op rules: a press+release with no drag sample creates no macro/command/key, even
  with `autoKey` or "Always key Move" checked. A drag sample whose quantized/clamped
  next values equal every writable target's current value for every written component also
  creates no command/event (return false or no-op). Forced key creation applies only when
  the gesture actually changes a value; define and test this explicitly (it avoids
  `ScopedMacro` with a notifier but no changes announcing an empty edit). Confirm this
  matches single-target UX; if "Always key Move" must create a key on a zero-movement
  drag, special-case it deliberately and test it.

---

## 5. Per-target snapshot, key targets and mixed state

### 5.1 Snapshot contents (at press, per effective root)

Capture immutable per-target state:

- `ObjectNode* node` (raw, cleared on `EventType_Tree`) and `TimeLine* line`;
- `pinnedFrame`;
- move key plan per component X/Y: `KeyTarget` (ExistingKey / NewKey / BaseValue),
  existing `ChannelKey*` if present, current value (`basePos`), whether this gesture will
  create a key for each component, easing to use for a created key, linked bit to use;
- move state/spline untouched; `rotate`/`scale` targets not used by group translation
  (and captured only if the legacy single-target path is used);
- parent world and its inverse 2x2 linear (validity/singular flag), and own local
  transform components for world validation;
- `isBound` from `current().bone().isUnderOfBinding() || working().bone().isUnderOfBinding()`
  (same sources as `SRTEditor.cpp:36-37` and `srt_MoveMode.cpp:215`);
- content bounds for gizmo/layout (or recompute live; see §3.1);
- skipped/invalid reason (no timeline, bound, singular, non-finite, out-of-range,
  hidden policy).

The snapshot must be frozen at press; the document's current values will change as the
first sample writes. Do not use `mKeyOwner.move` as both preview and press reference in a
way that lets sample 2 read sample 1's result. Per-target `basePos` is the only input to
`nextPos_i`.

### 5.2 Move key target policy (translation)

The channel model's own documented rule is in `docs/design/animation/channel-tracks.md`:
a linked frame (or a property with no split frame yet) writes/keys the property's
channels; on a split/partial frame, a field edit writes/keys the channel the field names;
a combined transform drag keys every channel it changes and a static channel writes its
base. Apply that deliberately to Move:

- **Which channels does translation change?** Position X/Y. A pure translation does not
  change centroid. Recommended: never write or create centroid channels during a
  translation gesture, even when creating a new Move property key, and never consider
  centroid-only keys as making the position animated. This is the only way to guarantee
  centroid animation is untouched, and matches "keep per-node authored centroid separate."
  If the owner wants the historical "Move key includes centroid" behavior on a brand-new
  linked key, that must be a separate explicit rule and test; it must still not overwrite
  an existing centroid key or change its easing/id, and it must not insert a centroid key
  when centroid has keys elsewhere unless explicitly authored. Flag this as an open
  decision because it changes an edge case of current single-target behavior (see §9).
- **Existing key(s) at the pinned frame**: edit the existing `ChannelKey` objects in
  place (`setValue`), preserving key pointer/stable id, easing, linked flag, proportional
  state and unrelated channels. Do not use `createChannelPusher` over an occupied frame.
- **Partial/split frame**: if a graphable channel has no key at the frame while another
  does or the frame is split, create only the X/Y keys the translation actually writes;
  set their linked bit according to the frame rule (`frameEditIsLinked` / existing split
  state: linked on a linked/default frame, `false` on a split/partial frame so a later
  Link/Separate decision stays coherent). Do not create centroid keys. Do not mark an
  existing split key as linked.
- **No key at frame, keys exist elsewhere (animated)**: if `keying::createsKeyOnEdit`
  (auto-key on, forced Move checkbox, or existing keys in position channels) says key,
  create missing X/Y keys seeded with the played value at the pinned frame, copy easing
  from the preceding key per component (same convention as `pushMoveChannel`), and write
  the moved values. If only centroid channels are keyed, treat position as static unless
  the owner decides property-wide keying; test the chosen policy.
- **Static property, auto-key off, Move force off**: write base values for X/Y only; no
  key creation. Undo restores base values. Rotate/Scale/centroid untouched.
- **Auto-key on or "Always key Move"**: create keys for X/Y for every writable root that
  does not already have keys at the frame, and edit existing ones. Mixed roots in one
  gesture must each follow their own target captured at press (one root base, one existing
  key, one new key). The group notification type is `Type_PushKey` on the first commit if
  **any** root created a key; otherwise `Type_ChangeKeyValue`. Later samples always use
  `Type_ChangeKeyValue` (the keys now exist). Undo removes only keys this gesture created,
  restores existing key values and base values; redo reapplies all of them.
- **"Always key Rotate/Scale"**: ignored/suppressed for group mode (and panel disabled);
  do not create Rotate/Scale keys on a translation gesture. For single-target legacy
  behavior, keep existing handling unless the owner opts to suppress there too; document
  the difference and test single-target remains unchanged.

Key creation and undo mechanism: reuse the proven `GrabNewObject<ChannelKey>` +
`TimeLine::createChannelPusher` pattern for keys that do not exist yet, but only for the
missing X/Y channel(s), and push those commands **before** the aggregate command inside
the same `ScopedMacro` (so `Stack::isModifiable` points at the aggregate). New key's linking
flag/easing set explicitly before pushing. Existing keys need no creation commands.
Alternative: make the aggregate command itself own insertion/removal of newly created keys
(like `SkeletonPoseCommand` does with `ChannelTrack::insertKey/removeKey`), but then it
must preserve key identity across undo/redo or accept new ids; if using that route, prove
with tests that undo removes only created keys and redo restores values/easing/linked
bits. The separate-command-in-macro pattern is closer to existing code and preserves the
created `ChannelKey` object pointer across undo/redo; whichever is chosen, keep one
aggregate value command last.

### 5.3 No clobber checklist

- Do not call `createChannelPusher` on an occupied frame for an existing key.
- Do not overwrite `linked`, `proportionalState`, `easing` of an existing key when only
  writing its value.
- Do not create keys for channels not written by translation (notably centroid).
- Do not lose the stable id/pointer of existing keys; selection focus and undo rely on
  pointer identity (`time_Selection.cpp` `refresh()` compares map pointers; recreating a
  key drops selection).
- Keep base values in the channel's own track; do not materialize a typed legacy key.
- Preserve centroid values even when base centroid differs from played centroid at the
  pinned frame (the partial-animation case). Test both existing centroid keys and only-
  base centroid.

### 5.4 Policy for skipped/refused roots (deterministic)

| Root condition | Recommendation | Result |
|---|---|---|
| null / no `timeLine` | skip, count as invalid | ignored; warning if non-empty selection yields nothing |
| selected ancestor also selected | deduped out before validity | not a target; moves with ancestor |
| hidden | include (open decision, recommend include) | emits gray/unemphasized? hidden root still written; its key animation moves it |
| bound (`isUnderOfBinding` current/working) | **skip** for multi-root group, warning once, gray/dashed outline | no keys/values touched; mixed set moves only writable roots; all bound → refuse, no command |
| singular/non-invertible parent, non-finite matrix | **skip** with warning + outline | same |
| local delta beyond channel range/non-finite | **skip** with warning | same; never silently clamp a claimed-exact move |
| root's own scale zero/singular | allowed | translation exact; only parent linear inverse matters |
| skipped leaves 1 writable root but selection had >=2 roots | keep group translation-only mode (no rotate/scale suddenly appearing) | group UI reflects original selection; only one moves |
| all roots skipped/invalid | refuse gesture | clear/leave no mode; one warning; no command on press/drag; `mRejectedTarget` policy defined |

Single-target bound behavior stays unchanged in this slice (writes + warns + gray), per
"single-target behavior unchanged"; the multi-root skip policy is an explicit product
decision to avoid pretending bound layers moved. If owner prefers refuse-whole-mixed-set
over skip, change the table before implementation and test accordingly; do not mix
policies per target.

---

## 6. Aggregate command, undo, notifications, reentrancy and lifetime

### 6.1 One gesture, one macro, one aggregate command

At the first drag sample that changes at least one value:

1. Compute all `nextPos_i` from press snapshots and `D`.
2. Open **one** `cmnd::ScopedMacro` with a clear undo name
   (`CmndName::tr("move multiple layers")` / single-target name preserved as appropriate).
3. Build one `TimeLineEvent` describing every node this gesture writes:
   - keyed roots: `pushTarget(node, TimeKeyPos(line, Move, pinnedFrame, component))` for
     each written component (X/Y; include components actually created/edited; dedupe
     exact duplicates);
   - base roots: `pushBaseValueTarget(node, TimeKeyType_Move)` (and keyed roots don't
     also get base targets);
   - event type `Type_PushKey` if any root creates a key on this first commit, else
     `Type_ChangeKeyValue`.
4. For each missing key this gesture creates, push `GrabNewObject<ChannelKey>` +
   `line.createChannelPusher(...)` (only missing channels) into the macro. Set easing
   (copy from previous key at frame-1 or default) and linked bit before pushing.
5. Construct and push **one** `GroupMoveCommand : cmnd::Stable` **last**. It holds a
   `QVector<Edit>` where each `Edit` has:
   - `ChannelTrack* tracks[2]` (Move X/Y), `ChannelKey* keys[2]` (existing or created),
     optional base-track writes (`keys[c] == nullptr` means base value for that
     component; group by target),
   - `bool createsKey[2]` / whether key object exists; previous values captured in
     `exec()` before first write (or captured from snapshot; either way restore exactly),
     previous base values for base writes,
   - `next` values; `modifyValues(QVector<...>)` rewrites them and applies immediately if
     executed (`mDone` like `AssignMoveTrackCommand`),
   - no easing/linked/proportional mutation for existing keys; created key commands own
     lifecycle.
   `exec()` captures previous values/base values, then writes next; `undo()` restores
   previous values/base values (created keys are removed by the pusher undo that runs
   after it; leaving their value restored to the seeded/previous value is fine as long as
   pusher removes them); `redo()` writes next again (pusher redo has reinserted created
   keys first). Because macro commands execute forward and undo in reverse
   (`Stack::Macro::tryExec/tryUndo`), aggregate must be last for `isModifiable`.
6. Grab **one** `TimeLineUtil::Notifier` whose event is the one above:
   `macro.grabListener(notifier)`. On macro commit the notifier calls
   `onTimeLineModified(event,false)` once; undo/redo of the macro calls it once with the
   same event and `aUndo=true/false`. Keep the aggregate pointer as the gesture command
   reference (`mCommandRef`).

On every later sample:

- If `stack.isModifiable(mCommandRef)` is false (undo/redo/another edit mid-drag), do
  **not** open a second macro/command. End/abort the gesture's writes (recommended) so a
  physical drag cannot split into two undo entries; hold state until release only to
  clear. (Alternative reopen would violate one gesture = one undo; decide and test.)
- Compute all next values; if none changed (quantized equality), do nothing (no event).
- Otherwise `mCommandRef->modifyValues(...)`, then send **one** `TimeLineEvent` with the
  same target list and `Type_ChangeKeyValue` via `mProject.onTimeLineModified(event,false)`.
  Do not use a per-target notifier, and do not construct a `ScopedMacro` per later sample.
  If using `TimeLineUtil::RewriteAnnounce`, be aware: its `begin()` opens/closes one macro
  and builder pushes creation commands + aggregate; its `step()` refuses when
  `isModifiable` is false and sends `mEvent`; but its `appendUniqueTarget` dedupes by
  `(node, type, frame)` ignoring `component` (`TimeLineUtil.h:266-274`), which would
  collapse Move X/Y targets into one. Either extend it deliberately or use an explicit
  per-component event builder; do not silently lose component targets needed by
  `TimeLineEditorWidget::selectCreatedKeys` (`TimeLineEditor.cpp:201-223`) and snapshots.

### 6.2 Undo/redo and event consequences

- Undo of mixed gesture: aggregate undo restores existing-key values and base values;
  pushers undo remove only created keys; `GrabNewObject` marks the created key canceled
  while its command remains in history (so pointer stays valid for redo/aggregate).
  Redo forward order: `GrabNewObject` redo, pusher redo reinserts the same key object,
  aggregate redo writes next values. Verify with assertions on key count, key pointer/id,
  easing, linked flag, proportional state, base values, centroid channels, and stack undo
  count == 1 for the whole gesture.
- `Notifier` event type `Type_PushKey` is retained for undo/redo notifications even when
  undo removes keys; `ObjectTreeModel::onTimeLineEvent` rebuilds rows for both
  `Type_PushKey` and `Type_RemoveKey` and `TimeLineEditorWidget::selectCreatedKeys` skips
  selection when `aUndo` (`TimeLineEditorWidget.cpp:497-510`). This is existing behavior;
  pin with a test that undo/redo of a group gesture updates rows and does not corrupt
  selection.
- `ObjectTreeModel::rebuild()` emits `rowsChanged` and maybe `selectionChanged` if
  selection lost; MainWindow re-announces selection on `rowsChanged`. During a group drag
  the first `PushKey` therefore triggers the same-selection guard (§6.3); after the
  gesture, undo/redo tree rebuild triggers a full reinit because `mCurrent` is not
  editing (or EventType_TimeKey reset runs first). Make sure the no-op guard does not
  prevent a post-undo refresh: `updateEvent(EventType_TimeKey)` while not editing must
  reset the mode/target previews (existing behavior), so either order gives fresh state.
- `TimeLineEvent` has a single `type` for mixed base+key targets. Using `Type_PushKey`
  when any key was created and putting base writes in `baseValueTargets` is the only
  shape that both rebuilds tree rows and refreshes property/timeline listeners. Note
  `TimeKeyBlender::clearCaches(TimeLineEvent&)` only walks `targets()`, not
  `baseValueTargets()` (`TimeKeyBlender.cpp:323-340`), while `BoneKeyUpdater` reads both.
  `updateCurrents` currently recomputes SRT for every node unconditionally, so base-only
  changes still blend; still, do not rely on `clearCaches` alone for base targets, and
  test render/expans refresh for a base-only target in a mixed gesture. (This is a latent
  inconsistency worth fixing in a separate hygiene change if caching is tightened.)
- `PropertyWidget::onKeyUpdated` refreshes rows on any timeline event;
  `TimeLineEditorWidget` refreshes keys and repaints; `Driver::updateKey` marks pending
  blend and returns early while `mOnUpdating > 0`, then `flushPendingBlend` runs once at
  paint. Group mode should not add a second blend/paint path.

### 6.3 Reentrant selection/tree announcements

**Same-selection guard.** In `SRTEditor::setSelection(represent, selection)`:

```
if (mCurrent && !mRoots.isEmpty() && resolvedRoots == mRoots) {
    return true; // preserve mode, press snapshot, command reference
}
```

Compare resolved selection roots (node pointers in order), not raw selection vector, and
also ensure the current mode/target set is valid (if the previous init failed and
`mCurrent` is null, rebuild). This mirrors `FFDEditor::setSelection` (`FFDEditor.cpp:192`).
On `EventType_Tree`, clear `mCurrent`, `mRoots`, snapshots and raw pointers first; the
model's re-announcement after pruning will call `setSelection` with surviving nodes and
rebuild. Do not attempt to compare/dereference stale pointers before clearing.

**Editing guard.** `SRTEditor::updateEvent` must continue to ignore `EventType_TimeKey`
(and frame/resource events) while `mCurrent && mCurrent->isEditing()`, as it does now
(`SRTEditor.cpp:243-251`), because the gesture's own event is not news. Add `EventType_Tree`
**before** this check: a tree restructure must always drop raw targets even if a mode
somehow reports editing. Also fix `resetCurrentTarget()` to clear target/mode when
`initializeKey` fails; otherwise stale `KeyOwner` survives singular transitions. On
external `setSelection` with different roots mid-drag, finalize the gesture (last pushed
command remains the completed undo entry) and build the new set; do not keep writing old
roots from the new selection's press.

**Frame pin.** `pinnedFrame` is taken at press and used for all command writes and event
targets; `updateEvent(EventType_Frame)` is ignored while editing. At non-editing frame
change, rebuild target previews/snapshots at the new frame. `SRTEditor::updateParam`
changing mode/autoKey/checkboxes currently calls `resetCurrentTarget` even while editing
(`SRTEditor.cpp:211-229`); for group mode either defer the reset while `isEditing()` or
refuse param changes mid-drag (and apply on release) so UI toggles cannot delete the mode
holding the press anchor. At minimum, a changed param should cancel/commit deterministically
rather than silently losing samples; test.

**Lifetime.** Raw `ObjectNode*` in roots, snapshots, mode and command edit records are safe
only while the tree owns the node (or an undo command holds a detached node). `EventType_Tree`
drop protects against a restructure that removed a node; the tree re-announcement rebuilds
from surviving selection. The aggregate command holds `ChannelTrack*`/`ChannelKey*` into
`TimeLine` objects; this is the same lifetime assumption existing SRT/FFD commands make,
but because there are N of them and nodes can be deleted later, add a targeted test for:
gesture → delete a node/unrelated edit → undo/redo order or project close (no dangling
deref/crash under the existing command stack). If feasible, use `util::LifeLink` for
editor-owned node references or clear them on Tree; do not store `TimeKey*` beyond what the
key lifecycle commands keep alive (created keys are kept alive by `GrabNewObject` while
undone; removed keys are deleted only after command destruction). Avoid caching
`TimeLineEvent::Target` pointers in a long-lived member after the macro listener is
destroyed.

---

## 7. Tests: existing coverage, gaps and red-before plan

No tests were run for this audit; the coverage below is from reading `tests/`.

### 7.1 Existing coverage and gaps

| File | Covers | Gaps relative to this slice |
|---|---|---|
| `tests/srt_keys.cpp` | single FolderNode via direct `SRTEditor::updateParam/setTarget`; static base edits, existing key, auto-key, checkboxes, multi-sample absolute drag, Alt pivot, rotation/scale/centroid modes, one manual `editor->updateEvent(TimeKey)` own-event check | no Driver/selection routing, no multi-selection, no `rowsUpdated→setSelection` reannouncement path (the live reentrancy is missed), no `EventType_Tree`, no collapsed/hidden/bound/singular parent, no group pivot/bounds/gizmo, no partial/split/linked keys, no centroid-preservation test, no no-op press/release, no pinned frame, no aggregate command/notifier/undo-redo for multiple targets, single tree fixture without layers/images |
| `tests/srt_symbol.cpp` | single `Symbol` geometry, focus hit regions, rotation knob top-edge orientation, cursors, theme ink, DPR frame, review screenshots | no group symbol/union box, no disabled rotate/scale/pivot hit targets, no skipped-root styling, no multi-root single-symbol invariance check |
| `tests/srt_content_bounds.cpp` | nested folder local-space union, rotated child world AABB in folder space, hidden child excluded from folder union | no world-space group union helper, no rotated/non-uniform parent mapping to world AABB, no invalid/empty/fallback bounds, no hidden root semantics, no documentation test for FFD/bone/raw-mesh limitations |
| `tests/ffd_selection.cpp` | target roots dedupe (folder+descendant, non-mesh skip), multi-selection order, same selection across key/frame, tree restructure drops raw roots then reannounce rebuilds, one-command undo across two targets, real multi-target stroke, own event/reannounce safety for FFD | not SRT: FFD walks subtrees while SRT edits own nodes; no SRT key/mixed base/existing/new/partial/linked/centroid behavior; uses GL display harness whereas SRT target/key tests can be headless |
| `tests/pose_keying.cpp` etc. | model-2 auto-key/static base and keying rules | no SRT multi-target mixed target transaction; no linked/split test at translate level |

### 7.2 New gate(s)

Register normal ctest entries via `ae_test_binary` in `tests/CMakeLists.txt` following TEST-
RULES (Qt Test for Qt/editor integration; Catch2 only for pure helpers if any). Suggested:

- `tests/srt_multiselect.cpp` — `headless` QtTest (QTEST_MAIN) or split into a `headless`
  editor/Driver gate plus a `unit` pure-geometry gate. No fixed sleeps; use direct
  `updateCursor`/frame/selection calls and explicit undo operations. Drive a synthetic
  `AbstractCursor` and `Driver`, mirroring the MainWindow wiring (connect
  `project.onTimeLineModified` to `driver.updateKey` and a re-announce lambda, or instantiate
  the real ObjectTreeModel connection path where feasible). Assert both values/keys and
  `TimeLineEvent`/undo stack state.
- Extend `tests/srt_symbol.cpp` (or add `srt_group_symbol.cpp` headless) for group symbol
  hit/draw; keep existing single-symbol cases untouched as the single-target regression
  lock.
- Extend `tests/srt_content_bounds.cpp` with a pure group world-AABB helper test (or put
  the helper in `srt_ContentBounds` so it is testable unit-level); catch empty/invalid and
  affine parent cases.
- If ToolViewModel/Tools panel copy is changed, extend existing tool panel/view-model
  gate (off-screen capture matrix) or add model-level assertions for group-mode row
  enabled/visible/status; follow `tools_panel` precedent without adding hardware/display
  dependency if possible.

### 7.3 Red-before test matrix (write these first, watch each fail for the right reason)

1. **Routing/dedupe**
   - `Driver::setTool(SRT)` then `setSelection(nullptr,{a,b})` exposes both targets in
     document order; switch away and back keeps both.
   - `setSelection(folder,{folder})` single target unchanged; `setSelection(nullptr,
     {folder, child})` resolves only `folder`; child local/keys untouched after drag;
     child world moves once with folder.
   - Selected node inside collapsed folder (selectionNodes has it, represent null) still
     targets it; empty selection clears mode with no rejection/ban.
   - Hidden node policy (include or skip per decision) and invalid/no-timeline skip;
     all-invalid refusal warns once and creates no command.
2. **Reflow/reentrancy/tree lifetime**
   - Real reannounce path during the first `Type_PushKey` drag sample: drag with auto-key
     across 3+ samples remains one gesture and ends with the full displacement, one
     command, one undo restores all; before the same-selection guard this fails
     (mode destroyed on first PushKey).
   - Direct `editor.setSelection(same roots)` mid-drag is a no-op; `editor.updateEvent
     (TimeKey)` mid-drag ignored; `updateEvent(Tree)` drops targets before any read and
     reannounce rebuilds; test with a restructure that removed/deleted a selected node
     under ASan or with the same pattern as `ffd_selection` (no crash, empty targets until
     reannounce).
   - Drag frame pinned: change animator frame after press/first sample; keys still land
     at press frame and undo restores there. Param toggle mid-drag does not silently lose
     the command (per chosen policy).
   - Mid-gesture undo/non-modifiable: next sample does not create a second macro/undo entry
     (per chosen abort policy).
3. **Group symbol/bounds**
   - Two roots in different parents under rotation/non-uniform scale produce union AABB
     whose four world corners match independent corner mapping; hidden child of folder
     excluded per `contentBounds`; empty/invalid root fallback deterministic.
   - `GroupSymbol::findFocus`: center/interior → Trans, corner/edge/knob/Alt-pivot points
     never return Scale/Rotate/Pivot, outside → TERM; drawn ink exists and single-digit
     no change to `srt_symbol` expectations.
   - Group pivot is AABB center; Alt-drag changes no centroid/key; single target rotation/
     scale/pivot tests remain unchanged.
4. **Exact translation**
   - Single target under rotated + non-uniformly scaled + sheared (via nested rotated
     grandparent scaled parent) affine with non-zero centroid: world content point moves
     exactly by `D`; local pos delta equals `P^-1 D`; centroid/rotate/scale keys and values
     bit-identical; sample count 1 vs N equal.
   - Two roots with different parents move same world `D`, different local deltas;
     world/expans (not just key value) checked after `flushPendingBlend`/blend update.
   - Singular parent / zero-scale parent: deterministic skip/refusal, no NaN/inf, no
     writes to invalid root, valid sibling still moves; own scale zero with invertible
     parent moves correctly; near-zero/out-of-channel-range guard.
   - Bound root mixed with unbound: bound root's keys/values unchanged, warning once,
     unbound moves, gray outline; all-bound refuses no command.
5. **Key states and undo**
   - Mixed roots: static base + existing key at frame + animated no key at frame (auto-key)
     + forced-key checkbox; each writes the intended destination; one gesture one undo
     entry; undo restores base, existing key values (and preserves key pointer/id/easing/
     linked/proportional), removes only created keys; redo reapplies; repeat undo/redo.
   - Partial/split/linked frame: an existing X/Y linked keyframe without centroid keys is
     edited in place (not replaced, key id/easing/linked preserved); split X-only / split
     X/Y frame policy creates only the channels it writes with correct linked bits;
     existing centroid key/value/easing/linked/proportional and centroid curve at
     neighboring frames are unchanged by translation (red before: old writer replaces
     keys/creates centroid keys); base centroid differing from sampled centroid preserved.
   - No-op: press+release with autoKey and "Always key Move" creates zero commands/keys;
     zero-delta/quantized-same drag same; first real change opens exactly one macro.
   - Group rotation/scale/centroid mode honesty: Mode 1 refused for group (no command),
     `FocusType` never scale/rotate, no Rotate/Scale keys created even if legacy
     checkboxes were set; single-target "Always key Rotate/Scale" test still unchanged.
   - Event content: first-commit `Type_PushKey` when any target creates a key, carrying
     all keyed nodes/components + baseValueTargets for static roots; later samples
     `Type_ChangeKeyValue`; exactly one event per sample, not per target; no event on
     no-op.

Each new failure should be verified to fail for the intended assertion before the
implementation change (red-before), especially the reentrancy test (it must fail because
the drag is reset, not because a fixture is incomplete), the partial/centroid tests, and
the group-handle tests.

---

## 8. Implementation slices

**Slice A — routing, target set, safety (small, no new math).**
- Add `srt::targetRoots` helper + `SRTEditor::setSelection`/`targetNodes`.
- Route `Driver::setSelection` and `Driver::setTool` for SRT; keep `setTarget`
  compatibility; return semantics for empty vs rejected.
- Add same-selection guard, `EventType_Tree` drop before pointer use, failed-reset clear,
  param-mid-drag policy.
- Keep one root on legacy single-target `MoveMode`/`CentroidMode`; group placeholder can
  be a target-set-only state if needed, but tests for routing/safety/tree/reannounce must
  pass here (red-before first). Do not leave a group target accepted without a mode in the
  shipped slice; pair with Slice B before exposing UI.

**Slice B — group bounds/symbol + exact translation-only gesture.**
- Add world-AABB helper (reuse/extend `srt_ContentBounds`), group symbol/options with
  move-only focus/hit/draw, group pivot center, skipped-root outline/warnings.
- Add `GroupTranslateMode` for resolved roots >= 2: press snapshot (pinned frame, parent
  linear inverse, basePos, key plan, skipped flags, bounds), absolute world delta,
  translation-only hit testing, Alt ignored, no centroid changes, no camera/sampling
  changes.
- Tests: group symbol/bounds, exactness under affine parents, singular/range guards,
  bound/hidden policies, sample-count independence, no-op. Single-target symbol and
  `srt_keys` regression must remain unchanged. (Group mode may still use legacy key writer
  only if tests prove no mixed/partial targets; do not ship until Slice C writer is in.)

**Slice C — channel-aware key writer + aggregate command + notifier.**
- Factor shared Move position key capture/write logic (linked/split aware, preserve
  existing keys, no centroid clobber). Use `GroupMoveCommand` aggregate + one `ScopedMacro`
  + one notifier/event; creation commands before aggregate-last; undo/redo created-key
  lifecycle; target snapshot; mixed base/existing/new; mid-gesture non-modifiable abort.
- Wire single-target translation to the same writer if owner accepts single-target edge
  fixes; otherwise keep a clearly documented temporary single-root legacy bridge and add
  a follow-up blocker note. Tests: mixed key states, partial/split/linked/centroid,
  undo/redo, one command, event types/targets, reentrancy on real PushKey path.

**Slice D — Tools/Inspector UX and polish.**
- ToolViewModel/ToolWidget group state; disable/hide Centroid mode and Rotate/Scale key
  checkboxes with translated copy/status; inspector neutral multi-selection state;
  warnings for skipped roots; docs (`docs/design/transform` and maybe channel-tracks
  cross-reference); test model/panel rows.
- Run targeted gates via `heavygate`, then full suite at integration per AGENTS.md; no
  claims of group rotate/scale.

---

## 9. Blockers and open decisions for the owner

These are the points that must be answered/confirmed before coding; recommended defaults
are in brackets.

1. **Single-target edge fixes vs strict bit-identical behaviour.** The existing Move
   writer clobbers partial/split/linked keys and inserts centroid keys on a pure
   translation. Fixing this for the shared translation path changes edge-case single-
   target behaviour. [Recommend: use the corrected writer for single-target translation
   too; keep single-target rotation/scale/pivot/Centroid mode and gizmo bit-identical, and
   add red tests proving old corruption before changing it. If strict bit-identical is
   non-negotiable, isolate the legacy writer to single root and record a blocker for
   affine slice.]
2. **Centroid on new Move keys.** [Recommend: pure translation never writes or creates
   centroid channels; linked/split aggregation is over graphable position channels X/Y.
   This conflicts with the channel-tracks note "transform tools key centroid with the
   position" in the new-key case; owner must choose whether to amend that rule or
   explicitly preserve centroid animation by not keying it. Do not silently keep the
   current clobber.]
3. **Group handle/mode surface.** [Recommend: hide rotation/scale/pivot handles and draw
   only move frame; disable Move Centroid mode and Always-key Rotation/Scale with visible
   translated copy/status; refuse group Centroid mode. Alternative visible-but-disabled
   handles are acceptable only if clearly disabled with copy.]
4. **Bound roots in a mixed set.** [Recommend: skip bound roots, gray/dashed outline,
   one warning; all-bound refusal; single-target bound behaviour unchanged. Alternative
   refuse the whole mixed gesture if product prefers no partial movement.]
5. **Singular/out-of-range/non-finite roots.** [Recommend: same skip+warn+gray policy as
   bound; all invalid refuse; never clamp a claimed-exact move silently. Decide whether a
   near-singular determinant threshold should degrade to skip at a documented bound.]
6. **Hidden selected roots.** [Recommend: include hidden roots in the target set (tree
   selection is explicit; single-target allows them); hidden descendants of a selected
   folder move through hierarchy. If excluded, require gray/warning rather than silent
   drop.]
7. **Folder+descendant dedupe and effective root count.** [Recommend: dedupe to outermost
   selected node; if effective roots == 1 use existing single-target mode/handles; group
   UI keyed on resolved root count, not raw tree selection count. Document that the
   descendant's own keys are untouched.]
8. **Group frame/pivot convention.** [Recommend: world-aligned AABB union of root content
   bounds, pivot at AABB center, world-aligned box for translation slice; omit oriented
   frame and group Alt pivot until affine/group-rotation design. Bounds limitations
   documented (`contentBoundsForNode` raw geometry, ignores FFD/bone deformation, visible
   child union).]
9. **Move keying policy when only centroid keys exist.** [Recommend: decide explicitly
   whether keying is over position channels X/Y (consistent with inspector
   `assignMovePosition`) or all Move channels; if position-only, a centroid-only animated
   property stays static for translation unless auto-key/forced Move creates position
   keys. Add a test for the chosen answer.]
10. **Mid-gesture non-modifiable command / undo.** [Recommend: abort further writes,
    keep the already committed single command; never open a second macro/undo entry.
    Also define param-toggle mid-drag behavior (defer/cancel) and test.]
11. **ToolViewModel/group UI notification API.** [Recommend: expose group-active/effective
    target count from driver/selection to ToolWidget/ToolViewModel; update on selection
    and tool switch; do not infer from `SRTParam.mode`. Inspector remains single-target;
    multi-selection shows no stale target and ideally a neutral explanation.]
12. **Notification/caching hygiene.** `TimeKeyBlender::clearCaches(TimeLineEvent&)` ignores
    `baseValueTargets`; current full `updateCurrents` masks it for SRT, but mixed
    base+key group events will exercise it. [Recommend: add a targeted assertion/test that
    base and keyed roots both render/expand after a mixed gesture; fix `clearCaches` to
    include baseValueTargets if any cache path depends on it, as a small separate change
    with its own test.]

With decisions 1-2 accepted and defaults for 3-11, the translation-first slice is
implementable without changing single-target rotation/scale/pivot semantics and without
claiming any group rotation/scale exactness. The main blockers are not math (translation
is already exact); they are the target-set/reentrancy safety, the Move key writer's
partial/split/centroid corruption, and the honest product surface for a move-only group.
