#include <QLocale>
#include <QSettings>
#include "gui/LocaleDecider.h"
#include "gui/LocaleFonts.h"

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

    // Locale font defaults: a CJK interface uses the shipped face for its region
    // (JP/KR/SC); a Latin one keeps Geist and carries the JP face as a fallback, so
    // a Japanese layer name still renders without a system CJK font. The size is
    // per-locale (zh uses a larger face). Both are stored in QSettings so they stay
    // tunable without a shipped file; these are the shipped defaults.
    {
        const QString sizeDefault = (locAbb == QLatin1String("zh")) ? QStringLiteral("10pt") : QStringLiteral("8pt");
        const QString localeGroup = locAbb.isEmpty() ? QStringLiteral("default") : locAbb;
        const QString defaultFamily = locale_fonts::defaultFamilyForLanguage(locAbb);

        QSettings settings;
        // The interface-font setting is the user's explicit choice and wins over
        // the locale group.
        const QString customFamily = settings.value("generalsettings/ui/fontFamily").toString().trimmed();
        QString family;
        {
            settings.beginGroup("locale");
            settings.beginGroup(localeGroup);
            family = settings.value("fontFamily", defaultFamily).toString().trimmed();
            mLocaleParam.fontSize = settings.value("fontSize", sizeDefault).toString();
        }
        if (!customFamily.isEmpty())
            family = customFamily;
        if (family.isEmpty())
            family = defaultFamily;

        mLocaleParam.fontFamily = family;
        mLocaleParam.fallbackFamilies = locale_fonts::fallbackFamiliesFor(family);
    }
}

} // namespace gui
