// The settings page's geometry, offscreen: the base rows fit the window, the
// content scrolls when it does not, and the controls never overlap.
//
// This is the migrated layout gate for the one-window exporter. The old form's
// 1896-line contract was written against a scene with a different information
// architecture (a facts wall, a manual-mode Format/Codec on the base view, a
// footer inside the same Flickable). The contract that survives - the one every
// bug in that file was about - is three geometric facts, and they are what this
// file asserts against the REAL ExportSettingsPage.qml:
//
//   * nothing overflows the page HORIZONTALLY at the minimum window width;
//   * a control is not drawn on top of the row above or below it (the label/field
//     overlap was the first defect the old form had);
//   * when the content is taller than the page it SCROLLS, and the scroll host is
//     the content's owner (so a focused field can be brought into view), rather
//     than the page silently cutting its last rows.
//
// The base/Advanced SPLIT is asserted here too, because it is the same question
// asked by visibility: with a destination chosen and Advanced shut, no Format or
// Codec control is visible; Custom mode shows Format only under Advanced.
//
// harness: Qt Test (custom main: QApplication because a QQuickWindow is
// presented, with XDG_CONFIG_HOME set before it so the presets never reach the
// developer's store). One slot: every section measures one scene that the
// sections mutate in order, so splitting them would make that order a hidden
// contract between independent cases.
#include <QAbstractListModel>
#include <QApplication>
#include <QDir>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <functional>
#include <QTextStream>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include "ctrl/ExportTarget.h"
#include "gui/export/DestinationListModel.h"

#include "gui/export/ExportFormModel.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

// Non-fatal, like the old reporter: the geometric contract reports every
// measurement it can, not only the first.
static void check(bool aOk, const QString& aWhat) {
    QTest::qVerify(aOk, "check", aWhat.toUtf8().constData(), __FILE__, __LINE__);
}

// The preview's contract as the page reads it. A fake, not gui::ExportPreview:
// the strip's LAYOUT is this test's subject, and a real preview would need a GL
// context and a rendered document (media_exporter_e2e gates that half).
class FakePreview : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList frames READ frames CONSTANT)
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool rendering READ rendering CONSTANT)
    Q_PROPERTY(int sampleCount READ sampleCount CONSTANT)
    Q_PROPERTY(qreal aspect READ aspect CONSTANT)
    Q_PROPERTY(QString errorText READ errorText CONSTANT)
public:
    explicit FakePreview(int aCount = 3, QObject* aParent = nullptr) : QObject(aParent) {
        for (int i = 0; i < aCount; ++i) {
            QVariantMap frame;
            frame.insert(QStringLiteral("url"), QString());
            frame.insert(QStringLiteral("caption"), QStringLiteral("Frame %1").arg(i * 10));
            frame.insert(QStringLiteral("frame"), i * 10);
            mFrames << frame;
        }
    }
    QVariantList frames() const { return mFrames; }
    bool available() const { return true; }
    bool rendering() const { return false; }
    int sampleCount() const { return mFrames.size(); }
    qreal aspect() const { return 2.5; }
    QString errorText() const { return QString(); }

private:
    QVariantList mFrames;
};

// The export pages' JOB bindings, as a fake: the per-page height is this test's
// subject, and a real job needs a rendered document and a GL context. The
// property names are the ones the pages read (a missing one is a QML TypeError,
// which the test would show as a load error).
class FakeJob : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running MEMBER mRunning CONSTANT)
    Q_PROPERTY(bool canceling MEMBER mCanceling CONSTANT)
    Q_PROPERTY(QString stageText MEMBER mStageText CONSTANT)
    Q_PROPERTY(int framesDone MEMBER mFramesDone CONSTANT)
    Q_PROPERTY(int framesTotal MEMBER mFramesTotal CONSTANT)
    Q_PROPERTY(double progress MEMBER mProgress CONSTANT)
    Q_PROPERTY(QString frameText MEMBER mFrameText CONSTANT)
    Q_PROPERTY(QString etaText MEMBER mEtaText CONSTANT)
    Q_PROPERTY(QString fitText MEMBER mFitText CONSTANT)
    Q_PROPERTY(int previewRevision MEMBER mPreviewRevision CONSTANT)
    Q_PROPERTY(qreal previewAspect MEMBER mPreviewAspect CONSTANT)
    Q_PROPERTY(QString resultStatus MEMBER mResultStatus CONSTANT)
    Q_PROPERTY(QString resultSummary MEMBER mSummary CONSTANT)
    Q_PROPERTY(QString resultDetail MEMBER mDetail CONSTANT)
    Q_PROPERTY(QString resultError MEMBER mError CONSTANT)
    Q_PROPERTY(QString resultName MEMBER mName CONSTANT)
    Q_PROPERTY(QString resultFolder MEMBER mFolder CONSTANT)
    Q_PROPERTY(QString resultBytesText MEMBER mBytesText CONSTANT)
    Q_PROPERTY(QString resultDurationText MEMBER mDurationText CONSTANT)
    Q_PROPERTY(QString resultCapText MEMBER mCapText CONSTANT)
    Q_PROPERTY(bool resultHasCap MEMBER mHasCap CONSTANT)
    Q_PROPERTY(bool resultOverCap MEMBER mOverCap CONSTANT)
    Q_PROPERTY(QString resultFitText MEMBER mResultFitText CONSTANT)
    Q_PROPERTY(QStringList resultWarnings MEMBER mWarnings CONSTANT)
    Q_PROPERTY(QString resultLog MEMBER mLog CONSTANT)
    Q_PROPERTY(QString resultLogPath MEMBER mLogPath CONSTANT)
    Q_PROPERTY(bool resultHasFile MEMBER mHasFile CONSTANT)
    Q_PROPERTY(bool resultIsSequence MEMBER mIsSequence CONSTANT)
public:
    bool mRunning = false;
    bool mCanceling = false;
    QString mStageText = QStringLiteral("Rendering");
    int mFramesDone = 4;
    int mFramesTotal = 10;
    double mProgress = 0.4;
    QString mFrameText = QStringLiteral("4 of 10");
    QString mEtaText = QStringLiteral("about 2 s remaining");
    QString mFitText;
    int mPreviewRevision = 0;
    qreal mPreviewAspect = 1.0;
    QString mResultStatus = QStringLiteral("ok");
    QString mSummary = QStringLiteral("0.4 s, 10 frames, MP4 video");
    QString mDetail;
    QString mError;
    QString mName = QStringLiteral("cat.mp4");
    QString mFolder = QStringLiteral("/tmp");
    QString mBytesText = QStringLiteral("2.1 MB");
    QString mDurationText = QStringLiteral("0.4 s");
    QString mCapText;
    bool mHasCap = false;
    bool mOverCap = false;
    QString mResultFitText;
    QStringList mWarnings;
    QString mLog;
    QString mLogPath;
    bool mHasFile = true;
    bool mIsSequence = false;
};

// The queue page's model: rows with the real role names, and the count/summary
// the page's height depends on.
class FakeQueue : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY changed)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
public:
    int rowCount(const QModelIndex& aParent = QModelIndex()) const override {
        return aParent.isValid() ? 0 : mRows;
    }
    QVariant data(const QModelIndex& aIndex, int aRole) const override {
        if (!aIndex.isValid()) return QVariant();
        switch (aRole) {
        case Qt::UserRole + 1: return QStringLiteral("cat.mp4 (Video)");
        case Qt::UserRole + 2: return QStringLiteral("done");
        case Qt::UserRole + 3: return QStringLiteral("Done");
        case Qt::UserRole + 4: return QStringLiteral("cat.mp4, 2 KB");
        case Qt::UserRole + 5: return -1.0;
        case Qt::UserRole + 6: return false;
        case Qt::UserRole + 7: return true;
        case Qt::UserRole + 8: return true;
        case Qt::UserRole + 9: return true;
        case Qt::UserRole + 10: return aIndex.row() > 0;
        case Qt::UserRole + 11: return aIndex.row() + 1 < mRows;
        case Qt::UserRole + 12: return aIndex.row();
        default: break;
        }
        return QVariant();
    }
    QHash<int, QByteArray> roleNames() const override {
        return {{Qt::UserRole + 1, "label"}, {Qt::UserRole + 2, "status"},
                {Qt::UserRole + 3, "statusText"}, {Qt::UserRole + 4, "detail"},
                {Qt::UserRole + 5, "progress"}, {Qt::UserRole + 6, "canCancel"},
                {Qt::UserRole + 7, "canRemove"}, {Qt::UserRole + 8, "canRetry"},
                {Qt::UserRole + 9, "canReveal"}, {Qt::UserRole + 10, "canMoveUp"},
                {Qt::UserRole + 11, "canMoveDown"}, {Qt::UserRole + 12, "itemIndex"}};
    }
    QString summary() const {
        return QStringLiteral("%1 finished").arg(mRows);
    }
    void setRows(int aRows) {
        beginResetModel();
        mRows = aRows;
        endResetModel();
        emit changed();
    }
signals:
    void changed();
private:
    int mRows = 0;
};

static QQuickItem* findByName(QQuickItem* aRoot, const QString& aName) {
    if (aRoot->objectName() == aName) return aRoot;
    for (QQuickItem* item : aRoot->findChildren<QQuickItem*>()) {
        // A Component's declaration keeps its template items as QObject
        // children; they are not in a scene and would answer isVisible() as if
        // they were on screen. Only instantiated items have a window.
        if (item->objectName() == aName && item->window()) return item;
    }
    return nullptr;
}

// Every visible LEAF control's right edge is inside the scroll host. The page
// deliberately has no horizontal range (contentWidth == width): a row whose
// preferred width exceeds the viewport must shrink or elide, because a
// horizontal scrollbar over the fields is the defect this form once shipped.
// The old check compared contentWidth to width, which said nothing once the
// page stopped reporting a range.
static void checkControlsFit(QQuickItem* aRoot, QQuickItem* aScroller, const QString& aWhat) {
    const qreal right =
        aScroller->mapToItem(aRoot, QPointF(aScroller->width(), 0)).x();
    int over = 0;
    QString first;
    for (QQuickItem* item : aScroller->findChildren<QQuickItem*>()) {
        if (!item->window() || !item->isVisible()) continue;
        if (item->width() <= 0 || item->height() <= 0) continue;
        // Containers report the row's width by construction; the leaf whose
        // content is wider than its slot is the defect.
        if (!item->childItems().isEmpty()) continue;
        const QPointF p = item->mapToItem(aRoot, QPointF(item->width(), 0));
        if (p.x() > right + 1.0) {
            ++over;
            if (first.isEmpty()) {
                first = QStringLiteral("%1 (%2) right %3 > %4 text '%5' parent %6")
                            .arg(QString::fromLatin1(item->metaObject()->className()))
                            .arg(item->objectName()).arg(p.x()).arg(right)
                            .arg(item->property("text").toString().left(30))
                            .arg(item->parentItem()
                                     ? QString::fromLatin1(
                                           item->parentItem()->metaObject()->className())
                                     : QStringLiteral("-"));
            }
        }
    }
    check(over == 0, QStringLiteral("%1: every visible control ends inside the page "
                                    "(over %2; first %3)")
                         .arg(aWhat).arg(over).arg(first));
}

static gui::ExportFormModel::Init initFor(const QString& aDestination,
                                          const QString& aDirectory) {
    gui::ExportFormModel::Init init;
    init.nativeSize = QSize(1000, 400);
    init.nativeFps = 24;
    init.projectFirstFrame = 0;
    init.projectLastFrame = 59;
    init.playhead = 3;
    init.ranges = {ctrl::FrameRange{0, 5}};
    init.exportableAudioTracks = 0;
    init.projectName = QStringLiteral("probe.anie");
    init.outputDirectory = aDirectory;
    init.outputName = QStringLiteral("probe");
    init.destinationId = aDestination;
    init.qualityIndex = 0;
    return init;
}

class TestFormLayout : public QObject {
    Q_OBJECT

private slots:
    void settingsPageGeometry() {
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QTemporaryDir icons;
    QVERIFY2(icons.isValid(), "a scratch dir for the tinted icons");
    gui::QmlTheme theme;
    // A known base so the token assertions are exact, independent of the test
    // machine's default application font.
    {
        QFont base(QStringLiteral("DejaVu Sans"));
        base.setPointSizeF(10.0);
        theme.setBaseFont(base);
    }
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), icons.path(), theme::Colors::current());
    theme::setIconDir(icons.path());

    QTemporaryDir output;
    check(output.isValid(), QStringLiteral("a real output folder exists"));

    gui::ExportFormModel model(initFor(QStringLiteral("telegram.sticker"), output.path()));

    FakePreview preview;

    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("exportModel"), &model);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("preview"), &preview);

    QQmlComponent component(
        &engine, QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/ExportSettingsPage.qml")));
    if (component.isError()) {
        QTextStream(stderr) << "the settings page does not load:\n";
        for (const QQmlError& error : component.errors())
            QTextStream(stderr) << "  " << error.toString() << "\n";
        QFAIL("the settings page does not load");
        return;
    }
    QObject* created = component.create();
    auto* root = qobject_cast<QQuickItem*>(created);
    if (!root) {
        QTextStream(stderr) << "the settings page's root is not an item\n";
        QFAIL("the settings page's root is not an item");
        return;
    }

    // The MINIMUM window the dialog allows (ExportDialog.cpp's floor).
    QQuickWindow window;
    window.resize(560, 520);
    window.show();
    root->setParentItem(window.contentItem());
    root->setWidth(window.width());
    root->setHeight(window.height());
    QCoreApplication::processEvents();

    QQuickItem* scroller = findByName(root, QStringLiteral("exportFormScroller"));
    QQuickItem* nameField = findByName(root, QStringLiteral("exportNameField"));
    QQuickItem* summary = findByName(root, QStringLiteral("exportSummaryLine"));
    check(scroller != nullptr, QStringLiteral("the page has its scroll host"));
    check(nameField != nullptr, QStringLiteral("the File row's name field is in the scene"));
    check(summary != nullptr, QStringLiteral("the summary line is in the scene"));
    if (!scroller || !nameField || !summary) { QFAIL("the page scene is incomplete"); return; }
    checkControlsFit(root, scroller,
                     QStringLiteral("the page does not overflow at the minimum width"));

    // The base form is one label column LEFT of the field column. The preset
    // error row's hidden Text once left its half of the pair empty, and the
    // GridLayout's flow shifted every following pair: the File/Size/Quality
    // labels sat in the field column at the right (measured in the probe
    // screenshots). A label's right edge must end before its field's left edge.
    {
        QQuickItem* fileLabel = nullptr;
        for (QQuickItem* item : root->findChildren<QQuickItem*>()) {
            if (!QString::fromLatin1(item->metaObject()->className())
                     .contains(QLatin1String("AeFieldLabel"))) {
                continue;
            }
            if (item->property("text").toString() == QStringLiteral("File")) {
                fileLabel = item;
                break;
            }
        }
        check(fileLabel != nullptr, QStringLiteral("the File row's label is in the scene"));
        if (fileLabel && nameField) {
            const qreal labelRight =
                fileLabel->mapToItem(root, QPointF(fileLabel->width(), 0)).x();
            const qreal fieldLeft = nameField->mapToItem(root, QPointF(0, 0)).x();
            check(labelRight <= fieldLeft - 4.0,
                  QStringLiteral("the File label stays left of its field (label right %1, "
                                 "field left %2)")
                      .arg(labelRight).arg(fieldLeft));
        }
    }
    check(summary->property("text").toString() == model.summaryLine(),
          QStringLiteral("the summary states the model's own sentence ('%1')")
              .arg(summary->property("text").toString()));

    // ---- presets: the model and the row --------------------------------------
    // Saving freezes the rows; changing one must report "modified", and the
    // page's own marker must follow the model's property.
    {
        check(model.savePreset(QStringLiteral("Layout probe")),
              QStringLiteral("the settings page's model saves a preset (%1)")
                  .arg(model.presetError()));
        QQuickItem* presetCombo = findByName(root, QStringLiteral("Preset"));
        check(presetCombo != nullptr, QStringLiteral("the page carries the Preset combo"));
        check(presetCombo && presetCombo->property("text").toString()
                                 == QStringLiteral("Layout probe"),
              QStringLiteral("a fresh save is the combo's value (%1)")
                  .arg(presetCombo ? presetCombo->property("text").toString() : QString()));
        model.setQualityIndex(model.qualityIndex() == 0 ? 1 : 0);
        QCoreApplication::processEvents();
        check(model.presetModified(), QStringLiteral("changing a row marks the preset modified in the model"));
        check(presetCombo && presetCombo->property("text").toString()
                                 == QStringLiteral("Layout probe (Modified)"),
              QStringLiteral("and the combo states the modified selection (%1)")
                  .arg(presetCombo ? presetCombo->property("text").toString() : QString()));
        check(model.applyPreset(QStringLiteral("Layout probe")),
              QStringLiteral("the saved preset applies"));
        QCoreApplication::processEvents();
        check(!model.presetModified(), QStringLiteral("applying clears the modified state"));
        check(presetCombo && presetCombo->property("text").toString()
                                 == QStringLiteral("Layout probe"),
              QStringLiteral("and the combo drops the marker"));

        // The overflow menu is keyboard-operable: the icon button that opens it
        // already answers Space/Return, so the menu behind it must take focus,
        // move with the arrows and activate with Return.
        {
            QObject* menuPopup = root->findChild<QObject*>(QStringLiteral("exportPresetMenuPopup"));
            check(menuPopup != nullptr, QStringLiteral("the preset menu popup is in the scene"));
            if (menuPopup) {
                check(QMetaObject::invokeMethod(menuPopup, "open"), QStringLiteral("the menu opens"));
                QCoreApplication::processEvents();
                auto* content = menuPopup->property("contentItem").value<QQuickItem*>();
                check(content != nullptr, QStringLiteral("the menu has a content item"));
                QQuickItem* importRow = nullptr;
                QQuickItem* exportRow = nullptr;
                std::function<void(QQuickItem*)> findByObjectName = [&](QQuickItem* aItem) {
                    if (aItem->objectName() == QLatin1String("exportPresetImportRow"))
                        importRow = aItem;
                    if (aItem->objectName() == QLatin1String("exportPresetExportRow"))
                        exportRow = aItem;
                    for (QQuickItem* child : aItem->childItems()) findByObjectName(child);
                };
                if (content) findByObjectName(content);
                check(importRow != nullptr && exportRow != nullptr,
                      QStringLiteral("the menu rows are in its content"));
                if (importRow && exportRow) {
                    check(importRow->hasActiveFocus(), QStringLiteral("the first row takes focus on open"));
                    QTest::keyClick(&window, Qt::Key_Down);
                    QCoreApplication::processEvents();
                    check(exportRow->hasActiveFocus(), QStringLiteral("Down moves focus to the second row"));
                    QSignalSpy exportSpy(root, SIGNAL(presetExportRequested()));
                    QTest::keyClick(&window, Qt::Key_Return);
                    QCoreApplication::processEvents();
                    check(exportSpy.count() == 1, QStringLiteral("Return activates the focused row"));
                    check(!menuPopup->property("opened").toBool(), QStringLiteral("and closes the menu"));
                }
            }
        }
        model.deletePreset(QStringLiteral("Layout probe"));
        check(model.presetNames().isEmpty(), QStringLiteral("deleting leaves no preset behind"));
    }

    // ---- the preview strip ---------------------------------------------------
    // Three sample frames, each a well with a caption, at the artifact's aspect.
    // The strip's job in this test is geometry: it lives in the form's column,
    // it must not overflow the minimum window, and it must not push the page's
    // own rows into each other (the overlap scan below includes it).
    {
        QQuickItem* previewBlock = findByName(root, QStringLiteral("exportPreview"));
        check(previewBlock != nullptr, QStringLiteral("the preview block is in the scene"));
        check(previewBlock && previewBlock->isVisible(),
              QStringLiteral("it is visible when the preview model has samples"));
        if (previewBlock) {
            int images = 0;
            int captions = 0;
            // A Repeater's delegates live in the VISUAL tree, not in findChildren:
            // walk childItems() recursively (AGENTS.md, "Qt Quick scenes").
            std::function<void(QQuickItem*)> walk = [&](QQuickItem* aItem) {
                const QString className = QString::fromLatin1(aItem->metaObject()->className());
                if (className.contains(QLatin1String("QQuickImage"))) ++images;
                if (className.contains(QLatin1String("QQuickText"))
                    && aItem->property("text").toString().startsWith(QLatin1String("Frame "))) {
                    ++captions;
                }
                for (QQuickItem* child : aItem->childItems()) walk(child);
            };
            walk(previewBlock);
            check(images == 3, QStringLiteral("one image per sampled frame (%1)").arg(images));
            check(captions == 3, QStringLiteral("and one frame caption per tile (%1)").arg(captions));
            check(previewBlock->height() > 40 && previewBlock->height() < 220,
                  QStringLiteral("the strip stays a strip, not a hero image (%1 px)")
                      .arg(previewBlock->height()));

            QQuickItem* range = findByName(root, QStringLiteral("exportPreviewRange"));
            check(range != nullptr, QStringLiteral("the preview heading states the sampled range"));
            if (range) {
                check(range->property("text").toString() == model.previewRangeText(),
                      QStringLiteral("and it is the form's own selected frames ('%1')")
                          .arg(range->property("text").toString()));
                check(model.previewRangeText() == QStringLiteral("Frames 0 to 5"),
                      QStringLiteral("which for this model is 0 to 5 (%1)")
                          .arg(model.previewRangeText()));
            }
        }

        // ONE sample states its frame ONCE: the tile caption names it, so the
        // heading's range phrase would repeat it. The phrase is for strips,
        // where it names the sampled RANGE rather than one tile.
        FakePreview singlePreview(1);
        QQmlEngine singleEngine;
        singleEngine.rootContext()->setContextProperty(QStringLiteral("exportModel"), &model);
        singleEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        singleEngine.rootContext()->setContextProperty(QStringLiteral("preview"), &singlePreview);
        QQmlComponent singleComponent(
            &singleEngine,
            QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/ExportSettingsPage.qml")));
        if (singleComponent.isError()) {
            for (const QQmlError& error : singleComponent.errors())
                QTextStream(stderr) << "single-preview page: " << error.toString() << "\n";
        }
        check(!singleComponent.isError(), QStringLiteral("the page loads with one sampled frame"));
        if (!singleComponent.isError()) {
            auto* singleRoot = qobject_cast<QQuickItem*>(singleComponent.create());
            check(singleRoot != nullptr, QStringLiteral("the single-preview page creates its item"));
            if (singleRoot) {
                singleRoot->setParentItem(window.contentItem());
                singleRoot->setWidth(window.width());
                singleRoot->setHeight(window.height());
                QCoreApplication::processEvents();
                QQuickItem* range = findByName(singleRoot, QStringLiteral("exportPreviewRange"));
                check(range != nullptr, QStringLiteral("the single-preview heading exists"));
                check(range && !range->isVisible(),
                      QStringLiteral("a lone tile does not repeat the frame in the heading"));
            }
        }
    }

    // ---- the typography tokens, not literals ---------------------------------
    // The page must take its text from theme.fontBody/Label; the same base is
    // what the property tree draws. A literal that drifts from the scale is a
    // gate failure, not a style preference.
    //
    // The two kinds of text are asked differently because they are supplied
    // differently. This app's own Text items take the role's QFont whole
    // (`font: theme.fontBody`, a POINT size here). A kit Label takes a PIXEL
    // size from AeTokens, which asks QmlTheme for the drawn size; and a field
    // label is a kit Label now, so its font answers pixelSize and -1 points.
    {
        const QFont body = theme.fontBody();
        const auto sameSizeAndFamily = [](const QFont& a, const QFont& b) {
            return a.family() == b.family()
                   && qFuzzyCompare(a.pointSizeF(), b.pointSizeF())
                   && a.weight() == b.weight();
        };
        const QFont fieldFont = nameField->property("textFont").value<QFont>();
        check(sameSizeAndFamily(fieldFont, body),
              QStringLiteral("the File field uses theme.fontBody (%1 %2pt, got %3 %4pt)")
                  .arg(body.family()).arg(body.pointSizeF())
                  .arg(fieldFont.family()).arg(fieldFont.pointSizeF()));

        const QFont summaryFont = summary->property("font").value<QFont>();
        check(sameSizeAndFamily(summaryFont, body),
              QStringLiteral("the summary uses theme.fontBody (%1 %2pt)")
                  .arg(summaryFont.family()).arg(summaryFont.pointSizeF()));

        QQuickItem* labelItem = nullptr;
        for (QQuickItem* item : root->findChildren<QQuickItem*>()) {
            if (QString::fromLatin1(item->metaObject()->className())
                    .contains(QLatin1String("AeFieldLabel"))) {
                labelItem = item;
                break;
            }
        }
        check(labelItem != nullptr, QStringLiteral("a field label is in the scene (precondition)"));
        if (labelItem) {
            const QFont themeLabel = theme.fontLabel();
            const QFont labelFont = labelItem->property("font").value<QFont>();
            check(labelFont.family() == themeLabel.family()
                      && labelFont.weight() == themeLabel.weight()
                      && labelFont.pixelSize() == theme.pixelSizeOf(themeLabel),
                  QStringLiteral("a field label uses theme.fontLabel (%1 %2 %3px, got %4 %5 %6px)")
                      .arg(themeLabel.family())
                      .arg(themeLabel.weight())
                      .arg(theme.pixelSizeOf(themeLabel))
                      .arg(labelFont.family())
                      .arg(labelFont.weight())
                      .arg(labelFont.pixelSize()));
        }

        QQuickItem* browse = findByName(root, QStringLiteral("exportBrowseButton"));
        check(browse != nullptr, QStringLiteral("the Browse button is in the scene (precondition)"));
        if (browse) {
            const QFont buttonFont = browse->property("textFont").value<QFont>();
            check(sameSizeAndFamily(buttonFont, body),
                  QStringLiteral("a button uses theme.fontBody (%1 %2pt)")
                      .arg(buttonFont.family()).arg(buttonFont.pointSizeF()));
        }
    }

    // The base/Advanced split, asked as visibility: no Format or Codec control is
    // on the base view (D15). The Advanced disclosure itself is present. The
    // body is built lazily now, so "not visible" legitimately includes "not
    // built yet"; the assertions in the Advanced block below prove it appears.
    QQuickItem* formatCombo = findByName(root, QStringLiteral("Format"));
    QQuickItem* codecCombo = findByName(root, QStringLiteral("Codec"));
    check(!formatCombo || !formatCombo->isVisible(),
          QStringLiteral("D15: with a destination chosen, no Format control is visible on the base view"));
    check(!codecCombo || !codecCombo->isVisible(),
          QStringLiteral("D15: no Codec control is visible either (the destination dictates it)"));

    // ---- the vertical layout: the page's own rows do not overlap --------------
    //
    // The old form's first defect was a LABEL and its FIELD drawn on top of each
    // other, because a row's height came from `childrenRect` rather than from a
    // layout. The scan below is scoped to the page's outer ColumnLayout: its direct
    // children are the rows, and a column puts them one after another. Scanning
    // EVERY item would count the intended layering inside a control (a combo's
    // background under its text, an icon over its mouse area), which is not the
    // bug this line is about.
    {
        QQuickItem* column = findByName(root, QStringLiteral("exportFormPage"));
        check(column != nullptr, QStringLiteral("the page's row column is in the scene"));
        if (column) {
            QList<QQuickItem*> rows;
            for (QQuickItem* child : column->childItems()) {
                if (child->isVisible() && child->height() > 0 && child->width() > 0) rows << child;
            }
            std::sort(rows.begin(), rows.end(), [column](QQuickItem* a, QQuickItem* b) {
                return a->mapToItem(column, QPointF(0, 0)).y()
                       < b->mapToItem(column, QPointF(0, 0)).y();
            });
            int overlaps = 0;
            QString firstOverlap;
            for (int i = 1; i < rows.size(); ++i) {
                const QPointF prev = rows.at(i - 1)->mapToItem(column, QPointF(0, 0));
                const QPointF cur = rows.at(i)->mapToItem(column, QPointF(0, 0));
                const qreal prevBottom = prev.y() + rows.at(i - 1)->height();
                if (prevBottom - cur.y() > 1.0) {
                    ++overlaps;
                    if (firstOverlap.isEmpty()) {
                        firstOverlap = QStringLiteral("row %1 bottom %2 over row %3 top %4")
                                           .arg(i - 1).arg(prevBottom).arg(i).arg(cur.y());
                    }
                }
            }
            check(overlaps == 0,
                  QStringLiteral("the page's rows do not overlap (%1; %2)")
                      .arg(overlaps).arg(firstOverlap));
            check(!rows.isEmpty(), QStringLiteral("the page has visible rows (precondition)"));
        }
    }

    // ---- scrolling: with Advanced open the content is taller than the page ----
    const qreal closedHeight = scroller->property("contentHeight").toReal();
    model.setAdvancedOpen(true);
    // The overlay's Loader instantiates the body on this change; the height is
    // its item's implicit height, which the inner layout computes over the next
    // polish pass. Bounded waiting, not a one-shot: the assertion is about the
    // settled layout.
    qreal openHeight = closedHeight;
    for (int i = 0; i < 30; ++i) {
        QCoreApplication::processEvents();
        openHeight = scroller->property("contentHeight").toReal();
        if (openHeight > closedHeight) break;
    }
    check(openHeight > closedHeight,
          QStringLiteral("opening Advanced adds rows (content %1 -> %2)")
              .arg(closedHeight).arg(openHeight));
    check(openHeight > scroller->height(),
          QStringLiteral("and the content is taller than the page, so it must scroll "
                         "(content %1, viewport %2)")
              .arg(openHeight).arg(scroller->height()));
    checkControlsFit(root, scroller,
                     QStringLiteral("Advanced introduces no horizontal overflow either"));

    // Scrolling really reaches the bottom: the last row is inside the content.
    scroller->setProperty("contentY", openHeight - scroller->height());
    QCoreApplication::processEvents();
    check(scroller->property("contentY").toReal() > 0,
          QStringLiteral("the content scrolls to its end"));

    // ---- the scroll bar's gutter ---------------------------------------------
    // The bar is the PAGE's child; the form's right edge must stop a breathing
    // gap short of its lane. With the margin at exactly the lane width every
    // field's edge touched the pill and the bar read as drawn on the fields.
    {
        QQuickItem* bar = findByName(root, QStringLiteral("exportSettingsBar"));
        check(bar != nullptr, QStringLiteral("the settings page's scroll bar has a name"));
        check(bar && bar->isVisible(), QStringLiteral("the bar shows while Advanced overflows (precondition)"));
        if (bar) {
            const qreal barLeft = bar->mapToItem(root, QPointF(0, 0)).x();
            const qreal formRight = scroller->mapToItem(root, QPointF(scroller->width(), 0)).x();
            check(formRight <= barLeft - 8.0,
                  QStringLiteral("the form ends at least 8px left of the scroll bar "
                                 "(form %1, bar %2)")
                      .arg(formRight).arg(barLeft));
        }
    }

    // ---- Custom mode: Format lives under Advanced, not on the base ----------
    model.setDestinationId(QString());
    QCoreApplication::processEvents();
    QQuickItem* customFormat = findByName(root, QStringLiteral("Format"));
    check(customFormat != nullptr, QStringLiteral("custom mode creates the Format control"));
    check(customFormat && customFormat->isVisible(),
          QStringLiteral("and it is visible under the open Advanced section"));
    check(customFormat && customFormat->property("enabled").toBool(),
          QStringLiteral("with the custom format, the Format row is the user's"));
    check(model.customFormat(), QStringLiteral("the model agrees this is custom mode"));
    check(model.sizeEditable(), QStringLiteral("custom mode leaves the size to the user"));
    check(!model.qualityVisible() || model.plan().ok(),
          QStringLiteral("the Quality row's visibility follows the artifact"));

    // ---- a still: the rows a still cannot use are gone ---------------------
    model.setDestinationId(QStringLiteral("still.pixiv.illustration"));
    QCoreApplication::processEvents();
    check(!model.rangeVisible(), QStringLiteral("a still offers no frame range"));
    check(!model.fpsVisible(), QStringLiteral("a still offers no frame rate"));
    check(!model.qualityVisible(), QStringLiteral("a still offers no quality bucket"));
    check(!model.imageQualityVisible(), QStringLiteral("D19: a PNG still offers no image quality"));

    // A GIF's Advanced section carries the dither row; the palette is a hard
    // 256-colour limit and the dither is how the encoder hides it.
    model.setDestinationId(QStringLiteral("twitch.emote"));
    model.setAdvancedOpen(true);
    QCoreApplication::processEvents();
    QQuickItem* dither = findByName(root, QStringLiteral("Dithering"));
    check(dither != nullptr, QStringLiteral("the GIF dither row exists"));
    check(dither && dither->isVisible(), QStringLiteral("and is visible under Advanced"));
    check(model.gifDitherVisible(), QStringLiteral("the model agrees the GIF offers it"));
    QQuickItem* paletteScope = findByName(root, QStringLiteral("Palette"));
    check(paletteScope != nullptr, QStringLiteral("the GIF palette-scope row exists"));
    check(paletteScope && paletteScope->isVisible(), QStringLiteral("and is visible under Advanced"));
    check(model.gifPaletteModeVisible(), QStringLiteral("the model agrees the GIF offers Global/Local"));
    // The palette number is the GIF's own field (Photoshop's Colors,
    // ScreenToGif's Max colors), and the three GIF rows are one block: a
    // different field height or a stray row here is the "different row rhythm"
    // the form had.
    QQuickItem* colours = findByName(root, QStringLiteral("qualityOverrideField"));
    check(colours != nullptr, QStringLiteral("the GIF palette-size field exists"));
    check(colours && colours->isVisible(), QStringLiteral("and is visible under Advanced"));
    check(model.qualityOverrideVisible(), QStringLiteral("the model agrees a GIF names its palette size"));
    if (colours && dither && paletteScope) {
        const qreal h = colours->height();
        check(qAbs(h - 24.0) < 0.5, QStringLiteral("the palette-size field is 24px (%1)").arg(h));
        check(qAbs(dither->height() - h) < 0.5,
              QStringLiteral("the dither row matches it (%1 vs %2)")
                  .arg(dither->height()).arg(h));
        check(qAbs(paletteScope->height() - h) < 0.5,
              QStringLiteral("the palette-scope row matches it (%1 vs %2)")
                  .arg(paletteScope->height()).arg(h));
    }

    // ---- base quality / rate / image quality / loop / fit rows ---------------
    // The product decisions promote the active quality/rate control, the image
    // writer's quality, the loop contract and the byte-limit fit levers onto the
    // base view; each is exercised against the real QML bindings, not only the
    // form model.
    {
        model.setDestinationId(QStringLiteral("generic.video"));
        QCoreApplication::processEvents();
        QQuickItem* rateControl = findByName(root, QStringLiteral("Rate control"));
        QQuickItem* qualityField = findByName(root, QStringLiteral("qualityOverrideField"));
        QQuickItem* bitrateField = findByName(root, QStringLiteral("bitrateField"));
        QQuickItem* qualityValue = findByName(root, QStringLiteral("exportQualityValue"));
        check(rateControl && rateControl->isVisible(),
              QStringLiteral("the base view exposes the video Rate control row"));
        check(qualityField && qualityField->isVisible(),
              QStringLiteral("Quality mode shows the codec's resolved knob field"));
        check(!bitrateField || !bitrateField->isVisible(),
              QStringLiteral("Quality mode hides the target bitrate field"));
        check(qualityValue && qualityValue->isVisible()
                  && qualityValue->property("text").toString().contains(QStringLiteral("CRF")),
              QStringLiteral("Quality mode states the resolved CRF (%1)")
                  .arg(qualityValue ? qualityValue->property("text").toString() : QString()));
        model.setRateControlIndex(1);
        model.setBitrateKbps(2000);
        QCoreApplication::processEvents();
        check(bitrateField && bitrateField->isVisible(),
              QStringLiteral("Target bitrate mode shows the kbps field"));
        check(qualityField && !qualityField->isVisible(),
              QStringLiteral("Target bitrate mode hides the CRF field"));
        check(qualityValue && !qualityValue->isVisible(),
              QStringLiteral("and does not repeat the kbps value as a quality line"));
        check(model.summaryLine().contains(QStringLiteral("estimated")),
              QStringLiteral("Target bitrate mode projects an estimated size (%1)")
                  .arg(model.summaryLine()));

        model.setDestinationId(QStringLiteral("still.pixiv.illustration"));
        QCoreApplication::processEvents();
        check(qualityValue && qualityValue->isVisible()
                  && qualityValue->property("text").toString().contains(QStringLiteral("lossless")),
              QStringLiteral("a PNG still states it is lossless (%1)")
                  .arg(qualityValue ? qualityValue->property("text").toString() : QString()));
        QQuickItem* imageQuality = findByName(root, QStringLiteral("imageQualityField"));
        check(!imageQuality || !imageQuality->isVisible(),
              QStringLiteral("a PNG still hides the image quality field"));
        int jpg = -1;
        const QVariantList stillFormats = model.formatOptions();
        for (int i = 0; i < stillFormats.size(); ++i) {
            if (stillFormats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QStringLiteral("image/jpg")) {
                jpg = i;
            }
        }
        check(jpg >= 0, QStringLiteral("the still offers a JPEG override"));
        if (jpg >= 0) {
            model.setFormatIndex(jpg);
            QCoreApplication::processEvents();
            imageQuality = findByName(root, QStringLiteral("imageQualityField"));
            check(imageQuality && imageQuality->isVisible(),
                  QStringLiteral("a JPEG still shows the image quality field"));
            check(imageQuality && imageQuality->property("label").toString()
                                      == QStringLiteral("JPEG quality"),
                  QStringLiteral("named JPEG quality (%1)")
                      .arg(imageQuality ? imageQuality->property("label").toString() : QString()));
        }

        // Loop contract row on LINE: required finite range, editable count field
        // and the read-only status text.
        model.setDestinationId(QStringLiteral("line.sticker"));
        QCoreApplication::processEvents();
        QQuickItem* loopStatus = findByName(root, QStringLiteral("exportLoopStatus"));
        QQuickItem* loopCount = findByName(root, QStringLiteral("loopCountField"));
        QQuickItem* loopCheck = findByName(root, QStringLiteral("loopEnabledField"));
        check(loopStatus && loopStatus->isVisible()
                  && loopStatus->property("text").toString().contains(QStringLiteral("required")),
              QStringLiteral("LINE states its required loop status (%1)")
                  .arg(loopStatus ? loopStatus->property("text").toString() : QString()));
        check(loopCount && loopCount->isVisible(),
              QStringLiteral("LINE exposes the editable 1-4 loop count field"));
        check(!loopCheck || !loopCheck->isVisible(),
              QStringLiteral("a required loop has no enable checkbox"));

        // Byte cap and explicit fit levers on the base view.
        model.setDestinationId(QStringLiteral("still.pixiv.illustration"));
        model.setSizeCapMB(0.01);
        QCoreApplication::processEvents();
        QQuickItem* fitUnder = findByName(root, QStringLiteral("fitUnderLimitField"));
        QQuickItem* fitQuality = findByName(root, QStringLiteral("fitQualityField"));
        QQuickItem* fitScale = findByName(root, QStringLiteral("fitScaleField"));
        QQuickItem* fitFrames = findByName(root, QStringLiteral("fitFramesField"));
        QQuickItem* fitConsequence = findByName(root, QStringLiteral("exportFitConsequence"));
        check(fitUnder && fitUnder->isVisible()
                  && fitUnder->property("text").toString().startsWith(
                      QStringLiteral("Fit under")),
              QStringLiteral("a byte limit exposes Fit under <limit> on the base view (%1)")
                  .arg(fitUnder ? fitUnder->property("text").toString() : QString()));
        check(fitQuality && !fitQuality->property("enabled").toBool(),
              QStringLiteral("PNG's quality fit lever is disabled (lossless)"));
        check(fitScale && fitScale->isVisible() && fitFrames && fitFrames->isVisible(),
              QStringLiteral("the resolution and frame consent levers are shown"));
        check(fitConsequence && fitConsequence->isVisible()
                  && fitConsequence->property("text").toString().contains(
                      QStringLiteral("lossless")),
              QStringLiteral("PNG states why fitting needs a consent lever (%1)")
                  .arg(fitConsequence ? fitConsequence->property("text").toString() : QString()));
        model.setFitScale(true);
        QCoreApplication::processEvents();
        fitConsequence = findByName(root, QStringLiteral("exportFitConsequence"));
        check(fitConsequence && fitConsequence->isVisible()
                  && fitConsequence->property("text").toString().contains(
                      QStringLiteral("Reduce resolution")),
              QStringLiteral("enabling scale states its consequence (%1)")
                  .arg(fitConsequence ? fitConsequence->property("text").toString() : QString()));
        model.setFitScale(false);
        model.setSizeCapMB(0);
        model.setDestinationId(QStringLiteral("telegram.sticker"));
        QCoreApplication::processEvents();
        checkControlsFit(root, scroller,
                         QStringLiteral("the promoted base rows introduce no horizontal overflow"));
    }

    // ---- the per-page heights ------------------------------------------------
    // The card is not one fixed size for every page: progress/result/queue are
    // statements that size to their content, while destination/settings keep the
    // user's own size. This gate measures the pages' own naturalHeight (the
    // number the shell forwards to ExportDialog::requestPageBodyHeight) at the
    // window's minimum width, so a page that grows a row or a warning cannot
    // silently start overflowing or go back to floating in an empty card.
    {
        const int settingsContent = int(scroller->property("contentHeight").toReal());

        FakeJob job;
        QQuickWindow pageWindow;
        pageWindow.resize(560, 600);
        pageWindow.show();

        const auto loadPage = [&](QQmlEngine* aEngine, const QString& aFile,
                                  const QString& aLabel) -> QQuickItem* {
            QQmlComponent component(aEngine, QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/") + aFile));
            if (component.isError()) {
                QTextStream(stderr) << aFile << " does not load:\n";
                for (const QQmlError& error : component.errors())
                    QTextStream(stderr) << "  " << error.toString() << "\n";
                return nullptr;
            }
            auto* item = qobject_cast<QQuickItem*>(component.create());
            if (!item) return nullptr;
            item->setParentItem(pageWindow.contentItem());
            item->setWidth(pageWindow.width());
            item->setHeight(pageWindow.height());
            QCoreApplication::processEvents();
            check(item->property("naturalHeight").isValid(),
                  QStringLiteral("%1 exposes a naturalHeight").arg(aLabel));
            return item;
        };

        QQmlEngine progressEngine;
        progressEngine.rootContext()->setContextProperty(QStringLiteral("job"), &job);
        progressEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        progressEngine.rootContext()->setContextProperty(QStringLiteral("preview"), &preview);
        // The progress page keeps the destination and file name in view.
        progressEngine.rootContext()->setContextProperty(QStringLiteral("exportModel"), &model);
        QQuickItem* progressPage =
            loadPage(&progressEngine, QStringLiteral("ExportProgressPage.qml"),
                     QStringLiteral("the progress page"));
        const int progressHeight =
            progressPage ? progressPage->property("naturalHeight").toInt() : 0;
        check(progressHeight > 120 && progressHeight <= 420,
              QStringLiteral("the progress page needs its own modest height (%1)")
                  .arg(progressHeight));
        check(progressHeight < settingsContent - 100,
              QStringLiteral("and much less than the settings content (%1 vs %2)")
                  .arg(progressHeight)
                  .arg(settingsContent));

        // The result page grows with what it has to say: a warning and the log
        // disclosure are content, and the height must follow them.
        FakeJob resultJob;
        resultJob.mWarnings = QStringList{QStringLiteral("Transparency dropped: the encoder refused it.")};
        resultJob.mDetail = QStringLiteral("one line of detail");
        QQmlEngine resultEngine;
        resultEngine.rootContext()->setContextProperty(QStringLiteral("job"), &resultJob);
        resultEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        QQuickItem* resultPage =
            loadPage(&resultEngine, QStringLiteral("ExportResultPage.qml"),
                     QStringLiteral("the result page"));
        const int resultHeight = resultPage ? resultPage->property("naturalHeight").toInt() : 0;
        check(resultHeight > 120 && resultHeight <= 460,
              QStringLiteral("the result page needs its own height (%1)").arg(resultHeight));
        check(resultHeight < settingsContent - 100,
              QStringLiteral("and the result card is not the settings card (%1 vs %2)")
                  .arg(resultHeight)
                  .arg(settingsContent));

        FakeJob compactJob;
        QQmlEngine compactEngine;
        compactEngine.rootContext()->setContextProperty(QStringLiteral("job"), &compactJob);
        compactEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        QQuickItem* compactPage =
            loadPage(&compactEngine, QStringLiteral("ExportResultPage.qml"),
                     QStringLiteral("a compact result page"));
        const int compactHeight = compactPage ? compactPage->property("naturalHeight").toInt() : 0;
        check(resultHeight > compactHeight + 20,
              QStringLiteral("a warning grows the result page (%1 vs %2)")
                  .arg(resultHeight)
                  .arg(compactHeight));

        // The single-file success states the file once: name + numbers + the
        // folder, not a summary sentence that repeats both. The sentence stays
        // for sequences, failures and cancellations.
        if (compactPage) {
            QQuickItem* summaryLine = findByName(compactPage, QStringLiteral("exportResultSummary"));
            QQuickItem* folderLine = findByName(compactPage, QStringLiteral("exportResultFolder"));
            check(summaryLine != nullptr && folderLine != nullptr,
                  QStringLiteral("the compact result exposes its summary and folder lines"));
            check(summaryLine && !summaryLine->isVisible(),
                  QStringLiteral("a single-file success does not repeat name and size in the summary"));
            check(folderLine && folderLine->isVisible(),
                  QStringLiteral("and it names the folder the file went to"));
            if (folderLine) {
                check(folderLine->property("text").toString() == compactJob.mFolder,
                      QStringLiteral("with the job's own folder ('%1')")
                          .arg(folderLine->property("text").toString()));
            }

            FakeJob sequenceJob;
            sequenceJob.mIsSequence = true;
            QQmlEngine sequenceEngine;
            sequenceEngine.rootContext()->setContextProperty(QStringLiteral("job"), &sequenceJob);
            sequenceEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
            QQuickItem* sequencePage =
                loadPage(&sequenceEngine, QStringLiteral("ExportResultPage.qml"),
                         QStringLiteral("a sequence result page"));
            if (sequencePage) {
                QQuickItem* seqSummary = findByName(sequencePage, QStringLiteral("exportResultSummary"));
                check(seqSummary && seqSummary->isVisible(),
                      QStringLiteral("a sequence keeps the summary sentence, which counts the files"));
            }

            // A failure states its reason: the title says what happened, the
            // summary carries the encoder's own sentence, and there is no file
            // block to imply something was written.
            FakeJob failedJob;
            failedJob.mResultStatus = QStringLiteral("failed");
            failedJob.mError = QStringLiteral("The encoder refused the frame.");
            failedJob.mSummary = failedJob.mError;
            failedJob.mHasFile = false;
            failedJob.mName.clear();
            failedJob.mBytesText.clear();
            failedJob.mDurationText.clear();
            failedJob.mFolder.clear();
            QQmlEngine failedEngine;
            failedEngine.rootContext()->setContextProperty(QStringLiteral("job"), &failedJob);
            failedEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
            QQuickItem* failedPage =
                loadPage(&failedEngine, QStringLiteral("ExportResultPage.qml"),
                         QStringLiteral("a failed result page"));
            if (failedPage) {
                QQuickItem* status = findByName(failedPage, QStringLiteral("exportResultStatus"));
                QQuickItem* summary = findByName(failedPage, QStringLiteral("exportResultSummary"));
                check(status && status->property("text").toString()
                                  == QStringLiteral("Export failed"),
                      QStringLiteral("a failed export titles the page with the failure"));
                check(summary && summary->isVisible()
                          && summary->property("text").toString() == failedJob.mError,
                      QStringLiteral("and states the encoder's own sentence"));
            }

            // Defensive edge: an "ok" result that somehow wrote no file must
            // still state its sentence (the page must not go bare).
            FakeJob noFileJob;
            noFileJob.mSummary = QStringLiteral("Export finished.");
            noFileJob.mHasFile = false;
            QQmlEngine noFileEngine;
            noFileEngine.rootContext()->setContextProperty(QStringLiteral("job"), &noFileJob);
            noFileEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
            QQuickItem* noFilePage =
                loadPage(&noFileEngine, QStringLiteral("ExportResultPage.qml"),
                         QStringLiteral("a fileless ok result page"));
            if (noFilePage) {
                QQuickItem* summary = findByName(noFilePage, QStringLiteral("exportResultSummary"));
                check(summary && summary->isVisible(),
                      QStringLiteral("an ok result with no file still states its sentence"));
            }

            // A cancellation is a state, not a modal: the title says so and the
            // summary states that nothing was written.
            FakeJob canceledJob;
            canceledJob.mResultStatus = QStringLiteral("canceled");
            canceledJob.mSummary = QStringLiteral("Export canceled. Nothing was written.");
            canceledJob.mHasFile = false;
            canceledJob.mName.clear();
            canceledJob.mBytesText.clear();
            canceledJob.mDurationText.clear();
            canceledJob.mFolder.clear();
            QQmlEngine canceledEngine;
            canceledEngine.rootContext()->setContextProperty(QStringLiteral("job"), &canceledJob);
            canceledEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
            QQuickItem* canceledPage =
                loadPage(&canceledEngine, QStringLiteral("ExportResultPage.qml"),
                         QStringLiteral("a canceled result page"));
            if (canceledPage) {
                QQuickItem* status = findByName(canceledPage, QStringLiteral("exportResultStatus"));
                QQuickItem* summary = findByName(canceledPage, QStringLiteral("exportResultSummary"));
                check(status && status->property("text").toString()
                                  == QStringLiteral("Export canceled"),
                      QStringLiteral("a cancellation titles the page with the state"));
                check(summary && summary->isVisible()
                          && summary->property("text").toString() == canceledJob.mSummary,
                      QStringLiteral("and states that nothing was written"));
            }
        }

        // The queue page: the empty state has a floor, rows add height, and a
        // long queue stops growing (the list scrolls instead).
        FakeQueue queue;
        QQmlEngine queueEngine;
        queueEngine.rootContext()->setContextProperty(QStringLiteral("exportQueue"), &queue);
        queueEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        QQuickItem* queuePage = loadPage(&queueEngine, QStringLiteral("ExportQueuePage.qml"),
                                         QStringLiteral("the queue page"));
        const auto queueHeight = [&]() {
            QCoreApplication::processEvents();
            return queuePage ? queuePage->property("naturalHeight").toInt() : 0;
        };
        const int emptyHeight = queueHeight();
        check(emptyHeight >= 200, QStringLiteral("an empty queue has a floor (%1)").arg(emptyHeight));
        queue.setRows(3);
        const int threeRows = queueHeight();
        check(threeRows > emptyHeight + 30,
              QStringLiteral("three rows make the page taller (%1 vs %2)")
                  .arg(threeRows)
                  .arg(emptyHeight));
        queue.setRows(20);
        const int manyRows = queueHeight();
        check(manyRows > threeRows && manyRows <= 520,
              QStringLiteral("a long queue is capped and scrolls (%1)").arg(manyRows));

        // The queue's bar lives outside the list: a row's trailing actions must
        // not sit under the pill.
        if (queuePage) {
            QQuickItem* qbar = findByName(queuePage, QStringLiteral("exportQueueBar"));
            QQuickItem* qlist = findByName(queuePage, QStringLiteral("exportQueueList"));
            check(qbar != nullptr && qlist != nullptr,
                  QStringLiteral("the queue page's list and scroll bar are in the scene"));
            if (qbar && qlist) {
                const qreal barLeft = qbar->mapToItem(queuePage, QPointF(0, 0)).x();
                const qreal listRight = qlist->mapToItem(queuePage, QPointF(qlist->width(), 0)).x();
                check(listRight <= barLeft - 8.0,
                      QStringLiteral("the queue rows end 8px left of the scroll bar "
                                     "(rows %1, bar %2)")
                          .arg(listRight).arg(barLeft));
            }
        }

        // The result page has the same gutter.
        if (resultPage) {
            QQuickItem* rbar = findByName(resultPage, QStringLiteral("exportResultBar"));
            QQuickItem* rscroll = findByName(resultPage, QStringLiteral("exportResultScroller"));
            check(rbar != nullptr && rscroll != nullptr,
                  QStringLiteral("the result page's scroll host and bar are in the scene"));
            if (rbar && rscroll) {
                const qreal barLeft = rbar->mapToItem(resultPage, QPointF(0, 0)).x();
                const qreal scrollRight =
                    rscroll->mapToItem(resultPage, QPointF(rscroll->width(), 0)).x();
                check(scrollRight <= barLeft - 8.0,
                      QStringLiteral("the result content ends 8px left of the scroll bar "
                                     "(content %1, bar %2)")
                          .arg(scrollRight).arg(barLeft));
            }
        }
    }

    // ---- the destination list keeps its own scroll gutter ---------------------
    // The reported defect: the platform rows' trailing artifact labels ("WEBM",
    // "MKV") ran to the bar's lane, so the pill appeared drawn on top of the
    // rows. The list now ends a gutter short of the lane; this measures the
    // scene the window actually loads.
    {
        const QList<ctrl::ExportTarget> targets =
            ctrl::ExportTargets::load(QStringLiteral(AE_EXPORT_TARGETS_PATH));
        const QList<ctrl::ExportGroup> groups =
            ctrl::ExportTargets::loadGroups(QStringLiteral(AE_EXPORT_TARGETS_PATH));
        check(!targets.isEmpty(), QStringLiteral("the destination table loads (precondition)"));
        gui::DestinationListModel destinations(targets, groups,
                                               QStringLiteral("generic.video"));
        QQmlEngine destEngine;
        destEngine.rootContext()->setContextProperty(QStringLiteral("destinations"),
                                                     &destinations);
        destEngine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
        QQmlComponent component(
            &destEngine,
            QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/ExportDestinationPage.qml")));
        check(!component.isError(), QStringLiteral("the destination page loads"));
        if (!component.isError()) {
            auto* destPage = qobject_cast<QQuickItem*>(component.create());
            check(destPage != nullptr, QStringLiteral("the destination page creates its item"));
            if (destPage) {
                QQuickWindow destWindow;
                destWindow.resize(560, 600);
                destWindow.show();
                destPage->setParentItem(destWindow.contentItem());
                destPage->setWidth(destWindow.width());
                destPage->setHeight(destWindow.height());
                QCoreApplication::processEvents();

                QQuickItem* list = findByName(destPage, QStringLiteral("destinationList"));
                QQuickItem* bar = findByName(destPage, QStringLiteral("exportDestinationBar"));
                check(list != nullptr && bar != nullptr,
                      QStringLiteral("the destination list and its scroll bar are in the scene"));
                if (list && bar) {
                    check(bar->isVisible(),
                          QStringLiteral("the platform list overflows the minimum window (precondition)"));
                    const qreal barLeft = bar->mapToItem(destPage, QPointF(0, 0)).x();
                    const qreal listRight =
                        list->mapToItem(destPage, QPointF(list->width(), 0)).x();
                    check(listRight <= barLeft - 8.0,
                          QStringLiteral("the artifact labels end 8px left of the scroll bar "
                                         "(rows %1, bar %2)")
                              .arg(listRight).arg(barLeft));
                }
            }
        }
    }

    }
};

int main(int argc, char** argv) {
    // Presets live in QSettings; keep this test out of the developer's config.
    QTemporaryDir presetSettings;
    qputenv("XDG_CONFIG_HOME", presetSettings.path().toUtf8());
    QCoreApplication::setOrganizationName(QStringLiteral("AnimeEffectsTests"));
    QCoreApplication::setApplicationName(QStringLiteral("form_layout"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, presetSettings.path());
    QApplication app(argc, argv);
    TestFormLayout test;
    return QTest::qExec(&test, argc, argv);
}

#include "form_layout.moc"
