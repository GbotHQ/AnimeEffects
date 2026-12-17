#ifndef GUI_ASSETSWIDGET_H
#define GUI_ASSETSWIDGET_H

#include <functional>
#include <QStringList>
#include <QWidget>

#include "core/Project.h"
#include "util/LinkPointer.h"

class QAction;

namespace gui {

class ResourceTreeWidget;
class ViaPoint;

// The Assets dock's panel: the project's asset tree and the two verbs that act on
// the whole set rather than on one row (adding files, removing every asset nothing
// renders from). Per-row verbs stay in the tree's own context menu.
//
// The verbs used to live in gui::ResourceDialog's own QMenuBar, which the non-modal
// dialog carried. A dock panel has no menu bar, so the two rows are the panel's
// header. The dialog itself is now only the modal asset picker the layer panels open
// (ObjectTreeWidget's Add layer and ViaPoint::requireOneResource), so it carries
// neither verb and no bulk delete.
class AssetsWidget: public QWidget {
    Q_OBJECT
public:
    // The file-chooser step. The shipped chooser is the platform's QFileDialog; this
    // is injectable so a headless gate can answer with a fixture path instead of
    // opening a real dialog (setFileChooser). Null means "ask the platform".
    using FileChooser = std::function<QStringList(QWidget*)>;

    AssetsWidget(ViaPoint& aViaPoint, QWidget* aParent);

    void setProject(core::Project* aProject);
    // Start monitoring every asset of the current project for on-disk changes.
    // Used when a project is created with live linking on.
    void watchAllAssets();
    // Re-read the asset paths' names after an asset's file path changed.
    void updateResourcePath();

    ResourceTreeWidget* tree() const { return mTree; }
    // The header's two verbs: the actions the panel's buttons carry, so a harness
    // can reach exactly what the user presses.
    QAction* addAssetsAction() const { return mAddAssets; }
    QAction* deleteUnusedAction() const { return mDeleteUnused; }

    void setFileChooser(FileChooser aChooser);

private:
    void addAssets();
    void deleteUnused();
    void updateActionState();

    ViaPoint& mViaPoint;
    util::LinkPointer<core::Project> mProject;
    ResourceTreeWidget* mTree = nullptr;
    QAction* mAddAssets = nullptr;
    QAction* mDeleteUnused = nullptr;
    FileChooser mFileChooser;
};

} // namespace gui

#endif // GUI_ASSETSWIDGET_H
