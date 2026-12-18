#include "gui/qml/QmlTheme.h"
#include "gui/theme/Colors.h"
#include "gui/theme/Icons.h"
#include <QApplication>
#include <QColor>
#include <QFontInfo>
#include <QUrl>
#include <QUrlQuery>

#include <cmath>

namespace gui {

namespace {

// One unit-aware scale step. A locale font can be set in points (the default:
// 8pt) or in pixels; multiplying the size in the unit the base actually carries
// is what keeps "title = 1.5x body" true in both.
QFont scaledFont(const QFont& aBase, qreal aFactor, QFont::Weight aWeight) {
    QFont font(aBase);
    if (aBase.pointSizeF() > 0.0) {
        font.setPointSizeF(qMax(1.0, aBase.pointSizeF() * aFactor));
    } else if (aBase.pixelSize() > 0) {
        font.setPixelSize(qMax(1, int(std::lround(aBase.pixelSize() * aFactor))));
    }
    font.setWeight(aWeight);
    return font;
}

} // namespace

namespace {
// QFont::weight() is 0 for a QFont that carries no explicit weight (a platform
// or stylesheet font can be one); QQuickText / QFont::setWeight rejects 0 with a
// warning and rejects it hundreds of times across every Text bound to theme.fontBody.
QFont normalizedFont(const QFont& aFont) {
    if (aFont.weight() > 0 && aFont.weight() <= 1000)
        return aFont;
    QFont font(aFont);
    font.setWeight(QFont::Normal);
    return font;
}
} // namespace

QmlTheme::QmlTheme(QObject* aParent) : QObject(aParent),
                                        mBaseFont(normalizedFont(QApplication::font())) {}

void QmlTheme::setBaseFont(const QFont& aFont) {
    const QFont normalized = normalizedFont(aFont);
    if (mBaseFont == normalized) return;
    mBaseFont = normalized;
    emit fontChanged();
}

QFont QmlTheme::fontBody() const { return mBaseFont; }
QFont QmlTheme::fontLabel() const { return scaledFont(mBaseFont, 1.0, QFont::Medium); }
QFont QmlTheme::fontCaption() const { return scaledFont(mBaseFont, 0.875, QFont::Normal); }
QFont QmlTheme::fontHeading() const { return scaledFont(mBaseFont, 1.0, QFont::DemiBold); }
QFont QmlTheme::fontSection() const { return scaledFont(mBaseFont, 1.25, QFont::DemiBold); }
QFont QmlTheme::fontOverline() const {
    QFont font = scaledFont(mBaseFont, 0.875, QFont::DemiBold);
    font.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
    return font;
}
QFont QmlTheme::fontTitle() const { return scaledFont(mBaseFont, 1.5, QFont::DemiBold); }

void QmlTheme::refresh() {
    // A new generation of tinted icon files: see iconUrl() for why the URL has to say
    // so. The counter is also what a REUSED scene needs - a dialog opened after an
    // appearance change must not keep the glyphs it loaded the first time.
    ++mIconRevision;
    emit themeChanged();
}

QColor QmlTheme::base() const { return theme::Colors::current().base; }
QColor QmlTheme::raised() const { return theme::Colors::current().raised; }
QColor QmlTheme::raisedHover() const { return theme::Colors::current().raisedHover; }
QColor QmlTheme::recessed() const { return theme::Colors::current().recessed; }
QColor QmlTheme::active() const { return theme::Colors::current().active; }
QColor QmlTheme::activeHover() const { return theme::Colors::current().activeHover; }
QColor QmlTheme::hairline() const { return theme::Colors::current().hairline; }
QColor QmlTheme::hairlineHover() const { return theme::Colors::current().hairlineHover; }
QColor QmlTheme::outline() const { return theme::Colors::current().outline; }
QColor QmlTheme::focus() const { return theme::Colors::current().focus; }
QColor QmlTheme::hover() const { return theme::Colors::current().hover; }
QColor QmlTheme::text() const { return theme::Colors::current().text; }
QColor QmlTheme::textMuted() const { return theme::Colors::current().textMuted; }
QColor QmlTheme::textMutedDim() const { return theme::Colors::current().textMutedDim; }
QColor QmlTheme::textDisabled() const { return theme::Colors::current().textDisabled; }
QColor QmlTheme::accent() const { return theme::Colors::current().accent; }
QColor QmlTheme::accentBright() const { return theme::Colors::current().accentBright; }
QColor QmlTheme::accentHover() const { return theme::Colors::current().accentHover; }
QColor QmlTheme::accentText() const { return theme::Colors::current().accentText; }
QColor QmlTheme::icon() const { return theme::Colors::current().icon; }
QColor QmlTheme::selection() const { return theme::Colors::current().selection; }
QColor QmlTheme::selectionText() const { return theme::Colors::current().selectionText; }
QColor QmlTheme::floaterBody() const { return theme::Colors::current().floaterBody; }
QColor QmlTheme::floaterEdge() const { return theme::Colors::current().floaterEdge; }

// The semantic roles are tokens in theme::Colors (its own red/amber rows, never
// the neutral or accent row) so the QML facts rows and the command log's warning
// badge share one ink. They used to be literals right here, which is why a theme
// change could not re-ink them anywhere but QML.
QColor QmlTheme::maskKey() const {
    return theme::keyTypeColor(theme::Colors::current(), core::TimeKeyType_Mask);
}

QColor QmlTheme::danger() const { return theme::Colors::current().danger; }

QColor QmlTheme::warning() const { return theme::Colors::current().warning; }

QUrl QmlTheme::closeIcon() const { return iconUrl(QStringLiteral("x")); }

int QmlTheme::pixelSizeOf(const QFont& aFont) const {
    // A pixel-sized role (the "14px" locale form, or a base font that already
    // carries pixels) is already the drawn size. A point-sized one is resolved
    // by the font engine, which is the only place the screen's DPI is known.
    if (aFont.pixelSize() > 0)
        return aFont.pixelSize();
    if (aFont.pointSizeF() <= 0.0)
        return 1;
    return qMax(1, QFontInfo(aFont).pixelSize());
}

QUrl QmlTheme::iconUrl(const QString& aName) const {
    QUrl url = QUrl::fromLocalFile(theme::iconDir() + QStringLiteral("/") + aName + QStringLiteral(".svg"));
    if (mIconRevision > 0) {
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("v"), QString::number(mIconRevision));
        url.setQuery(query);
    }
    return url;
}


} // namespace gui
