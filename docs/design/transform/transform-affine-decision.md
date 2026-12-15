# Transform architecture: local affine foundation and multiselection sequence

Status: accepted direction, design audits in progress.

This document records the agreed direction for the transform hierarchy, authored
shear/affine support, and multiselection in the Transform (SRT) tool. It is a
working decision record, not a claim that every representation or product detail
below is settled. The two design audits listed under "Immediate next actions"
must challenge the tentative details before implementation.

## Decisions

The user accepted both of the following:

1. **The engine should allow general affine local transforms.** Do not bolt an
   underspecified single shear knob onto the existing TRS model as a special
   feature. The local transform foundation must be able to represent arbitrary
   invertible 2D affine maps (translation plus a full 2x2 linear part, with the
   existing centroid/pivot semantics made explicit). The scene hierarchy
   already composes full affine matrices, so this is a local-representation,
   animation-channel, serialization, and tool/UI problem, not a hierarchy
   rewrite.
2. **Build the multiselection Transform tool in this order:**
   - First build the target-set / group-pivot / shared-undo architecture with
     **translation first**. Translation is always exact and proves the
     selection-root, per-target state, keying, undo, notification and drag
     lifecycle plumbing.
   - Implement **general local affine** support before claiming exact group
     rotation or group non-uniform scale for arbitrary hierarchies.
   - Do not silently approximate a non-representable group rotation/scale
     result. Until the affine foundation exists, group rotation/scale handles
     must be constrained or refused honestly; single-target behavior stays
     unchanged. Once the affine foundation exists, exact group rotation and
     non-uniform scale can map through `P_i^-1 * G * P_i * L_i` without a
     lossy TRS projection.

## What is already true in the current tree

Evidence is from the independent transform audit (`177dfd`), checked against
the tree at `221db3b7`.

- **World/hierarchy composition is already full affine.**
  `world = parentWorldCSRTMatrix * localCSRTMatrix`
  (`src/core/SRTExpans.cpp:18-52`, `src/core/TimeKeyBlender.cpp:110-140,542-585`).
  Renderer and picking paths generally consume full `QMatrix4x4` inverses.
  Inherited world shear already occurs when a rotated child sits under a
  non-uniformly scaled parent. Bones already store full 2x2 linear transforms
  including shear (`src/core/Linear2.h:11-17`).
- **The local object transform is only TRS + centroid.**
  `T(pos) R(rotate) S(scale) T(centroid)` (`src/core/SRTExpans.{h,cpp}`).
  Channels are split across Move (4: position + centroid), Rotate (1) and
  Scale (2) (`src/core/ChannelSpec.cpp`, `TimeLine::storageModel` in
  `src/core/TimeLine.h:49`). There is no local 2x2 linear field or shear
  representation.
- **Animation storage is tightly coupled to scalar channels.** Legacy key
  structs and on-disk component layouts are covered by
  `KeyEasing::easingComponentCount`, `KeyProportional::kMaxComponents = 5`,
  `ChannelTrack` proportional blocks, property tracks, graph lanes and linked
  key rules. Existing Move already uses 4 components. Any new authored linear
  component/property needs an explicit channel design and a minor format bump
  (`FormatVersion.h`, currently 0.30), with old files defaulting to no added
  affine data and old readers failing clearly on new files. Legacy layouts must
  remain frozen; do not silently change `kComponents` or proportional capacity.
- **The Transform tool is strictly single-target.** `ToolType_SRT` /
  `SRTEditor` own one `ObjectNode* mTarget`, one `KeyOwner`, one
  `MoveMode`/`CentroidMode`. `ObjectTreeModel::representNode()` returns null
  for multi-selection (and for a single selection hidden in a collapsed
  folder); `Driver::setSelection` sends the representative to SRT, so the tool
  currently clears its target and no-ops/rejects on multi-selection
  (`ObjectTreeModel.cpp:882-888`, `Driver.cpp:118-128,177-189`,
  `SRTEditor.cpp:191-209`).
- **FFD and Pose provide the operational precedents.** FFD has selection-root
  deduplication (`ffd::targetRoots`), multi-target editor state, same-selection
  no-op guarding, tree-restructure safety, one aggregate `ScopedMacro` and one
  notifier carrying all targets. Pose's `SkeletonPoseCommand::Edit` captures
  per-channel previous/easing/base/key-creation state so one gesture has one
  undo entry that removes only keys it created. SRT currently does none of the
  multi-target pieces and additionally lacks an unchanged-selection guard and
  safe `EventType_Tree` handling.
- **Current single-target gesture math assumes a similarity parent.** Rotation
  adds the world angular delta to local `rotate` and scale multiplies local
  axes (`srt_MoveMode.cpp:103-110,157-191`), which is wrong under inherited
  shear or non-uniform scale. World translation through the parent's full
  inverse linear part is already exact
  (`srt_MoveMode.cpp:143-155`, `srt_KeyOwner.cpp:96-107`). Pivot/centroid
  compensation uses `localSRMatrix` (`srt_MoveMode.cpp:119-133,268-278`,
  `srt_CentroidMode.cpp:33-63`), which must include any added local linear
  part.

## Why general local affine is the right foundation

A TRS-only local transform cannot represent exact world-space group rotation
under a non-uniformly scaled or sheared parent, nor non-uniform group scale of
a rotated child: `P_i^-1 * G * P_i * L_i` generally produces local linear terms
outside `R * S`. General local affine makes that conversion closed and exact.
It also allows authored shear as an ordinary affine property rather than a
special-case hack or an FFD bake.

The hierarchy itself is right. The missing pieces are:

- one canonical local affine value/matrix abstraction and conventions for
  composition, inverse, centroid/pivot and decomposition;
- a deliberate animation-channel/key representation for arbitrary local
  affine, including interpolation, easing, reflection/negative scale, zero/
  singular conventions, graph/lane behavior and format migration;
- SRT tool, inspector and UI logic that operates on the affine model rather
  than assuming local `R * S`;
- a target-set Transform editor for multiselection.

Representing arbitrary affine in animation keys is the hard design question.
A raw 4-entry matrix is closed under storage but naive component-wise
interpolation collapses/shrinks rotations and distorts scale/shear between
keys; a decomposed parameterization (for example rotation/scale/shear) spans
all non-reflected invertible 2x2 matrices with a fixed convention but introduces
decomposition seams, reflection/sign conventions and UI implications. The
runtime/source-of-truth model should preserve full affine; sampling/interpolation
and channel layout must be decided explicitly and tested, not inherited by
accident from scalar TRS channels. A single authored shear scalar as the *only*
new model is not the accepted direction; shear should be one visible/editable
consequence of a general affine local representation.

## Translation-first multiselection requirements

The first multiselect slice should prove the architecture without pretending
group rotate/scale is exact yet.

- **Routing and selection roots.** Add full-selection routing to SRT
  (`Driver::setSelection` / `setTool`), using `selectionNodes()` in document
  order and falling back to the representative for compatibility. Deduplicate
  selected ancestors exactly like `ffd::targetRoots`: selecting a folder and a
  descendant transforms the folder once, not the descendant twice. Decide and
  test folder/hidden/collapsed semantics. Keep single-target `setTarget`
  behavior bit-identical.
- **Same-selection and tree safety.** Add an unchanged-selection no-op guard so
  a tree row rebuild after key creation (`ObjectTreeModel` on
  `Type_PushKey`) and MainWindow's selection re-announcement do not destroy the
  active gesture. `EventType_Tree` must finalize/drop rooted raw pointers
  before dereferencing them. Targets should survive frame/key resets where
  appropriate.
- **Per-target snapshots.** Capture at press for each root: node/timeline
  pointers, pinned frame, local values/channels, per-property key target
  (Existing/New/Base) frozen from the same keying rule as single-target
  `initializeKey`, tracks/keys/easing/base values, parent world and inverse
  linear/full matrix, base local/world matrix, content bounds, visibility/
  binding/singularity flags. Compute every drag sample absolutely from the
  press snapshot and current pointer/group transform; never accumulate deltas
  or re-read a moving frame.
- **Group pivot/bounds/gizmo.** Define a deterministic group frame/pivot from
  root content bounds (world-space union; document that current bounds use raw
  mesh/image rectangles and ignore FFD/bone deformation, skip hidden children,
  and are conservative under rotation/scale). Keep per-node authored centroid
  separate. Decide group Alt-drag behavior explicitly; do not silently rewrite
  arbitrary nodes' centroids. Single-target symbol tests must stay unchanged.
- **Translation math.** For each root, apply the world translation through the
  full affine hierarchy exactly:
  `L_i' = P_i^-1 * G_translate * P_i * L_i` (or equivalently translate
  `pos` by `P_linear^-1 * worldDelta` with centroid compensation where
  applicable). Guard singular/zero-scale/invalid roots; define skip-vs-refuse
  policy deterministically. Bound layers (`isUnderOfBinding`) render through
  bone `outerMatrix` rather than SRT world matrix; mixed bound/unbound sets
  must warn/gray/skip consistently, not pretend the bound layer moved.
- **Mixed key states and shared undo.** Support static base, animated
  new-key, existing-key and mixed roots in one gesture. Preserve partial/
  split/linked channel semantics deliberately; do not clobber unrelated split
  keys or lose easing/key identity. One gesture = one aggregate stable command
  (per-node/channel edit records capturing previous value/easing/base/key
  creation, modeled on `SkeletonPoseCommand::Edit`/FFD `MoveVertices`) inside
  one `ScopedMacro`; created keys are removed on undo, existing keys/base
  restored, and redo reapplies. Because `cmnd::Stack::isModifiable` exposes only
  the last pushed command, use one aggregate command with `modifyValues` or
  the `TimeLineUtil::RewriteAnnounce` pattern, not separate per-node commands.
  Emit one notifier per gesture/sample carrying all targets; `Type_PushKey` on
  first creation, otherwise `Type_ChangeKeyValue`; keep `isEditing()` true.
- **Honest handles before affine.** The translation slice must not expose
  group rotation/scale semantics it cannot make exact. Either expose only
  translation for multi-selection until the affine foundation lands, or
  clearly refuse/disable group rotation/scale with product copy; do not use
  the current similarity-only math and call it exact. Restore exact group
  rotate/non-uniform scale only after affine local transforms and
  decomposition/solve are implemented and tested.
- **Inspector scope.** Inspector/Property remains single-target/representative
  by default; multi-selection must not silently show stale single-target
  values. Multi-edit inspector fields/mixed values are a separate feature with
  their own shared undo semantics.

## Execution sequence

1. **Decision record and critical audits (this commit).** Write the accepted
   direction down in this worktree. Independent audits challenge the tentative
   affine data/key/interpolation design and the translation-first multiselect
   architecture before code.
2. **Translation-first multiselection slice.** Implement selection-root
   routing/dedupe, target-set editor and per-target state, same-selection/tree
   safety, group pivot/bounds/gizmo with translation-only group gesture, mixed
   keying, aggregate undo/notifier, and full unit/display coverage modeled on
   `ffd_selection.cpp`/`srt_keys.cpp`/`srt_symbol.cpp`. Prove new tests red
   before trusting them. Do not claim group rotate/scale yet.
3. **General local affine foundation.** Add canonical affine representation
   (translation + full 2x2 linear + explicit centroid handling) with
   composition/inverse/decomposition utilities, versioned animation data and
   migration (format bump), legacy behavior preserved at identity affine, and
   renderer/picking/keygraph/format tests. Decide shear editing UI separately
   from the data model. Then update single-target transforms/SRT math to full
   affine.
4. **Exact group rotation/non-uniform scale.** Generalize symbols/pivot/gesture
   math to the group affine transform `G`, solve/decompose per root with
   documented singular/reflection conventions, reject or guard non-invertible
   cases, and add tests under rotated, non-uniformly scaled and sheared parents.
   Only now can the tool truthfully expose exact group rotate/scale.
5. **UI/product follow-ups.** Shear/affine fields and gizmo affordance, group
   frame convention, multi-edit inspector (if wanted), bounds-accuracy
   improvements, and documentation. No speculative surface before the core
   math/data model is proven.

## Open questions the audits must resolve

- Exact canonical runtime affine representation and key/channel storage:
  decomposed parameter channels vs another encoding; interpolation/easing for
  each component; reflection/negative-scale/zero-scale/singular decomposition
  conventions; whether shear is one new channel/property or part of a
  structured affine property; graphability; proportionality and split/linked
  keys; clipboard/duplicate/paste.
- Exact format bump/migration behavior, old-reader rejection expectations,
  legacy Move/Rotate/Scale key layouts and defaults; how existing files load
  bit-identically.
- Group selection root semantics (folder plus descendant, hidden/collapsed,
  mixed bound roots), group frame orientation (world-aligned AABB vs oriented),
  group pivot default, Alt-centroid behavior, and no-op/empty-set handling.
- Policy for hidden layers, bound layers, locked/hidden bones vs layer
  visibility, singular/zero-scale parents, and whether one invalid root skips
  or refuses the whole gesture.
- Partial/split/linked key behavior across multi-target gestures and whether
  no-op presses create keys.
- Whether the translation-first slice exposes translate-only group handles or
  keeps rotate/scale visible but disabled with explicit copy, and how the
  inspector represents multi-selection.

## Working rules

- This work lives on its own branch/worktree
  (`feat/transform-affine`, `/home/gambot/dev/.agent-work/wt/transform-affine`),
  not the main checkout. Never stage or commit the user's `notes.md`.
- Use subagents for independent critical audits/implementation slices and
  review their findings rather than rubber-stamping them.
- Tests follow `/home/gambot/dev/.agent-work/TEST-RULES.md`: no fixed sleeps,
  tests must be able to fail (prove red before trusting), registered via normal
  CMake/CTest machinery with labels/timeouts, C++ string rule
  (`QStringLiteral`/`QLatin1String`/`tr()`), no hand-rolled harnesses.
- Builds/tests go through `heavygate --tree <build-dir>` with the worktree's own
  build directory; targeted tests during iteration, full suites at integration.
- No pushes. Do not use `git add -A`.

## Immediate next actions

- Spawn/wait for the two critical design audits on this worktree:
  - `transform-affine-model-audit.md`: general affine model, channels,
    interpolation, migration, decomposition/UI and test consequences.
  - `transform-multiselect-translation-audit.md`: target-set/group-pivot/
    translation-first architecture, undo/notifier, keying and tests.
- Review the audits critically against this decision record and the tree; update
  this doc and then implement the translation-first slice with red-before tests.
