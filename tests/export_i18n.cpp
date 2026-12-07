// The English numerus catalog, as the application loads it.
//
// Qt's numerus sources are written for translators ("%n frame(s)"), so with no
// catalog the user sees the developer shorthand: "1 frame(s)". The English
// catalog is the source language's plural table, and the application loads it
// for English and as the fallback for a system language with no catalog (see
// LocaleDecider). This gate reads the embedded :/i18n file the app reads and
// asserts the singular/plural selection, so an empty or stale en table cannot
// reach a user again.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/export_i18n
#include <QCoreApplication>
#include <QTextStream>
#include <QTranslator>

static int failures = 0;

static void check(bool aOk, const QString& aWhat) {
    QTextStream(stdout) << (aOk ? "PASS  " : "FAIL  ") << aWhat << "\n";
    if (!aOk) ++failures;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTranslator en;
    check(en.load(QStringLiteral("translation_en"), QStringLiteral(":/i18n")),
          QStringLiteral("the embedded English catalog loads from :/i18n"));
    if (en.isEmpty()) {
        QTextStream(stdout) << "FAIL export_i18n (no catalog)\n";
        return 1;
    }
    QCoreApplication::installTranslator(&en);

    const auto tr = [](const char* aContext, const char* aSource, int aN) {
        return QCoreApplication::translate(aContext, aSource, nullptr, aN);
    };
    check(tr("gui::ExportSummary", "%n frame(s)", 1) == QStringLiteral("1 frame"),
          QStringLiteral("a single frame is '1 frame' (%1)")
              .arg(tr("gui::ExportSummary", "%n frame(s)", 1)));
    check(tr("gui::ExportSummary", "%n frame(s)", 2) == QStringLiteral("2 frames"),
          QStringLiteral("two frames are '2 frames' (%1)")
              .arg(tr("gui::ExportSummary", "%n frame(s)", 2)));
    check(tr("gui::ExportJobController", "Exported %n file(s) (%1)", 1)
              == QStringLiteral("Exported %n file (%1)").replace(QStringLiteral("%n"),
                                                                  QStringLiteral("1")),
          QStringLiteral("the exported-file count has a singular form"));
    check(tr("gui::ExportJobController", "Exported %n file(s) (%1)", 3)
              == QStringLiteral("Exported %n files (%1)").replace(QStringLiteral("%n"),
                                                                   QStringLiteral("3")),
          QStringLiteral("and a plural one"));
    check(tr("gui::ExportSummary", "Fitted in %n attempt(s).", 3)
              == QStringLiteral("Fitted in 3 attempts."),
          QStringLiteral("the fit attempts have a plural form"));

    QTextStream(stdout) << (failures == 0 ? "PASS" : "FAIL") << " export_i18n (" << failures
                        << " failures)\n";
    return failures == 0 ? 0 : 1;
}
