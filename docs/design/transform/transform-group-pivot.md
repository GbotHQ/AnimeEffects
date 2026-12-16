# Group Alt-pivot: session pivot override

Status: implemented.

## Decision

A multi-root selection has no single authored origin to rewrite: editing every
root's `centroid` would move each piece of artwork relative to its own local
origin and cannot define a shared rotation/scale centre. Group Alt-drag is
therefore a **session/tool pivot override**, not persisted actor data.

- **Owner and scope:** `SRTEditor` holds one optional world-space pivot
  (`hasGroupPivotOverride()` / `groupPivotWorld()`), passed to the current
  `GroupTransformMode`. It is not serialized, not written to any node, and does
  not create undo history, keys or timeline events.
- **Lifecycle:** it resets when the selection/target set changes, the editor is
  recreated (tool switch), or the tree is restructured. It survives mode
  rebuilds for the same selection (frame changes, parameter changes, external
  key edits).
- **Gesture:** with Alt over the pivot (the default group AABB centre or the
  override), the group gizmo exposes `FocusType_Pivot` with the crosshair
  cursor. Alt-dragging moves the pin only; artwork is untouched. Alt over any
  other handle keeps that handle's behaviour. A world pin stays fixed when the
  group is translated later, like a scene cursor.
- **Math and gizmo:** rotation, uniform corner scale and axis scale solve about
  `GroupSymbol::pivotWorld()`; the symbol draws the override with accent ink and
  an always-visible ring so its non-default state is clear. Default pivot
  behaviour and the single-target `Symbol`/centroid path are unchanged.
- **Copy:** the Transform panel's group status line states
  "Multiple layers selected; Alt-drag the pivot". The single-target centroid
  toggle remains hidden in group mode because group pivot editing never touches
  centroids.
