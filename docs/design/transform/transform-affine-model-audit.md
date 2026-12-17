# General local affine model: critical design audit

Status: audit and design proposal. No source edits, builds, tests, commits or pushes were
run for this document; claims are from reading the tree at `feat/transform-affine` (base
`221db3b7`). Bounded read as requested.

The accepted direction is sound: hierarchy/world composition is already full affine
(`world = parent * local`, `Linear2` already full 2x2 for bones), renderer/picking consume
full `QMatrix4x4`, and the missing piece is the local linear value, its animation storage
and the tool/UI math. The key finding: the smallest complete, legacy-compatible channel
design is **not** a new 4-channel affine property. Rotate(1) + Scale(2) already supply
three of the four linear degrees of freedom; one additional decomposed scalar supplies
the fourth while leaving every legacy layout, easing count and key type intact. That is
in tension with the decision record's wording ("not a single fixed shear knob bolted onto
TRS"); see §6.1.

## 0. Verdict and concrete decisions

1. **Canonical runtime**: translation `pos`, full 2x2 `Linear2 A`, centroid `c`, ordered
   `T(pos) * A * T(c)` (column-vector convention). Legacy `T(pos) R(theta) S(sx,sy) T(c)`
   stays byte-identical via an explicit `shear == 0` fast path; never reconstruct legacy
   matrices through decomp/recomp.
2. **Storage**: keep `Move` (4 channels: pos x/y + hidden centroid x/y), `Rotate` (1,
   theta), `Scale` (2, sx/sy) frozen. Append a channel-backed property type **`Shear`**
   with one scalar `k`, convention `A = R(theta) * S(sx,sy) * Sh(k)`,
   `Sh = [[1,k],[0,1]]`. With signed scale this spans **all invertible 2x2 matrices**
   (reflections included). Canonical decomposition used only when converting an
   arbitrary matrix: `sx>0`, `theta=atan2(yx,xx)`, `sy=det/sx` (negative = reflection),
   `k=(xx*xy+yx*yy)/sx^2`.
3. **Reject raw 4-entry linear storage**: per-entry linear interpolation collapses rotation
   (`R(0)`→`R(90°)` midpoint is `0.707 I`), distorts scale/shear, has meaningless graph
   lanes, and sampling via decomposition would disconnect playback from per-component
   easing/graph. Decomposed parameters interpolate rotation as an angle and reuse existing
   key/easing/linked/proportional/graph machinery.
4. **Format**: bump minor 0.30→**0.31**. Old 0.30 readers reject newer minors at the
   header (`ProjectLoader::readHeader`). New readers of ≤0.30 files see no `Shear` block
   → default base 0, no keys → legacy bit-identical render path. A 0.31 file with no
   authored shear omits the `Shear` `TimeMap_` block (`hasAuthoredData` false). No new
   block signature: it is a normal 0.23+ channel-track block.
5. **Renderer/picking**: unchanged (they already consume `worldCSRTMatrix`; culling is
   disabled so reflection renders). `SRTExpans` and SRT `KeyOwner`/modes must produce the
   full affine local matrix. `srt_ContentBounds` and `Symbol` already map corners through
   the matrix; Symbol becomes a parallelogram (test focus/cursors).
6. **Tool/UI**: first slice exposes Shear in Inspector as a scalar field plus graph/timeline
   lane; no canvas shear handle required initially. Exact single-target world rotate/scale
   under non-similarity parents and exact group rotate/non-uniform scale use
   `L' = (P^-1 G P) L` and decompose the resulting local linear; do not reuse current
   `rotate += delta` / scale-axis arithmetic for those cases.
7. **Many explicit switches silently miss a new type** and must be updated (§4/§6.5),
   including `BoneKeyUpdater`, blender parent cache keys, static `getLocalSRMatrix`,
   graph default/base and insert-key switches, KeyAccessor live seed, theme color and
   Inspector/TimeLine tables.
8. **Pre-existing defect blocking shear duplicate**: `PropertyTrack::clone()` and
   `copyKeysTo()` copy keys/state but **not channel base values**
   (`src/core/PropertyTrack.cpp:60-97`); node duplicate (`TreeActions::copyKeys`) loses a
   static shear base (and likely existing static Move/Rotate/Scale bases). Fix + red-before
   duplicate test in this slice.

## 1. Canonical runtime local affine representation

### 1.1 Existing formulas

`SRTExpans.cpp`: `localSRMatrix = R(rotate) S(scale)`; `localSRTMatrix = T(pos) R S`;
`localCSRTMatrix = T(pos) R S T(centroid)` (QMatrix4x4 post-multiplies under column-vector
convention); `worldCSRTMatrix = parent * local`. Blender sets `parent` to the parent's
world CSRT (`TimeKeyBlender.cpp:542-585`). A content point maps to
`pos + R S (p + centroid)`.

### 1.2 Canonical value, composition, inverse, pivot

Use the existing `Linear2` layout (`xx,xy,yx,yy`; columns `(xx,yx)`, `(xy,yy)`;
`map(x,y) = (xx*x+xy*y, yx*x+yy*y)`). Define:

```
L(p) = pos + A * (p + centroid)
L_matrix = T(pos) * A * T(centroid)
world = P * L_matrix                 (unchanged)
```

`centroid` stays authored content-space pivot data; order matches legacy. Pos+centroid are
not independent point-map DOF (`translation = pos + A c`) but keeping both preserves
pivot and Move's 4 channels.

Composition/inverse:

```
Affine(A,t) o Affine(B,q) = Affine(A*B, t + A*q)
L^-1(q) = A^-1 * (q - pos) - centroid
A^-1 = (1/det)[[yy,-xy],[-yx,xx]],  det = xx*yy - xy*yx
```

Full `QMatrix4x4::inverted` for world/picking stays; 2x2 inverse is for local math and
singularity tests. Use double inside a gesture, store floats, and one shared relative
invertibility guard (existing `Linear2::inverted` uses fixed `1e-12f`, not scale-relative;
see §6.6).

Pivot math in `srt_MoveMode.cpp`/`srt_CentroidMode.cpp` remains exact iff
`localSRMatrix()` returns full `A` (not `R*S`): Alt-pivot cancellation uses
`(P*A)^-1 = A^-1 P^-1` and keeps a content point still when centroid shifts by `-δ` and
origin by `P_lin^-1 * (world pivot delta)`; `CentroidMode` world symbol uses
`parent * localSRMatrix()` and `localSRTMatrix()` and must include shear. In `KeyOwner`,
`localSRMatrix/localSRTMatrix/localCSRTMatrix` must use shear too.

### 1.3 Decomposition convention and singular/reflection rules

```
A = R(theta) * S(sx,sy) * Sh(k),   Sh(k) = [[1,k],[0,1]]
 ```

Legacy has `k=0`, giving exact `R*S`. For invertible `A`:

```
sx = hypot(xx, yx) > 0
theta = atan2(yx, xx)
det = xx*yy - xy*yx
sy = det / sx                      (signed; sy<0 is a reflection)
k = (xx*xy + yx*yy) / (sx*sx)      (= dot(col0,col1)/sx^2)
recompose: A = R(theta) * [[sx, sx*k], [0, sy]]
```

Bijection between invertible matrices and `(theta, sx>0, sy!=0, k)`.

- **Reflections** are `sy<0` (Scale already allows negative values,
  `Constant::scaleMin=-10000`). `det<0` is legal for rendering/load/keys; GL culling is
  disabled. Reflection transitions are inherently singular in any continuous determinant
  parameterization: changing `det` sign forces `sx*sy` through zero; document/handle via
  sign branch, do not pretend it is unobstructed.
- **Negative scale** in legacy data/UI must preserve stored `sx/sy` values; canonical
  `sx>0` is for converting a matrix, not rewriting loaded parameters
  (`R(theta)S(-sx,sy)Sh(k) = R(theta+pi)S(sx,-sy)Sh(k)`; `R(theta)S(-sx,-sy)Sh(k)` equals
  same with `theta+pi` and same `k`).
- **Singularity**: loading/rendering zero/near-zero scale stays allowed (flat layers exist
  and renderer draws whatever matrix says). Operations that invert/decompose (parent
  inverse for translation/pivot, group solve, canonical decomposition) reject
  non-finite or `|det| <= eps` (relative threshold) and skip/refuse honestly per the
  multiselect policy. Never write NaN/Inf or silently clamp a claimed-exact transform.

### 1.4 SRTExpans shape and bit-identical legacy path

`SRTExpans` keeps pos/rotate/scale/centroid and gains `shear` (plus a `Linear2 linear()`
accessor). Matrix construction:

```
localSRMatrix():
  m = identity; m.rotate(deg(rotate), z); m.scale(scale.x, scale.y);
  if (shear != 0) m = m * shearMatrix(shear);
  return m
localSRTMatrix(): translate(pos) * localSRMatrix()
localCSRTMatrix(): localSRTMatrix() * translate(centroid)
```

When `shear == 0`, no extra multiply and no `sin/cos` re-derivation: matrix bytes identical
to pre-change. `SRTExpans::getLocalSRMatrix(rotate,scale)` and
`TimeKeyBlender::getLocalSRMatrix(node,time)` (`TimeKeyBlender.cpp:72-82`) currently omit
shear; add overload/sampling for bones/influences and any SR-only consumer.

## 2. Animation key/channel representation

### 2.1 Raw four entries vs decomposed parameters

**Raw `(xx,xy,yx,yy)`**
- Pro: closed storage, direct matrix write, 4 channels fit `PropertyTrack::kMaxChannels=5`
  and `KeyProportional::kMaxComponents=5`.
- Con (decisive): `ChannelTrack` interpolates scalars independently, so `R(0)`→`R(90°)`
  midpoint is `[[.5,-.5],[.5,.5]]` (scale 0.707, 29% collapse); scale/shear distort too.
  Matrix-correct sampling would require decomposing keys at sample time, making playback
  disagree with the four eased graph curves or needing a special evaluator/graph. Entries
  are not user channels, partial/split edits can create singular matrices, linked-key
  grouping is meaningless, and coexistence with legacy Rotate/Scale animation forces
  shadowing or migration of keys/ids/easing/proportional links.

**Decomposed parameters (`theta,sx,sy,k`)**
- Pro: angle interpolation never collapses rotation; meaningful graph lanes/easing;
  ordinary partial/split/linked per-channel semantics; proportional arrays unchanged;
  clipboard/duplicate generic channel machinery.
- Con: decomposition seam/angle wrap/scale sign/reflection singular (same class of seam
  legacy separate Rotate+Scale already have); parameter interpolation is not a matrix
  geodesic; reflection sign change passes through singular. Acceptable and explicit;
  document/test branch policy.

### 2.2 Concrete recommended layout

Freeze existing properties:
- `Move`: 4 channels (0/1 graphable pos, 2/3 hidden centroid), `easingComponentCount=2`.
  Do not add channels; changing count breaks legacy `MoveKey` easing layout/old bundle
  reads and graph/proportional indexing.
- `Rotate`: 1 channel, unchanged. `Scale`: 2 channels, unchanged. **Do not add a third
  channel to Scale**: `ScaleKey::kComponents` sizes legacy Scale bundle serialization
  (`ScaleKey.cpp:23`) and old-file deserialization; on-disk 0.30 Scale stores 2 channels.

Add `TimeKeyType_Shear` appended before `TERM`, name `"Shear"` (≤8 chars):
- `propertyChannelCount(Shear)=1`, component 0 graphable, Eased, default 0, finite
  min/max (e.g. ±1e6, documented; solver rejects non-finite/out-of-range rather than
  claiming exactness).
- `easingComponentCount(Shear)=1`, `easingStorageCount(Shear)=1`.
- `TimeLine::storageModel(Shear)=ChannelTracks`, `hasChannelTracks` true (PropertyTrack
  and ChannelTrack automatic); no legacy bundle key class; add to `kTimeKeyNames`,
  `TimeKeyType`, `kTimeKeyTypeInOrderOfOperations` (e.g. after Scale), and exhaustive
  arrays (`TimeKeyType_TERM`).

Runtime: `TimeKeyBlender::blendSRTKeys` samples Rotate/Scale as now, plus
`getShearExpans` sampling `channelTrack(Shear,0)->sample(aTime)` (base 0 if absent),
`setKeyCache(Shear,frame)`, and includes Shear in the parent-cache validity check.
`KeyEasingAccess`/`AutoEasing` resolve `ChannelKey` dynamically; verify no remaining
legacy-only switch misses Shear.

Preservation:

- **Legacy Move/Rotate/Scale and `easingComponentCount`/proportional layout**: unchanged
  on disk; existing types' counts stay identical (static_assert + roundtrip tests).
  `KeyProportional::kMaxComponents=5` and serialized 5-entry arrays stay; `Shear` has 1
  component.
- **Partial/split/linked keys**: Shear is a single-channel property; it uses the same
  ChannelKey linked bit, `frameEditIsLinked`, `setFrameLinked`; `isFrameLinked` reads
  the single key, `canLinkFrame` is false (`graphableCount>1` rule, same as
  Rotate/Opacity/Depth), so no Link/Separate UI for Shear. Rotate/Scale/Move retain their
  split semantics. Transform gestures must edit each atomic property through its own
  key target (in-place existing key edits, never overwrite occupied frames; see
  multiselect audit no-clobber list).
- **Graphability**: Shear componentCount 1 via `easingComponentCount`. Add
  `graph_Curve.cpp::defaultValue` Shear case (must return Shear base/sample, not
  unconditional 0) and `GraphEditor.cpp:2478+` insert-key path (currently explicit switch
  for legacy types; add generic channel path or Shear case pushing `ChannelKey` at
  sampled value). Curve sampling of `ChannelKey` uses track sampling generically, so
  graph equals playback.
- **Clipboard/duplicate**: `TimeLineEditorWidget::getKeyTypeSerialized` has a generic
  `ChannelKey` JSON branch (`Type/Component/Value/Linked/easing`), and
  `TimeLineEditor.cpp::getKeyFromObj` has a generic `usesChannelTracks(type)` branch;
  Shear keys copy/paste once name/storage model recognized — add roundtrip test. Node
  duplicate/`copyKeys` (`TreeActions.cpp:101-133`) calls `PropertyTrack::copyKeysTo`,
  which drops channel base values; fix `clone()`/`copyKeysTo()` to copy base values for
  all channels, or static shear duplicates at 0 (and existing static bases may already
  be lost). Clipboard carries keys only, not base values (existing behavior; document).
- **No rotation collapse**: theta is a scalar Rotate track, k scalar, so key interpolation
  never interpolates matrix entries; test midpoint rotation preserves norm vs raw-matrix
  collapse.
- **Keying policy**: apply `keying::createsKeyOnEdit(Shear,0,1,...)` per property. Static
  shear (no keys, auto-key off) edits base; auto-key creates a key seeded from
  `line.current().srt().shear()`; animated shear keys playhead, in-place, preserving
  split/linked/easing/proportional. Only create a Shear key when Shear actually changes.
  Keep `SRTParam` Move/Rotate/Scale checkboxes; add `necessarilyShear` only if product
  wants it. Multi-target gesture uses one aggregate command/event and includes Shear
  targets and base targets; `TimeKeyBlender::clearCaches(TimeLineEvent&)` only walks
  `targets()` not `baseValueTargets()` (latent gap)—verify base-only Shear edits refresh
  render; add Shear to `BoneKeyUpdater::keyAffectsToInfluenceMap`.

## 3. Format 0.31 migration, defaults, old readers, identity

- Bump minor 30→31 in `FormatVersion.h`, add history comment (new `Shear` TimeMap_ type,
  1 channel, convention/default 0; legacy easing/proportional counts unchanged).
- New reader on ≤0.30: `TimeLine::initProperties` allocates Shear PropertyTrack with base
  0/no keys; no Shear block in old file → default; `hasAuthoredData` false → serializer
  omits block, no lane, blender samples 0 → legacy bit path. No affine migration needed;
  existing 0.22 bundle migration untouched.
- 0.31 file with Shear authored writes normal `TimeMap_` `"Shear"` channel block
  (channelTracks=true, count 1, component 0, ChannelTrack payload with base/keys including
  value, easing, linked, stable id, 5-entry proportional arrays, then empty StateTrack as
  existing channel properties do). Old 0.30 reader rejects at `ProjectLoader::readHeader`
  (`minorVersion > AE_PROJECT_FORMAT_MINOR_VERSION`, "made with a new version... unable
  to read"), so no silent misparse.
- Clipboard risk: JSON unversioned; 0.31 Shear key into 0.30 build resolves type `TERM`
  and error path calls `getTimeKeyName(TERM)` (`kTimeKeyNames.at(TERM)`) — out-of-range
  risk. Guard unknown-type name lookup/clipboard error reporting; test old/new clipboard
  behavior.
- Derived data: cache arrays sized `TERM`; set/check Shear cache and `getLocalSRMatrix`
  must sample Shear; `BoneKeyUpdater` must treat Shear as SRT-affecting. No persisted
  derived state changes.
- **Bit-identical identity renders**: exact legacy matrix call sequence when `shear==0`
  (no reconstruct/reorder). Old files and new files without authored Shear produce
  byte-identical local/world matrices and zero-pixel-diff frames. Assert matrix equality
  (bytes/float exact) plus rendered pixel diff on existing fixtures; explicit zero keys
  also sample 0 and take legacy path.

## 4. Implied tool/UI/inspector/integration changes; what stays unchanged

Unchanged:
- World/hierarchy composition; LayerNode/FolderNode/renderer/MeshTransformer/
  ClippingFrame/mask/FFD/bone matrix consumption; ScenePicker picking and camera paths;
  export engine; GL culling disabled (reflections render).
- `srt_ContentBounds` maps rect corners through full world matrix; already handles
  rotation/shear (world AABB conservative); add tests/document limitations.
- Legacy Move/Rotate/Scale parameter editing and key semantics (except where affine solve
  intentionally replaces approximate world rotate/scale).

Changes implied:
- `SRTExpans` shear field + affine matrix path + Linear2 accessor + static helper overload
  including shear.
- `TimeKeyBlender`: getShearExpans, cache flag, parent-cache check, static
  `getLocalSRMatrix` shear sampling.
- Type tables: enum/name/order/storageModel/propertyChannelCount/channelSpec/
  easingComponentCount/easingStorageCount. Check explicit switches found by grep:
  `BoneKeyUpdater` (add Shear), `graph_Curve.cpp` defaultdict (Shear base), `GraphEditor`
  insert key, `gui/theme/Colors.h` `keyTypeColor` + add key color token (otherwise falls
  back neutral), `prop_KeyAccessor.cpp` add shear get/set/easing/knock/preview/live seed/
  edit name (`liveSeedValue` default 0 would seed scrub keys with 0;
  `liveGroupComponents` default single component is fine), Inspector Kind/row/property/
  setter + `InspectorViewModel` refresh loops + QML `InspectorRow.qml` label/tooltip,
  timeline/graph/theme lane. Clipboard generic branch works; add test.
- SRT tool: `KeyOwner` gains shear target/value/track and affine matrices; `MoveMode`
  previews/symbol use A; exact world rotate/scale after affine foundation is
  `H=P^-1 G P`, `L'=H L`, decompose `A'=H_lin A`, write changed Rotate/Scale/Shear
  channels (pos via H(pos), centroid unchanged) with per-property key policy. Until then
  keep rotation/scale handles constrained/refused honestly under affine parents.
  `CentroidMode`/`Symbol` need sheared geometry tests (focus/cursors on parallelogram).
- Multiselect/group affine later: choose group world `G` about group pivot/frame;
  per root `H=P_i^-1 G P_i` (full affine), `pos_i'=H(pos_i)`, `A_i'=H_lin A_i`,
  `centroid_i'=centroid_i` (proof: `H*T(pos)A T(c)=T(H(pos))(H_lin A)T(c)`). Decompose
  canonically, guard singular/non-finite/range before writing, write Rotate/Scale/Shear
  (+Move pos) per property targets, one aggregate undo/event. Pure translation has
  `H_lin=I`, reducing to exact `pos += P_lin^-1 D`. Group Alt-pivot stays no-op.
- Shear display units open: channel stores raw dimensionless `k`; Inspector may show `k`
  or `atan(k)` angle (visual skew depends on sx/sy), decide product wording.

## 5. Red-before tests / acceptance list

Prove each new test fails on the pre-change tree before trusting it; register with
`ae_test_binary`/CTest labels/timeouts/no fixed sleeps.

1. **Affine math unit**: compose/inverse identity random invertible incl. reflections;
   singular inverse fails; decompose/recompose round-trip; canonical sx>0/signed sy; point
   map equals QMatrix4x4 localCSRT; group `pos'=H(pos), A'=H_lin A, c unchanged`;
   relative singular guard; finite/range refusal.
2. **Legacy identity**: Move/Rotate/Scale/centroid fixtures render/matrix compare
   **exactly** equal pre/post; 0.30 fixture loads with no Shear data; save without shear
   writes no Shear block; legacy `easingComponentCount`/proportional 5-entry layout
   asserted unchanged.
3. **Storage/channel**: Shear 1 graphable channel default 0, hasAuthoredData behavior;
   base/key/easing sample; static/auto-key/animated edits; split/linked non-clobber for
   Rotate/Scale and Shear; proportional reflow; malformed 0.31 block rejected; 0.30 header
   rejection; new reader 0.30 load; clipboard Shear key roundtrip; duplicate copies Shear
   base+keys (red before PropertyTrack base fix).
4. **Blender/cache/render**: nonzero shear changes local/world matrix and pixels; zero
   shear does not; parent Shear animation updates child (red before cache check fix);
   base Shear edit refreshes render; BoneKeyUpdater influence cache rebuild; reflection
   renders; singular local scale still loads/renders.
5. **SRT/Inspector**: translation under sheared/nonuniform parent exact; pivot with shear
   keeps art still; exact rotate/scale under affine parent (red against `rotate+=delta`);
   singular parent skipped/refused; one undo/no centroid clobber; Inspector Shear
   read/write/key/easing/live preview/undo; graph curve equals playback; timeline lane/
   dot/color; Symbol sheared hit/cursors; pick a sheared layer (ScenePicker).
6. **Group affine later**: exact `L'=H L` under rotated+scaled+sheared parents; mixed
   static/animated key targets; rotation interpolation norm preserved vs raw collapse;
   det-sign/singular/range policy; centroid untouched; one aggregate undo/redo/notify.
7. **UI/i18n**: row enabled/disabled states, tooltip, channel key toggle, translations
   (`AE_I18N_SOURCES`/i18n gates), Tools panel group copy stays translation-first until
   affine group step.

## 6. Contradictions, risks, open decisions

1. **“Not a single fixed shear knob” vs one Shear channel**: with Rotate(1)+Scale(2)
   already present, one scalar under fixed `R*S*Sh` is mathematically complete for all
   invertible 2x2 (reflections via signed scale) and runtime is full `Linear2`, not
   TRS-only special casing. But the wording may reject a Shear-named scalar on principle.
   A new 4-channel `Affine` property forces deciding whether it supersedes or composes
   with legacy Rotate/Scale; superseding migrates/shadowes animated keys, ids, split/
   linked frames, proportional bounds; composing creates ambiguous double decomposition.
   **Owner must confirm** the decomposed parameterization + canonical Linear2 is accepted
   as “general affine” rather than a bolted-on knob.
2. **Decomposition branch/angle seams**: a matrix has multiple parameter forms
   (`theta+2pi`; `(theta+pi,-sx,-sy)`; legacy negative scale). Group solve/affine edits
   must pick a branch continuous with current samples/keys (unwrap theta nearest current;
   preserve sign convention where possible) or edits can spin/flip. Pin with tests;
   det-sign changes necessarily pass through singular.
3. **Parameter interpolation caveat**: avoids entry collapse and keeps graph/playback
   aligned, but is not a matrix geodesic under simultaneous nonuniform scale+rotation
   (same as legacy Rotate+Scale) and shear is linear in k. Exact matrix interpolation
   would require a separate mode/evaluator, not silent divergence from graph.
4. **PropertyTrack base-copy bug**: `clone()`/`copyKeysTo()` omit channel base values;
   fix in this slice and prove duplicate red-before (affects shear static base and likely
   existing static bases).
5. **Cache/blend gaps**: parent cache check only Move/Rotate/Scale; `clearCaches(Event)`
   ignores `baseValueTargets`; `BoneKeyUpdater` lacks Shear; static `getLocalSRMatrix`
   lacks Shear. Miss any gives stale matrices/render despite correct math; tests must
   cover base edits, key edits, parent shear animation, influences.
6. **Singularity/range numerics**: `Linear2::inverted` fixed `1e-12f` det cutoff is not
   scale-relative (scale ±10000); define one relative/finiteness guard shared by
   decomposition, parent inverse, pivot, group solve; keep render/load of singular
   matrices allowed; out-of-range decomposed values skip/refuse root, never silent clamp.
7. **Shear range/UI semantics**: raw `k` dimensionless in `R*S*Sh`; `Scale X` scales both
   x outputs (shape scales with shear); `atan(k)` is not visual skew when sx≠sy; choose
   convention/tooltip and commit before editing; no shear gizmo in this slice.
8. **Format/clipboard edges**: file header rejection clean; unversioned clipboard JSON
   can hit old build unknown-type reporting (`getTimeKeyName(TERM)` out-of-range) —
   guard/test. Any 0.31 file is rejected by 0.30 even with no Shear (global header bump).
9. **Affine assumption checks**: Symbol edge/corner/cursor classification under shear and
   `srt_ContentBounds` conservative AABB need tests; add ScenePicker sheared-layer test.
10. **Scope discipline**: translation-first multiselect is independent and should not wait
    on Shear. Do not expose/claim exact group rotate/scale or exact single-target world
    rotate/scale under affine parents until `L'=H L`, decomposition branch and singular
    policies are implemented and proven red-before.
