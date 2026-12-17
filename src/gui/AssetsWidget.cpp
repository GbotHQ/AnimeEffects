#include "gui/AssetsWidget.h"

#include <QAction>
#include <QCoreApplication>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QToolButton>
#include <QVBoxLayout>

#include "gui/MainWindow.h"
#include "gui/ResourceTreeWidget.h"

namespace gui {
namespace {

// The chooser's filter, unchanged from the dialog's add action: the formats
// psd-core and the image loaders read.
QString imageFileFilter() {
    return QStringLiteral(
        "ImageFile (*.psd *.ora *.jpg *.jpeg *.png *.gif *.tiff *.tif *.webp)"
    );
}

// The two verbs keep the gui::ResourceDialog catalog context they shipped in.
// A context is a CATALOG KEY, not a class reference: moving these strings to this
// class's context would orphan the five translations already filed under
// gui::ResourceDialog until the catalogs are regenerated (AGENTS.md, "Translations").
QString resourceText(const char* aText) {
    return QCoreApplication::translate("gui::ResourceDialog", aText);
}

} // namespace

AssetsWidget::AssetsWidget(ViaPoint& aViaPoint, QWidget* aParent)
    : QWidget(aParent), mViaPoint(aViaPoint), mProject(), mTree(), mAddAssets(), mDeleteUnused(),
      mFileChooser() {
    setObjectName(QStringLiteral("assetsWidget"));
    setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);

    mFileChooser = [](QWidget* aParentWidget) {
        return QFileDialog::getOpenFileNames(
            aParentWidget, resourceText("Open Files"), QString(), imageFileFilter()
        );
    };

    // The panel's header: the two whole-set verbs. The tree's own context menu keeps
    // the per-row verbs (rename, reload, watch, delete), so this row never repeats one.
    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("assetsHeader"));
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(6, 4, 6, 4);
    headerLayout->setSpacing(6);

    mAddAssets = new QAction(resourceText("Add Assets"), this);
    mAddAssets->setObjectName(QStringLiteral("assetsAdd"));
    connect(mAddAssets, &QAction::triggered, this, &AssetsWidget::addAssets);

    mDeleteUnused = new QAction(resourceText("Delete unused"), this);
    mDeleteUnused->setObjectName(QStringLiteral("assetsDeleteUnused"));
    connect(mDeleteUnused, &QAction::triggered, this, &AssetsWidget::deleteUnused);

    const auto addButton = [header, headerLayout](QAction* aAction, const QString& aObjectName) {
        auto* button = new QToolButton(header);
        button->setObjectName(aObjectName);
        button->setDefaultAction(aAction);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setAutoRaise(true);
        headerLayout->addWidget(button);
        return button;
    };
    addButton(mAddAssets, QStringLiteral("assetsAddButton"));
    addButton(mDeleteUnused, QStringLiteral("assetsDeleteUnusedButton"));
    headerLayout->addStretch(1);

    // The browsable tree: the custom context menu is the per-row surface, as it was
    // in the non-modal dialog (a modal picker carries no context menu).
    mTree = new ResourceTreeWidget(mViaPoint, true, this);
    mTree->setSelectionMode(QAbstractItemView::ExtendedSelection);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(header);
    layout->addWidget(mTree, 1);

    updateActionState();
}

void AssetsWidget::setProject(core::Project* aProject) {
    if (aProject) {
        mProject = aProject->pointee();
    } else {
        mProject.reset();
    }
    mTree->setProject(aProject);
    updateActionState();
}

void AssetsWidget::setFileChooser(FileChooser aChooser) { mFileChooser = std::move(aChooser); }

void AssetsWidget::watchAllAssets() { mTree->watchAllTopItems(); }

void AssetsWidget::updateResourcePath() {
    if (mProject) {
        mTree->updateTreeRootName(mProject->resourceHolder());
    }
}

void AssetsWidget::updateActionState() {
    // Both verbs act on the project's asset set, so neither is a control with no
    // project behind it. The tree itself still shows an empty list.
    const bool hasProject = static_cast<bool>(mProject);
    mAddAssets->setEnabled(hasProject);
    mDeleteUnused->setEnabled(hasProject);
}

void AssetsWidget::addAssets() {
    if (!mProject || !mFileChooser) {
        return;
    }

    const QStringList fileNames = mFileChooser(this);
    for (const QString& fileName : fileNames) {
        mTree->load(fileName);
    }
}

void AssetsWidget::deleteUnused() {
    if (!mProject) {
        return;
    }

    // The tree owns the removal so its context-menu Delete and this bulk action
    // share one definition of "unused" (and one removal path).
    const int count = mTree->removeUnusedAssets();
    if (count == 0) {
        MainWindow::showInfoPopup(
            resourceText("Delete unused"), resourceText("No unused assets to delete"),
            QStringLiteral("Info")
        );
    }
}

} // namespace gui
