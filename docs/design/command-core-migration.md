# Commands and shortcuts move to command-core

`gui::KeyCommandMap` owns this application's key table: 32 commands, each with one
`ctrl::KeyBinding`, a translated label and a group. It dispatches through
`KeyCommandInvoker`, persists overrides in `QSettings` group `keybindings`, and is
edited by `KeyBindingDialog` + `KeyBindingDialog.qml`. The menu is a second,
disjoint registry (`gui::MainMenuBar`, camelCase ids) with no shortcut column.

`~/dev/command-core` is the shared library Mica and Sunder already consume. It owns
the *mechanism* (a catalogue of `CommandSpec`s, chords as data, the overrides-only
binding store, conflicts, dispatch, the binding-editor model, the palette scorer) and
none of the words. This note records how AnimeEffects adopts it, in the steps the
brief (`/home/gambot/dev/.agent-work/briefs/shortcut-command-library.md`, §4.4) splits
it into, and what the adoption cost.

## The steps

| step | state | what it does |
|---|---|---|
| A1 | **done** | the dependency; a `gui::CommandCatalogue` built from `KeyCommandMap`'s table, kebab ids, the id-rename table, the legacy `[keybindings]` reader, and their gates. `KeyCommandMap` still dispatches. |
| A2 | not started | `MainWindow::keyPressEvent` calls `Dispatcher::dispatch(chord, Press/Release)` with `Install::Manual`; `KeyCommandInvoker` goes; the repeat policy moves to the app |
| A3 | not started | `MenuCommand` becomes an adapter over a catalogue id and the QML `commandId:` literals become the kebab ids; menus get a shortcut column |
| A4 | not started | `KeyBindingDialog` binds to `BindingEditorModel`; `gui::KeyBindingViewModel` is deleted |
| A5 | not started | the store reads `[keybindings]` through `LegacyImport`, writes `[commands]`, and leaves the old group for one release |
| A6 | not started | optional: a command palette over `search()` |

A1 stops at "provably complete + provably migratable". Nothing user-visible changed:
the dispatcher is the same object, the dialog the same model, the settings file the
same group.

## The id rule, and why it is a table

A command's id is `[a-z0-9]+(-[a-z0-9]+)*`. Lower-case kebab is the union model's
rule, and it earns its place here: an id is a settings key, and settings keys are
case-insensitive on Windows, so `pureArt` and `pureart` are the same key and only one
of them is the id.

Kebab-casing the old PascalCase keys is **not** a transformation. It is the 32-row
table in `src/gui/CommandCatalogue.cpp`:

```
Undo -> undo            SaveProject -> save-project       MoveCanvas -> move-canvas
SelectSRT -> select-srt BrushSizeIncrease -> brush-size-increase  ...
```

A table, because a rule would have to guess ("ResetCanvasAngle" → `reset-canvas-angle`,
but "SelectSRT" → `select-srt` or `select-s-r-t`?), and because a rename is a
migration: `tests/command_catalogue.cpp` walks this table and `KeyCommandMap`'s table
in **both** directions and fails on a key without a row or a row without a key.

The third column is the menu command that performs the same verb (`save-project` →
`saveProject`), published as the tag `menu:saveProject`. Two id spaces exist today and
they are joined by data instead of by a third name; A3 turns the tag into the menu
adapter and the second space disappears.

## The stored bindings

`QSettings`, group `keybindings`, overrides only, one int triple per key
(`"90,1,-1"` = key, modifier mask, sub-key), keyed by the **old** id — so the rename
is the one thing in this migration that can lose a user's data. Two mechanisms cover
it, and they are separate on purpose:

1. `LegacyBindings::read` translates the whole group: every entry becomes a chord
   under its new id, or a line in `dropped()` naming the old key, the new id and the
   reason. Its `importFunction()` is the store's `LegacyImport` seam.
2. `CommandCatalogue::migrations()` is the `IdMigration` list, which renames ids in a
   store that already exists under the new group.

What cannot travel is stated rather than approximated:

- **a two-key binding** (`Ctrl+Q then P`). command-core models one combination per
  binding (its PROJECT.md, "Not in v0.1: multi-stroke bindings"), and a sequence is
  not a chord. Reducing it to its first key would fire `Ctrl+Q` alone — a different
  command — so the entry is dropped **and logged** with both ids.
- a value that names no bindable key, an empty value, and a key this release no
  longer has: each is a `dropped()` line, never a silent skip.
- the **keypad modifier** is dropped by `Chord` itself (its decision 3: the keypad
  names the input device, not the chord). The binding still fires on both; nothing is
  reported because nothing is lost.
- **Shift+] stays on the unshifted key code.** `ctrl::unshiftedKeyForShift` exists
  because Qt delivers `BraceRight`; the chord is built from the stored key code, so
  the fold is preserved rather than re-guessed.

An entry whose value equals the shipped default is not kept as an override: the store
writes differences only, which is what lets a default move in a later release without
touching a user who never edited it. The effective binding is identical either way,
and the gate asserts the effective text, not the storage.

## What A1 does at runtime

`MainWindow` builds the catalogue once, after `KeyCommandMap::readFrom`, and logs
`validationLines()` + the two problem lists **only when they are non-empty**. That is
the migration's shadow: the library re-checks a table this application has never had a
test for (a default chord that names no key, two commands on one chord), and the
report is a `qWarning`, not a UI.

## Gates

- `tests/command_catalogue` (offscreen, no display): both-way table identity, the
  kebab rule, every default chord parsed and printed back through
  `commandcore::Chord::fromString` (with a negative control), the library's own
  validation, the synthetic old INI through `LegacyImport` (33 entries, 29 applied,
  4 dropped with id and reason, one real edit kept), the `IdMigration` path, a save
  after the migration, and a reload.

## Where the library did not fit (feedback for `~/dev/command-core`)

1. **`LegacyImport` cannot report.** It answers `optional<QVector<Chord>>` per id, so
   an entry it cannot translate has nowhere to say so; the store's `LoadReport`
   reports *its* own parse failures, not the importer's refusals. A1 keeps the report
   on the app side (`LegacyBindings::dropped`), which means the rule "never drop a
   binding without a line" is an app convention, not a library guarantee. A
   `LegacyImport` that can return a reason would make it one.
2. **No multi-stroke binding** (its PROJECT.md decision 4). AnimeEffects has shipped a
   two-key chord since the format existed, and the dialog teaches it: a bare key after
   a fresh chord becomes its sub-key. A1 can only drop those entries with a log line.
   A2-A4 need a decision — a sequence type in the library, or AE keeping the second
   key app-side — before the binding editor can be replaced, because the editor's
   *rules* are the sub-key rules.
3. **No repeat/throttle policy.** AE throttles auto-repeat in `MainWindow` with a
   hard-coded command list and a 125 ms delay from settings; the dispatcher has no
   notion of it (A2's `repeats: false` / `repeatDelayMs` do not exist in 0.1.0). Any
   app that moves delivery into the library has to keep its own repeat gate in front
   of it — which is fine, but it means the "one resolver" claim covers resolution, not
   rate.
4. **Chords are platform-neutral, the app is not.** `ctrl::KeyBinding::text()` prints
   `Cmnd` on macOS and swaps Ctrl/Meta, while `Chord::text()` prints `Ctrl`. Storage is
   unaffected (the flags are Qt's), but any user-visible chord text that comes from the
   library will read wrong on macOS until `Chord` grows a native spelling.
5. **Two id spaces are an app problem the library cannot see.** The key table's
   `SaveProject` and the menu's `saveProject` are one verb with two names; the
   catalogue's id is a third. A1 records the mapping as a tag so A3 can retire the
   menu's space, but nothing in the library detects the drift in the meantime.
