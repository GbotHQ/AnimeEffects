# PSD import parity

`tests/psd_parity.cpp` compares what AnimeEffects' PSD importer produces against
a **frozen** record of what the application's hand-written reader produced, so
the move to the shared **psd-core** library (`~/dev/psd-cores`, BSD-2) could be
made - and stays made - without changing a single imported document.

The hand-written reader (`src/img/PSDReader.cpp`) is gone. What is left of it is
the oracle: the goldens under `tests/psd_parity/golden/`. The importer has one
path now, and this harness is the gate that it still reproduces that record.

It is deliberately above the reader. For every corpus file it runs the real
`ctrl::ImageFileLoader` into a real `core::Project` and records:

- the **object tree** — names, kinds, rects, visibility, clipping, depth,
  opacity, per-request blend mode, and the mask (size, hash, content rect);
- the **resource tree** — identifiers, stable layer ids, blend modes, positions
  and each layer's RGBA8 pixels (SHA-256 of the exact buffer the texture is
  uploaded from, i.e. after `img::Util::prepareForSampling`);
- the canvas size, the loader's `log()` (which is the error text on failure) and
  every `warnings()` entry.

A disagreement shows up as a path and two values, so it names the layer and the
field:

```
[ae/tests/golden/psd_nested_groups/input.psd] 2 difference(s)
    resources.children[0].image.sha256: "d84e…" != "1f70…"
    objects.children[1].rect[1]: "12" != "13"
```

## The corpus

The PSDs are **not in this repository**. They are the fixtures the consumer
checkouts already carry (`psd-core`, `sunder`, `mica`, this repository's own
`assets/sample.psd` and `tests/golden/psd_*` inputs) plus three real layered
documents from `see-through`. `corpus.json` names each file by
`(root, relative path)` and its SHA-256, and one entry is kept per distinct
content.

Roots default to the sibling checkouts (`~/dev/3d-anime/mica`,
`~/dev/sunder`, `~/dev/psd-cores`, `~/dev/see-through`) and this repository for
`ae`. Override one with `--root name=path`.

- `"required": true` entries live in this repository: the harness FAILS if one
  is missing, and they are the entries with a committed golden.
- The other roots are optional: absent ones are skipped and the count is
  reported on the result line. A present sibling file with no golden is a SKIP,
  not a failure - the gate must not depend on what else the machine has checked
  out.
- The SHA-256 is verified on every run: a fixture regenerated upstream is
  reported instead of being silently compared against a golden recorded from
  different bytes. The next step is to re-establish the oracle (see below), not
  to overwrite the golden.

## Modes

```bash
# check the current importer against the committed goldens (default mode)
QT_QPA_PLATFORM=offscreen ./build/tests/Debug/psd_parity --check

# accept a deliberate (documented) improvement for a group of entries
QT_QPA_PLATFORM=offscreen ./build/tests/Debug/psd_parity --accept ae/tests/golden/psd_group --note "why"
```

`--only <substring>` limits any mode to matching ids; `--strict` turns skipped
corpus files into a failure.

`--generate` is **refused**. It used to record `legacy` and `expected` from the
reader as built; with the hand-written reader deleted, recording from the only
remaining reader would compare psd-core with itself and prove nothing. The
refusal prints the recipe below. `--diff` (which ran both readers) and
`--backend` (which selected one) are refused for the same reason.

## Freezing the oracle: what it costs, and how to re-establish one

The goldens are the record of the last build of `src/img/PSDReader.cpp`. They
are the reason the migration is auditable after that file is gone, and they are
also its cost: **a future corpus change cannot record a new oracle here.** The
honest procedure when the corpus or the expected behaviour must change:

1. check out `357ff30f` (the merge that made psd-core the import path, the last
   tree whose `src/img/PSDReader.cpp` exists) or any earlier commit with that
   file, in a separate worktree, and build it;
2. run that build's
   `psd_parity --generate --backend legacy --golden <dir>` to record what the
   old reader produces - both golden fields are the legacy snapshot in that
   mode;
3. run THIS build's `psd_parity --check --golden <dir>` to confirm the importer
   reproduces it, then copy `<dir>`'s entries for this repository's files into
   `tests/psd_parity/golden/`.

`--accept <prefix> --note "why"` remains the way to record a deliberate
difference: it keeps the frozen `legacy` snapshot, replaces `expected` with the
new result, and stores the field-by-field `difference`. A golden that stops
matching is a psd-core change that must be explained with a note; it is never
silently regenerated. (Measured when the reader was deleted: a fresh legacy
recording of all 19 AE-owned files is byte-identical to the committed goldens,
so the `expected` records genuinely are the old reader's output.)

## Golden files

One JSON per corpus entry under `tests/psd_parity/golden/` (the id with `/`
replaced by `__`). Each holds:

| field | meaning |
|---|---|
| `legacy` | what the hand-written reader produced, frozen. Never asserted; `--accept` diffs against it and the README above says how to re-record it. |
| `expected` | what the importer must produce now. Equal to `legacy` for every committed entry. |
| `intentional` | why `expected` differs, for an entry where the migration deliberately changed the result (a documented improvement, not a regression). |
| `difference` | the field-by-field differences `legacy` vs `expected`, recorded when the entry was accepted, so the reason is auditable without re-running the deleted reader. |

The harness needs a GL context (a 4x4 `QOpenGLWidget`; `core::ImageKey`'s mesh
binds one) and the embedded `assets.qrc` (a `core::LayerNode` compiles its
shaders from `:/shaders`). `QT_QPA_PLATFORM=offscreen` is enough; nothing
renders to a screen.

## Why these fields

Each one has a defect behind it or would hide one:

- **object tree rects and order** — the walk reverses the file's record list and
  derives a depth per layer; an off-by-one in either places artwork wrong.
- **opacity and blend mode** — Photoshop's group blend lives in the `lsct`
  block and its layer blend in the record; a reader that reads the wrong one
  imports a group as Normal without failing.
- **clipping and visibility flags** — bit layout differs per writer.
- **layer identity (`lyid`)** — a reimport matches a project's layers by it;
  losing it orphans every edit the user made. (`tests/psd_layer_identity` and
  `tests/psd_relink_safety` gate the behaviour; the golden pins that the reader
  still parses it.)
- **image and mask hashes** — the padding rule, the straight-vs-multiplied
  alpha, the missing-plane fill and the RLE decode all end up here; a mask that
  is off by one texel is a visible edge.
- **`log()` and `warnings()`** — the importer refuses some files and degrades
  others on purpose, and the sentence is what the user sees. A change in which
  of two reasons a file is refused is still a change worth knowing about.
