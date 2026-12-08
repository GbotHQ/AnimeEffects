#ifndef GUI_QML_QMLTHEME_H
#define GUI_QML_QMLTHEME_H

#include <QColor>
#include <QFont>
#include <QObject>
#include <QUrl>

namespace gui {

// Exposes the widget theme palette (theme::Colors) to a Qt Quick scene as
// QML-readable properties (theme.base, theme.text, theme.accent, ...).
//
// The values are read from theme::Colors::current() at get time, so the bridge
// always reflects the active theme when a property is re-read. Each property
// notifies on themeChanged(); call refresh() after a theme change so a long-lived
// (reused) scene re-reads the palette instead of keeping its first-loaded values.
// One instance is set as a QQuickWidget context property named "theme", so QML
// binds declarations like
//   Rectangle { color: theme.recessed }
// without per-control QSS.
class QmlTheme : public QObject {
    Q_OBJECT
public:
    explicit QmlTheme(QObject* aParent = nullptr);

    // The one desktop timing, also mirrored into QStyleHints at startup so widget
    // tooltips (QToolTip) and the QML AeToolTip agree. Milliseconds.
    static constexpr int kToolTipDelayMs = 500;
    static constexpr int kToolTipTimeoutMs = 10000;

    // Re-emit themeChanged() so every bound property is re-read from the current
    // theme. Call on each open of a reused scene (and after a theme switch).
    void refresh();

    // ---- typography -------------------------------------------------------
    //
    // ONE base and a modular scale. The base is the application font, which Main
    // sets to the locale font (8pt Geist by default) before any window exists;
    // the dock's `uiFont` and this base are then the same font. Every QML surface
    // takes its text from these roles instead of literals:
    //
    //   caption 0.875x  metadata, section labels, logs
    //   label   1.0x    field labels (medium weight)
    //   body    1.0x    fields, rows, sentences
    //   section 1.25x   card/section titles, confirm questions
    //   title   1.5x    page and result titles
    //
    // Sizes follow the base's unit: a point-sized locale font scales in points,
    // a pixel-sized one in pixels. Weights are roles, not an afterthought.
    void setBaseFont(const QFont& aFont);
    QFont baseFont() const { return mBaseFont; }
    QFont fontBody() const;
    QFont fontLabel() const;
    QFont fontCaption() const;
    // A dock section heading is the base size at DemiBold; a card/section title
    // is a step up. Overline is the uppercase, letter-spaced label ("MOST USED").
    QFont fontHeading() const;
    QFont fontSection() const;
    QFont fontTitle() const;
    // The pixel size a role font is DRAWN at. The roles inherit the locale
    // font's unit - points for "8pt", pixels for "14px" - and a QFont reports
    // -1 for the unit it does not carry, so a consumer whose own size
    // vocabulary is pixels (Anie.UI's type tokens) cannot read one off a role
    // directly. Qt resolves it against the screen it will draw on; that is the
    // number this returns, never a 96 dpi assumption.
    Q_INVOKABLE int pixelSizeOf(const QFont& aFont) const;
    QFont fontOverline() const;
    Q_PROPERTY(QFont fontBody READ fontBody NOTIFY fontChanged)
    Q_PROPERTY(QFont fontLabel READ fontLabel NOTIFY fontChanged)
    Q_PROPERTY(QFont fontCaption READ fontCaption NOTIFY fontChanged)
    Q_PROPERTY(QFont fontHeading READ fontHeading NOTIFY fontChanged)
    Q_PROPERTY(QFont fontSection READ fontSection NOTIFY fontChanged)
    Q_PROPERTY(QFont fontOverline READ fontOverline NOTIFY fontChanged)
    Q_PROPERTY(QFont fontTitle READ fontTitle NOTIFY fontChanged)
    // A wrapped paragraph's line spacing, as a multiple of the font size. Text
    // that wraps sets `lineHeight: theme.lineHeight` instead of leaving Qt's
    // tighter default.
    Q_PROPERTY(qreal lineHeight READ lineHeight CONSTANT)

    Q_PROPERTY(QColor base READ base NOTIFY themeChanged)
    Q_PROPERTY(QColor raised READ raised NOTIFY themeChanged)
    Q_PROPERTY(QColor raisedHover READ raisedHover NOTIFY themeChanged)
    Q_PROPERTY(QColor recessed READ recessed NOTIFY themeChanged)
    Q_PROPERTY(QColor active READ active NOTIFY themeChanged)
    Q_PROPERTY(QColor activeHover READ activeHover NOTIFY themeChanged)
    Q_PROPERTY(QColor hairline READ hairline NOTIFY themeChanged)
    // One step up from the hairline: the seam's hover ink (DockSash.qml), the
    // same token the widget dock's DockSash painted.
    Q_PROPERTY(QColor hairlineHover READ hairlineHover NOTIFY themeChanged)
    Q_PROPERTY(QColor outline READ outline NOTIFY themeChanged)
    Q_PROPERTY(QColor focus READ focus NOTIFY themeChanged)
    Q_PROPERTY(QColor hover READ hover NOTIFY themeChanged)
    Q_PROPERTY(QColor text READ text NOTIFY themeChanged)
    Q_PROPERTY(QColor textMuted READ textMuted NOTIFY themeChanged)
    Q_PROPERTY(QColor textMutedDim READ textMutedDim NOTIFY themeChanged)
    Q_PROPERTY(QColor textDisabled READ textDisabled NOTIFY themeChanged)
    Q_PROPERTY(QColor accent READ accent NOTIFY themeChanged)
    Q_PROPERTY(QColor accentBright READ accentBright NOTIFY themeChanged)
    Q_PROPERTY(QColor accentHover READ accentHover NOTIFY themeChanged)
    Q_PROPERTY(QColor accentText READ accentText NOTIFY themeChanged)
    Q_PROPERTY(QColor icon READ icon NOTIFY themeChanged)
    Q_PROPERTY(QColor selection READ selection NOTIFY themeChanged)
    Q_PROPERTY(QColor selectionText READ selectionText NOTIFY themeChanged)
    Q_PROPERTY(QColor floaterBody READ floaterBody NOTIFY themeChanged)
    Q_PROPERTY(QColor floaterEdge READ floaterEdge NOTIFY themeChanged)
    // Semantic colors. Deliberately NOT accent tokens: the accent is the user's
    // chosen hue (it can be green), and an error has to read as an error whatever
    // that hue is. They are tokens in theme::Colors now (red/amber rows at their
    // own theme column), not literals here, so the command log's warning badge
    // and these properties cannot disagree.
    Q_PROPERTY(QColor danger READ danger NOTIFY themeChanged)
    // The MATTE's own hue, from the same key-type table the timeline inks its keys
    // with: a mask key dot in the panel's text colour read as "no state" beside every
    // other channel's hue.
    Q_PROPERTY(QColor maskKey READ maskKey NOTIFY themeChanged)
    Q_PROPERTY(QColor warning READ warning NOTIFY themeChanged)
    Q_PROPERTY(QUrl closeIcon READ closeIcon NOTIFY themeChanged)
    // The ONE tooltip timing. AeToolTip and every QML ToolTip call site read
    // these instead of repeating 500/10000, and the mesh-spacing hover preview
    // uses the same delay as the tooltip it shares a row with.
    Q_PROPERTY(int toolTipDelay READ toolTipDelay CONSTANT)
    Q_PROPERTY(int toolTipTimeout READ toolTipTimeout CONSTANT)
    // The Tools dock's one field height. A combo, a number field and a slider's
    // value field all share it, so the combo cannot fall back to its 28px dialog
    // height and stand taller than the row beside it.
    Q_PROPERTY(int toolFieldHeight READ toolFieldHeight CONSTANT)
    // A list row in a form/dialog: the field height plus its breathing room.
    Q_PROPERTY(int listRowHeight READ listRowHeight CONSTANT)

    QColor base() const;
    QColor raised() const;
    QColor raisedHover() const;
    QColor recessed() const;
    QColor active() const;
    QColor activeHover() const;
    QColor hairline() const;
    QColor hairlineHover() const;
    QColor outline() const;
    QColor focus() const;
    QColor hover() const;
    QColor text() const;
    QColor textMuted() const;
    QColor textMutedDim() const;
    QColor textDisabled() const;
    QColor accent() const;
    QColor accentBright() const;
    QColor accentHover() const;
    QColor accentText() const;
    QColor icon() const;
    QColor selection() const;
    QColor selectionText() const;
    QColor floaterBody() const;
    QColor floaterEdge() const;
    QColor danger() const;
    QColor maskKey() const;
    QColor warning() const;
    // The conventional desktop tooltip delay/timeout (see AeToolTip's timing
    // note). CONSTANT: a theme refresh must not restart a revealed tooltip.
    int toolTipDelay() const { return kToolTipDelayMs; }
    int toolTipTimeout() const { return kToolTipTimeoutMs; }
    int toolFieldHeight() const { return 24; }
    int listRowHeight() const { return 28; }
    qreal lineHeight() const { return 1.25; }

    // The tinted phosphor x close glyph (theme::iconDir()/x.svg), for a
    // popover close button in QML.
    QUrl closeIcon() const;

    // Any tinted glyph by icon name, as a file URL the QML Image can load.
    //
    // tintIcons() flattens the source tree (root glyphs + the ph/ phosphor
    // imports) into one directory, each file already carrying the active theme's
    // colour, so a name is all a scene needs ("trash", "caret-right",
    // "arrow-clockwise"). The tint is part of the generated file, which is why
    // QML must not tint the Image itself: a ColorOverlay would fight the
    // multi-colour message glyphs the same directory also holds.
    //
    // THE URL CARRIES THE TINT GENERATION. tintIcons() rewrites the files IN PLACE on
    // appearance change, and a QQuickImage is cached by URL: re-assigning the same
    // source is a documented no-op, so a dock full of glyphs would keep the previous
    // theme's ink until the window was rebuilt. The query is dropped when the file is
    // opened (QUrl::toLocalFile) and kept as the cache key, which is what makes a
    // refresh re-load.
    Q_INVOKABLE QUrl iconUrl(const QString& aName) const;
    // Bumped by refresh(), so every generated-icon URL changes when the tint does.
    Q_PROPERTY(int iconRevision READ iconRevision NOTIFY themeChanged)
    int iconRevision() const { return mIconRevision; }

signals:
    void themeChanged();
    void fontChanged();

private:
    int mIconRevision = 0;
    QFont mBaseFont;
};

} // namespace gui

#endif // GUI_QML_QMLTHEME_H
