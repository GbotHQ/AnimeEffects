# PSD import parity

`tests/psd_parity.cpp` records what AnimeEffects' PSD importer produces and
compares it, so the reader can move to the shared **psd-core** library
(`~/dev/psd-cores`, BSD-2) without changing a single imported document.

It is deliberately above the reader. For every corpus file it runs the real
`ctrl::ImageFileLoader` into a real `core::Project` and records:

- the **object tree** — names, kinds, rects, visibility, clipping, depth,
  opacity, per-request blend mode, and the mask (size, hash, content rect);
- the **resource tree** — identifiers, stable layer ids, blend modes, positions
  and each layer's RGBA8 pixels (SHA-256 of the exact buffer the texture is
  uploaded from, i.e. after `img::Util::prepareForSampling`);
- the canvas size, the loader's `log()` (which is the error text on failure) and
  every `warnings()` entry.

Anything the two readers disagree about shows up as a path and two values, so a
disagreement names the layer and the field:

```
[psdcore/rgb8_rle.psd] 2 difference(s)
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
  is missing.
- The other roots are optional: absent ones are skipped and the count is
  reported on the result line.
- The SHA-256 is verified on every run: a fixture regenerated upstream is
  reported instead of being silently compared against a golden recorded from
  different bytes. Re-generate the goldens when that is intended.

## Modes

```bash
# check the current importer against the committed goldens (default mode)
QT_QPA_PLATFORM=offscreen ./build/tests/Debug/psd_parity --check

# record the goldens (uses the importer as built)
QT_QPA_PLATFORM=offscreen ./build/tests/Debug/psd_parity --generate

# during the migration: run BOTH readers and report where they disagree
QT_QPA_PLATFORM=offscreen ./build/tests/Debug/psd_parity --diff --report /tmp/psd-diff.txt

# accept a deliberate (documented) improvement for a group of entries
QT_QPA_PLATFORM=offscreen ./build/tests/Debug/psd_parity --accept psdcore/zip --note "why"
```

`--only <substring>` limits any mode to matching ids; `--strict` turns skipped
corpus files into a failure.

## Golden files

One JSON per corpus entry under `tests/psd_parity/golden/` (the id with `/`
replaced by `__`). Each holds:

| field | meaning |
|---|---|
| `legacy` | what the OLD reader produced. Kept as the migration record; never asserted once the old reader is gone. |
| `expected` | what the importer must produce. Equal to `legacy` for every entry where the two agree. |
| `intentional` | why `expected` differs, for the entries where the migration deliberately changed the result (a documented improvement, not a regression). |
| `difference` | the field-by-field differences `legacy` vs `expected`, recorded when the entry was accepted, so the reason is auditable without re-running the old reader. |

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
  others on purpose, and the sentence is what the user sees. Two readers that
  both refuse a file for different reasons are still a change worth knowing
  about.
