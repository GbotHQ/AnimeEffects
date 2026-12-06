#include "gui/KeyBindingDialog.h"

#include "gui/DialogPlacement.h"
#include <QShowEvent>

#include "gui/CommandCatalogue.h"
#include "gui/KeyCommandMap.h"
#include "gui/qml/KeyBindingEditorModel.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Colors.h"

#include <QApplication>
#include <QMessageBox>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQmlContext>
#include <QScreen>
#include <QSettings>
#include <QUrl>
#include <QVBoxLayout>

namespace gui {

namespace {
// The window HUGS the scene: the QML root's implicitHeight is the tab row plus the
// tallest category's rows plus the footer band, and the constructor sizes the dialog to
// it. The floor is for a screen shorter than a full tab (the list's own scroll host
// covers the rest).
//
// The width is the TAB STRIP's, not the rows': since step A4 every catalogue command has
// a row, which means the menu's own categories join the key table's - eight tabs where
// the form had five - and the tabs are laid out in one row (a wrapping strip would move
// rows around as translations change). Eight tab buttons plus "Reset keybinds" measure
// ~800px in English, so the default leaves room for a longer language and the window
// still resizes down to a screen that is narrower.
constexpr int kDefaultWidth = 880;
constexpr int kMinimumWidth = 720;
constexpr int kMinimumHeight = 320;
} // namespace

KeyBindingDialog::KeyBindingDialog(CommandCatalogue& aCatalogue, KeyCommandMap& aMap, QWidget* aParent)
    : QDialog(aParent), mCatalogue(aCatalogue), mKeyCommandMap(aMap) {
    setObjectName(QStringLiteral("keyBindingWidget"));
    setWindowTitle(tr("Key Bindings"));
    // A native framed window, not a frameless popup: normal title bar, movable and
    // resizable by the window manager, and modal over the main window.
    setModal(true);
    setSizeGripEnabled(true);

    // The bindings in force when the form opened: what a cancel restores, and the
    // baseline the accept compares a row against to decide whether the user touched it.
    if (commandcore::Registry* registry = mCatalogue.registry())
        mOverridesAtOpen = registry->overrides();

    mModel = new KeyBindingEditorModel(mCatalogue.registry(), this);
    // The stored two-key entries: command-core models one combination per binding, so the
    // registry has no chord for these rows and would print "Not set". The table still
    // holds them and the key path still fires them, so the row shows the entry.
    mModel->setLegacySequences(sequencesInTable());

    mTheme = new QmlTheme(this);

    mQuick = new QQuickWidget(this);
    mQuick->setResizeMode(QQuickWidget::SizeRootObjectToView);
    // The theme and the model are context properties, exactly as the new-project and
    // export shells do it: the scene reads `theme.base` and `keyBindingModel.categories`
    // with no C++ type registration. NOT "model": every Repeater and ListView has a
    // `model` property of its own, so a scene binding would resolve the right-hand
    // side to that shadowing property.
    mQuick->rootContext()->setContextProperty(QStringLiteral("keyBindingModel"), mModel);
    mQuick->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
    // The scene's backdrop: the theme's own window colour, so a resize does not flash
    // white.
    mQuick->setClearColor(theme::Colors::current().base);
    mQuick->setSource(QUrl(QStringLiteral("qrc:/AnimeEffects/Dialogs/qml/KeyBindingDialog.qml")));

    // Size to the scene, now that it exists: the form's height is a fact the scene
    // reports through its root's implicitHeight (the tab row + the tallest category's
    // rows + the footer), so the window opens without empty space below the last command.
    // SizeRootObjectToView does not overwrite implicitHeight. Both dimensions yield to
    // the screen, and the list's scroll host covers a screen shorter than the tallest tab.
    const QRect avail = screen() ? screen()->availableGeometry() : QRect();
    const int maxW = avail.width() > 0 ? avail.width() : kDefaultWidth;
    const int maxH = avail.height() > 0 ? avail.height() : kMinimumHeight;
    int wantedH = kMinimumHeight;
    if (auto* scene = mQuick->rootObject()) {
        const int natural = qRound(scene->implicitHeight());
        if (natural > 0)
            wantedH = natural;
    }
    setMinimumSize(qMin(kMinimumWidth, maxW), qMin(kMinimumHeight, maxH));
    resize(qMin(kDefaultWidth, maxW), qMin(wantedH, maxH));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(mQuick);

    // The scene's buttons do not know about QDialog, and they should not: the model
    // carries the outcome, and the shell turns the request into the dialog result.
    connect(mModel, &KeyBindingEditorModel::acceptRequested, this, &QDialog::accept);
    connect(mModel, &KeyBindingEditorModel::cancelRequested, this, &QDialog::reject);
    connect(mModel, &KeyBindingEditorModel::resetRequested, this, [this]() {
        // The confirmation is a WIDGET dialog (QMessageBox) and stays one: the reset
        // discards every custom chord at once, so it asks first. The words are the
        // widget form's own tr() entries, so no new catalog context is introduced.
        const auto answer = QMessageBox::question(
            this, tr("Reset keybindings"),
            tr("Reset all keybindings to their default values? This will discard any custom bindings."),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer == QMessageBox::Yes)
            mModel->resetAllBindings();
    });
}

KeyBindingDialog::~KeyBindingDialog() {
    // Tear the scene down before the model/theme context objects die, so the scene's
    // binding teardown never re-reads a destroyed context property (the same rule the
    // new-project and export shells follow).
    delete mQuick;
    mQuick = nullptr;
}

void KeyBindingDialog::done(int aResult) {
    if (aResult == QDialog::Accepted)
        commitToTable();
    else
        restoreOverrides();
    QDialog::done(aResult);
}

void KeyBindingDialog::commitToTable() {
    // The library writes an accepted capture straight into the registry, so the table is
    // brought up to date FROM it - for the commands the user actually changed, which
    // covers this side of the two-key form: a row nobody touched keeps the entry the
    // table holds, because a two-key binding has no chord to mirror.
    mCatalogue.applyEditedBindings(mOverridesAtOpen, mKeyCommandMap);

    // The one persistence call this step leaves in place. It is the format this
    // application has shipped since the dialog existed (QSettings IniFormat, group
    // "keybindings", one int triple per key, overrides only) and step A5 replaces it with
    // commandcore::BindingStore writing portable chord text under "commands" - which is
    // also what makes a key on a MENU-only command survive a restart, since this table
    // has no row for it.
    QSettings settings(
        QSettings::IniFormat, QSettings::UserScope, QApplication::organizationName(), QApplication::applicationName()
    );
    settings.beginGroup("keybindings");
    mKeyCommandMap.writeTo(settings);
    settings.endGroup();
}

void KeyBindingDialog::restoreOverrides() {
    // An accepted capture is already in the registry (that is what makes it fire without a
    // restart), so a cancel has to put back the bindings the form opened with. The
    // library's setOverrides replaces the whole map, which also restores the menu-only
    // commands' entries and the two-key rows' published "unbound".
    if (commandcore::Registry* registry = mCatalogue.registry())
        registry->setOverrides(mOverridesAtOpen);

    // Undoing the registry is not enough for the rows: the model dropped a two-key
    // entry's text when a capture replaced it, so it is told again which commands the
    // table still holds a sequence for.
    mModel->setLegacySequences(sequencesInTable());
}

QHash<QString, QString> KeyBindingDialog::sequencesInTable() const {
    QHash<QString, QString> sequences;
    for (const KeyCommandMap::KeyCommand* command : mKeyCommandMap.commands()) {
        if (!command || !command->binding.hasSubKeyCode())
            continue;
        const QString id = CommandCatalogue::idForLegacyKey(command->key);
        if (!id.isEmpty())
            sequences.insert(id, command->binding.text());
    }
    return sequences;
}

void KeyBindingDialog::showEvent(QShowEvent* aEvent) {
    QDialog::showEvent(aEvent);
    // Center over the window that asked for this dialog: the platform placement
    // left it at a corner after the QML scene sized it.
    centerOverParent(this);
}

} // namespace gui
