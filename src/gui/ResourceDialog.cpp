#include "gui/ResourceDialog.h"

namespace gui {

ResourceDialog::ResourceDialog(ViaPoint& aViaPoint, QWidget* aParent)
    : EasyDialog(tr("Project assets"), aParent, true), mTree() {
    // resource tree
    mTree = new ResourceTreeWidget(aViaPoint, false, this);
    mTree->setSelectionMode(QAbstractItemView::ExtendedSelection);

    this->setMainWidget(mTree, false);

    // button box
    this->setOkCancel();
    this->setOkEnable(false);

    // updater
    mTree->onNodeSelectionChanged.connect([this](const NodeList& aNodes) {
        mNodeList.clear();
        for (auto node : aNodes) {
            if (node->data().hasImage()) {
                mNodeList.push_back(node);
            }
        }
        this->setOkEnable(!mNodeList.isEmpty());
    });
}

void ResourceDialog::setProject(core::Project* aProject) { mTree->setProject(aProject); }

bool ResourceDialog::hasValidNode() const {
    return this->result() == QDialog::Accepted && !mNodeList.isEmpty();
}

} // namespace gui
