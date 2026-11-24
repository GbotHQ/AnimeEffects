# Typography — the design system

This is the one type system for the Qt Quick surfaces. It exists because the app
had two: the docks drew the locale font (8pt Geist by default), while the export
dialog and the other forms used 10/11/12/13/14/15/16px literals and the platform's
9pt default family. The dialog's File field was 12px beside a property tree at
8pt, with the same family and the same Qt Quick text renderer — same
antialiasing, different type.

## The base

**One base font for the process and for QML.** `Main.cpp` sets
`QApplication::setFont(qmlUiFont(locale))` after `LocaleDecider`. `qmlUiFont`
reads the locale family and size (Geist 8pt by default, or the user's stored
choice); the application font, QML's `Qt.application.font`, the dock's `uiFont`
and `theme.fontBody` are therefore the same font. `QmlTheme` initialises its base
from `QApplication::font()`; a host that wants another base can call
`QmlTheme::setBaseFont`.

The base is resolved at startup. A font preference change is a restart-level
change (the settings row says so), not a live re-layout.

## The scale

Roles, not sizes at call sites. The multipliers are applied in the base's own
unit: a point-sized base scales in points, a pixel-sized base in pixels.

| token | factor | weight | at 8pt / 96dpi | use |
| --- | --- | --- | --- | --- |
| `theme.fontCaption` | 0.875 | Normal | 7pt / 9.3px | metadata, paths, ETA, log, secondary lines |
| `theme.fontBody` | 1.0 | Normal | 8pt / 10.7px | fields, rows, sentences, buttons |
| `theme.fontLabel` | 1.0 | Medium | 8pt / 10.7px | field labels (`AeFieldLabel`) |
| `theme.fontHeading` | 1.0 | DemiBold | 8pt / 10.7px | group headings, tree document row, emphasised row labels |
| `theme.fontSection` | 1.25 | DemiBold | 10pt / 13.3px | card/section titles, the destination row, confirm title |
| `theme.fontTitle` | 1.5 | DemiBold | 12pt / 16px | page titles, progress stage, result status |
| `theme.fontOverline` | 0.875 | DemiBold, letter-spaced 0.8px | 7pt / 9.3px | uppercase section labels ("MOST USED") |

Wrapped paragraphs set `lineHeight: theme.lineHeight` (1.25). The QML `Text`
line height is proportional; the token is the one paragraph rhythm.

## What the components do

The shared controls take their font from the tokens, not from a literal:

- `AeTextField`, `AeComboBox`, `AeButton`, `AeCheckBox`, `ScrubSpinBox` →
  `theme.fontBody`; `AeNumberField`'s Auto word → `theme.fontBody`.
- `AeFieldLabel` → `theme.fontLabel`.
- `AeSectionHeader` → `theme.fontOverline`.
- `AeDisclosure`, `AeToolTip` → body/caption as their role.

No QML file contains `font.pixelSize`, `font.family` or `font.pointSize` any
more. A QML surface that needs a different emphasis uses a different **role**,
not a different size on the same role. `uiFont` still exists in the C++ hosts as
the dock's font, but QML no longer reads it; the tokens are the only source.

**Never assign `font:` and a `font.*` subproperty on the same Text.** QML refuses
it ("Property has already been assigned a value") and the scene does not load.
The tokens carry weight and letter spacing, so the sub-property is not needed.

## Density

The same type scale is used at the app's two densities:

- dialogs: field/control height `theme.toolFieldHeight` = 24; buttons 28;
- docks: tool fields 24; list rows `theme.listRowHeight` = 28; exports panel
  card rows 52.

A field is 24px tall at every density; a dialog is not a 12px-text form any more.
The property tree's rows and the export's fields now share the font **and** the
24px field height, so the two surfaces read as one product.

## Selection and states

The type system does not own colour, but the states that sit on top of it are
part of the same grammar:

- A selected list row is a **6% accent wash plus a 2px accent rail**, exactly
  `TreeRow.rowBackground`'s treatment. The 40% `theme.selection` fill belongs to
  text selection and the playhead, not to a row.
- Hover is the raised/hover token; focus is the focus ring; disabled text is
  `theme.textDisabled`.

## Form grammar

- Every form row is a `(AeFieldLabel, field)` pair in **one GridLayout**. The
  label carries the 104px floor and is top-aligned; a field never computes its
  own position. The base export rows, Advanced rows and Project Settings follow
  the same rule; the Advanced content is not indented away from the base column.
- A group heading is `fontHeading` (a Text with `Accessible.role: Heading`), not
  an `AeFieldLabel`; the Frames range group is one.
- Choices (Format, Codec, "If the file exists", Size, Quality) fill the field
  column; numeric fields keep a measured maximum width. A form's fields line up
  with the summary box below them.

## Antialiasing

There is no `renderType` override anywhere in the app. The property tree, the
export dialog and the panels are all Qt Quick scenes and use Qt Quick's default
text rendering (the native font engine), at the same family and — after this
system — the same size. That is what makes the glyphs match: same font, same
size, same renderer. At 8pt the property tree and the export's File field are the
same family, size and weight in the same renderer.

## Gates

- `tests/form_layout` sets a known base font on `QmlTheme` and asserts that the
  File field, the summary, a field label and a button resolve to
  `theme.fontBody`/`fontLabel` — not to a literal.
- The QML tree has no `font.pixelSize`/`font.family`/`font.pointSize` (a grep is
  part of the design review, not the suite; the scene gate is the behavioural
  one).
- `scripts/gui/probe_export_surface` and `probe_overwrite` take the screenshots
  referenced by the UI audit; they are the visual gate.

## Punctuation

The system uses punctuation the content needs: a colon for an identity
(`Telegram: cat.mp4`), commas in a fact list, labels for a facts block. Decorative
middots and em dashes are not part of it; no professional export window documents
a middot/em-dash summary (Adobe uses a labeled Summary block, Resolve and
HandBrake labeled fields). The last middot in the QML belonged to `AeFactRow`,
an unused component left over from the legacy facts wall; the component is
deleted with it.

## The composition boundary this system does not fix

The export window is a **660x720 card** by default (a 708x768 window: the card
plus a 24px shadow margin). The destination page uses the height; the settings
page's lower half is now filled by the output preview, and the progress page
keeps the middle sample as a poster. A per-page height (destination 720,
settings 520, progress 440, result 500) was built and measured; its page-change
requests were not reliable in the live probe and it was reverted. The result
page is still airy inside the full card. That is a window composition issue, not
a type-scale one; the correct fix is a deterministic per-page height in the
shell.
