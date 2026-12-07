#include <QLocale>
#include <QSettings>
#include "gui/LocaleDecider.h"

namespace gui {

LocaleDecider::LocaleDecider(): mLocaleParam(), mTranslator(), mHasTranslator() {
    QString locAbb;

    {
        QSettings settings;
        auto langVar = settings.value("generalsettings/language");
        auto language = langVar.isValid() ? langVar.toString() : QString();

        if (language == QLatin1String("English")) {
            // Load the English catalog even though English is the source language:
            // it is where Qt's NUMERUS forms live ("%n key(s)" -> "1 key"/"2 keys",
            // "%n channel(s)" -> "1 channel"/"3 channels"). Without it the source
            // string's developer shorthand is what the user sees.
            locAbb = QStringLiteral("en");
        } else if (language == QLatin1String("Japanese")) {
            locAbb = QStringLiteral("ja");
        } else if (language == QLatin1String("Chinese")) {
            locAbb = QStringLiteral("zh");
        }
        else if (language == QLatin1String("Spanish")) {
            locAbb = QStringLiteral("es");
        }
        else if (language == QLatin1String("Russian")) {
            locAbb = QStringLiteral("ru");
        }
        else if (language == QLatin1String("Korean")) {
            locAbb = QStringLiteral("ko");
        }
        else {
            auto language = QLocale::system().language();
            if (language == QLocale::English) {
                locAbb = QStringLiteral("en");
            }
            if (language == QLocale::Japanese) {
                locAbb = QStringLiteral("ja");
            }
            if (language == QLocale::Chinese) {
                locAbb = QStringLiteral("zh");
            }
            if (language == QLocale::Spanish) {
                locAbb = QStringLiteral("es");
            }
            if (language == QLocale::Russian) {
                locAbb = QStringLiteral("ru");
            }
            if (language == QLocale::Korean) {
                locAbb = QStringLiteral("ko");
            }
        }
    }

    // The source language is English, so English is also the FALLBACK for a
    // system language with no catalog (this machine's Czech, for one). Without
    // this, no translator is loaded and every numerus source prints its
    // developer shorthand literally: "1 frame(s)", "1 key(s)". The en catalog
    // exists only for those plural forms; everything else falls back to the
    // source string, which is already English.
    if (locAbb.isEmpty()) locAbb = QStringLiteral("en");

    if (!locAbb.isEmpty()) {
        if (mTranslator.load(QStringLiteral("translation_") + locAbb, QStringLiteral(":/i18n"))) {
            mHasTranslator = true;
        }
    }

    // Locale font defaults: the bundled Geist family everywhere; the size is
    // per-locale (zh uses a larger face for CJK). Stored in QSettings so they
    // are tunable without a shipped file; these are the shipped defaults.
    {
        const QString sizeDefault = (locAbb == QLatin1String("zh")) ? QStringLiteral("10pt") : QStringLiteral("8pt");
        QSettings settings;
        settings.beginGroup("locale");
        settings.beginGroup(locAbb.isEmpty() ? QStringLiteral("default") : locAbb);
        mLocaleParam.fontFamily = settings.value("fontFamily", QStringLiteral("Geist")).toString();
        mLocaleParam.fontSize = settings.value("fontSize", sizeDefault).toString();
    }
}

} // namespace gui
