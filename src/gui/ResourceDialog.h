#ifndef GUI_RESOURCEDIALOG_H
#define GUI_RESOURCEDIALOG_H

#include "core/Project.h"
#include "gui/EasyDialog.h"
#include "gui/ResourceTreeWidget.h"

namespace gui {

// The MODAL asset picker: choose assets from the current project and read the
// choice back before the caller continues (ObjectTreeWidget's Add layer and
// ViaPoint::requireOneResource). It is not the browsable All Assets surface - that
// is the Assets dock panel (gui::AssetsWidget), which carries the whole-set verbs
// and the per-row context menu. This dialog has no menu bar, no bulk delete and no
// on-disk watching; it only answers a selection.
class ResourceDialog: public EasyDialog {
    Q_OBJECT
public:
    typedef QList<img::ResourceNode*> NodeList;
    ResourceDialog(ViaPoint& aViaPoint, QWidget* aParent);

    void setProject(core::Project* aProject);

    bool hasValidNode() const;
    const NodeList& nodeList() const { return mNodeList; }

private:
    ResourceTreeWidget* mTree;
    NodeList mNodeList;
};

} // namespace gui

#endif // GUI_RESOURCEDIALOG_H
