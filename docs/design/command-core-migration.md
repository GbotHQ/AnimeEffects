# Commands and shortcuts move to command-core

`gui::KeyCommandMap` owns this application's key table: 32 commands, each with one
`ctrl::KeyBinding`, a translated label and a group. Since step A2 the key is resolved by
`commandcore::Dispatcher` (reached through `gui::KeyCommandDelivery`, from
`MainWindow::keyPressEvent`); the table still persists overrides in `QSettings` group
`keybindings` and is still edited by `KeyBindingDialog` + `KeyBindingDialog.qml`. The
menu is a second, disjoint registry (`gui::MainMenuBar`, camelCase ids) with no
shortcut column.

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
| A2 | **done** | `MainWindow::keyPressEvent`/`keyReleaseEvent` call `Dispatcher::dispatch(chord, phase)` through `gui::KeyCommandDelivery` with `Install::Manual`; `KeyCommandInvoker` is deleted; `repeats: false` on the three hold commands and `Dispatcher::repeatDelayMs` replace the hand-written gate; the catalogue subscribes one handler per command |
| A3 | not started | `MenuCommand` becomes an adapter over a catalogue id and the QML `commandId:` literals become the kebab ids; menus get a shortcut column |
| A4 | not started | `KeyBindingDialog` binds to `BindingEditorModel`; `gui::KeyBindingViewModel` is deleted |
| A5 | not started | the store reads `[keybindings]` through `LegacyImport`, writes `[commands]`, and leaves the old group for one release |
| A6 | not started | optional: a command palette over `search()` |

A1 stopped at "provably complete + provably migratable": nothing user-visible changed.
A2 moves delivery and keeps the user-visible behaviour: every shipped key still runs the
command it names, a stored rebinding (including the two-key form) still resolves, a held
key still repeats only where it did, the same 125 ms setting throttles it, and a text
field still keeps its keys. The dialog and the settings group are untouched (A4/A5).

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

## What A2 does at runtime

`MainWindow::keyPressEvent`/`keyReleaseEvent` are two lines each: hand the event to
`gui::KeyCommandDelivery`, and consume it when a command owned the key. Everything else
lives in that one object, and nothing in it re-implements what the library already owns.

- **The chord.** `Chord::fromKeyEvent` does not exist in 0.1, so the event becomes a
  `ctrl::KeyBinding` (which folds Shift's symbol back onto its key - Qt delivers
  `BraceRight` for `Shift+]`) and then goes through `CommandCatalogue::chordFor`, the
  same conversion every shipped default went through in A1. One conversion, so an event
  and a default cannot disagree about what `Shift+]` is.
- **The phase.** A press/release the platform repeated is `RepeatPress`/`RepeatRelease`;
  that is what the library's repeat policy is written against.
- **The repeat policy is data on the command.** `move-canvas`, `rotate-canvas` and
  `save-project` declare `repeats = false` in the id table, replacing
  `MainWindow`'s hard-coded `disallowedRepeats` list: a held Space pans once, and a held
  Ctrl+S does not save once per platform repeat. Every other command repeats.
- **The 125 ms throttle is the user's setting**, `generalsettings/keybindings/keyDelay`
  (default 125), read into `Dispatcher::repeatDelayMs` at startup and again when the
  general settings dialog applies. 0 delivers every repeat, as the dialog's range allows.
- **Execution moved to the catalogue's subscribers.** `CommandCatalogue::attach` gives
  every command a press and a release handler that run `KeyCommandMap`'s listener list -
  in registration order, several widgets legitimately react to one key, and read at
  DISPATCH time so a listener registered later still runs. Every command is subscribed,
  not only the ones with a listener, because the library consumes a chord that is
  BOUND whether or not anything is subscribed (`execute()` returns true with no handler).
- **The bindings in force are the table's.** The library resolves from its own copy, so
  `syncBindings` publishes `KeyCommandMap`'s effective map as the registry's overrides:
  the shipped default where the user never edited it, the user's entry where they did,
  and an explicitly unbound id for the two-key form (which has no chord). `MainMenuBar`
  calls it after the binding dialog closes, so a rebind takes effect on the next key
  rather than at the next launch - the defect command-core's own risk list names.
- **The two-key form stays in the application.** `Ctrl+Q` then `P` is not a chord, so
  the second key is completed in `KeyCommandDelivery` and the command runs by id.
  A4/A5 decide whether a sequence type arrives; until then a stored two-key entry is
  unbound in the registry (its first key falls through) and the sequence completes it.
- **A release belongs to the press of the same KEY**, not to the chord it spells now.
  Measured with `AE_KEY_TRACE`: a user who lets go of Shift before Space delivers a bare
  `Space` release, which is `Move canvas`, so a chord-resolved release ended the wrong
  command and left `Shift+Space` (rotate) armed for the rest of the session. The invoker's
  "release the last command" was really this rule; the delivery keeps an armed-chord map
  keyed by the pressed key, and repeats and the release both use it.
- **`AE_KEY_TRACE=1`** turns on the dispatcher's trace (`qInfo`: the chord, the command,
  and why a repeat was dropped). It is how `scripts/gui/probe_key_path.sh` reads the real
  application, and it replaces guesswork whenever a key "does nothing".

Gates:

- `tests/command_catalogue` (A1, unchanged): table identity both ways, the kebab rule,
  every default chord parsed and printed back, the library's validation, a synthetic old
  INI through `LegacyImport`/`IdMigration`, a save and a reload.
- `tests/command_dispatch` (offscreen): every shipped key runs its own command exactly
  once; `repeats = false` on exactly the three hold commands; a held key repeats only
  after the delay (125 ms from the setting, and a stored 400 ms) and never for the three;
  Shift's symbol folds onto its key; a focused `QLineEdit` keeps a key that a command
  binds (and the same key runs the command when the window has it) - which is what
  `Install::Manual` plus no event filter buys; Enter/Escape in a dialog stay the dialog's;
  a stored rebinding and the two-key form still resolve, and a rebind written back into
  the table takes effect on the next key; a release ends the command its KEY armed, in
  both orders; a listener added after `attach` still runs.
- `scripts/gui/probe_key_path.sh` (live, no accessibility tree): the shipped application
  under Xvfb, keys through xdotool, verdicts from the dispatcher's own trace - a bare
  printable key, a stored rebinding, a held Space (repeat consumed), a held Ctrl+Right
  (repeat throttled), Shift+Space released after Shift, and Ctrl+S saving the file
  (mtime).

## Where the library did not fit (feedback for `~/dev/command-core`)

1. **`LegacyImport` cannot report.** It answers `optional<QVector<Chord>>` per id, so
   an entry it cannot translate has nowhere to say so; the store's `LoadReport`
   reports *its* own parse failures, not the importer's refusals. A1 keeps the report
   on the app side (`LegacyBindings::dropped`), which means the rule "never drop a
   binding without a line" is an app convention, not a library guarantee. A
   `LegacyImport` that can return a reason would make it one.
2. **No multi-stroke binding** (its PROJECT.md decision 4). AnimeEffects has shipped a
   two-key chord since the format existed, and the dialog teaches it: a bare key after
   a fresh chord becomes its sub-key. A2 keeps that half in the application
   (`KeyCommandDelivery::completeSequence` runs the command by id, and the entry is
   published as explicitly unbound so its first key falls through); A4/A5 still have to
   decide whether a sequence type arrives or the form retires, because the editor's
   *rules* are the sub-key rules.
3. **The repeat policy arrived in 0.1.0 and fits.** `CommandSpec::repeats` +
   `Dispatcher::repeatDelayMs` + `KeyPhase::RepeatPress/RepeatRelease` replaced AE's
   hand-written gate (a hard-coded `disallowedRepeats` list and a `QElapsedTimer`
   comparison in `MainWindow`) with no behaviour change: measured live, a held Space is
   consumed and runs once, a held Ctrl+Right is throttled at 125 ms and runs again after
   it. A1's note that "the dispatcher has no notion of it" is obsolete.
4. **No `Chord::fromKeyEvent`.** Every consumer builds a chord from a `QKeyEvent`, and
   the platform-specific part (Shift's symbol fold: `BraceRight` + Shift means `]`) is
   the app's again. A `Chord::fromKeyEvent(const QKeyEvent&)` that folds the symbol
   would be one small function in the library and delete the last copy of that table
   from three applications. AE's copy is now `ctrl/unshiftedKeyForShift` only - the
   duplicate that lived in `MainWindow.cpp` is gone.
5. **`Release` is resolved by chord, so it cannot know which command a key armed.** A
   modifier released before the key delivers a release whose chord names a DIFFERENT
   command (Shift+Space -> a bare Space release = Move canvas), so a hold command is
   either ended wrongly or never ended - measured live: Rotate canvas stayed armed for
   the rest of the session. The app keeps an armed-chord map keyed by the pressed key.
   A `Dispatcher` that accepted "this release belongs to the press of key K" (or a
   release phase carrying the press's chord) would make the rule the library's, and both
   of AE's hold commands are exactly that case.
6. **A bound chord is consumed even when nothing is subscribed.** `execute()` returns
   true when the command is found, live and enabled, handler or not, so an app that
   subscribes only the commands it has handlers for silently swallows keys. A
   `subscribe`-aware resolution (or `Unclaimed` when no handler exists) would let an app
   leave a command bound-but-inert. AE subscribes all 32 for this reason.
7. **Chords are platform-neutral, the app is not.** `ctrl::KeyBinding::text()` prints
   `Cmnd` on macOS and swaps Ctrl/Meta, while `Chord::text()` prints `Ctrl`. Storage is
   unaffected (the flags are Qt's), but any user-visible chord text that comes from the
   library will read wrong on macOS until `Chord` grows a native spelling.
8. **Two id spaces are an app problem the library cannot see.** The key table's
   `SaveProject` and the menu's `saveProject` are one verb with two names; the
   catalogue's id is a third. A1 records the mapping as a tag so A3 can retire the
   menu's space, but nothing in the library detects the drift in the meantime.
9. **`QSettings`' comma round trip has to be in any legacy reader (A5).** This
   application writes its overrides through `QSettings`, which QUOTES a string that
   contains commas (`Undo="85, 1, -1"`); an unquoted `Undo=85,1,-1` reads back as a
   QStringList whose `toString()` is empty, so a hand-edited entry silently falls back
   to the shipped default. Measured while writing A2's live probe, which seeded the
   unquoted form and saw the default resolved. `LegacyBindings::read` should accept
   `toString()` OR `toStringList()` before A5 turns it into the shipped migration.
10. **This application has TWO settings files, and A5 must pick the right one.** The key
    table is read through `QSettings(IniFormat, UserScope, org, app)`, which on Unix is
    `<org>/<app>.ini`; every other setting goes through a plain `QSettings()`
    (NativeFormat), which is `<org>/<app>.conf` beside it. Strace-confirmed. The
    `[commands]` group A5 introduces should live in the file the key table already
    reads, or the migration will read one file and write the other.

## What is left for A3-A6

- **A3**: `MenuCommand` becomes an adapter over a catalogue id, the QML `commandId:`
  literals become the kebab ids, and the menus read their shortcut column from
  `Dispatcher::chordTexts`. The `menu:` tag `CommandCatalogue` publishes is the join.
- **A4**: `KeyBindingDialog` + `KeyBindingDialog.qml` bind to `BindingEditorModel` and
  `gui::KeyBindingViewModel` goes. It must keep the two-key decision from item 2, and
  `KeyCommandDelivery::syncBindings` is the seam that must stay fed after an edit (today
  `MainMenuBar` calls it after the dialog closes).
- **A5**: the store reads `[keybindings]` through `LegacyImport`, writes `[commands]`
  portable text and leaves the old group for one release. `syncBindings` then becomes
  the store's job and should be deleted, together with the in-memory bridge; items 9 and
  10 are the traps waiting there.
- **A6**: optional command palette over `search()`.
