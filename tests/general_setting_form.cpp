// The settings dialog, headless: what the model holds and what the scene GIVES it.
// harness: Qt Test QTEST_MAIN (the REAL GeneralSettingDialog.qml scene and its Qt
// Quick controls are built and clicked; no window is presented and no GL is used).
//
// The dialog used to be a QTabWidget/QFormLayout filled by hand, and MainMenuBar read
// its *HasChanged() answers by comparing a saved "before" value against a control, so
// nothing about it could be asked without a shown widget. It is a Qt Quick scene now,
// and both halves of the contract can be driven with no window, no GL context and no
// widget:
//
//   * the MODEL: the values the form opens on when no setting is present, the clamps
//     a typed/spun number has to obey, and the "before vs now" predicates the shell's
//     public API forwards (every *HasChanged() must read false on open and true once
//     its value moves - that is the whole point of the port);
//   * the SCENE: the REAL GeneralSettingDialog.qml compiles, its root is an item, and
//     its controls are actually wired to the model. A checkbox is driven by its own
//     click() (the kit CheckBox records that writing `checked` from a binding does NOT fire
//     toggled(), so a click is the only honest driver - the new-project test's rule),
//     the tab buttons write currentTab, and OK/Cancel/the reset reach the model's own
//     verbs.
//
// The model cases each build their own model, so none of them can depend on another's
// writes. The SCENE is one built fixture (initTestCase) and its cases run in
// declaration order: the tab case asserts the General page is current, the checkbox
// case that the box opens unticked.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/general_setting_form
#include <QAccessible>
#include <QApplication>
#include <QMetaObject>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QQuickStyle>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include "gui/qml/GeneralSettingViewModel.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"
#include "util/Easing.h"

namespace {
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

// Non-fatal, like the old counter: a failed probe still reports the rest.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

// The control labelled with `aText` that is actually a control (an invokable
// click()): a bare "the first CheckBox" would keep passing if another one were added
// above it.
//
// The walk covers the VISUAL tree as well as the QObject tree, and that is
// load-bearing: a Repeater's delegates are parented into the visual tree (the Row that
// lays them out) but NOT under the root's QObject children, so a
// `findChildren<QObject*>()`-only search saw the tab strip, the theme group and the
// accent swatches as absent while the application rendered them perfectly. Measured:
// the tab Repeater reported count=4 and a QObject-only walk returned none of them.
void collectItems(QQuickItem* aItem, QList<QObject*>& aOut) {
    aOut << aItem;
    const QList<QQuickItem*> children = aItem->childItems();
    for (QQuickItem* child : children)
        collectItems(child, aOut);
}

QObject* controlWithText(QQuickItem* aRoot, const QString& aText) {
    QList<QObject*> all;
    collectItems(aRoot, all);
    all << aRoot->findChildren<QObject*>();
    for (QObject* o : all) {
        if (o->property("text").toString() != aText) continue;
        if (o->metaObject()->indexOfMethod("click()") >= 0) return o;
    }
    return nullptr;
}

// One click, through the control's own activation, so the toggled()/clicked() the
// form listens for is the one Qt emits.
bool click(QObject* aButton) { return QMetaObject::invokeMethod(aButton, "click"); }
} // namespace

class TestGeneralSettingForm : public QObject {
    Q_OBJECT

    // The scene's own model, seeded exactly as the shell seeds it on open.
    gui::GeneralSettingViewModel* mModel = nullptr;
    gui::QmlTheme* mTheme = nullptr;
    QQmlEngine* mEngine = nullptr;
    QQmlComponent* mComponent = nullptr;
    QQuickItem* mRoot = nullptr;
    QQuickWindow* mWindow = nullptr;
    QTemporaryDir* mIconDir = nullptr;
    bool mResetRequested = false;
    bool mAccepted = false;
    bool mCancelled = false;

private slots:
    void initTestCase() {
        // The application's style, so the scene builds the same controls it ships.
        QQuickStyle::setStyle(QStringLiteral("Basic"));

        mModel = new gui::GeneralSettingViewModel;
        gui::GeneralSettingViewModel::Init init;
        mModel->seed(init);

        mTheme = new gui::QmlTheme;
        // The glyphs are read from a scratch dir the application tints on startup
        // (theme::tintIcons -> setIconDir); doing the same here keeps the log readable
        // instead of one "Cannot open: file:///..." per Image.
        mIconDir = new QTemporaryDir;
        check(mIconDir->isValid(), QStringLiteral("a scratch dir for the tinted icons"));
        theme::tintIcons(QStringLiteral(AE_ICON_SRC), mIconDir->path(), theme::Colors::current());
        theme::setIconDir(mIconDir->path());

        // The two lists the shell seeds; a representative set is enough to render the
        // groups.
        QVariantList themes;
        const char* const ids[] = {"system", "light", "dark"};
        for (const char* id : ids) {
            QVariantMap map;
            map.insert(QStringLiteral("value"), QString::fromLatin1(id));
            map.insert(QStringLiteral("label"), QString::fromLatin1(id));
            themes.append(map);
        }
        mModel->setThemeOptions(themes);

        QVariantList accents;
        for (int i = 0; i < 8; ++i) {
            QVariantMap map;
            map.insert(QStringLiteral("value"), i);
            map.insert(QStringLiteral("swatch"), QStringLiteral("#7c3aed"));
            accents.append(map);
        }
        mModel->setAccentOptions(accents);

        // The verbs carry the outcome the shell turns into the dialog result.
        QObject::connect(mModel, &gui::GeneralSettingViewModel::acceptRequested,
                         [this]() { mAccepted = true; });
        QObject::connect(mModel, &gui::GeneralSettingViewModel::cancelRequested,
                         [this]() { mCancelled = true; });
        QObject::connect(mModel, &gui::GeneralSettingViewModel::resetRecentFilesRequested,
                         [this]() { mResetRequested = true; });

        mEngine = new QQmlEngine;
        // NOT "model": a Repeater's own `model` property shadows the context property.
        mEngine->rootContext()->setContextProperty(QStringLiteral("generalSettingModel"), mModel);
        mEngine->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);

        mComponent = new QQmlComponent(
            mEngine, QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/GeneralSettingDialog.qml")));
    }

    void cleanupTestCase() {
        delete mRoot;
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

    void defaultsOnAFreshProfile() {
        // ---- The values the dialog opens on when the settings file says nothing. Every
        // one of these is the widget form's own fallback (GeneralSettingDialog.cpp's read
        // block), so the two forms open identically on a fresh profile.
        gui::GeneralSettingViewModel model;
        gui::GeneralSettingViewModel::Init init;
        model.seed(init);

        check(model.languageIndex() == 0, QStringLiteral("language defaults to 0 (Auto) (%1)").arg(model.languageIndex()));
        // The default easing, asserted as the RULE the two forms share, not as a display
        // position: GeneralSettingViewModel::Init::easingIndex is
        // util::Easing::displayIndexOf(Type_Linear) and GeneralSettingDialog.cpp's
        // fresh-profile branch seeds that very expression, so a bare model and the dialog
        // open on the same easing. It used to read `== 2` ("Linear" only while Linear
        // happened to sit third; the reorder to Linear, Floor, Round, Auto, ... makes 2
        // Round), i.e. it re-pinned a display position the table was free to move.
        check(model.easingIndex() == util::Easing::displayIndexOf(util::Easing::Type_Linear),
              QStringLiteral("easing defaults to Linear - the display index the dialog seeds (%1)")
                  .arg(model.easingIndex()));
        // ...and the PARAM behind that default is the pre-refactor one: a linear
        // curve with two stored (linked) sides. Automatic handles are a preset, never
        // the shape an unedited key has.
        {
            const util::Easing::Param fresh;
            check(fresh.type == util::Easing::Type_Linear && fresh.range == util::Easing::Range_InOut
                      && fresh.weight == 1.0f
                      && fresh.handleIn == util::Easing::HandleMode_Aligned
                      && fresh.handleOut == util::Easing::HandleMode_Aligned
                      && !util::Easing::isDerived(fresh.handleIn)
                      && !util::Easing::isDerived(fresh.handleOut),
                  QStringLiteral("a new key's easing is the linear/default bezier with linked sides, not automatic"));
        }
        check(model.rangeIndex() == 2, QStringLiteral("range defaults to 2 (All) (%1)").arg(model.rangeIndex()));
        check(model.timeFormatIndex() == 0, QStringLiteral("timeline format defaults to 0 (Frame number) (%1)").arg(model.timeFormatIndex()));
        check(model.themeKey() == QLatin1String("dark"), QStringLiteral("theme defaults to dark (%1)").arg(model.themeKey()));
        check(model.accentIndex() == 6, QStringLiteral("accent defaults to violet (%1)").arg(model.accentIndex()));
        check(model.donationAllowed(), QStringLiteral("the donation menu is allowed by default"));
        check(model.autoSave(), QStringLiteral("autosave is ON by default"));
        check(model.autoSaveDelayMinutes() == 5, QStringLiteral("autosave runs every 5 minutes (%1)").arg(model.autoSaveDelayMinutes()));
        check(!model.autoShowMesh(), QStringLiteral("the FFD mesh is not shown by default"));
        check(!model.autoCbCopy(), QStringLiteral("the copy-to-clipboard box starts unticked"));
        check(model.resIDCheck(), QStringLiteral("the resource-id check is ON by default"));
        check(!model.ignoreWarnings(), QStringLiteral("export warnings are shown by default"));
        check(!model.forceSolverLoad(), QStringLiteral("projects are not force-loaded by default"));
        check(model.keyDelayMs() == 125, QStringLiteral("the keybind delay is 125 ms (%1)").arg(model.keyDelayMs()));
        // ONE zoom switch for every wheel surface, and its default is the CONVENTION (wheel up zooms
        // in): an inverted default is what the report was about.
        check(!model.invertZoom(), QStringLiteral("the zoom direction is the convention by default"));
        check(model.middleMouseMoveCanvas(), QStringLiteral("the middle mouse moves the canvas by default"));
        check(model.currentTab() == 0, QStringLiteral("the form opens on the General tab"));
    }

    void nothingReadsChangedAfterSeeding() {
        // ---- Nothing reads as changed right after seeding: that is what makes OK-close
        // a no-op write on a fresh profile, and what the shell's save-gating relies on.
        check(!mModel->languageHasChanged() && !mModel->easingHasChanged() && !mModel->rangeHasChanged() &&
                  !mModel->timeFormatHasChanged() && !mModel->themeHasChanged() && !mModel->accentHasChanged() &&
                  !mModel->donationHasChanged() && !mModel->autoSaveHasChanged() && !mModel->autoSaveDelayHasChanged() &&
                  !mModel->resIDCheckHasChanged() && !mModel->cbCopyHasChanged() && !mModel->forceSolverLoadHasChanged() &&
                  !mModel->ignoreWarningsHasChanged() && !mModel->keyDelayHasChanged() && !mModel->mouseHasChanged(),
              QStringLiteral("no predicate reads changed immediately after seeding"));
    }

    void everyPredicateFlipsWhenItsValueMoves() {
        // ---- Every predicate flips when ITS value moves (and the shell's public
        // *HasChanged() methods are one-line forwards of exactly these).
        // A model of its own: this case writes every field, and the scene cases assert
        // the seeded state.
        gui::GeneralSettingViewModel model;
        gui::GeneralSettingViewModel::Init init;
        model.seed(init);

        model.setLanguageIndex(3);
        check(model.languageHasChanged(), QStringLiteral("languageHasChanged() follows languageIndex"));
        model.setEasingIndex(5);
        check(model.easingHasChanged(), QStringLiteral("easingHasChanged() follows easingIndex"));
        model.setRangeIndex(0);
        check(model.rangeHasChanged(), QStringLiteral("rangeHasChanged() follows rangeIndex"));
        model.setTimeFormatIndex(4);
        check(model.timeFormatHasChanged(), QStringLiteral("timeFormatHasChanged() follows timeFormatIndex"));
        model.setThemeKey(QStringLiteral("light"));
        check(model.themeHasChanged(), QStringLiteral("themeHasChanged() follows themeKey"));
        model.setAccentIndex(0);
        check(model.accentHasChanged(), QStringLiteral("accentHasChanged() follows accentIndex"));
        model.setDonationAllowed(false);
        check(model.donationHasChanged(), QStringLiteral("donationHasChanged() follows donationAllowed"));
        model.setAutoSave(false);
        check(model.autoSaveHasChanged(), QStringLiteral("autoSaveHasChanged() follows autoSave"));
        model.setAutoSaveDelayMinutes(9);
        check(model.autoSaveDelayHasChanged(), QStringLiteral("autoSaveDelayHasChanged() follows autoSaveDelayMinutes"));
        model.setResIDCheck(false);
        check(model.resIDCheckHasChanged(), QStringLiteral("resIDCheckHasChanged() follows resIDCheck"));
        model.setAutoCbCopy(true);
        check(model.cbCopyHasChanged(), QStringLiteral("cbCopyHasChanged() follows autoCbCopy"));
        model.setForceSolverLoad(true);
        check(model.forceSolverLoadHasChanged(), QStringLiteral("forceSolverLoadHasChanged() follows forceSolverLoad"));
        model.setIgnoreWarnings(true);
        check(model.ignoreWarningsHasChanged(), QStringLiteral("ignoreWarningsHasChanged() follows ignoreWarnings"));
        model.setKeyDelayMs(200);
        check(model.keyDelayHasChanged(), QStringLiteral("keyDelayHasChanged() follows keyDelayMs"));
        model.setMiddleMouseMoveCanvas(false);
        check(model.mouseHasChanged(), QStringLiteral("mouseHasChanged() follows the mouse flags"));
        // ...and a flag set back to its seeded value still reads changed, because the
        // other one differs - the predicate is the whole pair, exactly as the widget's
        // MouseSetting comparison was.
        model.setInvertZoom(true);
        check(model.mouseHasChanged(), QStringLiteral("mouseHasChanged() is true while any flag differs"));

        // ---- Re-seeding clears every predicate again (the shell seeds once, on open).
        model.seed(init);
        check(!model.languageHasChanged() && !model.easingHasChanged() && !model.rangeHasChanged() &&
                  !model.timeFormatHasChanged() && !model.themeHasChanged() && !model.accentHasChanged() &&
                  !model.donationHasChanged() && !model.autoSaveHasChanged() && !model.autoSaveDelayHasChanged() &&
                  !model.resIDCheckHasChanged() && !model.cbCopyHasChanged() && !model.forceSolverLoadHasChanged() &&
                  !model.ignoreWarningsHasChanged() && !model.keyDelayHasChanged() && !model.mouseHasChanged(),
              QStringLiteral("re-seeding clears every predicate"));
        check(model.keyDelayMs() == 125, QStringLiteral("and restores the seeded values too"));
    }

    void theOptionListsAreTheTables() {
        gui::GeneralSettingViewModel model;
        gui::GeneralSettingViewModel::Init init;
        model.seed(init);

        // The option lists the scene repeats over and the combos bind.
        check(model.languageOptions().size() == 7, QStringLiteral("seven languages (%1)").arg(model.languageOptions().size()));
        // The model builds this list from util::Easing's own display table and drops
        // Type_Custom (a global default carries no bezier control points), so BOTH the
        // count and the ORDER are the table's, and the shell maps a saved value through
        // the same index. Asserting the whole list against the table is what keeps an
        // easing (Auto, or a new one) from being published out of order - and it is the
        // reason this target compiles util/Easing.cpp rather than carrying a copy of
        // the names.
        {
            const QVariantList options = model.easingOptions();
            // The table's non-Custom entries, PLUS the Auto Clamped MODE option appended
            // after them: a stored default can be the automatic pair (a migrated 0.14
            // Auto), which is not a Type and would otherwise be shown as Linear.
            const int typeOptions = gui::GeneralSettingViewModel::autoClampedOptionIndex();
            check(options.size() == typeOptions + 1,
                  QStringLiteral("the display order minus Custom, plus Auto Clamped (%1 options)")
                      .arg(options.size()));
            bool ordered = !options.isEmpty();
            for (int i = 0; i < typeOptions; ++i) {
                const QVariantMap map = options.at(i).toMap();
                const auto type = util::Easing::typeAtDisplayIndex(i);
                ordered = ordered && map.value(QStringLiteral("value")).toInt() == i &&
                    map.value(QStringLiteral("label")).toString() == util::Easing::getTypeName(type) &&
                    type != util::Easing::Type_Custom;
            }
            check(ordered, QStringLiteral("every type entry carries the display index as its value and the table's own name"));
            const QVariantMap automatic = options.last().toMap();
            check(automatic.value(QStringLiteral("value")).toInt() == typeOptions &&
                      automatic.value(QStringLiteral("label")).toString() ==
                          util::Easing::getHandleModeName(util::Easing::kDefaultAutomaticHandleMode),
                  QStringLiteral("the last offering is the Auto Clamped default the model means"));
            // The head is the three entries whose shape is not a curve parameter -
            // the straight line and the two stepped holds. Automatic handles are a
            // per-side MODE now, not an easing TYPE, so they have no entry here (the
            // picker's Auto preset writes the modes on a Custom curve; its tile
            // catalog is checked by tests/picker_probe.cpp #10).
            const util::Easing::Type kHead[3] = { util::Easing::Type_Linear, util::Easing::Type_Floor,
                                                  util::Easing::Type_Round };
            bool head = options.size() >= 3;
            for (int i = 0; head && i < 3; ++i) {
                const QVariantMap map = options.at(i).toMap();
                head = map.value(QStringLiteral("value")).toInt() == i &&
                    map.value(QStringLiteral("label")).toString() == util::Easing::getTypeName(kHead[i]) &&
                    util::Easing::typeAtDisplayIndex(i) == kHead[i];
            }
            check(head, QStringLiteral("the head is Linear, Floor, Round"));
            check(util::Easing::displayIndexOf(util::Easing::Type_Linear) == 0,
                  QStringLiteral("Linear sits at display index 0 (%1)")
                      .arg(util::Easing::displayIndexOf(util::Easing::Type_Linear)));
            // ...and the last TYPE entry is the table's last non-Custom one (Bounce),
            // whose value is its display index - what the save path writes and the read
            // path maps back through typeAtDisplayIndex.
            const QVariantMap lastType = options.at(typeOptions - 1).toMap();
            check(lastType.value(QStringLiteral("value")).toInt() == typeOptions - 1 &&
                      lastType.value(QStringLiteral("label")).toString() ==
                          util::Easing::getTypeName(util::Easing::typeAtDisplayIndex(typeOptions - 1)),
                  QStringLiteral("the last type offering is the table's last non-Custom entry (%1)")
                      .arg(lastType.value(QStringLiteral("label")).toString()));

            // THE STORED FORMS RESOLVE TO THE AUTOMATIC PAIR: a settings file that says
            // "Auto" (the retired name) or holds the retired ordinal 14 opens on the Auto
            // Clamped option, not Linear and not a Custom+Aligned default.
            const int autoOption = gui::GeneralSettingViewModel::autoClampedOptionIndex();
            check(gui::GeneralSettingViewModel::optionForSetting(QVariant(QStringLiteral("Auto"))) == autoOption,
                  QStringLiteral("a stored easing NAME of Auto resolves to the Auto Clamped option"));
            check(gui::GeneralSettingViewModel::optionForSetting(QVariant(int(util::Easing::Type_TERM))) == autoOption,
                  QStringLiteral("a stored easing ORDINAL of 14 resolves to the Auto Clamped option"));
            check(gui::GeneralSettingViewModel::storedValueForOption(autoOption) == int(util::Easing::Type_TERM),
                  QStringLiteral("saving the Auto Clamped option writes the retired 14 that defaultParam reads"));
            // A normal type still round-trips by its ordinal.
            check(gui::GeneralSettingViewModel::storedValueForOption(
                      util::Easing::displayIndexOf(util::Easing::Type_Sine)) == int(util::Easing::Type_Sine)
                      && gui::GeneralSettingViewModel::optionForSetting(QVariant(int(util::Easing::Type_Sine)))
                          == util::Easing::displayIndexOf(util::Easing::Type_Sine),
                  QStringLiteral("an ordinary easing still round-trips by its ordinal"));
        }
        check(model.rangeOptions().size() == 3, QStringLiteral("three ranges (%1)").arg(model.rangeOptions().size()));
        check(model.timeFormatOptions().size() == 5, QStringLiteral("five timeline formats (%1)").arg(model.timeFormatOptions().size()));
        check(!model.languageOptions().first().toMap().value(QStringLiteral("label")).toString().isEmpty(),
              QStringLiteral("an option carries its label"));
    }

    void theFloorsAreEnforcedAtTheModel() {
        // ---- The two floors the widget's QSpinBoxes held are enforced at the model, so
        // every writer (a scrub, a typed edit, a stale binding) obeys them.
        gui::GeneralSettingViewModel model;
        gui::GeneralSettingViewModel::Init init;
        model.seed(init);
        model.setAutoSaveDelayMinutes(0);
        check(model.autoSaveDelayMinutes() == 1,
              QStringLiteral("setAutoSaveDelayMinutes(0) clamps to 1 (%1)").arg(model.autoSaveDelayMinutes()));
        model.setKeyDelayMs(-5);
        check(model.keyDelayMs() == 0, QStringLiteral("setKeyDelayMs(-5) clamps to 0 (%1)").arg(model.keyDelayMs()));
    }

    void theDialogSceneBuilds() {
        check(mComponent->status() == QQmlComponent::Ready, QStringLiteral("the dialog's QML is Ready"));
        if (mComponent->isError()) {
            QTextStream(stderr) << "the settings dialog's QML does not load:\n";
            for (const QQmlError& error : mComponent->errors())
                QTextStream(stderr) << "  " << error.toString() << "\n";
        }
        check(!mComponent->isError(), QStringLiteral("and it reports no error"));

        QObject* created = mComponent->create();
        check(created != nullptr, QStringLiteral("the scene builds an object"));
        mRoot = qobject_cast<QQuickItem*>(created);
        check(mRoot != nullptr, QStringLiteral("and its root is an Item the scene can be searched in"));
        QVERIFY2(mRoot, "the dialog scene builds an Item root");

        // A real window: the kit's segmented control answers the arrow keys on its
        // track, and a track has active focus only inside a shown window.
        mWindow = new QQuickWindow;
        mWindow->resize(1000, 760);
        mRoot->setParentItem(mWindow->contentItem());
        mRoot->setSize(QSizeF(1000, 760));
        mWindow->show();
        for (int i = 0; i < 4; ++i) {
            QCoreApplication::processEvents();
            mWindow->update();
        }
    }

    void aCheckboxIsWiredToTheModel() {
        QVERIFY2(mRoot, "the dialog scene is built");
        // ---- A checkbox is wired to the model: found by its words, driven by a real
        // click, observed on the MODEL. autoShowMesh is the one that saves the moment it
        // is clicked, so a click must be visible on the model with no OK involved.
        QObject* mesh = controlWithText(mRoot, QStringLiteral("Show mesh when selecting FFD"));
        check(mesh != nullptr, QStringLiteral("the FFD-mesh checkbox is in the scene"));
        if (mesh) {
            // The control a screen reader and a probe address: the kit's CheckBox
            // object itself, named by its text.
            QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(mesh);
            check(iface && iface->role() == QAccessible::CheckBox,
                  QStringLiteral("the box publishes the CheckBox role"));
            check(iface && iface->text(QAccessible::Name)
                              == QStringLiteral("Show mesh when selecting FFD"),
                  QStringLiteral("and is named by its words"));

            check(!mModel->autoShowMesh(), QStringLiteral("precondition: it opens unticked"));
            check(click(mesh), QStringLiteral("the checkbox accepts a click"));
            check(mModel->autoShowMesh(), QStringLiteral("clicking it turns the model's autoShowMesh on"));
            check(click(mesh), QStringLiteral("the checkbox accepts a second click"));
            check(!mModel->autoShowMesh(), QStringLiteral("and clicking it again turns it back off"));

            // The keyboard path is Qt's own: focus the box and press Space.
            check(QMetaObject::invokeMethod(mesh, "forceActiveFocus"),
                  QStringLiteral("the box takes the keyboard"));
            QTest::keyClick(mWindow, Qt::Key_Space);
            QCoreApplication::processEvents();
            check(mModel->autoShowMesh(),
                  QStringLiteral("Space toggles it and writes the model"));
        }
    }

    void theSegmentedControlsWriteTheModel() {
        QVERIFY2(mRoot, "the dialog scene is built");
        QVERIFY2(mWindow, "the dialog scene is in a window");

        // ---- The page tabs. A segmented control mirrors `currentTab`; the write
        // happens in the host's onSelected, exactly as it did when the tabs were
        // accent-filled buttons.
        QObject* tabs = mRoot->findChild<QObject*>(QStringLiteral("settingsTabControl"));
        check(tabs != nullptr, QStringLiteral("the page tabs are a segmented control"));
        if (!tabs)
            return;
        check(tabs->property("count").toInt() == 4,
              QStringLiteral("one option per settings page (%1)").arg(tabs->property("count").toInt()));
        check(tabs->property("currentValue").toInt() == 0,
              QStringLiteral("the control mirrors the model's tab (%1)").arg(tabs->property("currentValue").toInt()));

        // The accessibility shape is a radio group: one named track, one radio per
        // page, the current one checked.
        QQuickItem* tabTrack = mRoot->findChild<QQuickItem*>(QStringLiteral("settingsTabGroup"));
        check(tabTrack != nullptr, QStringLiteral("the tab group is the named accessible track"));
        QAccessibleInterface* tabGroup =
            tabTrack ? QAccessible::queryAccessibleInterface(tabTrack) : nullptr;
        check(tabGroup && tabGroup->role() == QAccessible::Grouping,
              QStringLiteral("the track publishes a Grouping role"));
        check(tabGroup && tabGroup->text(QAccessible::Name) == QStringLiteral("Settings pages"),
              QStringLiteral("and is named for a screen reader"));
        check(tabGroup && tabGroup->childCount() == 4,
              QStringLiteral("one radio per page (%1)").arg(tabGroup ? tabGroup->childCount() : -1));
        if (tabGroup && tabGroup->childCount() == 4) {
            check(tabGroup->child(0)->role() == QAccessible::RadioButton,
                  QStringLiteral("each page is a radio button"));
            check(tabGroup->child(1)->text(QAccessible::Name) == QStringLiteral("QoL"),
                  QStringLiteral("named by its label"));
            check(tabGroup->child(0)->state().checked && !tabGroup->child(1)->state().checked,
                  QStringLiteral("the current page is the checked one"));
        }

        // The keyboard is the row's: Right asks the host for the next page, and the
        // host's onSelected writes currentTab.
        check(QMetaObject::invokeMethod(tabs, "focusRow"),
              QStringLiteral("the row takes the keyboard"));
        QCoreApplication::processEvents();
        QTest::keyClick(mWindow, Qt::Key_Right);
        QCoreApplication::processEvents();
        check(mModel->currentTab() == 1,
              QStringLiteral("Right moves to QoL and writes currentTab (%1)").arg(mModel->currentTab()));
        QObject* generalPage = mRoot->findChild<QObject*>(QStringLiteral("pageGeneral"));
        QObject* qolPage = mRoot->findChild<QObject*>(QStringLiteral("pageQol"));
        check(generalPage && !generalPage->property("visible").toBool(),
              QStringLiteral("the General page hides when QoL becomes current"));
        check(qolPage && qolPage->property("visible").toBool(),
              QStringLiteral("and the QoL page shows"));

        // ---- The theme row: the model's own id is the value, so a selection writes
        // the settings key rather than a row index.
        QObject* theme = mRoot->findChild<QObject*>(QStringLiteral("settingsThemeControl"));
        check(theme != nullptr, QStringLiteral("the theme row is a segmented control"));
        if (theme) {
            check(theme->property("count").toInt() == 3,
                  QStringLiteral("one option per seeded theme"));
            check(theme->property("currentValue").toString() == QStringLiteral("dark"),
                  QStringLiteral("it mirrors the model's themeKey (%1)")
                      .arg(theme->property("currentValue").toString()));
            QObject* core = theme->property("control").value<QObject*>();
            check(core != nullptr, QStringLiteral("the control publishes its behaviour core"));
            if (core) {
                // choose() is the request a click and an accessibility select both
                // make; it never writes the control's own value.
                check(QMetaObject::invokeMethod(core, "choose", Q_ARG(int, 1)),
                      QStringLiteral("choosing the light theme emits a selection"));
                check(mModel->themeKey() == QStringLiteral("light"),
                      QStringLiteral("and the host writes themeKey (%1)").arg(mModel->themeKey()));
                check(theme->property("currentValue").toString() == QStringLiteral("light"),
                      QStringLiteral("the control follows the model's write-back"));
            }
        }

        QObject* themeTrack = mRoot->findChild<QObject*>(QStringLiteral("settingsThemeGroup"));
        check(themeTrack != nullptr, QStringLiteral("the theme group is the named accessible track"));
        QAccessibleInterface* themeGroup =
            themeTrack ? QAccessible::queryAccessibleInterface(themeTrack) : nullptr;
        check(themeGroup && themeGroup->role() == QAccessible::Grouping
                  && themeGroup->text(QAccessible::Name) == QStringLiteral("Theme"),
              QStringLiteral("the theme track is a named radio group"));
        check(themeGroup && themeGroup->childCount() == 3,
              QStringLiteral("one radio per theme"));
    }

    void theButtonsReachTheModelsVerbs() {
        QVERIFY2(mRoot, "the dialog scene is built");
        // ---- The reset button reaches the model's own verb (the shell answers it with a
        // QSettings remove and the app's info popup).
        QObject* reset = controlWithText(mRoot, QStringLiteral("Reset recent files list"));
        check(reset != nullptr, QStringLiteral("the reset-recents button is in the scene"));
        if (reset) {
            check(click(reset), QStringLiteral("the reset button accepts a click"));
            check(mResetRequested, QStringLiteral("and clicking it raises resetRecentFilesRequested"));
        }

        // ---- The footer's two buttons reach the model's outcome verbs.
        QObject* ok = controlWithText(mRoot, QStringLiteral("OK"));
        check(ok != nullptr, QStringLiteral("the OK button is in the scene"));
        if (ok) {
            check(click(ok), QStringLiteral("the OK button accepts a click"));
            check(mAccepted, QStringLiteral("and clicking it raises acceptRequested"));
        }
        QObject* cancel = controlWithText(mRoot, QStringLiteral("Cancel"));
        check(cancel != nullptr, QStringLiteral("the Cancel button is in the scene"));
        if (cancel) {
            check(click(cancel), QStringLiteral("the Cancel button accepts a click"));
            check(mCancelled, QStringLiteral("and clicking it raises cancelRequested"));
        }
    }

    void theStoredFormsCreateTheAutomaticPair() {
        // ---- What the stored forms actually create: the ONE reader of
        // "generalsettings/easing" (util::Easing::defaultParam) turns both legacy
        // spellings of the retired Auto into Custom + AutoClamped, which is the pair
        // the combo's Auto Clamped option names. Driven through a scratch QSettings
        // scope, so the user's profile is untouched.
        QTemporaryDir settingsDir;
        check(settingsDir.isValid(), QStringLiteral("a scratch dir for the settings scope"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
        QCoreApplication::setOrganizationName(QStringLiteral("AnimeEffectsTest"));
        QCoreApplication::setApplicationName(QStringLiteral("GeneralSettingForm"));

        const auto isAutomaticPair = [](const util::Easing::Param& aParam) {
            return aParam.type == util::Easing::Type_Custom
                && aParam.handleIn == util::Easing::kDefaultAutomaticHandleMode
                && aParam.handleOut == util::Easing::kDefaultAutomaticHandleMode;
        };
        {
            QSettings scratch;
            scratch.setValue(QStringLiteral("generalsettings/easing"), int(util::Easing::Type_TERM));
            scratch.sync();
        }
        check(isAutomaticPair(util::Easing::defaultParam()),
              QStringLiteral("a stored ordinal 14 creates the Auto Clamped pair (not Custom + Aligned)"));
        {
            QSettings scratch;
            scratch.setValue(QStringLiteral("generalsettings/easing"), QStringLiteral("Auto"));
            scratch.sync();
        }
        check(isAutomaticPair(util::Easing::defaultParam()),
              QStringLiteral("a stored name Auto creates the same Auto Clamped pair"));
        {
            QSettings scratch;
            scratch.remove(QStringLiteral("generalsettings/easing"));
            scratch.sync();
        }
    }
};

QTEST_MAIN(TestGeneralSettingForm)

#include "general_setting_form.moc"
