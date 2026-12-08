// QML-module i18n verification.
//
// The Playback settings dialog's qsTr() strings must resolve through the SAME
// QTranslator the app installs on QCoreApplication (Main.cpp installs the
// LocaleDecider catalog that way; QML qsTr() consults the application's
// translators). The dialog strings use an explicit, rename-safe translation
// context via `pragma Translator` in AnimationSettingDialog.qml, so the catalog
// entries can never collide with the C++ context of the sibling widget class
// (gui::AnimationSettingDialog).
//
// This exercises exactly the two things that can silently break, for every one
// of the dialog's four qsTr() strings:
//   A) the catalog holds the string under the production context, and
//   B) a QML qsTr() under that pragma context resolves to the translation at
//      runtime (no English source leaks through).
// It deliberately does not render the whole dialog: that would pull the theme
// machinery (theme::Colors / theme::iconDir via QmlTheme) and the widget shell
// into what is purely a translation test.
//
// The catalog now ships embedded under :/i18n (see the qt_add_resources in the
// test CMake); the build output dir (AE_I18N_QM_DIR) is only a fallback.
//
// harness: Qt Test (QGuiApplication + QQmlEngine). One data row per locale, so a
// failure names the locale; the old argv[1] locale selector is gone because ctest
// never passed it and QTest's own argv belongs to the framework.
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQmlComponent>
#include <QTranslator>
#include <QVariant>
#include <QString>
#include <QByteArray>
#include <QList>
#include <QUrl>
#include <QDir>
#include <QTest>
#include <cstdio>

namespace {
// source string -> per-locale translation; order matches the array below.
const char* kSources[4] = {
    "Playback settings", "Loop playback", "Frame range", "Frames per second"
};
const QString kExpected[5][4] = {
    // es, ja, ko, ru, zh
    { QString::fromUtf8("Ajustes de reproducción"), QString::fromUtf8("Reproducción en bucle"),
      QString::fromUtf8("Rango de fotogramas"), QString::fromUtf8("Fotogramas por segundo") },
    { QString::fromUtf8("再生設定"), QString::fromUtf8("ループ再生"),
      QString::fromUtf8("フレーム範囲"), QString::fromUtf8("フレーム毎秒") },
    { QString::fromUtf8("재생 설정"), QString::fromUtf8("반복 재생"),
      QString::fromUtf8("프레임 범위"), QString::fromUtf8("초당 프레임") },
    { QString::fromUtf8("Настройки воспроизведения"), QString::fromUtf8("Зацикленное воспроизведение"),
      QString::fromUtf8("Диапазон кадров"), QString::fromUtf8("Кадров в секунду") },
    { QString::fromUtf8("播放设置"), QString::fromUtf8("循环播放"),
      QString::fromUtf8("帧范围"), QString::fromUtf8("每秒帧数") },
};

int localeIndex(const QString& loc) {
    if (loc == QLatin1String("es")) return 0;
    if (loc == QLatin1String("ja")) return 1;
    if (loc == QLatin1String("ko")) return 2;
    if (loc == QLatin1String("ru")) return 3;
    if (loc == QLatin1String("zh")) return 4;
    return -1;
}
} // namespace

namespace {

// The per-locale body of the old loop: catalog content (A) and the QML runtime
// (B), against the same translator the application installs.
void verifyLocale(const QString& aLocale, const QString& aDataDir, int aLocaleIndex) {
    // Load & install the same catalog the app installs on QCoreApplication.
    // The production path is embedded under :/i18n (built by
    // release_translations and embedded by the tests' qt_add_resources);
    // fall back to the build output dir so a plain file load still works
    // when the resource isn't linked in.
    QTranslator tr;
    if (!tr.load(QLatin1String("translation_") + aLocale, QLatin1String(":/i18n"))
        && !tr.load(QLatin1String("translation_") + aLocale, aDataDir)) {
        QFAIL(qPrintable(QStringLiteral("cannot load '%1/translation_%2.qm' (cwd=%3)")
                             .arg(aDataDir, aLocale, QDir::currentPath())));
    }
    QVERIFY2(QCoreApplication::installTranslator(&tr),
             "QCoreApplication::installTranslator returned false");

    const char* kContext = "AnimeEffects.Dialogs";

    // A) Catalog content: every string resolves under the module context to a
    // non-identical translation.
    for (int i = 0; i < 4; ++i) {
        const QByteArray src(kSources[i]);
        const QString resolved = QCoreApplication::translate(kContext, src.constData());
        QVERIFY2(resolved == kExpected[aLocaleIndex][i],
                 qPrintable(QStringLiteral("catalog context='%1' source='%2' -> '%3' (expected '%4')")
                                .arg(QLatin1String(kContext), QLatin1String(src.constData()),
                                     resolved, kExpected[aLocaleIndex][i])));
    }

    // B) Runtime: a QML scene with the same pragma + qsTr()s must render the
    // translations (proves the runtime honors the pragma and consults the app's
    // translator). Same pragma + sources as AnimationSettingDialog.qml.
    QQmlEngine engine;
    QQmlComponent comp(&engine);
    QByteArray qml = "pragma Translator: \"AnimeEffects.Dialogs\"\n"
                     "import QtQuick\n"
                     "Item {\n";
    for (int i = 0; i < 4; ++i)
        qml += QStringLiteral("    property string s%1: qsTr(\"%2\")\n")
                   .arg(i).arg(QString::fromLatin1(kSources[i])).toUtf8();
    qml += "}\n";
    comp.setData(qml, QUrl());
    if (comp.isError()) {
        for (const auto& e : comp.errors())
            qWarning("QML error: %s", qPrintable(e.toString()));
        QFAIL("inline QML did not parse");
    }
    QObject* obj = comp.create();
    if (!obj) {
        for (const auto& e : comp.errors())
            qWarning("QML error: %s", qPrintable(e.toString()));
        QFAIL("inline QML did not instantiate");
    }
    for (int i = 0; i < 4; ++i) {
        const QString rendered =
            obj->property(QStringLiteral("s%1").arg(i).toLatin1().constData()).toString();
        QVERIFY2(rendered == kExpected[aLocaleIndex][i],
                 qPrintable(QStringLiteral("runtime qsTr source='%1' -> '%2' (expected '%3')")
                                .arg(QLatin1String(kSources[i]), rendered,
                                     kExpected[aLocaleIndex][i])));
    }
    delete obj;
    // Drop this locale's translator so it cannot shade the next row
    // (QTranslator lookup is most-recent-first).
    QCoreApplication::removeTranslator(&tr);
}

} // namespace

class TestAnimSettingI18n : public QObject {
    Q_OBJECT

private slots:
    void localeDialogStrings_data() {
        QTest::addColumn<QString>("locale");
        for (const char* locale : { "es", "ja", "ko", "ru", "zh" })
            QTest::newRow(locale) << QString::fromLatin1(locale);
    }

    void localeDialogStrings() {
        
        QFETCH(QString, locale);
        const int li = localeIndex(locale);
        QVERIFY2(li >= 0, qPrintable(QStringLiteral("unknown locale '%1'").arg(locale)));

#ifndef AE_I18N_QM_DIR
#define AE_I18N_QM_DIR "assets/locale" // fallback if the build didn't pass one
#endif
        verifyLocale(locale, QLatin1String(AE_I18N_QM_DIR), li);
    }
};

QTEST_MAIN(TestAnimSettingI18n)

#include "anim_setting_i18n.moc"
