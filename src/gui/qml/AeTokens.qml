// Anie.UI's token interface, supplied from AnimeEffects' own ink.
//
// The shared kit's controls take every length, type role and colour from an
// injected token table and own no theme of their own; this file is this
// application's side of it (`Anie.Tokens`, the same shape as Mica's and
// Sunder's tables). A control writes `tokens: <one of these>`, so nothing is
// threaded through panels and dialogs.
//
// WHY A COMPONENT AND NOT A SINGLETON. The tests and the GUI probes load this
// module's QML FROM THE SOURCE DIRECTORY (AE_QML_DIR), and a `pragma Singleton`
// is only a singleton when a qmldir declares it - a directory import has no
// qmldir, so `AeTokens` would be null there while the application's module
// import resolved it. One instance per control costs one map of 31 values and is
// the same table either way; the application is one scene per dock, so the
// difference is invisible.
//
// THE VALUES ARE READ, NOT RESTATED. `theme` is gui::QmlTheme, the context
// property every Qt Quick host in this application sets, and every number below
// comes out of it; a change in the palette reaches every kit control through
// QmlTheme::refresh(). Each host has its own QQmlEngine, so each engine creates
// its own instance of this singleton - bound to that engine's own `theme`.
//
// THE MAPPING, and where it is not 1:1:
//
//   * AnimeEffects has no user interface scale of its own (Qt's device pixel
//     ratio scales the scene), so `uiScale` stays 1 and the lengths below are
//     the app's pixels.
//   * The kit's type roles are PIXEL sizes while this app's `QFont`s carry
//     the locale's unit (8pt by default, `14px` if the locale says so).
//     `theme.pixelSizeOf(<role>)` is QmlTheme's resolution of the size Qt will
//     actually draw at this screen's DPI, so a point-sized build renders the
//     same size through a kit control as through this app's own Text. A role
//     font in points resolves to a WHOLE pixel size (the kit's vocabulary is
//     QFont::pixelSize), so a fractional point size can round by under 1 px.
//   * `fontFamilyMono` is this app's UI face: its numeric fields have never had
//     a monospace one.
//   * `fontWeightStrong` is this app's LABEL weight (Medium), not its heading
//     weight (DemiBold): typography roles here are body 400, label 500, heading
//     600, and the kit's vocabulary has two weights. The call sites that use
//     `Label` with `strong: true` are the field labels and the SectionLabel group
//     headers, so those render at Medium; ToolHeading's own section title still
//     uses `theme.fontHeading` (DemiBold) because it is the dock's block heading,
//     not a group header.
//   * `colorSurfaceRaised` (the chosen segment of a segmented control) is
//     `accent`: this app's settings tabs and theme row have always drawn the
//     active choice as an accent pill (AeButton's `primary` kind), so the token
//     carries the ink the call sites already had. The kit's own default is a
//     neutral raised fill; the token is the app's value, not the kit's rule.
//   * `colorBorder` is `outline`, the palette's "input/button borders" role,
//     because the kit's checkbox frame and segmented track read it. The numeric
//     field's own box keeps its borderless rest state in AeFieldBox (its own
//     skin), so this does not give every field an outline.
//   * `colorAccent`/`colorAccentText` are the checked box's fill and its ink.
//     The ink is `text`, not `accentText`: this app's own check box measured
//     `accentText` at 1.35:1 on the light theme's pale accent and ticked with
//     `text` instead (AeButton records the same measurement), and the kit's tick
//     needs the contrast this app already ships.
import QtQuick
import Anie.UI as Anie

Anie.Tokens {
    id: root

    uiScale: 1

    // A scene whose host does not set `theme` (a one-off harness) gets the empty
    // table, which the kit reports once - loud, and never a house style.
    readonly property var palette: (typeof theme !== "undefined" && theme !== null) ? theme : null

    values: root.palette ? root.buildValues(root.palette) : ({})

    // One function so the binding records every palette property it reads: a
    // `values: ({ ... })` literal would be the same thing spelled twice.
    function buildValues(p) {
        return ({
            // ---- lengths ------------------------------------------------
            "space1": 2,             // the optical inset inside a field's box
            "space2": 4,
            "space4": 8,             // a value's inset inside its box
            "rowHeight": p.toolFieldHeight, // 24: the dock's one field height
            "valueWidth": 72,        // the numeric field's own width
            "radiusControl": 4,
            "borderWidth": 1,
            "segmentMinWidth": 58,   // matches Mica's measured two-row floor
            "checkBoxSize": 16,      // the app's checkbox box
            "checkBoxRadius": 3,

            // ---- type ---------------------------------------------------
            "fontFamilyUi": p.fontBody.family,
            "fontFamilyMono": p.fontBody.family,
            "fontSizeDisplay": p.pixelSizeOf(p.fontTitle),
            "fontSizeTitle": p.pixelSizeOf(p.fontSection),
            "fontSizeBody": p.pixelSizeOf(p.fontBody),
            "fontSizeCaption": p.pixelSizeOf(p.fontCaption),
            "fontSizeMono": p.pixelSizeOf(p.fontBody),
            // QFont::weight() is 0 for a font that carries no explicit weight, and
            // QFont::setWeight refuses 0 ("Weight must be between 1 and 1000"):
            // QFont's own default is Normal, which is what the role means.
            "fontWeightRegular": p.fontBody.weight > 0 ? p.fontBody.weight : 400,
            "fontWeightStrong": p.fontLabel.weight,

            // ---- ink ----------------------------------------------------
            "colorText": p.text,
            "colorTextSecondary": p.textMuted,
            "colorTextTertiary": p.textMutedDim,
            "colorTextDisabled": p.textDisabled,
            "colorSurface": p.raised,
            "colorSurfaceRaised": p.accent, // the chosen segment's accent pill
            "colorSurfaceHover": p.raisedHover,
            "colorBorder": p.outline,     // input/button borders (the kit's frame)
            "colorAccent": p.accent,
            "colorAccentText": p.text,    // the tick's contrast ink, see above
            "colorBorderHover": p.hover,
            "colorFocus": p.focus,
            "colorError": p.danger,
            "colorSelection": p.selection
        })
    }
}
