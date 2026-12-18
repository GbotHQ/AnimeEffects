// The Tools dock's SCENE: what it builds, what it shows and what it wires.
//
// tests/tool_view_model.cpp pins the model's decisions; this gate pins the things the
// model cannot see, and each one is a defect the widget dock had:
//
//   * EVERY icon is a NAMED, reachable control. The widget toolbox's buttons were
//     icon-only with a tooltip, so AT-SPI answered with the GROUP BOX's name for all
//     seven - a screen reader could not tell them apart and no probe could address one;
//   * the seven tools fit on ONE row. The widget dock was 172px wide and wrapped the
//     seventh (the mask brush) onto a line of its own;
//   * a MODE row is icons and the heading says which mode is up - the measured complaint
//     was that four unlabeled glyphs were the only way to tell which mask the brush
//     writes;
//   * the mask's target and channel are COMBOS showing their current value, and the
//     channel row disappears for the layer's own matte;
//   * the brush's numeric fields are real spin buttons wired to the model (the widget
//     showed a read-only "Hardness:  50");
//   * the whole panel SCROLLS: the widget dock had no scroll bar anywhere and clipped a
//     tall panel.
//
// EVERY CONTROL IS ADDRESSED THROUGH QAccessible, not through objectNames: that is the
// same route a screen reader and scripts/gui/ae_ui.py take, so a control this test can
// press is a control a user without a mouse can press. A name that only exists in the
// QML source proves nothing - the first port of the inspector shipped a hidden label
// that way.
//
// harness: Qt Test QTEST_MAIN (the REAL ToolsPanel.qml scene in a QQuickWindow, driven
// through QAccessible; the widget rung is what a built, polished scene needs).
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/tools_panel
#include <QAccessible>
#include <QAccessibleActionInterface>
#include <QAccessibleValueInterface>
#include <QApplication>
#include <QFont>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include "gui/qml/QmlFormAccessibility.h"
#include "gui/qml/QmlTheme.h"
#include "gui/qml/ToolViewModel.h"
#include "gui/theme/Icons.h"

namespace {
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

// Non-fatal, like the old counter: one unreachable control still reports the rest.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

// records for the settings form).
void collectItems(QQuickItem* aItem, QList<QQuickItem*>& aOut) {
    aOut << aItem;
    for (QQuickItem* child : aItem->childItems())
        collectItems(child, aOut);
}

QAccessibleInterface* accessible(QQuickItem* aItem) {
    return aItem ? QAccessible::queryAccessibleInterface(aItem) : nullptr;
}

// The items a screen reader (and the probes) can find under aRoot by NAME and ROLE.
// Role as well as name because a panel heading and its tool button legitimately share a
// word ("Transform"), and because a spin field publishes both a StaticText label and the
// SpinBox itself.
QList<QQuickItem*> controls(QQuickItem* aRoot, const QString& aName, QAccessible::Role aRole) {
    QList<QQuickItem*> out;
    QList<QQuickItem*> all;
    collectItems(aRoot, all);
    for (QQuickItem* item : all) {
        QAccessibleInterface* iface = accessible(item);
        if (!iface || iface->role() != aRole)
            continue;
        if (iface->text(QAccessible::Name) != aName)
            continue;
        out << item;
    }
    return out;
}

QQuickItem* control(QQuickItem* aRoot, const QString& aName, QAccessible::Role aRole) {
    const QList<QQuickItem*> found = controls(aRoot, aName, aRole);
    return found.isEmpty() ? nullptr : found.first();
}

// The control that is ON SCREEN. A QML item that is `visible: false` stays in the tree and
// keeps its accessible node, so "the node exists" says nothing about what the panel
// offers: the chooser this gate asserts is GONE is a hidden item that still answers.
QQuickItem* visibleControl(QQuickItem* aRoot, const QString& aName, QAccessible::Role aRole) {
    for (QQuickItem* item : controls(aRoot, aName, aRole)) {
        if (item->isVisible())
            return item;
    }
    return nullptr;
}

// A press through the accessibility action, i.e. what a screen reader does (and what
// scripts/gui/ae_ui.py's `click` does through AT-SPI).
bool press(QQuickItem* aItem) {
    QAccessibleInterface* iface = accessible(aItem);
    if (!iface || !iface->actionInterface())
        return false;
    iface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    return true;
}

// A value write through the accessibility value protocol.
bool setValue(QQuickItem* aItem, double aValue) {
    QAccessibleInterface* iface = accessible(aItem);
    QAccessibleValueInterface* value = iface ? iface->valueInterface() : nullptr;
    if (!value)
        return false;
    value->setCurrentValue(aValue);
    return true;
}

QString describeRect(QQuickItem* aItem, QQuickItem* aFrame) {
    const QPointF p = aItem->mapToItem(aFrame, 0, 0);
    return QStringLiteral("x=%1 y=%2 w=%3 h=%4").arg(p.x()).arg(p.y()).arg(aItem->width()).arg(aItem->height());
}

qreal topOf(QQuickItem* aItem, QQuickItem* aFrame) { return aItem->mapToItem(aFrame, 0, 0).y(); }

} // namespace

class TestToolsPanel : public QObject {
    Q_OBJECT

    static constexpr qreal kDockWidth = 236;
    gui::ToolViewModel* mModel = nullptr;
    gui::QmlTheme* mTheme = nullptr;
    QTemporaryDir* mIconDir = nullptr;
    QQmlEngine* mEngine = nullptr;
    QQmlComponent* mComponent = nullptr;
    QObject* mCreated = nullptr;
    QQuickItem* mRoot = nullptr;
    QQuickWindow* mWindow = nullptr;
    QQmlComponent* mRigComponent = nullptr;
    QObject* mRigCreated = nullptr;
    QQuickItem* mRigRoot = nullptr;
    QQuickWindow* mRigWindow = nullptr;
    int mClearRequested = 0;

private slots:
    void initTestCase() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        // THE APPLICATION'S OWN ACCESSIBILITY WIRING. Without it a QML numeric field has no
        // Value interface (Qt Quick's `Accessible` attached type has no value property), so a
        // write through QAccessible lands nowhere - which is exactly the regression
        // gui/QmlFormAccessibility was written for. A scene test that skipped it would be
        // testing a dock the application never builds.
        gui::installQmlFormAccessibility();

        // The application's own palette and tinted glyphs: a scene that cannot find its
        // icons renders empty buttons and would pass a structural test while looking broken.
        mTheme = new gui::QmlTheme;
        mIconDir = new QTemporaryDir;
        check(mIconDir->isValid(), QStringLiteral("a scratch dir for the tinted icons"));
        theme::tintIcons(QStringLiteral(AE_ICON_SRC), mIconDir->path(), theme::Colors::current());
        theme::setIconDir(mIconDir->path());

        mModel = new gui::ToolViewModel;
        mModel->setDriverActive(true);
        gui::ToolKeyHints hints;
        hints.brushSizeDecrease = QStringLiteral("[");
        hints.brushSizeIncrease = QStringLiteral("]");
        hints.brushHardnessDecrease = QStringLiteral("Shift+[");
        hints.brushHardnessIncrease = QStringLiteral("Shift+]");
        mModel->setKeyHints(hints);

        QObject::connect(mModel, &gui::ToolViewModel::clearMaskRequested,
                         [this]() { ++mClearRequested; });

        mEngine = new QQmlEngine;
        // NOT "model": a Repeater's own `model` property shadows the context property.
        mEngine->rootContext()->setContextProperty(QStringLiteral("toolModel"), mModel);
        mEngine->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
        mEngine->rootContext()->setContextProperty(QStringLiteral("uiFont"), QApplication::font());

        mComponent = new QQmlComponent(
            mEngine, QUrl(QStringLiteral("file:" AE_QML_DIR "/ToolsPanel.qml")));
        if (mComponent->isError()) {
            QTextStream(stderr) << "the tools panel's QML does not load:\n";
            for (const QQmlError& error : mComponent->errors())
                QTextStream(stderr) << "  " << error.toString() << "\n";
        }
        check(mComponent->status() == QQmlComponent::Ready,
              QStringLiteral("the tools panel's QML is Ready"));
        QVERIFY2(!mComponent->isError(), "the tools panel's QML loads");

        // A real window, because a ScrollView and the layouts inside it polish against one.
        // The scene paints nothing here; it is the geometry and the wiring under test.
        mWindow = new QQuickWindow;
        mCreated = mComponent->create();
        mRoot = qobject_cast<QQuickItem*>(mCreated);
        QVERIFY2(mRoot, "the tools panel is an Item");
        mRoot->setParentItem(mWindow->contentItem());
        mRoot->setWidth(kDockWidth);
        mRoot->setHeight(620);
        mWindow->resize(int(kDockWidth), 620);
        mWindow->show();
        // THE DOCK'S WIDTH ARRIVES AFTER THE SCENE IS BUILT, and a Flow lays its items
        // out from its OWN width: the first pass runs while the root is still 0-wide
        // (one item per row) and the reflow is a POLISH pass. The live window gets that
        // from its frame loop; this test has to drain it explicitly, or every measured
        // rect is the pre-resize layout (measured: the toolbox read as one column).
        mRoot->setWidth(kDockWidth - 1);
        mRoot->setWidth(kDockWidth);
        for (int i = 0; i < 12; ++i) {
            QCoreApplication::processEvents();
            mWindow->update();
        }
        // A Polish pass after the content has a height can arrive later than the first 12
        // turns (the ScrollView's scrollbar changes what is available to reflow).
        for (int i = 0; i < 60; ++i) {
            QCoreApplication::processEvents();
            mWindow->update();
        }

        // The Rig dock is the other half of the split: variants, pose presets,
        // outliner, rest/envelope/constraints and precise pose channels load from
        // RigPanel.qml against the same shared ToolViewModel.
        mRigComponent = new QQmlComponent(
            mEngine, QUrl(QStringLiteral("file:" AE_QML_DIR "/RigPanel.qml")));
        if (mRigComponent->isError()) {
            QTextStream(stderr) << "the rig panel's QML does not load:\n";
            for (const QQmlError& error : mRigComponent->errors())
                QTextStream(stderr) << "  " << error.toString() << "\n";
        }
        check(mRigComponent->status() == QQmlComponent::Ready,
              QStringLiteral("the rig panel's QML is Ready"));
        QVERIFY2(!mRigComponent->isError(), "the rig panel's QML loads");
        mRigWindow = new QQuickWindow;
        mRigCreated = mRigComponent->create();
        mRigRoot = qobject_cast<QQuickItem*>(mRigCreated);
        QVERIFY2(mRigRoot, "the rig panel is an Item");
        mRigRoot->setParentItem(mRigWindow->contentItem());
        mRigRoot->setWidth(kDockWidth);
        mRigRoot->setHeight(620);
        mRigWindow->resize(int(kDockWidth), 620);
        mRigWindow->show();
        mRigRoot->setWidth(kDockWidth - 1);
        mRigRoot->setWidth(kDockWidth);
        for (int i = 0; i < 60; ++i) {
            QCoreApplication::processEvents();
            mRigWindow->update();
        }
    }

    void cleanupTestCase() {
        // The root dies before the window it was parented into (the old main's
        // QScopedPointer order), and the model after the scene that binds to it.
        delete mRigCreated;
        mRigCreated = nullptr;
        mRigRoot = nullptr;
        delete mRigWindow;
        mRigWindow = nullptr;
        delete mRigComponent;
        mRigComponent = nullptr;
        delete mCreated;
        mCreated = nullptr;
        mRoot = nullptr;
        delete mWindow;
        mWindow = nullptr;
        delete mComponent;
        mComponent = nullptr;
        delete mEngine;
        mEngine = nullptr;
        delete mIconDir;
        mIconDir = nullptr;
        delete mTheme;
        mTheme = nullptr;
        delete mModel;
        mModel = nullptr;
    }

    void theToolboxNamesEveryToolOnOneRow() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
            // ---- the toolbox -----------------------------------------------------------
            const QVariantList tools = model.tools();
            QList<QQuickItem*> toolButtons;
            for (int i = 0; i < tools.size(); ++i) {
                const QVariantMap entry = tools.at(i).toMap();
                const QString tip = entry.value(QStringLiteral("tip")).toString();
                QQuickItem* button = control(root, tip, QAccessible::Button);
                check(button != nullptr, QStringLiteral("the toolbox has a reachable button named '%1'").arg(tip));
                if (button)
                    toolButtons << button;
            }
            check(toolButtons.size() == 7, QStringLiteral("all seven are named and reachable (%1)").arg(toolButtons.size()));
            if (toolButtons.size() == 7) {
                const qreal firstTop = topOf(toolButtons.first(), root);
                bool oneRow = true;
                for (QQuickItem* button : toolButtons) {
                    if (qAbs(topOf(button, root) - firstTop) > 0.5)
                        oneRow = false;
                }
                check(oneRow, QStringLiteral("all seven tools sit on ONE row at 236px (%1)")
                                  .arg(describeRect(toolButtons.last(), root)));
                check(toolButtons.last()->mapToItem(root, 0, 0).x() + toolButtons.last()->width() <= dockWidth,
                      QStringLiteral("and the seventh ends inside the dock (%1)").arg(describeRect(toolButtons.last(), root)));
                QTextStream(stdout) << "MEASURED  seventh tool: " << describeRect(toolButtons.last(), root) << "\n";
            }
    }

    void theTransformPanelHasNoInteractionSelector() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
            // ---- Transform: one interaction, and the pivot gesture in the toggle's own help --
            //
            // The gesture used to be a muted line under the toggles (a dock is not a manual).
            // It is now the centroid toggle's hover text AND its accessible description, which
            // is the route this asserts: a screen reader never hovers, so a hint that only a
            // pointer can reach would have been a net LOSS. The visible sentence must be gone.
            {
                model.activate(int(ctrl::ToolType_SRT));
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Transform interaction"), QAccessible::ComboBox) == nullptr,
                      QStringLiteral("Transform has no interaction-mode selector"));
                check(visibleControl(root,
                                     QStringLiteral("Hold Alt and drag the origin to edit the pivot."),
                                     QAccessible::StaticText) == nullptr,
                      QStringLiteral("the Transform panel carries no visible pivot sentence (hover help only)"));
                QQuickItem* centroid = control(root, QStringLiteral("Adjust centroid position"), QAccessible::CheckBox);
                check(centroid != nullptr, QStringLiteral("the centroid toggle is published"));
                const QString described = centroid && accessible(centroid)
                                            ? accessible(centroid)->text(QAccessible::Description) : QString();
                check(described.contains(QStringLiteral("Alt-drag the origin")),
                      QStringLiteral("and its description documents the Alt-drag pivot gesture (%1)").arg(described));

                // Group mode: exact group transform status is visible,
                // Rotation/Scale key forcing rows stay enabled with honest
                // descriptions, and Move Centroid mode is not offered.
                model.setSRTGroupMode(true);
                QCoreApplication::processEvents();
                window.update();
                QCoreApplication::processEvents();
                QQuickItem* status = visibleControl(
                    root, QStringLiteral("Multiple layers selected; Alt-drag the pivot"),
                    QAccessible::StaticText);
                check(status != nullptr, QStringLiteral("the group status line is visible and reachable"));
                QQuickItem* rotateRow = control(
                    root, QStringLiteral("Always key Rotation"), QAccessible::CheckBox);
                check(rotateRow != nullptr && rotateRow->isEnabled(),
                      QStringLiteral("Always key Rotation is enabled in group mode"));
                const QString rotateTip = rotateRow && accessible(rotateRow)
                    ? accessible(rotateRow)->text(QAccessible::Description) : QString();
                check(rotateTip.contains(QStringLiteral("Rotation key")),
                      QStringLiteral("the row keeps its real keying explanation (%1)").arg(rotateTip));
                check(!rotateTip.contains(QStringLiteral("Only translation")),
                      QStringLiteral("no stale translation-only restriction remains"));
                QQuickItem* scaleRow = control(
                    root, QStringLiteral("Always key Scale"), QAccessible::CheckBox);
                check(scaleRow != nullptr && scaleRow->isEnabled(),
                      QStringLiteral("Always key Scale is enabled in group mode"));
                model.setSRTGroupMode(false);
                QCoreApplication::processEvents();
                window.update();
                QCoreApplication::processEvents();
                QQuickItem* rotateAgain = visibleControl(
                    root, QStringLiteral("Always key Rotation"), QAccessible::CheckBox);
                check(rotateAgain != nullptr && rotateAgain->isEnabled(),
                      QStringLiteral("leaving group mode keeps Always key Rotation enabled"));
                check(visibleControl(root, QStringLiteral("Multiple layers selected; Alt-drag the pivot"),
                                     QAccessible::StaticText) == nullptr,
                      QStringLiteral("and hides the group status line"));
            }
    }

    void pressingAToolSelectsItAndTheHeadingNamesIt() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
        // The seven reachable toolbox buttons, resolved the way the toolbox case does:
        // this case counts the CHECKED ones, and each case stands on its own.
        QList<QQuickItem*> toolButtons;
        for (const QVariant& entry : model.tools()) {
            if (QQuickItem* button = control(
                    root, entry.toMap().value(QStringLiteral("tip")).toString(), QAccessible::Button))
                toolButtons << button;
        }
            // ---- pressing a tool -------------------------------------------------------
            QQuickItem* boneButton = control(root, QStringLiteral("Bone editor"), QAccessible::Button);
            check(boneButton && press(boneButton), QStringLiteral("the bone editor's button accepts a press"));
            QCoreApplication::processEvents();
            check(model.tool() == int(ctrl::ToolType_Bone), QStringLiteral("pressing it selects the tool in the model"));
            {
                int checked = 0;
                for (QQuickItem* button : toolButtons) {
                    if (button->property("checked").toBool())
                        ++checked;
                }
                check(checked == 1, QStringLiteral("exactly one toolbox button is checked (%1)").arg(checked));
            }
            for (int i = 0; i < 4; ++i) {
                QCoreApplication::processEvents();
                window.update();
            }
            // The panel heading names the tool and is a HEADING, not a second button with the
            // same word: that is what keeps a screen reader (and a probe) able to tell them apart.
            check(control(root, QStringLiteral("Bone editor"), QAccessible::Heading) != nullptr,
                  QStringLiteral("the panel heading names the tool as a heading"));
            check(control(root, QStringLiteral("Bone editor"), QAccessible::Button) == boneButton,
                  QStringLiteral("and the only BUTTON with that name is the toolbox's"));
    }

    void theBoneModeRowFitsOnOneRow() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
        model.activate(int(ctrl::ToolType_Bone));
        QCoreApplication::processEvents();
        window.update();
            // ---- the modes -------------------------------------------------------------
            const QStringList boneModeNames = {
                QStringLiteral("Add bones"), QStringLiteral("Remove bones"), QStringLiteral("Move joints"),
                QStringLiteral("Bind bone to node"), QStringLiteral("Adjust envelope"),
                QStringLiteral("Envelope brush"), QStringLiteral("Paint weights"),
                QStringLiteral("IK constraint")};
            QList<QQuickItem*> modeButtons;
            for (const QString& name : boneModeNames) {
                QQuickItem* button = control(root, name, QAccessible::Button);
                check(button != nullptr, QStringLiteral("the bone editor's mode row publishes '%1'").arg(name));
                if (button)
                    modeButtons << button;
            }
            check(modeButtons.size() == 8, QStringLiteral("all eight modes are named and reachable (%1)").arg(modeButtons.size()));
            // Eight modes on ONE row at 24px buttons (8*24 + 7*2 = 206 inside 212): the
            // IK constraint's eighth slot is what forced the smaller button, not a grid.
            if (modeButtons.size() == 8) {
                const qreal firstTop = topOf(modeButtons[0], root);
                bool oneRow = true;
                bool columns = true;
                for (int i = 0; i < 8; ++i) {
                    oneRow = oneRow && qAbs(topOf(modeButtons[i], root) - firstTop) <= 0.5;
                    const qreal expected = modeButtons[0]->mapToItem(root, 0, 0).x() + 26.0 * i;
                    columns = columns && qAbs(modeButtons[i]->mapToItem(root, 0, 0).x() - expected) <= 0.5;
                }
                check(oneRow, QStringLiteral("the eight modes sit on ONE row"));
                check(columns, QStringLiteral("the eight columns follow the 24+2 grid"));
                check(modeButtons[7]->mapToItem(root, 0, 0).x() + modeButtons[7]->width() <= dockWidth,
                      QStringLiteral("the last mode ends inside the dock (%1)").arg(describeRect(modeButtons[7], root)));
                QTextStream(stdout) << "MEASURED  first mode: " << describeRect(modeButtons[0], root)
                                    << "  last mode: " << describeRect(modeButtons[7], root) << "\n";
            }
    }

    void thePosePresetLibraryShowsAndActs() {
        QVERIFY2(mRigRoot, "the rig panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRigRoot;
        [[maybe_unused]] QQuickWindow& window = *mRigWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
            // ---- the pose preset library -----------------------------------------
            {
                model.activate(int(ctrl::ToolType_Pose));
                QCoreApplication::processEvents();
                model.setPosePresets({QStringLiteral("Rest"), QStringLiteral("Wave")}, true);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Pose preset"), QAccessible::ComboBox) != nullptr,
                      QStringLiteral("the pose library's chooser is up"));
                check(control(root, QStringLiteral("Apply"), QAccessible::Button) != nullptr,
                      QStringLiteral("and its Apply button"));
                check(control(root, QStringLiteral("New pose name"), QAccessible::EditableText) != nullptr,
                      QStringLiteral("and the new-pose name field"));
                check(control(root, QStringLiteral("Key whole pose"), QAccessible::Button) != nullptr,
                      QStringLiteral("and the key-whole-pose action"));
                check(control(root, QStringLiteral("Reset pose"), QAccessible::Button) != nullptr,
                      QStringLiteral("and the reset-pose action"));
                int copyRequests = 0;
                int pasteRequests = 0;
                QObject::connect(&model, &gui::ToolViewModel::poseCopyRequested,
                                 [&]() { ++copyRequests; });
                QObject::connect(&model, &gui::ToolViewModel::posePasteRequested,
                                 [&]() { ++pasteRequests; });
                model.setPoseClipboardState(true, false);
                QCoreApplication::processEvents();
                QQuickItem* copyPose = visibleControl(root, QStringLiteral("Copy pose"), QAccessible::Button);
                QQuickItem* pastePose = visibleControl(root, QStringLiteral("Paste pose"), QAccessible::Button);
                check(copyPose && copyPose->isEnabled() && pastePose && !pastePose->isEnabled(),
                      QStringLiteral("Pose clipboard buttons follow the host's availability"));
                check(copyPose && press(copyPose) && copyRequests == 1,
                      QStringLiteral("Copy pose is a reachable action"));
                model.setPoseClipboardState(true, true);
                QCoreApplication::processEvents();
                check(pastePose && pastePose->isEnabled() && press(pastePose) && pasteRequests == 1,
                      QStringLiteral("and Paste pose becomes reachable after a copy"));
                check(control(root, QStringLiteral("More pose actions"), QAccessible::Button) != nullptr,
                      QStringLiteral("and the pose maintenance menu"));
                QStringList variantNames;
                variantNames << QStringLiteral("Base") << QStringLiteral("Wide");
                model.setRigVariants(variantNames, 0, false);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Rig variants"), QAccessible::Heading) != nullptr,
                      QStringLiteral("the rig-variant group header is an accessible Heading"));
                check(control(root, QStringLiteral("Rig variant"), QAccessible::ComboBox) != nullptr,
                      QStringLiteral("the Pose tool shows the variant switch"));
                check(control(root, QStringLiteral("Key variant"), QAccessible::Button) != nullptr,
                      QStringLiteral("and can key it at the playhead"));
                check(visibleControl(root, QStringLiteral("Duplicate"), QAccessible::Button) == nullptr,
                      QStringLiteral("Pose mode does not edit the rest library"));
                model.activate(int(ctrl::ToolType_Bone));
                QCoreApplication::processEvents();
            }
    }

    void theRigOutlinerShowsAndWiresTheRig() {
        QVERIFY2(mRigRoot, "the rig panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRigRoot;
        [[maybe_unused]] QQuickWindow& window = *mRigWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
        model.activate(int(ctrl::ToolType_Bone));
        QCoreApplication::processEvents();
        window.update();
            // ---- the rig outliner ------------------------------------------------
            // The row model is the host's; the scene draws the names, the selection and
            // the name field, and a row click travels back as a request.
            {
                QStringList variantNames;
                variantNames << QStringLiteral("Base") << QStringLiteral("Wide");
                model.setRigVariants(variantNames, 1, true);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Edit rig variant"), QAccessible::ComboBox) != nullptr,
                      QStringLiteral("the Bone tool shows the rest-variant chooser"));
                check(control(root, QStringLiteral("Rig variant name"), QAccessible::EditableText) != nullptr,
                      QStringLiteral("and the selected variant's name field"));
                check(control(root, QStringLiteral("Duplicate"), QAccessible::Button) != nullptr
                          && control(root, QStringLiteral("Remove"), QAccessible::Button) != nullptr,
                      QStringLiteral("and the library actions"));
                check(visibleControl(root, QStringLiteral("Key variant"), QAccessible::Button) == nullptr,
                      QStringLiteral("Bone mode does not write the animation switch"));
                int duplicateRequests = 0;
                QObject::connect(&model, &gui::ToolViewModel::rigVariantDuplicateRequested,
                                 [&]() { ++duplicateRequests; });
                QQuickItem* duplicate = control(root, QStringLiteral("Duplicate"), QAccessible::Button);
                check(duplicate && press(duplicate), QStringLiteral("the duplicate-variant action accepts a press"));
                check(duplicateRequests == 1, QStringLiteral("and asks the host to duplicate the open rest tree"));

                QVariantList rows;
                QVariantMap hip;
                hip.insert(QStringLiteral("id"), 1);
                hip.insert(QStringLiteral("name"), QStringLiteral("Hip"));
                hip.insert(QStringLiteral("depth"), 0);
                hip.insert(QStringLiteral("selected"), true);
                hip.insert(QStringLiteral("ikDriven"), false);
                hip.insert(QStringLiteral("displayEditable"), true);
                rows.append(hip);
                QVariantMap thigh = hip;
                thigh.insert(QStringLiteral("id"), 2);
                thigh.insert(QStringLiteral("name"), QStringLiteral("Thigh"));
                thigh.insert(QStringLiteral("depth"), 1);
                thigh.insert(QStringLiteral("selected"), false);
                thigh.insert(QStringLiteral("ikDriven"), true);
                thigh.insert(QStringLiteral("ikUnreachable"), true);
                thigh.insert(QStringLiteral("ikText"), QStringLiteral("IK!"));
                rows.append(thigh);
                int rowSelectRequests = 0;
                int rowRangeRequests = 0;
                QObject::connect(&model, &gui::ToolViewModel::boneSelectRequested,
                                 [&](int, bool) { ++rowSelectRequests; });
                QObject::connect(&model, &gui::ToolViewModel::boneSelectRangeRequested,
                                 [&](int, bool) { ++rowRangeRequests; });
                int hiddenBoneId = 0;
                bool hiddenValue = false;
                int lockedBoneId = 0;
                bool lockedValue = false;
                int showAllRequests = 0;
                int unlockAllRequests = 0;
                int hideUnselectedRequests = 0;
                QObject::connect(&model, &gui::ToolViewModel::boneHideUnselectedRequested,
                                 [&]() { ++hideUnselectedRequests; });
                QObject::connect(&model, &gui::ToolViewModel::boneShowAllRequested,
                                 [&]() { ++showAllRequests; });
                QObject::connect(&model, &gui::ToolViewModel::boneUnlockAllRequested,
                                 [&]() { ++unlockAllRequests; });
                QObject::connect(&model, &gui::ToolViewModel::boneVisibilityRequested,
                                 [&](int aId, bool aHidden) { hiddenBoneId = aId; hiddenValue = aHidden; });
                QObject::connect(&model, &gui::ToolViewModel::boneLockRequested,
                                 [&](int aId, bool aLocked) { lockedBoneId = aId; lockedValue = aLocked; });
                model.setBoneRows(rows, 1);
                QCoreApplication::processEvents();
                window.update();
                QQuickItem* rigList = nullptr;
                for (QQuickItem* candidate : root->findChildren<QQuickItem*>(QStringLiteral("rigList"))) {
                    if (candidate->window() == &window) {
                        rigList = candidate;
                        break;
                    }
                }
                check(rigList && rigList->property("focus").toBool()
                      && rigList->property("activeFocusOnTab").toBool(),
                      QStringLiteral("the rig outliner is keyboard focusable"));
                if (rigList) {
                    window.resize(236, 2000);
                    root->setHeight(2000);
                    for (int i = 0; i < 4; ++i) {
                        QCoreApplication::processEvents();
                        window.update();
                    }
                    rigList->setProperty("currentIndex", 0);
                    rigList->forceActiveFocus();
                    QTest::keyClick(&window, Qt::Key_Down);
                    QCoreApplication::processEvents();
                    check(rigList->property("currentIndex").toInt() == 1,
                          QStringLiteral("Down moves the keyboard focus row"));
                    QTest::keyClick(&window, Qt::Key_Return);
                    QCoreApplication::processEvents();
                    check(rowSelectRequests == 1,
                          QStringLiteral("Enter selects the focused rig row"));
                    QTest::keyClick(&window, Qt::Key_Return, Qt::ShiftModifier);
                    QCoreApplication::processEvents();
                    check(rowRangeRequests == 1,
                          QStringLiteral("Shift+Enter requests an inclusive range"));
                    window.resize(236, 620);
                    root->setHeight(620);
                    QCoreApplication::processEvents();
                }
                QQuickItem* hipRow = visibleControl(root, QStringLiteral("Hip"), QAccessible::ListItem);
                check(hipRow && press(hipRow), QStringLiteral("a rig row exposes an accessibility press action"));
                check(rowSelectRequests == 2, QStringLiteral("and that press asks the host to select the bone"));
                check(control(root, QStringLiteral("Hip"), QAccessible::ListItem) != nullptr,
                      QStringLiteral("the rig outliner draws a named row"));
                check(control(root, QStringLiteral("Thigh"), QAccessible::ListItem) != nullptr,
                      QStringLiteral("and its child row"));
                check(visibleControl(root, QStringLiteral("IK target unreachable"), QAccessible::StaticText)
                          != nullptr,
                      QStringLiteral("an unreachable IK target is named in the outliner"));
                QQuickItem* hideHip = visibleControl(root, QStringLiteral("Hide Hip"), QAccessible::Button);
                QQuickItem* lockThigh = visibleControl(root, QStringLiteral("Lock Thigh"), QAccessible::Button);
                check(hideHip && press(hideHip) && hiddenBoneId == 1 && hiddenValue,
                      QStringLiteral("the outliner visibility button is reachable and asks the host to hide its bone"));
                check(lockThigh && press(lockThigh) && lockedBoneId == 2 && lockedValue,
                      QStringLiteral("the outliner lock button is reachable and asks the host to lock its bone"));
                QQuickItem* hideUnselected = visibleControl(root, QStringLiteral("Hide unselected"), QAccessible::Button);
                check(hideUnselected && press(hideUnselected) && hideUnselectedRequests == 1,
                      QStringLiteral("Hide unselected is reachable and asks the host for one bulk command"));
                {
                    QVariantList displayRows = rows;
                    QVariantMap hiddenHip = displayRows.at(0).toMap();
                    hiddenHip.insert(QStringLiteral("hidden"), true);
                    displayRows[0] = hiddenHip;
                    QVariantMap lockedThigh = displayRows.at(1).toMap();
                    lockedThigh.insert(QStringLiteral("locked"), true);
                    displayRows[1] = lockedThigh;
                    model.setBoneRows(displayRows, 1);
                    QCoreApplication::processEvents();
                    window.update();
                    QQuickItem* showAll = visibleControl(root, QStringLiteral("Show all bones"), QAccessible::Button);
                    QQuickItem* unlockAll = visibleControl(root, QStringLiteral("Unlock all bones"), QAccessible::Button);
                    check(showAll && press(showAll) && showAllRequests == 1,
                          QStringLiteral("Show all is reachable when the rig has hidden bones"));
                    check(unlockAll && press(unlockAll) && unlockAllRequests == 1,
                          QStringLiteral("Unlock all is reachable when the rig has locked bones"));
                    model.setBoneRows(rows, 1);
                    QCoreApplication::processEvents();
                    window.update();
                }
                check(control(root, QStringLiteral("Bone name"), QAccessible::EditableText) != nullptr,
                      QStringLiteral("the selected bone's name field is up"));
                check(model.boneName() == QStringLiteral("Hip"),
                      QStringLiteral("the field is bound to the selected row's name"));
                int restPositionComponent = -1;
                double restRotationValue = 0.0;
                int envelopeEnd = -1;
                int envelopeComponent = -1;
                QObject::connect(&model, &gui::ToolViewModel::boneEnvelopeRequested,
                                 [&](int aEnd, int aComponent, double) {
                                     envelopeEnd = aEnd;
                                     envelopeComponent = aComponent;
                                 });
                QObject::connect(&model, &gui::ToolViewModel::boneRestPositionRequested,
                                 [&](int aComponent, double) { restPositionComponent = aComponent; });
                QObject::connect(&model, &gui::ToolViewModel::boneRestRotationRequested,
                                 [&](double aValue) { restRotationValue = aValue; });
                model.setBoneRestState(true, 12.0, -4.0, 30.0);
                QCoreApplication::processEvents();
                window.update();
                check(visibleControl(root, QStringLiteral("Position X"), QAccessible::SpinBox) != nullptr
                      && visibleControl(root, QStringLiteral("Position Y"), QAccessible::SpinBox) != nullptr
                      && visibleControl(root, QStringLiteral("Rotation"), QAccessible::SpinBox) != nullptr,
                      QStringLiteral("the Bone tool shows precise rest Position and Rotation fields"));
                QQuickItem* restX = visibleControl(root, QStringLiteral("Position X"), QAccessible::SpinBox);
                QQuickItem* restY = visibleControl(root, QStringLiteral("Position Y"), QAccessible::SpinBox);
                QQuickItem* restRotation = visibleControl(root, QStringLiteral("Rotation"), QAccessible::SpinBox);
                check(restX && restY && restRotation
                      && std::abs(restY->mapToItem(root, 0, 0).y() - restX->mapToItem(root, 0, 0).y() - 28.0) < 0.5
                      && std::abs(restRotation->mapToItem(root, 0, 0).y() - restY->mapToItem(root, 0, 0).y() - 28.0) < 0.5,
                      QStringLiteral("the rest transform rows stack without overlapping the outliner"));
                check(restX && setValue(restX, 18.0) && restPositionComponent == 0,
                      QStringLiteral("Position X requests a world-axis edit"));
                check(restRotation && setValue(restRotation, 45.0) && restRotationValue == 45.0,
                      QStringLiteral("Rotation requests a local-angle edit"));
                model.setBoneEnvelopeState(true, 10.0, 5.0, 20.0, 8.0);
                QCoreApplication::processEvents();
                window.update();
                check(visibleControl(root, QStringLiteral("Start width"), QAccessible::SpinBox) != nullptr
                      && visibleControl(root, QStringLiteral("Start height"), QAccessible::SpinBox) != nullptr
                      && visibleControl(root, QStringLiteral("End width"), QAccessible::SpinBox) != nullptr
                      && visibleControl(root, QStringLiteral("End height"), QAccessible::SpinBox) != nullptr,
                      QStringLiteral("the Bone tool shows all four numeric envelope radii"));
                QQuickItem* endWidth = visibleControl(root, QStringLiteral("End width"), QAccessible::SpinBox);
                check(endWidth && setValue(endWidth, 28.0)
                      && envelopeEnd == 1 && envelopeComponent == 0,
                      QStringLiteral("End width requests the end-width envelope edit"));
                model.setBoneRestState(false, 0.0, 0.0, 0.0);
                model.setBoneEnvelopeState(false, 0.0, 0.0, 0.0, 0.0);
                QCoreApplication::processEvents();
                // The display toggles stay on the Tools tool panel; the rig
                // fields and outliner are in the Rig dock. Make the Tools window
                // the active one again (the Rig window was shown after it).
                mWindow->requestActivate();
                QCoreApplication::processEvents();
                QQuickItem* boneConstraints = visibleControl(
                    mRoot, QStringLiteral("Show constraints"), QAccessible::CheckBox);
                // The row is one focus stop and Space is Qt's own activation, so a
                // keyboard user reaches the same write a press does.
                check(boneConstraints
                      && QMetaObject::invokeMethod(boneConstraints, "forceActiveFocus")
                      && boneConstraints->hasActiveFocus(),
                      QStringLiteral("the constraint toggle takes the keyboard"));
                QTest::keyClick(mWindow, Qt::Key_Space);
                QCoreApplication::processEvents();
                check(!model.boneParam().showConstraints,
                      QStringLiteral("Space hides the constraint overlay"));
                check(visibleControl(mRoot, QStringLiteral("Onion skin"), QAccessible::CheckBox) == nullptr,
                      QStringLiteral("Bone does not offer animation onion skin"));

                int rigIssueRequests = 0;
                QObject::connect(&model, &gui::ToolViewModel::rigIssueSelected,
                                 [&](int) { ++rigIssueRequests; });
                model.setRigHealth(true, QVariantList());
                QCoreApplication::processEvents();
                window.update();
                check(visibleControl(root, QStringLiteral("Rig valid"), QAccessible::StaticText) != nullptr,
                      QStringLiteral("a healthy rig publishes its status"));
                QVariantMap brokenIk;
                brokenIk.insert(QStringLiteral("severity"), QStringLiteral("error"));
                brokenIk.insert(QStringLiteral("message"), QStringLiteral("Broken IK target"));
                brokenIk.insert(QStringLiteral("boneId"), 1);
                model.setRigHealth(true, QVariantList{brokenIk});
                for (int i = 0; i < 4; ++i) {
                    QCoreApplication::processEvents();
                    window.update();
                }
                QQuickItem* issueControl = visibleControl(
                    root, QStringLiteral("Broken IK target"), QAccessible::Button
                );
                check(issueControl && press(issueControl), QStringLiteral("a rig issue is a reachable control"));
                check(rigIssueRequests == 1, QStringLiteral("and pressing it asks to select its bone"));
                model.setRigHealth(false, QVariantList());
                model.setLegacyRigState(true, 3);
                QCoreApplication::processEvents();
                window.update();
                check(visibleControl(root, QStringLiteral("Legacy multi-pose rig"), QAccessible::StaticText)
                          != nullptr,
                      QStringLiteral("a legacy multi-pose rig publishes guidance"));
                model.setLegacyRigState(false, 0);
                thigh.insert(QStringLiteral("selected"), true);
                rows[1] = thigh;
                model.setBoneRows(rows, 1);

                model.activate(int(ctrl::ToolType_Pose));
                model.setRigVariants(variantNames, 1, false);
                for (int i = 0; i < 6; ++i) {
                    QCoreApplication::processEvents();
                    window.update();
                }
                check(visibleControl(root, QStringLiteral("Hip"), QAccessible::ListItem) != nullptr,
                      QStringLiteral("the Pose tool shows the same named rig outliner"));
                check(visibleControl(root, QStringLiteral("Bone name"), QAccessible::EditableText) == nullptr,
                      QStringLiteral("but does not edit rest-bone names"));
                check(visibleControl(root, QStringLiteral("Key variant"), QAccessible::Button) != nullptr,
                      QStringLiteral("and offers the animation variant switch instead of rest editing"));
                QQuickItem* poseConstraints = visibleControl(
                    mRoot, QStringLiteral("Show constraints"), QAccessible::CheckBox);
                check(poseConstraints && press(poseConstraints) && !model.poseParam().showConstraints,
                      QStringLiteral("the Pose panel owns a separate constraint overlay toggle"));
                QQuickItem* onionSkin = visibleControl(mRoot, QStringLiteral("Onion skin"), QAccessible::CheckBox);
                check(onionSkin && press(onionSkin) && model.onionSkin(),
                      QStringLiteral("the Pose panel can enable onion skin"));
                for (int i = 0; i < 6; ++i) {
                    QCoreApplication::processEvents();
                    window.update();
                }
                QQuickItem* previousGhosts = visibleControl(mRoot, QStringLiteral("Previous"), QAccessible::SpinBox);
                check(previousGhosts && setValue(previousGhosts, 3.0) && model.onionSkinBefore() == 3,
                      QStringLiteral("and the previous-frame ghost count is editable"));
                int poseChannelRequests = 0;
                QObject::connect(&model, &gui::ToolViewModel::poseBoneChannelRequested,
                                 [&](int, double) { ++poseChannelRequests; });
                model.setPoseBoneState(true, QStringLiteral("Hip"), true, true, 30.0, 4.0, -2.0, 1.5, 0.75);
                model.setPoseIkWeightState(true, 0.35);
                for (int i = 0; i < 4; ++i) {
                    QCoreApplication::processEvents();
                    window.update();
                }
                QQuickItem* poseRotation = visibleControl(root, QStringLiteral("Rotation"), QAccessible::SpinBox);
                check(poseRotation && setValue(poseRotation, 45.0),
                      QStringLiteral("the selected pose bone has a writable Rotation field"));
                check(poseChannelRequests == 1, QStringLiteral("and the field asks the host for a channel edit"));
                QQuickItem* poseIkWeight = visibleControl(root, QStringLiteral("IK Weight"), QAccessible::SpinBox);
                check(poseIkWeight && setValue(poseIkWeight, 60.0)
                      && std::abs(model.poseIkWeight() - 0.6) < 1e-6 && poseChannelRequests == 2,
                      QStringLiteral("the IK effector has a writable FK/IK weight field"));
                check(visibleControl(root, QStringLiteral("Position X"), QAccessible::SpinBox) != nullptr
                          && visibleControl(root, QStringLiteral("Scale Y"), QAccessible::SpinBox) != nullptr,
                      QStringLiteral("the precise position and scale fields are present"));
                QQuickItem* selectionHint = nullptr;
                for (QQuickItem* candidate : root->findChildren<QQuickItem*>(QStringLiteral("poseSelectionHint"))) {
                    if (candidate->window() == &window) {
                        selectionHint = candidate;
                        break;
                    }
                }
                check(selectionHint && selectionHint->isVisible()
                      && selectionHint->property("text").toString().contains(QStringLiteral("selected"))
                      && selectionHint->property("text").toString().contains(QStringLiteral("Ctrl-click")),
                      QStringLiteral("the Pose panel explains multi-selection and its primary-bone fields"));
                model.setPoseBoneState(false, QString(), false, false, 0.0, 0.0, 0.0, 1.0, 1.0);
                model.setPoseIkWeightState(false, 1.0);
                model.activate(int(ctrl::ToolType_Bone));
                model.setRigVariants(variantNames, 1, true);
                for (int i = 0; i < 6; ++i) {
                    QCoreApplication::processEvents();
                    window.update();
                }

                int renameRequests = 0;
                QObject::connect(&model, &gui::ToolViewModel::boneRenameRequested,
                                 [&](const QString&) { ++renameRequests; });
                if (QQuickItem* field = control(root, QStringLiteral("Bone name"), QAccessible::EditableText)) {
                    field->setProperty("text", QStringLiteral("Pelvis"));
                    QMetaObject::invokeMethod(field, "editingFinished");
                    check(renameRequests == 1, QStringLiteral("the field's commit asks the host to rename"));
                }

                // The selected bone's limit section appears with the host's state; the
                // fields stay laid out and disabled while the toggle is off.
                model.setBoneLimitState(true, true, -30.0, 45.0);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Rotate limit"), QAccessible::CheckBox) != nullptr,
                      QStringLiteral("the selected bone's rotate-limit toggle is up"));
                check(control(root, QStringLiteral("Min"), QAccessible::StaticText) != nullptr
                          && control(root, QStringLiteral("Max"), QAccessible::StaticText) != nullptr,
                      QStringLiteral("and both range labels"));

                QVariantList followBones;
                QVariantMap followHip;
                followHip.insert(QStringLiteral("id"), 1);
                followHip.insert(QStringLiteral("name"), QStringLiteral("Hip"));
                followBones.append(followHip);
                model.setBoneCopyState(true, 1, 1.0, 0.0, followBones);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Follow target"), QAccessible::ComboBox) != nullptr,
                      QStringLiteral("the selected bone's follow chooser is up"));
                model.setBoneIkState(true, 1, followBones);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("IK target"), QAccessible::ComboBox) != nullptr,
                      QStringLiteral("the selected effector has a precise IK target chooser"));
                model.setBoneIkState(false, 0, QVariantList());
                QCoreApplication::processEvents();
                window.update();
                model.setBoneIkPoleState(true, 1, followBones);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("IK pole target"), QAccessible::ComboBox) != nullptr,
                      QStringLiteral("a constrained bone shows its IK pole chooser"));
                model.setBoneParentState(true, 1, followBones);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Parent bone"), QAccessible::ComboBox) != nullptr,
                      QStringLiteral("the selected bone's parent chooser is up"));
                model.setBoneSocketState(true, true);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Socket selection"), QAccessible::Button) != nullptr,
                      QStringLiteral("the selected bone's socket action is up"));
                model.setBoneDuplicateState(true);
                QCoreApplication::processEvents();
                window.update();
                check(control(root, QStringLiteral("Duplicate bone"), QAccessible::Button) != nullptr,
                      QStringLiteral("and the duplicate-bone action"));
            }
    }

    void theModeButtonsAndTheirGlyphs() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
        model.activate(int(ctrl::ToolType_Bone));
        model.setMode(ctrl::BoneEditMode_PaintInfl);
        QCoreApplication::processEvents();
        window.update();
            // The glyphs say what each mode does. Adjust is the envelope RANGE (broadcast),
            // Envelope brush is a brush qualified by that same range (the small badge is the
            // range simplified for 18px), and the PLAIN brush is weights. The envelope brush is
            // the qualified variant; the unqualified brush is the canonical weight paint.
            {
                const QVariantList modes = model.modes();
                check(modes.size() == 8, QStringLiteral("the model publishes the eight mode entries"));
                if (modes.size() == 8) {
                    const QString adjustIcon = modes.at(4).toMap().value(QStringLiteral("icon")).toString();
                    const QString inflIcon = modes.at(5).toMap().value(QStringLiteral("icon")).toString();
                    const QString weightsIcon = modes.at(6).toMap().value(QStringLiteral("icon")).toString();
                    check(adjustIcon == QStringLiteral("envelope") && inflIcon == QStringLiteral("paint-envelope")
                              && weightsIcon == QStringLiteral("paint-brush"),
                          QStringLiteral("the field row: range, qualified brush, plain brush (%1, %2, %3)")
                              .arg(adjustIcon, inflIcon, weightsIcon));
                    check(inflIcon != weightsIcon, QStringLiteral("the envelope brush and the weight brush are not the same glyph"));
                    int plainBrushes = 0;
                    for (const QVariant& mode : modes) {
                        if (mode.toMap().value(QStringLiteral("icon")).toString() == QStringLiteral("paint-brush")) {
                            ++plainBrushes;
                        }
                    }
                    check(plainBrushes == 1,
                          QStringLiteral("exactly one plain brush, and it is weights (%1)").arg(plainBrushes));
                    check(weightsIcon != QStringLiteral("drop"), QStringLiteral("the weights mode is not the opacity droplet"));
                }
                QQuickItem* weightsButton = control(root, QStringLiteral("Paint weights"), QAccessible::Button);
                QQuickItem* inflButton = control(root, QStringLiteral("Envelope brush"), QAccessible::Button);
                bool weightsGlyph = false;
                bool influenceGlyph = false;
                if (weightsButton) {
                    QList<QQuickItem*> items;
                    collectItems(weightsButton, items);
                    for (QQuickItem* item : items) {
                        if (item->property("source").toString().contains(QStringLiteral("paint-brush.svg"))) {
                            weightsGlyph = true;
                        }
                    }
                }
                if (inflButton) {
                    QList<QQuickItem*> items;
                    collectItems(inflButton, items);
                    for (QQuickItem* item : items) {
                        if (item->property("source").toString().contains(QStringLiteral("paint-envelope.svg"))) {
                            influenceGlyph = true;
                        }
                    }
                }
                check(weightsGlyph, QStringLiteral("the Paint weights button resolves the plain brush glyph"));
                check(influenceGlyph, QStringLiteral("the Envelope brush button resolves the range-qualified brush"));
            }
            // The caption names the mode: at this point it is "Add bones", not the mode the
            // heading would show after a switch.
            check(control(root, QStringLiteral("Add bones"), QAccessible::Heading) == nullptr,
                  QStringLiteral("the caption is not a heading (the heading names the TOOL)"));
            QQuickItem* paintInfl = control(root, QStringLiteral("Envelope brush"), QAccessible::Button);
            check(paintInfl && press(paintInfl), QStringLiteral("the Envelope brush mode button accepts a press"));
            QCoreApplication::processEvents();
            check(model.modeIndex() == int(ctrl::BoneEditMode_PaintInfl), QStringLiteral("and writes the model's mode"));
            {
                QQuickItem* paintWeights = control(root, QStringLiteral("Paint weights"), QAccessible::Button);
                check(paintWeights && press(paintWeights), QStringLiteral("the Paint weights mode button accepts a press"));
                QCoreApplication::processEvents();
                check(model.modeIndex() == 6, QStringLiteral("and writes the weights mode (the seventh row entry)"));
                check(model.modeName() == QStringLiteral("Paint weights"), QStringLiteral("the heading names the weights mode"));
                // Back to the envelope brush for the shared brush rows the rest of this gate
                // reads. The panel is rebuilt when the row set changes, so this is a fresh
                // button, not the pointer from the previous mode.
                QQuickItem* paintInflAgain = control(root, QStringLiteral("Envelope brush"), QAccessible::Button);
                check(paintInflAgain && press(paintInflAgain), QStringLiteral("Envelope brush can be pressed again"));
                QCoreApplication::processEvents();
                check(model.modeIndex() == int(ctrl::BoneEditMode_PaintInfl), QStringLiteral("and restores the envelope mode"));

                // The VALUE row is the one explicit parameter: size/hardness are the
                // footprint and flow the rate, so the old direction toggles are gone.
                QQuickItem* valueField = visibleControl(root, QStringLiteral("Value"), QAccessible::SpinBox);
                check(valueField != nullptr, QStringLiteral("the envelope brush publishes a Value field"));
                if (valueField) {
                    check(setValue(valueField, 123.0), QStringLiteral("the Value field accepts a write"));
                    QCoreApplication::processEvents();
                    check(qAbs(model.envelopeValue() - 123.0) < 0.001,
                          QStringLiteral("and the value lands on the model (%1)").arg(model.envelopeValue()));
                }
            }
    }

    void theBrushFieldsAreRealEditPaths() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
        model.activate(int(ctrl::ToolType_Bone));
        model.setMode(ctrl::BoneEditMode_PaintInfl);
        QCoreApplication::processEvents();
        window.update();
            // ---- the brush's numeric fields are real edit paths ------------------------
            // The group header is the kit's SectionLabel: a Heading with the text's
            // own name, not an anonymous muted run.
            check(control(root, QStringLiteral("Brush"), QAccessible::Heading) != nullptr,
                  QStringLiteral("the brush group header is an accessible Heading"));
            QQuickItem* sizeField = visibleControl(root, QStringLiteral("Size"), QAccessible::SpinBox);
            check(sizeField != nullptr, QStringLiteral("the brush's Size row publishes a SpinBox named 'Size'"));
            if (sizeField) {
                const double before = model.brush()->radius();
                check(setValue(sizeField, 137.0), QStringLiteral("its value interface accepts a write"));
                QCoreApplication::processEvents();
                check(qAbs(model.brush()->radius() - 137.0) < 0.001,
                      QStringLiteral("and the write lands on the brush (%1 -> %2)")
                          .arg(before).arg(model.brush()->radius()));
            }
            // the percentages are shown as 0..100 and stored as 0..1
            QQuickItem* hardnessField = visibleControl(root, QStringLiteral("Hardness"), QAccessible::SpinBox);
            check(hardnessField != nullptr, QStringLiteral("the Hardness row publishes its field"));
            if (hardnessField) {
                check(setValue(hardnessField, 25.0), QStringLiteral("Hardness accepts a percentage"));
                check(qAbs(model.brush()->hardness() - 0.25) < 0.001,
                      QStringLiteral("and stores it as a fraction (%1)").arg(model.brush()->hardness()));
            }
    }

    void theFfDSmoothBrushNamesItsStrength() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
            // The Smooth mode is a real mode button and its shared Flow value is
            // labelled Strength (with its pressure toggle) instead of offering a
            // second slider for the same per-stamp amount.
            model.activate(int(ctrl::ToolType_FFD));
            for (int i = 0; i < 12; ++i) {
                QCoreApplication::processEvents();
                window.update();
            }
            QQuickItem* smoothButton = control(root, QStringLiteral("Smooth deformations"), QAccessible::Button);
            check(smoothButton != nullptr, QStringLiteral("Smooth deformations is a reachable mode button"));
            check(smoothButton && press(smoothButton), QStringLiteral("the Smooth mode button accepts a press"));
            for (int i = 0; i < 12; ++i) {
                QCoreApplication::processEvents();
                window.update();
            }
            check(model.modeIndex() == 2, QStringLiteral("pressing it selects Smooth (%1)").arg(model.modeIndex()));
            QQuickItem* strengthField = visibleControl(root, QStringLiteral("Strength"), QAccessible::SpinBox);
            check(strengthField != nullptr, QStringLiteral("Smooth labels the shared Flow row Strength"));
            check(visibleControl(root, QStringLiteral("Flow"), QAccessible::SpinBox) == nullptr,
                  QStringLiteral("and does not show a second Flow row beside it"));
            check(visibleControl(root, QStringLiteral("Pressure strength"), QAccessible::CheckBox) != nullptr,
                  QStringLiteral("the pressure toggle follows the Strength label"));
            if (strengthField) {
                check(setValue(strengthField, 37.0), QStringLiteral("Strength accepts a percentage"));
                QCoreApplication::processEvents();
                check(qAbs(model.brush()->flow() - 0.37) < 0.001,
                      QStringLiteral("and writes the shared brush flow (%1)").arg(model.brush()->flow()));
            }
    }

    void theFfdEditPointsPanelExposesItsStateAndActions() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        model.activate(int(ctrl::ToolType_FFD));
        model.setMode(0);
        ctrl::FFDViewState state;
        state.hasTreeSelection = true;
        state.ready = true;
        state.targetCount = 1;
        state.targetName = QStringLiteral("Hip");
        state.frame = 12;
        state.editingKey = false;
        state.selectedPoints = 0;
        state.activeIsImageGrid = true;
        state.imageSpacing = 16;
        state.canResetSelected = false;
        state.canResetDeformation = false;
        model.setFFDState(state);
        for (int i = 0; i < 12; ++i) {
            QCoreApplication::processEvents();
            window.update();
        }
        check(visibleControl(root, QStringLiteral("Target: Hip"), QAccessible::StaticText) != nullptr,
              QStringLiteral("the FFD Edit points panel names its target"));
        check(visibleControl(root, QStringLiteral("Drag creates an FFD key at frame 12"),
                             QAccessible::StaticText) != nullptr,
              QStringLiteral("and states that a drag creates the frame's FFD key"));
        check(visibleControl(root, QStringLiteral("0 points selected"),
                             QAccessible::StaticText) != nullptr,
              QStringLiteral("and shows the empty selection count"));
        QQuickItem* selectAll = visibleControl(root, QStringLiteral("Select all"), QAccessible::Button);
        check(selectAll != nullptr, QStringLiteral("Select all is a reachable action"));
        QQuickItem* clear = visibleControl(root, QStringLiteral("Clear"), QAccessible::Button);
        check(clear != nullptr && !clear->isEnabled(),
              QStringLiteral("Clear is reachable but disabled with no selection"));
        check(visibleControl(root, QStringLiteral("Selection shape"), QAccessible::ComboBox) != nullptr,
              QStringLiteral("the Box/Lasso Shape selector is present"));
        QQuickItem* falloff = visibleControl(root, QStringLiteral("Falloff"), QAccessible::CheckBox);
        check(falloff != nullptr, QStringLiteral("the Falloff toggle is present"));
        check(visibleControl(root, QStringLiteral("Radius"), QAccessible::SpinBox) != nullptr
                  && visibleControl(root, QStringLiteral("Hardness"), QAccessible::SpinBox) != nullptr,
              QStringLiteral("Radius and Hardness are shown while Falloff is on"));
        QQuickItem* spacing = visibleControl(root, QStringLiteral("Spacing"), QAccessible::SpinBox);
        check(spacing != nullptr, QStringLiteral("the image grid exposes its Spacing field"));
        int requestedSpacing = -1;
        int resetSelected = 0;
        int resetDeformation = 0;
        QObject::connect(&model, &gui::ToolViewModel::ffdSpacingRequested,
                         [&](int aValue) { requestedSpacing = aValue; });
        QObject::connect(&model, &gui::ToolViewModel::ffdResetSelectedRequested,
                         [&]() { ++resetSelected; });
        QObject::connect(&model, &gui::ToolViewModel::ffdResetDeformationRequested,
                         [&]() { ++resetDeformation; });
        if (spacing) {
            check(setValue(spacing, 24.0), QStringLiteral("Spacing accepts a write"));
            QCoreApplication::processEvents();
            check(requestedSpacing == 24,
                  QStringLiteral("and asks the host to change the spacing (%1)").arg(requestedSpacing));
        }
        QQuickItem* resetSelBtn = visibleControl(root, QStringLiteral("Reset selected points"),
                                                QAccessible::Button);
        QQuickItem* resetDefBtn = visibleControl(root, QStringLiteral("Reset deformation"),
                                                QAccessible::Button);
        check(resetSelBtn != nullptr && !resetSelBtn->isEnabled(),
              QStringLiteral("Reset selected points is disabled when there is nothing to reset"));
        check(resetDefBtn != nullptr && !resetDefBtn->isEnabled(),
              QStringLiteral("Reset deformation is disabled when there is nothing to reset"));
        state.editingKey = true;
        state.selectedPoints = 1;
        state.canResetSelected = true;
        state.canResetDeformation = true;
        model.setFFDState(state);
        for (int i = 0; i < 12; ++i) {
            QCoreApplication::processEvents();
            window.update();
        }
        check(visibleControl(root, QStringLiteral("Editing FFD key at frame 12"),
                             QAccessible::StaticText) != nullptr,
              QStringLiteral("the key row updates to editing an existing key"));
        check(visibleControl(root, QStringLiteral("1 point selected"), QAccessible::StaticText) != nullptr,
              QStringLiteral("and the singular selection count is shown"));
        resetSelBtn = visibleControl(root, QStringLiteral("Reset selected points"), QAccessible::Button);
        resetDefBtn = visibleControl(root, QStringLiteral("Reset deformation"), QAccessible::Button);
        check(resetSelBtn != nullptr && resetSelBtn->isEnabled() && press(resetSelBtn),
              QStringLiteral("Reset selected points is reachable and asks the host"));
        check(resetDefBtn != nullptr && resetDefBtn->isEnabled() && press(resetDefBtn),
              QStringLiteral("Reset deformation is reachable and asks the host"));
        check(resetSelected == 1 && resetDeformation == 1,
              QStringLiteral("both reset requests reached the host"));
        model.setMode(0);
        model.setFFDFalloff(false);
        for (int i = 0; i < 12; ++i) {
            QCoreApplication::processEvents();
            window.update();
        }
        check(visibleControl(root, QStringLiteral("Radius"), QAccessible::SpinBox) == nullptr
                  && visibleControl(root, QStringLiteral("Hardness"), QAccessible::SpinBox) == nullptr,
              QStringLiteral("turning Falloff off hides Radius and Hardness"));
        check(visibleControl(root, QStringLiteral("Spacing"), QAccessible::SpinBox) != nullptr,
              QStringLiteral("and leaves the grid Spacing field"));
    }

    void theMaskTargetIsDerivedOrExplained() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
            // ---- the mask: a derived Target row, or an explained empty state -------------
            QQuickItem* maskButton = control(root, QStringLiteral("Mask paint"), QAccessible::Button);
            check(maskButton && press(maskButton), QStringLiteral("the mask tool's button accepts a press"));
            QCoreApplication::processEvents();
            check(model.tool() == int(ctrl::ToolType_Mask), QStringLiteral("the mask tool is up"));
            // Opacity is offered EXACTLY where the target reads it: the mask brush (MaskEditor
            // multiplies its stamp by brush.opacity). It is not a brush row for the bone, pose or
            // FFD brushes, which never read it - the reported "why is there no opacity?".
            check(model.opacityVisible(), QStringLiteral("the mask brush offers its Opacity row"));
            check(control(root, QStringLiteral("Mask"), QAccessible::Heading) != nullptr,
                  QStringLiteral("the heading names the TOOL, not a field caption"));
            // With no document context the chooser cannot invent a target. The panel must not
            // draw a brush that would silently no-op: it says what is missing instead.
            check(visibleControl(root, QStringLiteral("Select a layer to paint a mask."),
                                 QAccessible::StaticText) != nullptr,
                  QStringLiteral("no context: the empty state explains the missing layer"));
            check(visibleControl(root, QStringLiteral("Wave Deform amount"), QAccessible::ComboBox) == nullptr,
                  QStringLiteral("and no field is offered before there is a target"));
            check(visibleControl(root, QStringLiteral("Size"), QAccessible::SpinBox) == nullptr,
                  QStringLiteral("the brush rows are hidden while nothing is paintable"));

            // The host derives the real target set. The panel must show the one Target
            // control, the Value row and the brush, and the list must contain only the
            // fields the host says are paintable.
            QVector<gui::MaskField> fields;
            fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_HSV,
                                         core::FilterMaskChannel_Amount, QStringLiteral("HSV amount")});
            fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_Wave,
                                         core::FilterMaskChannel_Amount, QStringLiteral("Wave Deform amount")});
            fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_Wave,
                                         core::FilterMaskChannel_TimeOffset,
                                         QStringLiteral("Wave Deform time offset")});
            fields.append(gui::MaskField{ctrl::MaskTargetKind_LayerMask, core::TimeKeyType_TERM,
                                         core::FilterMaskChannel_Amount, QStringLiteral("Layer mask")});
            model.setMaskFields(fields, QString());
            for (int i = 0; i < 8; ++i) {
                QCoreApplication::processEvents();
                window.update();
            }
            check(visibleControl(root, QStringLiteral("Wave Deform amount"), QAccessible::ComboBox) != nullptr,
                  QStringLiteral("a real target set shows the one Target chooser"));
            check(visibleControl(root, QStringLiteral("Value"), QAccessible::SpinBox) != nullptr,
                  QStringLiteral("and the value row is offered"));
            check(visibleControl(root, QStringLiteral("Size"), QAccessible::SpinBox) != nullptr,
                  QStringLiteral("and the brush is offered"));
            // The combo and the numeric field are the same control height. In a RowLayout
            // `height` does not size an item; the combo used to keep its 28px dialog height
            // while the fields under it were 23px.
            {
                QQuickItem* targetCombo = nullptr;
                for (QQuickItem* item :
                     root->findChildren<QQuickItem*>(QStringLiteral("maskTargetCombo"))) {
                    if (item->isVisible()) {
                        targetCombo = item;
                        break;
                    }
                }
                QQuickItem* valueField = visibleControl(root, QStringLiteral("Value"),
                                                        QAccessible::SpinBox);
                check(targetCombo != nullptr && valueField != nullptr,
                      QStringLiteral("the Target combo and the Value field are both addressable"));
                if (targetCombo && valueField) {
                    check(qAbs(targetCombo->height() - theme.toolFieldHeight()) < 0.5,
                          QStringLiteral("the Target combo uses the dock field height (%1)")
                              .arg(targetCombo->height()));
                    check(qAbs(valueField->height() - theme.toolFieldHeight()) < 0.5,
                          QStringLiteral("the Value field uses the same height (%1)")
                              .arg(valueField->height()));
                    check(qAbs(targetCombo->height() - valueField->height()) < 0.5,
                          QStringLiteral("and the two fields are the same height"));
                }
            }

            // The mask rows and the brush rows must use ONE vertical rhythm. They are separate
            // Columns (the brush rows are reusable), so a spacing added to only one is exactly how
            // Target/Value ended up 6px apart while Size/Hardness stayed 2px apart.
            {
                const auto rowFor = [&](const QString& aLabel) -> QQuickItem* {
                    QList<QQuickItem*> allItems;
                    collectItems(root, allItems);
                    for (QQuickItem* item : allItems) {
                        if (!item->isVisible() || item->property("text").toString() != aLabel)
                            continue;
                        return item->parentItem();
                    }
                    return nullptr;
                };
                QQuickItem* targetRow = rowFor(QStringLiteral("Target"));
                QQuickItem* valueRow = rowFor(QStringLiteral("Value"));
                QQuickItem* sizeRow = rowFor(QStringLiteral("Size"));
                QQuickItem* hardnessRow = rowFor(QStringLiteral("Hardness"));
                check(targetRow && valueRow && sizeRow && hardnessRow,
                      QStringLiteral("the Target, Value, Size and Hardness rows are all addressable"));
                if (targetRow && valueRow && sizeRow && hardnessRow) {
                    const qreal targetTop = targetRow->mapToItem(root, 0, 0).y();
                    const qreal valueTop = valueRow->mapToItem(root, 0, 0).y();
                    const qreal sizeTop = sizeRow->mapToItem(root, 0, 0).y();
                    const qreal hardnessTop = hardnessRow->mapToItem(root, 0, 0).y();
                    check(qAbs(targetRow->height() - 28.0) < 0.5
                              && qAbs(valueRow->height() - 28.0) < 0.5
                              && qAbs(sizeRow->height() - 28.0) < 0.5
                              && qAbs(hardnessRow->height() - 28.0) < 0.5,
                          QStringLiteral("every row is 28px (Target %1, Value %2, Size %3, Hardness %4)")
                              .arg(targetRow->height())
                              .arg(valueRow->height())
                              .arg(sizeRow->height())
                              .arg(hardnessRow->height()));
                    check(qAbs((valueTop - targetTop) - (hardnessTop - sizeTop)) < 0.5,
                          QStringLiteral("Target->Value uses the same row pitch as Size->Hardness "
                                         "(%1 vs %2)")
                              .arg(valueTop - targetTop)
                              .arg(hardnessTop - sizeTop));
                }
            }

            // A card entry selects the matte; the control stays one Target row.
            model.beginLayerMaskPaint();
            for (int i = 0; i < 4; ++i) {
                QCoreApplication::processEvents();
                window.update();
            }
            check(model.maskParam().isLayerMask(), QStringLiteral("a card entry selects the matte"));
            check(visibleControl(root, QStringLiteral("Layer mask"), QAccessible::ComboBox) != nullptr,
                  QStringLiteral("and the Target control names it"));
            check(visibleControl(root, QStringLiteral("Mask"), QAccessible::Heading) != nullptr,
                  QStringLiteral("while the heading still names the tool"));

            // the field's own utility is a QUIET text action, and cannot be used with no target
            QQuickItem* clearButton = visibleControl(root, QStringLiteral("Clear"), QAccessible::Button);
            check(clearButton != nullptr, QStringLiteral("the mask panel carries a Clear action"));
            if (clearButton) {
                check(clearButton->isEnabled(), QStringLiteral("Clear is enabled with a paintable target"));
                check(press(clearButton), QStringLiteral("the action is pressable"));
                check(clearRequested == 1, QStringLiteral("and it asks the host to clear the field"));
            }
    }

    void thePanelIsInsideAScrollView() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
            // ---- the panel scrolls ----------------------------------------------------
            bool sawScrollView = false;
            QList<QQuickItem*> all;
            collectItems(root, all);
            for (QQuickItem* item : all) {
                const QByteArray name(item->metaObject()->className());
                if (name.contains("ScrollView"))
                    sawScrollView = true;
            }
            check(sawScrollView, QStringLiteral("the panel is inside a ScrollView (the widget dock clipped "
                                               "tall panels)"));
    }

    void theIconUrlsCarryTheTintGeneration() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
            // ---- the icon URLs carry the tint generation -------------------------------
            const QUrl before = theme.iconUrl(QStringLiteral("bone"));
            theme.refresh();
            const QUrl after = theme.iconUrl(QStringLiteral("bone"));
            check(before != after, QStringLiteral("a theme refresh changes the icon URL (%1 -> %2)")
                                       .arg(before.toString(), after.toString()));
            check(after.toString().contains(QStringLiteral("?v=")),
                  QStringLiteral("so a QQuickImage's URL-keyed cache reloads the re-tinted glyph"));
            // ...and the SCENE's own Image follows it. The URL alone is not enough: iconUrl() is a
            // Q_INVOKABLE, and a method call in a binding registers no dependency, so a button's
            // `source` would keep the theme it was built with. Measured before the fix: the dock
            // kept the dark theme's near-white glyphs on the light background.
            {
                QQuickItem* icon = nullptr;
                QList<QQuickItem*> allItems;
                collectItems(root, allItems);
                for (QQuickItem* item : allItems) {
                    const QString source = item->property("source").toString();
                    if (source.contains(QStringLiteral(".svg"))) {
                        icon = item;
                        break;
                    }
                }
                check(icon != nullptr, QStringLiteral("a toolbox glyph is an Image the scene can be asked about"));
                if (icon) {
                    const QString before = icon->property("source").toString();
                    theme.refresh();
                    QCoreApplication::processEvents();
                    const QString now = icon->property("source").toString();
                    check(now != before,
                          QStringLiteral("and its source FOLLOWS a theme refresh (%1 -> %2)")
                              .arg(before, now));
                }
            }
            // The checked glyph is the PLAIN one: the <name>-active pair is accentText-tinted,
            // which measured 1.35:1 on the light theme's pale accent fill. An icon URL is the
            // plain glyph whatever the button's state.
            check(!theme.iconUrl(QStringLiteral("bone")).toString().contains(QStringLiteral("-active")),
                  QStringLiteral("the checked state does not ask for a second glyph file"));
    }

    void reviewCapture() {
        QVERIFY2(mRoot, "the tools panel's scene is built");
        [[maybe_unused]] QQuickItem* root = mRoot;
        [[maybe_unused]] QQuickWindow& window = *mWindow;
        [[maybe_unused]] gui::ToolViewModel& model = *mModel;
        [[maybe_unused]] gui::QmlTheme& theme = *mTheme;
        [[maybe_unused]] int& clearRequested = mClearRequested;
        [[maybe_unused]] const qreal dockWidth = kDockWidth;
            // A visual record for a UI change: set AE_TOOLS_PANEL_SHOT=<file> to write the
            // panel's own window. A gate does not need it; the reviewer does.
            if (const QByteArray shot = qgetenv("AE_TOOLS_PANEL_SHOT"); !shot.isEmpty()) {
                // The shot is the panel a UI change is about, not whatever the last assertion
                // happened to leave up. Default to weights; AE_TOOLS_PANEL_SHOT_MODE=envelope
                // selects the envelope brush, where its range badge is the thing under review.
                const QByteArray shotMode = qgetenv("AE_TOOLS_PANEL_SHOT_MODE");
                if (shotMode == "mask") {
                    QVector<gui::MaskField> fields;
                    fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_HSV,
                                                 core::FilterMaskChannel_Amount,
                                                 QStringLiteral("HSV amount")});
                    fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_Wave,
                                                 core::FilterMaskChannel_Amount,
                                                 QStringLiteral("Wave Deform amount")});
                    fields.append(gui::MaskField{ctrl::MaskTargetKind_FilterInput, core::TimeKeyType_Wave,
                                                 core::FilterMaskChannel_TimeOffset,
                                                 QStringLiteral("Wave Deform time offset")});
                    fields.append(gui::MaskField{ctrl::MaskTargetKind_LayerMask, core::TimeKeyType_TERM,
                                                 core::FilterMaskChannel_Amount,
                                                 QStringLiteral("Layer mask")});
                    model.activate(ctrl::ToolType_Mask);
                    model.setMaskFields(fields, QString());
                    for (int i = 0; i < 8; ++i) {
                        QCoreApplication::processEvents();
                        window.update();
                    }
                } else if (shotMode == "pose" || shotMode == "bones") {
                    window.resize(320, 1200);
                    root->setWidth(320);
                    root->setHeight(1200);
                    QVariantList reviewRows;
                    QVariantMap hip;
                    hip.insert(QStringLiteral("id"), 1);
                    hip.insert(QStringLiteral("name"), QStringLiteral("Hip"));
                    hip.insert(QStringLiteral("depth"), 0);
                    hip.insert(QStringLiteral("selected"), true);
                    hip.insert(QStringLiteral("ikDriven"), shotMode == "pose");
                    hip.insert(QStringLiteral("ikUnreachable"), false);
                    hip.insert(QStringLiteral("ikText"), shotMode == "pose" ? QStringLiteral("IK 35%")
                                                                            : QStringLiteral("IK 2"));
                    hip.insert(QStringLiteral("displayEditable"), true);
                    reviewRows.append(hip);
                    QVariantMap thigh = hip;
                    thigh.insert(QStringLiteral("id"), 2);
                    thigh.insert(QStringLiteral("name"), QStringLiteral("Thigh"));
                    thigh.insert(QStringLiteral("depth"), 1);
                    thigh.insert(QStringLiteral("selected"), false);
                    thigh.insert(QStringLiteral("ikDriven"), false);
                    thigh.insert(QStringLiteral("ikText"), QString());
                    thigh.insert(QStringLiteral("hidden"), true);
                    thigh.insert(QStringLiteral("locked"), true);
                    reviewRows.append(thigh);
                    model.setBoneRows(reviewRows, 1);
                    if (shotMode == "pose") {
                        model.activate(ctrl::ToolType_Pose);
                        model.setRigVariants({QStringLiteral("Base"), QStringLiteral("Wide")}, 0, false);
                        model.setPosePresets({QStringLiteral("Rest")}, true);
                        model.setPoseBoneState(true, QStringLiteral("Hip"), false, true,
                                               30.0, 4.0, -2.0, 1.5, 0.75);
                        model.setPoseIkWeightState(true, 0.35);
                        model.setBoneLimitState(false, false, -180.0, 180.0);
                        model.setBoneCopyState(false, 0, 1.0, 0.0, QVariantList());
                        model.setBoneIkState(false, 0, QVariantList());
                        model.setBoneIkPoleState(false, 0, QVariantList());
                        model.setBoneParentState(false, 0, QVariantList());
                        model.setBoneSocketState(false, false);
                        model.setBoneDuplicateState(false);
                    } else {
                        model.activate(ctrl::ToolType_Bone);
                        model.setMode(ctrl::BoneEditMode_MoveJoint);
                        model.setPosePresets(QStringList(), false);
                        model.setPoseBoneState(false, QString(), false, false, 0.0, 0.0, 0.0, 1.0, 1.0);
                        model.setPoseIkWeightState(false, 1.0);
                        model.setRigVariants({QStringLiteral("Base"), QStringLiteral("Wide")}, 0, true);
                        model.setBoneRestState(true, 12.0, -4.0, 30.0);
                        model.setBoneEnvelopeState(true, 10.0, 5.0, 20.0, 8.0);
                        model.setBoneIkState(true, 2, reviewRows);
                    }
                } else {
                    model.activate(ctrl::ToolType_Bone);
                    model.setMode(shotMode == "envelope" ? ctrl::BoneEditMode_PaintInfl
                                                         : ctrl::BoneEditMode_PaintWeights);
                }
                for (int i = 0; i < 8; ++i) {
                    QCoreApplication::processEvents();
                    window.update();
                }
                check(window.grabWindow().save(QString::fromLocal8Bit(shot)),
                      QStringLiteral("the panel window is captured to %1").arg(QString::fromLocal8Bit(shot)));
            }
    }
};

QTEST_MAIN(TestToolsPanel)

#include "tools_panel.moc"
