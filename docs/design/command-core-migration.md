# Commands and shortcuts move to command-core

`gui::KeyCommandMap` owns this application's key table: 32 commands, each with one
`ctrl::KeyBinding`, a translated label and a group. Since step A2 the key is resolved by
`commandcore::Dispatcher` (reached through `gui::KeyCommandDelivery`, from
`MainWindow::keyPressEvent`); since step A4 the table is no longer what the editor edits:
`KeyBindingDialog` renders `commandcore::BindingEditorModel` and a capture writes the
registry, so the form, the dispatcher and the menus share one binding store. Since step
A5 persistence is the library's too: `commandcore::BindingStore` imports the old
`QSettings` group `keybindings` once, writes portable chord text under `commands`, and a
key on a menu-only command survives a restart. The menu used to be a second, disjoint
registry; since A3 its rows name catalogue ids too.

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
| A3 | **done** | the header menu's rows name catalogue ids: `MenuCommand` is an adapter over one (`text`/`enabled`/`checked`/`shortcutText` from the registry + dispatcher), the QML `commandId:` literals are the kebab ids, and every menu row has a shortcut column fed by the effective binding |
| A4 | **done** | `KeyBindingDialog` renders `commandcore::BindingEditorModel` (wrapped by `gui::KeyBindingEditorModel`); `gui::KeyBindingViewModel` is deleted; every catalogue command - the menu's own included - has an editable row, and a captured chord resolves in the same turn |
| A5 | **done** | `commandcore::BindingStore` reads `[keybindings]` through `LegacyImport` once, writes `[commands]`, leaves the old group for one release, and persists a menu-only command's key too; `syncBindings` is gone |
| A6 | **not done, deliberately** | an optional command palette over `search()`; not a feature this application's user asked for |

A1 stopped at "provably complete + provably migratable": nothing user-visible changed.
A2 moves delivery and keeps the user-visible behaviour: every shipped key still runs the
command it names, a stored rebinding (including the two-key form) still resolves, a held
key still repeats only where it did, the same 125 ms setting throttles it, and a text
field still keeps its keys. A3 retires the menu's second id space: a menu row and a key
are the same command, so a row shows the command's title, its category, its enabled and
checked state, and its EFFECTIVE chord. A4 makes the binding editor edit that same
catalogue, so the 25 menu-only commands finally have a row to bind. A5 makes that row's
key durable: the store writes it by catalogue id, and the old settings group is only the
migration's source.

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

The third column is the menu command that USED to perform the same verb
(`save-project` → `saveProject`). Until step A3 the two id spaces were joined by
publishing that name as the tag `menu:saveProject`; A3 removed the second space (the
QML rows now name the catalogue id), so the tag is gone and the column survives as the
record of which rows were joined - `tests/command_menu_ids.cpp` checks it against the
menu declaration in both directions, so it cannot rot into a second naming.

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
- **The bindings in force were the table's (A2; A5 reverses this).** The library resolves
  from its own copy, so `syncBindings` published `KeyCommandMap`'s effective map as the
  registry's overrides: the shipped default where the user never edited it, the user's
  entry where they did, and an explicitly unbound id for the two-key form (which has no
  chord). `MainMenuBar` called it after the binding dialog closed, so a rebind took
  effect on the next key rather than at the next launch. A5 makes the store the
  authority, keeps the two-key publish, and deletes the table-derived one: it could
  silently revert a stored menu-only key.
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

## What A3 does at runtime

The header menu was a second command registry: `gui::MainMenuBar` held a `QHash` of
`MenuCommand`s keyed by camelCase ids, each carrying its own `tr()`d text, its own
enabled flag and its own callback, with no shortcut column and no join to the key table.
A3 makes it a VIEW over the catalogue.

- **One declaration per command.** `src/gui/MenuCommandTable.h` declares every command
  the header shows that the key table does not: `id` (the kebab catalogue id AND the QML
  `commandId:` literal - one string), `title`, the catalog `context` that title already
  ships in, `category`, `checkable`. The three commands a key ALSO binds (`undo`, `redo`,
  `save-project`) are rows there too, marked `sharedWithKeyTable`: their chords and
  repeat policy are the key table's, their words and category are the table's, and
  `KeyCommandMap` reads the same strings - so the Edit/File menu rows and the
  key-bindings list cannot disagree. Because the strings are `QT_TRANSLATE_NOOP`ed in the
  context they already lived in, moving them out of `MainMenuBar`'s `tr()` calls orphaned
  no catalog (a wrong context silently ships English - AGENTS.md).
- **The category is the menu's.** `undo`/`redo` are `edit`, `save-project` is `file`;
  `general` disappeared (its only remaining row, `Hide/Show docks`, is a `view` action).
  The key-bindings form now lists `Edit, File, Timeline, View, Tools`.
- **`gui::MenuCommand` is an adapter over an id** (`src/gui/qml/MenuCommand.*`):
  `text` = the spec's title (CONSTANT - structure does not change at runtime),
  `enabled`/`checked` = the registry's `CommandState` (the window pushes the truth;
  `setEnabled`/`setChecked` write the registry), `shortcutText` =
  `Dispatcher::chordTexts(id)` joined, `trigger()` = `Registry::execute(id)`. It holds the
  registry and dispatcher through `QPointer`, because the header scene outlives the
  catalogue during shutdown (MainWindow's members die before its QObject children) and a
  row read then must answer empty, not follow a dangling pointer.
- **One activation runs one verb.** A menu-only command's body is registered with
  `CommandCatalogue::setMenuRun` and reaches the same subscriber a key does
  (`CommandCatalogue::runById`: the map's listener list, then the menu body). A shared
  command gets NO menu body: its key listeners are the body. So the File > Save project
  row and Ctrl+S are one call, not two copies.
- **The checkable flip is corrected, not obeyed.** command-core's `execute()` flips a
  checkable command's `checked` before the body runs (a QML `Action` does). This
  application's rule is the dock's: `updateLayoutButtons` reads the dock back and pushes
  it in the same activation, and the registry coalesces state notifications to one per
  event-loop turn, so the scene never sees the transient value.
- **The menu's right column is data, not a shortcut object.** `HeaderMenuItem.qml`
  draws `action.shortcutText` (right-aligned, caption size, muted; `Accessible.ignored`)
  and `HeaderMenu.qml` adds it to the measured width. It is deliberately NOT a QML
  `Shortcut`: the header takes no focus and a QML Shortcut there would claim the key
  before the window's dispatcher. A rebind shows on the next menu open with no rebuild,
  because the adapter listens to `Registry::bindingsChanged`.
- `HeaderCheckableAction.qml`'s `checkableState` now comes from the spec instead of being
  hardcoded true.

Gates:

- `tests/command_menu_ids` (offscreen): every `commandId:` literal in EVERY scene under
  `src/gui/qml/` (not only the header - a second menu must be covered without anyone
  remembering this gate) names a catalogue command, and the one `mainMenu` lookup does
  too; a declared row is never unreachable, each menu's rows have that menu's category,
  every row's shortcut text equals the dispatcher's chord list (with a stored two-key
  binding as the discriminator: `KeyBinding::text()` prints it, the column must be
  EMPTY), a rebind changes the column and announces it, one spec per id, and a row runs
  its command exactly once. The literal scan is shown able to fail: a synthetic file
  with the old camelCase spelling must be refused.
- `tests/header_model` drives a real registry through the adapter; `tests/header_scene`
  loads the real `HeaderBar.qml` over a fake command registry whose ids are the scene's
  literals (a second check on them) and asserts the chord column reaches the row.
- `scripts/gui/probe_key_path.sh` is unchanged and still green (the key path did not
  move).

## What A4 does at runtime

The key-bindings form was its own editor: `gui::KeyBindingViewModel` held one row per KEY
command, carried its own copy of the capture rules (Delete clears, a bare key after a
fresh chord becomes its sub-key, a conflict labels both rows), and `saveSettings()` wrote
those rows back into `KeyCommandMap` before `MainMenuBar` published the table to the
registry. A rebind therefore travelled table -> `syncBindings` -> registry, and the 25
commands the menu declares but the key table does not had no row at all, so they could not
be given a key.

A4 puts the form on the library's model and makes the catalogue the store of the edit:

- **The rows are the catalogue's.** `gui::KeyBindingEditorModel` IS
  `commandcore::BindingEditorModel` (it derives, and does not wrap a second copy): the
  rows, the categories, the filter, `modified`/`unbound`, the conflict sentence and every
  capture rule are the library's, so Sunder's editor and this one cannot answer one
  keystroke differently. `BindingEditorModel` lists `commandsWithSurface(Editor)`, which
  every `CommandSpec` declares by default, so all 57 commands (32 key + 25 menu) have a
  row - including `new-project`, which no key table ever held. The gate asserts the row
  count equals the registry's and that no command is exempt, so an accidental omission
  fails instead of shipping.
- **The capture writes the registry, immediately.** A captured chord lands in the
  dispatcher's own binding map, so it fires on the next key press with no accept, no
  table round trip and no restart. That is the whole point of the form editing the
  catalogue; A2's `syncBindings` was still fed after the dialog closed in A4, but it was
  no longer what made an edit real, and A5 deletes it.
- **The dialog is the transaction.** On open it snapshots `registry->overrides()`; Ok
  mirrors the commands the user CHANGED into `KeyCommandMap` (`applyEditedBindings`) and
  persists the changed overrides (the table's old format in A4, the library's store since
  A5); Cancel puts the snapshot back. `done()` is the one exit, so Ok, Cancel, Escape and
  the window's close button all take the same path.
- **AE adds three things, none of them a rule.** `KeyBindingEditorModel` supplies the
  category tabs (the library's model is a filtered list, so a tab strip needs the
  categories and the tallest one's count), the Shift-symbol fold a Qt key event needs
  (`BraceRight` + Shift is `]` here, and the library has no `Chord::fromKeyEvent`), and
  the stored two-key entry the chord model cannot hold. It also refuses a key this
  application cannot deliver (a bare modifier, a media key) before the chord is built -
  `ctrl::KeyBinding::isValidBinding()` is this application's key vocabulary and
  `CommandCatalogue::chordFor` refuses the same set, so a row can never hold a binding
  that cannot fire.
- **The two-key form survives in one direction.** A stored `Ctrl+Q then P` still fires
  (the delivery completes the sequence from the table), and the row prints it
  (`Ctrl + Q, P`, the app's own `KeyBinding::text()`) instead of "Not set" - the model
  reports `sequence` for it, and `unbound` is false, because it IS bound. Capturing a
  chord on that row replaces it, and Delete clears it; the editor cannot CREATE a
  sequence, because command-core models one combination per binding (its decision 4).
- **The accept leaves a two-key entry alone.** The unchanged test is the OVERRIDE MAP
  (before/after), not the chord: `applyEditedBindings` skips a row whose override did not
  move, which is what keeps a two-key entry (published as an engaged empty list) alive
  through an accept that never touched it.
- **`syncBindings` merged (A4; deleted in A5).** The table was the authority for the
  commands it declared and for nothing else. Replacing the whole override map would have
  dropped a key the editor had just set on a MENU-only command the moment the dialog
  closed - the post-dialog resync would undo the edit it was publishing. A5 removes the
  resync entirely: the store is the authority, and the table only mirrors it.
- **Cancel restores, and the row says so.** The library writes an accepted capture
  immediately, so a rejected dialog has to put the snapshot back
  (`Registry::setOverrides`) and re-seed the model's sequence texts, or the form would
  show a chord the bindings no longer have.
- **The keyboard comes back after an edit.** The library rebuilds its whole model on a
  binding change (it re-reads the joined chord text from the registry), and a Qt Quick
  view destroys its delegates on a model reset. Without the scene's retry
  (`pendingFocusId` + `focusCommand`) every accepted chord dropped the focus and Tab
  stopped walking the commands - measured, and pinned by the gate.
- **State, not prose.** The row's second column carries `conflict` ("Also used by Save
  project") and, while a capture is open, `captureError` ("Already used by Save project");
  both are the library's sentences. The chord column carries the binding. A refused
  capture keeps the capture open and changes nothing - the old form accepted the duplicate
  and labelled both rows, but a chord two commands hold never runs (the registry reports
  it as ambiguous), so refusing costs nobody a working key.

**What A4 left for A5**: a key set on a menu-only command lived in the registry for the
session only. `KeyCommandMap` has no row for it, so the old `[keybindings]` file could
not hold it, and A4 deliberately did not invent a second store. A5 closes that: see
"What A5 does at runtime" below.

Gates:

- `tests/binding_editor` (offscreen, replaces the deleted `tests/key_binding_form`):
  every catalogue command has a row; the tab strip is the catalogue's categories in its
  order with the tallest one sizing the window; the capture rules are the library's
  (replace, refuse a chord another command holds, ignore a repeat, Escape cancels,
  Delete/Backspace clears, a bare modifier stays out); a captured chord fires on the next
  `Dispatcher::dispatch` with a CONTROL that shows a table-only edit does NOT resolve (the
  pre-A4 shape); a captured `Shift+]` is the chord the key path resolves; the accept
  mirrors only the changed rows and the settings file round-trips both the rebind and the
  clear; a two-key entry is displayed as itself, survives an accept that ignores it, and
  is replaced by a captured chord; a menu-only command's key survives the post-dialog
  resync; and the REAL `KeyBindingDialog.qml` switches rows by category, keeps the
  keyboard on the row it just edited, and writes/deletes a row from a key pressed in its
  chord field.
- `tests/command_menu_ids` and `tests/command_dispatch` still pass unchanged (the key
  path and the menu column did not move).
- `scripts/gui/probe_keybindings.sh` still opens the dialog from Preferences, switches a
  tab and cancels.

## What A5 does at runtime

`gui::CommandCatalogue` owns the one `commandcore::BindingStore`, in the same IniFormat
settings file `[keybindings]` has always lived in (the application's other settings are
the NativeFormat `.conf`, which is the trap this step had to avoid). `loadBindings()` runs
after the catalogue is complete - after `MainMenuBar` declared the menu-only commands -
imports `[keybindings]` through `LegacyBindings` exactly once, writes `[commands]`
(including the `schema` key that makes "once" mean once), and applies the store's
overrides to the registry. The first launch also writes the store back, so a user who
resets their last override does not get the old file re-imported on the next start.

- **A menu-only command's key is durable.** The store is keyed by catalogue id, so
  `new-project` persists exactly like `undo`; the old table had no row to write.
- **`KeyCommandMap` is a mirror, not the authority.** `applyStoredBindings()` writes the
  registry's effective bindings back onto the table's rows, because the two-key path
  (`KeyCommandDelivery::completeSequence`) and the header's key hints read the table. It
  never publishes a table edit to the registry, which is what makes the old
  `syncBindings` safe to delete: publishing from a table the application no longer writes
  would silently revert a stored key on the next start.
- **The two-key form is the one exception, and it is in the table.** command-core models
  one chord per binding, so a stored `Ctrl+Q then P` has no store form; the table keeps it
  and the mirror publishes the id as explicitly unbound (its first key falls through, and
  the delivery completes the sequence). `LegacyBindings::refusalFunction()` reports the
  entry's id and reason instead of dropping it silently.
- **The dialog is still one transaction.** Accept mirrors the changed rows into the
  table, saves the changed overrides through the store and re-applies the stored
  bindings (which is also what makes Delete on a two-key entry stick). Cancel restores
  the registry snapshot and writes nothing.
- **Gate**: `tests/binding_store` (offscreen, four cases) - an ordinary rebind and a
  menu-only rebind survive a restart, the legacy group is imported once (clearing a
  binding does not resurrect the old chord), and an engaged-empty binding stays unbound.
  The old route's loss is kept as a control in the menu-only case.

## Where the library did not fit (feedback for `~/dev/command-core`)

1. **`LegacyImport` cannot report.** It answers `optional<QVector<Chord>>` per id, so
   an entry it cannot translate has nowhere to say so; the store's `LoadReport`
   reports *its* own parse failures, not the importer's refusals. A1 keeps the report
   on the app side (`LegacyBindings::dropped`), which means the rule "never drop a
   binding without a line" is an app convention, not a library guarantee. A
   `LegacyImport` that can return a reason would make it one.
2. **No multi-stroke binding** (its PROJECT.md decision 4). AnimeEffects has shipped a
   two-key chord since the format existed, and the widget dialog taught it: a bare key
   after a fresh chord became its sub-key. A2 keeps that half in the application
   (`KeyCommandDelivery::completeSequence` runs the command by id, and the entry is
   published as explicitly unbound so its first key falls through). **A4 settles the
   editor's half**: the form no longer creates sequences (one combination per binding is
   the model), an existing one is DISPLAYED as itself and preserved by an accept, and
   capturing a chord or pressing Delete replaces/clears it - so the form is now a
   one-way door out of the form. A `Binding` that could hold a second chord (or a
   library `Sequence` type) would let the editor keep teaching it.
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
7. **Chords are platform-neutral, the app is not - and A3 made that user-visible.**
   `ctrl::KeyBinding::text()` prints `Cmnd` on macOS and swaps Ctrl/Meta, while
   `Chord::text()` prints `Ctrl`. Storage is unaffected (the flags are Qt's), which is
   why A2 could ignore it; the menu's shortcut column (A3) is the first surface that
   PRINTS a library chord, so on macOS it will read "Ctrl+S" where the platform writes
   "⌘S". `Chord::display()`/`nativeText()` would fix it in one place; until then this is
   a known macOS defect of the menu column, not of the bindings.
8. **Two id spaces were an app problem the library could not see, and A3 closed it
   app-side.** The key table's `SaveProject` and the menu's `saveProject` were one verb
   with two names; A1 published the join as a tag and A3 made both name the catalogue
   id. Nothing in the library could have detected the drift (a `Surfaces` flag says a
   command may appear in a menu bar, not which row it is), so the join stayed app data
   (`gui/MenuCommandTable.h`) with a gate over the QML literals. A palette (A6) can be
   built directly on `Surfaces`/`Category`, because the ids already agree.
11. **`execute()` toggles a checkable command before running it.** The library mirrors a
    QML `Action` (flip `checked`, then run); AnimeEffects' rule is the opposite one - a
    dock's visibility is the dock's, and the menu re-reads it. The app re-pushes the
    truth in the same activation, so the scene never shows the flip, but the adapter has
    to compare against the REGISTRY rather than its own last notification (a
    "same value = no write" shortcut silently lost the correction). An
    `execute(id, Activation::Run)` (no toggle) or an app-owned `checked` would be the
    honest model for both an Action and a window-owned toggle.
12. **The state getter is a `QVariantMap`.** `Registry::info(id)` builds every field plus
    a chord list as strings, so a menu row that wants two booleans must allocate and
    parse. Twenty rows refreshed per state change is fine (it is coalesced), but a typed
    `CommandState state(const QString&) const` would be the natural accessor, and it is
    what made `MenuCommand` keep a two-field cache with a subtle staleness rule.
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

13. **`Chord::isValid()` accepts a key this application can never deliver.** It is "key
    != 0", so a bare `Qt::Key_Shift` (and any media key) is a valid Chord: the editor
    stores it, the row prints it, and nothing ever fires because the app's own key
    vocabulary refuses it on the way in and out. AE filters those before it builds the
    chord (`KeyBindingEditorModel::captureKeyEvent`), which is the right place for an
    app's key vocabulary - but `Chord` has no way to say "this is a modifier", so every
    consumer with a captured key event has to repeat the check. A `Chord::isBindable()`
    (or a key-event constructor) would put it in one place.
14. **A binding edit resets the whole model, and a view loses its place in it.** An
    accepted capture calls `Registry::setChord` -> `bindingsChanged` ->
    `BindingEditorModel::rebuild` -> `beginResetModel`, so every delegate is recreated:
    the row that was being edited loses the keyboard (AE re-focuses it from a
    `lastCapturedId` the scene watches), a scroll position is kept but a selection is
    not. A `dataChanged` for the edited row plus one for its conflict partners would keep
    a 60-row form still; the reset is only necessary because the record bakes the joined
    `chordText`.
15. **The capture-refusal sentences are the library's, and they are not translatable by
    the app.** "Already used by %1" / "Also used by %1" are `tr()` in
    `commandcore::BindingEditorModel`, whose `.ts` this application does not ship, so they
    reach a Japanese or Spanish user in English while the row's own labels translate. The
    same is true of every `announcement()` string. Either command-core ships its catalogs
    or those sentences become data the app supplies (the way `Category::title` and
    `CommandSpec::title` already are).

## What is left after A5

- **A5 is done**: `commandcore::BindingStore` owns persistence under `[commands]`, the
  legacy group is imported once and left for a downgrade, and `syncBindings` is deleted.
  The two-key sequence stays app-side (item 2) and lives in the table.
- **A6 is deliberately not done**: a command palette over `search()` is a feature the
  user has not asked this application for, so this adoption stops at the key path.
