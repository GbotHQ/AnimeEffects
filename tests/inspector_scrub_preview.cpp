// The live-preview WIRING of a scrubbed numeric field: the QML half.
//
// inspector_live_scrub.cpp pins what a live write does to the DOCUMENT. This
// gate pins that the field actually asks for it WHILE the drag moves and commits
// once on release - the reported "position and opacity do not preview live".
// It loads the REAL InspectorNumberField.qml (and therefore the shared kit's
// NumberField) and drives it with real mouse events through QQuickWindow:
//
//   [1] a scrub calls the row's previewValue() MORE THAN ONCE, with the values
//       the pointer passed through - the canvas can follow the drag;
//   [2] the release calls valueEdited() exactly ONCE with the final value - one
//       commit, one undo step (the model's own gate proves the step count);
//   [3] a plain click (press + release, no drag) enters text edit and commits
//       nothing, so merely focusing a field is not an edit;
//   [4] the preview stops at the release: a later pointer move calls nothing.
//
// Headless: offscreen, no GL, no document.
// harness: Qt Test (QTEST_MAIN with a QQuickWindow; the pointer route is under test)
#include <QApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QUrl>

#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {

QPoint windowPoint(QQuickItem* aItem, const QPointF& aLocal) {
    QWindow* window = aItem->window();
    return window->mapFromGlobal(aItem->mapToGlobal(aLocal).toPoint());
}

void drag(QQuickWindow& aWindow, QQuickItem* aField, int aPixels) {
    const QPoint start = windowPoint(aField, QPointF(aField->width() * 0.5, aField->height() * 0.5));
    QTest::mousePress(&aWindow, Qt::LeftButton, Qt::NoModifier, start);
    QCoreApplication::processEvents();
    for (int i = 1; i <= 6; ++i) {
        QTest::mouseMove(&aWindow, start + QPoint(aPixels * i / 6, 0));
        QCoreApplication::processEvents();
    }
    QTest::mouseRelease(&aWindow, Qt::LeftButton, Qt::NoModifier, start + QPoint(aPixels, 0));
    QCoreApplication::processEvents();
}

} // namespace

class TestInspectorScrubPreview: public QObject {
    Q_OBJECT

private slots:
    void scrubWiring() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));

        gui::QmlTheme theme;
        QTemporaryDir iconDir;
        QVERIFY2(iconDir.isValid(), "a scratch dir for the tinted icons");
        theme::tintIcons(QStringLiteral(AE_ICON_SRC), iconDir.path(), theme::Colors::current());
        theme::setIconDir(iconDir.path());

        QTemporaryDir sceneDir;
        QVERIFY2(sceneDir.isValid(), "a scratch dir for the scene");
        const QString scenePath = sceneDir.path() + QStringLiteral("/scene.qml");
        {
            QFile file(scenePath);
            QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Text), "the scene can be written");
            QByteArray qml;
            qml += "import QtQuick\n";
            qml += "import \"file:" AE_QML_DIR "\"\n";
            qml += "Item {\n";
            qml += "    id: scene\n";
            qml += "    width: 320; height: 120\n";
            qml += "    Item {\n";
            qml += "        id: stubRow\n";
            qml += "        objectName: \"stubRow\"\n";
            qml += "        property real fieldValue: 50\n";
            qml += "        property int previewCount: 0\n";
            qml += "        property real firstPreview: -1\n";
            qml += "        property real lastPreview: -1\n";
            qml += "        property int commitCount: 0\n";
            qml += "        property real lastCommit: -1\n";
            qml += "        function channelKeyAction(channel) { return \"\" }\n";
            qml += "        function previewValue(channel, value) {\n";
            qml += "            if (channel !== 0) return\n";
            qml += "            if (previewCount === 0) firstPreview = value\n";
            qml += "            previewCount++\n";
            qml += "            lastPreview = value\n";
            qml += "            fieldValue = value\n";
            qml += "        }\n";
            qml += "        InspectorNumberField {\n";
            qml += "            id: field\n";
            qml += "            objectName: \"field\"\n";
            qml += "            x: 10; y: 10\n";
            qml += "            width: 84; height: 23\n";
            qml += "            row: stubRow\n";
            qml += "            channel: 0\n";
            qml += "            value: stubRow.fieldValue\n";
            qml += "            from: 0; to: 100; step: 1; decimals: 0\n";
            qml += "            label: \"Position X\"\n";
            qml += "            onValueEdited: (value) => {\n";
            qml += "                stubRow.commitCount++\n";
            qml += "                stubRow.lastCommit = value\n";
            qml += "                stubRow.fieldValue = value\n";
            qml += "            }\n";
            qml += "        }\n";
            qml += "    }\n";
            qml += "}\n";
            file.write(qml);
            file.close();
        }

        QQmlEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        QQmlComponent component(&engine, QUrl::fromLocalFile(scenePath));
        if (component.isError()) {
            for (const QQmlError& error : component.errors())
                QTextStream(stderr) << "  " << error.toString() << "\n";
        }
        QVERIFY2(!component.isError(), "the scene's QML loads");

        QQuickWindow window;
        window.resize(320, 120);
        QScopedPointer<QObject> created(component.create());
        auto* root = qobject_cast<QQuickItem*>(created.data());
        QVERIFY2(root != nullptr, "the scene builds");
        root->setParentItem(window.contentItem());
        window.show();
        for (int i = 0; i < 20; ++i) {
            QCoreApplication::processEvents();
            window.update();
        }

        QQuickItem* stub = root->findChild<QQuickItem*>(QStringLiteral("stubRow"));
        QQuickItem* field = root->findChild<QQuickItem*>(QStringLiteral("field"));
        QVERIFY2(stub && field, "the field and its row are reachable");
        for (int i = 0; i < 10; ++i) {
            QCoreApplication::processEvents();
            window.update();
        }

        // [1]+[2] a scrub previews every step and commits ONCE on release.
        {
            const int previewsBefore = stub->property("previewCount").toInt();
            drag(window, field, 24);
            const int previews = stub->property("previewCount").toInt() - previewsBefore;
            const int commits = stub->property("commitCount").toInt();
            const double first = stub->property("firstPreview").toDouble();
            const double last = stub->property("lastPreview").toDouble();
            const double committed = stub->property("lastCommit").toDouble();
            QVERIFY2(previews > 1, "[1] a scrub previews on more than one pointer step");
            QVERIFY2(last > first, "[1] the previewed value follows the drag");
            QVERIFY2(commits == 1, "[2] the release commits exactly once");
            QVERIFY2(qFuzzyCompare(committed, last),
                     "[2] the commit is the last previewed value");
            QVERIFY2(qFuzzyCompare(stub->property("fieldValue").toDouble(), last),
                     "[2] the field and the row end on the same value");
        }

        // [3] a plain click enters editing and commits nothing.
        {
            const int previewsBefore = stub->property("previewCount").toInt();
            const int commitsBefore = stub->property("commitCount").toInt();
            const QPoint point =
                windowPoint(field, QPointF(field->width() * 0.5, field->height() * 0.5));
            QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, point);
            QCoreApplication::processEvents();
            QVERIFY2(stub->property("previewCount").toInt() == previewsBefore,
                     "[3] a click without a drag previews nothing");
            QVERIFY2(stub->property("commitCount").toInt() == commitsBefore,
                     "[3] a click without a drag commits nothing");
            QQuickItem* editor = field->findChild<QQuickItem*>(QStringLiteral("anieNumberFieldEditor"));
            QVERIFY2(editor && editor->property("activeFocus").toBool(),
                     "[3] the click entered text edit (the editor has focus)");
            if (editor)
                editor->setProperty("focus", false);
            QCoreApplication::processEvents();
        }

        // [4] after the release a pointer move calls nothing.
        {
            const int previewsBefore = stub->property("previewCount").toInt();
            const QPoint point =
                windowPoint(field, QPointF(field->width() * 0.5, field->height() * 0.5));
            QTest::mouseMove(&window, point + QPoint(20, 0));
            QCoreApplication::processEvents();
            QVERIFY2(stub->property("previewCount").toInt() == previewsBefore,
                     "[4] a hover after the release previews nothing");
        }
    }
};

QTEST_MAIN(TestInspectorScrubPreview)
#include "inspector_scrub_preview.moc"
