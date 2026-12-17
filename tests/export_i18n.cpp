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
// harness: Catch2 (the gate needs only a QCoreApplication), one TEST_CASE per
// numerus contract, so a failure names the contract instead of the binary. The
// translator is installed before Catch runs its cases: every case translates
// through it, which is the state the application has.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/export_i18n
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QString>
#include <QTranslator>

#include <cstdio>
#include <string>

namespace {

std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }

#define check(ok, what)                \
    do {                               \
        INFO(aeCheckMessage(what));    \
        CHECK(static_cast<bool>(ok));  \
    } while (false)

// The one catalog the application installs for English and as the fallback.
QTranslator& englishCatalog() {
    static QTranslator translator;
    return translator;
}

bool gCatalogLoaded = false;

QString translate(const char* aContext, const char* aSource, int aN) {
    return QCoreApplication::translate(aContext, aSource, nullptr, aN);
}

} // namespace

TEST_CASE("the embedded English catalog loads from :/i18n", "[export_i18n]") {
    check(gCatalogLoaded, QStringLiteral("the embedded English catalog loads from :/i18n"));
    check(!englishCatalog().isEmpty(),
          QStringLiteral("the loaded catalog is not empty"));
}

TEST_CASE("a single frame is '1 frame'", "[export_i18n]") {
    check(translate("gui::ExportSummary", "%n frame(s)", 1) == QStringLiteral("1 frame"),
          QStringLiteral("a single frame is '1 frame' (%1)")
              .arg(translate("gui::ExportSummary", "%n frame(s)", 1)));
}

TEST_CASE("two frames are '2 frames'", "[export_i18n]") {
    check(translate("gui::ExportSummary", "%n frame(s)", 2) == QStringLiteral("2 frames"),
          QStringLiteral("two frames are '2 frames' (%1)")
              .arg(translate("gui::ExportSummary", "%n frame(s)", 2)));
}

TEST_CASE("the exported-file count has a singular form", "[export_i18n]") {
    check(translate("gui::ExportJobController", "Exported %n file(s) (%1)", 1)
              == QStringLiteral("Exported %n file (%1)").replace(QStringLiteral("%n"),
                                                                  QStringLiteral("1")),
          QStringLiteral("the exported-file count has a singular form"));
}

TEST_CASE("the exported-file count has a plural form", "[export_i18n]") {
    check(translate("gui::ExportJobController", "Exported %n file(s) (%1)", 3)
              == QStringLiteral("Exported %n files (%1)").replace(QStringLiteral("%n"),
                                                                   QStringLiteral("3")),
          QStringLiteral("the exported-file count has a plural form"));
}

TEST_CASE("the fit attempts have a plural form", "[export_i18n]") {
    check(translate("gui::ExportSummary", "Fitted in %n attempt(s).", 3)
              == QStringLiteral("Fitted in 3 attempts."),
          QStringLiteral("the fit attempts have a plural form"));
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTranslator& en = englishCatalog();
    gCatalogLoaded = en.load(QStringLiteral("translation_en"), QStringLiteral(":/i18n"));
    if (gCatalogLoaded)
        QCoreApplication::installTranslator(&en);
    else
        std::fprintf(stderr, "FAIL export_i18n: the embedded catalog did not load\n");
    return Catch::Session().run(argc, argv);
}
