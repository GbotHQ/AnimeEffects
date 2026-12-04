# Skeleton animation: one rest rig, per-bone channels

Status: core, blender, editors, timeline and graph rows, per-bone scale, per-bone
translation, IK constraints, the named rig outliner, per-bone rotation limits,
copy-rotation links and rest-bone reparenting landed (format 0.27, 2026-11-24),
with the rig badge in the object tree, an IK-handle Move gesture, a named pose
library, cross-rig sockets, bone duplication and pole-controlled IK. Named rest
variants, their stable-id switch and the Bone/Pose authoring surface are landed,
with read-only rig validation and explicit legacy multi-pose guidance in the Bone
panel. Persistent stable-id bone visibility/lock landed in format 0.28 (block v12,
2026-11-25), followed by animatable per-effector IK/FK weight in format 0.29
(block v13).

This note replaces the "a `BoneKey` is a timeline key, a `PoseKey` is a whole-skeleton
key" model for new animation. It keeps the part of the old model that is good for a
2D cut-out tool: **a rig is scoped to a layer or folder, and its subtree is the art it
deforms**. It changes the part that was incidental: the rig is no longer an animation
sample, and a pose is no longer a stored copy of the whole skeleton.

## 1. Why

The old model had three costs that compounded:

- `BoneKey` inherits `TimeKey`. Entering the bone editor at a frame with no key allocates
  an empty one, so the rig is frame-local. A rig edit at frame 100 can create a new
  one-bone skeleton from frame 100 onward.
- `PoseKey` owns a clone of the entire `Bone2` tree; only `mRotate` varies between poses.
  Blending walks the trees by index with one time factor and one easing.
- Weights use the stable `boneId`; pose blending uses tree order. Two identities and two
  parallel trees have to stay in sync by hand (`PushNewPoses`, delete/insert patches).

The result is a system where an **asset** (the rig) is stored as an **animation sample**,
and an **animation** (the pose) is stored as a **copy of the asset**.

## 2. The model

```
TimeLine
 ├─ Skeleton (one per owner, not a TimeKey)
 │   ├─ rest variants: named Bone2 trees, stable boneId, rest transform, envelope, bindings
 │   ├─ variant switch: one step-held scalar channel (stable variant id)
 │   ├─ per-bone channels: rotate, translate X/Y, scale X/Y, IK weight (shared by boneId)
 │   ├─ per-bone IK: effector -> target bone + chain length (variant rest data)
 │   ├─ optional IK pole: selects the chain's bend branch (variant rest data)
 │   ├─ per-bone rotation limit: enabled + [min, max] (variant rest data, radians)
 │   ├─ per-bone copy rotation: target bone + weight + offset (variant rest data)
 │   ├─ bone display state: hidden/locked by stable boneId (shared by all variants)
 │   └─ influence caches (derived, never loaded)
 └─ legacy Bone/Pose maps (old files only)
```

- **The rig is rest data.** It is edited in an explicit bone mode and it does not move
  when the playhead moves. A rig edit is one undo command, not a key.
- **Every bone owns channels.** Rotation, translation and scale are scalar `ChannelTrack`s
  with their own keys, easing and proportional state. The timeline can show one row per
  bone channel; the graph editor can plot them independently. Scale X/Y default to 1 and
  may be negative (a mirror).
- **A pose is sampled, not stored.** `Skeleton::samplePose` writes the current values into
  the existing `PoseKey::Data` runtime snapshot. `PosePalette`, the influence maps and the
  renderer keep reading that snapshot, so the render boundary does not change.
- **A constraint is evaluation, not animation.** IK runs on the sampled pose AFTER the
  channels are read and writes only the pose's rotations. The channels are untouched, so
  turning the constraint off restores the FK animation bit-exactly, and undo/redo of a
  channel edit replays the same solve deterministically. A hard **rotation limit** clamps
  the pose's local rotation twice: with the sampled FK value (before the pose's world
  update) and again after the IK solve. A chain that would need to bend past it misses
  the target, which is the honest result of a hard constraint. An optional **IK pole**
  selects the bend branch: a straight chain is seeded toward the pole, then FABRIK's
  intermediate joints are reflected through the base-target line when they lie on the
  wrong side. Reflection preserves segment lengths and target reach exactly.
- **IK/FK weight is an animatable effector channel.** `Channel_IkWeight` defaults
  to 1, so every existing constraint keeps its exact solve. Zero skips the solve
  and leaves the FK channels bit-exact; a value between blends each segment's
  WORLD angle from its FK value to FABRIK's solved value, then derives the local
  rotation under the already-blended parent. Full weight keeps the historical
  vector-delta path unchanged. FK gestures treat a chain as driven only while its
  effector's evaluated weight is above zero, and the Pose panel exposes the
  effector's weight beside its precise transform fields.
- **A control bone is a bone.** A parentless bone with no envelope is already a handle; the
  translate gesture moves it, and a target may be any bone outside the chain and outside
  the effector's subtree. There is no second object type (no separate "controller"),
  which is what keeps the rig one authored tree.
- **A rig variant is another rest tree, not another animation.** Variants are named,
  ordered and selected by one step-held integer channel. Per-bone channels remain keyed
  by `boneId`, so one animation drives every corresponding bone; a bone present in only
  one variant simply has no consumer in the others. The Pose tool follows the variant
  selected at the playhead, while the Bone tool can open any variant for rest editing.
  Influence and binding caches are rebuilt when the runtime variant changes. Variants
  may differ in topology; authored weights for absent bone ids are ignored, and new ids
  need their own bake/envelope.
- **A "pose key" survives as a command.** "Key whole pose" writes every animated bone's
  rotation channel at the playhead; a pose preset is a named map of per-bone values
  (rotation, translation, scale, IK weight) captured from the evaluated pose and stored on the
  Skeleton. The convenience remains; the whole-skeleton copy does not.
- **A preset is data, and its undo is value-replayed.** Applying one writes one key per
  channel through `SkeletonPoseCommand` (one undo step); the command copies the preset's
  values, so deleting the preset afterwards does not break the undo. The library edits
  (`AddPosePreset`/`RemovePosePreset`) are their own commands; names are unique and a
  preset naming a bone the rig no longer has skips it.
- **Identity is `boneId` everywhere.** Channel maps are keyed by `boneId`; the GPU index is
  derived from tree order at build time. Nothing indexes two trees in parallel.
- **A socket is a rigid binding, not a second influence.** The socketed node's own SRT is
  replaced by `ownerOuter * boneTransform * (ownerWorld^-1 * nodeWorld)`, evaluated at the
  rig's bind frame; its children inherit that transform. Unbinding returns the node to its
  own SRT exactly (the binding only overrides `outerMatrix`; `isAffectedByBinding` selects
  it). The binding mode's in-rig self/ancestor rules are the socket action's too.
- **An IK-driven bone is a handle.** The pose tool's Move gesture on a bone any active
  chain contains translates the constraint's TARGET instead (found through
  `Skeleton::ikEffectorFor`), so the hand follows the cursor and the chain re-solves; the
  effector's own rotation/position channels are untouched. The target is a control bone,
  whose Position rows are the animation a handle needs. The Rotate gesture still refuses
  such a bone (its solved rotation is not an FK channel).
- **Every pose value is clamped before it is read by anything.** The limit is the pose's
  `mRotate` range, not an offset from the rest rotate; the UI authors degrees and the
  document stores radians.
- **A bone has a NAME.** `Bone2::mName` is rest data; empty means unnamed and the UI falls
  back to the pre-order number ("Bone 5"), so a rig without names reads sensibly and a
  file never needs names written. `Skeleton::boneLabel` is the one label the timeline
  lane ("Hip Rotation"), the IK log and the outliner use. Renaming is one undo command
  (`RenameBone`); it is not a timeline event, so an undo from the menu refreshes the
  outliner through the command's own listener rather than rebuilding the influence map.

## 3. Scope and nesting

The owner is still the nearest ancestor node with a `Skeleton`. The subtree it skins is the
deformation domain. Nested skeletons are separate domains. **A node OUTSIDE the subtree can
be socketed to one of the rig's bones** (`BoneEditor::socketSelectionToBone`, the Bone
panel's Socket selection action): the node rigidly follows the bone, and its own subtree
follows it. The binding matrix is `ownerWorld^-1 * nodeWorld` - the owner need not be an
ancestor - and the rig's binding caches rebuild even when the rig has no influence target,
because a socketed prop is exactly that case. The owner and its ancestors are refused (the
rig cannot follow its own hand). Smooth weights still cannot cross a skeleton boundary:
either put the rig at the lowest common ancestor, merge, or split the artwork so the joint
is covered by one rig. This is deliberate and matches what Moho's nested bone layers do.

One layer or folder owns at most one skeleton. That skeleton may own several named
rest variants (shape-shifting or Harmony-style multi-pose rigs), selected by a keyable
step-held stable-id switch. A variant is a full `Bone2` tree with its own geometry,
envelopes, constraints and bindings; channels and authored weights stay addressed by
stable `boneId`. Reordering or removing variants never retargets the switch.

A file with several legacy `BoneKey`s keeps the legacy path. This is deliberate, not a
missing convenience: each legacy `PoseKey` belongs to one `BoneKey`, so those timelines
can carry independent animation streams for the same bone. New variants intentionally
share one channel stream per `boneId`. Merging the old streams would either blend one
variant's keys into another's active interval or require baking; neither is lossless.
The Bone panel therefore names the legacy state and hides rest-only actions instead of
offering a destructive "migration". A future explicit path must either bake the old
streams with the user's consent or introduce per-variant channel overrides; automatic
conversion still refuses ambiguous multi-pose data.

## 4. What is compatible

- A **<= 0.26** file with `BoneKey`/`PoseKey` maps loads through the existing reader and
  renders exactly as before.
- A new **0.27** file writes a `Skel_` block inside the `TimeLine` block: rest bones and
  per-bone channels. The legacy `Bone`/`Pose` maps are empty for that timeline.
- **0.28** appends the stable-id bone display table to that block (block version 12).
  A 0.27 block has no table and loads visible/unlocked; every layout from 3 through
  12 remains readable. Display state changes never alter deformation or animation.
- **0.29** adds `Channel_IkWeight` and gates the preset's weight field at block
  version 13. A missing track means 1, so old rigs keep their exact IK solve; old
  presets load with weight 1.
- A legacy file is converted lazily, in one undoable step, when the user first edits a
  bone or a pose:
  - the single `BoneKey` becomes the rest tree (its `mRotate` is zeroed; pose data was in
    the `PoseKey`s);
  - each `PoseKey` becomes one rotation key per bone at the pose's frame, carrying the
    pose's single easing;
  - the old `BoneKey`/`PoseKey` objects are removed from the timeline.
  If a file has multiple `BoneKey`s with different authored geometry (a real multi-pose
  rig), conversion is refused and the legacy path stays; explicit legacy-to-variant
  migration is not built.
- Weights stay where they are: `SkinWeights` on the owner node, per influenced node, keyed
  by `boneId`. A save keeps the bake-time mesh signature.

## 5. Data model

```cpp
class Skeleton {
    enum Channel { Channel_Rotate, Channel_TranslateX, Channel_TranslateY,
                   Channel_ScaleX, Channel_ScaleY, Channel_IkWeight };
    class BoneChannels {                 // one bone's sparse tracks
        std::array<std::unique_ptr<ChannelTrack>, Channel_TERM> mTracks;
    };
    struct RigVariant { int id; QString name; std::unique_ptr<BoneKey> rest; };
    std::vector<RigVariant> mVariants;    // base is always index zero
    ChannelTrack mVariantSwitch;          // step-held stable variant id, timeline slot zero
    QMap<int, std::unique_ptr<BoneChannels>> mChannels; // by boneId, shared across variants
    QMap<int, BoneDisplayState> mBoneDisplay; // by boneId, shared across variants
    QList<BoneKey::Cache*> mCaches;       // derived; rebuilt for the runtime variant
};
```

- `Bone2` gains `mTranslate` (parent-local offset applied before the rest direction),
  `mScale` (x along the bone, y across it), a 2x2 `mWorldLinear` and root rotation support
  (`mWorldAngle = mAngle + mRotate`; the old code ignored the root's `mRotate`).
- **The world linear part is a 2x2, not a scale vector.** A per-bone scale vector cannot
  compose through a rotated parent (and a non-uniform scale under a rotation produces
  shear), so `updateWorldTransform` composes `L = L_parent * R(localAngle + rotate) *
  S(scale)` and the child's offset is `L * (localPos + translate)`. While no scale is
  authored anywhere above a bone, the legacy expression is used unchanged and
  `mWorldLinear` is the exact rotation - existing renders stay bit-identical.
- **Scale cannot travel in a dual quaternion.** `PosePalette` builds the same
  rotation-only matrix as before for an unscaled bone; for a scaled one it builds
  `T(pose tail) * (L_pose * R(-rest angle)) * T(-rest tail)`, the exact bind-pose skin
  matrix, and sets `hasScale()`. `MeshTransformer` then picks the matrix (linear blend)
  variation instead of the dual-quaternion one, and uploads the palette through the same
  `BonePalette` uniform block: one `mat4` per bone, 256*64 = 16384 B, the guaranteed block
  size. The upload is PACKED to 16 floats per bone: `QMatrix4x4` is 68 bytes in Qt 6 (16
  floats plus a flags member), so uploading a `std::vector<QMatrix4x4>` raw would shear
  every bone after the first.
- A channel's default is the rest value: rotation 0, translation (0,0). A base value is
  real authored data (an unkeyed offset), exactly as Move/Opacity already treat one.
- `Skeleton::samplePose(time, PoseKey::Data&)` ensures the pose shadows match the rest tree
  (by `boneId` **and originating rest bone**, not index) and writes the sampled values. The
  pose tree is cached and rebuilt only when the rest tree revision or variant origin
  changes.
- **The Bone tool's outliner is the rig's identity surface.** `BoneEditor::boneRows()`
  walks the rest tree pre-order and exposes `{id, name, depth, selected, ikDriven,
  hasIkTarget, ikChainLength}`; `selectBone` mirrors a click into the current mode's
  Focuser (the canvas highlight follows) and `renameBone` is the one command. The
  selection outlives a mode rebuild (a rig edit or key change recreates the mode) while
  the bone is still in the rig; a target change clears it. `IMode::focuser()` is how the
  editor reads the mode's selection without a per-mode switch.
- **IK is FABRIK on the pose's joints, converted back to bone rotations.** `Bone2` carries
  `mIkTargetBoneId` and `mIkChainLength` (rest data). `Skeleton::solveIk` collects the
  chain root-most first; a parentless root is the fixed BASE (its own tail does not move
  when it rotates) and a non-root bone is one segment, so a chain of 1 is the aim/look-at
  case. A backward pass pins the end on the target and a forward pass pins the base; the
  segment lengths stay exact, so an unreachable target straightens the chain instead of
  asymptoting. Each segment is then turned toward its joint with `getAngleDifferenceRad`.
  `ikTargetIsValid` is the one rule the solver and the authoring mode share: the target may
  not be the effector, a chain member, or a descendant of the effector.

## 6. Format

`Skel_` block after the regular `TimeMap_` blocks:

```
s32 block version (13)
s32 bind frame
u32 variant count
for each variant: s32 stable id, name, u32 top-bone count, recursive Bone2 rest payloads
u32 channel-bone count
for each: s32 boneId, u32 channel count,
          for each: s32 channel, ChannelTrack payload
u32 pose-preset count + presets (each bone: rotate, translate, scale, IK weight)
variant-switch ChannelTrack payload
u32 bone-display count
for each: s32 boneId, bool hidden, bool locked
```

The block is authored data, so it bumps the minor version and is read, not skipped. The
current block version is 13: version 3 added per-bone translation and scale, version 4
the IK pair, version 5 the authored bone name, version 6 the rotation limit, version 7
the copy-rotation link, version 8 the pose presets, version 9 the named rest variants,
version 10 stable variant ids in the switch, version 11 the optional IK pole target,
version 12 stable-id bone visibility/lock and version 13 the per-effector IK/FK weight
channel plus its preset value.
Versions 1-2 were in-tree intermediates and are refused; every layout from 3 onward is
read with its own field gates. A version-9 switch is positional and is loaded by assigning
ids 1..N, preserving its meaning. The influence caches are
not written (0.21 rule). A 0.29 reader that sees both `Skel_` and the legacy maps uses
`Skel_`; a legacy file has only the maps.

## 7. UI

- The timeline shows ONE `Skeleton` summary lane under the owner: a union of the per-bone
  keys, one marker per frame. A pose gesture can key every bone, so one row per bone
  channel would turn a 33-bone rig into 99 rows; the GRAPH panel lists the individual
  bone channels and their curves. Both read the same `ChannelKey`s, so selection, move,
  undo and per-key easing still go through the existing key machinery.
- The bone mode edits the rest tree; the pose mode writes the bone channels at the
  playhead. "Key whole pose" is a command over all animated bones.
- The pose tool's **Scale bone** mode (row 3) drags in the pressed bone's own frame: along
  the bone stretches Scale X, across it squashes Scale Y. References are frozen at the
  press (the bone's rest length and its envelope's root radius), so the gizmo cannot chase
  itself; one drag writes both channels as ONE command and one undo. The frame axes come
  from the scratch pose's `worldLinear`, so a rotated or already-scaled bone decomposes the
  world drag correctly. A legacy `PoseKey` rig has no place for a scale field, so the mode
  refuses there with a message instead of writing something the save would drop.
- The pose tool's **Move bone** mode (row 2) translates a bone: the world drag is mapped
  back through the bone's OWN linear part (a root's translate is already in world space) and
  both Position channels are written as ONE command. This is the gesture a control bone
  needs - rotating a parentless bone does not move its own tail.
- **Pose selection is an ordered set.** A plain canvas press replaces it, Ctrl-click toggles
  a bone, Shift-click selects an inclusive outliner range (Ctrl+Shift unions it), and the
  last-clicked bone is primary. The set survives release and mode rebuilds; the outliner
  and canvas share the same `Focuser`, and the precise fields always name/edit the
  primary bone. The outliner is Tab-focusable: arrows/Home/End move, Enter/Space selects,
  Ctrl toggles and Shift ranges. Every row exposes the same selection as an accessibility
  press action. The panel states the count and the modifier rule instead of leaving
  multi-selection discoverable only by trial.
- **Pose onion skin is evaluated, not copied.** The Pose tool can draw up to five earlier
  and five later frames as muted dashed rig ghosts. Each ghost runs through
  `Skeleton::samplePose`, so channels, IK, poles, follow links, limits and rest variants
  match what that frame will actually render. Farther ghosts fade more; the current
  scratch and runtime variant are restored before the active rig is drawn. Ghosts author
  no keys and are clamped to the project frame range. Evaluated ghosts are cached by rig
  revision, frame, range and counts, so hover repaints do not re-solve the same poses.
- **Pose copy/paste is selection-aware and value-replayed.** Copy captures the selected
  editable bones' evaluated transform values (plus IK weight when the effector is
  FK-released), or the whole editable pose when nothing is selected.
  Paste applies only matching editable bones in the current selection (or every matching
  bone when nothing is selected), in one `SkeletonPoseCommand` and one undo step. IK-driven
  bones are excluded because the solve owns their transforms; legacy PoseKeys refuse
  rather than dropping translation/scale. The buffer belongs to the current editor/target,
  so process-local `boneId`s are never pasted into another rig.
- **Multi-bone transforms are one command.** Rotate applies one angular delta, measured in
  the pressed bone's frozen frame, to every selected FK bone. Move maps one world delta
  through each target's own inverse linear frame and solves selected origins parent-first,
  so selecting a parent and child gives both the SAME world displacement rather than moving
  the child twice. Scale measures along/across once in the pressed bone's frame but divides
  by each selected bone's own rest length/envelope radius. IK-driven bones are skipped by
  Rotate/Scale; Move resolves each to its constraint target and deduplicates the set. A
  legacy PoseKey uses `RotateBoneSet` for the same one-undo multi-bone rotation; its missing
  translate/scale channels still refuse those modes rather than dropping data.
- **The Bone tool has precise rest transforms.** Position X/Y edit the selected bone's
  world joint position; Rotation edits its local rest angle. World edits derive polar
  local geometry once, then `SetRestTransform` replays those exact locals, so undo is
  stable even if a parent changes later. A root position edit preserves its angle.
  Each field scrub is one undo step, non-finite values are refused, and the bone notifier
  rebuilds envelopes/influence without authoring animation keys.
- **Influence envelopes have precise numeric radii.** Start/End width and height edit
  the two `Bone2::range` values directly, including creating an envelope on a fresh child
  bone. Each scrub is one `SetBoneEnvelope` command; values clamp to non-negative sizes,
  non-finite input is refused, and parentless control bones remain envelope-free.
- **The selected bone's Parent** is a chooser row ("None" + the rig's bones). Moving a
  bone under another does not move it in the world; the row is the rest parent, not the
  IK/copy target.
- **Pose presets** are the Pose tool's first section: a chooser of the rig's named poses,
  Apply + a "More pose actions" menu (Update from current pose, Delete), a name field +
  Save, and **Key whole pose**. Save captures the evaluated
  pose at the playhead (constraints included); Apply keys every channel in the preset at
  the playhead; Delete and its undo restore the list through the commands' own listeners.
  Key whole pose materialises the current value of every AUTHORED bone channel as a key at
  the playhead (one command): it keys the animation streams the user authored, not every
  possible channel, so it cannot explode the graph from a fresh rig. Reset pose is its
  inverse: it writes every authored channel's REST value at the playhead (rotation = the
  rest bone's own rotate, position 0, scale 1), one command, so a pose can be cleared at a
  frame without deleting the channels.
- **A selected bone's Follow link** is the next panel section: a target chooser ("None" +
  the rig's bone names), a Weight (0-100%) and an Offset (-180..180 degrees). One slider
  drag rewrites one command; an invalid target is refused with a message and the previous
  link stays.
- **A selected bone's rotate limit** is a panel section under the outliner: a toggle and
  a Min/Max pair in degrees (fields fixed in place, disabled while the toggle is off). A
  slider drag rewrites ONE command (the stack's modifiable link), so a whole drag is one
  undo; a swapped pair is normalized and a value past +/-360 is clamped.
- **The rig overlay is theme-aware.** `bone::Renderer` uses the live bone/accent/text
  tokens, a contrasting under-stroke and translucent hierarchy fill; selected and
  focused joints have separate rings, parentless control bones are diamonds, the
  influence wash uses the bone hue, and the brush ring follows the theme. It no
  longer depends on hardcoded lavender/pink that disappeared on one of the themes.
- **Constraints are visible on the rig.** The same overlay draws a dashed IK line to
  its target with a target ring, a dotted pole guide to the base-target midpoint, a
  curved follow link whose opacity carries its weight, and a local rotation-limit arc.
  `Bone2::ikTargetReachable` is the one reach predicate shared by the canvas and the
  outliner: an unreachable or missing target switches to warning ink and an `IK!` chip.
  Links sit beneath the bones and use screen-space handles, so they stay legible at any
  zoom; `setConstraintsVisible` provides the exact control for tests and future view options.
  Bone and Pose each expose a **Show constraints** checkbox, so a dense rig can be
  decluttered without changing the authored constraints or the solve.
- **The object tree carries the rig badge.** A row whose timeline owns a non-empty
  `Skeleton` (or a legacy `BoneKey`) draws a small bone disc in its icon slot
  (`ObjectTreeModel::HasRigRole` -> `TreeRow.hasRig`); the badge is decorative
  (`Accessible.ignored`), the row's own name/description still carry the document facts.
- **The rig outliner** sits at the top of the Bone tool: one row per rest bone in
  pre-order with its indentation, the authored name (or the number), the selection rail
  and an "IK" chip when the bone's rotation is solved. A click selects the bone (the
  canvas highlight follows); the name field under the list renames the selected bone on
  commit. The mode row is still one row of eight: the mode buttons are 24px
  (8*24 + 7*2 = 206 inside 212), not the 26px seven fit. The Pose tool shows the SAME
  outliner read-only over its sampled, playhead-variant pose. Row selection mirrors into
  the current pose mode's focuser, survives mode rebuilds while the bone exists, and
  matches a canvas press. Rest-name, constraint, variant-library and socket controls stay
  hidden in Pose; the animation variant switch remains available.
- **Every outliner row has persistent visibility and lock controls.** The eye hides a
  bone and its subtree; the lock protects a bone from canvas transforms, precise rest/Pose
  edits, renaming, reparenting, constraint edits, socketing and duplication. Hidden rows
  stay in the outliner, dimmed, so they can be restored; a child hidden by its parent has
  a disabled eye until the parent is shown. Both states are authored on the `Skeleton` by
  stable `boneId`, shared by every rest variant, saved in block version 12 and undone like
  any other rig edit. They are projected onto runtime `Bone2` flags for the renderer and
  hit-tester, never serialized on `Bone2` itself, and never consulted by deformation or
  animation sampling. Legacy PoseKey rows show disabled display controls because they
  have no rest-rig state table. The outliner header offers **Show all**, **Unlock all**
  and **Hide unselected** whenever needed; each is one macro and one undo step for the
  whole rig. Hide unselected preserves Pose mode's whole ordered selection. Editor-refresh
  listeners are lifetime-guarded, so these commands remain undoable after a tool switch.
- **The selected pose bone has precise numeric fields.** Rotation (degrees in the panel,
  radians in the document), Position X/Y and Scale X/Y write absolute channel values at
  the playhead. A scrub rewrites one `SkeletonPoseCommand`, so the whole field edit is one
  undo step; a newly authored channel's key and value land together. IK-driven bones show
  their solved values read-only and explain that the target/control bone is the editable
  handle. Legacy PoseKeys expose the state but refuse precise writes rather than dropping
  translation or scale. The semantic channel ids live in `SkeletonChannel.h` so the
  widget-free Tools model does not depend on the whole rig/document type. An IK effector
  also exposes **IK Weight** (0 = exact FK, 1 = full IK); this field remains writable while
  its transform fields are read-only because the solve owns them.
- **Skeletal value edits obey the global auto-key policy.** Rotation is one property;
  Position X/Y and Scale X/Y are two-component properties. With auto-key off, a property
  that has never been keyed edits its base value; with auto-key on it creates a playhead
  key and writes the edited value together. A property with any existing key always keys
  at the playhead, even with auto-key off. Canvas Rotate/Move/Scale, Pull, Erase and the
  precise fields share this rule. One multi-bone gesture may therefore edit some bones'
  static bases and key other bones in the same `SkeletonPoseCommand` and one undo step.
  Pose presets, Key whole pose, Reset pose and Paste pose remain explicit key-authoring
  commands. Legacy PoseKeys keep their historical whole-pose key behavior because they
  have no per-bone base channels.
- **Rig health is a compact, read-only panel under the outliner.** It reports valid or
  an issue count, colors errors separately from warnings, and lists each issue in a
  scrollable strip. An issue naming a bone is a button that selects that bone. The core
  check covers invalid/duplicate ids, duplicate names, non-finite transforms and channel
  values, broken IK/pole/follow targets, follow cycles/weights, invalid limits, short IK
  chains, over-cap variants, missing variant selectors, orphan channels and stale pose
  presets. It never mutates or repairs the document.
- **A legacy multi-`BoneKey` timeline gets a warning card instead of rest-rig tools.**
  It remains editable through the legacy modes and keeps rendering exactly as loaded;
  naming, variants, constraints and other rest-only actions are hidden until a lossless
  migration path exists.
- **Rig variants share one chooser across Bone and Pose.** In Bone it selects the rest
  tree open for editing, with Duplicate, Remove and a name field; base cannot be removed.
  In Pose it displays the variant selected at the playhead, choosing a row writes the
  switch key, and Key variant re-keys the current selection. The switch also appears as
  the graph's "Rig Variant" channel and in the timeline summary lane.
- **Rotate bone** (row 1) refuses a bone any active IK chain owns, with a log naming the
  reason: its sampled rotation already comes from the solve, and a channel written there
  would be overridden on the next sample. The pull/erase brushes skip those bones for the
  same reason. A constraint is authored in the Bone tool's **IK constraint** row: a precise
  Target chooser assigns/clears it, or the canvas accepts effector then target; the chain
  length is 1 = aim and edits an existing assignment immediately. Validation uses the PROSPECTIVE chain length, so a fresh effector
  cannot assign one of its future ancestors. Right-click a bone clears it. The command is
  one undo step. The selected effector's **Pole target** chooser appears once it has an IK
  constraint; None clears it, and the editor refuses the target itself, chain members and
  effector descendants.
- The object tree gets a rig badge on the owner; the pose panel lists the selected bone's
  channels. No bone is a renderable object.

## 8. Phases

1. **Core** (this change): `Skeleton` rest tree, per-bone channels, sampling, serialization,
   legacy conversion, tests. No UI change beyond the data being writable.
2. **Blender and editors**: `TimeKeyBlender` samples the skeleton; `BoneEditor` edits the
   rest tree; `PoseEditor` writes channels; undo/redo and cache rebuilds.
3. **Timeline and graph**: skeleton rows, per-bone lanes, graph channels, "key whole pose".
4. **Scale** (landed): 2D scale channels, the 2x2 linear composition, the matrix palette
   and its uniform block, the pose tool's Scale mode, `tests/bone_scale_render` and the
   scale sections of `skeleton_animation`/`pose_skeleton_editor`.
5. **Translation and IK** (landed): Position X/Y through the pose tool's Move mode, the
   per-bone IK pair, the FABRIK solver, the authoring mode and the FK refusal. Gates:
   `tests/bone_ik_mode`, the IK section of `skeleton_animation`, the translate/IK sections
   of `pose_skeleton_editor`, and the IK pixel check in `bone_scale_render`.
6. **Naming and the rig outliner** (landed): `Bone2::mName`, `Skeleton::boneLabel`, the
   `RenameBone` command, `IMode::focuser`, `BoneEditor::boneRows`/`selectBone`, the
   `ToolBoneListModel` and the panel list/name field.
7. **Rotation limits** (landed): `Bone2::setRotateLimit`, the FK and post-IK clamps,
   `SetRotateLimit` (one command per slider drag), the panel's degrees, and the gate
   sections in `skeleton_animation`/`bone_ik_mode`/`tool_view_model`/`tools_panel`.
8. **Copy rotation** (landed): the world-follow solve, its cycle rule, the Follow panel
   rows and `SetCopyRotation`.
9. **Reparenting** (landed): `ReparentBone`, world-preserving locals, the Parent chooser
   and the `setLocalGeometry` undo path.
10. **Pose presets** (landed): capture/apply, the library commands, the pose panel section
    and the block v8 round trip.
11. **Cross-rig sockets** (landed): the owner-relative binding matrix, the binding-cache
    rebuild without influence targets, and the Socket selection action.
12. **Bone duplication** (landed): the subtree clone, the fresh ids, the target remap and
    the command's detached ownership.
13. **Rig variants** (landed): named alternate rest trees, the stable-id step switch,
    runtime cache refresh, Bone library commands, Pose switch key, graph/timeline row,
    serialization and the render gate.
14. **IK poles** (landed): optional pole target, branch seeding/reflection, shared validity,
    Bone panel chooser, serialization and solver/editor/model/panel gates.
15. **Rig health and legacy guidance** (landed): read-only core validation, Bone panel
    status/issue list with bone selection, and an honest legacy multi-pose state that
    hides rest-only tools rather than merging independent streams lossy.
16. **Pose outliner** (landed): the shared `RigBoneRow` identity model, PoseEditor
    selection/focuser mirroring and persistence, Driver/host wiring, and a read-only
    outliner in the Pose panel with rest-only controls hidden.
17. **Precise pose channels** (landed): selected-bone Rotation/Position/Scale fields,
    absolute value writes, one-command scrub undo, IK read-only state, lightweight
    `SkeletonChannel` identities and editor/Driver/model/scene gates.
18. **Rig overlay visual system** (landed): theme-aware hierarchy, dual-stroke bones,
    selected/focus rings, control diamonds, influence wash and brush ring, with a
    CPU visual gate and review captures.
19. **Multi-bone posing** (landed): ordered additive selection shared by the Pose
    outliner/canvas, persistent primary identity, one-command Rotate/Move/Scale over
    the selected FK set, exact parent/child world movement, IK-target resolution and
    deduplication, legacy `RotateBoneSet`, and model/scene/editor/Driver gates.
20. **Constraint overlay** (landed): theme-aware IK target lines/rings, pole guides,
    weighted follow curves, rotation-limit arcs and unreachable-target warning ink,
    with a hidden-overlay control and CPU visual captures.
21. **Outliner keyboard and range selection** (landed): Shift-click/Ctrl+Shift ranges,
    Tab/arrow/Home/End/Enter/Space operation, visible keyboard focus and an accessibility
    press action on every rig row, with editor/Driver/model/scene gates.
22. **IK reach status** (landed): one `Bone2::ikTargetReachable` predicate drives the
    canvas warning and an `IK!` outliner chip in both Bone and Pose, including missing
    targets, with geometry/editor/model/scene gates.
23. **Constraint overlay control** (landed): independent Bone/Pose Show constraints
    toggles flow through their tool parameters and every overlay mode, with model and
    accessible-scene gates.
24. **Pose onion skin** (landed): evaluated previous/next pose ghosts with distance
    fading, project-range clamping, current-pose/variant restoration, adjustable
    controls and a real-render visual gate.
25. **Selection-aware Pose clipboard** (landed): copy/paste editable five-channel
    poses with whole-pose fallback, one-command paste/undo, IK exclusion, target-local
    lifetime and editor/model/scene gates.
26. **Precise IK authoring** (landed): a Target chooser shares the canvas command,
    prospective-chain validation rejects future ancestors on a fresh effector, and
    assign/change/clear remain one-step undo operations.
27. **Precise rest transforms** (landed): world Position X/Y and local Rotation fields,
    exact-local value replay, root-angle preservation, one-step scrubs, cache-rebuilding
    notifications and a real-editor gate.
28. **Precise envelope radii** (landed): Start/End width and height fields, fresh-envelope
    authoring, non-negative clamping, one-command scrubs and parentless-bone refusal.
29. **Persistent bone visibility/lock** (landed): stable-id state shared by every rest
    variant, versioned block v12 / format 0.28, inherited hidden projection, undoable
    outliner controls, canvas/render filtering and rest/Pose edit protection.
30. **Animatable IK/FK weight** (landed): per-effector channel, exact FK at zero,
    unchanged full IK at one, world-angle blending between, time-aware FK ownership,
    Pose field/outliner feedback and versioned preset storage (v13 / format 0.29).

## 9. Measured

- **Legacy -> rest rig is pixel-exact.** `pagedoll.anie` and `dinner lab.anie`
  rendered from a build with `AE_DISABLE_SKELETON_MIGRATION=1` and from the
  migrated build are byte-identical on frames 0-4 (512x512 and 384x384, radeonsi).
- **The new format round-trips pixel-exact.** A migrated project saved as 0.27 and
  reloaded renders byte-identically to the legacy source on frames 0-4 (512x512).
- **Gates:** `tests/skeleton_animation` (independent per-bone channels, root
  rotation/translation, rest offset, legacy conversion, the pose command's
  create/undo/redo/drag rewrite, `copyFrom`, the graph channel/curve, nested
  ownership, and the timeline's slot addressing); `tests/pose_skeleton_editor`
  drives the real `PoseEditor`/`Focuser`/`TransBoneMode` through a press+drag on a
  rest rig and undoes after the editor (and its scratch PoseKey) is destroyed;
  its multi-bone sections pin ordered Ctrl selection, selection persistence,
  one-undo Rotate/Move/Scale, exact parent/child world displacement, mixed IK/FK
  resolution/deduplication and the legacy `RotateBoneSet`;
  `tests/pose_driver_drag` repeats a two-bone gesture through the real
  Driver/event-forwarding path, and `viewport_input` pins modifier delivery;
  `tests/roundtrip` saves/reloads both migrated projects; the render A/B above.
- **Live wiring:** the timeline draws the migrated rig's summary `Skeleton` lane
  (the pre-summary build showed `Bone 1 Rotation` on the same keys; pagedoll,
  1440x900), and the existing `scripts/gui/probe_weights_bake_paint.sh` reaches
  bake/paint/undo/redo/revert/rebake on the migrated project.
- **Integration:** `bone::rigOwnerOf`/`commonRigOwner` recognise a non-empty rest
  `Skeleton` as a rig owner, so selecting a descendant routes the Bone tool to
  the right rig; `bone::paintTargetSet`/`computeWeightState` have skeleton
  overloads that use `Skeleton::collectInfluenceTargets`, not the legacy walk;
  `bone::KeyOwner` carries the skeleton so the bake/paint uses its bind frame.
  The graph lists one row per authored bone channel, and the timeline header's
  quick easings/chip and the timeline delete/move paths handle a skeleton key's
  slot as its component.
- **Scale is pixel-gated.** `tests/bone_scale_render` builds a one-layer rig, renders it
  through `ctrl::Driver::renderGL`, and measures a 64x64 square at 129x64 with a Scale X
  key of 2; the height is unchanged, the frame's palette reports the matrix form, and
  removing the key restores the unscaled frame BYTE-FOR-BYTE (the dual-quaternion path is
  selected again, with no state left in the influence cache). The palette's packed form is
  pinned in `tests/skeleton_animation` (16 floats per bone) and the matrix block at bone
  200 is compiled and skinned in `tests/mesh_palette_block`.
- **IK reaches the pixels.** `tests/bone_scale_render` renders the same rig with an IK
  constraint: the aimed bone rotates the art out of its flat footprint, and clearing the
  constraint restores the frame BYTE-FOR-BYTE. The solver itself is pinned in
  `tests/skeleton_animation`: a 3-segment chain reaches a sibling target to 1e-2 (FABRIK,
  32 iterations), the solve is deterministic, the FK channel is untouched, disabling the
  constraint restores the FK pose, the aim case (chain 1) points the segment at the target,
  and the target rules reject self/chain/descendant.
- **IK authoring is gated through the real editor.** `tests/bone_ik_mode` drives
  `BoneEditor`/`IkMode`: two clicks set the effector and target, the chain length comes from
  the panel, one undo removes and redo restores, a right click clears (and its undo restores),
  and an invalid target is refused by the same predicate the solver uses.
- **The outliner and names are gated headlessly.** `tests/bone_ik_mode` drives the real
  editor's `boneRows`/`selectBone`/`renameBone` (trim, undo/redo, empty clears, over-long
  refused, absent bone refused); `tests/tool_view_model` pins the row roles, the pushed
  selection, the name field's visibility and the two requests; `tests/tools_panel` loads
  the real scene and finds the named rows and the name field, and a commit asks the host
  to rename. `skeleton_animation` pins the label fallback ("Bone 5") and the authored name
  surviving the block round trip.
- **Bone visibility/lock is gated at every layer.** `tests/bone_display` pins the v12
  round trip, copy/variant sharing, inherited hidden projection, Bone/Pose commands and
  undo, locked/hidden edit refusal, canvas hit filtering and branch-exact overlay removal;
  `tool_view_model` pins row roles, disabled editing and host requests; `tools_panel`
  finds and presses the named eye/lock buttons in the real scene.
- **IK/FK weight is gated from channel to pixels.** `skeleton_animation` pins exact FK
  at zero, unchanged full IK at one, half-angle blending, keyed interpolation, block
  round-trip and preset storage; `pose_keying` pins static/base vs auto-key behavior;
  `pose_skeleton_editor` pins the writable effector field and FK release at zero;
  `tool_view_model`/`tools_panel` pin the semantic request and real slider;
  `bone_overlay_visual` pins guide fading; `bone_scale_render` renders weight zero
  byte-identical to FK, a distinct partial blend, and weight one byte-identical to IK.
- **The rotation limit is gated at every layer.** `skeleton_animation` pins the FK clamp,
  the post-IK clamp (with the honest miss) and the disable; `bone_ik_mode` pins the
  editor's degree/radian state, the slider session's one undo, the swapped pair and the
  clamp; `tool_view_model` pins the push/request/coercion; `tools_panel` finds the toggle
  and both range labels in the real scene.
- **The IK handle is gated in `pose_skeleton_editor`.** With the child constrained to a
  target, the Move gesture pressed on the posed effector's tail writes the TARGET's
  Position X/Y keys (the effector's own Position keys are untouched), the target's sampled
  world position moves by the drag delta, and one undo removes the target's keys.
- **Copy rotation is gated at every layer.** `skeleton_animation` pins the world follow,
  the weight, the offset, the parent-independence, the descendant/cycle refusals and the
  limit clamp; `bone_ik_mode` pins the editor's state, one-undo session, refusals and
  clamps; `tool_view_model` pins the chooser/ids/push/request; `tools_panel` finds the
  follow chooser in the real scene.
- **Reparenting is gated in `bone_ik_mode`.** The child moves under a sibling top bone and
  its world rest position is preserved; the outliner reports the new depth; a descendant is
  refused; one undo restores the old parent AND the same world position; clearing to the top
  level preserves the world too; `tool_view_model` pins the chooser's index/requests and
  `tools_panel` finds the Parent combo in the real scene.
- **The rig badge is gated in `object_tree_model`.** A fresh folder/layer reports no rig,
  a non-empty Skeleton reports one, clearing it removes the badge, and a legacy BoneKey
  reports one too.
- **Key whole pose is gated in `pose_skeleton_editor`:** a rotation keyed 0..1 over frames
  0..10 is sampled at frame 5, the command writes 0.5 as a key there and keys the other
  authored channels too, and one undo removes the materialised keys. `tool_view_model`
  pins the request and `tools_panel` the button. Reset pose is pinned in the same gate (the
  rotation returns to the rest value, one undo restores the keyed pose); Update is pinned in
  `skeleton_animation` (replace keeps the name; another preset's name is refused), the editor
  gate (the updated capture is what applies; one command) and the model/panel checks.
- **Pose presets are gated at every layer.** `skeleton_animation` pins the capture (evaluated
  values), the library's unique-name/slot rules and the block round trip; `pose_skeleton_editor`
  pins Save (trimmed), the duplicate refusal, Apply (restores the captured channel values),
  one-undo, Delete/undo/redo; `tool_view_model` pins the name-selection preservation and the
  three requests; `tools_panel` finds the chooser, Apply and the name field in the real scene.
- **Cross-rig sockets are gated.** `tests/bone_socket` builds a rig owner and a sibling prop,
  rotates the bone, binds the prop and compares the blended outer matrix to
  `ownerOuter * palette * ownerWorld^-1 * propWorld`; unbinding restores the prop's own
  transform. `tests/bone_ik_mode` pins the editor action (bind/undo/redo, already-bound,
  owner refused, empty selection refused), `tool_view_model` the action's availability and
  request, and `tools_panel` the button in the real scene.
- **Duplicate bone is gated in `bone_ik_mode`.** The child's subtree duplicates (bone count
  +2), the copy keeps the parent and the rest position, its child's internal follow target is
  remapped to the copy, the copy has no channels, and undo/redo add and remove the subtree.
  `tool_view_model` pins the action's availability/request, `tools_panel` the button.
- **Rig variants are gated at every layer.** `skeleton_animation` §16 pins the named
  library, stable-id step selection (including middle insertion/removal), shared bone-id
  channels, independent rest geometry, node copy and block-v11 round trip; §15 reads every
  block layout 3-11. `bone_ik_mode`
  drives duplicate/select/rename/remove and their undo through the real Bone editor;
  `pose_skeleton_editor` keys the switch and samples the selected geometry;
  `tool_view_model`/`tools_panel` pin the shared chooser and mode-specific actions.
  `bone_scale_render` shifts the art with a second rest tree, asserts the cache variant
  changed before the render, and restores the base bytes when switched back.
- **IK poles are gated in the solver and editor.** `skeleton_animation` flips a
  three-segment chain from one bend branch to the other while preserving target reach;
  `bone_ik_mode` pins assignment, clear, undo/redo and all invalid-target refusals;
  `tool_view_model`/`tools_panel` pin the chooser. Duplicate-bone remaps an internal pole
  with the IK/follow targets, and the block round trip preserves it.
- **Rig health is gated in the core, editor, model and scene.** `skeleton_animation`
  §17 creates broken self/descendant IK, invalid poles/follows, short chains, absent
  variant selectors, duplicate names, orphan channels, stale presets and non-finite
  channel values, and checks severity plus bone addressing. `bone_ik_mode` distinguishes
  a healthy rest rig from a two-`BoneKey` legacy timeline. `tool_view_model` pins the
  status/count/error state and issue-selection request; `tools_panel` finds the status,
  presses the issue through QAccessible and finds the legacy guidance card.
- **The Pose outliner is gated through the real editor, Driver, model and scene.**
  `pose_skeleton_editor` pins row publication, id selection, canvas/outliner agreement
  and selection survival across mode rebuilds; `pose_driver_drag` pins the Driver
  accessor and host selection before a real drag. `tool_view_model` pins Pose visibility
  and hidden rest controls; `tools_panel` finds the named rows in Pose, confirms the
  rest-name field is absent and finds the animation variant switch.
- **Precise pose fields are gated through the real editor, Driver, model and scene.**
  `pose_skeleton_editor` pins exact radians/position/scale writes, scrub rewrite with one
  undo, key removal on undo and the IK-driven refusal; `pose_driver_drag` routes a precise
  edit through `Driver`; `tool_view_model` pins degrees-to-radians and channel requests;
  `tools_panel` writes the Rotation field through QAccessible and finds Position/Scale.
- **The rig overlay is visually gated.** `bone_overlay_visual` samples the live bone,
  accent and text tokens in both themes, verifies selection/focus change the overlay,
  and pins visible influence and brush ink. Its optional output directory writes the
  dark, selected-dark and light review states.
- **Residual:** the live weight probe is timing-sensitive under Xvfb and failed at its
  project-row lookup on the last run (the app itself loads and renders the copied
  fixture); the headless migration/render/save gates are green. Legacy multi-BoneKey
  files still keep the legacy renderer until a lossless baked or per-variant-channel
  migration is authored.

## 10. Invariants

- A rig edit never creates a timeline key.
- A channel is addressed by `(boneId, component)`; no code indexes a pose tree by position.
- A legacy file is never rewritten in place without a user edit; conversion is one command.
- The renderer-facing `TimeKeyExpans` is still the flattened per-frame result.
- Derived influence state is never required to load a project.
- A scale is data, never a render-time fudge: the pose samples it, the palette carries it,
  and only a palette WITH scale may switch the skinning variation.
- A constraint writes only the sampled pose. Its channels (the animation) never change, and
  clearing it restores the FK result exactly.
- One validity predicate: the solver and the authoring mode ask `ikTargetIsValid`, so a
  target the solver would ignore cannot be authored.
- Validation reports; it never repairs. A user must choose the document edit.
- A legacy multi-pose timeline is not silently merged into shared variant channels.
