// The Properties panel's multi-edit QML contract: the real PropertiesPanel.qml
// over the real InspectorViewModel with two mixed targets. Asserts explicit
// mixed states (number dash/mixed flag + accessible description, tri-state
// checkbox, "Mixed" combo, mixed filter card/summary, mixed mask presence and
// disabled multi Paint), visible scope notes and selection summary, content
// NOT hidden by multi-selection, no QML TypeError/ReferenceError during load or
// updates, and single-target regression.
//
// harness: Qt Test (QTEST_MAIN with a QQuickWindow on offscreen; asserts QML
// properties/accessibility, not painted pixels: no GL contract).
#include <QApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickImageProvider>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QUrl>
#include <memory>

#include "core/Animator.h"
#include "core/FilterMask.h"
#include "core/FolderNode.h"
#include "core/HSVStateKey.h"
#include "core/MaskKey.h"
#include "core/Project.h"
#include "core/PropertyTrack.h"
#include "core/TimeLine.h"
#include "ctrl/TimeLineUtil.h"
#include "gui/ViaPoint.h"
#include "gui/qml/InspectorViewModel.h"
#include "gui/qml/InspectorRowModel.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"
#include "XCAssert.h"
#include "XCReport.h"
#include "gui/AudioPlaybackWidget.h"

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace gui {
img::ResourceNode* ViaPoint::requireOneResource() { return nullptr; }
}

namespace {
class TestAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return mFrame; }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
    void setFrame(int aFrame) { mFrame = core::Frame(aFrame); }
private:
    core::Frame mFrame;
};

class TransparentProvider: public QQuickImageProvider {
public:
    TransparentProvider(): QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString&, QSize* aSize, const QSize&) override {
        QImage image(1, 1, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        if (aSize)
            *aSize = image.size();
        return image;
    }
};

QStringList gBindingErrors;
QtMessageHandler gPrevHandler = nullptr;
void captureHandler(QtMsgType aType, const QMessageLogContext& aCtx, const QString& aMsg) {
    const bool looksLikeBindingError = aMsg.contains(QStringLiteral("TypeError"))
        || aMsg.contains(QStringLiteral("ReferenceError"))
        || aMsg.contains(QStringLiteral("Unable to assign"))
        || aMsg.contains(QStringLiteral("Cannot read property"))
        || aMsg.contains(QStringLiteral("is not defined"));
    if (looksLikeBindingError)
        gBindingErrors.append(aMsg);
    if (gPrevHandler)
        gPrevHandler(aType, aCtx, aMsg);
}

void collectItems(QQuickItem* aItem, QList<QQuickItem*>& aOut) {
    if (!aItem)
        return;
    aOut.append(aItem);
    for (QQuickItem* child : aItem->childItems())
        collectItems(child, aOut);
}

QQuickItem* findByLabel(QQuickItem* aRoot, const QString& aLabel) {
    QList<QQuickItem*> items;
    collectItems(aRoot, items);
    for (QQuickItem* item : items) {
        if (item->property("label").toString() == aLabel && item->isVisible())
            return item;
    }
    return nullptr;
}

QQuickItem* findByObjectName(QQuickItem* aRoot, const QString& aName) {
    QList<QQuickItem*> items;
    collectItems(aRoot, items);
    for (QQuickItem* item : items) {
        if (item->objectName() == aName)
            return item;
    }
    return nullptr;
}

bool visibleTextContains(QQuickItem* aRoot, const QString& aNeedle) {
    QList<QQuickItem*> items;
    collectItems(aRoot, items);
    for (QQuickItem* item : items) {
        const QString text = item->property("text").toString();
        if (item->isVisible() && text.contains(aNeedle))
            return true;
    }
    return false;
}

QQuickItem* visibleButtonWithText(QQuickItem* aRoot, const QString& aText) {
    QList<QQuickItem*> items;
    collectItems(aRoot, items);
    for (QQuickItem* item : items) {
        if (item->property("text").toString() == aText
            && item->property("enabled").isValid() && item->isVisible())
            return item;
    }
    return nullptr;
}
} // namespace

class TestInspectorMultiEditPanel: public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        gPrevHandler = qInstallMessageHandler(captureHandler);
    }
    void cleanupTestCase() {
        if (gPrevHandler)
            qInstallMessageHandler(gPrevHandler);
    }

    void mixedPanelAndSingleRegression() {
        TestAnimator animator;
        animator.setFrame(10);
        core::Project project(QStringLiteral("panel.anie"), animator, nullptr);
        project.attribute().setFrameRange(util::Range(0, 60));
        project.attribute().setFps(24);
        project.attribute().setImageSize(QSize(256, 256));

        core::FolderNode a(QStringLiteral("A"));
        core::FolderNode b(QStringLiteral("B"));
        a.setDefaultPosture(QVector2D(10.0f, 100.0f));
        a.setDefaultOpacity(0.5f);
        b.setDefaultPosture(QVector2D(20.0f, 200.0f));
        b.setDefaultOpacity(1.0f);
        a.setBlendMode(img::BlendMode_Normal);
        b.setBlendMode(img::BlendMode_Multiply);
        a.setClipped(false);
        b.setClipped(true);
        // Mixed filters: both have HSV with different hues; only A has Blur
        // (different sequences -> canonical order, drag disabled).
        ctrl::TimeLineUtil::addFilter(project, a, core::TimeKeyType_HSV);
        ctrl::TimeLineUtil::addFilter(project, a, core::TimeKeyType_Blur);
        ctrl::TimeLineUtil::addFilter(project, b, core::TimeKeyType_HSV);
        a.timeLine()->setChannelBaseValue(core::TimeKeyType_HSV, 0, 20.0f);
        b.timeLine()->setChannelBaseValue(core::TimeKeyType_HSV, 0, 80.0f);
        ctrl::TimeLineUtil::addMask(project, a);
        project.commandStack().clear();

        gui::InspectorViewModel inspector(nullptr);
        inspector.setProject(&project);
        inspector.setSelection(nullptr, {&a, &b});
        inspector.refresh();
        QVERIFY(inspector.move()->xMixed());
        QVERIFY(inspector.clippedMixed());
        QVERIFY(inspector.blendMixed());
        QVERIFY(inspector.filters()->reorderable() == false);
        QVERIFY(inspector.maskPresenceMixed());

        gui::QmlTheme theme;
        QTemporaryDir iconDir;
        QVERIFY(iconDir.isValid());
        theme::tintIcons(QStringLiteral(AE_ICON_SRC), iconDir.path(), theme::Colors::current());
        theme::setIconDir(iconDir.path());

        QQmlEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("inspector"), &inspector);
        engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        engine.rootContext()->setContextProperty(QStringLiteral("uiFont"), QApplication::font());
        engine.addImageProvider(QStringLiteral("maskthumb"), new TransparentProvider());

        QQmlComponent component(
            &engine, QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/PropertiesPanel.qml"))
        );
        if (component.isError()) {
            for (const QQmlError& e : component.errors())
                QTextStream(stderr) << e.toString() << "\n";
        }
        QCOMPARE(component.status(), QQmlComponent::Ready);
        QScopedPointer<QObject> created(component.create());
        auto* root = qobject_cast<QQuickItem*>(created.data());
        QVERIFY(root != nullptr);

        QQuickWindow window;
        window.resize(360, 760);
        root->setParentItem(window.contentItem());
        root->setWidth(360);
        root->setHeight(760);
        window.show();
        QTRY_VERIFY(window.isVisible());
        QCoreApplication::processEvents();

        // Selection summary + content visible (the old multi-selection hiding
        // notice is gone).
        QQuickItem* summary = findByObjectName(root, QStringLiteral("inspectorSelectionSummary"));
        QVERIFY(summary != nullptr);
        QVERIFY(summary->isVisible());
        QVERIFY(visibleTextContains(root, QStringLiteral("2 layers selected")));

        // Mixed numeric fields: mixed flag, canonical anchor, accessible
        // description names mixed.
        QQuickItem* posX = findByLabel(root, QStringLiteral("Position X"));
        QVERIFY(posX != nullptr);
        QVERIFY(posX->isVisible());
        QVERIFY(posX->property("mixed").toBool());
        QVERIFY(posX->property("accessibleDescription").toString().contains(
            QStringLiteral("Multiple values (mixed)")));
        QCOMPARE(posX->property("value").toDouble(), 0.0); // mixed anchor, not A's 10
        QQuickItem* posY = findByLabel(root, QStringLiteral("Position Y"));
        QVERIFY(posY && posY->property("mixed").toBool());
        QCOMPARE(posY->property("value").toDouble(), 0.0);

        // Tri-state bools: clipped is PartiallyChecked; smooth is a uniform
        // false here (both linear) and still uses the tri-state property.
        QQuickItem* clippedBox = nullptr;
        QList<QQuickItem*> items;
        collectItems(root, items);
        for (QQuickItem* item : items) {
            if (item->property("accessibleName").toString() == QStringLiteral("Clipped")
                && item->property("checkState").isValid()) {
                clippedBox = item;
                break;
            }
        }
        QVERIFY(clippedBox != nullptr);
        QCOMPARE(clippedBox->property("checkState").toInt(), int(Qt::PartiallyChecked));

        // Mixed combo displays "Mixed" and is muted.
        QQuickItem* blendCombo = nullptr;
        for (QQuickItem* item : items) {
            if (item->property("options").isValid()
                && item->property("options").toList().size() == 28) {
                blendCombo = item;
                break;
            }
        }
        QVERIFY(blendCombo != nullptr);
        QVERIFY(blendCombo->property("mixed").toBool());
        QCOMPARE(blendCombo->property("text").toString(), QStringLiteral("Mixed"));
        QCOMPARE(blendCombo->property("index").toInt(), -1);

        // Scope note on the HSV filter card (1 of 2 selected layers) and the
        // canonical shared order note because stacks differ.
        QQuickItem* orderNote = findByObjectName(root, QStringLiteral("filterOrderScopeNote"));
        QVERIFY(orderNote != nullptr);
        QVERIFY(orderNote->isVisible());
        QVERIFY(visibleTextContains(root, QStringLiteral("1 of 2 selected layers has this filter")));
        QVERIFY(visibleTextContains(root, QStringLiteral("Mixed")));
        int cards = 0;
        bool hsvCardMixed = false;
        for (QQuickItem* item : items) {
            const QVariant rowProp = item->property("filterRow");
            if (!rowProp.isValid() || !rowProp.canConvert<QObject*>())
                continue;
            QObject* rowObj = rowProp.value<QObject*>();
            if (!rowObj)
                continue;
            ++cards;
            const QVariant kindProp = rowObj->property("kind");
            if (!kindProp.isValid())
                continue;
            QObject* row = rowObj;
            const QVariantMap mixed = row->property("mixedFields").toMap();
            if (row->property("kind").toString() == QStringLiteral("hsv")) {
                hsvCardMixed = mixed.value(QStringLiteral("hue")).toBool();
                QQuickItem* hueField = findByLabel(item, QStringLiteral("Hue"));
                if (hueField)
                    QVERIFY(hueField->property("mixed").toBool());
            }
            if (row->property("kind").toString() == QStringLiteral("blur")) {
                // The partial-support scope note is visible on the header.
                QVERIFY(visibleTextContains(item, QStringLiteral("1 of 2 selected layers has this filter")));
                QVERIFY(!row->property("paintEnabled").toBool());
                QVERIFY(row->property("paintTooltip").toString().contains(
                    QStringLiteral("multiple"), Qt::CaseInsensitive));
            }
        }
        QVERIFY(cards >= 2);
        QVERIFY(hsvCardMixed);

        // Layer mask card: mixed presence, no single-target thumbnail, multi
        // Paint disabled with an explanatory tooltip/description.
        QQuickItem* maskCard = nullptr;
        for (QQuickItem* item : items) {
            if (item->property("mixedPresence").isValid()
                && item->property("present").isValid()) {
                maskCard = item;
                break;
            }
        }
        QVERIFY(maskCard != nullptr);
        QVERIFY(maskCard->property("present").toBool());
        QVERIFY(maskCard->property("mixedPresence").toBool());
        QVERIFY(!maskCard->property("showThumbnail").toBool());
        QVERIFY(maskCard->property("scopeNote").toString().contains(QStringLiteral("1 of 2")));
        QQuickItem* paint = visibleButtonWithText(maskCard, QStringLiteral("Paint"));
        QVERIFY(paint != nullptr);
        QVERIFY(!paint->property("enabled").toBool());
        QVERIFY(paint->property("tipText").toString().contains(
            QStringLiteral("multiple"), Qt::CaseInsensitive));

        // Mesh preview is single-target only.
        int previewSignals = 0;
        core::ObjectNode* previewNode = nullptr;
        bool previewActive = false;
        auto previewSlot = inspector.onMeshPreviewRequested.connect(
            [&](core::ObjectNode* node, bool active) {
                ++previewSignals;
                previewNode = node;
                previewActive = active;
            }
        );
        inspector.setMeshPreviewActive(true);
        QCOMPARE(previewSignals, 0);
        inspector.onMeshPreviewRequested.disconnect(previewSlot);

        // Switch to one target: summary hides, fields become concrete, filter
        // card collapses to its one support, mask card offers the thumbnail
        // and a live Paint button.
        inspector.setSelection(nullptr, {&a});
        inspector.refresh();
        QCoreApplication::processEvents();
        QTRY_VERIFY(!summary->isVisible());
        posX = findByLabel(root, QStringLiteral("Position X"));
        QVERIFY(posX != nullptr);
        QVERIFY(!posX->property("mixed").toBool());
        QCOMPARE(posX->property("value").toDouble(), 10.0);
        QVERIFY(!visibleTextContains(root, QStringLiteral("1 of 2 selected layers has this filter")));
        clippedBox = nullptr;
        items.clear();
        collectItems(root, items);
        for (QQuickItem* item : items) {
            if (item->property("accessibleName").toString() == QStringLiteral("Clipped")
                && item->property("checkState").isValid()) {
                clippedBox = item;
                break;
            }
        }
        QVERIFY(clippedBox != nullptr);
        QCOMPARE(clippedBox->property("checkState").toInt(), int(Qt::Unchecked));
        QQuickItem* combo = nullptr;
        for (QQuickItem* item : items) {
            if (item->property("options").isValid()
                && item->property("options").toList().size() == 28) {
                combo = item;
                break;
            }
        }
        QVERIFY(combo != nullptr);
        QVERIFY(!combo->property("mixed").toBool());
        QCOMPARE(combo->property("text").toString(), QStringLiteral("Normal"));
        maskCard = nullptr;
        for (QQuickItem* item : items) {
            if (item->property("present").isValid()
                && item->property("showThumbnail").isValid()) {
                maskCard = item;
                break;
            }
        }
        QVERIFY(maskCard != nullptr);
        QVERIFY(maskCard->property("present").toBool());
        QVERIFY(!maskCard->property("mixedPresence").toBool());
        QVERIFY(maskCard->property("showThumbnail").toBool());
        paint = visibleButtonWithText(maskCard, QStringLiteral("Paint"));
        QVERIFY(paint != nullptr);
        QVERIFY(paint->property("enabled").toBool());

        previewSlot = inspector.onMeshPreviewRequested.connect(
            [&](core::ObjectNode* node, bool active) {
                ++previewSignals;
                previewNode = node;
                previewActive = active;
            }
        );
        inspector.setMeshPreviewActive(true);
        QCOMPARE(previewSignals, 1);
        QCOMPARE(previewNode, static_cast<core::ObjectNode*>(&a));
        QVERIFY(previewActive);
        inspector.setMeshPreviewActive(false);
        QCOMPARE(previewSignals, 2);
        QVERIFY(!previewActive);
        inspector.onMeshPreviewRequested.disconnect(previewSlot);

        QCoreApplication::processEvents();
        if (!gBindingErrors.isEmpty())
            QFAIL(qPrintable(gBindingErrors.join(QStringLiteral("\n"))));
    }
};

QTEST_MAIN(TestInspectorMultiEditPanel)
#include "inspector_multi_edit_panel.moc"
