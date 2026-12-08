// AeComboBox's popup geometry, offscreen: a short list must not reserve the
// scrollbar lane, a long one must reserve exactly 12px, and the pill lane is flush
// with the popup's inner edge (the old popup padding pushed it 4px further in).
//
// harness: Qt Test (a QApplication and a QQuickWindow), ONE case on purpose: the
// short-list and long-list passes drive one popup instance in order.
#include <QTest>

#include <QApplication>
#include <QFile>
#include <QScopedPointer>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)
QVariantList options(int aCount) {
    QVariantList out;
    for (int i = 0; i < aCount; ++i) {
        QVariantMap map;
        map.insert(QStringLiteral("label"), QStringLiteral("Option %1").arg(i + 1));
        map.insert(QStringLiteral("value"), i);
        out.append(map);
    }
    return out;
}
} // namespace

class TestComboGeometry : public QObject {
    Q_OBJECT

private slots:
    void popupReservesOnlyWhatItNeeds() {

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    gui::QmlTheme theme;
    QTemporaryDir iconDir;
    check(iconDir.isValid(), QStringLiteral("a scratch dir for the tinted icons"));
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), iconDir.path(), theme::Colors::current());
    theme::setIconDir(iconDir.path());

    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    QTemporaryDir sceneDir;
    const QString scenePath = sceneDir.path() + QStringLiteral("/scene.qml");
    {
        QFile f(scenePath);
        check(f.open(QIODevice::WriteOnly | QIODevice::Text), QStringLiteral("the scene file can be written"));
        f.write("import QtQuick\n"
                "import \"file:" AE_QML_DIR "\"\n"
                "Item { width: 400; height: 300\n"
                "  AeComboBox { objectName: \"combo\"; x: 20; y: 20; width: 180; height: 28; options: [] }\n"
                "}\n");
    }
    QQmlComponent component(&engine, QUrl::fromLocalFile(scenePath));
    check(component.status() == QQmlComponent::Ready, QStringLiteral("the combo scene is Ready"));
    if (component.status() != QQmlComponent::Ready) {
        for (const QQmlError& error : component.errors())
            QTextStream(stderr) << "scene error: " << error.toString() << "\n";
        QFAIL("the combo scene is Ready");
    }
    QScopedPointer<QObject> created(component.create());
    auto* root = qobject_cast<QQuickItem*>(created.data());
    check(root != nullptr, QStringLiteral("the combo scene builds"));
    if (!root)
        QFAIL("the combo scene builds");
    QQuickWindow window;
    window.resize(400, 300);
    window.show();
    root->setParentItem(window.contentItem());
    for (int i = 0; i < 4; ++i) {
        QCoreApplication::processEvents();
        window.update();
    }
    auto* combo = root->findChild<QQuickItem*>(QStringLiteral("combo"));
    check(combo != nullptr, QStringLiteral("the combo is addressable"));
    if (!combo)
        QFAIL("the combo is addressable");

    auto openWith = [&](const QVariantList& aOptions) {
        combo->setProperty("options", aOptions);
        if (combo->property("popupOpen").toBool())
            QMetaObject::invokeMethod(combo, "togglePopup");
        QCoreApplication::processEvents();
        check(QMetaObject::invokeMethod(combo, "togglePopup"), QStringLiteral("the popup opens"));
        for (int i = 0; i < 6; ++i) {
            QCoreApplication::processEvents();
            window.update();
        }
    };
    auto close = [&]() {
        if (combo->property("popupOpen").toBool())
            QMetaObject::invokeMethod(combo, "togglePopup");
        for (int i = 0; i < 3; ++i) QCoreApplication::processEvents();
    };

    // ---- short list: no lane reserved -------------------------------------
    openWith(options(3));
    auto* list = combo->findChild<QQuickItem*>(QStringLiteral("aeComboList"));
    auto* content = combo->findChild<QQuickItem*>(QStringLiteral("aeComboPopupContent"));
    auto* bar = combo->findChild<QQuickItem*>(QStringLiteral("aeComboBar"));
    check(list && content && bar, QStringLiteral("the short list, its wrapper and its bar exist"));
    if (list && content && bar) {
        check(!bar->isVisible(), QStringLiteral("a short list shows no scrollbar"));
        check(qAbs(list->width() - (content->width() - 8.0)) < 0.5,
              QStringLiteral("and reserves no lane (list %1 of content %2)")
                  .arg(list->width()).arg(content->width()));
    }
    close();

    // ---- long list: exactly the 12px lane, flush to the popup edge --------
    openWith(options(30));
    list = combo->findChild<QQuickItem*>(QStringLiteral("aeComboList"));
    content = combo->findChild<QQuickItem*>(QStringLiteral("aeComboPopupContent"));
    bar = combo->findChild<QQuickItem*>(QStringLiteral("aeComboBar"));
    check(list && content && bar, QStringLiteral("the long list, its wrapper and its bar exist"));
    if (list && content && bar) {
        check(bar->isVisible(), QStringLiteral("a long list shows its scrollbar"));
        check(qAbs(list->width() - (content->width() - 20.0)) < 0.5,
              QStringLiteral("and reserves exactly the 12px lane (list %1 of content %2)")
                  .arg(list->width()).arg(content->width()));
        check(qAbs(bar->x() - (content->width() - 12.0)) < 0.5,
              QStringLiteral("the lane is flush with the popup edge (x=%1, content=%2)")
                  .arg(bar->x()).arg(content->width()));
        check(qAbs(bar->width() - 12.0) < 0.5, QStringLiteral("the lane is 12px"));
    }
    close();
    }
};

QTEST_MAIN(TestComboGeometry)
#include "combo_geometry.moc"
